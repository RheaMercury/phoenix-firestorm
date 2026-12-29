/**
 * @file fsopenseafront.cpp
 * @brief Weather: open sea front (FSWeatherOpenSeaFront), a fog bank over open sea where a sim has no neighbour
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

#include "fsrender/environment/fsopenseafront.h"
#include "fsstatslog.h"

#include "fsprecipitation.h" // hazeView, the G-buffer's camera
#include "fsreversez.h"
#include "fsweather.h"
#include "llagent.h"
#include "llagentcamera.h"
#include "llenvironment.h"
#include "llgl.h"
#include "llglslshader.h"
#include "llglstates.h"
#include "llrender.h"
#include "llvertexbuffer.h"
#include "llviewercamera.h"
#include "llviewercontrol.h"
#include "llviewerregion.h"
#include "llviewershadermgr.h"
#include "llworld.h"
#include "llworldmap.h"
#include "pipeline.h"

#include "glm/gtc/type_ptr.hpp"

#include <algorithm>
#include <cmath>
#include <tuple>
#include <utility>

namespace
{
    constexpr F64 MAP_M = fsweather::SEA_MAP_CELLS * (F64)fsweather::SEA_CELL_M;
    constexpr F32 LOOK_UP_INTERVAL = 1.f;
    constexpr F32 REQUEST_INTERVAL = 60.f; // LLWorldMap asks again for the same sims no sooner than this
    constexpr F32 REFRESH_INTERVAL = 300.f; // once answered: for lost answers and sims that came or went
    constexpr F64 JUMP_M = 1000.0;         // the camera moving this far over the map in a frame is an arrival
    constexpr F32 DRIFT_WRAP_M = fsweather::SEA_NOISE_M;
    constexpr F32 SKY_M = 3000.f;          // where the shader ends the sky's rays
    constexpr F32 RAGGED = 1.3f;           // the shader raises the bank's top by up to this factor
    constexpr S32 BAND_ROWS = 33;
}

void FSOpenSeaFront::clear()
{
    mSims.clear();
    mTarget.clear();
    mShown.clear();
    mDirty = false;
    mAnswered = false;
    mArrival.reset();
    mStorm = 0.f;
    mHalf.release();
}

void FSOpenSeaFront::lookUpSims(const LLVector3d& camera, bool arrived)
{
    LLWorldMap* world_map = LLWorldMap::getInstance();
    const F64 corner_x = fsweather::seaMapCorner(camera.mdV[VX]);
    const F64 corner_y = fsweather::seaMapCorner(camera.mdV[VY]);
    const bool moved = arrived || corner_x != mCornerX || corner_y != mCornerY;

    const bool answered = world_map->simInfoFromHandle(gAgent.getRegion()->getHandle()) != nullptr;
    // Only the World Map window asks the grid for its sims, so ask here
    if (moved || mSinceRequest >= (answered ? REFRESH_INTERVAL : REQUEST_INTERVAL))
    {
        mSinceRequest = 0.f;
        world_map->updateRegions((S32)std::floor(corner_x / REGION_WIDTH_METERS), (S32)std::floor(corner_y / REGION_WIDTH_METERS),
                                 (S32)std::floor((corner_x + MAP_M) / REGION_WIDTH_METERS), (S32)std::floor((corner_y + MAP_M) / REGION_WIDTH_METERS));
    }

    std::vector<fsweather::SimRect> loaded;
    std::vector<fsweather::SimRect> on_map;
    const auto add = [&](std::vector<fsweather::SimRect>& to, const LLVector3d& origin, F64 size_x, F64 size_y)
    {
        // a sim a little outside the map still clears the fog inside it
        const F64 reach = fsweather::SEA_CAP_M;
        if (origin.mdV[VX] < corner_x + MAP_M + reach && origin.mdV[VX] + size_x > corner_x - reach &&
            origin.mdV[VY] < corner_y + MAP_M + reach && origin.mdV[VY] + size_y > corner_y - reach)
        {
            to.push_back({ origin.mdV[VX], origin.mdV[VY], size_x, size_y });
        }
    };
    for (const LLViewerRegion* region : LLWorld::getInstance()->getRegionList())
    {
        add(loaded, region->getOriginGlobal(), region->getWidth(), region->getWidth());
    }
    for (const auto& [handle, info] : world_map->getRegionMap())
    {
        if (!info->isDown())
        {
            add(on_map, info->getGlobalOrigin(), info->getSizeX() ? info->getSizeX() : REGION_WIDTH_METERS,
                info->getSizeY() ? info->getSizeY() : REGION_WIDTH_METERS);
        }
    }
    std::vector<fsweather::SimRect> sims = fsweather::joinedSims(loaded, std::move(on_map));
    std::sort(sims.begin(), sims.end(), [](const fsweather::SimRect& a, const fsweather::SimRect& b)
              { return std::tie(a.x, a.y, a.size_x, a.size_y) < std::tie(b.x, b.y, b.size_x, b.size_y); });
    sims.erase(std::unique(sims.begin(), sims.end()), sims.end());

    if (!moved && answered == mAnswered && sims == mSims)
    {
        return;
    }
    mAnswered = answered;
    if (sims != mSims)
    {
        mArrival.simsChanged();
        mSims.swap(sims);
    }
    fsweather::seaDistanceMap(mSims, corner_x, corner_y, mTarget);
    if (arrived || mShown.empty())
    {
        mShown = mTarget;
    }
    else if (moved)
    {
        fsweather::shiftSeaMap(mShown, mTarget, std::llround((corner_x - mCornerX) / fsweather::SEA_CELL_M),
                               std::llround((corner_y - mCornerY) / fsweather::SEA_CELL_M));
    }
    mCornerX = corner_x;
    mCornerY = corner_y;
    mDirty = true;

    const auto open = std::count_if(mTarget.begin(), mTarget.end(), [](F32 d) { return d > fsweather::SEA_CLEAR_M; });
    FS_STATS("FSOpenSeaFront") << mSims.size() << " sims, " << 100 * open / (S64)mTarget.size() << " % open sea, the grid has "
                               << (mAnswered ? "answered" : "not answered") << LL_ENDL;
}

void FSOpenSeaFront::update(F32 dt)
{
    static LLCachedControl<bool> enabled(gSavedSettings, "FSWeatherOpenSeaFront", false);
    const LLAgent::ETeleportState teleport = gAgent.getTeleportState();
    // a move inside the sim keeps the bank; a long one is caught by JUMP_M
    if (!enabled || !gAgent.getRegion() || (teleport != LLAgent::TELEPORT_NONE && teleport != LLAgent::TELEPORT_LOCAL))
    {
        if (!mShown.empty())
        {
            clear();
        }
        return;
    }
    const LLVector3d camera = gAgentCamera.getCameraPositionGlobal();
    // level: the map has no heights, and a skybox may be further up than that over the same sim
    if (!mShown.empty() && std::hypot(camera.mdV[VX] - mLastCamera.mdV[VX], camera.mdV[VY] - mLastCamera.mdV[VY]) > JUMP_M)
    {
        clear();
    }
    mLastCamera = camera;

    const bool arrived = mShown.empty();
    mSinceLookUp += dt;
    mSinceRequest += dt;
    if (arrived || mSinceLookUp >= LOOK_UP_INTERVAL)
    {
        mSinceLookUp = 0.f;
        lookUpSims(camera, arrived);
    }

    mDirty = fsweather::easeSeaMap(mShown, mTarget, dt) || mDirty;
    mArrival.step(dt, mAnswered);

    const FSWeather& weather = FSWeather::instance();
    const bool storm = weather.showing() && (weather.kind() == FSWeather::Kind::Rain || weather.sleet() || weather.hail());
    mStorm = fsweather::frontStormStep(mStorm, storm ? fsweather::stormRain(weather.amount(), false) : 0.f, dt);

    // the bank is far off and huge: it moves at a third of the wind near the ground
    mDrift += weather.showing() ? weather.wind().velocity * (dt / 3.f) : LLVector2(1.f, 0.4f) * dt;
    mDrift.mV[VX] = std::fmod(mDrift.mV[VX], DRIFT_WRAP_M);
    mDrift.mV[VY] = std::fmod(mDrift.mV[VY], DRIFT_WRAP_M);
}

// Makes the textures and uploads the sea map when it changed, on texture unit 0
void FSOpenSeaFront::ensureTextures()
{
    if (mTexture && mNoiseTexture && mVolumeTexture && !mDirty)
    {
        return;
    }
    // an unpack buffer left bound (texture streaming) would turn a data pointer into an offset
    GLint unpack_buffer = 0;
    glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &unpack_buffer);
    if (unpack_buffer)
    {
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    }
    LLTexUnit* unit = gGL.getTexUnit(0);
    unit->activate();
    const auto create = [unit](U32& texture, GLint format, S32 side, GLenum channels, GLenum type, const void* data, GLint wrap)
    {
        glGenTextures(1, &texture);
        unit->bindManual(LLTexUnit::TT_TEXTURE, texture);
        glTexImage2D(GL_TEXTURE_2D, 0, format, side, side, 0, channels, type, data);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrap);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrap);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    };
    if (!mNoiseTexture)
    {
        const std::vector<U16> noise = fsweather::seaFrontNoise();
        create(mNoiseTexture, GL_RGBA16, fsweather::SEA_NOISE_TEXELS, GL_RGBA, GL_UNSIGNED_SHORT, noise.data(), GL_REPEAT);
    }
    if (!mVolumeTexture)
    {
        const std::vector<U8> volume = fsweather::seaFrontVolume();
        constexpr S32 side = fsweather::SEA_VOLUME_TEXELS;
        glGenTextures(1, &mVolumeTexture);
        unit->bindManual(LLTexUnit::TT_TEXTURE_3D, mVolumeTexture);
        glTexImage3D(GL_TEXTURE_3D, 0, GL_RG8, side, side, side, 0, GL_RG, GL_UNSIGNED_BYTE, volume.data());
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        for (const GLenum axis : { GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T, GL_TEXTURE_WRAP_R })
        {
            glTexParameteri(GL_TEXTURE_3D, axis, GL_REPEAT);
        }
        glGenerateMipmap(GL_TEXTURE_3D);
        unit->unbind(LLTexUnit::TT_TEXTURE_3D);
    }
    if (!mTexture)
    {
        create(mTexture, GL_R16F, fsweather::SEA_MAP_CELLS, GL_RED, GL_FLOAT, mShown.data(), GL_CLAMP_TO_EDGE);
    }
    else if (mDirty)
    {
        unit->bindManual(LLTexUnit::TT_TEXTURE, mTexture);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, fsweather::SEA_MAP_CELLS, fsweather::SEA_MAP_CELLS, GL_RED, GL_FLOAT, mShown.data());
    }
    mDirty = false;
    unit->unbind(LLTexUnit::TT_TEXTURE);
    if (unpack_buffer)
    {
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, (GLuint)unpack_buffer);
    }
}

void FSOpenSeaFront::render(bool alpha_writes_after)
{
    LLGLSLShader& shader = gFSOpenSeaFrontProgram;
    LLGLSLShader& march = gFSOpenSeaFrontMarchProgram;
    LLViewerRegion* region = gAgent.getRegion();
    if (mShown.empty() || mArrival.fade <= 0.f || !region || !FSPrecipitation::hazeView() ||
        gPipeline.mRT != &gPipeline.mMainRT || !shader.isComplete() || !march.isComplete() || gPipeline.mScreenTriangleVB.isNull())
    {
        return;
    }
    const LLVector3 cam_agent = LLViewerCamera::getInstance()->getOrigin();
    const F32 height = llmax(cam_agent.mV[VZ] - region->getWaterHeight(), 0.f);
    const F32 fade = mArrival.fade * fsweather::bankHeightFade(height);
    if (fade <= 0.f)
    {
        return;
    }

    // as the scene was drawn: the G-buffer's camera, as the rain's haze (FSPrecipitation::renderHaze)
    const FSPrecipitation::SceneCameraScope scene_camera("open sea front");
    const glm::mat3 view_to_agent = glm::transpose(glm::mat3(get_current_modelview()));
    const glm::mat4 inv_proj = glm::inverse(FSReverseZ::rasterProjection(get_current_projection()));

    // The view's rays, rows from the bottom up, left to right: their elevations, and how wide they fan out seen from above
    const glm::vec3 ahead = view_to_agent * glm::vec3(0.f, 0.f, -1.f);
    LLVector2 look(ahead.x, ahead.y);
    F32 cos_half = -1.f;
    if (std::abs(ahead.z) < 0.7071f)
    {
        look.normVec();
        cos_half = 1.f;
    }
    std::vector<F32> sines((size_t)(BAND_ROWS * 3));
    for (S32 i = 0; i < BAND_ROWS * 3; ++i)
    {
        // z 0.5 lies inside the depth range of either projection
        const glm::vec4 p = inv_proj * glm::vec4((F32)(i % 3 - 1), 2.f * (F32)(i / 3) / (F32)(BAND_ROWS - 1) - 1.f, 0.5f, 1.f);
        const glm::vec3 ray = view_to_agent * glm::normalize(glm::vec3(p) / p.w);
        sines[(size_t)i] = ray.z;
        if (cos_half > -1.f)
        {
            const F32 level = std::sqrt(ray.x * ray.x + ray.y * ray.y);
            cos_half = std::abs(ray.z) > 0.98f ? -1.f : llmin(cos_half, (ray.x * look.mV[VX] + ray.y * look.mV[VY]) / level);
        }
    }
    if (cos_half > -1.f)
    {
        cos_half = std::cos(llmin(std::acos(llclamp(cos_half, -1.f, 1.f)) + 5.f * DEG_TO_RAD, F_PI));
    }

    const LLVector3d cam_global = gAgent.getPosGlobalFromAgent(cam_agent);
    const LLVector2 cam_map((F32)(cam_global.mdV[VX] - mCornerX), (F32)(cam_global.mdV[VY] - mCornerY));
    const F32 draw_distance = LLViewerCamera::getInstance()->getFar();
    F32 mist_near = fsweather::nearestOpenSea(mShown, cam_map, look, cos_half, fsweather::SEA_CLEAR_M);
    if (mist_near < 0.f)
    {
        return; // sims all round in view
    }
    F32 bank_near = fsweather::nearestOpenSea(mShown, cam_map, look, cos_half, fsweather::SEA_BANK_M);
    const F32 closing = 0.6f * draw_distance; // where the closing part begins
    mist_near = llmin(mist_near, closing);
    bank_near = bank_near < 0.f ? closing : llmin(bank_near, closing);
    const F32 top = fsweather::bankTop(mStorm);
    F32 y0 = 0.f;
    F32 y1 = 1.f;
    const fsweather::Elevations shown = { fsweather::bankElevations(height, RAGGED * top, mist_near, SKY_M).lo,
                                          fsweather::bankElevations(height, RAGGED * top, bank_near, SKY_M).hi };
    if (!fsweather::bandRows(sines, BAND_ROWS, shown, y0, y1))
    {
        return;
    }

    LL_PROFILE_ZONE_SCOPED_CATEGORY_PIPELINE;
    LL_PROFILE_GPU_ZONE("open sea front");

    const S32 width = (S32)gPipeline.mRT->screen.getWidth();
    const S32 rows = (S32)gPipeline.mRT->screen.getHeight();
    const S32 bottom = llmax((S32)std::floor(y0 * (F32)rows), 0);
    const S32 above = llmin((S32)std::ceil(y1 * (F32)rows), rows); // the first row over the strip
    if (above <= bottom)
    {
        return;
    }
    // units of their own, past the programs'
    if (llmax(shader.mActiveTextureChannels, march.mActiveTextureChannels) + 3 >=
        llmin(gGLManager.mNumTextureImageUnits, (S32)LL_NUM_TEXTURE_LAYERS))
    {
        LL_WARNS_ONCE("FSOpenSeaFront") << "No texture units left in " << shader.mName << LL_ENDL;
        return;
    }
    if (!mHalf.allocate((U32)(width + 1) / 2, (U32)(rows + 1) / 2, GL_RGBA16F))
    {
        LL_WARNS_ONCE("FSOpenSeaFront") << "No memory for the fog bank" << LL_ENDL;
        return;
    }
    ensureTextures();

    static LLStaticHashedString s_map("fs_sea_map");
    static LLStaticHashedString s_noise_map("fs_front_noise_map");
    static LLStaticHashedString s_volume("fs_front_volume");
    static LLStaticHashedString s_half("fs_front_half");
    static LLStaticHashedString s_inv_proj("fs_inv_proj");
    static LLStaticHashedString s_view_to_agent("fs_view_to_agent");
    static LLStaticHashedString s_cam("fs_front_cam");
    static LLStaticHashedString s_front("fs_front");
    static LLStaticHashedString s_mist("fs_front_mist");
    static LLStaticHashedString s_noise("fs_front_noise");

    // One of the two passes, over count rows from first up. half: what the first pass left, for the second
    const auto draw = [&](LLGLSLShader& pass, LLRenderTarget* half, S32 first, S32 count)
    {
        const S32 map_unit = pass.mActiveTextureChannels;
        const S32 noise_unit = map_unit + 1;
        const S32 volume_unit = map_unit + 2;
        const S32 half_unit = map_unit + 3;
        gPipeline.bindDeferredShader(pass); // scene depth, screen size, sun and moon directions
        pass.uniform1i(s_map, map_unit);
        pass.uniform1i(s_noise_map, noise_unit);
        pass.uniform1i(s_volume, volume_unit);
        gGL.getTexUnit(map_unit)->bindManual(LLTexUnit::TT_TEXTURE, mTexture);
        gGL.getTexUnit(noise_unit)->bindManual(LLTexUnit::TT_TEXTURE, mNoiseTexture);
        gGL.getTexUnit(volume_unit)->bindManual(LLTexUnit::TT_TEXTURE_3D, mVolumeTexture);
        if (half)
        {
            pass.uniform1i(s_half, half_unit);
            half->bindTexture(0, half_unit, LLTexUnit::TFO_POINT);
        }
        gGL.getTexUnit(0)->activate();
        pass.uniform1i(LLShaderMgr::SUN_UP_FACTOR, LLEnvironment::instance().getIsSunUp() ? 1 : 0);
        pass.uniformMatrix4fv(s_inv_proj, 1, GL_FALSE, glm::value_ptr(inv_proj));
        const glm::mat4 to_agent(view_to_agent);
        pass.uniformMatrix4fv(s_view_to_agent, 1, GL_FALSE, glm::value_ptr(to_agent));
        pass.uniform3f(s_cam, cam_map.mV[VX], cam_map.mV[VY], height);
        pass.uniform4f(s_front, top, mStorm, fade, draw_distance);
        pass.uniform1f(s_mist, fsweather::mistStrength(height, RAGGED * top));
        pass.uniform2f(s_noise, (F32)std::fmod(cam_global.mdV[VX] - mDrift.mV[VX], (F64)DRIFT_WRAP_M),
                       (F32)std::fmod(cam_global.mdV[VY] - mDrift.mV[VY], (F64)DRIFT_WRAP_M));
        if (half)
        {
            fs_bind_flash(pass, true);
        }

        LLGLEnable scissor(GL_SCISSOR_TEST);
        glScissor(0, first, width, count);
        gPipeline.mScreenTriangleVB->setBuffer();
        gPipeline.mScreenTriangleVB->drawArrays(LLRender::TRIANGLES, 0, 3);
        gGL.getTexUnit(map_unit)->unbind(LLTexUnit::TT_TEXTURE);
        gGL.getTexUnit(noise_unit)->unbind(LLTexUnit::TT_TEXTURE);
        gGL.getTexUnit(volume_unit)->unbind(LLTexUnit::TT_TEXTURE_3D);
        if (half)
        {
            gGL.getTexUnit(half_unit)->unbind(LLTexUnit::TT_TEXTURE);
        }
        gGL.getTexUnit(0)->activate();
        gPipeline.unbindDeferredShader(pass);
    };

    LLGLDepthTest depth(GL_FALSE, GL_FALSE);
    LLGLDisable cull(GL_CULL_FACE);
    // the screen's alpha is glow: the bank dims it as it dims the colour, as the rain's haze does
    gGL.setColorMask(true, true);
    {
        // the march, with the row over the strip's last, which the second pass also reads
        LLGLDisable blend(GL_BLEND);
        mHalf.bindTarget();
        draw(march, nullptr, bottom / 2, (above - 1) / 2 + 2 - bottom / 2);
        mHalf.flush();
    }
    {
        LLGLEnable blend(GL_BLEND);
        gGL.blendFunc(LLRender::BF_SOURCE_ALPHA, LLRender::BF_ONE_MINUS_SOURCE_ALPHA,
                      LLRender::BF_ZERO, LLRender::BF_ONE_MINUS_SOURCE_ALPHA);
        draw(shader, &mHalf, bottom, above - bottom);
    }
    gGL.setSceneBlendType(LLRender::BT_ALPHA);
    gGL.setColorMask(true, alpha_writes_after);
}

void FSOpenSeaFront::release()
{
    if (!instanceExists())
    {
        return;
    }
    FSOpenSeaFront& front = instance();
    front.mHalf.release();
    for (U32* texture : { &front.mTexture, &front.mNoiseTexture, &front.mVolumeTexture })
    {
        if (*texture)
        {
            glDeleteTextures(1, texture);
            *texture = 0;
        }
    }
}
