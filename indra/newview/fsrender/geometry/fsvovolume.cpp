/**
 * @file fsvovolume.cpp
 * @brief LLVOVolume's and LLVolumeGeometryManager's Firestorm code (terse update resyncs, reflection probe
 * registration, mesh face swaps, media URL filter, fade-in and skin bake batching), kept out of llvovolume.cpp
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

#include "llvovolume.h"

#include <unordered_map>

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
#include "llviewerregion.h"
#include "llviewertexture.h"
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

// Fade-in (FSRenderFadeIn): an object fades into view from the first time its faces
// are batched, which is when it is ready to be drawn. Its batches carry that time while the fade
// lasts and so are kept apart from batches of objects that arrived at another time. Attachments
// and HUDs come and go with their avatar and stay as they are.
F32 fs_face_fade_start(LLDrawable* drawable, const LLViewerObject* pObj, U32 type)
{
    F32 fade_start = -1.f;
    {
        if (drawable->mFSFadeStart < 0.f)
        {
            drawable->mFSFadeStart = (F32)gFrameTimeSeconds;
        }
        static LLCachedControl<bool> fade_in(gSavedSettings, "FSRenderFadeIn", false);
        static LLCachedControl<F32> fade_time(gSavedSettings, "FSRenderFadeInTime", 0.6f);
        if (fade_in && !pObj->isAttachment() && (F32)gFrameTimeSeconds - drawable->mFSFadeStart < (F32)fade_time)
        {
            fade_start = drawable->mFSFadeStart;
        }
        // FSRenderFadeLOD: the new shape of an object that just changed detail fades in as its old one fades out
        else if (fade_in && !pObj->isAttachment())
        {
            fade_start = FSLODFade::fadeInStart(drawable, type);
        }
    }
    return fade_start;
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

// Weather (FSWeatherOnAvatars): FSAvatarWeather::slot maps a worn animesh's control avatar to its wearer
LLVOAvatar* fs_face_weather_avatar(bool rigged, const LLGLTFMaterial* gltf_mat, const LLTextureEntry* te, LLFace* facep,
                                   const LLViewerObject* pObj, bool& face)
{
    face = false;
    if (rigged)
    {
        const LLUUID& bake_id = gltf_mat ? gltf_mat->mTextureId[LLGLTFMaterial::GLTF_TEXTURE_INFO_BASE_COLOR] : te->getID();
        face = bake_id == IMG_USE_BAKED_HEAD;
    }
    if (pObj->isHUDAttachment())
    {
        return nullptr;
    }
    return facep->mAvatar ? facep->mAvatar : pObj->isAttachment() ? pObj->getAvatar() : nullptr;
}

// LLVOVolume::animateTextures, in place of its test for a live drawable: true when this call animates nothing. The
// texture matrix and render batch are prepared once even while off-screen, the animation runs only while visible.
bool fs_texture_anim_skipped(LLVOVolume* vol, bool& mTextureAnimWasVisible, bool& mTextureAnimPrepared)
{
    if (vol->isDead() || !vol->mDrawable || !vol->mTextureAnimp || vol->mDrawable->getNumFaces() == 0)
    {
        mTextureAnimWasVisible = false;
        return true;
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
    return true;
}

// LLVOVolume::notifyMeshLoaded: Vulkanstorm 7aaa6d2e6f, a skin given up on is taken when the mesh turns out to have one
void fs_retake_skin_info(LLVOVolume* vol, const LLUUID& mesh_id, LLConstPointer<LLMeshSkinInfo>& mSkinInfo, bool& mSkinInfoUnavaliable)
{
            if (gMeshRepo.hasSkinInfo(mesh_id))
            {
                mSkinInfoUnavaliable = false;
                if (const LLMeshSkinInfo* skin = gMeshRepo.getSkinInfo(mesh_id, vol))
                {
                    mSkinInfo = skin;
                }
            }
}
