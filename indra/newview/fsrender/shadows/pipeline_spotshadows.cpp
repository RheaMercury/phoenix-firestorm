/**
 * @file pipeline_spotshadows.cpp
 * @brief Rendering pipeline: projector shadows. Split from pipeline.cpp (2026-12-03, render-architecture), code moved unchanged.
 *
 * $LicenseInfo:firstyear=2005&license=viewerlgpl$
 * Second Life Viewer Source Code
 * Copyright (C) 2010, Linden Research, Inc.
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
 * Linden Research, Inc., 945 Battery Street, San Francisco, CA  94111  USA
 * $/LicenseInfo$
 */


#include "llviewerprecompiledheaders.h"

#include "fsrender/core/pipeline_internal.h"
#include "fsrender/shadows/pipeline_shadows_internal.h"

// ---- pipeline.cpp lines 17502-19218 (from LLPipeline::getSunShadowTarget) ----


LLRenderTarget* LLPipeline::getSunShadowTarget(U32 i)
{
    llassert(i < 4);
    return &mRT->shadow[i];
}

LLRenderTarget* LLPipeline::getSpotShadowTarget(U32 i)
{
    llassert(i < 2);
    return &mSpotShadow[i];
}

// <FS:Trish> More than two projector shadows (FSRenderSpotShadowCount, 2 to 16, 2 is stock).
// Slots 0 and 1 are the stock ones: shadow maps 4 and 5, rendered in generateSunShadow and sampled
// once per pixel by the sun light pass into lightMap.b and .a, which spotLightF reads back. That
// pass has no channels left, so slots 2+ take another route: their maps are rendered here, and
// each projector's own draw in the deferred light pass samples its map (fsSpotShadowExtraF.glsl)
// through one extra texture unit, rebound between draws. The count is then bound neither by the
// light map's channels nor by texture units, only by the cost of rendering the maps.

U32 LLPipeline::fsSpotShadowCount() const
{
    static LLCachedControl<S32> spot_shadow_count(gSavedSettings, "FSRenderSpotShadowCount", 2);
    if (RenderShadowDetail < 2)
    {
        return 2;
    }
    return (U32)llclamp((S32)spot_shadow_count, 2, (S32)FS_MAX_SPOT_SHADOWS);
}

// Slot assignment for any count, used above two. A slot keeps its light while that is still one
// of the wanted lights (mTargetShadowSpotLight, ranked by setupSpotLight) and fades its shadow in;
// otherwise it fades the shadow out and, once gone, takes the best ranked wanted light that no
// other slot holds. The stock loop makes the same choice for two slots.
void LLPipeline::fsUpdateSpotShadowSlots(F32 fade_amt, U32 count)
{
    count = llmin(count, FS_MAX_SPOT_SHADOWS);
    for (U32 i = 0; i < count; i++)
    {
        bool wanted = false;
        if (mShadowSpotLight[i].notNull())
        {
            for (U32 t = 0; t < count; t++)
            {
                if (mShadowSpotLight[i] == mTargetShadowSpotLight[t])
                {
                    wanted = true;
                    break;
                }
            }
        }

        if (wanted)
        {
            mSpotLightFade[i] = llmin(mSpotLightFade[i] + fade_amt, 1.f);
            continue;
        }

        mSpotLightFade[i] = llmax(mSpotLightFade[i] - fade_amt, 0.f);
        if (mSpotLightFade[i] == 0.f || mShadowSpotLight[i].isNull())
        {
            LLDrawable* pick = nullptr;
            for (U32 t = 0; t < count && !pick; t++)
            {
                LLDrawable* candidate = mTargetShadowSpotLight[t];
                if (!candidate)
                {
                    continue;
                }
                bool taken = false;
                for (U32 j = 0; j < count; j++)
                {
                    if (j != i && mShadowSpotLight[j] == candidate)
                    {
                        taken = true;
                        break;
                    }
                }
                if (!taken)
                {
                    pick = candidate;
                }
            }
            mShadowSpotLight[i] = pick;
        }
    }
}

// The map of slot 2+, the size and format of the stock ones. Allocated when first needed, so the
// stock count costs no memory; outside reflection probe updates only, like the stock maps.
bool LLPipeline::fsEnsureExtraSpotShadowTarget(U32 slot)
{
    if (slot < 2 || slot >= FS_MAX_SPOT_SHADOWS || !mSpotShadow[0].isComplete())
    {
        return false;
    }

    LLRenderTarget& target = mSpotShadow[slot];
    const U32 width = mSpotShadow[0].getWidth();
    const U32 height = mSpotShadow[0].getHeight();
    if (target.isComplete() && target.getWidth() == width && target.getHeight() == height)
    {
        return true;
    }
    if (gCubeSnapshot)
    {
        return false;
    }

    target.release();
    if (!target.allocate(width, height, 0, true))
    {
        target.release();
        return false;
    }

    // filtering and compare mode as allocateShadowBuffer sets them for the stock maps
    gGL.getTexUnit(0)->bind(&target, true);
    gGL.getTexUnit(0)->setTextureFilteringOption(LLTexUnit::TFO_ANISOTROPIC);
    gGL.getTexUnit(0)->setTextureAddressMode(LLTexUnit::TAM_CLAMP);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
    gGL.getTexUnit(0)->unbind(LLTexUnit::TT_TEXTURE);
    return true;
}

// (FSSpotShadowKey, fs_spot_unchanged and fs_spot_record: pipeline_shadows_internal.h)

// Called from generateSunShadow after the stock two: the matrices and maps of slots 2 and up, the
// same way as the stock loop, with the same re-render throttle (FSRenderSpotShadowUpdateInterval).
// Slots past the current count are emptied and their maps freed.
void LLPipeline::fsRenderExtraSpotShadows(LLCamera& camera, const glm::mat4& saved_view, const glm::mat4& saved_proj, const glm::mat4& inv_view)
{
    const U32 count = fsSpotShadowCount();
    for (U32 i = count; i < FS_MAX_SPOT_SHADOWS; i++)
    {
        mShadowSpotLight[i] = NULL;
        mSpotShadowState[i].mValid = false;
        fsSpotCacheForget(i);
        if (i >= 2 && !gCubeSnapshot && mSpotShadow[i].isComplete())
        {
            mSpotShadow[i].release();
        }
        if (!gCubeSnapshot && mFSSpotColoredTarget[i].isComplete())
        {
            mFSSpotColoredTarget[i].release();
            mFSSpotColoredDepth[i] = 0;
            mFSSpotColoredDrawn[i] = false;
        }
    }
    if (!gCubeSnapshot && !fsSpotColoredShadowsOn())
    {   // coloured projector shadows turned off: free the maps even while the shadows aren't re-rendered
        fsReleaseSpotColoredTargets();
    }

    static LLCullResult result[FS_MAX_SPOT_SHADOWS];
    static LLCachedControl<U32> spot_update_interval(gSavedSettings, "FSRenderSpotShadowUpdateInterval", 1);

    // no projector program has a texture unit left to sample slots 2+: rendering them is wasted,
    // unless the projector volumetrics or the dust motes sample them (they bind their own units)
    static LLCachedControl<bool> spot_volumetric(gSavedSettings, "FSRenderSpotVolumetric", false);
    static LLCachedControl<bool> dust_motes(gSavedSettings, "FSRenderDustMotes", false);
    const bool other_consumers = spot_volumetric || dust_motes;
    if (count > 2 && !other_consumers && !fsExtraSpotShadowUnitsFree())
    {
        for (U32 i = 2; i < count; i++)
        {
            mSpotShadowState[i].mValid = false;
            if (!gCubeSnapshot && mSpotShadow[i].isComplete())
            {
                mSpotShadow[i].release();
            }
        }
        return;
    }

    for (U32 i = 2; i < count; i++)
    {
        set_current_modelview(saved_view);
        set_current_projection(saved_proj);

        if (mShadowSpotLight[i].isNull())
        {
            fsSpotCacheForget(i);
            continue;
        }

        LLVOVolume* volume = mShadowSpotLight[i]->getVOVolume();
        if (!volume)
        {
            mShadowSpotLight[i] = NULL;
            fsSpotCacheForget(i);
            continue;
        }
        if (!fsEnsureExtraSpotShadowTarget(i))
        {
            if (!gCubeSnapshot) // a probe update can't allocate, but leaves the main view's slots alone
            {
                mShadowSpotLight[i] = NULL;
                fsSpotCacheForget(i);
            }
            continue;
        }

        LLDrawable* drawable = mShadowSpotLight[i];

        // the projector's frustum, as the stock loop builds it
        LLVector3 params = volume->getSpotLightParams();
        F32 fov = params.mV[0];

        LLVector3 center = drawable->getPositionAgent();
        LLQuaternion quat = volume->getRenderRotation();

        LLVector3 scale = volume->getScale();
        LLVector3 at_axis(0, 0, -scale.mV[2] * 0.5f);
        at_axis *= quat;

        LLVector3 np = center + at_axis;
        at_axis.normVec();

        F32 dist = (scale.mV[1] * 0.5f) / tanf(fov * 0.5f);
        LLVector3 origin = np - at_axis * dist;

        LLMatrix4 mat(quat, LLVector4(origin, 1.f));
        glm::mat4 view = glm::inverse(glm::make_mat4((F32*)mat.mMatrix));

        F32 near_clip = dist + 0.01f;
        F32 width = scale.mV[VX];
        F32 height = scale.mV[VY];
        F32 far_clip = dist + volume->getLightRadius() * 1.5f;
        glm::mat4 proj = glm::perspective(fov, width / height, near_clip, far_clip);

        const glm::mat4 trans(0.5f, 0.0f, 0.0f, 0.0f,
                              0.0f, 0.5f, 0.0f, 0.0f,
                              0.0f, 0.0f, 0.5f, 0.0f,
                              0.5f, 0.5f, 0.5f, 1.0f);

        set_current_modelview(view);
        set_current_projection(proj);

        mFSSpotShadowMatrix[i] = trans * proj * view * inv_view;

        set_last_modelview(mFSSpotShadowModelview[i]);
        set_last_projection(mFSSpotShadowProjection[i]);

        mFSSpotShadowModelview[i] = view;
        mFSSpotShadowProjection[i] = proj;

        // While the light and its settings are unchanged, re-render its shadow only every N frames
        SpotShadowState& spot_state = mSpotShadowState[i];
        const U32 spot_interval = llclamp((U32)FSFrameBudget::applyInterval(FSBudgetKnob::ProjectorShadowInterval, (S32)spot_update_interval, 16), 1U, 16U); // <FS:Trish/> FSRenderFrameBudget
        const FSSpotShadowKey spot_key = { drawable, mSpotShadow[i].getDepth(), center, quat, scale, params,
                                           volume->getLightRadius() };
        const bool spot_unchanged = fs_spot_unchanged(spot_state, spot_key);
        const bool spot_skip = spot_interval > 1 && spot_unchanged && (mShadowFrame - spot_state.mFrame) < spot_interval;
        if (gCubeSnapshot || spot_skip)
        {
            continue;
        }

        LLCamera shadow_cam = camera;
        shadow_cam.setFar(far_clip);
        shadow_cam.setOrigin(origin);

        LLViewerCamera::updateFrustumPlanes(shadow_cam, false, false, true);

        // FSPerfSpotShadowCache: nothing it shows can have changed
        if (spot_unchanged && fsSpotShadowStill(i, shadow_cam))
        {
            continue;
        }

        fs_spot_record(spot_state, spot_key, mShadowFrame);

        // There are two spot shadow camera IDs. Shadow passes run with occlusion culling off, so
        // the IDs only stamp which groups were seen this frame and the slots can share them.
        LLViewerCamera::sCurCameraID = (LLViewerCamera::eCameraID)(LLViewerCamera::CAMERA_SPOT_SHADOW0 + (i & 1));

        // FSPerfSpotShadowSplit: static casters kept, only the dynamic ones drawn
        if (fsRenderSpotShadowSplit(i, drawable, view, proj, shadow_cam, result[i], spot_unchanged))
        {
            continue;
        }

        fsBeginSpotColoredShadow(i, drawable); // coloured projector shadows, before the target is bound
        mSpotShadow[i].bindTarget();
        mSpotShadow[i].getViewport(gGLViewport);
        mSpotShadow[i].clear();

        RenderSpotLight = drawable;
        fsBeginSpotAvatarPass(drawable, shadow_cam, proj, mSpotShadow[i].getHeight()); // FSPerfProjectorShadowAvatarCull
        renderShadow(view, proj, shadow_cam, result[i], false);
        fsEndSpotAvatarPass();
        fsEndSpotColoredShadow();
        fsSpotShadowRecord(i, result[i], proj * view);
        RenderSpotLight = nullptr;

        mSpotShadow[i].flush();
    }
}

// FSPerfSpotShadowCache. A projector re-renders its shadow map every frame (culling, sorting and
// drawing its casters) although most look at nothing that moves. A slot is kept as it is while:
//  - its light and the light's settings are unchanged (the same test as the update interval),
//  - its last render saw only static casters: no spatial bridge (avatars, animesh, attachments,
//    moving objects), no tree or grass, every batch drawn with its region's matrix, no coloured
//    translucent casters (an alpha fade changes them without a rebuild), no animated texture
//    on an alpha tested batch (its texture matrix changes every frame without a rebuild),
//  - no static geometry in its frustum was added, removed or rebuilt since (the change notes of
//    FSPerfShadowStaticCache, LOD switches included),
//  - nothing moved through its frustum since: a scripted or edited object turns into a spatial
//    bridge without velocity, so neither the change notes nor the active list see it; every
//    drawable on the move lists is noted before and after its move (fsSpotCacheNoteMoved),
//  - the alpha tested textures it drew have the same discard level (one still loading changes the mask),
//  - no shadow casting avatar or active object's bounds reach into its frustum now,
//  - it was rendered less than a second ago (a safety net for anything the above misses).
// Coloured projector shadow targets are per slot and kept with it, as with the update interval.

namespace
{
    // Whether an agent space box can reach into the clip volume of proj * view (perspective).
    // Conservative: a box straddling the eye plane counts.
    bool fs_box_in_clip(const glm::mat4& clip, const LLVector4a& lo, const LLVector4a& hi)
    {
        glm::vec3 mn(FLT_MAX);
        glm::vec3 mx(-FLT_MAX);
        U32 behind = 0;
        for (U32 c = 0; c < 8; ++c)
        {
            const glm::vec4 p = clip * glm::vec4((c & 1) ? hi[0] : lo[0], (c & 2) ? hi[1] : lo[1], (c & 4) ? hi[2] : lo[2], 1.f);
            if (p.w <= 1e-4f)
            {
                ++behind;
                if (behind != c + 1)
                {
                    return true; // the box straddles the eye plane
                }
                continue;
            }
            if (behind)
            {
                return true; // a later corner is in front of the eye plane
            }
            const glm::vec3 ndc = glm::vec3(p) / p.w;
            mn = glm::min(mn, ndc);
            mx = glm::max(mx, ndc);
        }
        if (behind == 8)
        {
            return false;
        }
        if (behind)
        {
            return true;
        }
        return mx.x >= -1.f && mn.x <= 1.f && mx.y >= -1.f && mn.y <= 1.f && mn.z <= 1.f;
    }

    // Render types whose shadow depends on a texture's alpha
    bool fs_alpha_tested_type(U32 type)
    {
        switch (type)
        {
            case LLRenderPass::PASS_ALPHA:
            case LLRenderPass::PASS_ALPHA_MASK:
            case LLRenderPass::PASS_FULLBRIGHT_ALPHA_MASK:
            case LLRenderPass::PASS_MATERIAL_ALPHA_MASK:
            case LLRenderPass::PASS_SPECMAP_MASK:
            case LLRenderPass::PASS_NORMMAP_MASK:
            case LLRenderPass::PASS_NORMSPEC_MASK:
            case LLRenderPass::PASS_GLTF_PBR_ALPHA_MASK:
                return true;
            default:
                return false;
        }
    }
}

namespace
{
    // Whether two agent space boxes overlap
    bool fs_box_overlap(const glm::vec3& min_a, const glm::vec3& max_a, const LLVector4a& lo, const LLVector4a& hi)
    {
        return lo[0] <= max_a.x && hi[0] >= min_a.x &&
               lo[1] <= max_a.y && hi[1] >= min_a.y &&
               lo[2] <= max_a.z && hi[2] >= min_a.z;
    }

    // Whether the (min, max) boxes in list reach into the frustum of clip, min_a and max_a its box
    bool fs_boxes_in_clip(const glm::mat4& clip, const glm::vec3& min_a, const glm::vec3& max_a,
                          const std::vector<LLVector4a>& list)
    {
        for (size_t i = 0; i + 1 < list.size(); i += 2)
        {
            if (fs_box_overlap(min_a, max_a, list[i], list[i + 1]) &&
                fs_box_in_clip(clip, list[i], list[i + 1]))
            {
                return true;
            }
        }
        return false;
    }
}

// generateSunShadow, once a frame before the projectors: marks the slots whose frustum saw static
// geometry change, or something move, since their last render.
void LLPipeline::fsSpotCacheBeginFrame()
{
    // The shadow maps of the local point lights (FSRenderLocalLightShadows) read the same notes
    gFSPointLightShadows.noteChanges();

    static LLCachedControl<bool> spot_cache(gSavedSettings, "FSPerfSpotShadowCache", false);
    const bool enable = spot_cache && RenderShadowDetail > 1;
    if (!enable)
    {
        if (mFSSpotCacheInUse)
        {
            fsSpotCacheForgetAll();
        }
        mFSSpotCacheInUse = false;
        // noted for the local light shadow maps, now in their faces' dirty flags
        mFSMovedBounds.clear();
        mFSMovedStaticBounds.clear(); // <FS:Trish/>
        mFSMovedAll = false;
        mFSMovedStaticAll = false; // <FS:Trish/>
        return;
    }
    mFSSpotCacheInUse = true;

    // A kept map keeps its coloured map too (FSRenderColoredShadowsProjectors): the translucent casters it
    // holds are checked with the others by fsShadowStateRecord, what they were drawn with here
    {
        static LLCachedControl<F32> absorption(gSavedSettings, "FSRenderColoredShadowAbsorption", 0.25f);
        static bool s_colored_on = false;
        static F32 s_absorption = -1.f;
        static bool s_sun_up = false;
        const bool colored_on = fsSpotColoredShadowsOn();
        const bool sun_up = LLEnvironment::instance().getIsSunUp();
        if (colored_on != s_colored_on || (F32)absorption != s_absorption || sun_up != s_sun_up)
        {
            s_colored_on = colored_on;
            s_absorption = absorption;
            s_sun_up = sun_up;
            fsSpotCacheForgetAll();
        }
    }

    for (SpotShadowState& state : mSpotShadowState)
    {
        fsShadowStateNoteChanges(state);
    }
    // the moves noted since the last call (this frame's updateMove and updateGeom included) are
    // now in every slot's dirty flag
    mFSMovedBounds.clear();
    mFSMovedStaticBounds.clear(); // <FS:Trish/>
    mFSMovedAll = false;
    mFSMovedStaticAll = false; // <FS:Trish/>
}

// A shadow map kept by its last render (a projector slot, a local light's cube face) is marked dirty
// when static geometry changed in its frustum, or something moved through it, since that render
bool LLPipeline::fsShadowStateNoteChanges(SpotShadowState& state)
{
    // <FS:Trish> FSPerfSpotShadowSplit: a moving object (a spatial bridge) is drawn by the dynamic pass, so it only
    // dirties the whole map; the static part goes by static geometry changes and moves outside bridges. A spinning
    // sign or a vehicle in the cone had the static part redrawn every frame.
    //if (!state.mStaticOnly || state.mDirty)
    //{
    //    return false;
    //}
    //if (mFSShadowDirtyAll || mFSMovedAll ||
    //    fs_boxes_in_clip(state.mClip, state.mClipMin, state.mClipMax, mFSShadowDirty) ||
    //    fs_boxes_in_clip(state.mClip, state.mClipMin, state.mClipMax, mFSMovedBounds))
    //{
    //    state.mDirty = true;
    //}
    if (!state.mStaticOnly || (state.mDirty && state.mStaticDirty))
    {
        return false;
    }
    // Too many moves to keep: of static drawables, mFSMovedStaticAll; mFSMovedAll alone (moving objects, a
    // busy sim) only dirties the whole map, the static part stays
    if (!state.mStaticDirty &&
        (mFSShadowDirtyAll || mFSMovedStaticAll ||
         fs_boxes_in_clip(state.mClip, state.mClipMin, state.mClipMax, mFSShadowDirty) ||
         fs_boxes_in_clip(state.mClip, state.mClipMin, state.mClipMax, mFSMovedStaticBounds)))
    {
        state.mStaticDirty = true;
        state.mDirty = true;
    }
    if (!state.mDirty && (mFSMovedAll || fs_boxes_in_clip(state.mClip, state.mClipMin, state.mClipMax, mFSMovedBounds)))
    {
        state.mDirty = true;
    }
    // </FS:Trish>
    return state.mDirty;
}

// static
bool LLPipeline::fsBoxInClip(const glm::mat4& clip, const LLVector4a& lo, const LLVector4a& hi)
{
    return fs_box_in_clip(clip, lo, hi);
}

// updateMovedList, before and after a drawable's move: its agent space extents. A spatial bridge
// has them in agent space; drawables inside a bridge keep theirs in its local space and are
// covered by the bridge, which is on the move list as well. Avatars, their attachments and animesh
// are left to the avatar bounds of fsSpotShadowStill.
void LLPipeline::fsSpotCacheNoteMoved(LLDrawable* drawable)
{
    //if (!drawable || drawable->isDead() || mFSMovedAll)
    if (!drawable || drawable->isDead() || (mFSMovedAll && (mFSMovedStaticAll || drawable->isSpatialBridge()))) // <FS:Trish/>
    {
        return;
    }
    const LLViewerObject* vobj = nullptr;
    if (drawable->isSpatialBridge())
    {
        const LLDrawable* root = ((LLSpatialBridge*)drawable)->mDrawable;
        vobj = root ? root->getVObj() : nullptr;
    }
    else
    {
        LLSpatialGroup* group = drawable->getSpatialGroup();
        LLSpatialPartition* part = group ? group->getSpatialPartition() : nullptr;
        if (!part || part->isBridge())
        {
            return;
        }
        vobj = drawable->getVObj().get();
    }
    if (!vobj || vobj->isAvatar() || vobj->isAttachment() || vobj->isAnimatedObject())
    {
        return;
    }
    const LLVector4a* ext = drawable->getSpatialExtents();
    if (!ext)
    {
        return;
    }
    // <FS:Trish> FSPerfSpotShadowSplit: each list has its own cap, so a flood of moving objects (bridges) doesn't
    // mark the static parts dirty as if static geometry had moved everywhere
    //if (mFSMovedBounds.size() >= 8192)
    //{
    //    mFSMovedAll = true;
    //    mFSMovedBounds.clear();
    //    return;
    //}
    //mFSMovedBounds.push_back(ext[0]);
    //mFSMovedBounds.push_back(ext[1]);
    if (!mFSMovedAll)
    {
        if (mFSMovedBounds.size() >= 8192)
        {
            mFSMovedAll = true;
            mFSMovedBounds.clear();
        }
        else
        {
            mFSMovedBounds.push_back(ext[0]);
            mFSMovedBounds.push_back(ext[1]);
        }
    }
    // a drawable outside a bridge is static geometry that moved (an edit)
    if (!drawable->isSpatialBridge() && !mFSMovedStaticAll)
    {
        if (mFSMovedStaticBounds.size() >= 8192)
        {
            mFSMovedStaticAll = true;
            mFSMovedStaticBounds.clear();
        }
        else
        {
            mFSMovedStaticBounds.push_back(ext[0]);
            mFSMovedStaticBounds.push_back(ext[1]);
        }
    }
    // </FS:Trish>
}

void LLPipeline::fsSpotCacheForget(U32 slot)
{
    if (slot < FS_MAX_SPOT_SHADOWS)
    {
        SpotShadowState& state = mSpotShadowState[slot];
        state.mStaticOnly = false;
        state.mMaskTextures.clear();
        fsReleaseSpotStatic(slot); // <FS:Trish/> FSPerfSpotShadowSplit
    }
}

void LLPipeline::fsSpotCacheForgetAll()
{
    for (U32 i = 0; i < FS_MAX_SPOT_SHADOWS; ++i)
    {
        fsSpotCacheForget(i);
    }
    mFSMovedBounds.clear();
    mFSMovedStaticBounds.clear(); // <FS:Trish/>
    mFSMovedAll = false;
    mFSMovedStaticAll = false; // <FS:Trish/>
    mFSSpotRecordTextures.clear();
}

// Whether the slot's map can be kept this frame (see above). shadow_cam has its frustum planes set.
static constexpr F32 FS_SPOT_CACHE_MAX_AGE = 1.f;   // a kept projector map (or static part) is redrawn after this

// the alpha tested textures of the slot's last static render are still at the discard level it drew them with
bool LLPipeline::fsSpotMasksUnchanged(const SpotShadowState& state) const
{
    for (const auto& tex : state.mMaskTextures)
    {
        if (tex.first.isNull() || tex.first->getDiscardLevel() != tex.second)
        {
            return false;
        }
    }
    return true;
}

bool LLPipeline::fsSpotShadowStill(U32 slot, LLCamera& shadow_cam)
{
    if (!mFSSpotCacheInUse || gCubeSnapshot || slot >= FS_MAX_SPOT_SHADOWS)
    {
        return false;
    }
    const SpotShadowState& state = mSpotShadowState[slot];
    // mHasDynamic: FSPerfSpotShadowSplit drew avatars or moving objects over the static casters, the
    // map can't be kept as it is even once they left
    if (!state.mStaticOnly || state.mDirty || state.mHasDynamic || gFrameTimeSeconds < state.mRenderTime ||
        gFrameTimeSeconds - state.mRenderTime > FS_SPOT_CACHE_MAX_AGE)
    {
        return false;
    }
    if (!fsSpotMasksUnchanged(state))
    {
        return false;
    }

    const std::vector<FSDynamicShadowBounds>& dynamic_bounds = fsShadowDynamicBounds();
    LLVector4a sphere_center;
    sphere_center.set(state.mClipCenter.x, state.mClipCenter.y, state.mClipCenter.z);
    for (const FSDynamicShadowBounds& bounds : dynamic_bounds)
    {
        // the frustum's bounding sphere first, the six planes only for what it can't rule out
        LLVector4a delta;
        delta.setSub(bounds.mCenter, sphere_center);
        const F32 reach = state.mClipRadius + bounds.mRadius;
        if (delta.dot3(delta).getF32() > reach * reach)
        {
            continue;
        }
        if (shadow_cam.AABBInFrustum(bounds.mCenter, bounds.mHalfSize))
        {
            return false;
        }
    }
    return true;
}

// Avatars that cast a shadow (attachments are in their bounds) and active objects: centre, half
// sizes and bounding radii in agent space, gathered once a frame
const std::vector<LLPipeline::FSDynamicShadowBounds>& LLPipeline::fsShadowDynamicBounds()
{
    const U32 frame = LLFrameTimer::getFrameCount();
    if (mFSDynamicBoundsFrame != frame)
    {
        mFSDynamicBoundsFrame = frame;
        mFSDynamicBounds.clear();
        auto add = [this](const LLDrawable* drawable)
        {
            const LLVector4a* ext = drawable ? drawable->getSpatialExtents() : nullptr;
            if (ext)
            {
                LLVector4a center;
                LLVector4a half;
                center.setAdd(ext[0], ext[1]);
                center.mul(0.5f);
                half.setSub(ext[1], ext[0]);
                half.mul(0.5f);
                mFSDynamicBounds.push_back({ center, half, half.getLength3().getF32() });
            }
        };
        for (LLCharacter* character : LLCharacter::sInstances)
        {
            LLVOAvatar* avatar = (LLVOAvatar*)character;
            if (!avatar || avatar->isDead() || avatar->mDrawable.isNull())
            {
                continue;
            }
            // the avatar pool draws no shadow for these, nor are their attachments drawn
            // (LLDrawPoolAvatar::renderShadow, LLSpatialBridge::setVisible); once one casts a
            // shadow again it is tested here the same frame
            if (isBeyondAvatarShadowDistance(avatar) || avatar->isTooSlow() || avatar->isImpostor() ||
                avatar->getOverallAppearance() == LLVOAvatar::AOA_INVISIBLE)
            {
                continue;
            }
            add(avatar->mDrawable);
        }
        for (const LLPointer<LLViewerObject>& object : gObjectList.getActiveObjects())
        {
            if (object.notNull() && !object->isDead() && !object->isAttachment() && object->mDrawable.notNull())
            {
                add(object->mDrawable);
            }
        }
    }
    return mFSDynamicBounds;
}

// Right after a slot's renderShadow: notes whether what it drew was static only.
void LLPipeline::fsSpotShadowRecord(U32 slot, LLCullResult& result, const glm::mat4& clip)
{
    if (slot >= FS_MAX_SPOT_SHADOWS)
    {
        return;
    }
    // coloured casters no longer stop the map from being kept: their batches are checked as the others
    // (PASS_ALPHA, with its textures and texture matrices), and fsSpotCacheBeginFrame drops kept maps when
    // the settings they were coloured with change
    //fsShadowStateRecord(mSpotShadowState[slot], result, clip,
    //                    mFSSpotCacheInUse && !gCubeSnapshot && !mFSSpotColoredDrawn[slot]);
    fsShadowStateRecord(mSpotShadowState[slot], result, clip, mFSSpotCacheInUse && !gCubeSnapshot);
}

// <FS:Trish> Why fsShadowStateRecord found a map not static only, counted for fs_log_spot_shadow_stats
namespace
{
    enum EFSStaticReject
    {
        FS_SR_BRIDGE,           // a spatial bridge (attachment, moving linkset, animesh) in the results
        FS_SR_PARTITION,        // a group of a partition other than region objects and terrain
        FS_SR_NO_MATRIX,        // a batch without a model matrix
        FS_SR_AVATAR,           // a rigged or avatar batch
        FS_SR_OTHER_MATRIX,     // a batch with another model matrix (an active object's)
        FS_SR_TEX_ANIM,         // an alpha masked batch with an animated texture
        FS_SR_TEX_ANIM_BLEND,   // an alpha blended batch with an animated texture (drawn into the map)
        FS_SR_DEGENERATE,       // a projection that can't be inverted
        FS_SR_COUNT
    };
    U32 sFSStaticRejects[FS_SR_COUNT] = {};
    U32 sFSStaticRejectPartition = 0; // the last partition type FS_SR_PARTITION saw
    U32 sFSStaticAccepted = 0;
    // Set by fsRenderSpotShadowSplit around its static part's record: only those checks are counted (whole renders
    // with an avatar in view reject on its bridge and would bury them)
    bool sFSStaticPartRecord = false;
}
// </FS:Trish>

// Right after a shadow map's renderShadow (a projector slot, a local light's cube face): notes what
// it drew, and whether that was static only, so the map may be kept while nothing changes.
// cacheable false: the map is never kept (its cache is off, or it holds coloured casters).
void LLPipeline::fsShadowStateRecord(SpotShadowState& state, LLCullResult& result, const glm::mat4& clip, bool cacheable)
{
    state.mStaticOnly = false;
    state.mDirty = false;
    state.mStaticDirty = false; // <FS:Trish/>
    state.mRenderTime = gFrameTimeSeconds;
    state.mClip = clip;
    state.mMaskTextures.clear();
    if (!cacheable)
    {
        return;
    }
    LL_PROFILE_ZONE_SCOPED_CATEGORY_PIPELINE;

    if (result.beginVisibleBridge() != result.endVisibleBridge())
    {
        sFSStaticRejects[FS_SR_BRIDGE] += sFSStaticPartRecord ? 1 : 0; // <FS:Trish/>
        return;
    }
    for (LLCullResult::sg_iterator i = result.beginVisibleGroups(), end = result.endVisibleGroups(); i != end; ++i)
    {
        LLSpatialPartition* part = *i ? (*i)->getSpatialPartition() : nullptr;
        if (!part || part->isBridge() ||
            (part->mPartitionType != LLViewerRegion::PARTITION_VOLUME && part->mPartitionType != LLViewerRegion::PARTITION_TERRAIN))
        {
            // <FS:Trish>
            if (sFSStaticPartRecord && part && part->isBridge())
            {
                ++sFSStaticRejects[FS_SR_BRIDGE];
            }
            else if (sFSStaticPartRecord)
            {
                ++sFSStaticRejects[FS_SR_PARTITION];
                sFSStaticRejectPartition = part ? part->mPartitionType : U32_MAX;
            }
            // </FS:Trish>
            return;
        }
    }

    fsUpdateShadowStaticMatrices();
    std::vector<LLViewerTexture*>& textures = mFSSpotRecordTextures; // reused, no allocation per call
    textures.clear();
    // <FS:Trish> Alpha blended batches are only drawn into a light's map with RenderAlphaBlendShadows or as coloured
    // projector casters; otherwise they can't change it, and an animated one rejected the map for nothing
    static LLCachedControl<bool> fs_alpha_blend_shadows(gSavedSettings, "RenderAlphaBlendShadows", false);
    static LLCachedControl<bool> fs_colored_projectors(gSavedSettings, "FSRenderColoredShadowsProjectors", false);
    const bool fs_alpha_blend_drawn = fs_alpha_blend_shadows || fs_colored_projectors;
    // </FS:Trish>
    for (U32 type = 0; type < LLRenderPass::NUM_RENDER_TYPES; ++type)
    {
        // <FS:Trish>
        if (type == LLRenderPass::PASS_ALPHA && !fs_alpha_blend_drawn)
        {
            continue;
        }
        // </FS:Trish>
        const bool alpha_tested = fs_alpha_tested_type(type);
        for (LLCullResult::drawinfo_iterator i = result.beginRenderMap(type), end = result.endRenderMap(type); i != end; ++i)
        {
            const LLDrawInfo* params = *i;
            if (!params || !params->mCount)
            {
                continue;
            }
            if (!fsIsStaticShadowBatch(params))
            {
                // <FS:Trish>
                sFSStaticRejects[!params->mModelMatrix ? FS_SR_NO_MATRIX :
                                 (params->mAvatar.notNull() || params->mSkinInfo.notNull()) ? FS_SR_AVATAR : FS_SR_OTHER_MATRIX] +=
                    sFSStaticPartRecord ? 1 : 0;
                // </FS:Trish>
                return;
            }
            if (alpha_tested)
            {
                // an animated texture: LLViewerTextureAnim rewrites the face's texture matrix every
                // frame without a rebuild, and the shadow mask draw applies it
                // A split projector's static part is kept anyway: it is redrawn within FS_SPOT_CACHE_MAX_AGE (a second),
                // so such a caster's shadow moves about once a second instead of every frame, which a flickering flame or
                // a scrolling sign never shows. Rejected, one of them anywhere in the cone made the projector cull, sort
                // and draw its whole frustum every frame (two projectors over a crowded place: 40 ms a frame on the main
                // thread). Whole maps (FSPerfSpotShadowCache) and local light cube faces still reject it.
                if (params->mTextureMatrix && !sFSStaticPartRecord)
                {
                    return;
                }
                if (params->mTextureMatrix)
                {
                    ++sFSStaticRejects[type == LLRenderPass::PASS_ALPHA ? FS_SR_TEX_ANIM_BLEND : FS_SR_TEX_ANIM]; // counted, kept
                }
                if (params->mTexture.notNull())
                {
                    textures.push_back(params->mTexture.get());
                }
                if (params->mGLTFMaterial.notNull() && params->mGLTFMaterial->mBaseColorTexture.notNull())
                {
                    textures.push_back(params->mGLTFMaterial->mBaseColorTexture.get());
                }
            }
        }
    }

    // the frustum's agent space box and the sphere around it, for the cheap rejects of
    // fsSpotCacheBeginFrame and fsSpotShadowStill
    const glm::mat4 inv_clip = glm::inverse(clip);
    glm::vec3 mn(FLT_MAX);
    glm::vec3 mx(-FLT_MAX);
    for (U32 c = 0; c < 8; ++c)
    {
        const glm::vec4 p = inv_clip * glm::vec4((c & 1) ? 1.f : -1.f, (c & 2) ? 1.f : -1.f, (c & 4) ? 1.f : -1.f, 1.f);
        if (std::fabs(p.w) < 1e-8f)
        {
            sFSStaticRejects[FS_SR_DEGENERATE] += sFSStaticPartRecord ? 1 : 0; // <FS:Trish/>
            return; // degenerate projection: keep nothing
        }
        const glm::vec3 v = glm::vec3(p) / p.w;
        mn = glm::min(mn, v);
        mx = glm::max(mx, v);
    }
    state.mClipMin = mn;
    state.mClipMax = mx;
    state.mClipCenter = (mn + mx) * 0.5f;
    state.mClipRadius = glm::length(mx - mn) * 0.5f;

    std::sort(textures.begin(), textures.end());
    textures.erase(std::unique(textures.begin(), textures.end()), textures.end());
    state.mMaskTextures.reserve(textures.size());
    for (LLViewerTexture* tex : textures)
    {
        state.mMaskTextures.emplace_back(tex, tex->getDiscardLevel());
    }
    textures.clear();
    state.mStaticOnly = true;
    sFSStaticAccepted += sFSStaticPartRecord ? 1 : 0; // <FS:Trish/>
}

// FSPerfSpotShadowSplit. A projector with an avatar, attachment, animesh or moving object in its frustum
// can't be kept by FSPerfSpotShadowCache, and re-rendering it means culling, sorting and drawing the
// whole scene in its frustum on the main thread every frame. Split, its map is drawn in two passes:
//  - static: only the region object and terrain partitions are culled and drawn; when what they drew
//    passes fsSpotShadowRecord (the same test FSPerfSpotShadowCache keeps a whole map by), its depth is
//    copied into mFSSpotStatic,
//  - dynamic: only the other partitions (bridges with the avatars' attachments and moving objects,
//    avatars, animesh, trees and grass) are culled and drawn over it.
// While the static part is still valid by the FSPerfSpotShadowCache rules (light unchanged, no static
// change noted in the frustum, same masks, less than a second old), a frame copies it back and draws
// the dynamic pass only. A static part that can't be kept (an animated alpha mask) leaves the slot to
// the whole render for a couple of seconds. Coloured translucent casters are only drawn by the static
// pass, and their colour map is kept with it: dynamic ones stay grey in the colour map while it is kept.
// Returns false when the caller renders the slot whole, as before.

// (FSSpotShadowStats: pipeline_shadows_internal.h)
FSSpotShadowStats sFSSpotStats;

void fs_log_spot_shadow_stats()
{
    FSSpotShadowStats& s = sFSSpotStats;
    if (gCubeSnapshot)
    {
        return;
    }
    ++s.mFrames;
    if (s.mLogTimer.getElapsedTimeF32() < 10.f)
    {
        return;
    }
    //if (s.mStill + s.mKept + s.mStaticDrawn + s.mWhole + s.mSkipped)
    if (s.mStill + s.mKept + s.mStaticDrawn + s.mWhole + s.mSkipped + s.mHeld) // <FS:Trish/> FSRenderProjectorShadowAvatarInterval
    {
        const F64 frames = (F64)llmax(s.mFrames, 1U);
        LL_INFOS("FSShadows") << llformat("Projector shadows over %u frames, per frame: kept whole %.2f, static part kept %.2f, "
                                          "static part drawn %.2f, drawn whole %.2f (with a coloured map %.2f), skipped %.2f; "
                                          "dynamic passes that drew something %.2f; ms per frame: dynamic passes %.2f, "
                                          "static parts and whole renders %.2f; drawn whole as the light moved %.2f",
                                          s.mFrames, s.mStill / frames, s.mKept / frames, s.mStaticDrawn / frames,
                                          s.mWhole / frames, s.mColored / frames, s.mSkipped / frames, s.mDynamic / frames,
                                          s.mDynamicMs / frames, s.mStaticMs / frames, s.mLightMoved / frames)
                              << LL_ENDL;
        // <FS:Trish> FSRenderProjectorShadowAvatarInterval and FSPerfProjectorShadowAvatarCull
        LL_INFOS("FSShadows") << llformat("Projector moving casters over the same frames, per frame: dynamic passes held %.2f, "
                                          "drawn when due to be held for an avatar near the camera %.2f; avatars tested %.2f, "
                                          "left out as too small in the map %.2f, left out as their shadow can't reach the "
                                          "view %.2f",
                                          s.mHeld / frames, s.mNearForced / frames, s.mAvatarsTested / frames,
                                          s.mAvatarsSmall / frames, s.mAvatarsUnseen / frames)
                              << LL_ENDL;
        // </FS:Trish>
        // <FS:Trish> FSPerfSpotShadowSplit: what kept a projector's static part from being kept
        LL_INFOS("FSShadows") << llformat("Projector static parts checked over the same frames: keepable %u; not keepable because of: "
                                          "a bridge %u, a partition %u (last type %u), a batch without a model matrix %u, an avatar batch %u, "
                                          "another model matrix %u, a degenerate projection %u; kept with animated textures in them "
                                          "(their shadow refreshed about once a second): alpha masked %u, alpha blended %u",
                                          sFSStaticAccepted, sFSStaticRejects[FS_SR_BRIDGE], sFSStaticRejects[FS_SR_PARTITION],
                                          sFSStaticRejectPartition, sFSStaticRejects[FS_SR_NO_MATRIX], sFSStaticRejects[FS_SR_AVATAR],
                                          sFSStaticRejects[FS_SR_OTHER_MATRIX], sFSStaticRejects[FS_SR_DEGENERATE],
                                          sFSStaticRejects[FS_SR_TEX_ANIM], sFSStaticRejects[FS_SR_TEX_ANIM_BLEND])
                              << LL_ENDL;
        // </FS:Trish>
    }
    // <FS:Trish>
    for (U32& count : sFSStaticRejects)
    {
        count = 0;
    }
    sFSStaticAccepted = 0;
    // </FS:Trish>
    s.mFrames = s.mSkipped = s.mStill = s.mKept = s.mStaticDrawn = s.mWhole = s.mColored = s.mDynamic = 0;
    s.mLightMoved = 0; // <FS:Trish/>
    s.mHeld = s.mNearForced = s.mAvatarsTested = s.mAvatarsSmall = s.mAvatarsUnseen = 0; // <FS:Trish/>
    s.mDynamicMs = s.mStaticMs = 0.0;
    s.mLogTimer.reset();
}

bool LLPipeline::fsRenderSpotShadowSplit(U32 slot, LLDrawable* light, const glm::mat4& view, const glm::mat4& proj,
                                         LLCamera& shadow_cam, LLCullResult& result, bool light_unchanged)
{
    if (slot >= FS_MAX_SPOT_SHADOWS)
    {
        return false;
    }
    static LLCachedControl<bool> split(gSavedSettings, "FSPerfSpotShadowSplit", false);
    SpotShadowState& state = mSpotShadowState[slot];
    LLRenderTarget& target = mSpotShadow[slot];
    LLRenderTarget& cache = mFSSpotStatic[slot];
    const U32 width = target.getWidth();
    const U32 height = target.getHeight();
    // <FS:Trish> A light that moved since its last render (a rotating or scripted fixture, a worn light) can't keep a
    // static part: split, it would draw a static and a dynamic pass, two culls and sorts, where one whole render does
    const bool fs_light_moved = !light_unchanged && !gCubeSnapshot;
    if (fs_light_moved && split && mFSSpotCacheInUse)
    {
        ++sFSSpotStats.mLightMoved;
    }
    // </FS:Trish>
    if (!split || !mFSSpotCacheInUse || gCubeSnapshot || gFrameTimeSeconds < state.mSplitRetryTime ||
        fs_light_moved || // <FS:Trish/>
        !target.getDepth() || !width || !height)
    {
        if (!gCubeSnapshot)
        {   // the whole render below replaces whatever was drawn over the static part, and its
            // fsSpotShadowRecord clears the change notes the kept static part was checked against
            state.mHasDynamic = false;
            state.mStaticCached = false;
            state.mDynamicFrame = mShadowFrame; // <FS:Trish/> FSRenderProjectorShadowAvatarInterval: the whole render draws them
            if (!split && cache.getDepth())
            {
                fsReleaseSpotStatic(slot);
            }
        }
        return false;
    }
    LL_PROFILE_ZONE_SCOPED_CATEGORY_PIPELINE;

    // <FS:Trish> mStaticDirty: a moving object in the cone is the dynamic pass's, it doesn't spoil the static part
    //const bool kept = light_unchanged && state.mStaticCached && state.mStaticOnly && !state.mDirty &&
    const bool kept = light_unchanged && state.mStaticCached && state.mStaticOnly && !state.mStaticDirty &&
    // </FS:Trish>
                      state.mStaticTex == target.getDepth() && cache.getDepth() &&
                      cache.getWidth() == width && cache.getHeight() == height &&
                      gFrameTimeSeconds >= state.mRenderTime &&
                      gFrameTimeSeconds - state.mRenderTime <= FS_SPOT_CACHE_MAX_AGE &&
                      fsSpotMasksUnchanged(state);

    // <FS:Trish> FSRenderProjectorShadowAvatarInterval: the static part is still valid and the map still holds it with
    // the moving casters of a recent frame over it; nothing is drawn, the map stays as it is
    if (kept && fsSpotDynamicHeld(slot, shadow_cam, proj))
    {
        ++sFSSpotStats.mHeld;
        return true;
    }
    // </FS:Trish>

    RenderSpotLight = light;
    LLTimer fs_stat_timer; // <FS:Trish/> fs_log_spot_shadow_stats
    if (kept)
    {
        ++sFSSpotStats.mKept; // <FS:Trish/>
        target.bindTarget();
        target.getViewport(gGLViewport);
        target.copyContents(cache, 0, 0, width, height, 0, 0, width, height, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
    }
    else
    {
        ++sFSSpotStats.mStaticDrawn; // <FS:Trish/>
        fsBeginSpotColoredShadow(slot, light); // before the target is bound
        target.bindTarget();
        target.getViewport(gGLViewport);
        target.clear();

        mFSShadowParts = FS_SHADOW_PARTS_STATIC;
        renderShadow(view, proj, shadow_cam, result, false);
        mFSShadowParts = FS_SHADOW_PARTS_ALL;
        fsEndSpotColoredShadow();
        sFSStaticPartRecord = true; // <FS:Trish/> counted by the diagnostics
        fsSpotShadowRecord(slot, result, proj * view);
        sFSStaticPartRecord = false; // <FS:Trish/>

        state.mStaticCached = false;
        if (state.mStaticOnly)
        {
            if (!cache.getDepth() || cache.getWidth() != width || cache.getHeight() != height)
            {
                cache.release();
                if (!cache.allocate(width, height, 0, true))
                {
                    cache.release();
                }
            }
            if (cache.getDepth())
            {
                cache.copyContents(target, 0, 0, width, height, 0, 0, width, height, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
                state.mStaticCached = true;
                state.mStaticTex = target.getDepth();
            }
        }
        if (!state.mStaticCached)
        {
            state.mSplitRetryTime = gFrameTimeSeconds + 2.f;
        }
        sFSSpotStats.mColored += mFSSpotColoredDrawn[slot] ? 1 : 0; // <FS:Trish/>
    }
    sFSSpotStats.mStaticMs += fs_stat_timer.getElapsedTimeAndResetF64() * 1000.0; // <FS:Trish/>

    // the dynamic casters over the static depth
    mFSShadowParts = FS_SHADOW_PARTS_DYNAMIC;
    fsBeginSpotAvatarPass(light, shadow_cam, proj, height); // <FS:Trish/> FSPerfProjectorShadowAvatarCull
    renderShadow(view, proj, shadow_cam, result, false);
    fsEndSpotAvatarPass(); // <FS:Trish/>
    mFSShadowParts = FS_SHADOW_PARTS_ALL;
    state.mDynamicFrame = mShadowFrame; // <FS:Trish/> FSRenderProjectorShadowAvatarInterval
    state.mHasDynamic = result.getVisibleGroupsSize() || result.getVisibleBridgeSize() || result.getVisibleListSize();
    // <FS:Trish> fs_log_spot_shadow_stats
    sFSSpotStats.mDynamicMs += fs_stat_timer.getElapsedTimeF64() * 1000.0;
    sFSSpotStats.mDynamic += state.mHasDynamic ? 1 : 0;
    // </FS:Trish>

    RenderSpotLight = nullptr;
    target.flush();
    return true;
}

void LLPipeline::fsReleaseSpotStatic(U32 slot)
{
    if (slot >= FS_MAX_SPOT_SHADOWS)
    {
        return;
    }
    SpotShadowState& state = mSpotShadowState[slot];
    state.mStaticCached = false;
    state.mStaticTex = 0;
    state.mHasDynamic = false;
    if (mFSSpotStatic[slot].getDepth())
    {
        mFSSpotStatic[slot].release();
    }
}

// <FS:Trish> FSPerfProjectorShadowAvatarCull and FSRenderProjectorShadowAvatarInterval.
// With avatars in a projector's cone, FSPerfSpotShadowSplit keeps the static part but culls, sorts and draws the
// avatars over it every frame: every attachment bridge in the cone is culled and sorted (LLSpatialBridge::setVisible,
// stateSort, postSort) and every rigged mesh skinned into the map, a few ms a frame per projector in a crowd. Two
// ways to do less of that:
//  - FSPerfProjectorShadowAvatarCull: an avatar is left out of a projector's map (fsShadowSkipsAvatar, so its body,
//    its attachment bridges at cull time and its rigged meshes) when it is too small in the map for its shadow to
//    show (FS_SPOT_AVATAR_MIN_TEXELS across), or when its shadow can't fall on anything in view: its box swept away
//    from the light out to the shadow camera's far clip misses the main view's frustum. The map is drawn the same
//    frame it is used, so a shadow out of view is never seen. While a mirror is in use the reach test is off, the
//    mirror sees what the main view doesn't. Your own avatar always casts.
//  - FSRenderProjectorShadowAvatarInterval: while the static part is kept (the light and the static casters
//    unchanged), the moving casters are redrawn only every N frames, the projectors taking turns; in between the
//    map is left as it is, static part and the last frame's moving casters together. An avatar near the camera
//    (FSRenderProjectorShadowAvatarNearCamera) that is large in the map and whose shadow reaches the view has
//    them redrawn every frame.

static constexpr F32 FS_SPOT_AVATAR_MIN_TEXELS = 3.f;          // smallest avatar, across in map texels, still drawn
static constexpr F32 FS_SPOT_AVATAR_LARGE_FRACTION = 1.f / 16.f; // of the map's height: large enough to redraw every frame

namespace
{
    // Centre, half size and bounding radius of agent space extents; false when they aren't usable
    bool fs_avatar_box(const LLVOAvatar* avatar, LLVector4a& center, LLVector4a& half, F32& radius)
    {
        const LLVector4a* ext = (avatar && avatar->mDrawable.notNull()) ? avatar->mDrawable->getSpatialExtents() : nullptr;
        if (!ext)
        {
            return false;
        }
        center.setAdd(ext[0], ext[1]);
        center.mul(0.5f);
        half.setSub(ext[1], ext[0]);
        half.mul(0.5f);
        radius = half.getLength3().getF32();
        const F32* c = center.getF32ptr();
        return llfinite(radius) && llfinite(c[0]) && llfinite(c[1]) && llfinite(c[2]) && radius < 1000.f;
    }

    // Map texels across the box's bounding sphere, seen from eye with the given scale (proj[1][1] * height / 2)
    F32 fs_texels_across(const LLVector3& eye, const LLVector4a& center, F32 radius, F32 texel_scale)
    {
        const F32 d = dist_vec(LLVector3(center.getF32ptr()), eye) - radius;
        if (d <= 0.1f)
        {
            return F32_MAX;
        }
        return 2.f * radius * texel_scale / d;
    }

    // Whether the shadow the box casts from a light at eye, out to far_clip, can fall inside view's frustum.
    // Conservative: the box of the caster's corners and their projections to far_clip, grown by how far the
    // sphere cap at far_clip bulges past the projected corners.
    bool fs_shadow_reaches_view(LLCamera& view, const LLVector3& eye, F32 far_clip, const LLVector4a& center,
                                const LLVector4a& half, F32 radius)
    {
        const LLVector3 c(center.getF32ptr());
        const F32 center_dist = dist_vec(c, eye);
        if (center_dist <= radius * 1.5f || center_dist < 0.01f)
        {
            return true; // the light is in or close to the box: its shadow spreads every way
        }
        const LLVector3 h(half.getF32ptr());
        LLVector3 mn(c - h);
        LLVector3 mx(c + h);
        for (U32 k = 0; k < 8; ++k)
        {
            const LLVector3 corner(c.mV[VX] + ((k & 1) ? h.mV[VX] : -h.mV[VX]),
                                   c.mV[VY] + ((k & 2) ? h.mV[VY] : -h.mV[VY]),
                                   c.mV[VZ] + ((k & 4) ? h.mV[VZ] : -h.mV[VZ]));
            const LLVector3 dir = corner - eye;
            const F32 len = dir.length();
            if (len < 0.01f)
            {
                return true;
            }
            if (len < far_clip)
            {
                const LLVector3 p = eye + dir * (far_clip / len);
                mn.set(llmin(mn.mV[VX], p.mV[VX]), llmin(mn.mV[VY], p.mV[VY]), llmin(mn.mV[VZ], p.mV[VZ]));
                mx.set(llmax(mx.mV[VX], p.mV[VX]), llmax(mx.mV[VY], p.mV[VY]), llmax(mx.mV[VZ], p.mV[VZ]));
            }
        }
        // the box subtends at most asin(radius / center_dist) (< 42 degrees here); the sphere cap at far_clip lies
        // at most far_clip * (1 / cos - 1) of that past the hull of the corners' projections
        const F32 sin_a = radius / center_dist;
        const F32 cos_a = sqrtf(llmax(0.f, 1.f - sin_a * sin_a));
        const F32 bulge = far_clip * (1.f / llmax(cos_a, 0.5f) - 1.f);
        LLVector4a box_center;
        LLVector4a box_half;
        box_center.set((mn.mV[VX] + mx.mV[VX]) * 0.5f, (mn.mV[VY] + mx.mV[VY]) * 0.5f, (mn.mV[VZ] + mx.mV[VZ]) * 0.5f);
        box_half.set((mx.mV[VX] - mn.mV[VX]) * 0.5f + bulge, (mx.mV[VY] - mn.mV[VY]) * 0.5f + bulge,
                     (mx.mV[VZ] - mn.mV[VZ]) * 0.5f + bulge);
        return view.AABBInFrustum(box_center, box_half) != 0;
    }

    // The main view for the reach test: the viewer camera, which the shadow passes don't change, without the
    // water or mirror clip plane a cull may have given it
    void fs_main_view(LLCamera& view)
    {
        view = *LLViewerCamera::getInstance();
        view.disableUserClipPlane();
    }
}

void LLPipeline::fsBeginSpotAvatarPass(LLDrawable* light, LLCamera& shadow_cam, const glm::mat4& proj, U32 height)
{
    static LLCachedControl<bool> avatar_cull(gSavedSettings, "FSPerfProjectorShadowAvatarCull", true);
    FSSpotAvatarPass& pass = mFSSpotAvatarPass;
    pass.mLight = nullptr;
    pass.mDecided.clear();
    if (!avatar_cull || gCubeSnapshot || !light || !height)
    {
        return;
    }
    pass.mLight = light;
    pass.mEye = shadow_cam.getOrigin();
    pass.mFar = shadow_cam.getFar();
    pass.mTexelScale = proj[1][1] * (F32)height * 0.5f;
    if (!llfinite(pass.mTexelScale) || pass.mTexelScale <= 0.f)
    {
        pass.mTexelScale = 0.f; // no size test
    }
    pass.mViewTest = !(RenderMirrors && mHeroProbeManager.mNearestHero.notNull());
    if (pass.mViewTest)
    {
        fs_main_view(pass.mView);
    }
}

void LLPipeline::fsEndSpotAvatarPass()
{
    mFSSpotAvatarPass.mLight = nullptr;
    mFSSpotAvatarPass.mDecided.clear();
}

bool LLPipeline::fsSpotPassSkipsAvatar(const LLVOAvatar* avatar)
{
    FSSpotAvatarPass& pass = mFSSpotAvatarPass;
    if (!pass.mLight || !avatar || avatar->isSelf())
    {
        return false;
    }
    // asked for every attachment bridge and rigged draw of the avatar: decided once a pass
    for (const auto& decided : pass.mDecided)
    {
        if (decided.first == avatar)
        {
            return decided.second;
        }
    }
    bool skip = false;
    LLVector4a center;
    LLVector4a half;
    F32 radius = 0.f;
    if (fs_avatar_box(avatar, center, half, radius))
    {
        ++sFSSpotStats.mAvatarsTested;
        if (pass.mTexelScale > 0.f && fs_texels_across(pass.mEye, center, radius, pass.mTexelScale) < FS_SPOT_AVATAR_MIN_TEXELS)
        {
            skip = true;
            ++sFSSpotStats.mAvatarsSmall;
        }
        else if (pass.mViewTest && !fs_shadow_reaches_view(pass.mView, pass.mEye, pass.mFar, center, half, radius))
        {
            skip = true;
            ++sFSSpotStats.mAvatarsUnseen;
        }
    }
    pass.mDecided.emplace_back(avatar, skip);
    return skip;
}

bool LLPipeline::fsSpotDynamicHeld(U32 slot, LLCamera& shadow_cam, const glm::mat4& proj)
{
    static LLCachedControl<U32> avatar_interval(gSavedSettings, "FSRenderProjectorShadowAvatarInterval", 2);
    static LLCachedControl<F32> near_camera(gSavedSettings, "FSRenderProjectorShadowAvatarNearCamera", 6.f);
    const U32 interval = llclamp((U32)avatar_interval, 1U, 8U);
    if (interval < 2 || gCubeSnapshot || slot >= FS_MAX_SPOT_SHADOWS)
    {
        return false;
    }
    const SpotShadowState& state = mSpotShadowState[slot];
    // drawn at most interval frames ago, and not this projector's turn (the turns are staggered by slot)
    if (mShadowFrame - state.mDynamicFrame >= interval || (mShadowFrame + slot) % interval == 0)
    {
        return false;
    }
    // an avatar near the camera, large in the map and casting into the view: redrawn every frame
    const F32 near_dist = near_camera;
    if (near_dist > 0.f)
    {
        const U32 height = mSpotShadow[slot].getHeight();
        const F32 texel_scale = proj[1][1] * (F32)height * 0.5f;
        const F32 large = (F32)height * FS_SPOT_AVATAR_LARGE_FRACTION;
        const LLVector3 eye = shadow_cam.getOrigin();
        const F32 far_clip = shadow_cam.getFar();
        const bool view_test = !(RenderMirrors && mHeroProbeManager.mNearestHero.notNull());
        LLCamera view;
        fs_main_view(view);
        const LLVector3 camera_pos = view.getOrigin();
        for (LLCharacter* character : LLCharacter::sInstances)
        {
            LLVOAvatar* avatar = (LLVOAvatar*)character;
            if (!avatar || avatar->isDead() || avatar->mDrawable.isNull())
            {
                continue;
            }
            // the ones that cast no shadow at all, as fsShadowDynamicBounds leaves them out
            if (isBeyondAvatarShadowDistance(avatar) || avatar->isTooSlow() || avatar->isImpostor() ||
                avatar->getOverallAppearance() == LLVOAvatar::AOA_INVISIBLE)
            {
                continue;
            }
            LLVector4a center;
            LLVector4a half;
            F32 radius = 0.f;
            if (!fs_avatar_box(avatar, center, half, radius))
            {
                continue;
            }
            if (dist_vec(LLVector3(center.getF32ptr()), camera_pos) - radius > near_dist ||
                !shadow_cam.AABBInFrustum(center, half))
            {
                continue;
            }
            if (llfinite(texel_scale) && texel_scale > 0.f && fs_texels_across(eye, center, radius, texel_scale) < large)
            {
                continue;
            }
            if (view_test && !fs_shadow_reaches_view(view, eye, far_clip, center, half, radius))
            {
                continue;
            }
            ++sFSSpotStats.mNearForced;
            return false;
        }
    }
    return true;
}
// </FS:Trish>

// Whether a projector program can take fs_spot_shadow_map (and fs_spot_shadow_depth) on units
// past its own, the same test fsBeginExtraSpotShadows makes at draw time.
bool LLPipeline::fsExtraSpotShadowUnitsFree() const
{
    static LLStaticHashedString s_spot_shadow_map("fs_spot_shadow_map");
    static LLStaticHashedString s_spot_shadow_depth("fs_spot_shadow_depth");

    const S32 limit = llmin(gGLManager.mNumTextureImageUnits, (S32)LL_NUM_TEXTURE_LAYERS);
    for (LLGLSLShader* shader : { &gDeferredSpotLightProgram, &gDeferredMultiSpotLightProgram })
    {
        if (!shader->mProgramObject || shader->getUniformLocation(s_spot_shadow_map) < 0)
        {
            continue;
        }
        const S32 needed = (shader->getUniformLocation(s_spot_shadow_depth) >= 0 && gGL.getDepthFetchSampler()) ? 2 : 1;
        if (shader->mActiveTextureChannels + needed <= limit)
        {
            return true;
        }
    }
    return false;
}

// After binding a projector program: when it samples slots 2+ (FS_SPOT_SHADOW_EXTRA), give
// fs_spot_shadow_map the first texture unit past the program's own, with a depth map bound so
// the unit never holds a texture of the wrong kind for the draw's samplers.
// With PCSS (FS_SPOT_PCSS_FETCH) fs_spot_shadow_depth takes the next unit: the same depth texture
// as fs_spot_shadow_map, read through the depth fetch sampler object (compare mode off). A
// sampler object belongs to the unit, not the texture, so it stays bound while
// fsBindExtraSpotShadow rebinds the light's map on both units, and fsEndExtraSpotShadows takes it
// off again; the texture's own compare state, which the hardware PCF on the other unit needs, is
// never touched.
// Coloured projector shadows (FS_SPOT_COLORED_SHADOW) take one more unit for fs_spot_colored_map,
// white until fsBindSpotColoredShadow binds a light's map.
void LLPipeline::fsBeginExtraSpotShadows(LLGLSLShader& shader)
{
    static LLStaticHashedString s_spot_shadow_map("fs_spot_shadow_map");
    static LLStaticHashedString s_spot_shadow_depth("fs_spot_shadow_depth");
    static LLStaticHashedString s_spot_colored_map("fs_spot_colored_map");
    static LLStaticHashedString s_spot_colored_valid("fs_spot_colored_valid");

    mFSSpotShadowUnit = -1;
    mFSSpotDepthUnit = -1;
    mFSSpotColoredUnit = -1;

    S32 next = shader.mActiveTextureChannels;
    const S32 limit = llmin(gGLManager.mNumTextureImageUnits, (S32)LL_NUM_TEXTURE_LAYERS);

    if (fsSpotShadowCount() > 2 && shader.getUniformLocation(s_spot_shadow_map) >= 0 && mSpotShadow[0].isComplete())
    {
        const U32 sampler = shader.getUniformLocation(s_spot_shadow_depth) >= 0 ? gGL.getDepthFetchSampler() : 0;
        const S32 needed = sampler ? 2 : 1;
        if (next + needed > limit)
        {
            LL_WARNS_ONCE("Shadow") << "No texture unit left for projector shadows past the first two" << LL_ENDL;
        }
        else
        {
            shader.uniform1i(s_spot_shadow_map, next);
            gGL.getTexUnit(next)->bind(&mSpotShadow[0], true);
            mFSSpotShadowUnit = next++;

            if (sampler)
            {
                shader.uniform1i(s_spot_shadow_depth, next);
                gGL.getTexUnit(next)->bind(&mSpotShadow[0], true);
                gGL.getTexUnit(next)->bindSampler(sampler);
                mFSSpotDepthUnit = next++;
            }
        }
    }

    if (shader.getUniformLocation(s_spot_colored_map) >= 0)
    {
        if (next >= limit)
        {
            LL_WARNS_ONCE("Shadow") << "No texture unit left for coloured projector shadows" << LL_ENDL;
        }
        else
        {
            shader.uniform1i(s_spot_colored_map, next);
            gGL.getTexUnit(next)->bindFast(LLViewerFetchedTexture::sWhiteImagep);
            mFSSpotColoredUnit = next++;
        }
        shader.uniform1f(s_spot_colored_valid, 0.f);
    }
}

// From setupSpotLight, for a light in slot 2+: its map and matrix. False leaves it unshadowed.
bool LLPipeline::fsBindExtraSpotShadow(LLGLSLShader& shader, U32 slot)
{
    static LLStaticHashedString s_spot_shadow_matrix("fs_spot_shadow_matrix");

    if (mFSSpotShadowUnit < 0 || slot < 2 || slot >= FS_MAX_SPOT_SHADOWS || !mSpotShadow[slot].isComplete())
    {
        return false;
    }

    gGL.getTexUnit(mFSSpotShadowUnit)->bind(&mSpotShadow[slot], true);
    if (mFSSpotDepthUnit >= 0)
    {
        gGL.getTexUnit(mFSSpotDepthUnit)->bind(&mSpotShadow[slot], true);
    }
    shader.uniformMatrix4fv(s_spot_shadow_matrix, 1, GL_FALSE, glm::value_ptr(mFSSpotShadowMatrix[slot]));
    static LLStaticHashedString s_spot_eye("fs_spot_shadow_eye_extra");
    const LLVector3 eye = fs_shadow_matrix_eye(mFSSpotShadowMatrix[slot]);
    shader.uniform3fv(s_spot_eye, 1, eye.mV);
    // The receiver plane's matrix (shadowUtil.glsl pcfDepthGradient), as fs_upload_shadow_plane_matrices
    // gives the first two slots theirs; a projector's matrix is a perspective one, invertible
    {
        static LLStaticHashedString s_spot_plane("fs_spot_shadow_plane_matrix");
        const glm::mat4 plane = glm::transpose(glm::inverse(mFSSpotShadowMatrix[slot]));
        shader.uniformMatrix4fv(s_spot_plane, 1, GL_FALSE, glm::value_ptr(plane));
    }
    return true;
}

void LLPipeline::fsEndExtraSpotShadows()
{
    if (mFSSpotShadowUnit >= 0)
    {
        gGL.getTexUnit(mFSSpotShadowUnit)->unbind(LLTexUnit::TT_TEXTURE);
        mFSSpotShadowUnit = -1;
    }
    if (mFSSpotDepthUnit >= 0)
    {
        gGL.getTexUnit(mFSSpotDepthUnit)->bindSampler(0);
        gGL.getTexUnit(mFSSpotDepthUnit)->unbind(LLTexUnit::TT_TEXTURE);
        mFSSpotDepthUnit = -1;
    }
    if (mFSSpotColoredUnit >= 0)
    {
        gGL.getTexUnit(mFSSpotColoredUnit)->unbind(LLTexUnit::TT_TEXTURE);
        mFSSpotColoredUnit = -1;
    }
}

// Coloured projector shadows (FSRenderColoredShadows and FSRenderColoredShadowsProjectors): light
// from a projector through stained glass or tinted surfaces is tinted. Every shadow slot, the
// stock two and the extra ones alike, gets an RGB10_A2 colour map that shares the slot's shadow
// depth. renderShadow draws the pass's alpha-blended casters into it after the opaque ones, with
// the sun cascades' caster programs and blending (drawColoredShadowCasters), and the projector's
// own draw multiplies its light by the map (fsSpotColoredShadowF.glsl): projectors are lit one at
// a time, so unlike the sun the tint needs no trip through the light map. A map stays valid while
// its light keeps its slot and its shadow isn't re-rendered (FSRenderSpotShadowUpdateInterval).
// The maps are allocated only while on, and only for slots that hold a light and have rendered
// its shadow since: as many texels as the slot's depth map at 4 bytes each (16 MB at the default
// 2048 square cap, RenderSpotShadowMaxResolution).

bool LLPipeline::fsSpotColoredShadowsOn() const
{
    static LLCachedControl<bool> colored_shadows(gSavedSettings, "FSRenderColoredShadows", false);
    static LLCachedControl<bool> colored_projectors(gSavedSettings, "FSRenderColoredShadowsProjectors", false);
    return colored_shadows && colored_projectors && gFSColoredShadowShaders && sRenderDeferred && RenderShadowDetail > 1;
}

// Before the slot's shadow target is bound for a re-render: the colour target is (re)allocated
// and (re)shares the depth when needed, and renderShadow is told to draw coloured casters.
void LLPipeline::fsBeginSpotColoredShadow(U32 slot, const LLDrawable* light)
{
    mFSSpotColoredSlot = -1;
    if (slot >= FS_MAX_SPOT_SHADOWS || gCubeSnapshot)
    {
        return;
    }

    mFSSpotColoredLight[slot] = light;
    mFSSpotColoredDrawn[slot] = false;

    LLRenderTarget& target = mFSSpotColoredTarget[slot];
    if (!fsSpotColoredShadowsOn())
    {
        if (target.isComplete())
        {
            target.release();
            mFSSpotColoredDepth[slot] = 0;
        }
        return;
    }

    LLRenderTarget& shadow = mSpotShadow[slot];
    const U32 depth = shadow.getDepth();
    if (!depth || shadow.isBoundInStack())
    {
        return;
    }

    if (!target.isComplete() || mFSSpotColoredDepth[slot] != depth ||
        target.getWidth() != shadow.getWidth() || target.getHeight() != shadow.getHeight())
    {
        target.release();
        mFSSpotColoredDepth[slot] = 0;
        if (!target.allocate(shadow.getWidth(), shadow.getHeight(), GL_RGB10_A2)) // as the sun cascades' (pipeline_coloredshadows.cpp)
        {
            LL_WARNS_ONCE("Rendering") << "Could not allocate the coloured projector shadow targets, projector shadows stay grey" << LL_ENDL;
            target.release();
            return;
        }
        // depth tested against the opaque casters of this projector, never written
        shadow.shareDepthBuffer(target);
        mFSSpotColoredDepth[slot] = depth;
    }
    mFSSpotColoredSlot = (S32)slot;
}

void LLPipeline::fsEndSpotColoredShadow()
{
    mFSSpotColoredSlot = -1;
}

// From setupSpotLight once the light's shadow slot is known (-1: unshadowed): its colour map and
// matrix, or white.
void LLPipeline::fsBindSpotColoredShadow(LLGLSLShader& shader, S32 slot)
{
    if (mFSSpotColoredUnit < 0)
    {
        return;
    }

    static LLStaticHashedString s_spot_colored_matrix("fs_spot_colored_matrix");
    static LLStaticHashedString s_spot_colored_valid("fs_spot_colored_valid");

    const bool valid = slot >= 0 && slot < (S32)FS_MAX_SPOT_SHADOWS && !gCubeSnapshot && mRT == &mMainRT &&
                       mFSSpotColoredDrawn[slot] && mFSSpotColoredTarget[slot].isComplete() &&
                       mFSSpotColoredLight[slot] == mShadowSpotLight[slot].get() &&
                       mFSSpotColoredDepth[slot] == mSpotShadow[slot].getDepth();
    LLTexUnit* unit = gGL.getTexUnit(mFSSpotColoredUnit);
    if (valid)
    {
        unit->bind(&mFSSpotColoredTarget[slot]);
        unit->setTextureFilteringOption(LLTexUnit::TFO_BILINEAR);
        unit->setTextureAddressMode(LLTexUnit::TAM_CLAMP);
        const glm::mat4& m = slot < 2 ? mSunShadowMatrix[slot + 4] : mFSSpotShadowMatrix[slot];
        shader.uniformMatrix4fv(s_spot_colored_matrix, 1, GL_FALSE, glm::value_ptr(m));
    }
    else
    {
        unit->bindFast(LLViewerFetchedTexture::sWhiteImagep);
    }
    shader.uniform1f(s_spot_colored_valid, valid ? 1.f : 0.f);
}

void LLPipeline::fsReleaseSpotColoredTargets()
{
    for (U32 i = 0; i < FS_MAX_SPOT_SHADOWS; ++i)
    {
        if (mFSSpotColoredTarget[i].isComplete() || mFSSpotColoredDepth[i])
        {
            mFSSpotColoredTarget[i].release();
        }
        mFSSpotColoredDepth[i] = 0;
        mFSSpotColoredDrawn[i] = false;
        mFSSpotColoredLight[i] = nullptr;
    }
}
// </FS:Trish>

static LLTrace::BlockTimerStatHandle FTM_GEN_SUN_SHADOW("Gen Sun Shadow");
static LLTrace::BlockTimerStatHandle FTM_GEN_SUN_SHADOW_SPOT_RENDER("Spot Shadow Render");

// (LLDisableOcclusionCulling: pipeline_shadows_internal.h)

// <FS:Trish> Only plain prims are skipped: terrain, trees, avatars and anything inside an
// attachment or animesh always cast. Object bounds are center and half size.
//static
bool LLPipeline::isShadowCasterTooSmall(LLSpatialGroup* group, F32 min_size)
{
    if (min_size <= 0.f)
    {
        return false;
    }

    LLSpatialPartition* part = group->getSpatialPartition();
    if (!part || part->mPartitionType != LLViewerRegion::PARTITION_VOLUME || part->isBridge())
    {
        return false;
    }

    const LLVector4a& half_size = group->getObjectBounds()[1];
    F32 largest = llmax(half_size[0], llmax(half_size[1], half_size[2])) * 2.f;
    return largest < min_size;
}
