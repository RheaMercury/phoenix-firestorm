/**
 * @file fsparticlechains.cpp
 * @brief Particle leashes and chains drawn as solid links or a twisted rope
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

#include "fsrender/geometry/fsparticlechains.h"
#include "fsstatslog.h"

#include "fsrender/core/fsframedata.h"
#include "fsrender/core/fsrenderlifecycle.h"
#include "fsrender/core/fsviewershaders.h"

#include "fsdiskthread.h"
#include "lldir.h"
#include "lldrawable.h"
#include "llgl.h"
#include "llglheaders.h"
#include "llglstates.h"
#include "llrender.h"
#include "llvertexbuffer.h"
#include "llviewercamera.h"
#include "llviewercontrol.h"
#include "llviewerobject.h"
#include "llviewerpartsim.h"
#include "llviewerpartsource.h"
#include "llviewershadermgr.h"
#include "llviewertexture.h"
#include "pipeline.h"

#include <algorithm>
#include <cmath>
#include <memory>

namespace
{
    constexpr F32 MIN_ALPHA = 0.5f; // a fainter stream is meant to be faint, or hidden

    constexpr F32 MAX_FRAME_MOVE = 20.f; // metres an end moves in one frame before it counts as a jump

    constexpr U32 TARGET_FLAGS = LLPartData::LL_PART_TARGET_POS_MASK | LLPartData::LL_PART_TARGET_LINEAR_MASK;

    // Pixels a metre covers at one metre's distance
    F32 pixelsPerMetre()
    {
        const LLViewerCamera& camera = LLViewerCamera::instance();
        return (F32)camera.getViewHeightInPixels() / (2.f * std::tan(0.5f * camera.getView()));
    }

    constexpr U32 LOOKS = 3;
    U32 lookIndex(FSParticleLook look) { return look == FSParticleLook::CHAIN ? 0 : look == FSParticleLook::HEX ? 1 : 2; }

    F32 pieceLength(FSParticleLook look, F32 width)
    {
        return width * (look == FSParticleLook::ROPE ? fschain::ROPE_SEGMENT : fschain::LINK_PITCH);
    }

    FSRenderLifecycle::Registration sLifecycle("FSParticleChains",
        []() { if (FSParticleChains::instanceExists()) FSParticleChains::instance().unloadPrograms(); },
        []() { if (FSParticleChains::instanceExists()) FSParticleChains::instance().release(); });
}

FSParticleLooks& FSParticleChains::looks(bool now)
{
    if (mLooksLoaded || (mLooksAsked && !now))
    {
        return mLooks;
    }
    const std::string shipped = gDirUtilp->getExpandedFilename(LL_PATH_APP_SETTINGS, "fs_particle_looks.xml");
    const std::string user = gDirUtilp->getExpandedFilename(LL_PATH_USER_SETTINGS, "fs_particle_looks.xml");
    mLooks.setPost([](std::function<void()> work) { return FSDiskThread::post(std::move(work)); });
    if (!now)
    {
        auto read = std::make_shared<FSParticleLooks>(mLooks);
        mLooksAsked = FSDiskThread::post([read, shipped, user]() { read->load(shipped, user); },
            [read]()
            {
                if (instanceExists() && !instance().mLooksLoaded)
                {
                    instance().mLooks = *read;
                    instance().mLooksLoaded = true;
                }
            });
        if (mLooksAsked)
        {
            return mLooks; // empty until then: particles stay particles
        }
    }
    mLooksLoaded = true;
    mLooks.load(shipped, user);
    return mLooks;
}

LLUUID FSParticleChains::streamTexture(const LLUUID& object_id) const
{
    if (object_id.notNull())
    {
        for (const LLPointer<LLViewerPartSource>& sourcep : *LLViewerPartSim::instance().getParticleSystemList())
        {
            if (sourcep->getType() != LLViewerPartSource::LL_PART_SOURCE_SCRIPT || sourcep->isDead() ||
                !sourcep->mSourceObjectp || sourcep->mSourceObjectp->getID() != object_id)
            {
                continue;
            }
            LLViewerPartSourceScript* source = static_cast<LLViewerPartSourceScript*>(sourcep.get());
            if ((source->mPartSysData.mPartData.mFlags & TARGET_FLAGS) && source->fsTarget())
            {
                return source->mPartSysData.mPartImageID;
            }
        }
    }
    return LLUUID::null;
}

const LLViewerPartSource* FSParticleChains::pick(const LLVector4a& start, const LLVector4a& end) const
{
    constexpr F32 SLACK = 4.f; // pixels, for a thin or far chain
    const LLVector3 from(start.getF32ptr()), to(end.getF32ptr());
    const LLViewerPartSource* picked = nullptr;
    F32 nearest = F32_MAX;
    for (const auto& [source, chain] : mChains)
    {
        F32 distance;
        if (source->mFSReplaced && !source->isDead() &&
            fschain::rayMeets(from, to, chain.path, 0.5f * chain.width, SLACK / pixelsPerMetre(), distance) && distance < nearest)
        {
            nearest = distance;
            picked = source.get();
        }
    }
    return picked;
}

void FSParticleChains::trace(LLViewerPartSourceScript& source, Chain& chain)
{
    const LLPartSysData& sys = source.mPartSysData;
    const LLViewerObject* target = source.fsTarget();
    fschain::Stream s;
    s.from = source.mSourceObjectp->mDrawable.notNull() ? source.mSourceObjectp->getRenderPosition() : source.mPosAgent;
    s.to = target->mDrawable.notNull() ? target->getRenderPosition() : source.mTargetPosAgent;
    s.accel = sys.mPartAccel;
    s.velocity = fschain::meanVelocity(sys.mPattern, sys.mInnerAngle, sys.mOuterAngle, sys.mBurstSpeedMin, sys.mBurstSpeedMax,
                                       (sys.mFlags & LLPartSysData::LL_PART_USE_NEW_ANGLE) != 0,
                                       source.mSourceObjectp->getRenderRotation());
    s.life = sys.mPartData.mMaxAge;
    s.linear = (sys.mPartData.mFlags & LLPartData::LL_PART_TARGET_LINEAR_MASK) != 0;
    s.bounce = (sys.mPartData.mFlags & LLPartData::LL_PART_BOUNCE_MASK) != 0;
    if (s == chain.stream)
    {
        return;
    }
    chain.stream = s;
    chain.traced = fschain::tracePath(s, chain.path);
    chain.length = 0.f;
    for (size_t i = 1; i < chain.path.size(); ++i)
    {
        chain.length += (chain.path[i] - chain.path[i - 1]).length();
    }
}

void FSParticleChains::letGo(LLViewerPartSourceScript& source, Chain& chain)
{
    if (source.mFSReplaced)
    {
        source.mFSReplaced = false;
        ++chain.switches;
        mMostSwitches = llmax(mMostSwitches, chain.switches);
        LL_DEBUGS("FSParticleChains") << "Source " << source.getID() << " is particles again" << LL_ENDL;
    }
}

LLColor3 FSParticleChains::material(LLViewerPartSourceScript& source, FSParticleLook look)
{
    const bool rope = look == FSParticleLook::ROPE;
    LLColor3 color = rope ? LLColor3(0.42f, 0.31f, 0.18f) : LLColor3(0.56f, 0.57f, 0.58f);
    LLViewerTexture* texture = source.getImage();
    if (!texture)
    {
        return color;
    }
    auto known = mTextureColors.find(texture->getID());
    // Not every frame: a readback someone else wants of the same texture at another size would never finish
    if (known == mTextureColors.end() && FSFrameData::get().mFrame % 8 == 0)
    {
        constexpr S32 ENOUGH = 64; // pixels across the picture, to tell the chain from its background
        texture->addTextureStats(4.f * ENOUGH * ENOUGH); // its hidden particles do not ask for it
        LLImageGL* image = texture->getGLTexture();
        // While a sharper level is on its way the image has the new size and the old texture
        S32 discard = image && image->getTexName() && !image->mFSThreadUploads ? image->getDiscardLevel() : -1;
        const auto size = [&](S32 level) { return llmax(image->getWidth(level), image->getHeight(level)); };
        if (discard == 0 || (discard > 0 && size(discard) >= ENOUGH))
        {
            while (discard < image->getMaxDiscardLevel() && size(discard) > 2 * ENOUGH)
            {
                ++discard;
            }
            LLPointer<LLImageRaw> raw = new LLImageRaw();
            const LLImageGL::EFSReadback result = image->fsReadBackRawAsync(discard, raw);
            if (result != LLImageGL::FS_READBACK_PENDING)
            {
                LLImageDataSharedLock lock(raw);
                LLColor3 middle;
                const bool found = result == LLImageGL::FS_READBACK_DONE &&
                                   fschain::midColor(raw->getData(), (U32)raw->getComponents(), (U32)(raw->getWidth() * raw->getHeight()), middle);
                known = mTextureColors.emplace(texture->getID(), found ? std::optional<LLColor3>(middle) : std::nullopt).first;
            }
        }
    }
    if (known != mTextureColors.end() && known->second)
    {
        // A painted chain is darker than what it is made of: these make a silver one steel
        const LLColor3 painted = *known->second;
        const F32 most = llmax(painted.mV[VRED], painted.mV[VGREEN], painted.mV[VBLUE], 0.001f);
        const F32 least = llmin(painted.mV[VRED], painted.mV[VGREEN], painted.mV[VBLUE]);
        // Painted gold is pale and brown beside the metal: the more colour, the more is added. Rope stays as it is
        const F32 rich = rope ? 0.f : (1.f - least / most) * (1.f - least / most);
        const F32 bright = llmin(most * (rope ? 1.7f : 2.2f) * (1.f + 3.f * rich), 0.65f + 0.3f * llmin(3.f * rich, 1.f));
        // No deeper than gold, whose lowest channel is an eighth of its highest: what is painted richer keeps its hue
        const F32 deepen = llmin(1.f + 4.5f * rich, llmax(std::log(0.12f) / std::log(llclamp(least / most, 0.001f, 0.99f)), 1.f));
        for (U32 c = 0; c < 3; ++c)
        {
            color.mV[c] = llmax(bright * std::pow(painted.mV[c] / most, deepen), 0.04f); // black still shines
        }
    }
    return color;
}

void FSParticleChains::decide()
{
    static LLCachedControl<bool> on(gSavedSettings, "FSRenderParticleChains", false);
    if (!on)
    {
        if (mWasOn)
        {
            for (auto& [source, chain] : mChains)
            {
                letGo(*source.get(), chain);
                noteGone(chain);
            }
            mChains.clear();
            mWasOn = false;
        }
        return;
    }
    mWasOn = true;
    LL_PROFILE_ZONE_SCOPED_CATEGORY_PIPELINE;

    const bool particles_shown = gPipeline.hasRenderType(LLPipeline::RENDER_TYPE_PARTICLES) && LLViewerPartSim::getMaxPartCount() > 0;
    const LLVector3 eye = LLViewerCamera::instance().getOrigin();
    const F32 pixels_per_metre = pixelsPerMetre();

    typedef std::pair<LLViewerPartSourceScript*, Chain*> candidate_t;
    std::vector<candidate_t> candidates;
    mWanted = false;
    for (auto& [source, chain] : mChains)
    {
        chain.seen = false;
    }
    for (const LLPointer<LLViewerPartSource>& sourcep : *LLViewerPartSim::instance().getParticleSystemList())
    {
        if (!particles_shown || sourcep->getType() != LLViewerPartSource::LL_PART_SOURCE_SCRIPT || sourcep->isDead())
        {
            continue;
        }
        LLViewerPartSourceScript* source = static_cast<LLViewerPartSourceScript*>(sourcep.get());
        const LLPartSysData& sys = source->mPartSysData;
        const LLViewerObject* object = source->mSourceObjectp;
        const LLViewerObject* target = source->fsTarget();
        // The last particle gone: a blocked owner, an avatar too complex to draw, worn particles off
        if (!(sys.mPartData.mFlags & TARGET_FLAGS) ||
            !source->mLastPart || !object || object->isDead() || object->isHUDAttachment() || !target || target->isDead() ||
            sys.mPartData.mStartColor.mV[VALPHA] < MIN_ALPHA)
        {
            continue;
        }
        const FSParticleLookEntry entry = looks().find(sys.mPartImageID);
        if (entry.look == FSParticleLook::NORMAL)
        {
            continue;
        }
        Chain& chain = mChains[LLPointer<LLViewerPartSourceScript>(source)];
        chain.look = entry.look;
        chain.width = sys.mPartData.mStartScale.mV[VX] * entry.thickness;
        trace(*source, chain);
        if (!chain.traced || chain.width <= 0.f)
        {
            continue;
        }
        F32 nearest = F32_MAX;
        for (const LLVector3& p : chain.path)
        {
            nearest = llmin(nearest, dist_vec_squared(p, eye));
        }
        chain.distance = std::sqrt(nearest);
        if (!fschain::bigEnough(chain.width * pixels_per_metre / llmax(chain.distance, 0.01f), source->mFSReplaced))
        {
            continue;
        }
        mWanted = true;
        if (mProgramsReady)
        {
            candidates.emplace_back(source, &chain);
        }
    }

    // The nearest first; one that is shown counts as a tenth nearer, so that two side by side do not take turns
    const auto rank = [](const candidate_t& c) { return c.second->distance * (c.first->mFSReplaced ? 0.9f : 1.f); };
    std::sort(candidates.begin(), candidates.end(), [&](const candidate_t& a, const candidate_t& b) { return rank(a) < rank(b); });
    std::vector<U32> counts;
    std::vector<bool> was_shown;
    for (const candidate_t& c : candidates)
    {
        was_shown.push_back(c.first->mFSReplaced);
        counts.push_back((U32)std::ceil(c.second->length / pieceLength(c.second->look, c.second->width)) + 1);
    }
    const std::vector<bool> fits = fschain::allot(counts, was_shown);
    for (size_t i = 0; i < candidates.size(); ++i)
    {
        auto [source, chain] = candidates[i];
        if (!fits[i])
        {
            continue;
        }
        chain->seen = true;
        if (!source->mFSReplaced)
        {
            source->mFSReplaced = true;
            mReplaced += chain->switches == 0;
            ++chain->switches;
            mMostSwitches = llmax(mMostSwitches, chain->switches);
            LL_DEBUGS("FSParticleChains") << "Source " << source->getID() << " is a "
                                          << (chain->look == FSParticleLook::ROPE ? "rope" : "chain") << ", " << counts[i]
                                          << " pieces" << LL_ENDL;
        }
    }

    // A stream that has stopped keeps its flag, so that its last particles do not flash up as flat links
    for (auto it = mChains.begin(); it != mChains.end();)
    {
        if (it->first->isDead())
        {
            noteGone(it->second);
            it = mChains.erase(it);
            continue;
        }
        if (!it->second.seen)
        {
            letGo(*it->first.get(), it->second);
        }
        ++it;
    }
}

// The kept shadow maps that have the chain in them are out of date
void FSParticleChains::noteGone(Chain& chain)
{
    if (chain.boxed)
    {
        LLVector4a lo, hi;
        lo.load3(chain.box[0].mV);
        hi.load3(chain.box[1].mV);
        gPipeline.fsSpotCacheNoteMoved(lo, hi);
        chain.boxed = false;
    }
}

void FSParticleChains::place(LLViewerPartSourceScript& source, Chain& chain)
{
    const FSFrameData& frame = FSFrameData::get();
    const bool same = chain.stream == chain.placed_stream && chain.width == chain.placed_width && chain.look == chain.placed_look;
    chain.prev_points.clear();
    chain.prev_rot.clear();
    if (chain.look != chain.placed_look)
    {
        noteGone(chain); // round and hexagonal links fill the same box
    }
    if (!same)
    {
        // Last frame's place, unless this is the first, or a jump: then it has not moved, as far as the motion goes
        const bool history = chain.frame != 0 && chain.frame + 1 == frame.mFrame && !frame.mOriginShifted &&
                             chain.width == chain.placed_width && chain.look == chain.placed_look &&
                             dist_vec(chain.stream.from, chain.placed_stream.from) < MAX_FRAME_MOVE &&
                             dist_vec(chain.stream.to, chain.placed_stream.to) < MAX_FRAME_MOVE;
        if (history)
        {
            chain.prev_points.swap(chain.points);
            chain.prev_rot.swap(chain.rot);
        }
        const bool rope = chain.look == FSParticleLook::ROPE;
        fschain::resample(chain.path, pieceLength(chain.look, chain.width), rope, chain.points);
        fschain::carryFrames(chain.points, !rope, chain.reference, chain.rot);
        chain.placed_stream = chain.stream;
        chain.placed_width = chain.width;
        chain.placed_look = chain.look;
    }
    chain.frame = frame.mFrame;
}

void FSParticleChains::update()
{
    // A snapshot draws the chains as they stand
    if (!FSFrameData::get().mActive || (mChains.empty() && mShown.empty()))
    {
        return;
    }
    LL_PROFILE_ZONE_SCOPED_CATEGORY_PIPELINE;
    if (mWanted && !mProgramsTried)
    {
        mProgramsReady = buildPrograms();
    }

    mShown.clear();
    mRuns.clear();
    mInstances.clear();
    const LLVector3 eye = LLViewerCamera::instance().getOrigin();
    const F32 pixels_per_metre = pixelsPerMetre();
    static std::vector<Instance> sorted[LOOKS][3];
    static std::vector<Run> runs[LOOKS][3];
    for (auto& [source, chain] : mChains)
    {
        // The objects may have gone since decide(): the particles are still hidden, so nothing is drawn this frame
        if (!source->mFSReplaced || source->isDead() || !source->mSourceObjectp || !source->fsTarget())
        {
            noteGone(chain);
            continue;
        }
        trace(*source.get(), chain);
        if (!chain.traced)
        {
            noteGone(chain);
            continue;
        }
        place(*source.get(), chain);

        const bool rope = chain.look == FSParticleLook::ROPE;
        const U32 look = lookIndex(chain.look);
        LLColor3 color = linearColor3(source->mPartSysData.mPartData.mStartColor) * material(*source.get(), chain.look);
        if (!rope)
        {
            for (F32& c : color.mV)
            {
                c = llmax(c, 0.04f); // a dark start colour too: metal has nothing but its reflections
            }
        }
        const std::vector<fschain::Point>& prev = chain.prev_points.empty() ? chain.points : chain.prev_points;
        const std::vector<LLQuaternion>& prev_rot = chain.prev_rot.empty() ? chain.rot : chain.prev_rot;
        const size_t count = rope ? chain.points.size() - 1 : chain.points.size();
        LLVector3 lo(F32_MAX, F32_MAX, F32_MAX), hi(-F32_MAX, -F32_MAX, -F32_MAX);
        U32 pieces[3] { 0, 0, 0 };
        for (size_t i = 0; i < count; ++i)
        {
            const fschain::Point& p = chain.points[i];
            const size_t next = rope ? i + 1 : i;
            const fschain::Point& n = chain.points[next];
            // A piece the chain did not have last frame has not moved
            const bool had = next < prev.size();
            const fschain::Point& pp = had ? prev[i] : p;
            const fschain::Point& pn = had ? prev[next] : n;
            Instance inst;
            inst.pos = LLVector4(p.pos, chain.width);
            inst.rot = chain.rot[i];
            inst.next_pos = LLVector4(n.pos, p.s);
            inst.next_rot = chain.rot[next];
            inst.prev_pos = LLVector4(pp.pos, 0.f);
            inst.prev_rot = had ? prev_rot[i] : chain.rot[i];
            inst.prev_next_pos = LLVector4(pn.pos, 0.f);
            inst.prev_next_rot = had ? prev_rot[next] : chain.rot[next];
            const F32 end = rope ? (next + 1 == chain.points.size() ? -n.s : n.s) : fmodf((F32)i * 0.618034f, 1.f);
            inst.color = LLVector4(color.mV[VRED], color.mV[VGREEN], color.mV[VBLUE], end);

            const U32 detail = fschain::detailFor(chain.width * pixels_per_metre / llmax(dist_vec(p.pos, eye), 0.01f));
            sorted[look][detail].push_back(inst);
            ++pieces[detail];
            for (const LLVector3& at : { p.pos, n.pos })
            {
                update_min_max(lo, hi, at);
            }
        }
        const LLVector3 margin(chain.width, chain.width, chain.width);
        lo -= margin;
        hi += margin;
        Shown shown;
        shown.min.load3(lo.mV);
        shown.max.load3(hi.mV);
        shown.worn = source->mSourceObjectp->isAttachment();
        shown.held = source->fsTarget()->isAvatar() || source->fsTarget()->isAttachment();
        shown.moved = !chain.prev_points.empty();
        if (!chain.boxed || shown.moved || lo != chain.box[0] || hi != chain.box[1])
        {
            noteGone(chain);
            chain.box[0] = lo;
            chain.box[1] = hi;
            chain.boxed = true;
            gPipeline.fsSpotCacheNoteMoved(shown.min, shown.max);
        }
        for (U32 detail = 0; detail < 3; ++detail)
        {
            if (pieces[detail])
            {
                runs[look][detail].push_back({ chain.look, detail, (U32)mShown.size(), 0, pieces[detail] });
            }
        }
        mShown.push_back(shown);
    }
    for (U32 look = 0; look < LOOKS; ++look)
    {
        for (U32 detail = 0; detail < 3; ++detail)
        {
            U32 first = (U32)mInstances.size();
            for (Run& run : runs[look][detail])
            {
                run.first = first;
                first += run.count;
                mRuns.push_back(run);
            }
            mInstances.insert(mInstances.end(), sorted[look][detail].begin(), sorted[look][detail].end());
            sorted[look][detail].clear();
            runs[look][detail].clear();
        }
    }

    // A still scene seen by a still camera uploads nothing
    if (!mInstances.empty() && (mInstances.size() != mUploaded.size() ||
                                memcmp(mInstances.data(), mUploaded.data(), mInstances.size() * sizeof(Instance)) != 0))
    {
        mInstanceBuffer.allocate(mInstances.size() * sizeof(Instance), FSGPU::BUFFER_VERTEX | FSGPU::BUFFER_UPLOAD, mInstances.data());
        mUploaded = mInstances;
    }
}

bool FSParticleChains::buildPrograms()
{
    mProgramsTried = true;
    for (U32 i = 0; i < 4; ++i)
    {
        const bool rope = i & 1;
        const bool shadow = i & 2;
        LLGLSLShader& shader = mPrograms[rope][shadow];
        shader.mName = std::string(rope ? "FS Particle Rope" : "FS Particle Chain") + (shadow ? " Shadow" : "");
        shader.mFeatures.hasSrgb = !shadow;
        shader.mShaderFiles.clear();
        shader.clearPermutations();
        shader.mShaderFiles.push_back(std::make_pair("deferred/fsChainV.glsl", GL_VERTEX_SHADER));
        shader.mShaderFiles.push_back(std::make_pair(shadow ? "deferred/shadowF.glsl" : "deferred/fsChainF.glsl", GL_FRAGMENT_SHADER));
        if (shadow)
        {
            shader.addPermutation("FS_CHAIN_SHADOW", "1");
        }
        else
        {
            fs_add_common_permutations(&shader);
        }
        if (rope)
        {
            shader.addPermutation("FS_CHAIN_ROPE", "1");
        }
        shader.mShaderLevel = LLViewerShaderMgr::instance()->getShaderLevel(LLViewerShaderMgr::SHADER_DEFERRED);
        if (!shader.createShader())
        {
            LL_WARNS("ShaderLoading") << shader.mName << " failed to build, particle chains stay particles" << LL_ENDL;
            unloadPrograms();
            mProgramsTried = true;
            return false;
        }
    }
    return true;
}

// static
bool FSParticleChains::visible(const Shown& shown, LLCamera* camera, U32 which)
{
    if (!(which & (shown.worn ? WORN : PLACED)) || (shown.held && !(which & WORN)) || ((which & MOVED) && !shown.moved))
    {
        return false;
    }
    if (!camera)
    {
        return true;
    }
    LLVector4a centre, half;
    centre.setAdd(shown.min, shown.max);
    centre.mul(0.5f);
    half.setSub(shown.max, shown.min);
    half.mul(0.5f);
    return camera->AABBInFrustum(centre, half) != 0;
}

void FSParticleChains::draw(FSParticleLook look, LLCamera* camera, U32 which)
{
    if (mRuns.empty() || !mInstanceBuffer.isAllocated())
    {
        return;
    }
    const U32 l = lookIndex(look);
    LLVertexBuffer::unbind();
    LLVertexBuffer::fsUseDefaultVAO(); // the trackers then agree with what is bound afterwards
    if (!mVAO)
    {
        std::vector<LLVector3> vertices; // position, normal
        std::vector<U16> indices;
        for (U32 m = 0; m < 3 * LOOKS; ++m)
        {
            const fschain::Mesh mesh = m < 3 ? fschain::linkMesh(m) : m < 6 ? fschain::hexMesh(m - 3) : fschain::ropeMesh(m - 6);
            const U16 base = (U16)(vertices.size() / 2);
            mMeshFirst[m / 3][m % 3] = (U32)indices.size();
            mMeshCount[m / 3][m % 3] = (U32)mesh.index.size();
            for (size_t v = 0; v < mesh.pos.size(); ++v)
            {
                vertices.push_back(mesh.pos[v]);
                vertices.push_back(mesh.normal[v]);
            }
            for (U16 i : mesh.index)
            {
                indices.push_back(base + i);
            }
        }
        mMeshVertices.allocate(vertices.size() * sizeof(LLVector3), FSGPU::BUFFER_VERTEX, vertices.data());
        mMeshIndices.allocate(indices.size() * sizeof(U16), FSGPU::BUFFER_INDEX, indices.data());
        glGenVertexArrays(1, &mVAO);
        glBindVertexArray(mVAO);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, mMeshIndices.name());
        glBindBuffer(GL_ARRAY_BUFFER, mMeshVertices.name());
        for (U32 a = 0; a < 2; ++a)
        {
            glEnableVertexAttribArray(a);
            glVertexAttribPointer(a, 3, GL_FLOAT, GL_FALSE, 2 * sizeof(LLVector3), (const void*)(a * sizeof(LLVector3)));
        }
        for (U32 a = 2; a < 11; ++a)
        {
            glEnableVertexAttribArray(a);
            glVertexAttribDivisor(a, 1);
        }
    }
    glBindVertexArray(mVAO);
    glBindBuffer(GL_ARRAY_BUFFER, mInstanceBuffer.name());

    static LLStaticHashedString s_far("fs_rope_far");
    for (size_t r = 0; r < mRuns.size(); ++r)
    {
        const Run& run = mRuns[r];
        if (run.look != look || !visible(mShown[run.shown], camera, which))
        {
            continue;
        }
        // Runs of the same shape that follow each other in the buffer are one draw
        U32 count = run.count;
        while (r + 1 < mRuns.size() && mRuns[r + 1].look == look && mRuns[r + 1].detail == run.detail &&
               visible(mShown[mRuns[r + 1].shown], camera, which))
        {
            count += mRuns[++r].count;
        }
        if (look == FSParticleLook::ROPE)
        {
            LLGLSLShader::sCurBoundShaderPtr->uniform1f(s_far, run.detail == 2 ? 1.f : 0.f);
        }
        for (U32 a = 0; a < 9; ++a)
        {
            glVertexAttribPointer(a + 2, 4, GL_FLOAT, GL_FALSE, sizeof(Instance),
                                  (const void*)(run.first * sizeof(Instance) + a * sizeof(LLVector4)));
        }
        glDrawElementsInstanced(GL_TRIANGLES, (GLsizei)mMeshCount[l][run.detail], GL_UNSIGNED_SHORT,
                                (const void*)(mMeshFirst[l][run.detail] * sizeof(U16)), (GLsizei)count);
    }
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindVertexArray(LLVertexBuffer::fsDefaultVAO());
}

void FSParticleChains::renderGBuffer(LLCamera& camera)
{
    if (mRuns.empty() || !mProgramsReady || LLPipeline::sImpostorRender || LLPipeline::sRenderingHUDs)
    {
        return;
    }
    // Views without avatars (probes, mirrors) get no chains that hang from one; avatars only snapshots those alone, when
    // they show the particles of what is worn
    const bool avatars_only = LLPipeline::isAvatarOnlyRender();
    const bool worn = avatars_only ? LLPipeline::sAvatarOnlyParticles : gPipeline.hasRenderType(LLPipeline::RENDER_TYPE_AVATAR);
    // A probe's view of the sky alone has no objects
    const bool placed = !avatars_only && gPipeline.hasRenderType(LLPipeline::RENDER_TYPE_VOLUME);
    if (!worn && !placed)
    {
        return;
    }
    LL_PROFILE_ZONE_SCOPED_CATEGORY_PIPELINE;
    LL_PROFILE_GPU_ZONE("particle chains");

    gGL.flush();
    gGL.matrixMode(LLRender::MM_MODELVIEW);
    gGL.loadMatrix(gGLModelView);
    LLGLDepthTest depth(GL_TRUE, GL_TRUE, GL_LEQUAL);
    LLGLEnable cull(GL_CULL_FACE);
    LLGLDisable blend(GL_BLEND);
    gGL.setColorMask(true, true); // the G-buffer's alpha channels carry data
    static LLStaticHashedString s_polished("fs_polished");
    for (FSParticleLook look : { FSParticleLook::CHAIN, FSParticleLook::HEX, FSParticleLook::ROPE })
    {
        LLGLSLShader& program = mPrograms[look == FSParticleLook::ROPE][0];
        program.mUniformsDirty = true; // the mirror's plane: LLEnvironment marks only the programs of its own list
        program.bind();
        program.uniform1f(s_polished, look == FSParticleLook::HEX ? 1.f : 0.f);
        gGL.syncMatrices();
        draw(look, &camera, (worn ? WORN : 0) | (placed ? PLACED : 0));
    }
    LLGLSLShader::unbind();
}

// static
U32 FSParticleChains::shadowCasters()
{
    return gPipeline.hasRenderType(LLPipeline::RENDER_TYPE_AVATAR) ? WORN | PLACED : PLACED;
}

bool FSParticleChains::casts(LLCamera& shadow_cam) const
{
    const U32 which = shadowCasters();
    return std::any_of(mShown.begin(), mShown.end(), [&](const Shown& shown) { return visible(shown, &shadow_cam, which); });
}

void FSParticleChains::renderShadow(LLCamera& shadow_cam)
{
    if (!mProgramsReady || !casts(shadow_cam))
    {
        return;
    }
    LL_PROFILE_ZONE_SCOPED_CATEGORY_PIPELINE;
    LL_PROFILE_GPU_ZONE("particle chain shadows");
    gGL.flush();
    gGL.loadMatrix(gGLModelView);
    gGLLastMatrix = NULL;
    for (FSParticleLook look : { FSParticleLook::CHAIN, FSParticleLook::HEX, FSParticleLook::ROPE })
    {
        mPrograms[look == FSParticleLook::ROPE][1].bind();
        gGL.syncMatrices();
        draw(look, &shadow_cam, shadowCasters());
    }
}

bool FSParticleChains::moved(FSParticleLook look) const
{
    return std::any_of(mRuns.begin(), mRuns.end(), [&](const Run& run) { return run.look == look && mShown[run.shown].moved; });
}

void FSParticleChains::unloadPrograms()
{
    for (auto& look : mPrograms)
    {
        for (LLGLSLShader& shader : look)
        {
            shader.unload();
        }
    }
    mProgramsTried = false;
    mProgramsReady = false;
}

void FSParticleChains::release()
{
    unloadPrograms();
    mInstanceBuffer.release();
    mMeshVertices.release();
    mMeshIndices.release();
    if (mVAO)
    {
        glDeleteVertexArrays(1, &mVAO);
        mVAO = 0;
    }
    mShown.clear();
    mRuns.clear();
    mUploaded.clear();
    for (auto& [source, chain] : mChains)
    {
        letGo(*source.get(), chain); // its particles show again, also when no decide() follows with the setting on
    }
    mChains.clear();
    if (mReplaced)
    {
        FS_STATS("FSParticleChains") << mReplaced << " particle streams drawn as chains or ropes, the busiest switched "
                                     << mMostSwitches << " times" << LL_ENDL;
    }
}
