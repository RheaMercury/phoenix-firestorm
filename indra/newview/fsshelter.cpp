/**
 * @file fsshelter.cpp
 * @brief Weather: overhead shelter map, the depth of the static scene seen straight down around the camera
 *
 * $LicenseInfo:firstyear=2026:license=fsviewerlgpl$
 * Phoenix Firestorm Viewer Source Code
 * Copyright (C) 2026, Trish
 * Copyright (C) 2026, RheaMercury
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

#include "fsshelter.h"

#include "fsblocktimer.h"
#include "fsreversez.h"
#include "fsweather.h"
#include "fsweathermath.h"
#include "llagent.h"
#include "llcamera.h"
#include "llglslshader.h"
#include "llglstates.h"
#include "llrender.h"
#include "llvertexbuffer.h"
#include "llviewercamera.h"
#include "llviewercontrol.h"
#include "llviewerobjectlist.h"
#include "llviewerregion.h"
#include "llviewershadermgr.h"
#include "llvoavatarself.h"
#include "pipeline.h"

#include "glm/gtc/matrix_transform.hpp"
#include "glm/gtc/type_ptr.hpp"

#include <cmath>

extern bool gCubeSnapshot;

namespace
{
    // When the scene under the map may have changed: a second after the object count changed by enough (see
    // scene_changed), else this often
    constexpr F32 SCENE_CHANGED_REDRAW_S = 1.f;
    constexpr F32 SAFETY_REDRAW_S = 10.f;
    // Riding a moving linkset: redrawn once its root moved this far or turned this much (cos of half of about 1
    // degree: 0.5 m at the map's 30 m edge), at most RIDING_REDRAW_HZ times a second unless it moved RIDING_FAST_M
    constexpr F32 RIDING_MOVE_M = 0.05f;
    constexpr F32 RIDING_FAST_M = 0.5f;
    constexpr F32 RIDING_TURN_COS = 0.99996f;
    constexpr F32 RIDING_REDRAW_HZ = 15.f;

    LLTrace::BlockTimerStatHandle FTM_FS_SHELTER_MAP("FS Weather Shelter Map");

    // The object count moved far enough from the last draw's to count as a scene change: in a busy region objects
    // come and go at the edge of the draw distance all the time, and any change at all kept the redraws at their
    // short interval. A rez, a derez or a load after a teleport still counts.
    bool scene_changed(S32 objects, S32 drawn)
    {
        if (drawn < 0)
        {
            return true;
        }
        const S32 step = llmax(16, drawn / 100);
        return std::abs(objects - drawn) >= step;
    }
    // The lee map is baked again when the wind turned more than this (cos of about 1 degree: 0.2 m at the snow's 12 m
    // reach) or its slope changed by more than this share, at most every LEE_MIN_GAP_S (the drops lag the wind by no
    // more than that); a redraw or a switch between rain and snow bakes it at once
    constexpr F32 LEE_TURN_COS = 0.99985f;
    constexpr F32 LEE_SLOPE_SHARE = 0.02f;
    constexpr F32 LEE_MIN_GAP_S = 0.2f;
    constexpr F32 LEE_CALM = 1e-4f; // fs_lee_height's calm slope

    // fs_shelter_min_alpha of the stippling shadow alpha programs, 0 giving back the sun shadows' stipple.
    // During the pass: blended GLTF surfaces count whole from SHELTER_MIN_ALPHA (after the tint); the
    // alpha mask programs, which draw masked faces with their own cutoff, only lose the stipple
    // (LLPipeline::renderAlphaObjects raises it to SHELTER_MIN_ALPHA for the blended faces it draws).
    // Only the non-rigged programs: the pass draws no rigged batches.
    void set_shelter_min_alpha(bool on)
    {
        static LLStaticHashedString s_min_alpha("fs_shelter_min_alpha");
        const std::pair<LLGLSLShader*, F32> programs[] = {
            { &gDeferredShadowAlphaMaskProgram, fsweather::SHELTER_NO_STIPPLE },
            { &gDeferredShadowFullbrightAlphaMaskProgram, fsweather::SHELTER_NO_STIPPLE },
            { &gDeferredShadowGLTFAlphaBlendProgram, fsweather::SHELTER_MIN_ALPHA } };
        for (const auto& [program, value] : programs)
        {
            if (program->isComplete())
            {
                program->bind();
                program->uniform1f(s_min_alpha, on ? value : 0.f);
            }
        }
        // The leaves' alpha point sampled, 16 times finer than a map texel: a canopy stays whole in the map
        // (LLShaderMgr::loadShaderFile, fs_shelter_lod_bias), 0 giving back the sun shadows' filtering
        static LLStaticHashedString s_lod_bias("fs_shelter_lod_bias");
        for (LLGLSLShader* program : { &gDeferredShadowAlphaMaskProgram, &gDeferredShadowFullbrightAlphaMaskProgram,
                                       &gDeferredTreeShadowProgram, &gDeferredShadowGLTFAlphaMaskProgram })
        {
            if (program->isComplete())
            {
                program->bind();
                program->uniform1f(s_lod_bias, on ? -4.f : 0.f);
            }
        }
        LLGLSLShader::unbind();
    }
}

void FSShelterMap::want(bool on, const Params& p)
{
    mNear.mForce = true; // a user came or went (a feature switched on, the debug view): drawn at once
    if (on)
    {
        ++mUsers;
        mParams = p;
    }
    else if (mUsers > 0 && --mUsers == 0)
    {
        release();
    }
}

LLRenderTarget* FSShelterMap::target()
{
    return mNear.mValid && mNear.mOut.isComplete() ? &mNear.mOut : nullptr;
}

void FSShelterMap::releaseLayer(Layer& layer)
{
    layer.mPass[0].release();
    layer.mPass[1].release();
    layer.mOut.release();
    layer.mRows.release();
    layer.mRes = 0;
    layer.mValid = false;
    layer.mForce = true;
}

bool FSShelterMap::ensureLayer(Layer& layer, U32 res)
{
    if (layer.mRes == res && layer.mPass[0].isComplete() && layer.mPass[1].isComplete() && layer.mOut.isComplete() &&
        layer.mRows.isComplete())
    {
        return true;
    }
    releaseLayer(layer);
    // the two pass targets alike (24 bit depth, the foliage's top in red and green), so one copies into the other
    if (!layer.mPass[0].allocate(res, res, GL_RG32F, true) || !layer.mPass[1].allocate(res, res, GL_RG32F, true) ||
        !layer.mOut.allocate(res, res, GL_RGBA32F) ||
        !layer.mRows.allocate(res, res, GL_RG32F)) // the rows carry the lowest surface too (fsShelterCombineF.glsl)
    {
        releaseLayer(layer);
        return false;
    }
    layer.mRes = res;
    layer.mCur = 0;
    return true;
}

void FSShelterMap::release()
{
    releaseLayer(mNear);
    mLee.release();
    mLeeValid = false;
    releaseFar();
}

void FSShelterMap::releaseFar()
{
    releaseLayer(mFar);
}

F32 FSShelterMap::farReach()
{
    // by quality (FSWeatherQuality): 0 at low (no far map; the near roof map covers about 40 m), 100 m at medium,
    // 200 m at high
    const U32 quality = FSWeather::instance().quality();
    return quality >= 2 ? 200.f : (quality == 1 ? 100.f : 0.f);
}

FSShelterMap::EWork FSShelterMap::updateLayer(Layer& layer, const LLVector3& origin, U64 region, S32 objects, F32 size,
                                              F32 above, F32 below, F32 follow_m, F32 full_s, F32 band_s, F32 changed_s,
                                              bool force_full)
{
    static LLCachedControl<bool> scroll_on(gSavedSettings, "FSPerfShelterScroll", true);
    const U32 res = layer.mRes;
    const F32 texel = size / (F32)res;
    const F32 depth = llmax(above + below, 1.f);
    const S32 side = (S32)res;

    // A scene change starts a refresh: band by band with scrolling, whole without
    const bool scene = scene_changed(objects, layer.mDrawnObjects) && layer.mSinceScene.getElapsedTimeF32() >= changed_s;

    bool full = force_full || layer.mForce || !layer.mValid || region != layer.mDrawnRegion || size != layer.mSize ||
                depth != layer.mDepth || std::fabs(origin.mV[VZ] + above - layer.mTop) > 0.25f * above;
    if (!scroll_on && !full)
    {
        // as before: drawn whole once the camera moved follow_m, after a scene change, or on the safety timer
        const F32 dx = origin.mV[VX] - layer.mCentre.mV[VX];
        const F32 dy = origin.mV[VY] - layer.mCentre.mV[VY];
        full = scene || layer.mSinceFull.getElapsedTimeF32() >= full_s || std::fabs(dx) >= follow_m || std::fabs(dy) >= follow_m;
        if (!full)
        {
            return WORK_NONE;
        }
    }

    S32 shift_x = 0;
    S32 shift_y = 0;
    LLVector2 centre = layer.mCentre;
    if (!full)
    {
        centre = fsweather::shelterCentre(layer.mCentre, LLVector2(origin.mV[VX], origin.mV[VY]), texel, follow_m);
        shift_x = ll_round((centre.mV[VX] - layer.mCentre.mV[VX]) / texel);
        shift_y = ll_round((centre.mV[VY] - layer.mCentre.mV[VY]) / texel);
        if (std::abs(shift_x) >= side / 2 || std::abs(shift_y) >= side / 2)
        {
            full = true;
        }
        else
        {
            // exactly whole texels from the stored square, so the strips meet the copied part without a seam
            centre = LLVector2(layer.mCentre.mV[VX] + (F32)shift_x * texel, layer.mCentre.mV[VY] + (F32)shift_y * texel);
        }
    }

    if (full)
    {
        layer.mForce = false;
        layer.mDrawnRegion = region;
        layer.mDrawnObjects = objects;
        layer.mSize = size;
        layer.mDepth = depth;
        layer.mCentre = LLVector2(std::floor(origin.mV[VX] / texel + 0.5f) * texel, std::floor(origin.mV[VY] / texel + 0.5f) * texel);
        layer.mTop = origin.mV[VZ] + above;
        layer.mSinceFull.reset();
        layer.mSinceBand.reset();
        layer.mSinceScene.reset();
        layer.mFastBands = 0;
        const S32 all[1][4] = { { 0, 0, side, side } };
        drawRects(layer, layer.pass(), all, 1, true);
        layer.mValid = true;
        return WORK_FULL;
    }

    if (shift_x != 0 || shift_y != 0)
    {
        // the stored map shifted into the other pass target (new texel x holds stored texel x + shift), then the
        // strips the shift uncovered: a full height column where x was uncovered, then the rest of the rows where y was
        Layer& l = layer;
        LLRenderTarget& src = l.mPass[l.mCur];
        LLRenderTarget& dst = l.mPass[1 - l.mCur];
        {
            LLGLDisable no_scissor(GL_SCISSOR_TEST);
            LLGLDepthTest clear_depth(GL_TRUE, GL_TRUE, GL_ALWAYS);
            dst.bindTarget();
            gGL.setColorMask(true, true);
            glClearColor(1.f, 1.f, 1.f, 1.f);
            dst.clear();
            glClearColor(0.f, 0.f, 0.f, 0.f);
            dst.flush();
            const S32 x0 = llmax(shift_x, 0), x1 = side + llmin(shift_x, 0);
            const S32 y0 = llmax(shift_y, 0), y1 = side + llmin(shift_y, 0);
            dst.copyContents(src, x0, y0, x1, y1, x0 - shift_x, y0 - shift_y, x1 - shift_x, y1 - shift_y,
                             GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT, GL_NEAREST);
        }
        S32 strips[2][4];
        U32 count = 0;
        if (shift_x != 0)
        {
            const S32 x = shift_x > 0 ? side - shift_x : 0;
            strips[count][0] = x;
            strips[count][1] = 0;
            strips[count][2] = x + std::abs(shift_x);
            strips[count][3] = side;
            ++count;
        }
        if (shift_y != 0)
        {
            const S32 y = shift_y > 0 ? side - shift_y : 0;
            strips[count][0] = shift_x > 0 ? 0 : -shift_x;
            strips[count][1] = y;
            strips[count][2] = shift_x > 0 ? side - shift_x : side;
            strips[count][3] = y + std::abs(shift_y);
            ++count;
        }
        l.mCur = 1 - l.mCur;
        l.mCentre = centre;
        drawRects(l, l.pass(), strips, count, false);
        return WORK_SCROLL;
    }

    // The rolling refresh: a scene change starts a pass over all bands, one a frame; else one band every band_s
    constexpr U32 BANDS = 8;
    if (scene)
    {
        layer.mFastBands = BANDS;
        layer.mDrawnObjects = objects;
        layer.mSinceScene.reset();
    }
    if (layer.mFastBands == 0 && layer.mSinceBand.getElapsedTimeF32() < band_s)
    {
        return WORK_NONE;
    }
    if (layer.mFastBands > 0)
    {
        --layer.mFastBands;
    }
    layer.mSinceBand.reset();
    const U32 band = layer.mNextBand % BANDS;
    layer.mNextBand = band + 1;
    const S32 rect[1][4] = { { 0, (S32)(band * res / BANDS), side, (S32)((band + 1) * res / BANDS) } };
    drawRects(layer, layer.pass(), rect, 1, true);
    return WORK_BAND;
}

void FSShelterMap::render()
{
    static LLCachedControl<bool> debug(gSavedSettings, "FSWeatherShelterDebug", false);
    if (debug != mDebugUser)
    {
        mDebugUser = debug;
        want(mDebugUser); // so it can be looked at with the weather off
    }
    if (mUsers == 0 || gCubeSnapshot || !LLPipeline::sRenderDeferred)
    {
        if (!gCubeSnapshot)
        {
            fsweathersnap::note(fsweathersnap::ROOF_MAP, "not wanted", false);
        }
        return;
    }

    LL_PROFILE_ZONE_SCOPED_CATEGORY_PIPELINE;
    LL_PROFILE_GPU_ZONE("shelter map");

    // drawn, cleared and allocated (24 bit depth) as the shadow maps are
    FSReverseZ::StandardScope standard_depth;

    const U32 res = llclamp(mParams.resolution, 16U, 4096U);
    LLVertexBuffer* screen_tri = gPipeline.mScreenTriangleVB;
    if (!gFSShelterCombineProgram.isComplete() || !screen_tri)
    {
        fsweathersnap::note(fsweathersnap::ROOF_MAP, "combine program not complete", false);
        return;
    }
    if (mLee.isComplete() && mLee.getWidth() != res)
    {
        mLee.release();
        mLeeValid = false;
    }
    // the lee map holds agent z heights and -1e9 for none: 32 bit, as 16 bit floats can't keep the 5 cm bias
    if (!ensureLayer(mNear, res) || (!mLee.isComplete() && !mLee.allocate(res, res, GL_R32F)))
    {
        LL_WARNS_ONCE("FSWeather") << "Could not allocate the " << res << "x" << res << " shelter map" << LL_ENDL;
        release();
        fsweathersnap::note(fsweathersnap::ROOF_MAP, "allocation failed", false);
        return;
    }

    LLViewerCamera& camera = *LLViewerCamera::getInstance();
    const LLVector3 origin = camera.getOrigin();

    // A teleport or region crossing changes the region (and agent space with it): drawn whole at the new place.
    const U64 region = gAgent.getRegion() ? gAgent.getRegion()->getHandle() : 0;
    if (region != mFar.mDrawnRegion)
    {
        mFar.mValid = false; // agent space moved with the region: the far map is in the old one's until drawn again
    }
    // Riding a moving linkset (a bus, train, gondola): its roof moves with the camera, and a tall one stays in the
    // map (lldrawable.cpp), so the map is drawn whole while it moves, once the root moved RIDING_MOVE_M or turned
    // about a degree, at most RIDING_REDRAW_HZ times a second: a boat bobbing in place or an idling vehicle costs
    // nothing. Only a seated agent counts.
    bool ride_due = false;
    if (isAgentAvatarValid() && gAgentAvatarp->isSitting())
    {
        const LLViewerObject* seat = dynamic_cast<const LLViewerObject*>(gAgentAvatarp->getParent());
        const LLViewerObject* root = seat ? seat->getRootEdit() : nullptr;
        if (root && root->getVelocity().length() > fsweather::SHELTER_RIDDEN_MOVING_MPS)
        {
            const LLVector3 root_at = root->getPositionAgent();
            const LLQuaternion root_rot = root->getRotationRegion();
            const F32 moved_m = dist_vec(root_at, mRiddenAt);
            const bool moved = moved_m > RIDING_MOVE_M || std::fabs(dot(root_rot, mRiddenRot)) < RIDING_TURN_COS;
            // a fast vehicle moves past RIDING_FAST_M between capped draws: drawn at once then
            ride_due = moved && (moved_m > RIDING_FAST_M || mSinceRide.getElapsedTimeF32() >= 1.f / RIDING_REDRAW_HZ);
            if (ride_due)
            {
                mRiddenAt = root_at;
                mRiddenRot = root_rot;
                mSinceRide.reset();
            }
        }
    }

    // The scene under the map: there is no cheap signal for a prim that moved or changed, but objects arriving or
    // leaving (loading after a teleport, a rez, a derez) change the object count, which is free to read.
    const S32 objects = gObjectList.getNumObjects();
    const F32 size = llmax(mParams.size_m, 1.f);
    const EWork near_work = updateLayer(mNear, origin, region, objects, size, mParams.above_m, mParams.below_m, 4.f,
                                        SAFETY_REDRAW_S, SAFETY_REDRAW_S / 8.f, SCENE_CHANGED_REDRAW_S, ride_due);
    if (near_work != WORK_NONE)
    {
        ++mDrawSerial;
        mLeeValid = false; // baked again for the changed map below
        mStatFull[0] += near_work == WORK_FULL;
        mStatScroll[0] += near_work == WORK_SCROLL;
        mStatBand[0] += near_work == WORK_BAND;
        fsweathersnap::note(fsweathersnap::ROOF_MAP, near_work == WORK_FULL ? "redrawn" : near_work == WORK_SCROLL ? "scrolled"
                                                                                                              : "band refreshed", true);
    }
    else
    {
        fsweathersnap::note(fsweathersnap::ROOF_MAP, "held as drawn before", false);
    }
    updateLee(); // after a change, or the wind may have turned

    // The far map, in a frame the near map drew nothing heavy in (a band is light), unless riding
    const F32 reach = farReach();
    if (reach <= 0.5f * size)
    {
        if (mFar.mOut.isComplete() || mFar.mValid)
        {
            releaseFar(); // off, or no farther than the near map reaches
        }
    }
    else if (near_work == WORK_NONE || near_work == WORK_BAND || ride_due)
    {
        if (!ensureLayer(mFar, FAR_RES))
        {
            LL_WARNS_ONCE("FSWeather") << "Could not allocate the " << FAR_RES << "x" << FAR_RES
                                       << " far shelter map: the ground's weather stops at the near map" << LL_ENDL;
        }
        else
        {
            // hills far off rise and fall more than the near map's 60 m: a surface past the depth is left out (open
            // ground). It covers reach from the camera wherever the camera is within half of FAR_MOVE_M of its centre.
            constexpr F32 FAR_ABOVE_M = 100.f;
            constexpr F32 FAR_BELOW_M = 100.f;
            LL_PROFILE_GPU_ZONE("far shelter map");
            const EWork far_work = updateLayer(mFar, origin, region, objects, 2.f * (reach + FAR_MOVE_M), FAR_ABOVE_M, FAR_BELOW_M,
                                               0.5f * FAR_MOVE_M, FAR_SAFETY_REDRAW_S, FAR_SAFETY_REDRAW_S / 8.f,
                                               FAR_CHANGED_REDRAW_S, false);
            mStatFull[1] += far_work == WORK_FULL;
            mStatScroll[1] += far_work == WORK_SCROLL;
            mStatBand[1] += far_work == WORK_BAND;
        }
    }

    // FSWeatherShelterDebug: what the schedules did, every 10 s
    if (mDebugUser && mSinceStats.getElapsedTimeF32() >= 10.f)
    {
        LL_INFOS("FSWeather") << "Shelter maps, last " << llformat("%.0f", mSinceStats.getElapsedTimeF32()) << " s: near "
                              << mStatFull[0] << " full, " << mStatScroll[0] << " scrolls, " << mStatBand[0] << " bands, "
                              << llformat("%.1f", mStatTexels[0] / 1.0e6) << " M texels drawn; far " << mStatFull[1]
                              << " full, " << mStatScroll[1] << " scrolls, " << mStatBand[1] << " bands, "
                              << llformat("%.1f", mStatTexels[1] / 1.0e6) << " M texels drawn" << LL_ENDL;
        mStatFull[0] = mStatFull[1] = mStatScroll[0] = mStatScroll[1] = mStatBand[0] = mStatBand[1] = 0;
        mStatTexels[0] = mStatTexels[1] = 0;
        mSinceStats.reset();
    }
}

void FSShelterMap::drawRects(Layer& layer, LLRenderTarget& target, const S32 (*rects)[4], U32 count, bool clear)
{
    FS_RECORD_BLOCK_TIME(FTM_FS_SHELTER_MAP); // the near and far maps' draws, in the FSHitch and FSProfile lines
    LLViewerCamera& camera = *LLViewerCamera::getInstance();
    const F32 size = layer.mSize;
    const F32 depth_m = layer.mDepth;
    const F32 texel = size / (F32)layer.mRes;

    // straight down, +x east and +y north on the map
    const glm::vec3 eye(layer.mCentre.mV[VX], layer.mCentre.mV[VY], layer.mTop);
    const glm::mat4 view = glm::lookAt(eye, eye - glm::vec3(0.f, 0.f, 1.f), glm::vec3(0.f, 1.f, 0.f));
    layer.mWorldToMap = glm::ortho(-0.5f * size, 0.5f * size, -0.5f * size, 0.5f * size, 0.f, depth_m) * view;

    const glm::mat4 saved_view = get_current_modelview();
    const glm::mat4 saved_proj = get_current_projection();
    const glm::mat4 last_view = get_last_modelview();
    const glm::mat4 last_proj = get_last_projection();
    const LLViewerCamera::eCameraID saved_camera = LLViewerCamera::sCurCameraID;
    // the map's own viewport goes into gGLViewport below, which a target flushed with nothing bound under it restores
    S32 saved_viewport[4];
    memcpy(saved_viewport, gGLViewport, sizeof(saved_viewport));

    // No avatars, animesh bodies, water or rigged passes. Alpha blended surfaces are in whatever
    // RenderAlphaBlendShadows says.
    gPipeline.pushRenderTypeMask();
    gPipeline.andRenderTypeMask(LLPipeline::RENDER_TYPE_SIMPLE,
                                LLPipeline::RENDER_TYPE_ALPHA,
                                LLPipeline::RENDER_TYPE_ALPHA_PRE_WATER,
                                LLPipeline::RENDER_TYPE_ALPHA_POST_WATER,
                                LLPipeline::RENDER_TYPE_GRASS,
                                LLPipeline::RENDER_TYPE_GLTF_PBR,
                                LLPipeline::RENDER_TYPE_FULLBRIGHT,
                                LLPipeline::RENDER_TYPE_BUMP,
                                LLPipeline::RENDER_TYPE_VOLUME,
                                LLPipeline::RENDER_TYPE_TREE,
                                LLPipeline::RENDER_TYPE_TERRAIN,
                                LLPipeline::RENDER_TYPE_PASS_ALPHA,
                                LLPipeline::RENDER_TYPE_PASS_ALPHA_MASK,
                                LLPipeline::RENDER_TYPE_PASS_FULLBRIGHT_ALPHA_MASK,
                                LLPipeline::RENDER_TYPE_PASS_GRASS,
                                LLPipeline::RENDER_TYPE_PASS_SIMPLE,
                                LLPipeline::RENDER_TYPE_PASS_BUMP,
                                LLPipeline::RENDER_TYPE_PASS_FULLBRIGHT,
                                LLPipeline::RENDER_TYPE_PASS_SHINY,
                                LLPipeline::RENDER_TYPE_PASS_FULLBRIGHT_SHINY,
                                LLPipeline::RENDER_TYPE_PASS_MATERIAL,
                                LLPipeline::RENDER_TYPE_PASS_MATERIAL_ALPHA,
                                LLPipeline::RENDER_TYPE_PASS_MATERIAL_ALPHA_MASK,
                                LLPipeline::RENDER_TYPE_PASS_MATERIAL_ALPHA_EMISSIVE,
                                LLPipeline::RENDER_TYPE_PASS_SPECMAP,
                                LLPipeline::RENDER_TYPE_PASS_SPECMAP_BLEND,
                                LLPipeline::RENDER_TYPE_PASS_SPECMAP_MASK,
                                LLPipeline::RENDER_TYPE_PASS_SPECMAP_EMISSIVE,
                                LLPipeline::RENDER_TYPE_PASS_NORMMAP,
                                LLPipeline::RENDER_TYPE_PASS_NORMMAP_BLEND,
                                LLPipeline::RENDER_TYPE_PASS_NORMMAP_MASK,
                                LLPipeline::RENDER_TYPE_PASS_NORMMAP_EMISSIVE,
                                LLPipeline::RENDER_TYPE_PASS_NORMSPEC,
                                LLPipeline::RENDER_TYPE_PASS_NORMSPEC_BLEND,
                                LLPipeline::RENDER_TYPE_PASS_NORMSPEC_MASK,
                                LLPipeline::RENDER_TYPE_PASS_NORMSPEC_EMISSIVE,
                                LLPipeline::RENDER_TYPE_PASS_GLTF_PBR,
                                LLPipeline::RENDER_TYPE_PASS_GLTF_PBR_ALPHA_MASK,
                                LLPipeline::END_RENDER_TYPES);

    LLViewerCamera::sCurCameraID = LLViewerCamera::CAMERA_SHELTER;
    set_shelter_min_alpha(true);
    gGL.setColorMask(false, false);
    target.bindTarget();

    static LLCullResult result;
    for (U32 r = 0; r < count; ++r)
    {
        const S32 x0 = rects[r][0], y0 = rects[r][1], x1 = rects[r][2], y1 = rects[r][3];
        if (x1 <= x0 || y1 <= y0)
        {
            continue;
        }
        // the rectangle's own box: the same projection as the whole map's, cut to its texels, so its depths and
        // sample positions are the whole map's and it meets the rest without a seam; culled to that box alone
        const F32 left = -0.5f * size + (F32)x0 * texel;
        const F32 right = -0.5f * size + (F32)x1 * texel;
        const F32 bottom = -0.5f * size + (F32)y0 * texel;
        const F32 top = -0.5f * size + (F32)y1 * texel;
        const glm::mat4 proj = glm::ortho(left, right, bottom, top, 0.f, depth_m);
        LLCamera shelter_cam = camera;
        shelter_cam.setOriginAndLookAt(LLVector3(eye.x, eye.y, eye.z), LLVector3::y_axis, LLVector3(eye.x, eye.y, eye.z - 1.f));
        set_current_modelview(view);
        set_current_projection(proj);
        LLViewerCamera::updateFrustumPlanes(shelter_cam, false, false, true);

        gGLViewport[0] = x0;
        gGLViewport[1] = y0;
        gGLViewport[2] = x1 - x0;
        gGLViewport[3] = y1 - y0;
        glViewport(x0, y0, x1 - x0, y1 - y0);
        LLGLEnable scissor(GL_SCISSOR_TEST);
        glScissor(x0, y0, x1 - x0, y1 - y0);
        if (clear)
        {
            LLGLDepthTest clear_depth(GL_TRUE, GL_TRUE, GL_ALWAYS);
            gGL.setColorMask(true, true);
            glClearColor(1.f, 1.f, 1.f, 1.f); // the alpha tested casters' tops: none
            glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
            glClearColor(0.f, 0.f, 0.f, 0.f);
            gGL.setColorMask(false, false);
        }
        LLPipeline::sShelterRender = true;
        gPipeline.renderShadow(view, proj, shelter_cam, result, false, true);
        LLPipeline::sShelterRender = false;
        porous(false); // in case a section left it on
        mStatTexels[&layer == &mFar ? 1 : 0] += (U64)(x1 - x0) * (U64)(y1 - y0);
    }

    target.flush();
    memcpy(gGLViewport, saved_viewport, sizeof(saved_viewport)); // before the flushes below fall back to it

    combine(layer);

    set_shelter_min_alpha(false);
    gGL.setColorMask(true, true);
    LLViewerCamera::sCurCameraID = saved_camera;
    gPipeline.popRenderTypeMask();
    set_current_modelview(saved_view);
    set_current_projection(saved_proj);
    set_last_modelview(last_view);
    set_last_projection(last_proj);
    // the caller's viewport, whether or not a target was bound under the map's
    memcpy(gGLViewport, saved_viewport, sizeof(saved_viewport));
    if (!LLRenderTarget::getCurrentBoundTarget())
    {
        glViewport(gGLViewport[0], gGLViewport[1], gGLViewport[2], gGLViewport[3]);
    }
}

void FSShelterMap::combine(Layer& layer)
{
    // the combined map (fsShelterCombineF.glsl): the foliage tent along x into rows, then along y with the rest; the
    // whole map each time, as the tent reaches across a strip's edge (two full screen passes, cheap)
    LLGLSLShader& program = gFSShelterCombineProgram;
    LLVertexBuffer* screen_tri = gPipeline.mScreenTriangleVB;
    LLRenderTarget& target = layer.pass();
    static LLStaticHashedString s_depth("fs_shelter_depth");
    static LLStaticHashedString s_foliage("fs_shelter_foliage_top");
    static LLStaticHashedString s_rows("fs_shelter_rows");
    static LLStaticHashedString s_pass("fs_shelter_pass");
    static LLStaticHashedString s_depth_m("fs_shelter_depth_m");
    LLGLDepthTest depth(GL_FALSE, GL_FALSE);
    LLGLDisable blend(GL_BLEND);
    LLGLDisable scissor(GL_SCISSOR_TEST);
    gGL.setColorMask(true, true);
    program.bind();
    target.bindTexture(0, 0, LLTexUnit::TFO_POINT);
    program.uniform1i(s_foliage, 0);
    gGL.getTexUnit(1)->bind(&target, true);
    gGL.getTexUnit(1)->setTextureFilteringOption(LLTexUnit::TFO_POINT);
    program.uniform1i(s_depth, 1);
    program.uniform1i(s_rows, 2);
    program.uniform1f(s_depth_m, layer.mDepth); // metres per unit of depth
    screen_tri->setBuffer();
    for (S32 pass = 0; pass < 2; ++pass)
    {
        LLRenderTarget& dst = pass == 0 ? layer.mRows : layer.mOut;
        if (pass == 1)
        {
            layer.mRows.bindTexture(0, 2, LLTexUnit::TFO_POINT);
        }
        program.uniform1i(s_pass, pass);
        dst.bindTarget();
        screen_tri->drawArrays(LLRender::TRIANGLES, 0, 3);
        dst.flush();
    }
    gGL.getTexUnit(2)->unbind(LLTexUnit::TT_TEXTURE);
    gGL.getTexUnit(1)->unbind(LLTexUnit::TT_TEXTURE);
    gGL.getTexUnit(0)->unbind(LLTexUnit::TT_TEXTURE);
    program.unbind();
    gGL.getTexUnit(0)->activate();
}

bool FSShelterMap::bindFarUniforms(LLGLSLShader& shader, S32 unit, S32 fallback_unit)
{
    static LLStaticHashedString s_map("fs_shelter_far_map");
    static LLStaticHashedString s_mat("fs_shelter_far_mat");
    static LLStaticHashedString s_range("fs_shelter_far_range");
    if (shader.getUniformLocation(s_range) < 0)
    {
        return false; // the program has no far map reads
    }
    const bool room = unit >= 0 && unit < llmin(gGLManager.mNumTextureImageUnits, (S32)LL_NUM_TEXTURE_LAYERS);
    if (!room || !farValid() || farReach() <= 0.f)
    {
        if (fallback_unit >= 0)
        {
            shader.uniform1i(s_map, fallback_unit);
        }
        shader.uniform2f(s_range, 0.f, 0.f);
        return false;
    }
    shader.uniform1i(s_map, unit);
    LLTexUnit* tex_unit = gGL.getTexUnit(unit);
    tex_unit->bind(&mFar.mOut);
    tex_unit->setTextureFilteringOption(LLTexUnit::TFO_POINT); // depths, as the near map's
    tex_unit->setTextureAddressMode(LLTexUnit::TAM_CLAMP);
    gGL.getTexUnit(0)->activate();
    shader.uniformMatrix4fv(s_mat, 1, GL_FALSE, glm::value_ptr(mFar.mWorldToMap));
    shader.uniform2f(s_range, mFar.mTop, mFar.mDepth);
    return true;
}

void FSShelterMap::updateLee()
{
    LLGLSLShader& program = gFSShelterLeeProgram;
    LLVertexBuffer* screen_tri = gPipeline.mScreenTriangleVB;
    if (!mNear.mValid || !mNear.mOut.isComplete() || !mLee.isComplete() || !program.isComplete() || !screen_tri)
    {
        mLeeValid = false; // the consumers march the map themselves
        return;
    }

    // the wind as the drops and the snow memory take it this frame (fsprecipitation.cpp, fssnowmemory.cpp)
    bool snow = false;
    LLVector2 dir(0.f, 0.f);
    F32 slope = 0.f;
    if (FSWeather::instanceExists())
    {
        const FSWeather& weather = FSWeather::instance();
        const LLVector2& velocity = weather.wind().velocity;
        const F32 speed = velocity.length();
        snow = weather.slowFall(); // dust and drizzle drift as slowly as snow (fsprecipitation.cpp)
        dir = speed > 1e-4f ? velocity * (1.f / speed) : LLVector2(0.f, 0.f);
        slope = fsweather::windSlope(speed, snow);
    }
    const bool calm = slope < LEE_CALM;
    const bool was_calm = mLeeSlope < LEE_CALM;
    bool stale = !mLeeValid || snow != mLeeSnow || calm != was_calm;
    if (!stale && !calm && mSinceLee.getElapsedTimeF32() >= LEE_MIN_GAP_S)
    {
        stale = dir * mLeeDir < LEE_TURN_COS || std::fabs(slope - mLeeSlope) > LEE_SLOPE_SHARE * mLeeSlope;
    }
    if (!stale)
    {
        return;
    }

    LL_PROFILE_ZONE_SCOPED_CATEGORY_PIPELINE;
    LL_PROFILE_GPU_ZONE("shelter lee");
    static LLStaticHashedString s_wind("fs_lee_wind");

    gGL.flush();
    LLGLDepthTest depth(GL_FALSE, GL_FALSE);
    LLGLDisable blend(GL_BLEND);
    LLGLDisable cull(GL_CULL_FACE);
    LLGLDisable scissor(GL_SCISSOR_TEST);
    gGL.setColorMask(true, true);
    program.bind();
    bindUniforms(program, 0); // the map just drawn
    program.uniform4f(s_wind, dir.mV[VX], dir.mV[VY], slope, snow ? 1.f : 0.f);
    mLee.bindTarget();
    screen_tri->setBuffer();
    screen_tri->drawArrays(LLRender::TRIANGLES, 0, 3);
    mLee.flush();
    gGL.getTexUnit(0)->unbind(LLTexUnit::TT_TEXTURE);
    program.unbind();

    mLeeValid = true;
    mLeeSnow = snow;
    mLeeDir = dir;
    mLeeSlope = slope;
    mSinceLee.reset();
}

bool FSShelterMap::bindLee(LLGLSLShader& shader, S32 unit, bool snow)
{
    static LLStaticHashedString s_lee("fs_shelter_lee");
    static LLStaticHashedString s_has("fs_has_lee");
    if (unit < 0 || unit >= llmin(gGLManager.mNumTextureImageUnits, (S32)LL_NUM_TEXTURE_LAYERS))
    {
        shader.uniform1i(s_has, 0);
        return false;
    }
    shader.uniform1i(s_lee, unit); // always its own unit, so the sampler never shares one with another sampler
    const bool ok = mNear.mValid && mLeeValid && mLee.isComplete() && mNear.mOut.isComplete() && mLeeSnow == snow;
    shader.uniform1i(s_has, ok ? 1 : 0);
    if (ok)
    {
        LLTexUnit* tex_unit = gGL.getTexUnit(unit);
        tex_unit->bind(&mLee);
        tex_unit->setTextureFilteringOption(LLTexUnit::TFO_POINT); // heights, nearest as the march read them
        tex_unit->setTextureAddressMode(LLTexUnit::TAM_CLAMP);
        gGL.getTexUnit(0)->activate();
    }
    return ok;
}

bool FSShelterMap::bindUniforms(LLGLSLShader& shader, S32 unit)
{
    static LLStaticHashedString s_map("fs_shelter_map");
    static LLStaticHashedString s_mat("fs_shelter_mat");
    static LLStaticHashedString s_range("fs_shelter_range");

    if (unit < 0)
    {
        unit = shader.mActiveTextureChannels;
    }
    if (unit >= llmin(gGLManager.mNumTextureImageUnits, (S32)LL_NUM_TEXTURE_LAYERS))
    {
        LL_WARNS_ONCE("FSWeather") << "No texture unit left in " << shader.mName << " for the shelter map" << LL_ENDL;
        shader.uniform2f(s_range, 0.f, 0.f);
        return false;
    }
    // always its own unit, so the sampler never shares one with another sampler
    shader.uniform1i(s_map, unit);
    LLRenderTarget* map = target();
    if (!map)
    {
        shader.uniform2f(s_range, 0.f, 0.f);
        return true;
    }

    LLTexUnit* tex_unit = gGL.getTexUnit(unit);
    tex_unit->bind(map);
    tex_unit->setTextureFilteringOption(LLTexUnit::TFO_POINT); // depths, not to be blended across a roof's edge
    tex_unit->setTextureAddressMode(LLTexUnit::TAM_CLAMP);
    gGL.getTexUnit(0)->activate();

    shader.uniformMatrix4fv(s_mat, 1, GL_FALSE, glm::value_ptr(mNear.mWorldToMap));
    shader.uniform2f(s_range, mNear.mTop, mNear.mDepth);
    return true;
}

void FSShelterMap::drawDebug(LLRenderTarget* dst, LLVertexBuffer* screen_tri)
{
    static LLCachedControl<bool> debug(gSavedSettings, "FSWeatherShelterDebug", false);
    static LLStaticHashedString s_mip("mipLevel");
    LLRenderTarget* map = target();
    LLGLSLShader& shader = gDeferredBufferVisualProgram;
    if (!debug || !map || !dst || !screen_tri || !shader.isComplete())
    {
        return;
    }
    const S32 side = (S32)llmin(dst->getWidth(), dst->getHeight()) / 3;
    if (side < 16)
    {
        return;
    }
    LL_PROFILE_GPU_ZONE("shelter map debug");

    LLGLDepthTest depth(GL_FALSE, GL_FALSE);
    LLGLDisable blend(GL_BLEND);
    dst->bindTarget();
    glViewport((S32)dst->getWidth() - side - 8, 8, side, side);
    shader.bind();
    shader.bindTexture(LLShaderMgr::DEFERRED_DIFFUSE, map, false, LLTexUnit::TFO_POINT);
    shader.uniform1f(s_mip, 0.f);
    screen_tri->setBuffer();
    screen_tri->drawArrays(LLRender::TRIANGLES, 0, 3);
    shader.unbindTexture(LLShaderMgr::DEFERRED_DIFFUSE);
    shader.unbind();
    dst->flush();
}

void FSShelterMap::porous(bool on)
{
    if (on == (mPorousDepth != nullptr) || (on && !LLPipeline::sShelterRender))
    {
        return;
    }
    gGL.flush();
    if (on)
    {
        // tested against the solid depth, writing none: the nearest foliage top wins in the colour
        mPorousDepth = std::make_unique<LLGLDepthTest>(GL_TRUE, GL_FALSE, GL_LESS);
        mPorousBlend = std::make_unique<LLGLEnable>(GL_BLEND);
        glBlendEquationSeparate(GL_MIN, GL_MIN);
        gGL.setColorMask(true, false);
    }
    else
    {
        gGL.setColorMask(false, false);
        glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD); // what the rest of the viewer expects
        mPorousBlend.reset();
        mPorousDepth.reset();
    }
}
