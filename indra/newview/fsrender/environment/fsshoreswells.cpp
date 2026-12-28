/**
 * @file fsshoreswells.cpp
 * @brief Automatic shore swells: wave bands that roll in to the coast and break (FSRenderShoreSwells)
 *
 * $LicenseInfo:firstyear=2026&license=viewerlgpl$
 * Phoenix Firestorm Viewer Source Code
 * Copyright (C) 2026, The Phoenix Firestorm Project, Inc.
 * Copyright (C) 2026, Trish
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation;
 * version 2.1 of the License only.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 *
 * The Phoenix Firestorm Project, Inc., 1831 Oakwood Drive, Fairmont, Minnesota 56031-3225 USA
 * http://www.firestormviewer.org
 * $/LicenseInfo$
 */

#include "llviewerprecompiledheaders.h"

#include "fsrender/environment/fsshoreswells.h"

#include "llagent.h"
#include "llframetimer.h"
#include "llgl.h"
#include "llglslshader.h"
#include "llimagegl.h"
#include "llrender.h"
#include "llshadermgr.h"
#include "llsurface.h"
#include "llviewercamera.h"
#include "llviewercontrol.h"
#include "llviewerregion.h"
#include "llworld.h"
#include "pipeline.h"
#include "workqueue.h"

#include "glm/gtc/packing.hpp"

#include <atomic>
#include <cmath>
#include <cstring>
#include <memory>
#include <vector>

extern bool gCubeSnapshot;

namespace
{
    // The window: RES texels of CELL metres, world aligned. It is centred on the SNAP square the
    // camera is in and moves when the camera strays RECENTRE metres from its centre, so the
    // nearest edge stays over 200 m away (the shader fades the swells out before it).
    constexpr S32 RES = 256;
    constexpr F64 CELL = 2.0;
    constexpr F64 SNAP = 64.0;
    constexpr F64 RECENTRE = 48.0;

    // Terrain and water heights are checked for changes this often (seconds)
    constexpr F64 CHECK_INTERVAL = 1.0;
    // The terrain's heights are sampled for the check only when a terrain patch changed since (see signature()),
    // and at least this often (seconds) as a safety net
    constexpr F64 HEIGHTS_INTERVAL = 30.0;

    // The swell noises repeat every this many of their cells (fsShoreSwellsF.glsl fsSwellNoise), so the world
    // anchored offsets fsShoreSwells takes them at can be wrapped on the CPU
    constexpr F64 NOISE_PERIOD = 256.0;
    constexpr F64 NOISE_WANDER_SCALE = 0.021;       // cells per metre of the wavefronts' wander
    constexpr F64 NOISE_GAP_SCALE = 1.0 / 28.0;     // cells per metre of the gaps along each wave

    // Outside every region (void water) the sea floor is this far down: open, deep water
    constexpr F32 VOID_FLOOR = -1000.f;
    // Distances beyond any reach the shader allows, and depths it can tell apart, are clamped
    constexpr F32 MAX_DIST = 1000.f;
    constexpr F32 MAX_DEPTH = 100.f;

    struct Job
    {
        S64 mOriginX = 0; // window corner, in whole cells from the global origin
        S64 mOriginY = 0;
        U64 mSignature = 0;
        std::vector<F32> mHeight; // terrain height per texel
        std::vector<F32> mWater;  // water height per texel
        std::vector<U16> mOut;    // RGBA per texel, half floats: distance, depth, gradient x, gradient y
        std::atomic<bool> mDone { false };
    };
    using job_ptr_t = std::shared_ptr<Job>;

    U32 sMap = 0;                   // RGBA16F texture, RES x RES; released with the GL buffers
    bool sValid = false;            // sMap holds a field
    S64 sOriginX = 0;               // its window corner, in cells
    S64 sOriginY = 0;
    U64 sSignature = 0;             // the terrain and water it was built from
    S64 sWantX = 0;                 // the window the camera wants
    S64 sWantY = 0;
    bool sHaveWant = false;
    U64 sWantSignature = 0;
    F64 sLastCheck = -1.0;
    U32 sLastFrame = U32_MAX;
    job_ptr_t sJob;                 // the build in flight, if any

    // The heights' part of the last signature and what it was taken under
    bool sHeightsKnown = false;
    U32 sHeightsGeneration = 0;     // LLSurface::sPatchVisibilityGeneration
    U64 sHeightsShell = 0;          // the rest of the signature (the window, its regions and water heights)
    U64 sHeightsHash = 0;
    F64 sHeightsTime = 0.0;

    U64 mix_hash(U64 h, U64 v)
    {
        h ^= v + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
        return h;
    }

    U64 float_bits(F32 f)
    {
        U32 u;
        memcpy(&u, &f, sizeof(u));
        return u;
    }

    // The regions overlapping the window, with their placement and heightmap
    template <typename F>
    void for_each_region(S64 origin_x, S64 origin_y, F&& fn)
    {
        const F64 x0 = (F64)origin_x * CELL;
        const F64 y0 = (F64)origin_y * CELL;
        const F64 x1 = x0 + RES * CELL;
        const F64 y1 = y0 + RES * CELL;
        for (LLViewerRegion* region : LLWorld::getInstance()->getRegionList())
        {
            if (!region)
            {
                continue;
            }
            const LLVector3d& o = region->getOriginGlobal();
            const F64 w = region->getWidth();
            if (o.mdV[VX] >= x1 || o.mdV[VY] >= y1 || o.mdV[VX] + w <= x0 || o.mdV[VY] + w <= y0)
            {
                continue;
            }
            fn(*region, o, w);
        }
    }

    // What the field depends on: the regions in the window, their water heights and their terrain
    // (every other grid point: an edit's brush is wider than that).
    // Sampling the terrain is the costly part (some 150 000 heights over the nine regions a window can
    // touch), so it is redone only when it can have changed: every change of a patch's heights redoes the
    // patch's height statistics (LLSurface::idleUpdate, LLSurfacePatch::updateVerticalStats), which bumps
    // LLSurface::sPatchVisibilityGeneration, as do new patches; or when the window, its regions or their
    // water heights changed; and every HEIGHTS_INTERVAL seconds regardless.
    U64 signature(S64 origin_x, S64 origin_y, F64 now)
    {
        U64 shell = mix_hash(0, (U64)origin_x);
        shell = mix_hash(shell, (U64)origin_y);
        for_each_region(origin_x, origin_y, [&shell](LLViewerRegion& region, const LLVector3d&, F64)
        {
            shell = mix_hash(shell, region.getHandle());
            shell = mix_hash(shell, float_bits(region.getWaterHeight()));
            shell = mix_hash(shell, region.getLand().hasZData() ? 1 : 0);
        });

        const U32 generation = LLSurface::sPatchVisibilityGeneration;
        if (!sHeightsKnown || generation != sHeightsGeneration || shell != sHeightsShell || now - sHeightsTime >= HEIGHTS_INTERVAL)
        {
            U64 h = 0;
            for_each_region(origin_x, origin_y, [&h](LLViewerRegion& region, const LLVector3d&, F64)
            {
                const LLSurface& land = region.getLand();
                const S32 n = land.hasZData() ? land.getGridsPerEdge() : 0;
                for (S32 j = 0; j < n; j += 2)
                {
                    U64 row = 0;
                    for (S32 i = 0; i < n; i += 2)
                    {
                        row = row * 31 + float_bits(land.getZ(i, j));
                    }
                    h = mix_hash(h, row);
                }
            });
            sHeightsKnown = true;
            sHeightsGeneration = generation;
            sHeightsShell = shell;
            sHeightsHash = h;
            sHeightsTime = now;
        }
        return mix_hash(shell, sHeightsHash);
    }

    // Terrain and water height at the centre of every texel, from the regions' heightmaps.
    // Main thread: the heightmaps change under the network code.
    void gather(Job& job, F32 void_water)
    {
        job.mHeight.assign(RES * RES, VOID_FLOOR);
        job.mWater.assign(RES * RES, void_water);
        const F64 ox = (F64)job.mOriginX * CELL;
        const F64 oy = (F64)job.mOriginY * CELL;
        for_each_region(job.mOriginX, job.mOriginY, [&job, ox, oy](LLViewerRegion& region, const LLVector3d& o, F64 w)
        {
            const LLSurface& land = region.getLand();
            if (!land.hasZData())
            {
                return; // not arrived yet: left as open water, built again when it comes
            }
            const S32 n = land.getGridsPerEdge();
            const F64 mpg = land.getMetersPerGrid();
            if (n < 2 || mpg <= 0.0)
            {
                return;
            }
            const F32 water = region.getWaterHeight();
            // Texels whose centres fall inside this region
            const S32 i0 = llmax(0, (S32)ceil((o.mdV[VX] - ox) / CELL - 0.5));
            const S32 j0 = llmax(0, (S32)ceil((o.mdV[VY] - oy) / CELL - 0.5));
            const S32 i1 = llmin(RES, (S32)ceil((o.mdV[VX] + w - ox) / CELL - 0.5));
            const S32 j1 = llmin(RES, (S32)ceil((o.mdV[VY] + w - oy) / CELL - 0.5));
            for (S32 j = j0; j < j1; ++j)
            {
                const F64 gy = llclamp((oy + (j + 0.5) * CELL - o.mdV[VY]) / mpg, 0.0, (F64)(n - 1));
                const S32 y = llmin((S32)gy, n - 2);
                const F32 fy = (F32)(gy - y);
                for (S32 i = i0; i < i1; ++i)
                {
                    const F64 gx = llclamp((ox + (i + 0.5) * CELL - o.mdV[VX]) / mpg, 0.0, (F64)(n - 1));
                    const S32 x = llmin((S32)gx, n - 2);
                    const F32 fx = (F32)(gx - x);
                    const F32 a = lerp(land.getZ(x, y), land.getZ(x + 1, y), fx);
                    const F32 b = lerp(land.getZ(x, y + 1), land.getZ(x + 1, y + 1), fx);
                    job.mHeight[j * RES + i] = lerp(a, b, fy);
                    job.mWater[j * RES + i] = water;
                }
            }
        });
    }

    // Distance in texels from each texel to the nearest seed texel (8SSEDT: each texel keeps the
    // offset to its nearest seed, swept down and up the grid; within a fraction of a texel of the
    // true Euclidean distance). out is MAX_DIST everywhere if there is no seed.
    void distance_transform(const std::vector<U8>& seed, std::vector<F32>& out)
    {
        constexpr S16 NO_SEED = 4000;    // not FAR: a Windows macro
        std::vector<S16> vx(RES * RES);
        std::vector<S16> vy(RES * RES);
        bool any = false;
        for (S32 k = 0; k < RES * RES; ++k)
        {
            vx[k] = vy[k] = seed[k] ? 0 : NO_SEED;
            any = any || seed[k];
        }
        out.assign(RES * RES, MAX_DIST);
        if (!any)
        {
            return;
        }
        auto relax = [&vx, &vy](S32 k, S32 n, S32 dx, S32 dy)
        {
            const S32 cx = vx[n] + dx;
            const S32 cy = vy[n] + dy;
            if (cx * cx + cy * cy < (S32)vx[k] * vx[k] + (S32)vy[k] * vy[k])
            {
                vx[k] = (S16)cx;
                vy[k] = (S16)cy;
            }
        };
        for (S32 y = 0; y < RES; ++y)
        {
            for (S32 x = 0; x < RES; ++x)
            {
                const S32 k = y * RES + x;
                if (x > 0) relax(k, k - 1, -1, 0);
                if (y > 0)
                {
                    relax(k, k - RES, 0, -1);
                    if (x > 0) relax(k, k - RES - 1, -1, -1);
                    if (x < RES - 1) relax(k, k - RES + 1, 1, -1);
                }
            }
            for (S32 x = RES - 2; x >= 0; --x)
            {
                const S32 k = y * RES + x;
                relax(k, k + 1, 1, 0);
            }
        }
        for (S32 y = RES - 1; y >= 0; --y)
        {
            for (S32 x = RES - 1; x >= 0; --x)
            {
                const S32 k = y * RES + x;
                if (x < RES - 1) relax(k, k + 1, 1, 0);
                if (y < RES - 1)
                {
                    relax(k, k + RES, 0, 1);
                    if (x < RES - 1) relax(k, k + RES + 1, 1, 1);
                    if (x > 0) relax(k, k + RES - 1, -1, 1);
                }
            }
            for (S32 x = 1; x < RES; ++x)
            {
                const S32 k = y * RES + x;
                relax(k, k - 1, -1, 0);
            }
        }
        for (S32 k = 0; k < RES * RES; ++k)
        {
            out[k] = sqrtf((F32)((S32)vx[k] * vx[k] + (S32)vy[k] * vy[k]));
        }
    }

    // One separable binomial (1 4 6 4 1) pass each way, edges clamped
    void blur(std::vector<F32>& v)
    {
        std::vector<F32> tmp(RES * RES);
        auto at = [](S32 i) { return llclamp(i, 0, RES - 1); };
        for (S32 y = 0; y < RES; ++y)
        {
            const F32* row = &v[y * RES];
            for (S32 x = 0; x < RES; ++x)
            {
                tmp[y * RES + x] = (row[at(x - 2)] + 4.f * row[at(x - 1)] + 6.f * row[x] + 4.f * row[at(x + 1)] + row[at(x + 2)]) * (1.f / 16.f);
            }
        }
        for (S32 y = 0; y < RES; ++y)
        {
            for (S32 x = 0; x < RES; ++x)
            {
                v[y * RES + x] = (tmp[at(y - 2) * RES + x] + 4.f * tmp[at(y - 1) * RES + x] + 6.f * tmp[y * RES + x]
                                + 4.f * tmp[at(y + 1) * RES + x] + tmp[at(y + 2) * RES + x]) * (1.f / 16.f);
            }
        }
    }

    // Worker thread: the field from the gathered heights
    void build(Job& job)
    {
        const S32 count = RES * RES;
        std::vector<U8> land(count);
        std::vector<U8> water(count);
        for (S32 k = 0; k < count; ++k)
        {
            const bool wet = job.mHeight[k] < job.mWater[k];
            water[k] = wet ? 1 : 0;
            land[k] = wet ? 0 : 1;
        }
        std::vector<F32> to_land;
        std::vector<F32> to_water;
        distance_transform(land, to_land);
        distance_transform(water, to_water);

        // Signed distance to the waterline in metres, positive over water. The line runs between
        // the texel centres either side of it, half a texel from each.
        std::vector<F32> dist(count);
        for (S32 k = 0; k < count; ++k)
        {
            const F32 d = water[k] ? to_land[k] : -to_water[k];
            dist[k] = llclamp((d - (d > 0.f ? 0.5f : -0.5f)) * (F32)CELL, -MAX_DIST, MAX_DIST);
        }
        // Rounds off the creases where the contours from two shores meet, and the texel steps
        blur(dist);

        job.mOut.resize(count * 4);
        for (S32 y = 0; y < RES; ++y)
        {
            for (S32 x = 0; x < RES; ++x)
            {
                const S32 k = y * RES + x;
                const S32 xl = llmax(x - 1, 0);
                const S32 xr = llmin(x + 1, RES - 1);
                const S32 yd = llmax(y - 1, 0);
                const S32 yu = llmin(y + 1, RES - 1);
                // Away from the shore. Under 1 long where contours from two shores meet, which
                // the shader takes as the swells there being muddled and fades them.
                F32 gx = (dist[y * RES + xr] - dist[y * RES + xl]) / ((F32)(xr - xl) * (F32)CELL);
                F32 gy = (dist[yu * RES + x] - dist[yd * RES + x]) / ((F32)(yu - yd) * (F32)CELL);
                const F32 len = sqrtf(gx * gx + gy * gy);
                if (len > 1.f)
                {
                    gx /= len;
                    gy /= len;
                }
                // half floats here, so the upload is the texture's own format (RGBA16F)
                job.mOut[k * 4 + 0] = glm::packHalf1x16(dist[k]);
                job.mOut[k * 4 + 1] = glm::packHalf1x16(llclamp(job.mWater[k] - job.mHeight[k], -MAX_DEPTH, MAX_DEPTH));
                job.mOut[k * 4 + 2] = glm::packHalf1x16(gx);
                job.mOut[k * 4 + 3] = glm::packHalf1x16(gy);
            }
        }
        job.mHeight.clear();
        job.mHeight.shrink_to_fit();
        job.mWater.clear();
        job.mWater.shrink_to_fit();
        job.mDone.store(true, std::memory_order_release);
    }

    // A plain texture: it is only ever sampled, so it needs no framebuffer. Bilinear, clamped.
    bool upload(const Job& job)
    {
        LLTexUnit* tex_unit = gGL.getTexUnit(0);
        if (!sMap)
        {
            LLImageGL::generateTextures(1, &sMap);
            if (!sMap)
            {
                return false;
            }
            tex_unit->bindManual(LLTexUnit::TT_TEXTURE, sMap);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, RES, RES, 0, GL_RGBA, GL_HALF_FLOAT, nullptr);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        }
        else
        {
            tex_unit->bindManual(LLTexUnit::TT_TEXTURE, sMap);
        }
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, RES, RES, GL_RGBA, GL_HALF_FLOAT, job.mOut.data());
        tex_unit->unbind(LLTexUnit::TT_TEXTURE);
        return true;
    }

    void start_build(S64 origin_x, S64 origin_y, U64 sig)
    {
        job_ptr_t job = std::make_shared<Job>();
        job->mOriginX = origin_x;
        job->mOriginY = origin_y;
        job->mSignature = sig;
        LLViewerRegion* agent_region = gAgent.getRegion();
        gather(*job, agent_region ? agent_region->getWaterHeight() : 20.f);

        // a pool of its own when made at startup, else "General"; inline if neither is running
        LL::WorkQueue::ptr_t queue = LL::WorkQueue::getInstance("FSWorker");
        if (!queue)
        {
            queue = LL::WorkQueue::getInstance("General");
        }
        if (!queue || !queue->post([job]() { build(*job); }))
        {
            build(*job);
        }
        sJob = std::move(job);
    }
}

bool FSShoreSwells::enabled()
{
    static LLCachedControl<bool> swells(gSavedSettings, "FSRenderShoreSwells", false);
    return swells;
}

void FSShoreSwells::update()
{
    if (!enabled())
    {
        if (sMap || sJob || sValid)
        {
            release();
        }
        return;
    }
    // Main view only, once a frame
    if (gCubeSnapshot || LLPipeline::sRenderingHUDs || !gAgent.getRegion())
    {
        return;
    }
    const U32 frame = LLFrameTimer::getFrameCount();
    if (frame == sLastFrame)
    {
        return;
    }
    sLastFrame = frame;

    LL_PROFILE_ZONE_SCOPED_CATEGORY_DISPLAY;

    // A finished build replaces the field
    if (sJob && sJob->mDone.load(std::memory_order_acquire))
    {
        if (upload(*sJob))
        {
            sOriginX = sJob->mOriginX;
            sOriginY = sJob->mOriginY;
            sSignature = sJob->mSignature;
            sValid = true;
        }
        sJob.reset();
    }

    // Where the window should be: around the snap square the camera is in, kept while the camera
    // stays near its centre
    const LLVector3d camera = gAgent.getPosGlobalFromAgent(LLViewerCamera::getInstance()->getOrigin());
    const F64 half = 0.5 * RES * CELL;
    bool moved = false;
    if (sHaveWant)
    {
        const F64 cx = (F64)sWantX * CELL + half;
        const F64 cy = (F64)sWantY * CELL + half;
        moved = fabs(camera.mdV[VX] - cx) > RECENTRE || fabs(camera.mdV[VY] - cy) > RECENTRE;
    }
    if (!sHaveWant || moved)
    {
        const F64 sx = floor(camera.mdV[VX] / SNAP) * SNAP + 0.5 * SNAP;
        const F64 sy = floor(camera.mdV[VY] / SNAP) * SNAP + 0.5 * SNAP;
        sWantX = (S64)floor((sx - half) / CELL + 0.5);
        sWantY = (S64)floor((sy - half) / CELL + 0.5);
        sHaveWant = true;
        sLastCheck = -1.0; // check the terrain there now
    }

    const F64 now = LLFrameTimer::getElapsedSeconds();
    if (sLastCheck < 0.0 || now - sLastCheck >= CHECK_INTERVAL)
    {
        sLastCheck = now;
        sWantSignature = signature(sWantX, sWantY, now);
    }

    // One build at a time; a change while one runs is picked up when it lands
    if (!sJob && (!sValid || sWantSignature != sSignature || sWantX != sOriginX || sWantY != sOriginY))
    {
        start_build(sWantX, sWantY, sWantSignature);
    }
}

S32 FSShoreSwells::bind(LLGLSLShader& shader, S32 unit)
{
    static LLStaticHashedString s_map("fs_swell_map");
    static LLStaticHashedString s_grid("fs_swell_grid");
    static LLStaticHashedString s_params("fs_swell_params");
    static LLCachedControl<F32> strength(gSavedSettings, "FSRenderShoreSwellsStrength", 0.5f);
    static LLCachedControl<F32> wavelength(gSavedSettings, "FSRenderShoreSwellsWavelength", 14.f);
    static LLCachedControl<F32> speed(gSavedSettings, "FSRenderShoreSwellsSpeed", 3.f);
    static LLCachedControl<F32> reach(gSavedSettings, "FSRenderShoreSwellsReach", 60.f);

    if (shader.getUniformLocation(s_params) < 0)
    {
        return -1; // built without FS_SHORE_SWELLS
    }

    const bool unit_ok = unit >= 0 && unit < llmin(gGLManager.mNumTextureImageUnits, (S32)LL_NUM_TEXTURE_LAYERS);
    // The sampler always names a free unit, so it never shares one with a sampler of another type
    shader.uniform1i(s_map, unit_ok ? unit : llmax(shader.getTextureChannel(LLShaderMgr::BUMP_MAP), 0));
    // Reflection probe captures skip them: too small to see there, and the shader stops at once
    if (!unit_ok || !enabled() || gCubeSnapshot || !sValid || !sMap)
    {
        shader.uniform4f(s_params, 0.f, 0.f, 0.f, 0.f);
        return -1;
    }

    gGL.getTexUnit(unit)->bindManual(LLTexUnit::TT_TEXTURE, sMap); // bilinear and clamped since upload()

    const LLVector3 corner = gAgent.getPosAgentFromGlobal(LLVector3d((F64)sOriginX * CELL, (F64)sOriginY * CELL, 0.0));
    shader.uniform4f(s_grid, corner.mV[VX], corner.mV[VY], 1.f / (F32)(RES * CELL), 1.f / (F32)RES);

    // The noises world anchored: agent space plus the agent space origin's global position, in noise cells and
    // wrapped where the noises repeat, in double precision, so they don't jump when the agent region changes
    static LLStaticHashedString s_noise("fs_swell_noise");
    const LLVector3d agent_origin = gAgent.getPosGlobalFromAgent(LLVector3::zero);
    auto wrap = [](F64 cells) { return (F32)(cells - NOISE_PERIOD * floor(cells / NOISE_PERIOD)); };
    shader.uniform4f(s_noise, wrap(agent_origin.mdV[VX] * NOISE_WANDER_SCALE), wrap(agent_origin.mdV[VY] * NOISE_WANDER_SCALE),
                     wrap(agent_origin.mdV[VX] * NOISE_GAP_SCALE), wrap(agent_origin.mdV[VY] * NOISE_GAP_SCALE));

    const F32 length = llclamp((F32)wavelength, 4.f, 60.f);
    // How many wavelengths the bands have travelled, in double precision and wrapped (each band
    // keeps its own gaps, so wrapping on a whole 256 keeps every band's identity)
    const F64 travel = fmod(LLFrameTimer::getElapsedSeconds() * (F64)llclamp((F32)speed, 0.f, 10.f) / (F64)length, 256.0);
    shader.uniform4f(s_params, llclamp((F32)strength, 0.f, 1.f), 1.f / length, (F32)travel, llclamp((F32)reach, 10.f, 200.f));

    // Light through the thin water at the crests (waterF.glsl)
    static LLStaticHashedString s_translucency("fs_swell_translucency");
    static LLCachedControl<F32> translucency(gSavedSettings, "FSRenderShoreSwellsTranslucency", 0.5f);
    shader.uniform1f(s_translucency, llclamp((F32)translucency, 0.f, 1.f));
    return unit;
}

void FSShoreSwells::release()
{
    if (sMap)
    {
        LLImageGL::deleteTextures(1, &sMap);
        sMap = 0;
    }
    sJob.reset(); // a build still running finishes into nothing
    sValid = false;
    sHeightsKnown = false;
    sHaveWant = false;
    sSignature = 0;
    sWantSignature = 0;
    sLastCheck = -1.0;
    sLastFrame = U32_MAX;
}
