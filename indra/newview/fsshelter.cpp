/**
 * @file fsshelter.cpp
 * @brief Weather: overhead shelter map, the depth of the static scene seen straight down around the camera
 *
 * $LicenseInfo:firstyear=2026:license=fsviewerlgpl$
 * Phoenix Firestorm Viewer Source Code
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

#include "fsshelter.h"

#include "fsreversez.h"
#include "fsweathermath.h"
#include "llagent.h"
#include "llcamera.h"
#include "llglslshader.h"
#include "llglstates.h"
#include "llrender.h"
#include "llvertexbuffer.h"
#include "llviewercamera.h"
#include "llviewercontrol.h"
#include "llviewerregion.h"
#include "llviewershadermgr.h"
#include "llvoavatarself.h"
#include "pipeline.h"

#include "glm/gtc/matrix_transform.hpp"
#include "glm/gtc/type_ptr.hpp"

extern bool gCubeSnapshot;

namespace
{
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
    mForce = true; // a user came or went (a feature switched on, the debug view): drawn at once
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
    return mValid && mOut.isComplete() ? &mOut : nullptr;
}

void FSShelterMap::release()
{
    mTarget.release();
    mOut.release();
    mRows.release();
    mValid = false;
    mForce = true;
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
        return;
    }

    LL_PROFILE_ZONE_SCOPED_CATEGORY_PIPELINE;
    LL_PROFILE_GPU_ZONE("shelter map");

    // drawn, cleared and allocated (24 bit depth) as the shadow maps are
    FSReverseZ::StandardScope standard_depth;

    const U32 res = llclamp(mParams.resolution, 16U, 4096U);
    LLGLSLShader& combine = gFSShelterCombineProgram;
    LLVertexBuffer* screen_tri = gPipeline.mScreenTriangleVB;
    if (!combine.isComplete() || !screen_tri)
    {
        return;
    }
    if (!mTarget.isComplete() || mTarget.getWidth() != res || !mOut.isComplete() || !mRows.isComplete())
    {
        release();
        if (!mTarget.allocate(res, res, GL_RG32F, true) || !mOut.allocate(res, res, GL_RGBA32F) || !mRows.allocate(res, res, GL_R16F))
        {
            LL_WARNS_ONCE("FSWeather") << "Could not allocate the " << res << "x" << res << " shelter map" << LL_ENDL;
            release();
            return;
        }
    }

    LLViewerCamera& camera = *LLViewerCamera::getInstance();
    const LLVector3 origin = camera.getOrigin();

    // Drawn on need only: otherwise the last map, centre, top and matrix stay. A teleport or region crossing
    // changes the region (and moves the camera far past 4 m), so the old map is never used at the new place.
    const U64 region = gAgent.getRegion() ? gAgent.getRegion()->getHandle() : 0;
    // Riding a moving linkset (a bus, train, gondola): its roof moves with the camera, and a tall one stays in the
    // map (lldrawable.cpp), so a held map would trail it by up to 4 m. Drawn every frame while it moves.
    // shortcut: only a seated agent counts; standing in a moving lift or train still waits for 4 m or 1 s,
    // upgrade by taking the speed of the linkset under the agent's feet if rain is seen leaking in there.
    bool riding = false;
    if (isAgentAvatarValid() && gAgentAvatarp->isSitting())
    {
        const LLViewerObject* seat = dynamic_cast<const LLViewerObject*>(gAgentAvatarp->getParent());
        const LLViewerObject* root = seat ? seat->getRootEdit() : nullptr;
        riding = root && root->getVelocity().length() > fsweather::SHELTER_RIDDEN_MOVING_MPS;
    }
    const bool changed = mForce || riding || region != mDrawnRegion; // params change only in want(), which forces
    if (!fsweather::shelterNeedsRedraw(mValid, mDrawnAt, origin, mSinceDraw.getElapsedTimeF32(), changed))
    {
        return;
    }
    mForce = false;
    mDrawnAt = origin;
    mDrawnRegion = region;
    mSinceDraw.reset();

    const F32 size = llmax(mParams.size_m, 1.f);
    mDepth = llmax(mParams.above_m + mParams.below_m, 1.f);
    mCentre = fsweather::shelterCentre(mCentre, LLVector2(origin.mV[VX], origin.mV[VY]), size / (F32)res);
    mTop = origin.mV[VZ] + mParams.above_m;

    // straight down, +x east and +y north on the map
    const glm::vec3 eye(mCentre.mV[VX], mCentre.mV[VY], mTop);
    const glm::mat4 view = glm::lookAt(eye, eye - glm::vec3(0.f, 0.f, 1.f), glm::vec3(0.f, 1.f, 0.f));
    const glm::mat4 proj = glm::ortho(-0.5f * size, 0.5f * size, -0.5f * size, 0.5f * size, 0.f, mDepth);

    const glm::mat4 saved_view = get_current_modelview();
    const glm::mat4 saved_proj = get_current_projection();
    const glm::mat4 last_view = get_last_modelview();
    const glm::mat4 last_proj = get_last_projection();
    const LLViewerCamera::eCameraID saved_camera = LLViewerCamera::sCurCameraID;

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

    // culled to the box under the map: updateCull walks every region
    LLCamera shelter_cam = camera;
    shelter_cam.setOriginAndLookAt(LLVector3(eye.x, eye.y, eye.z), LLVector3::y_axis, LLVector3(eye.x, eye.y, eye.z - 1.f));
    set_current_modelview(view);
    set_current_projection(proj);
    LLViewerCamera::updateFrustumPlanes(shelter_cam, false, false, true);
    mWorldToMap = proj * view;

    LLViewerCamera::sCurCameraID = LLViewerCamera::CAMERA_SHELTER;
    set_shelter_min_alpha(true);
    gGL.setColorMask(false, false);

    mTarget.bindTarget();
    mTarget.getViewport(gGLViewport);
    gGL.setColorMask(true, true);
    glClearColor(1.f, 1.f, 1.f, 1.f); // the alpha tested casters' tops: none
    mTarget.clear();
    glClearColor(0.f, 0.f, 0.f, 0.f);
    gGL.setColorMask(false, false);

    static LLCullResult result;
    LLPipeline::sShelterRender = true;
    gPipeline.renderShadow(view, proj, shelter_cam, result, false, true);
    LLPipeline::sShelterRender = false;

    porous(false); // in case a section left it on
    mTarget.flush();

    // the combined map (fsShelterCombineF.glsl): the foliage tent along x into mRows, then along y with the rest
    {
        static LLStaticHashedString s_depth("fs_shelter_depth");
        static LLStaticHashedString s_foliage("fs_shelter_foliage_top");
        static LLStaticHashedString s_rows("fs_shelter_rows");
        static LLStaticHashedString s_pass("fs_shelter_pass");
        static LLStaticHashedString s_depth_m("fs_shelter_depth_m");
        LLGLDepthTest depth(GL_FALSE, GL_FALSE);
        LLGLDisable blend(GL_BLEND);
        gGL.setColorMask(true, true);
        combine.bind();
        mTarget.bindTexture(0, 0, LLTexUnit::TFO_POINT);
        combine.uniform1i(s_foliage, 0);
        gGL.getTexUnit(1)->bind(&mTarget, true);
        gGL.getTexUnit(1)->setTextureFilteringOption(LLTexUnit::TFO_POINT);
        combine.uniform1i(s_depth, 1);
        combine.uniform1i(s_rows, 2);
        combine.uniform1f(s_depth_m, mDepth); // metres per unit of depth
        screen_tri->setBuffer();
        for (S32 pass = 0; pass < 2; ++pass)
        {
            LLRenderTarget& dst = pass == 0 ? mRows : mOut;
            if (pass == 1)
            {
                mRows.bindTexture(0, 2, LLTexUnit::TFO_POINT);
            }
            combine.uniform1i(s_pass, pass);
            dst.bindTarget();
            screen_tri->drawArrays(LLRender::TRIANGLES, 0, 3);
            dst.flush();
        }
        gGL.getTexUnit(2)->unbind(LLTexUnit::TT_TEXTURE);
        gGL.getTexUnit(1)->unbind(LLTexUnit::TT_TEXTURE);
        gGL.getTexUnit(0)->unbind(LLTexUnit::TT_TEXTURE);
        combine.unbind();
        gGL.getTexUnit(0)->activate();
    }

    set_shelter_min_alpha(false);
    gGL.setColorMask(true, true);
    LLViewerCamera::sCurCameraID = saved_camera;
    gPipeline.popRenderTypeMask();
    set_current_modelview(saved_view);
    set_current_projection(saved_proj);
    set_last_modelview(last_view);
    set_last_projection(last_proj);

    mValid = true;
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

    shader.uniformMatrix4fv(s_mat, 1, GL_FALSE, glm::value_ptr(mWorldToMap));
    shader.uniform2f(s_range, mTop, mDepth);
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
