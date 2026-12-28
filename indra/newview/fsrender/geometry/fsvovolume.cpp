/**
 * @file fsvovolume.cpp
 * @brief LLVOVolume's and LLVolumeGeometryManager's Firestorm code (terse update resyncs, reflection probe
 * registration, mesh face swaps, media URL filter, skin bake batching), kept out of llvovolume.cpp
 *
 * $LicenseInfo:firstyear=2026&license=viewerlgpl$
 * Phoenix Firestorm Viewer Source Code
 * Copyright (C) 2010, Linden Research, Inc.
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

#include "fsrender/geometry/fsvovolume.h"
#include "fsstatslog.h"

#include "llvovolume.h"
#include "fsrender/gpudriven/fsgpudrivenpbr.h" // fsGDDPBRMaterialChanged

#include <unordered_map>

#include "llagentcamera.h" // gAgentCamera (FSRenderEffectiveDrawDistance)
#include "llappviewer.h" // gFrameTimeSeconds
#include "llavatarappearancedefines.h"
#include "llcallbacklist.h"
#include "lldatapacker.h"
#include "lldrawable.h"
#include "llface.h" // Weather: fs_face_weather_avatar
#include "llvoavatar.h"
#include "llfetchedgltfmaterial.h"
#include "llframetimer.h"
#include "llgltfmaterial.h"
#include "llmeshrepository.h" // gMeshRepo
#include "lltextureentry.h"
#include "llviewercontrol.h"
#include "llviewerobjectlist.h"
#include "llviewercamera.h" // FSRenderEffectiveDrawDistance
#include "llviewerregion.h"
#include "llviewertexture.h"
#include "llviewertextureanim.h" // fs_texture_anim_skipped: when updateClass next looks at an off-screen one
#include "llvoavatarself.h" // FSRenderEffectiveDrawDistance: the object the agent sits on
#include "message.h"
#include "pipeline.h"

namespace
{
constexpr size_t LARGE_LINKSET_RESYNC_THRESHOLD = 128;
constexpr F64 LARGE_LINKSET_RESYNC_INTERVAL_SEC = 10.;
constexpr F64 LARGE_LINKSET_RESYNC_QUIET_SEC = 1.;
constexpr F64 LARGE_LINKSET_RESYNC_MAX_WAIT_SEC = 10.;

void requestTEFullResync(LLViewerObject* objectp)
{
    LLViewerRegion* regionp = objectp->getRegion();
    const U32 local_id = objectp->getLocalID();
    if (!regionp || !local_id) return;

    struct Retry
    {
        F64 expires;
        F64 last_request;
        U32 attempts;
    };
    static std::unordered_map<LLUUID, Retry> retries;
    static F64 next_window = 0.;
    static U32 requests = 0;
    const F64 now = LLFrameTimer::getTotalSeconds();
    if (now >= next_window)
    {
        next_window = now + 1.;
        requests = 0;
        for (auto it = retries.begin(); it != retries.end();)
        {
            if (now >= it->second.expires) it = retries.erase(it);
            else ++it;
        }
    }
    if (requests >= 32) return;
    auto it = retries.find(objectp->getID());
    if (it == retries.end())
    {
        if (retries.size() >= 4096) return;
        it = retries.emplace(objectp->getID(), Retry{ now + 60., now - 1., 0 }).first;
    }
    Retry& retry = it->second;
    if (retry.attempts >= 3 || now - retry.last_request < 1.) return;
    retry.last_request = now;
    ++retry.attempts;
    ++requests;
    // The normal world cache-miss pass sends these together. Do not flush all
    // regions' pending recovery work for every individual malformed update.
    regionp->addCacheMissFull(local_id);
}

// Terse updates are unreliable; for very large linksets, alpha/TE bursts can
// leave random child links visually stale. Resync the whole linkset once a
// burst has gone quiet (or has run for too long), at most once per interval.
// The queued misses are sent by the per-frame LLWorld::requestCacheMisses().
struct LinksetResyncState
{
    F64 last_te_update = 0.;
    F64 pending_since = 0.;
    F64 last_resync = -LARGE_LINKSET_RESYNC_INTERVAL_SEC;
    bool pending = false;
};
std::unordered_map<LLUUID, LinksetResyncState> sLinksetResync;

void flushLargeLinksetResync(const LLUUID& root_id)
{
    auto it = sLinksetResync.find(root_id);
    if (it == sLinksetResync.end())
    {
        return;
    }

    LinksetResyncState& state = it->second;
    const F64 now = LLFrameTimer::getTotalSeconds();
    if (now - state.last_te_update < LARGE_LINKSET_RESYNC_QUIET_SEC &&
        now - state.pending_since < LARGE_LINKSET_RESYNC_MAX_WAIT_SEC)
    {
        doAfterInterval([root_id]() { flushLargeLinksetResync(root_id); }, (F32)LARGE_LINKSET_RESYNC_QUIET_SEC);
        return;
    }

    state.pending = false;
    state.last_resync = now;

    LLViewerObject* rootp = gObjectList.findObject(root_id);
    LLViewerRegion* regionp = rootp ? rootp->getRegion() : nullptr;
    if (!rootp || rootp->isDead() || !regionp)
    {
        sLinksetResync.erase(it);
        return;
    }

    if (U32 root_local_id = rootp->getLocalID())
    {
        regionp->addCacheMissFull(root_local_id);
    }

    for (const auto& child_ptr : rootp->getChildren())
    {
        LLViewerObject* childp = child_ptr.get();
        if (childp && childp->getLocalID())
        {
            regionp->addCacheMissFull(childp->getLocalID());
        }
    }
}

void requestLargeLinksetResync(LLVOVolume* objectp)
{
    if (!objectp)
    {
        return;
    }

    LLViewerObject* rootp = objectp->getRootEdit();
    if (!rootp || !objectp->getRegion())
    {
        return;
    }

    if ((rootp->getChildren().size() + 1) < LARGE_LINKSET_RESYNC_THRESHOLD)
    {
        return;
    }

    const F64 now = LLFrameTimer::getTotalSeconds();

    static F64 next_prune = 0.;
    if (now >= next_prune)
    {
        next_prune = now + 60.;
        for (auto it = sLinksetResync.begin(); it != sLinksetResync.end();)
        {
            if (!it->second.pending && now - it->second.last_te_update > 60.) it = sLinksetResync.erase(it);
            else ++it;
        }
    }

    const LLUUID root_id = rootp->getID();
    LinksetResyncState& state = sLinksetResync[root_id];
    state.last_te_update = now;
    if (state.pending)
    {
        return;
    }

    state.pending = true;
    state.pending_since = now;
    const F64 delay = llmax(LARGE_LINKSET_RESYNC_QUIET_SEC, state.last_resync + LARGE_LINKSET_RESYNC_INTERVAL_SEC - now);
    doAfterInterval([root_id]() { flushLargeLinksetResync(root_id); }, (F32)delay);
}
} // namespace

bool gltf_blend_has_transparency(const LLGLTFMaterial* mat)
{
    if (!mat || (mat->mAlphaMode != LLGLTFMaterial::ALPHA_MODE_BLEND &&
        mat->mAlphaMode != LLGLTFMaterial::ALPHA_MODE_MASK))
    {
        return false;
    }

    if (mat->mAlphaMode == LLGLTFMaterial::ALPHA_MODE_BLEND)
    {
        if (mat->mBaseColor.mV[3] < 0.999f)
        {
            return true;
        }
    }
    else if (mat->mAlphaMode == LLGLTFMaterial::ALPHA_MODE_MASK)
    {
        if (mat->mBaseColor.mV[3] + 0.0001f < mat->mAlphaCutoff)
        {
            return true;
        }
    }

    const LLFetchedGLTFMaterial* fetched = dynamic_cast<const LLFetchedGLTFMaterial*>(mat);
    if (fetched && fetched->mBaseColorTexture.notNull())
    {
        const S32 comps = fetched->mBaseColorTexture->getComponents();
        return (comps == 4 || comps == 2);
    }

    return mat->mTextureId[LLGLTFMaterial::GLTF_TEXTURE_INFO_BASE_COLOR].notNull();
}

// TE data in a terse update, from LLVOVolume::processUpdateMessage; an update that couldn't be applied
// asks for a full one, and large linksets are resynced after a burst
S32 LLVOVolume::fsUnpackTerseTE(LLMessageSystem* mesgsys, U32 block_num, S32 texture_length, EObjectUpdateType update_type)
{
    // TE data in terse updates is serialized through LLDataPacker::packBinaryData(),
    // which adds a 4-byte length prefix in front of the TE payload.
    constexpr S32 max_texture_dp_size = (S32)LLTEContents::MAX_TE_BUFFER + (S32)sizeof(S32);
    U8 tdpbuffer[max_texture_dp_size];
    S32 result = TEM_INVALID;
    if (texture_length >= max_texture_dp_size)
    {
        LL_WARNS("TEXTUREENTRY") << "Excessive terse TextureEntry size " << texture_length
                                 << " for object " << getID() << ". Rejecting update." << LL_ENDL;
    }
    else
    {
        LLDataPackerBinaryBuffer tdp(tdpbuffer, texture_length);
        mesgsys->getBinaryDataFast(_PREHASH_ObjectData, _PREHASH_TextureEntry,
            tdpbuffer, 0, block_num, texture_length);
        result = unpackTEMessage(tdp);
    }

    // If a terse TE update arrives before this object has valid TE state,
    // the update can be effectively dropped. Ask for a full update to resync.
    if (update_type == OUT_TERSE_IMPROVED &&
        (result == TEM_INVALID || (result == TEM_CHANGE_NONE && getNumTEs() == 0)))
    {
        requestTEFullResync(this);
    }
    else if (update_type == OUT_TERSE_IMPROVED && texture_length > 0)
    {
        requestLargeLinksetResync(this);
    }
    return result;
}

// FSMeshLODRebuild
void LLVOVolume::fsNotifyFacesReplaced()
{
    mSculptChanged = true;
    if (mDrawable.notNull())
    {
        gPipeline.markRebuild(mDrawable, LLDrawable::REBUILD_GEOMETRY);
    }
}

// LL #1173: see LLVOVolume::updateReflectionProbePtr, which calls this
void LLVOVolume::fsUpdateReflectionProbePtr()
{
    if (isReflectionProbe() && getReflectionProbeIsMirror())
    {
        // Geenz: This is a special case - what we want here is a hero probe.
        // What we want to do here is instantiate a hero probe from the hero probe manager.
        mReflectionProbe = nullptr;
        gPipeline.mHeroProbeManager.registerViewerObject(this); // no-op if already registered
        mIsHeroProbe = true;
    }
    else
    {
        if (mIsHeroProbe)
        {
            gPipeline.mHeroProbeManager.unregisterViewerObject(this);
            mIsHeroProbe = false;
        }

        if (!isReflectionProbe())
        {
            mReflectionProbe = nullptr;
        }
        else if (mReflectionProbe.isNull())
        {
            mReflectionProbe = gPipeline.mReflectionMapManager.registerViewerObject(this);
        }
    }
}

// URLs of the browser's own pages (error pages, blank pages, page-made data and blob
// URLs) mean nothing to other viewers and are never broadcast
bool fs_is_internal_media_url(const std::string& url)
{
    static const char* const internal_schemes[] = { "data:", "about:", "blob:", "javascript:", "chrome:", "chrome-error:",
                                                    "chrome-extension:", "devtools:", "view-source:", "file:" };
    std::string lower = url.substr(0, 24);
    LLStringUtil::toLower(lower);
    LLStringUtil::trimHead(lower);
    for (const char* scheme : internal_schemes)
    {
        if (lower.rfind(scheme, 0) == 0)
        {
            return true;
        }
    }
    return false;
}

// Skin SSS (FSRenderSkinBakesOnly): whether this rigged face shows one of the avatar's bakes
// (Bakes on Mesh). The texture entry keeps the IMG_USE_BAKED_* id while the face draws the avatar's
// composited bake (LLViewerObject::refreshBakeTexture swaps only the image); PBR uses its base colour.
bool fs_face_skin_bake(bool rigged, const LLGLTFMaterial* gltf_mat, const LLTextureEntry* te)
{
    bool skin_bake = false;
    if (rigged)
    {
        const LLUUID& bake_id = gltf_mat ? gltf_mat->mTextureId[LLGLTFMaterial::GLTF_TEXTURE_INFO_BASE_COLOR] : te->getID();
        skin_bake = LLAvatarAppearanceDefines::LLAvatarAppearanceDictionary::isBakedImageId(bake_id);
    }
    return skin_bake;
}

// Weather (FSWeatherOnAvatars): a rigged mesh face that belongs to the face, which takes no snow: mesh eyes, teeth, a
// tongue, a lips or make-up layer. Snow on them looked wrong (snow on the tongue and teeth), and the patches, sized to
// the whole mesh, came out as blotches on features that small. A face here is moved only by the face rig's bones
// (mFace*, which include the jaw, lips, teeth and tongue) and the eye bones, with the head (mHead, mSkull) allowed too,
// and most of its vertices follow a face or eye bone more than any other: hair moved by the head with a few forehead
// bones for its fringe keeps its snow. Meshes are often exported with a joint list padded with bones they carry no
// weight on, so when the names alone don't settle it, the weights of this face's vertices do. A body stops at its first
// vertex on another bone. A skin or volume face not loaded yet counts as not a face.
static bool fs_face_only_skin(const LLViewerObject* obj, const LLFace* facep)
{
    const LLVOVolume* vol = obj ? dynamic_cast<const LLVOVolume*>(obj) : nullptr;
    const LLMeshSkinInfo* skin = vol ? vol->getSkinInfo() : nullptr;
    if (!skin || skin->mJointNames.empty())
    {
        return false;
    }
    enum : U8 { OTHER, HEAD, FACE };
    std::vector<U8> kind(skin->mJointNames.size(), OTHER);
    bool all_face = true;
    bool any_face = false;
    for (size_t j = 0; j < skin->mJointNames.size(); ++j)
    {
        const std::string& joint = skin->mJointNames[j];
        if (joint.compare(0, 5, "mFace") == 0 || joint == "mEyeLeft" || joint == "mEyeRight")
        {
            kind[j] = FACE;
        }
        else if (joint == "mHead" || joint == "mSkull")
        {
            kind[j] = HEAD;
        }
        all_face = all_face && kind[j] == FACE;
        any_face = any_face || kind[j] == FACE;
    }
    if (all_face || !any_face)
    {
        return all_face;
    }

    const LLVolume* volume = vol->getVolume();
    const S32 te = facep ? facep->getTEOffset() : -1;
    if (!volume || te < 0 || te >= volume->getNumVolumeFaces())
    {
        return false;
    }
    const LLVolumeFace& vf = volume->getVolumeFace(te);
    if (!vf.mWeights || vf.mNumVertices <= 0)
    {
        return false;
    }
    constexpr F32 TRACE_WEIGHT = 0.01f;
    const S32 joints = (S32)kind.size();
    S32 face_led = 0; // vertices that follow a face or eye bone the most
    for (S32 v = 0; v < vf.mNumVertices; ++v)
    {
        const F32* w = vf.mWeights[v].getF32ptr();
        F32 best = -1.f;
        bool best_face = false;
        for (U32 k = 0; k < 4; ++k)
        {
            const S32 i = llfloor(w[k]);
            const F32 weight = w[k] - (F32)i;
            if (weight <= TRACE_WEIGHT)
            {
                continue;
            }
            if (i < 0 || i >= joints || kind[i] == OTHER)
            {
                return false;
            }
            if (weight > best)
            {
                best = weight;
                best_face = kind[i] == FACE;
            }
        }
        face_led += best_face ? 1 : 0;
    }
    return face_led * 2 > vf.mNumVertices;
}

// Weather (FSWeatherOnAvatars): a prim or unrigged mesh worn on the mouth (teeth, a tongue, a cigarette's filter): no
// snow inside the mouth
constexpr S32 FS_ATTACH_MOUTH = 11;

// Weather (FSWeatherOnAvatars): FSAvatarWeather::slot maps a worn animesh's control avatar to its wearer
LLVOAvatar* fs_face_weather_avatar(bool rigged, const LLGLTFMaterial* gltf_mat, const LLTextureEntry* te, LLFace* facep,
                                   const LLViewerObject* pObj, bool& face)
{
    face = false;
    if (rigged)
    {
        // no snow on the face (the head bake), the eyes bake, or a mesh of the face: eyes, teeth, tongue, lips
        const LLUUID& bake_id = gltf_mat ? gltf_mat->mTextureId[LLGLTFMaterial::GLTF_TEXTURE_INFO_BASE_COLOR] : te->getID();
        face = bake_id == IMG_USE_BAKED_HEAD || bake_id == IMG_USE_BAKED_EYES || fs_face_only_skin(pObj, facep);
    }
    else if (pObj->isAttachment() && ATTACHMENT_ID_FROM_STATE(pObj->getRootEdit()->getAttachmentState()) == FS_ATTACH_MOUTH)
    {
        face = true;
    }
    if (pObj->isHUDAttachment())
    {
        return nullptr;
    }
    return facep->mAvatar ? facep->mAvatar : pObj->isAttachment() ? pObj->getAvatar() : nullptr;
}

// LLVOVolume::animateTextures, in place of its test for a live drawable: true when this call animates nothing. The
// texture matrix and render batch are prepared once even while off-screen, the animation runs only while visible.
// One that animates nothing is looked at again (LLViewerTextureAnim::updateClass) only every FS_TEXTURE_ANIM_IDLE_PERIOD
// frames, each in its own frame of the period: walking every animation in the region each frame only to find most
// of them off screen cost about 0.4 ms a frame. One coming into view starts at most that many frames late.
constexpr U32 FS_TEXTURE_ANIM_IDLE_PERIOD = 4;
static bool fs_texture_anim_idle(LLVOVolume* vol)
{
    if (LLViewerTextureAnim* anim = vol->mTextureAnimp)
    {
        const U32 frame = (U32)LLFrameTimer::getFrameCount();
        const U32 phase = (U32)(((uintptr_t)anim >> 6) % FS_TEXTURE_ANIM_IDLE_PERIOD);
        anim->mFSNextCheckFrame = frame + FS_TEXTURE_ANIM_IDLE_PERIOD - ((frame + phase) % FS_TEXTURE_ANIM_IDLE_PERIOD);
    }
    return true;
}

bool fs_texture_anim_skipped(LLVOVolume* vol, bool& mTextureAnimWasVisible, bool& mTextureAnimPrepared)
{
    if (vol->isDead() || !vol->mDrawable || !vol->mTextureAnimp || vol->mDrawable->getNumFaces() == 0)
    {
        mTextureAnimWasVisible = false;
        return fs_texture_anim_idle(vol);
    }

    const bool visible = vol->isVisible();
    const bool became_visible = visible && !mTextureAnimWasVisible;
    mTextureAnimWasVisible = visible;

    // Prepare the texture matrix and render batch once even while off-screen,
    // then avoid ongoing animation work until the object is visible.
    if (!mTextureAnimPrepared || visible)
    {
        if (became_visible)
        {
            vol->updateTextureVirtualSize();
        }
        mTextureAnimPrepared = true;
        return false;
    }
    return fs_texture_anim_idle(vol);
}

// ---- FSRenderEffectiveDrawDistance ----
extern bool gCubeSnapshot;

namespace
{
    // drawables whose verdict changed since the last LLPipeline::updateGeom. The groups are marked there and not
    // where the verdict changes: updateLOD also runs inside a group rebuild (an object first found rigged), while
    // the group rebuild queue is locked
    std::vector<LLPointer<LLDrawable> >& fs_distance_changed()
    {
        static std::vector<LLPointer<LLDrawable> >* s = new std::vector<LLPointer<LLDrawable> >(); // never freed: no destructors at exit
        return *s;
    }

    constexpr F32 FS_LINKSET_REMEASURE = 2.f;   // seconds between two measurements of a linkset's sphere
    constexpr F32 FS_SHOW_MARGIN = 0.9f;        // a hidden linkset shows again once 10% inside its distance

    // Whether the linkset of root may be hidden: not avatars or what they wear, animated objects, HUDs, what is
    // being edited or what the agent sits on
    bool fs_distance_cullable(LLVOVolume* root)
    {
        if (root->isAttachment() || root->isHUDAttachment() || root->isAnimatedObject() || root->getAvatar() ||
            root->isSelected())
        {
            return false;
        }
        if (isAgentAvatarValid())
        {
            const LLViewerObject* seat = static_cast<const LLViewerObject*>(gAgentAvatarp->getParent()); // a viewer object's parent is one too
            if (seat && seat->getRootEdit() == root)
            {
                return false;
            }
        }
        return true;
    }

    // The sphere around the whole linkset, from each prim's position and scale, so a building of small prims counts
    // as one building and goes as a whole
    void fs_measure_linkset(LLVOVolume* root)
    {
        LLVector3 lo, hi;
        bool any = false;
        auto add = [&](const LLViewerObject* obj)
        {
            if (!obj || obj->isDead() || obj->isAvatar())
            {
                return;
            }
            const LLVector3 c = obj->getPositionAgent();
            const F32 r = obj->getScale().length() * 0.5f;
            for (U32 i = 0; i < 3; ++i)
            {
                lo.mV[i] = any ? llmin(lo.mV[i], c.mV[i] - r) : c.mV[i] - r;
                hi.mV[i] = any ? llmax(hi.mV[i], c.mV[i] + r) : c.mV[i] + r;
            }
            any = true;
        };
        add(root);
        for (const LLViewerObject* child : root->getChildren())
        {
            add(child);
        }
        root->mFSLinksetCenter = (lo + hi) * 0.5f;
        root->mFSLinksetRadius = any ? (hi - lo).length() * 0.5f : 0.f;
        root->mFSLinksetMinZ = lo.mV[VZ];
        root->mFSLinksetMaxZ = hi.mV[VZ];
    }
}

void fs_update_distance_cull(LLVOVolume* vol)
{
    LLDrawable* drawable = vol->mDrawable;
    if (!drawable || drawable->isDead())
    {
        return;
    }
    static LLCachedControl<F32> near_dist(gSavedSettings, "FSRenderEffectiveDrawDistance", 0.f);
    static LLCachedControl<F32> scale(gSavedSettings, "FSRenderEffectiveDrawDistanceScale", 128.f);
    // FSRenderVerticalCullDistance: a linkset wholly this far above or below the camera is hidden the same way, so a
    // long draw distance doesn't bring in the skyboxes overhead (or, from a skybox, the ground)
    static LLCachedControl<F32> vertical_dist(gSavedSettings, "FSRenderVerticalCullDistance", 400.f);
    const F32 far_dist = gAgentCamera.mDrawDistance;
    const bool by_distance = near_dist > 0.f && near_dist < far_dist;
    const bool by_height = vertical_dist > 0.f && vertical_dist < far_dist;
    bool hide = false;
    // A child prim whose drawable isn't linked to its parent's yet counts as its own root, and its position is still its
    // offset in the linkset: in a high skybox that reads as near the ground, far below the camera. Shown until linked.
    const bool unlinked_child = drawable->isRoot() && vol->getParent();
    if ((by_distance || by_height) && !unlinked_child && !gCubeSnapshot && !drawable->isState(LLDrawable::RIGGED) &&
        !vol->isSelected())
    {
        LLDrawable* root_drawable = drawable->getRoot();
        LLVOVolume* root = root_drawable ? root_drawable->getVOVolume() : nullptr;
        if (root && !root->isDead() && fs_distance_cullable(root))
        {
            // once a frame per linkset, by whichever of its prims comes first; again when the camera has moved since.
            // Objects are created and updated before the camera moves, so on the frame of a teleport a linkset was
            // judged from where the camera had been, and its prims in view took that verdict and kept it.
            const U32 frame = LLFrameTimer::getFrameCount();
            const LLVector3 camera = LLViewerCamera::getInstance()->getOrigin();
            if (root->mFSLinksetFrame != frame || root->mFSLinksetCamera != camera)
            {
                root->mFSLinksetFrame = frame;
                root->mFSLinksetCamera = camera;
                const F32 now = (F32)gFrameTimeSeconds;
                if (root->mFSLinksetMeasured < 0.f || now - root->mFSLinksetMeasured > FS_LINKSET_REMEASURE)
                {
                    fs_measure_linkset(root);
                    root->mFSLinksetMeasured = now;
                }
                const F32 limit = by_distance ? llclamp(root->mFSLinksetRadius * (F32)scale, (F32)near_dist, far_dist)
                                              : far_dist;
                if (limit >= far_dist)
                {
                    root->mFSLinksetHidden = false; // big enough for the whole draw distance
                }
                else
                {
                    const F32 dist = (root->mFSLinksetCenter - camera).length() - root->mFSLinksetRadius;
                    root->mFSLinksetHidden = dist > (root->mFSLinksetHidden ? limit * FS_SHOW_MARGIN : limit);
                }
                if (by_height)
                {
                    // the gap between the camera's height and the linkset's box; negative while the camera is
                    // level with any part of it
                    const F32 gap = llmax(root->mFSLinksetMinZ - camera.mV[VZ], camera.mV[VZ] - root->mFSLinksetMaxZ);
                    const F32 vlimit = (F32)vertical_dist;
                    root->mFSLinksetHeightHidden = gap > (root->mFSLinksetHeightHidden ? vlimit * FS_SHOW_MARGIN : vlimit);
                }
                else
                {
                    root->mFSLinksetHeightHidden = false;
                }
            }
            hide = root->mFSLinksetHidden || root->mFSLinksetHeightHidden;
        }
    }
    if (hide != drawable->mFSDistanceHidden)
    {
        drawable->mFSDistanceHidden = hide;
        fs_distance_changed().push_back(drawable);
    }
}

// The hidden objects are judged again once, 3 seconds after something was hidden, the camera jumped or a setting changed:
// updateLOD only runs when the group's distance changes enough, so one hidden on a position that was wrong for a moment
// stayed so until the camera had moved well away or closer. Nothing is walked the rest of the time.
static std::vector<LLUUID> sFSDistanceHiddenIDs; // each once (LLDrawable::mFSDistanceListed); shown and gone ones leave in the walk
static F64 sFSDistanceRecheckAt = -1.0;          // when the next walk starts; below 0: none asked for

static void fs_ask_distance_recheck()
{
    if (sFSDistanceRecheckAt < 0.0)
    {
        sFSDistanceRecheckAt = LLFrameTimer::getElapsedSeconds() + 3.0; // over FS_LINKSET_REMEASURE, so linksets are measured again
    }
}

static void fs_recheck_distance_hidden()
{
    static LLCachedControl<F32> near_dist(gSavedSettings, "FSRenderEffectiveDrawDistance", 0.f);
    static LLCachedControl<F32> vertical_dist(gSavedSettings, "FSRenderVerticalCullDistance", 400.f);
    static F32 s_near = near_dist;
    static F32 s_vertical = vertical_dist;
    static LLVector3 s_camera;
    static size_t s_left = 0; // entries this walk still has to look at, from the back
    constexpr F32 CAMERA_JUMP = 20.f; // metres in one frame
    constexpr size_t PER_FRAME = 256;

    const LLVector3 camera = LLViewerCamera::getInstance()->getOrigin();
    if (dist_vec_squared(camera, s_camera) > CAMERA_JUMP * CAMERA_JUMP || s_near != near_dist || s_vertical != vertical_dist)
    {
        fs_ask_distance_recheck();
    }
    s_camera = camera;
    s_near = near_dist;
    s_vertical = vertical_dist;

    if (s_left == 0 && sFSDistanceRecheckAt >= 0.0 && LLFrameTimer::getElapsedSeconds() >= sFSDistanceRecheckAt)
    {
        sFSDistanceRecheckAt = -1.0; // what is hidden from here on asks for a walk of its own
        s_left = sFSDistanceHiddenIDs.size();
    }
    for (size_t n = 0; n < PER_FRAME && s_left > 0; ++n)
    {
        LLUUID& id = sFSDistanceHiddenIDs[--s_left];
        LLViewerObject* obj = gObjectList.findObject(id);
        LLDrawable* drawable = obj && !obj->isDead() ? obj->mDrawable.get() : nullptr;
        LLVOVolume* vol = drawable && !drawable->isDead() ? drawable->getVOVolume() : nullptr;
        if (vol && drawable->mFSDistanceHidden)
        {
            fs_update_distance_cull(vol);
        }
        if (!vol || !drawable->mFSDistanceHidden)
        {
            if (drawable)
            {
                drawable->mFSDistanceListed = false;
            }
            id = sFSDistanceHiddenIDs.back(); // one already looked at, or added since
            sFSDistanceHiddenIDs.pop_back();
        }
    }
}

void fs_flush_distance_cull()
{
    fs_recheck_distance_hidden();
    std::vector<LLPointer<LLDrawable> >& list = fs_distance_changed();
    if (list.empty())
    {
        return;
    }
    std::vector<LLPointer<LLDrawable> > work;
    work.swap(list);
    for (LLPointer<LLDrawable>& drawable : work)
    {
        if (drawable.isNull() || drawable->isDead())
        {
            continue;
        }
        if (drawable->mFSDistanceHidden && drawable->getVObj())
        {
            if (!drawable->mFSDistanceListed)
            {
                drawable->mFSDistanceListed = true;
                sFSDistanceHiddenIDs.push_back(drawable->getVObj()->getID());
            }
            fs_ask_distance_recheck();
        }
        LLSpatialGroup* group = drawable->getSpatialGroup();
        if (!group || group->isDead())
        {
            continue;
        }
        group->dirtyGeom();
        gPipeline.markRebuild(group);
    }
}

namespace
{
    U32 sFSLODSwitched = 0;     // switches that went ahead (another hold can still keep them)
    U32 sFSLODDeadBand = 0;     // switches that waited in the dead band
    U32 sFSLODMoves[FS_LOD_MOVE_COUNT] = {}; // octree moves for a size or detail change, by outcome

    void fs_lod_log_stats()
    {
        static LLFrameTimer s_timer;
        if (s_timer.getElapsedTimeF32() < 10.f)
        {
            return;
        }
        s_timer.reset();
        U32 moves = 0;
        for (U32 m : sFSLODMoves)
        {
            moves += m;
        }
        if (sFSLODSwitched || sFSLODDeadBand || moves)
        {
            FS_STATS("FSLODDeadBand") << "Detail level changes asked for, last 10 s (an object counts again each frame it "
                                      << "waits): " << sFSLODSwitched << " went ahead, " << sFSLODDeadBand
                                      << " waited in the 5% dead band; octree moves for a size or detail change: " << moves
                                      << ", " << sFSLODMoves[FS_LOD_MOVE_KEPT] << " kept their group, "
                                      << sFSLODMoves[FS_LOD_MOVE_HELD] << " kept while too big as they moved for size "
                                      << "under 2 s ago, moved as before: "
                                      << sFSLODMoves[FS_LOD_MOVE_OUTSIDE] << " centre outside the node, "
                                      << sFSLODMoves[FS_LOD_MOVE_TOO_BIG] << " over 4 times the node's size, "
                                      << sFSLODMoves[FS_LOD_MOVE_ROOT] << " in the root" << LL_ENDL;
        }
        sFSLODSwitched = 0;
        sFSLODDeadBand = 0;
        for (U32& m : sFSLODMoves)
        {
            m = 0;
        }
    }
}

bool fs_lod_dead_band_applies(LLVOVolume* vol)
{
    return vol && vol->mDrawable.notNull() && vol->mDrawable->isState(LLDrawable::BUILT) && !vol->isHUDAttachment() &&
           !vol->isSelected() && !vol->getAvatar();
}

bool fs_lod_dead_band_result(bool waits)
{
    ++(waits ? sFSLODDeadBand : sFSLODSwitched);
    fs_lod_log_stats();
    return waits;
}

void fs_note_lod_group_move(EFSLODMove outcome)
{
    ++sFSLODMoves[llmin((U32)outcome, (U32)FS_LOD_MOVE_COUNT - 1)];
    fs_lod_log_stats();
}

bool fs_same_gltf_override(const LLTextureEntry* tep, const LLGLTFMaterial* override_mat)
{
    LLGLTFMaterial* base = tep->getGLTFMaterial();
    LLGLTFMaterial* render = tep->getGLTFRenderMaterial();
    LLGLTFMaterial* current = tep->getGLTFMaterialOverride();
    if (!override_mat || !current || !base || !render || render == base || !(*current == *override_mat) ||
        !override_mat->mTrackingIdToLocalTexture.empty() || !current->mTrackingIdToLocalTexture.empty())
    {
        return false;
    }
    // The build tools set an override without making the face's material again: only the same when what is drawn is
    // the base material with this override
    LLPointer<LLGLTFMaterial> expected = new LLGLTFMaterial(*base);
    expected->applyOverride(*override_mat);
    return *expected == *render;
}

bool fs_change_gltf_in_place(LLViewerObject* object, U8 te, LLGLTFMaterial* override_mat)
{
    LLTextureEntry* tep = object->getTE(te);
    LLGLTFMaterial* base = tep->getGLTFMaterial();
    LLFetchedGLTFMaterial* render = (LLFetchedGLTFMaterial*)tep->getGLTFRenderMaterial();
    LLGLTFMaterial* current = tep->getGLTFMaterialOverride();
    // render is this face's own material only when it isn't the base one, which other objects use too
    if (!override_mat || !current || !base || !render || render == base || tep->isSelected() || object->mDrawable.isNull() ||
        object->mDrawable->isDead() || !override_mat->mTrackingIdToLocalTexture.empty() ||
        !current->mTrackingIdToLocalTexture.empty())
    {
        return false;
    }
    LLPointer<LLGLTFMaterial> changed = new LLGLTFMaterial(*base);
    changed->applyOverride(*override_mat);
    const LLColor4 colour = changed->mBaseColor;
    const LLColor3 emissive = changed->mEmissiveColor;
    const F32 metallic = changed->mMetallicFactor;
    const F32 roughness = changed->mRoughnessFactor;
    // the alpha, and whether it is emissive at all, decide how the face is drawn
    if (colour.mV[VALPHA] != render->mBaseColor.mV[VALPHA] ||
        (emissive == LLColor3::black) != (render->mEmissiveColor == LLColor3::black))
    {
        return false;
    }
    // and nothing else may differ
    changed->mBaseColor = render->mBaseColor;
    changed->mEmissiveColor = render->mEmissiveColor;
    changed->mMetallicFactor = render->mMetallicFactor;
    changed->mRoughnessFactor = render->mRoughnessFactor;
    if (!(*changed == *render))
    {
        return false;
    }

    tep->setGLTFMaterialOverride(override_mat);
    const bool recolour = colour != render->mBaseColor;
    render->mBaseColor = colour;
    render->mEmissiveColor = emissive;
    render->mMetallicFactor = metallic;
    render->mRoughnessFactor = roughness;
    fsGDDPBRMaterialChanged(render);
    if (!render->mFSOwnDraws)
    {   // the first time only: the face may share a draw with one whose material had the same values
        render->mFSOwnDraws = true;
        object->dirtySpatialGroup();
    }
    if (recolour)
    {   // the vertices carry the colour
        gPipeline.markRebuild(object->mDrawable, LLDrawable::REBUILD_COLOR);
    }
    return true;
}

bool fs_gltf_may_share_draw(const LLFetchedGLTFMaterial* a, const LLFetchedGLTFMaterial* b)
{
    return a == b || !((a && a->mFSOwnDraws) || (b && b->mFSOwnDraws));
}

bool fs_glow_refill_only(LLVOVolume* vol, U8 te, F32 glow)
{
    // as LLFace::getGeometryVolume writes it; one that is 0 there is drawn differently (LLDrawInfo::mFSGlowFree)
    auto stored = [](F32 value) { return llclamp((S32)(value * 255), 0, 255); };
    const LLTextureEntry* tep = vol->getTE(te);
    const LLDrawable* drawable = vol->mDrawable;
    if (!tep || tep->isSelected() || !drawable || drawable->isDead() || te >= drawable->getNumFaces() ||
        !stored(tep->getGlow()) || !stored(glow))
    {
        return false;
    }
    const LLFace* face = drawable->getFace(te);
    const LLVertexBuffer* buffer = face ? face->getVertexBuffer() : nullptr;
    return buffer && buffer->hasDataType(LLVertexBuffer::TYPE_EMISSIVE);
}
