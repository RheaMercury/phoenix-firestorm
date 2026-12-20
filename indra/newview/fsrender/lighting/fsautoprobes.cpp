/**
 * @file fsautoprobes.cpp
 * @brief Automatic reflection probes that keep their light on their own side of a wall (see fsautoprobes.h).
 *
 * $LicenseInfo:firstyear=2026&license=viewerlgpl$
 * Phoenix Firestorm Viewer Source Code
 * Copyright (C) 2026, The Phoenix Firestorm Project, Inc.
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

#include "fsrender/lighting/fsautoprobes.h"
#include "fsrender/core/fsdrawutil.h" // fsDrawScreenTriangle
#include "fsrender/core/fsrenderlifecycle.h"
#include "fsrender/environment/fsfoginterior.h"

#include "fsglstream.h"

#include "llcubemaparray.h"
#include "llgl.h"
#include "llglslshader.h"
#include "llreflectionmap.h"
#include "llreflectionmapmanager.h"
#include "llrender.h"
#include "llrendertarget.h"
#include "llshadermgr.h"
#include "llspatialpartition.h"
#include "llviewercamera.h"
#include "llviewercontrol.h"
#include "llviewershadermgr.h"
#include "llworld.h"
#include "pipeline.h"

namespace
{
    // ---- placement ----
    constexpr F32 PLACE_RAY = 10.f;         // metres each open space ray reaches
    constexpr F32 PLACE_MIN_FREE = 0.4f;    // a point closer than this to a surface is in or against it
    constexpr F32 PLACE_INDOOR = 0.6f;      // indoor tag from which a point counts as indoors
    constexpr F32 PLACE_GROUND = 0.75f;     // a point is kept at least this far above the land
    constexpr F32 NEAR_CLIP_MIN = 0.2f;     // a placed probe's near clip, at least

    // ---- visibility cubes ----
    constexpr GLuint VIS_UNIT = 53;         // reflectionProbeF.glsl layout binding
    constexpr S32 VIS_RES = 16;             // texels per face side
    constexpr F32 VIS_FAR = 4.f;            // the sky and anything farther, in probe radii

    bool placement_enabled()
    {
        static LLCachedControl<bool> placement(gSavedSettings, "FSRenderProbeAutoPlacement", false);
        return placement;
    }

    F32 interior_strength()
    {
        static LLCachedControl<F32> interior(gSavedSettings, "FSRenderProbeAutoInterior", 0.f);
        return llclamp((F32)interior, 0.f, 1.f);
    }

    F32 visibility_strength()
    {
        static LLCachedControl<F32> visibility(gSavedSettings, "FSRenderProbeVisibility", 0.f);
        return llclamp((F32)visibility, 0.f, 1.f);
    }

    bool parallax_enabled()
    {
        static LLCachedControl<bool> parallax(gSavedSettings, "FSRenderProbeAutoParallax", false);
        return parallax && visibility_strength() > 0.f;
    }

    bool is_automatic(const LLReflectionMap* probe)
    {
        return probe && probe->mViewerObject.isNull() && (probe->mGroup || probe->mOrphaned);
    }

    // 6 axes and 8 diagonals
    const LLVector4a& ray_dir(S32 i)
    {
        static LLVector4a dirs[14];
        static bool init = false;
        if (!init)
        {
            const F32 d = 0.57735027f;
            const F32 v[14][3] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 },
                                   { d, d, d }, { -d, d, d }, { d, -d, d }, { -d, -d, d },
                                   { d, d, -d }, { -d, d, -d }, { d, -d, -d }, { -d, -d, -d } };
            for (S32 k = 0; k < 14; ++k)
            {
                dirs[k].set(v[k][0], v[k][1], v[k][2]);
            }
            init = true;
        }
        return dirs[i];
    }

    struct Candidate
    {
        LLVector4a mPos;
        F32 mMeanFree = 0.f;
        F32 mMinFree = 0.f;
        F32 mIndoor = 0.f;
    };

    // How open the space around p is, by rays against the node's own objects (as autoAdjustOrigin casts them)
    void measure_open_space(LLSpatialGroup* group, Candidate& c)
    {
        F32 sum = 0.f;
        F32 min_free = PLACE_RAY;
        for (S32 i = 0; i < 14; ++i)
        {
            LLVector4a end;
            end.setMul(ray_dir(i), PLACE_RAY);
            end.add(c.mPos);
            S32 face = -1;
            LLVector4a hit;
            F32 free = PLACE_RAY;
            if (group->lineSegmentIntersect(c.mPos, end, false, false, true, false, &face, &hit))
            {
                LLVector4a d;
                d.setSub(hit, c.mPos);
                free = d.getLength3().getF32();
            }
            sum += free;
            min_free = llmin(min_free, free);
        }
        c.mMeanFree = sum / 14.f;
        c.mMinFree = min_free;
    }

    // ---- visibility cubes: GL objects ----
    LLGLSLShader sVisProgram;
    bool sVisProgramTried = false;
    GLuint sVisTexture = 0;
    GLuint sVisFBO = 0;
    S32 sVisLayers = 0;
    bool sVisFailed = false;

    void unload_program()
    {
        sVisProgram.unload();
        sVisProgramTried = false;
    }

    void release_cubes()
    {
        if (sVisTexture)
        {
            glActiveTexture(GL_TEXTURE0 + VIS_UNIT);
            glBindTexture(GL_TEXTURE_CUBE_MAP_ARRAY, 0);
            glActiveTexture(GL_TEXTURE0 + gGL.getCurrentTexUnitIndex());
            glDeleteTextures(1, &sVisTexture);
        }
        if (sVisFBO)
        {
            glDeleteFramebuffers(1, &sVisFBO);
        }
        sVisTexture = 0;
        sVisFBO = 0;
        sVisLayers = 0;
    }

    void release_gl()
    {
        release_cubes();
        unload_program();
        sVisFailed = false;
    }

    FSRenderLifecycle::Registration sLife("FSAutoProbes", &unload_program, &release_gl);

    bool program_ready()
    {
        if (sVisProgramTried)
        {
            return sVisProgram.isComplete();
        }
        sVisProgramTried = true;
        sVisProgram.mName = "FS Probe Visibility";
        sVisProgram.mShaderFiles.clear();
        sVisProgram.clearPermutations();
        sVisProgram.mShaderFiles.push_back(std::make_pair("deferred/postDeferredNoTCV.glsl", GL_VERTEX_SHADER));
        sVisProgram.mShaderFiles.push_back(std::make_pair("deferred/fsProbeVisibilityF.glsl", GL_FRAGMENT_SHADER));
        sVisProgram.mShaderLevel = LLViewerShaderMgr::instance()->getShaderLevel(LLViewerShaderMgr::SHADER_DEFERRED);
        if (!sVisProgram.createShader())
        {
            LL_WARNS("ShaderLoading") << "FSRenderProbeVisibility: the probe visibility program failed to build, probes keep their stock weights" << LL_ENDL;
            sVisProgram.unload();
            return false;
        }
        return true;
    }

    // One RG16F cube per cube slot of the probes' array (the same layer index as the probe's own cube)
    bool ensure_cubes(S32 cubes)
    {
        if (cubes <= 0 || sVisFailed)
        {
            return false;
        }
        if (sVisTexture && sVisLayers == cubes * 6)
        {
            return true;
        }
        release_cubes();
        glGenTextures(1, &sVisTexture);
        glGenFramebuffers(1, &sVisFBO);
        if (!sVisTexture || !sVisFBO)
        {
            sVisFailed = true;
            release_cubes();
            LL_WARNS("Rendering") << "FSRenderProbeVisibility: could not create the visibility cubes" << LL_ENDL;
            return false;
        }
        sVisLayers = cubes * 6;
        glActiveTexture(GL_TEXTURE0 + VIS_UNIT);
        glBindTexture(GL_TEXTURE_CUBE_MAP_ARRAY, sVisTexture);
        glTexImage3D(GL_TEXTURE_CUBE_MAP_ARRAY, 0, GL_RG16F, VIS_RES, VIS_RES, sVisLayers, 0, GL_RG, GL_HALF_FLOAT, nullptr);
        glTexParameteri(GL_TEXTURE_CUBE_MAP_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_CUBE_MAP_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_CUBE_MAP_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_CUBE_MAP_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_CUBE_MAP_ARRAY, GL_TEXTURE_BASE_LEVEL, 0);
        glTexParameteri(GL_TEXTURE_CUBE_MAP_ARRAY, GL_TEXTURE_MAX_LEVEL, 0);
        glActiveTexture(GL_TEXTURE0 + gGL.getCurrentTexUnitIndex());
        return true;
    }

    // The settings as the probes were last placed and captured with
    bool sLastPlacement = false;
    bool sLastVisibility = false;
    bool sLastKnown = false;
}

bool FSAutoProbes::wantsRoofMap()
{
    return placement_enabled() || interior_strength() > 0.f;
}

void FSAutoProbes::refine(LLReflectionMap& probe)
{
    if (!placement_enabled() || !probe.mGroup)
    {
        probe.mFSNearClip = 0.f;
        return;
    }
    LLSpatialGroup* group = probe.mGroup;
    const LLVector4a* bounds = group->getBounds();
    const LLVector4a& centre = bounds[0];
    const LLVector4a& half = bounds[1];
    if (probe.mFSPlaced && probe.mFSPlacedBlind && FSFogInterior::interiorAt(LLVector3(centre.getF32ptr())) >= 0.f)
    {
        probe.mFSPlaced = false; // the roof map has reached it: indoors or out can be told now
    }
    if (probe.mFSPlaced)
    {
        probe.mOrigin = probe.mFSPlacedOrigin;
        probe.mRadius = probe.mFSPlacedRadius;
        return;
    }
    LL_PROFILE_ZONE_SCOPED_CATEGORY_DISPLAY;

    LLWorld* world = LLWorld::getInstance();

    // 27 points over the node's contents, and the stock choice
    Candidate cands[28];
    S32 n = 0;
    for (S32 z = -1; z <= 1; ++z)
    {
        for (S32 y = -1; y <= 1; ++y)
        {
            for (S32 x = -1; x <= 1; ++x)
            {
                LLVector4a off(0.5f * x, 0.5f * y, 0.5f * z);
                off.mul(half);
                cands[n].mPos.setAdd(centre, off);
                ++n;
            }
        }
    }
    cands[n++].mPos = probe.mOrigin;

    S32 valid = 0;
    S32 indoor = 0;
    const bool blind = FSFogInterior::interiorAt(LLVector3(centre.getF32ptr())) < 0.f;
    for (S32 i = 0; i < n; ++i)
    {
        Candidate& c = cands[i];
        F32* p = c.mPos.getF32ptr();
        const F32 land = world->resolveLandHeightAgent(LLVector3(p));
        p[2] = llmax(p[2], land + PLACE_GROUND);
        measure_open_space(group, c);
        const F32 tag = FSFogInterior::interiorAt(LLVector3(p));
        c.mIndoor = llmax(tag, 0.f);
        if (c.mMinFree >= PLACE_MIN_FREE)
        {
            ++valid;
            if (c.mIndoor >= PLACE_INDOOR)
            {
                ++indoor;
            }
        }
    }

    // Indoors where a good share of the node's open points are: the sky probe and the next nodes light the
    // outdoors there well enough, and nothing else lights the rooms
    const bool go_indoor = indoor > 0 && indoor * 3 >= valid;
    S32 best = -1;
    for (S32 i = 0; i < n; ++i)
    {
        const Candidate& c = cands[i];
        if (c.mMinFree < PLACE_MIN_FREE || (c.mIndoor >= PLACE_INDOOR) != go_indoor)
        {
            continue;
        }
        if (best < 0 || c.mMeanFree > cands[best].mMeanFree)
        {
            best = i;
        }
    }

    if (best >= 0)
    {
        probe.mOrigin = cands[best].mPos;

        // the radius still reaches every corner of the node's contents
        F32 r2 = 0.f;
        for (S32 i = 0; i < 8; ++i)
        {
            LLVector4a corner((i & 1) ? 1.f : -1.f, (i & 2) ? 1.f : -1.f, (i & 4) ? 1.f : -1.f);
            corner.mul(half);
            corner.add(centre);
            corner.sub(probe.mOrigin);
            r2 = llmax(r2, corner.dot3(corner).getF32());
        }
        probe.mRadius = llmax(sqrtf(r2), 8.f);

        // It captures from half way to the nearest surface, so it sees the room it is in, not through its walls.
        // The land below stays beyond the near clip (a near plane under the ground showed the world from below).
        F32* p = probe.mOrigin.getF32ptr();
        const F32 land = world->resolveLandHeightAgent(LLVector3(p));
        F32 near_clip = llclamp(0.5f * cands[best].mMinFree, NEAR_CLIP_MIN, probe.mRadius * 0.5f);
        near_clip = llmin(near_clip, llmax(p[2] - land - 0.05f, NEAR_CLIP_MIN));
        p[2] = llmax(p[2], land + near_clip + 0.05f);
        probe.mFSNearClip = near_clip;
    }
    else
    {
        probe.mFSNearClip = 0.f; // nowhere open: the stock placement
    }

    probe.mFSPlaced = true;
    probe.mFSPlacedBlind = blind;
    probe.mFSPlacedOrigin = probe.mOrigin;
    probe.mFSPlacedRadius = probe.mRadius;
}

F32 FSAutoProbes::nearClip(const LLReflectionMap& probe)
{
    return placement_enabled() ? probe.mFSNearClip : 0.f;
}

F32 FSAutoProbes::uboParam(const LLReflectionMap* probe, bool is_default)
{
    if (is_default || !is_automatic(probe))
    {
        return -1.f;
    }
    const bool vis = visibility_strength() > 0.f && sVisTexture && probe->mCubeIndex >= 0 &&
                     probe->mFSVisFaces == 0x3f && probe->mFSVisIndex == probe->mCubeIndex;
    F32 tag = 2.f;
    if (interior_strength() > 0.f)
    {
        const F32 t = FSFogInterior::interiorAt(LLVector3(probe->mOrigin.getF32ptr()));
        if (t >= 0.f)
        {
            tag = llclamp(t, 0.f, 1.f);
        }
    }
    if (!vis && tag > 1.5f)
    {
        return -1.f;
    }
    return tag + (vis ? 8.f : 0.f);
}

void FSAutoProbes::captureFace(LLReflectionMap* probe, U32 face)
{
    if (visibility_strength() <= 0.f || !is_automatic(probe) || probe->mCubeIndex < 0 || face > 5)
    {
        return;
    }
    LLReflectionMapManager& mgr = gPipeline.mReflectionMapManager;
    LLRenderTarget& depth_rt = gPipeline.mAuxillaryRT.deferredScreen;
    if (mgr.mTexture.isNull() || !depth_rt.getDepth() || !gPipeline.mScreenTriangleVB || !program_ready() ||
        !ensure_cubes((S32)mgr.mTexture->getCount()))
    {
        return;
    }
    if (probe->mFSVisIndex != probe->mCubeIndex)
    {
        probe->mFSVisFaces = 0;
        probe->mFSVisIndex = probe->mCubeIndex;
    }

    LL_PROFILE_GPU_ZONE("probe visibility");
    gGL.flush();
    LLGLDepthTest depth(GL_FALSE, GL_FALSE);
    LLGLDisable blend(GL_BLEND);
    LLGLDisable cull(GL_CULL_FACE);

    static LLStaticHashedString sClip("fs_vis_clip");
    static LLStaticHashedString sSrc("fs_vis_src");
    sVisProgram.bind();
    const S32 channel = sVisProgram.enableTexture(LLShaderMgr::DEFERRED_DEPTH);
    if (channel > -1)
    {
        gGL.getTexUnit(channel)->bind(&depth_rt, true);
        // the face was drawn with this near clip and the default far clip of a snapshot (LLViewerCamera::setPerspective)
        sVisProgram.uniform2f(sClip, probe->getNearClip(), MAX_FAR_CLIP);
        sVisProgram.uniform4f(sSrc, (F32)depth_rt.getWidth(), (F32)depth_rt.getHeight(), 1.f / llmax(probe->mRadius, 0.01f), VIS_FAR);

        glBindFramebuffer(GL_FRAMEBUFFER, sVisFBO);
        glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, sVisTexture, 0, probe->mCubeIndex * 6 + (GLint)face);
        glViewport(0, 0, VIS_RES, VIS_RES);
        fsDrawScreenTriangle(gPipeline.mScreenTriangleVB);
        glBindFramebuffer(GL_FRAMEBUFFER, LLRenderTarget::sCurFBO);
        glViewport(0, 0, LLRenderTarget::sCurResX, LLRenderTarget::sCurResY);

        sVisProgram.disableTexture(LLShaderMgr::DEFERRED_DEPTH);
        probe->mFSVisFaces |= (U8)(1u << face);
    }
    sVisProgram.unbind();
}

void FSAutoProbes::bindForSampling(LLGLSLShader& shader)
{
    // A change of what the probes are placed or captured with places and captures them all anew
    const bool placement = placement_enabled();
    const bool visibility = visibility_strength() > 0.f;
    if (sLastKnown && (placement != sLastPlacement || visibility != sLastVisibility))
    {
        gPipeline.mReflectionMapManager.reset();
    }
    sLastKnown = true;
    sLastPlacement = placement;
    sLastVisibility = visibility;
    if (!visibility && sVisTexture)
    {
        release_cubes();
    }

    static LLStaticHashedString sAuto("fs_probe_auto");
    static LLStaticHashedString sVisMap("fs_probe_vis");
    const F32 vis = sVisTexture ? visibility_strength() : 0.f;
    if (sVisTexture)
    {
        glActiveTexture(GL_TEXTURE0 + VIS_UNIT);
        glBindTexture(GL_TEXTURE_CUBE_MAP_ARRAY, sVisTexture);
        glActiveTexture(GL_TEXTURE0 + gGL.getCurrentTexUnitIndex());
        shader.uniform1i(sVisMap, (GLint)VIS_UNIT);
    }
    // x: indoor tag strength, y: visibility strength, z: parallax (0 or 1), w: how far the point tested for
    // visibility is moved off its surface (m), so a probe's view grazing the surface still counts it seen
    shader.uniform4f(sAuto, interior_strength(), vis, (vis > 0.f && parallax_enabled()) ? 1.f : 0.f, 0.3f);
}

void FSAutoProbes::onHardReset(LLReflectionMap* probe)
{
    if (probe)
    {
        probe->mFSPlaced = false;
        probe->mFSPlacedBlind = false;
        probe->mFSNearClip = 0.f;
        probe->mFSVisFaces = 0;
        probe->mFSVisIndex = -1;
    }
}
