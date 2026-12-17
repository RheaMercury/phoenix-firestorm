/**
 * @file pipeline_avataronly.cpp
 * @brief Rendering pipeline: avatar shadow distance and avatar-only rendering. Split from pipeline.cpp.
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

// </FS:Ansariel>

// <FS:Trish> Avatars only snapshot.
// LLViewerWindow::rawSnapshot renders each tile four times: the full scene, which sets the
// exposure and the SSR history and keeps shadow maps and reflection probes up to date, then the
// main camera with only avatars, their attachments and what the include options add (animesh by
// default, see isAvatarOnlyObject), first over a black background, then over a white one, and
// finally the coverage mask. Shadow maps, reflection probes, water
// reflections and HUDs still see the whole scene, so the avatars keep the lighting they have in
// the world.
//
// Coverage comes from comparing the two backgrounds in linear HDR, before exposure and tone
// mapping: blending is linear there, so where the background shows through the two frames differ
// by exactly the background difference, where the avatars are opaque they match, and over hair
// and other blended edges the difference is the transparency.

static constexpr F32 FS_AVATAR_ONLY_WHITE_LEVEL = 1.f;

// Avatars and animesh past FSRenderAvatarShadowDistance from the camera cast no shadow
//static
bool LLPipeline::isBeyondAvatarShadowDistance(const LLVOAvatar* avatar)
{
    static LLCachedControl<F32> avatar_shadow_distance(gSavedSettings, "FSRenderAvatarShadowDistance", 0.f);
    const F32 max_dist = avatar_shadow_distance;
    if (fsShadowSkipsAvatar(avatar))
    {
        return true;
    }
    if (max_dist <= 0.f || !avatar || avatar->isSelf())
    {
        return false;
    }
    // LLViewerCamera is the probe origin during probe captures; use the main camera, cached each frame
    return dist_vec_squared(avatar->getPositionAgent(), sShadowDistanceOrigin) > max_dist * max_dist;
}

// FSRenderAvatarShadowCascades: other avatars and animesh, with their rigged attachments, cast only
// into the nearest sun cascades. Each cascade draws every rigged mesh again, so in a crowd the far
// cascades were most of the avatars' shadow cost, for shadows a few texels across. Checked where the
// cascade is known: the avatar's own shadow draw, every rigged draw (LLRenderPass::uploadMatrixPalette)
// and the single pass shadow recording. Your own avatar always casts.
//static
bool LLPipeline::fsShadowSkipsAvatar(const LLVOAvatar* avatar)
{
    // FSRenderLocalLightShadowAvatarDistance: while a local light's shadow map face is drawn, other avatars
    // farther than that from the light cast nothing into it (checked at the same places as the cascades)
    if (sShadowRender && avatar && !avatar->isSelf())
    {
        static LLCachedControl<F32> lls_avatar_distance(gSavedSettings, "FSRenderLocalLightShadowAvatarDistance", 0.f);
        LLVector3 light_center;
        if (lls_avatar_distance > 0.f && gFSPointLightShadows.renderingLight(light_center))
        {
            const F32 d = lls_avatar_distance;
            if (dist_vec_squared(avatar->getPositionAgent(), light_center) > d * d)
            {
                return true;
            }
        }
    }
    // Projector and local light maps: an avatar beyond the light's reach (its radius, with 2 m for the avatar's size) can only
    // shadow ground the light doesn't light, yet every avatar in the cone (it reaches half as far again) was culled,
    // sorted and skinned into the map. FSRenderProjectorShadowAvatarDistance limits it further, as
    // FSRenderLocalLightShadowAvatarDistance does for the local light maps.
    if (sShadowRender && avatar && !avatar->isSelf() && RenderSpotLight && !gCubeSnapshot)
    {
        const LLVOVolume* spot = RenderSpotLight->getVOVolume();
        if (spot)
        {
            static LLCachedControl<F32> projector_avatar_distance(gSavedSettings, "FSRenderProjectorShadowAvatarDistance", 0.f);
            // The reach test by the avatar's bounds (attachments included), at least 2 m, so large avatars keep their shadow.
            const LLVector3 light_pos = RenderSpotLight->getPositionAgent();
            LLVector3 avatar_center = avatar->getPositionAgent();
            F32 avatar_radius = 2.f;
            const LLVector4a* ext = avatar->mDrawable.notNull() ? avatar->mDrawable->getSpatialExtents() : nullptr;
            if (ext)
            {
                LLVector4a center;
                LLVector4a half;
                center.setAdd(ext[0], ext[1]);
                center.mul(0.5f);
                half.setSub(ext[1], ext[0]);
                half.mul(0.5f);
                const F32 radius = half.getLength3().getF32();
                if (llfinite(radius) && llfinite(center.getF32ptr()[0]) && llfinite(center.getF32ptr()[1]) &&
                    llfinite(center.getF32ptr()[2]))
                {
                    avatar_center.set(center.getF32ptr());
                    avatar_radius = llmax(avatar_radius, radius);
                }
            }
            const F32 reach = spot->getLightRadius() + avatar_radius;
            if (dist_vec_squared(avatar_center, light_pos) > reach * reach)
            {
                return true;
            }
            LLVector3 fs_point_center; // a local light's shadow face sets RenderSpotLight too; it has its own setting
            if (projector_avatar_distance > 0.f && !gFSPointLightShadows.renderingLight(fs_point_center))
            {
                const F32 limit = projector_avatar_distance;
                if (dist_vec_squared(avatar->getPositionAgent(), light_pos) > limit * limit)
                {
                    return true;
                }
            }
            // FSPerfProjectorShadowAvatarCull: too small in the projector's map, or its shadow can't reach the view
            if (gPipeline.mFSSpotAvatarPass.mLight == RenderSpotLight && gPipeline.fsSpotPassSkipsAvatar(avatar))
            {
                return true;
            }
        }
    }
    if (!sShadowRender || gCubeSnapshot || !avatar || gPipeline.mFSSunShadowCascade < 0 || avatar->isSelf())
    {
        return false;
    }
    static LLCachedControl<U32> cascades(gSavedSettings, "FSRenderAvatarShadowCascades", 4);
    return gPipeline.mFSSunShadowCascade >= (S32)cascades;
}

//static
bool LLPipeline::isAvatarOnlyRender()
{
    return sAvatarOnlyPass != AVATAR_ONLY_OFF &&
           LLViewerCamera::sCurCameraID == LLViewerCamera::CAMERA_WORLD &&
           !gCubeSnapshot &&
           !sShadowRender &&
           !sReflectionRender &&
           !sRenderingHUDs;
}

//static
bool LLPipeline::canRenderAvatarOnly()
{
    static LLCachedControl<bool> has_hdr(gSavedSettings, "RenderHDREnabled", true);
    return sRenderDeferred &&
           gGLManager.mGLVersion > 4.05f && has_hdr() &&
           gFSAvatarMatteProgram.isComplete() &&
           // The vision sphere is a restriction, a cut-out of the avatars would get around it
           !RlvActions::hasBehaviour(RLV_BHVR_SETSPHERE);
}

// The include options. Options inspired by secondlife/viewer#6074 (shadoskill), built into the
// black and white passes here: whatever isAvatarOnlyObject keeps is drawn exactly like an
// attachment, over black and then over white, so the matte gives it the same soft coverage as hair
// and other blended edges. Its alpha comes from comparing the two renders, so unlike that PR no
// extra pass has to stamp a silhouette into the alpha channel, and nothing else changes in how the
// passes draw.

// The partitions the avatars only passes cull: the bridges attachments, seats and the selection
// live in, avatars and animesh, and with attachment particles on the world's particles, whose groups
// are then built with the attachments' particles only (LLParticlePartition::addGeometryCount).
//static
bool LLPipeline::isAvatarOnlyPartition(U32 partition)
{
    return partition == LLViewerRegion::PARTITION_BRIDGE ||
           partition == LLViewerRegion::PARTITION_AVATAR ||
           partition == LLViewerRegion::PARTITION_CONTROL_AV ||
           (sAvatarOnlyParticles && partition == LLViewerRegion::PARTITION_PARTICLE);
}

// root is the root object of a spatial bridge (LLSpatialBridge::setVisible, also on the parallel
// cull's worker threads: it only reads object state and what beginAvatarOnlySnapshot gathered
// before the passes) or an avatar (stateSort, where an animesh's impostor is drawn from).
//static
bool LLPipeline::isAvatarOnlyObject(const LLViewerObject* root)
{
    if (!root || root->isDead())
    {
        return false;
    }

    if (root->isAvatar())
    {
        const LLVOAvatar* avatarp = static_cast<const LLVOAvatar*>(root);
        if (!avatarp->isControlAvatar())
        {
            return true;
        }
        // An animesh is judged by its linkset
        root = static_cast<const LLControlAvatar*>(avatarp)->mRootVolp;
        if (!root || root->isDead())
        {
            return false;
        }
    }

    // Attachments, worn animesh included
    if (root->isAttachment())
    {
        return true;
    }

    if (sAvatarOnlyAnimesh && root->isAnimatedObject())
    {
        return true;
    }

    // A sitting avatar is a child of the root of the linkset it sits on, and that already gave the
    // linkset a bridge of its own (LLViewerObject::setDrawableParent makes the parent of an active
    // drawable active), so seats pass this filter without being touched.
    if (sAvatarOnlySitObjects && root->isSeat())
    {
        return true;
    }

    return sAvatarOnlySelectedObjects && sAvatarOnlySelectedRoots.count(root) > 0;
}

// Switches the avatars only pass. With attachment particles on, the world's particle groups are
// rebuilt when the passes start and when they end, so they hold the attachments' particles only
// while the passes run. The black and white passes share that build: nothing moves particles
// between them, so the matte compares the same particles.
//static
void LLPipeline::setAvatarOnlyPass(S32 pass)
{
    const bool was_on = sAvatarOnlyPass != AVATAR_ONLY_OFF;
    const bool is_on = pass != AVATAR_ONLY_OFF;
    sAvatarOnlyPass = pass;
    if (was_on != is_on && sAvatarOnlyParticles)
    {
        gPipeline.dirtyAvatarOnlyParticles();
    }
}

namespace
{
    class FSAvatarOnlyDirtyParticles : public OctreeTraveler
    {
    public:
        void visit(const OctreeNode* branch) override
        {
            LLSpatialGroup* group = (LLSpatialGroup*)branch->getListener(0);
            if (group && !group->isDead())
            {
                group->dirtyGeom();
                gPipeline.markRebuild(group);
            }
        }
    };
}

void LLPipeline::dirtyAvatarOnlyParticles()
{
    FSAvatarOnlyDirtyParticles dirty;
    for (LLViewerRegion* region : LLWorld::getInstance()->getRegionList())
    {
        LLSpatialPartition* part = region->getSpatialPartition(LLViewerRegion::PARTITION_PARTICLE);
        if (part && part->mOctree)
        {
            dirty.traverse(part->mOctree);
        }
    }
}

namespace
{
    // The avatars only snapshot preview session (see fs_check_avatar_only_session)
    constexpr F64 FS_AVATAR_ONLY_SESSION_SECONDS = 60.0;
    std::set<const LLViewerObject*> sFSAvatarOnlySessionRoots; // compared only, never dereferenced
    F64 sFSAvatarOnlyLastSnapshot = 0.0;
    bool sFSAvatarOnlySelectionChanged = false;
    boost::signals2::connection sFSAvatarOnlySelectionConnection;

    // Whole linksets, also when single prims are selected. Whatever can be selected is already in
    // view; RLVa's edit restrictions keep the rest out of the selection.
    void fs_avatar_only_selected_roots(std::set<const LLViewerObject*>& roots)
    {
        roots.clear();
        LLObjectSelectionHandle selection = LLSelectMgr::getInstance()->getSelection();
        for (LLObjectSelection::iterator iter = selection->begin(); iter != selection->end(); ++iter)
        {
            LLViewerObject* object = (*iter)->getObject();
            LLViewerObject* root = object ? object->getRootEdit() : nullptr;
            if (!root || root->isDead() || root->isAvatar() || root->isAttachment())
            {
                continue; // attachments are in already, HUDs never
            }
            roots.insert(root);
        }
    }

    // Whether nothing but the session keeps this linkset active
    bool fs_avatar_only_can_restore(LLDrawable* drawable)
    {
        LLViewerObject* root = drawable->getVObj();
        if (!root || root->isDead() || root->isAttachment() || root->isFlexible() || root->isAnimatedObject() ||
            root->getVelocity().lengthSquared() > 0.f || root->getAngularVelocity().lengthSquared() > 0.f)
        {
            return false;
        }
        for (LLViewerObject* child : root->getChildren())
        {
            if (child && (child->isAvatar() || child->isFlexible() || child->getVelocity().lengthSquared() > 0.f))
            {
                return false; // a sitting avatar, or a part that moves on its own
            }
        }
        return true;
    }
}

// Reads the include options once for the whole snapshot and gathers the selection
void LLPipeline::beginAvatarOnlySnapshot()
{
    static LLCachedControl<bool> animesh(gSavedSettings, "FSSnapshotAvatarsOnlyAnimesh", true);
    static LLCachedControl<bool> sit_objects(gSavedSettings, "FSSnapshotAvatarsOnlySitObjects", false);
    static LLCachedControl<bool> particles(gSavedSettings, "FSSnapshotAvatarsOnlyParticles", false);
    static LLCachedControl<bool> selected_objects(gSavedSettings, "FSSnapshotAvatarsOnlySelectedObjects", false);
    sAvatarOnlyAnimesh = animesh;
    sAvatarOnlySitObjects = sit_objects;
    sAvatarOnlyParticles = particles;
    sAvatarOnlySelectedObjects = selected_objects;
    sAvatarOnlySelectedRoots.clear();

    if (!sAvatarOnlySelectedObjects)
    {
        fs_end_avatar_only_session(true);
        return;
    }

    fs_avatar_only_selected_roots(sAvatarOnlySelectedRoots);
    if (sAvatarOnlySelectedRoots != sFSAvatarOnlySessionRoots)
    {
        fs_end_avatar_only_session(true); // another selection: what the last one made active goes back
    }
    sFSAvatarOnlySessionRoots = sAvatarOnlySelectedRoots;
    sFSAvatarOnlyLastSnapshot = LLFrameTimer::getElapsedSeconds();
    sFSAvatarOnlySelectionChanged = false;

    for (const LLViewerObject* root : sAvatarOnlySelectedRoots)
    {
        // A static linkset shares its octree groups, and their batched geometry, with whatever is
        // near it, so it can't be drawn on its own. makeActive() gives it a bridge of its own, as
        // happens when an object starts to move. The snapshot's first, full scene pass rebuilds its
        // geometry. It stays active for the rest of the preview session (fs_check_avatar_only_session):
        // making it active and static again for each preview refresh rebuilt it and the groups
        // around it twice a refresh.
        LLDrawable* drawable = root->mDrawable;
        if (drawable && !drawable->isDead() && drawable->isStatic() && drawable->getVOVolume())
        {
            drawable->makeActive();
            mAvatarOnlyActivated.push_back(drawable);
        }
    }
    if (!mAvatarOnlyActivated.empty() && !sFSAvatarOnlySelectionConnection.connected())
    {
        sFSAvatarOnlySelectionConnection =
            LLSelectMgr::getInstance()->mUpdateSignal.connect([]() { sFSAvatarOnlySelectionChanged = true; });
    }
}

void LLPipeline::endAvatarOnlySnapshot()
{
    setAvatarOnlyPass(AVATAR_ONLY_OFF);
    sAvatarOnlySelectedRoots.clear();
    // The linksets made active stay so until the preview session ends (fs_check_avatar_only_session)
}

// Once a frame while the preview session holds linksets it made active. It ends when the snapshot
// floater closes, the selected objects option is turned off, the selection changes, or no avatars
// only snapshot was taken for a minute (the floater left open on another layer).
void fs_check_avatar_only_session()
{
    static LLCachedControl<bool> selected_objects(gSavedSettings, "FSSnapshotAvatarsOnlySelectedObjects", false);
    bool over = !selected_objects || !LLFloaterReg::instanceVisible("snapshot") ||
                LLFrameTimer::getElapsedSeconds() - sFSAvatarOnlyLastSnapshot > FS_AVATAR_ONLY_SESSION_SECONDS;
    if (!over && sFSAvatarOnlySelectionChanged)
    {
        // The signal also fires when the selection's properties arrive: only another set of
        // linksets ends the session
        sFSAvatarOnlySelectionChanged = false;
        std::set<const LLViewerObject*> roots;
        fs_avatar_only_selected_roots(roots);
        over = roots != sFSAvatarOnlySessionRoots;
    }
    if (over)
    {
        fs_end_avatar_only_session(true);
    }
}

// Makes the linksets the session made active static again (restore), or only lets go of them
// (shutdown). Not one that has since become active for a reason of its own (it moves, an avatar
// sits on it, it turned flexible or animated): the viewer keeps those active, as it would have.
void fs_end_avatar_only_session(bool restore)
{
    if (restore)
    {
        for (LLPointer<LLDrawable>& drawable : gPipeline.mAvatarOnlyActivated)
        {
            if (drawable.notNull() && !drawable->isDead() && drawable->isActive() && fs_avatar_only_can_restore(drawable))
            {
                drawable->makeStatic(false);
            }
        }
    }
    gPipeline.mAvatarOnlyActivated.clear();
    sFSAvatarOnlySessionRoots.clear();
    sFSAvatarOnlySelectionChanged = false;
    sFSAvatarOnlySelectionConnection.disconnect();
}

// Fill every pixel no geometry was drawn to with the background level. The point sits just in
// front of the far plane, so GL_LESS passes only where the depth buffer still holds its clear
// value, ahead of the alpha pools so blended edges mix with it. Only colour is written: the
// screen's alpha is glow.
void LLPipeline::renderAvatarOnlyBackground()
{
    LL_PROFILE_GPU_ZONE("avatar only background");

    const F32 level = sAvatarOnlyPass == AVATAR_ONLY_WHITE ? FS_AVATAR_ONLY_WHITE_LEVEL : 0.f;

    gGL.matrixMode(LLRender::MM_PROJECTION);
    gGL.pushMatrix();
    gGL.loadIdentity();
    gGL.matrixMode(LLRender::MM_MODELVIEW);
    gGL.pushMatrix();
    gGL.loadIdentity();

    gDebugProgram.bind();
    gGL.getTexUnit(0)->unbind(LLTexUnit::TT_TEXTURE);
    gGL.setColorMask(true, false);
    {
        LLGLDepthTest depth(GL_TRUE, GL_FALSE, GL_LESS);
        LLGLDisable blend(GL_BLEND);
        LLGLDisable cull(GL_CULL_FACE);

        const F32 z = 0.99999f;
        gGL.diffuseColor4f(level, level, level, 1.f);
        gGL.begin(LLRender::TRIANGLES);
        gGL.vertex3f(-1.f, -1.f, z);
        gGL.vertex3f(3.f, -1.f, z);
        gGL.vertex3f(-1.f, 3.f, z);
        gGL.end();
        gGL.flush();
    }
    gDebugProgram.unbind();

    gGL.matrixMode(LLRender::MM_PROJECTION);
    gGL.popMatrix();
    gGL.matrixMode(LLRender::MM_MODELVIEW);
    gGL.popMatrix();
    gGLLastMatrix = NULL;
    gGL.loadMatrix(gGLModelView);
}

// White pass: compare with the black frame kept by the black pass. Writes the coverage to
// mAvatarOnlyAlpha and the un-premultiplied avatar colour to mAvatarOnlyColor, which is then tone
// mapped in place of the screen.
bool LLPipeline::renderAvatarOnlyMatte()
{
    const U32 width = mRT->screen.getWidth();
    const U32 height = mRT->screen.getHeight();
    if (!gFSAvatarMatteProgram.isComplete() || !mAvatarOnlyBlack.isComplete() ||
        mAvatarOnlyBlack.getWidth() != width || mAvatarOnlyBlack.getHeight() != height)
    {
        LL_WARNS("Snapshot") << "Avatars only snapshot: no black pass to compare with" << LL_ENDL;
        return false;
    }
    if (!fs_ensure_target(mAvatarOnlyColor, width, height, GL_RGBA16F) ||
        !fs_ensure_target(mAvatarOnlyAlpha, width, height, GL_RGBA8))
    {
        LL_WARNS("Snapshot") << "Avatars only snapshot: could not allocate the matte targets" << LL_ENDL;
        return false;
    }

    LL_PROFILE_GPU_ZONE("avatar only matte");

    static LLStaticHashedString s_output_alpha("output_alpha");
    static LLStaticHashedString s_bg_level("bg_level");
    static LLStaticHashedString s_exposure("exposure");
    static LLCachedControl<F32> exposure(gSavedSettings, "RenderExposure", 1.f);

    LLGLDepthTest depth(GL_FALSE, GL_FALSE);
    LLGLDisable blend(GL_BLEND);

    for (S32 output_alpha = 0; output_alpha < 2; ++output_alpha)
    {
        LLRenderTarget& dst = output_alpha ? mAvatarOnlyAlpha : mAvatarOnlyColor;
        dst.bindTarget();
        gFSAvatarMatteProgram.bind();
        gFSAvatarMatteProgram.bindTexture(LLShaderMgr::DEFERRED_DIFFUSE, &mAvatarOnlyBlack, false, LLTexUnit::TFO_POINT);
        gFSAvatarMatteProgram.bindTexture(LLShaderMgr::ALTERNATE_DIFFUSE_MAP, &mRT->screen, false, LLTexUnit::TFO_POINT);
        gFSAvatarMatteProgram.uniform1f(s_bg_level, FS_AVATAR_ONLY_WHITE_LEVEL);
        gFSAvatarMatteProgram.uniform1i(s_output_alpha, output_alpha);
        // Where white is after exposure, for additive light (attachment particles)
        gFSAvatarMatteProgram.bindTexture(LLShaderMgr::EXPOSURE_MAP, &mExposureMap);
        gFSAvatarMatteProgram.uniform1f(s_exposure, llclamp((F32)exposure, 0.5f, 4.f)); // as the tone mapper clamps it
        fsDrawScreenTriangle(mScreenTriangleVB);
        gFSAvatarMatteProgram.unbind();
        dst.flush();
    }

    return true;
}

// Alpha pass: present the coverage through the same final pass and viewport as the colour, so the
// two read back pixel for pixel alike, tiled, single-pass high resolution and supersampled.
void LLPipeline::presentAvatarOnlyAlpha()
{
    if (!mAvatarOnlyAlpha.isComplete())
    {
        LL_WARNS("Snapshot") << "Avatars only snapshot: no matte to present" << LL_ENDL;
        return;
    }

    gGLViewport[0] = gViewerWindow->getWorldViewRectRaw().mLeft;
    gGLViewport[1] = gViewerWindow->getWorldViewRectRaw().mBottom;
    gGLViewport[2] = gViewerWindow->getWorldViewRectRaw().getWidth();
    gGLViewport[3] = gViewerWindow->getWorldViewRectRaw().getHeight();
    glViewport(gGLViewport[0], gGLViewport[1], gGLViewport[2], gGLViewport[3]);

    gDeferredPostNoDoFProgram.bind();
    gDeferredPostNoDoFProgram.bindTexture(LLShaderMgr::DEFERRED_DIFFUSE, &mAvatarOnlyAlpha);
    gDeferredPostNoDoFProgram.bindTexture(LLShaderMgr::DEFERRED_DEPTH, &mRT->deferredScreen, true);
    gDeferredPostNoDoFProgram.uniform2f(LLShaderMgr::DEFERRED_SCREEN_RES, (GLfloat)mAvatarOnlyAlpha.getWidth(), (GLfloat)mAvatarOnlyAlpha.getHeight());
    {
        LLGLDepthTest depth_test(GL_TRUE, GL_TRUE, GL_ALWAYS);
        fsDrawScreenTriangle(mScreenTriangleVB);
    }
    gDeferredPostNoDoFProgram.unbind();

    LLVertexBuffer::unbind();
    LLGLState::checkStates();
}

void LLPipeline::releaseAvatarOnlyTargets()
{
    mAvatarOnlyBlack.release();
    mAvatarOnlyColor.release();
    mAvatarOnlyAlpha.release();
}
// </FS:Trish>
