// SPDX-License-Identifier: LGPL-2.1-only
// Copyright (C) 2026, Trish
// Local teleport stage and short-lived, depth-tested avatar echoes.
#include "llviewerprecompiledheaders.h"
#include "fsmatrixworld.h"
#include "llagent.h"
#include "llagentcamera.h"
#include "llanimationstates.h"
#include "llappviewer.h"
#include "llframetimer.h"
#include "llgl.h"
#include "llglslshader.h"
#include "llrender.h"
#include "llstartup.h"
#include "lldrawable.h"
#include "lljoint.h"
#include "llkeyframemotion.h"
#include "llkeyboard.h"
#include "llviewercontrol.h"
#include "llviewercamera.h"
#include "llviewerinput.h"
#include "llviewerobjectlist.h"
#include "llviewerregion.h"
#include "llviewerwindow.h"
#include "llvoavatar.h"
#include "llvoavatarself.h"
#include "llavatarjointmesh.h"
#include "llpolymesh.h"
#include "llmodel.h"
#include "llfetchedgltfmaterial.h"
#include "llmaterial.h"
#include "llavatarappearancedefines.h"
#include "llviewertexture.h"
#include "llrender2dutils.h"
#include "llskinningutil.h"
#include "llviewerjointattachment.h"
#include "llvovolume.h"
#include "llvertexbuffer.h"
#include "llrendertarget.h"
#include "llfontgl.h"
#include "lltrans.h"
#include "aoengine.h"
#include "fsreversez.h"
#include "rlvactions.h"
#include "rlvhandler.h"

extern bool gSnapshot; // llviewerdisplay.cpp

namespace
{
LLGLSLShader sShader, sSurface, sWalkShader;
const LLStaticHashedString stageUniform("stage"), styleUniform("style_id"), walkUniform("walk"), poseUniform("pose");
bool sReady = false;
bool sWaiting = false; // the status shows over the live world until the region confirms the teleport
bool sActive = false;
bool sPresented = false;
LLFrameTimer sTrip, sClock, sWait;
U64 sDestination = 0;
F32 sLast = 0, sSide = 0, sTravel = 0, sStride = 0;
constexpr F32 lifetime = 2.4f;

F32 smooth(F32 x)
{
    x = llclamp(x, 0.f, 1.f);
    return x*x*(3.f-2.f*x);
}

// Every bone but the face, in the avatar's own frame: its root joint, X forward and Z up.
// The array size of walk_joints in fsMatrixWalkV.glsl is three times this.
constexpr S32 maxBones = 90;

// Joint values as the live skeleton holds them: relative to the parent bone
struct Pose
{
    LLQuaternion rot[maxBones];
    LLVector3 pos[maxBones];
};

void blendPose(Pose& to, const Pose& other, F32 amount, S32 count)
{
    if (amount <= 0.f) return;
    for (S32 i = 0; i < count; ++i)
    {
        to.rot[i] = slerp(amount, to.rot[i], other.rot[i]);
        to.pos[i] = lerp(to.pos[i], other.pos[i], amount);
    }
}

// Detached rig. Copy joint frames, including shape and attachment offsets.
// Never start a motion on the agent or change its simulator controls.
struct WalkRig
{
    // The bones the built-in walk moves
    enum Limb { Pelvis, Torso, Chest, Neck, Head, ShoulderL, ElbowL, WristL, ShoulderR, ElbowR, WristR,
                HipL, KneeL, AnkleL, HipR, KneeR, AnkleR, LimbCount };
    struct BoneFrame
    {
        std::string name;
        S32 parent = -1;
        LLVector3 pivot, rest;
        LLQuaternion inverse;
        bool posture = false; // part of standing up straight; the rest (hands, wings, tail) keeps its pose
    };
    std::vector<BoneFrame> frames;
    std::unordered_map<LLJoint*, S32> lookup;
    S32 limbs[LimbCount] = {};
    F32 foot = 0.f, height = 1.f;
    LLVector3 center; // the camera of the tunnel looks at this
    Pose start;       // when leaving

    S32 count() const { return S32(frames.size()); }

    bool add(LLJoint& joint, S32 parent)
    {
        const S32 index = count();
        if (index >= maxBones) return true; // moves with its parent
        const std::string& name = joint.getName();
        auto& b = frames.emplace_back();
        b.name = name;
        b.parent = parent;
        b.pivot = joint.getWorldPosition();
        b.inverse = ~joint.getWorldRotation();
        for (const char* part : {"mSpine","mCollar","mFoot","mToe"})
            if (name.compare(0, strlen(part), part) == 0) b.posture = true;
        if (parent >= 0)
        {
            const auto& up = frames[parent];
            b.rest = up.rest + (b.pivot-up.pivot)*up.inverse;
        }
        if (!b.rest.isFinite()) return false;
        lookup[&joint] = index;
        for (LLJoint* child : joint.mChildren)
        {
            // Only bones, not collision volumes, attachment points or the meshes of the system avatar
            if (!child || child->getJointNum() < 0 || child->getName().compare(0, 1, "m") != 0 ||
                child->getName().compare(0, 5, "mFace") == 0)
                continue;
            if (!add(*child, index)) return false;
        }
        return true;
    }

    bool init(LLVOAvatar& av)
    {
        static const char* names[] = {"mPelvis","mTorso","mChest","mNeck","mHead",
            "mShoulderLeft","mElbowLeft","mWristLeft","mShoulderRight","mElbowRight","mWristRight",
            "mHipLeft","mKneeLeft","mAnkleLeft","mHipRight","mKneeRight","mAnkleRight"};
        frames.clear();
        lookup.clear();
        LLJoint* pelvis = av.getJoint(names[0]);
        if (!pelvis || !av.getRootJoint() || !add(*pelvis, -1)) return false;
        for (S32 i = 0; i < LimbCount; ++i)
        {
            auto it = lookup.find(av.getJoint(names[i]));
            if (it == lookup.end()) return false;
            limbs[i] = it->second;
            frames[it->second].posture = true;
        }
        foot = llmin(limb(AnkleL).rest.mV[2], limb(AnkleR).rest.mV[2]);
        height = limb(Head).rest.mV[2] - foot;
        center.set(0.f, 0.f, foot+.9f*height);
        return height > .1f;
    }

    const BoneFrame& limb(S32 i) const { return frames[limbs[i]]; }

    // The avatar moves on while its shell is copied over several frames.
    void refresh()
    {
        for (const auto& entry : lookup)
        {
            frames[entry.second].pivot = entry.first->getWorldPosition();
            frames[entry.second].inverse = ~entry.first->getWorldRotation();
        }
    }

    S32 bone(LLJoint* joint) const
    {
        while (joint)
        {
            auto it = lookup.find(joint);
            if (it != lookup.end()) return it->second;
            joint = joint->getParent();
        }
        return 0;
    }

    LLVector3 rest(const LLVector3& world, S32 i) const
    {
        return (world-frames[i].pivot)*frames[i].inverse + frames[i].rest;
    }

    // Where the live skeleton is now
    bool read(LLVOAvatar& av, Pose& pose) const
    {
        for (S32 i = 0; i < count(); ++i)
        {
            LLJoint* joint = av.getJoint(frames[i].name);
            if (!joint || !joint->getParent()) return false;
            pose.rot[i] = joint->getRotation();
            pose.pos[i] = joint->getPosition().scaledVec(joint->getParent()->getScale());
            if (!pose.rot[i].isFinite() || !pose.pos[i].isFinite()) return false;
        }
        return true;
    }

    void place(const Pose& pose, const LLQuaternion& root, LLQuaternion* rot, LLVector3* pos) const
    {
        for (S32 i = 0; i < count(); ++i)
        {
            const S32 p = frames[i].parent;
            rot[i] = pose.rot[i] * (p < 0 ? root : rot[p]);
            pos[i] = pose.pos[i] * (p < 0 ? root : rot[p]);
            if (p >= 0) pos[i] += pos[p];
        }
    }

    // Stand, walk and run without any animation: pace and run go from 0 to 1.
    void builtIn(Pose& pose, F32 phase, F32 pace, F32 run, F32 time) const
    {
        for (S32 i = 0; i < count(); ++i)
        {
            const auto& b = frames[i];
            pose.rot[i] = b.posture ? LLQuaternion() : start.rot[i];
            pose.pos[i] = b.parent < 0 ? LLVector3() : b.rest-frames[b.parent].rest;
        }
        auto rot = [&](S32 i) -> LLQuaternion& { return pose.rot[limbs[i]]; };
        const F32 swing = sinf(phase)*pace;
        rot(Pelvis) = LLQuaternion(.045f*swing, LLVector3::z_axis);
        rot(Torso) = LLQuaternion(-.095f*swing, LLVector3::z_axis) * LLQuaternion(.13f*run*pace, LLVector3::y_axis);
        rot(Chest) = LLQuaternion(.012f*sinf(time*2.2f), LLVector3::y_axis);
        rot(Neck) = LLQuaternion(.05f*swing, LLVector3::z_axis) * LLQuaternion(-.1f*run*pace, LLVector3::y_axis);
        for (S32 side : {0,1})
        {
            const F32 sign = side ? -1.f : 1.f;
            const S32 leg = side ? HipR : HipL, arm = side ? ShoulderR : ShoulderL;
            const F32 knee = .06f + pace*lerp(.68f,1.45f,run)*llmax(0.f,sign*cosf(phase));
            const F32 thigh = -lerp(.44f,.72f,run)*sign*swing-.46f*knee;
            rot(leg) = LLQuaternion(thigh, LLVector3::y_axis);
            rot(leg+1) = LLQuaternion(knee, LLVector3::y_axis);
            rot(leg+2) = LLQuaternion(-thigh-knee, LLVector3::y_axis);
            rot(arm) = LLQuaternion(-sign*1.36f, LLVector3::x_axis) *
                       LLQuaternion(lerp(.32f,.62f,run)*sign*swing+.10f, LLVector3::y_axis);
            rot(arm+1) = LLQuaternion(-sign*(.22f+pace*lerp(.14f,1.2f,run)), LLVector3::z_axis);
        }
        pose.pos[limbs[Pelvis]].set(0.f, height*.018f*swing, 0.f);
        // Anchor the lower foot. Both ankles use the wearer's own leg lengths.
        LLQuaternion turned[maxBones];
        LLVector3 placed[maxBones];
        place(pose, LLQuaternion(), turned, placed);
        pose.pos[limbs[Pelvis]].mV[2] += foot - llmin(placed[limbs[AnkleL]].mV[2], placed[limbs[AnkleR]].mV[2]) +
                                         height*.035f*run*pace*fabsf(sinf(phase));
    }

    void upload(const Pose& pose, F32 yaw) const
    {
        LLQuaternion rot[maxBones];
        LLVector3 pos[maxBones];
        place(pose, LLQuaternion(yaw, LLVector3::z_axis), rot, pos);
        LLVector4 rows[maxBones*3];
        for (S32 i = 0; i < count(); ++i)
        {
            const auto x = LLVector3::x_axis*rot[i], y = LLVector3::y_axis*rot[i], z = LLVector3::z_axis*rot[i];
            const LLVector3 offset = pos[i]-frames[i].rest*rot[i];
            for (S32 j = 0; j < 3; ++j)
                rows[i*3+j].set(x.mV[j],y.mV[j],z.mV[j],offset.mV[j]);
        }
        static const LLStaticHashedString joints("walk_joints");
        sWalkShader.uniform4fv(joints, count()*3, rows[0].mV);
    }
};
WalkRig sRig;

// Animations played on the rig only. They come from the keyframes the viewer already holds in memory,
// so nothing is requested, read from disk, started on the agent or told to the region.
struct Clip
{
    struct Layer
    {
        LLUUID id;
        LLKeyframeMotion::JointMotionList* keys;
        F32 from; // seconds into it when the tunnel opened
    };
    struct Track
    {
        LLKeyframeMotion::JointMotion* keys = nullptr;
        S32 layer = 0;
        S32 priority = -1;
    };
    std::vector<Layer> layers;
    std::vector<Track> turns, moves; // per bone

    // In order: where two have the same priority the one added first is seen, as on the live avatar.
    void add(const LLUUID& id, F32 from = 0.f)
    {
        if (auto* keys = LLKeyframeDataCache::getKeyframeData(id)) layers.push_back({id, keys, from});
    }

    bool prepare()
    {
        turns.assign(sRig.frames.size(), Track());
        moves.assign(sRig.frames.size(), Track());
        for (size_t l = 0; l < layers.size(); ++l)
        {
            const auto& list = *layers[l].keys;
            for (auto* joint : list.mJointMotionArray)
            {
                for (size_t i = 0; i < sRig.frames.size(); ++i)
                {
                    if (sRig.frames[i].name != joint->mJointName) continue;
                    const S32 priority = joint->mPriority == LLJoint::USE_MOTION_PRIORITY ? list.mBasePriority : joint->mPriority;
                    if (joint->mRotationCurve.mNumKeys && priority > turns[i].priority) turns[i] = {joint, S32(l), priority};
                    if (joint->mPositionCurve.mNumKeys && priority > moves[i].priority) moves[i] = {joint, S32(l), priority};
                    break;
                }
            }
        }
        // One for the hands or the face alone is no stand or walk.
        for (S32 limb : {WalkRig::HipL, WalkRig::HipR, WalkRig::KneeL, WalkRig::KneeR})
            if (!layers.empty() && turns[sRig.limbs[limb]].keys) return true;
        layers.clear();
        return false;
    }

    bool usable()
    {
        // The animation preview can drop its keyframes.
        for (const auto& layer : layers)
            if (LLKeyframeDataCache::getKeyframeData(layer.id) != layer.keys) layers.clear();
        return !layers.empty();
    }

    static F32 wrap(const LLKeyframeMotion::JointMotionList& keys, F32 t, bool repeat)
    {
        const F32 length = llmax(keys.mDuration, 0.f);
        const F32 in = keys.mLoop ? llclamp(keys.mLoopInPoint, 0.f, length) : 0.f;
        const F32 out = keys.mLoop ? llclamp(keys.mLoopOutPoint, 0.f, length) : length;
        if ((!keys.mLoop && !repeat) || out-in < .001f) return llclamp(t, 0.f, out);
        if (t > out) return in + fmodf(t-out, out-in);
        // Backwards, for walking backwards
        if (t < 0.f) return out + fmodf(t, out-in);
        return t;
    }

    // Bones it does not move keep what the pose has.
    void sample(F32 time, bool repeat, Pose& pose)
    {
        for (size_t i = 0; i < turns.size(); ++i)
        {
            if (const auto& track = turns[i]; track.keys)
            {
                const auto& layer = layers[track.layer];
                pose.rot[i] = track.keys->mRotationCurve.getValue(wrap(*layer.keys, layer.from+time, repeat), layer.keys->mDuration);
            }
            if (const auto& track = moves[i]; track.keys)
            {
                const auto& layer = layers[track.layer];
                pose.pos[i] = track.keys->mPositionCurve.getValue(wrap(*layer.keys, layer.from+time, repeat), layer.keys->mDuration);
            }
        }
    }
};
Clip sStandClip, sWalkClip, sRunClip;
bool sUpright = false; // left standing or walking: what no animation moves stays as it was

// What the avatar plays right now, from the Firestorm AO, a scripted one or neither
Clip liveClip(LLVOAvatar& av)
{
    Clip clip;
    for (LLMotion* motion : av.getMotionController().getActiveMotions())
    {
        auto* keyframes = dynamic_cast<LLKeyframeMotion*>(motion);
        if (keyframes && keyframes->isLoaded() && keyframes->getLoop() && !keyframes->isStopped() &&
            keyframes->getID() != ANIM_AGENT_TYPE)
            clip.add(keyframes->getID(), keyframes->getLastUpdateTime());
    }
    clip.prepare();
    return clip;
}

// From the active set of the Firestorm AO: its current animation for the state, or another one of it that is in
// memory. Only looks: the engine's own cycling would move on if it was asked.
Clip overriderClip(S32 state)
{
    static LLCachedControl<bool> useAO(gSavedPerAccountSettings, "UseAO", false);
    static LLCachedControl<bool> useStands(gSavedPerAccountSettings, "UseAOStands", true);
    if (!useAO() || (state == AOSet::Standing && !useStands()) || !AOEngine::instanceExists()) return {};
    auto* set = const_cast<AOSet*>(AOEngine::instance().getCurrentSet());
    if (!set) return {};
    const auto* entry = set->getState(state);
    const auto* always = set->getState(AOSet::AlwaysPlay);
    for (size_t i = 0; entry && i < entry->mSteps.size(); ++i)
    {
        Clip clip;
        for (const auto& member : entry->mSteps[(entry->mCurrentAnimation+i) % entry->mSteps.size()].mMembers)
            clip.add(member.mAssetUUID);
        if (!clip.prepare()) continue;
        if (always)
        {
            for (const LLUUID& id : always->mCurrentAnimationIDs) clip.add(id);
            for (const auto& track : always->mTracks) clip.add(track.mCurrentAnimationID);
            clip.prepare();
        }
        return clip;
    }
    return {};
}

Clip standardClip(LLVOAvatar& av, const LLUUID& motion)
{
    Clip clip;
    clip.add(av.remapMotionID(motion));
    clip.prepare();
    return clip;
}

void chooseClips(LLVOAvatar& av)
{
    static const LLUUID stands[] = {ANIM_AGENT_STAND, ANIM_AGENT_STAND_1, ANIM_AGENT_STAND_2, ANIM_AGENT_STAND_3, ANIM_AGENT_STAND_4};
    static const LLUUID moves[] = {ANIM_AGENT_WALK, ANIM_AGENT_RUN};
    const bool grounded = !av.isSitting() && !gAgent.getFlying();
    const bool standing = grounded && av.isAnyAnimationSignaled(stands, S32(std::size(stands)));
    sUpright = standing || (grounded && av.isAnyAnimationSignaled(moves, S32(std::size(moves))));
    sStandClip = standing ? liveClip(av) : Clip();
    if (sStandClip.layers.empty()) sStandClip = overriderClip(AOSet::Standing);
    if (sStandClip.layers.empty()) sStandClip = standardClip(av, ANIM_AGENT_STAND);
    sWalkClip = overriderClip(AOSet::Walking);
    if (sWalkClip.layers.empty()) sWalkClip = standardClip(av, ANIM_AGENT_WALK);
    sRunClip = overriderClip(AOSet::Running);
    if (sRunClip.layers.empty()) sRunClip = standardClip(av, ANIM_AGENT_RUN);
    LL_INFOS("MatrixWorld") << "Animations in the tunnel (0 is the built-in one): stand " << sStandClip.layers.size()
                            << ", walk " << sWalkClip.layers.size() << ", run " << sRunClip.layers.size() << LL_ENDL;
}

F32 sYaw = 0.f, sPace = 0.f, sRun = 0.f, sSpeed = 0.f, sWalkTime = 0.f, sLand = 0.f;

void currentPose(Pose& pose, F32 time)
{
    const S32 bones = sRig.count();
    auto base = [&](Pose& p)
    {
        if (sUpright) p = sRig.start;
        else sRig.builtIn(p, 0.f, 0.f, 0.f, time);
    };
    auto evaluate = [&](Pose& p, Clip& clip, F32 seconds, bool repeat, F32 pace, F32 run)
    {
        if (clip.usable())
        {
            base(p);
            clip.sample(seconds, repeat, p);
        }
        else sRig.builtIn(p, sStride, pace, run, time);
    };
    evaluate(pose, sStandClip, time, false, 0.f, 0.f);
    if (sPace > .002f)
    {
        Pose moving, running;
        evaluate(moving, sWalkClip, sWalkTime, true, 1.f, 0.f);
        if (sRun > .002f)
        {
            evaluate(running, sRunClip, sWalkTime, true, 1.f, 1.f);
            blendPose(moving, running, sRun, bones);
        }
        blendPose(pose, moving, llmin(sPace,1.f), bones);
    }
    // Out of the pose the avatar left in, and into the one it has in the new region
    blendPose(pose, sRig.start, 1.f-smooth(time/.5f), bones);
    Pose live;
    if (sLand > 0.f && isAgentAvatarValid() && sRig.read(*gAgentAvatarp, live))
        blendPose(pose, live, smooth(sLand), bones);
}

// How the avatar is seen. Distances are in ankle-to-head heights, so any avatar fills the tunnel alike.
struct View
{
    LLQuaternion turn;      // the camera's right, up and back in the avatar's frame
    LLVector3 at;           // the rig's center as the camera sees it
    F32 focal = 2.35f;
    F32 shiftX = 0.f, shiftY = .125f;
    bool ok = false;
};
View sLeaving;

// The world camera, when it has the avatar in sight
View worldView(F32 aspect)
{
    View v;
    if (!isAgentAvatarValid() || !gAgentAvatarp->getRootJoint() || gAgentCamera.cameraMouselook() || sRig.frames.empty())
        return v;
    LLJoint* root = gAgentAvatarp->getRootJoint();
    const auto& camera = *LLViewerCamera::getInstance();
    const LLQuaternion turn = root->getWorldRotation(), back = ~turn;
    const LLVector3 to = sRig.center*turn + root->getWorldPosition() - camera.getOrigin();
    const F32 depth = to*camera.getAtAxis();
    const LLRect rect = gViewerWindow->getWorldViewRectRaw();
    const F32 w = F32(gViewerWindow->getWindowWidthRaw()), h = F32(gViewerWindow->getWindowHeightRaw());
    if (!to.isFinite() || depth < .6f || depth > 60.f || w <= 0.f || h <= 0.f) return v;
    v.turn = LLQuaternion(-camera.getLeftAxis()*back, camera.getUpAxis()*back, -camera.getAtAxis()*back);
    v.at = LLVector3(-(to*camera.getLeftAxis()), to*camera.getUpAxis(), -depth) * (1.f/sRig.height);
    v.focal = F32(rect.getHeight())/h / tanf(llclamp(camera.getView(), .05f, 3.f)*.5f);
    v.shiftX = F32(rect.mLeft+rect.mRight)/w - 1.f;
    v.shiftY = F32(rect.mBottom+rect.mTop)/h - 1.f;
    v.ok = v.turn.isFinite() && fabsf(to*camera.getLeftAxis())/depth*v.focal/aspect < 1.2f &&
           fabsf(to*camera.getUpAxis())/depth*v.focal < 1.6f;
    return v;
}

// Behind the avatar. It sways a little and trails when stepping aside.
View tunnelView(F32 aspect, F32 time)
{
    View v;
    const F32 angle = .14f*sinf(.72f*time) - .26f*sSide;
    const F32 c = cosf(angle), s = sinf(angle);
    v.turn = LLQuaternion(LLVector3(s,-c,0.f), LLVector3::z_axis, LLVector3(-c,-s,0.f));
    v.at.set(0.f, 0.f, -2.45f);
    v.shiftX = sSide/aspect;
    v.ok = true;
    return v;
}

// Swings around the avatar at a changing distance, and never through it
View mixView(const View& a, const View& b, F32 amount)
{
    if (!b.ok || amount <= 0.f) return a;
    if (!a.ok || amount >= 1.f) return b;
    View v;
    v.turn = slerp(amount, a.turn, b.turn);
    v.turn.normalize();
    const F32 near_a = -a.at.mV[2], near_b = -b.at.mV[2];
    const F32 depth = expf(lerp(logf(near_a), logf(near_b), amount));
    v.at.set(lerp(a.at.mV[0]/near_a, b.at.mV[0]/near_b, amount)*depth,
             lerp(a.at.mV[1]/near_a, b.at.mV[1]/near_b, amount)*depth, -depth);
    v.focal = expf(lerp(logf(a.focal), logf(b.focal), amount));
    v.shiftX = lerp(a.shiftX, b.shiftX, amount);
    v.shiftY = lerp(a.shiftY, b.shiftY, amount);
    v.ok = true;
    return v;
}

// The walking and running keys as bound in the preferences. The agent doesn't get them while the tunnel shows.
struct Steps
{
    enum Way { None, Forward, Backward, Left, Right, Ways }; // in the order of LLAgent::EDoubleTapRunMode
    bool held[Ways] = {};
    Way tapped = None, sprint = None;
    F32 tapTime = -1.f;
    bool toggleHeld = false, toggled = false;
    bool fresh = true;
    bool running = false, sprinting = false;
    F32 x = 0.f, z = 0.f;

    void read(F32 now, bool listen)
    {
        x = z = 0.f;
        running = sprinting = false;
        if (!gKeyboard) return;
        bool down[Ways] = {}, step[Ways] = {}, runKey = false, toggleKey = false, taken[KEY_COUNT] = {};
        const MASK mask = gKeyboard->currentMask(false);
        // Sorted with the most modifiers first, and a key only does the first that fits.
        for (const auto& bind : gViewerInput.fsKeyBindings(gAgentCamera.cameraMouselook() ? MODE_FIRST_PERSON : MODE_THIRD_PERSON))
        {
            if (taken[bind.mKey] || !gKeyboard->getKeyDown(bind.mKey) || (bind.mMask & mask) != bind.mMask) continue;
            taken[bind.mKey] = true;
            const std::string& name = bind.mFunctionName;
            const bool run = name.compare(0, 4, "run_") == 0;
            Way way = None;
            if (name == "push_forward" || name == "run_forward") way = Forward;
            else if (name == "push_backward" || name == "run_backward") way = Backward;
            else if (name == "slide_left" || name == "turn_left" || name == "run_left") way = Left;
            else if (name == "slide_right" || name == "turn_right" || name == "run_right") way = Right;
            else if (name == "toggle_run") toggleKey = true;
            if (way == None) continue;
            down[way] = true;
            if (run) runKey = true;
            else step[way] = true;
        }
        // Ctrl+R is a menu shortcut, and the menu doesn't answer while teleporting.
        if (gAgent.getTeleportState() != LLAgent::TELEPORT_NONE && mask == MASK_CONTROL && gKeyboard->getKeyDown('R'))
            toggleKey = true;
        static LLCachedControl<bool> tapRun(gSavedSettings, "AllowTapTapHoldRun", true);
        const bool mayRun = !rlv_handler_t::isEnabled() || !gRlvHandler.hasBehaviour(RLV_BHVR_ALWAYSRUN);
        const bool maySprint = !rlv_handler_t::isEnabled() || !gRlvHandler.hasBehaviour(RLV_BHVR_TEMPRUN);
        if (fresh)
        {
            // Left while running with the key held
            const S32 mode = S32(gAgent.mDoubleTapRunMode);
            if (gAgent.getTempRun() && mode > None && mode < Ways && down[mode]) sprint = Way(mode);
        }
        else
        {
            if (toggleKey && !toggleHeld) toggled = !toggled;
            for (S32 i = Forward; i < Ways; ++i)
            {
                if (!step[i] || held[i]) continue;
                if (tapRun() && tapped == i && now-tapTime < .25f) sprint = Way(i);
                tapped = Way(i);
                tapTime = now;
            }
        }
        if (sprint != None && !down[sprint]) sprint = None;
        std::copy(std::begin(down), std::end(down), std::begin(held));
        toggleHeld = toggleKey;
        fresh = false;
        sprinting = maySprint && (runKey || sprint != None);
        running = sprinting || (mayRun && gAgent.getAlwaysRun() != toggled);
        if (!listen || gAgent.isMovementLocked()) return;
        x = F32(down[Right]) - F32(down[Left]);
        z = F32(down[Forward]) - F32(down[Backward]);
    }
};
Steps sSteps;

// Only the local walker holds textures. World effects keep positions and indices.
struct Surface
{
    std::vector<LLVector4a> vertices;
    std::vector<U16> indices;
    LLPointer<LLVertexBuffer> buffer;
    std::vector<LLVector2> uv;
    std::vector<LLVector4a> weights;
    LLPointer<LLViewerTexture> texture;
    LLColor4 tint = LLColor4::white;
    F32 cutoff = .24f;

    void material(LLVOVolume& obj, U8 f, const LLTextureEntry& te, const LLVector2* coords)
    {
        texture = obj.getTEImage(f);
        tint = te.getColor();
        F32 sx = te.getScaleS(), sy = te.getScaleT(), angle = te.getRotation();
        F32 ox = te.getOffsetS(), oy = te.getOffsetT();
        if (auto* mat = dynamic_cast<LLFetchedGLTFMaterial*>(te.getGLTFRenderMaterial()))
        {
            constexpr auto base = LLGLTFMaterial::GLTF_TEXTURE_INFO_BASE_COLOR;
            texture = mat->mLocalBakeTextures[base];
            if (!texture) texture = mat->mBaseColorTexture.get();
            tint = mat->mBaseColor;
            if (mat->mAlphaMode == LLGLTFMaterial::ALPHA_MODE_MASK) cutoff = mat->mAlphaCutoff;
            if (mat->mAlphaMode == LLGLTFMaterial::ALPHA_MODE_OPAQUE) cutoff = -1.f;
            const auto& tt = mat->mTextureTransform[base];
            LLGLTFMaterial::convertPBRTransformToTexture(tt.mScale, tt.mOffset, tt.mRotation, sx, sy, ox, oy, angle);
        }
        else if (const LLMaterial* legacy = te.getMaterialParams().get())
        {
            // A mesh body often ignores the alpha of the baked texture, which an alpha layer has emptied.
            const U8 mode = legacy->getDiffuseAlphaMode();
            if (mode == LLMaterial::DIFFUSE_ALPHA_MODE_MASK) cutoff = F32(legacy->getAlphaMaskCutoff())/255.f;
            else if (mode != LLMaterial::DIFFUSE_ALPHA_MODE_BLEND) cutoff = -1.f;
        }
        const F32 c = cosf(angle), s = sinf(angle);
        for (size_t i = 0; i < uv.size(); ++i)
        {
            F32 u = coords[i].mV[0]-.5f, v = coords[i].mV[1]-.5f;
            uv[i].set((c*u+s*v)*sx+ox+.5f, (c*v-s*u)*sy+oy+.5f);
        }
    }

    bool upload()
    {
        if (buffer) return true;
        if (vertices.empty() || indices.empty()) return false;
        U32 mask = LLVertexBuffer::MAP_VERTEX;
        if (!uv.empty()) mask |= LLVertexBuffer::MAP_TEXCOORD0 | LLVertexBuffer::MAP_WEIGHT4;
        buffer = new LLVertexBuffer(mask);
        if (!buffer->allocateBuffer(U32(vertices.size()), U32(indices.size())))
        {
            buffer = nullptr;
            return false;
        }
        buffer->setPositionData(vertices.data());
        if (!uv.empty())
        {
            buffer->setTexCoord0Data(uv.data());
            buffer->setWeight4Data(weights.data());
            std::vector<LLVector2>().swap(uv);
            std::vector<LLVector4a>().swap(weights);
        }
        buffer->setIndexData(indices.data());
        buffer->unmapBuffer();
        std::vector<LLVector4a>().swap(vertices);
        std::vector<U16>().swap(indices);
        return true;
    }
};

// Not drawn in world either. A PBR face ignores the color and texture of the plain one.
bool hiddenFace(const LLTextureEntry& te)
{
    if (const auto* mat = te.getGLTFRenderMaterial())
        return mat->mAlphaMode != LLGLTFMaterial::ALPHA_MODE_OPAQUE && mat->mBaseColor.mV[3] <= .01f;
    return te.getColor().mV[3] <= .01f || te.getID() == IMG_INVISIBLE;
}

// Shows the avatar's own baked skin: a mesh body or head
bool bakedFace(const LLTextureEntry& te)
{
    const auto* mat = te.getGLTFRenderMaterial();
    return LLAvatarAppearanceDefines::LLAvatarAppearanceDictionary::isBakedImageId(
        mat ? mat->mTextureId[LLGLTFMaterial::GLTF_TEXTURE_INFO_BASE_COLOR] : te.getID());
}

// What gets copied first when an avatar is over the limits
enum EPass { PASS_BODY, PASS_RIGGED, PASS_RIGID, PASS_COUNT };

struct Shell
{
    static constexpr U32 ghostVertices = 360000, ghostIndices = 1500000;
    enum EState { READY, WAITING, FAILED };
    EState state = READY;
    bool walker = false;
    std::vector<Surface> parts;
    U32 vertexCount = 0, indexCount = 0;
    F32 low = 0.f, high = 0.f;
    LLVector3 right;

    template<class Position, class Index>
    void append(U32 count, U32 indices, Position position, Index index)
    {
        // The walker is one avatar for a few seconds, and dressed ones pass a million triangles.
        const U32 maxVertices = walker ? 2000000 : ghostVertices, maxIndices = walker ? 7500000 : ghostIndices;
        if (!count || count > 65535 || indices < 3 || indices % 3 ||
            count > maxVertices - vertexCount || indices > maxIndices - indexCount)
            return;
        if (walker || parts.empty() || parts.back().vertices.size() + count > 65535)
            parts.emplace_back();
        Surface& part = parts.back();
        const U32 base = U32(part.vertices.size());
        const size_t start = part.indices.size();
        part.vertices.resize(base + count);
        if (walker)
        {
            part.weights.resize(count);
            part.uv.resize(count);
        }
        F32 minZ = low, maxZ = high;
        for (U32 i = 0; i < count; ++i)
        {
            const LLVector3 p = position(i);
            if (!p.isFinite() || p.lengthSquared() > 36.f)
            {
                part.vertices.resize(base);
                return;
            }
            part.vertices[base+i].set(p.mV[0], p.mV[1], p.mV[2], 1.f);
            minZ = llmin(minZ, p.mV[2]);
            maxZ = llmax(maxZ, p.mV[2]);
        }
        part.indices.resize(start + indices);
        for (U32 i = 0; i < indices; ++i)
        {
            const U32 idx = index(i);
            if (idx >= count)
            {
                part.vertices.resize(base);
                part.indices.resize(start);
                return;
            }
            part.indices[start+i] = U16(base + idx);
        }
        low = minZ;
        high = maxZ;
        vertexCount += count;
        indexCount += indices;
    }

    void classic(LLVOAvatar& av, const LLVector3& origin)
    {
        const auto* dict = av.getDictionary();
        for (const auto& entry : dict->getMeshEntries())
        {
            const auto* desc = entry.second;
            if (!av.isTextureVisible(dict->bakedToLocalTextureIndex(desc->mBakedID)))
                continue;
            // The skirt mesh always exists. The avatar only draws it while a system skirt is worn.
            if (entry.first == LLAvatarAppearanceDefines::MESH_ID_SKIRT &&
                !av.isWearingWearableType(LLWearableType::WT_SKIRT))
                continue;
            // Without its texture a part would be plain white, and what an alpha layer hides is unknown.
            LLPointer<LLViewerTexture> texture = av.getBakedTexture(U8(desc->mBakedID));
            if (!texture || !texture->hasGLTexture()) continue;
            auto* lod = dynamic_cast<LLAvatarJoint*>(av.getRootJoint()->findJoint(desc->mName));
            if (!lod) continue;
            for (auto* piece : lod->mMeshParts)
            {
                auto* mesh = piece->getMesh();
                // Not visible: a mesh body that uses the baked textures replaces this part.
                if (!piece->getValid() || !piece->fsIsVisible() || !mesh || !mesh->getCoords()) continue;
                // Classic meshes blend consecutive joints, with a parent pivot
                // preceding each chain. Keep the transforms in agent space.
                std::vector<LLMatrix4> matrices;
                std::vector<S32> bones;
                if (mesh->hasWeights())
                {
                    const auto& joints = mesh->getReferenceMesh()->mJointRenderData;
                    for (size_t i = 0; i < joints.size(); ++i)
                    {
                        auto* joint = joints[i];
                        auto* skin = joint->mSkinJoint;
                        if (!skin && i+1 < joints.size()) skin = joints[i+1]->mSkinJoint;
                        if (!skin || !joint->mWorldMatrix) break;
                        if (walker) bones.push_back(sRig.bone(joint->mSkinJoint ? skin->mJoint : skin->mJoint->getParent()));
                        const auto& offset = joint->mSkinJoint ? skin->mRootToJointSkinOffset :
                                                                skin->mRootToParentJointSkinOffset;
                        auto& transform = matrices.emplace_back(*joint->mWorldMatrix);
                        transform.translate(offset * transform.getMat3());
                    }
                    if (matrices.empty() || !mesh->getWeights()) continue;
                }
                // Leave out what an alpha layer hides, usually the body and hair under mesh ones.
                std::vector<U32> kept, faces;
                std::vector<S32> remap(mesh->getNumVertices(), -1);
                const LLVector2* coords = mesh->getTexCoords();
                for (S32 f = 0; f < mesh->getNumFaces(); ++f)
                {
                    const auto& face = mesh->getFaces()[f];
                    if (coords && !texture->getMask(coords[face[0]]) && !texture->getMask(coords[face[1]]) &&
                        !texture->getMask(coords[face[2]]))
                        continue;
                    for (S32 k = 0; k < 3; ++k)
                    {
                        S32& slot = remap[face[k]];
                        if (slot < 0)
                        {
                            slot = S32(kept.size());
                            kept.push_back(U32(face[k]));
                        }
                        faces.push_back(U32(slot));
                    }
                }
                const auto world = piece->getWorldMatrix();
                const auto before = vertexCount;
                const S32 rigid = walker ? sRig.bone(piece) : 0;
                append(U32(kept.size()), U32(faces.size()),
                    [&](U32 v) -> LLVector3
                    {
                        const U32 i = kept[v];
                        LLVector3 p(mesh->getCoords()[i]);
                        if (matrices.empty())
                        {
                            if (!walker) return p * world - origin;
                            parts.back().weights[v].set(F32(rigid)+.5f,0,0,0);
                            return sRig.rest(p * world, rigid);
                        }
                        F32 w = llclamp(mesh->getWeights()[i], 0.f, F32(matrices.size()-1));
                        size_t j = size_t(w);
                        auto a = p * matrices[j];
                        auto b = p * matrices[llmin(j+1, matrices.size()-1)];
                        F32 fraction = w-F32(j);
                        if (!walker) return a + (b-a)*fraction - origin;
                        S32 first = bones[j], next = bones[llmin(j+1,bones.size()-1)];
                        parts.back().weights[v].set(F32(first)+.5f*(1.f-fraction), F32(next)+.5f*fraction, 0, 0);
                        return sRig.rest(a,first)*(1.f-fraction)+sRig.rest(b,next)*fraction;
                    },
                    [&](U32 i) { return faces[i]; });
                if (walker && vertexCount != before)
                {
                    auto& part = parts.back();
                    part.texture = texture;
                    if (coords)
                        for (size_t v = 0; v < kept.size(); ++v) part.uv[v] = coords[kept[v]];
                }
                break;
            }
        }
    }

    // For the walker. The ghosts' attachments go through ShellJob.
    void attachment(LLVOAvatar& av, LLVOVolume& obj, S32 rigid, EPass pass)
    {
        auto* volume = obj.getVolume();
        if (!volume || obj.isDead() || obj.isHUDAttachment() || obj.isAnimatedObject()) return;
        auto wanted = [&](S32 f)
        {
            const auto* te = obj.getTE(U8(f));
            return te && !hiddenFace(*te) && (pass == PASS_RIGID || bakedFace(*te) == (pass == PASS_BODY));
        };
        const S32 faceCount = llmin(volume->getNumVolumeFaces(), S32(obj.getNumTEs()));
        S32 first = 0;
        while (first < faceCount && !wanted(first)) ++first;
        if (first == faceCount) return;
        const auto* skin = obj.getSkinInfo();
        std::vector<LLMatrix4a> palette, neutrals;
        std::vector<S32> bones;
        if (skin)
        {
            const U32 n = LLSkinningUtil::getMeshJointCount(skin);
            if (!n || skin->mInvBindMatrix.size() < n) return;
            palette.resize(n);
            LLSkinningUtil::initSkinningMatrixPalette(palette.data(), S32(n), skin, &av);
            for (U32 j = 0; j < n; ++j)
            {
                bones.push_back(sRig.bone(av.getJoint(skin->mJointNums[j])));
                // From the mesh to the rig's rest pose in one matrix, instead of three steps per weight
                auto place = [&](F32 x, F32 y, F32 z)
                {
                    LLVector4a bound, posed;
                    skin->mBindShapeMatrix.affineTransform(LLVector4a(x,y,z), bound);
                    palette[j].affineTransform(bound, posed);
                    return sRig.rest(LLVector3(posed), bones[j]);
                };
                const LLVector3 t = place(0,0,0);
                const LLVector3 x = place(1,0,0)-t, y = place(0,1,0)-t, z = place(0,0,1)-t;
                LLMatrix4a& m = neutrals.emplace_back();
                m.mMatrix[0].set(x.mV[0],x.mV[1],x.mV[2],0.f);
                m.mMatrix[1].set(y.mV[0],y.mV[1],y.mV[2],0.f);
                m.mMatrix[2].set(z.mV[0],z.mV[1],z.mV[2],0.f);
                m.mMatrix[3].set(t.mV[0],t.mV[1],t.mV[2],1.f);
            }
        }
        const auto rotation = obj.getRenderRotation();
        for (S32 f = first; f < faceCount; ++f)
        {
            if (!wanted(f)) continue;
            const auto* te = obj.getTE(U8(f));
            const auto& face = volume->getVolumeFace(f);
            if (!face.mPositions || !face.mIndices || (skin && !face.mWeights)) continue;
            if (!face.mTexCoords) continue;
            const U32 before = vertexCount;
            append(U32(face.mNumVertices), U32(face.mNumIndices),
                [&](U32 i) -> LLVector3
                {
                    if (!skin)
                    {
                        LLVector3 p(face.mPositions[i]);
                        p.scaleVec(obj.getScale());
                        parts.back().weights[i].set(F32(rigid)+.5f,0,0,0);
                        return sRig.rest(p * rotation + obj.getRenderPosition(), rigid);
                    }
                    const F32* src = face.mWeights[i].getF32ptr();
                    LLVector4a neutral;
                    neutral.clear();
                    F32 packed[4] = {}, total = 0.f;
                    for (U32 k = 0; k < 4; ++k)
                    {
                        if (!(src[k] >= 0.f && src[k] < F32(palette.size()))) continue;
                        U32 j = U32(src[k]);
                        F32 amount = src[k]-F32(j);
                        if (amount <= 0.f) continue;
                        LLVector4a posed;
                        neutrals[j].affineTransform(face.mPositions[i], posed);
                        posed.mul(amount);
                        neutral.add(posed);
                        packed[k] = F32(bones[j])+.5f*amount;
                        total += amount;
                    }
                    parts.back().weights[i].set(packed[0],packed[1],packed[2],packed[3]);
                    return LLVector3(neutral) / llmax(total,.00001f);
                }, [&](U32 i) { return U32(face.mIndices[i]); });
            if (before != vertexCount) parts.back().material(obj,U8(f),*te,face.mTexCoords);
        }
    }
};

using ShellPtr = std::shared_ptr<Shell>;
struct History
{
    LLUUID id;
    F32 when;
    ShellPtr shell;
};
std::deque<History> sHistory;
ShellPtr sWalker;
std::unique_ptr<LLRenderTarget> sScene;
F32 sNextAttempt = 0.f;

ShellPtr previous(const LLUUID& id, F32 maxAge = 60.f)
{
    for (const auto& h : sHistory)
        if (h.id == id && sClock.getElapsedTimeF32()-h.when <= maxAge) return h.shell;
    return {};
}

// Whether everything worn is here. Until then the system body shows where a mesh body will replace it.
bool dressed(LLVOAvatar& av)
{
    return av.isFullyLoaded() ||
           (!av.mSimAttachments.empty() && !av.hasPendingAttachedMeshes() && av.getAttachmentCount() >= S32(av.mSimAttachments.size()));
}

// The shells of other avatars, and the agent's own for its arrival. The avatar can be gone a moment later, so its
// joints are read at once, and only shared mesh data is kept. The vertices follow over the next frames: all in
// one go took up to a second when somebody left, most of it in the heap, which every added face went back to.
struct ShellJob
{
    struct Piece
    {
        LLPointer<LLVolume> volume;
        S32 face;
        U32 vertices, indices;
        size_t matrix;  // the first of its joints, or the only one of a rigid piece
        U32 joints;     // 0 when rigid
    };
    LLUUID id;
    ShellPtr shell;
    std::vector<LLMatrix4a> matrices; // from the mesh to the avatar's position
    std::vector<Piece> pieces;
    size_t next = 0;
    U32 vertex = 0, index = 0; // done of the current piece
    size_t firstVertex = 0, firstIndex = 0;
    F32 low = 0.f, high = 0.f;

    // Only the first job in the queue fills these. They keep their memory for the next one.
    static std::vector<LLVector4a> sVertices;
    static std::vector<U16> sIndices;

    void add(LLVOAvatar& av, LLVOVolume& obj, const LLVector3& origin, EPass pass)
    {
        LLVolume* volume = obj.getVolume();
        if (!volume || obj.isDead() || obj.isHUDAttachment() || obj.isAnimatedObject()) return;
        const auto* skin = obj.getSkinInfo();
        const U32 joints = skin ? LLSkinningUtil::getMeshJointCount(skin) : 0;
        if (skin && (!joints || skin->mInvBindMatrix.size() < joints)) return;
        const size_t matrix = matrices.size();
        const S32 faceCount = llmin(volume->getNumVolumeFaces(), S32(obj.getNumTEs()));
        for (S32 f = 0; f < faceCount; ++f)
        {
            const auto* te = obj.getTE(U8(f));
            if (!te || hiddenFace(*te) || (pass != PASS_RIGID && bakedFace(*te) != (pass == PASS_BODY))) continue;
            const auto& face = volume->getVolumeFace(f);
            const U32 count = U32(llmax(face.mNumVertices,0)), indices = U32(llmax(face.mNumIndices,0));
            if (!face.mPositions || !face.mIndices || (skin && !face.mWeights) || !count || count > 65535 ||
                indices < 3 || indices % 3 || count > Shell::ghostVertices - llmin(shell->vertexCount, Shell::ghostVertices) ||
                indices > Shell::ghostIndices - llmin(shell->indexCount, Shell::ghostIndices))
                continue;
            pieces.push_back({volume, f, count, indices, matrix, joints});
            shell->vertexCount += count;
            shell->indexCount += indices;
        }
        if (pieces.empty() || pieces.back().matrix != matrix || pieces.back().volume.get() != volume) return;
        if (skin)
        {
            matrices.resize(matrix+joints);
            LLSkinningUtil::initSkinningMatrixPalette(&matrices[matrix], S32(joints), skin, &av);
            const LLVector4a back(-origin.mV[0], -origin.mV[1], -origin.mV[2], 0.f);
            for (U32 j = 0; j < joints; ++j)
            {
                LLMatrix4a placed;
                matMul(skin->mBindShapeMatrix, matrices[matrix+j], placed);
                placed.mMatrix[3].add(back);
                matrices[matrix+j] = placed;
            }
        }
        else
        {
            const LLQuaternion turn = obj.getRenderRotation();
            const LLVector3 size = obj.getScale(), at = obj.getRenderPosition() - origin;
            const LLVector3 x = LLVector3(size.mV[0],0.f,0.f)*turn, y = LLVector3(0.f,size.mV[1],0.f)*turn,
                            z = LLVector3(0.f,0.f,size.mV[2])*turn;
            auto& m = matrices.emplace_back();
            m.mMatrix[0].set(x.mV[0],x.mV[1],x.mV[2],0.f);
            m.mMatrix[1].set(y.mV[0],y.mV[1],y.mV[2],0.f);
            m.mMatrix[2].set(z.mV[0],z.mV[1],z.mV[2],0.f);
            m.mMatrix[3].set(at.mV[0],at.mV[1],at.mV[2],1.f);
        }
    }

    void flush()
    {
        if (!sVertices.empty() && !sIndices.empty())
        {
            LLPointer<LLVertexBuffer> buffer = new LLVertexBuffer(LLVertexBuffer::MAP_VERTEX);
            if (buffer->allocateBuffer(U32(sVertices.size()), U32(sIndices.size())))
            {
                buffer->setPositionData(sVertices.data());
                buffer->setIndexData(sIndices.data());
                buffer->unmapBuffer();
                shell->parts.emplace_back().buffer = buffer;
            }
        }
        sVertices.clear();
        sIndices.clear();
    }

    void leave(bool keep)
    {
        Piece& piece = pieces[next++];
        if (keep)
        {
            shell->low = llmin(shell->low, low);
            shell->high = llmax(shell->high, high);
        }
        else
        {
            sVertices.resize(firstVertex);
            sIndices.resize(firstIndex);
            shell->vertexCount -= piece.vertices;
            shell->indexCount -= piece.indices;
        }
        LLVolume::fsRelease(piece.volume);
        vertex = index = 0;
    }

    // A small step, well under a millisecond. False when there is nothing left to do.
    bool advance()
    {
        if (next == pieces.size())
        {
            flush();
            return false;
        }
        const Piece& piece = pieces[next];
        if (!vertex)
        {
            if (sVertices.size() + piece.vertices > 65535)
            {
                flush();
                return true;
            }
            firstVertex = sVertices.size();
            firstIndex = sIndices.size();
            low = high = 0.f;
        }
        // The mesh can have been loaded again since.
        const LLVolumeFace* face = piece.face < piece.volume->getNumVolumeFaces() ? &piece.volume->getVolumeFace(piece.face) : nullptr;
        if (!face || U32(face->mNumVertices) != piece.vertices || U32(face->mNumIndices) != piece.indices ||
            !face->mPositions || !face->mIndices || (piece.joints && !face->mWeights))
        {
            leave(false);
            return true;
        }
        if (!vertex)
        {
            sVertices.resize(firstVertex + piece.vertices);
            sIndices.resize(firstIndex + piece.indices);
        }
        const LLMatrix4a* joints = &matrices[piece.matrix];
        for (const U32 end = llmin(vertex+2048, piece.vertices); vertex < end; ++vertex)
        {
            LLVector4a& to = sVertices[firstVertex+vertex];
            if (piece.joints)
            {
                LLMatrix4a blended;
                FSSkinningUtil::getPerVertexSkinMatrixSSE(face->mWeights[vertex], joints, false, blended, piece.joints);
                blended.affineTransform(face->mPositions[vertex], to);
            }
            else joints->affineTransform(face->mPositions[vertex], to);
            F32* p = to.getF32ptr();
            p[3] = 1.f;
            // Also when it is not a number
            if (!(p[0]*p[0] + p[1]*p[1] + p[2]*p[2] <= 36.f))
            {
                leave(false);
                return true;
            }
            low = llmin(low, p[2]);
            high = llmax(high, p[2]);
        }
        if (vertex < piece.vertices) return true;
        for (const U32 end = llmin(index+16384, piece.indices); index < end; ++index)
        {
            const U32 i = face->mIndices[index];
            if (i >= piece.vertices)
            {
                leave(false);
                return true;
            }
            sIndices[firstIndex+index] = U16(firstVertex + i);
        }
        if (index == piece.indices) leave(true);
        return true;
    }
};
std::vector<LLVector4a> ShellJob::sVertices;
std::vector<U16> ShellJob::sIndices;
std::deque<ShellJob> sJobs;
std::unordered_map<LLUUID, F32> sTried; // when a shell of this avatar was last started

// What the ghosts of other avatars may take of a frame, once for reading joints and once for vertices
constexpr F32 ghostSeconds = .0015f;

void dropJobs()
{
    sJobs.clear();
    std::vector<LLVector4a>().swap(ShellJob::sVertices);
    std::vector<U16>().swap(ShellJob::sIndices);
    sTried.clear();
}

void workJobs()
{
    if (sJobs.empty()) return;
    LLTimer timer;
    do
    {
        ShellJob& job = sJobs.front();
        if (job.advance()) continue;
        Shell& shell = *job.shell;
        shell.state = shell.indexCount && shell.high-shell.low >= .25f ? Shell::READY : Shell::FAILED;
        if (shell.state == Shell::READY)
        {
            std::erase_if(sHistory, [&](const History& h) { return h.id == job.id; });
            sHistory.push_front({job.id, sClock.getElapsedTimeF32(), job.shell});
            while (sHistory.size() > 8) sHistory.pop_back();
        }
        sJobs.pop_front();
    }
    while (!sJobs.empty() && timer.getElapsedTimeF32() < ghostSeconds);
}

// Starts a shell, unless one is on its way. It can't be drawn before it is READY.
ShellPtr capture(LLVOAvatar& av, F32 again = 1.f)
{
    const LLUUID& id = av.getID();
    U32 waiting = 0;
    for (const auto& job : sJobs)
    {
        if (job.id == id) return job.shell;
        waiting += job.shell->vertexCount;
    }
    auto prior = previous(id);
    if (!dressed(av) || !av.isBuilt() || !av.getRootJoint()) return prior;
    const F32 now = sClock.getElapsedTimeF32();
    static F32 frame = -1.f, spent = 0.f;
    if (frame != now)
    {
        frame = now;
        spent = 0.f;
    }
    if (!av.isSelf())
    {
        // In a crowd the rest leave the simple figure.
        if (spent > ghostSeconds || waiting > 1000000) return prior;
        const auto tried = sTried.find(id);
        if (tried != sTried.end() && now-tried->second < again) return prior;
    }
    if (sTried.size() > 256) sTried.clear();
    sTried[id] = now;
    LLTimer timer;
    ShellJob job;
    job.id = id;
    job.shell = std::make_shared<Shell>();
    Shell& shell = *job.shell;
    shell.state = Shell::WAITING;
    const auto center = av.getRenderPosition();
    shell.right = -LLVector3::y_axis * av.getRenderRotation();
    shell.right.mV[2] = 0;
    if (shell.right.normalize() < .01f) shell.right = -LLVector3::y_axis;
    shell.classic(av, center);
    // The mesh body gets priority over clothes and hair, and those over rigid accessories.
    for (S32 pass = PASS_BODY; pass < PASS_COUNT; ++pass)
    {
        auto collect = [&](LLViewerObject* object)
        {
            auto* volume = dynamic_cast<LLVOVolume*>(object);
            if (volume && volume->isRiggedMesh() == (pass != PASS_RIGID)) job.add(av, *volume, center, EPass(pass));
        };
        for (const auto& point : av.mAttachmentPoints)
        {
            if (!point.second || point.second->getIsHUDAttachment()) continue;
            for (const auto& root : point.second->mAttachedObjects)
            {
                if (!root || root->isDead() || root->isHUDAttachment()) continue;
                collect(root.get());
                for (const auto& child : root->getChildren()) collect(child.get());
            }
        }
    }
    spent += timer.getElapsedTimeF32();
    if (!shell.indexCount || (prior && !av.isFullyLoaded() && prior->vertexCount > shell.vertexCount)) return prior;
    sJobs.push_back(std::move(job));
    return sJobs.back().shell;
}

// The copy of the agent's own avatar for the tunnel, made piece by piece while the region answers
struct WalkerBuild
{
    struct Piece
    {
        LLPointer<LLViewerObject> object;
        S32 rigid;
        EPass pass;
    };
    std::vector<Piece> pieces;
    size_t next = 0, uploaded = 0;
    ShellPtr shell;
    bool failed = false;

    void begin(LLVOAvatar& av)
    {
        if (!sRig.init(av))
        {
            failed = true;
            return;
        }
        shell = std::make_shared<Shell>();
        shell->walker = true;
        shell->classic(av, av.getRenderPosition());
        // The same order as in capture()
        for (S32 pass = PASS_BODY; pass < PASS_COUNT; ++pass)
        {
            auto collect = [&](LLViewerObject* object, S32 rigid)
            {
                auto* volume = dynamic_cast<LLVOVolume*>(object);
                if (volume && volume->isRiggedMesh() == (pass != PASS_RIGID))
                    pieces.push_back({object, rigid, EPass(pass)});
            };
            for (const auto& point : av.mAttachmentPoints)
            {
                if (!point.second || point.second->getIsHUDAttachment()) continue;
                for (const auto& root : point.second->mAttachedObjects)
                {
                    if (!root || root->isDead() || root->isHUDAttachment()) continue;
                    const S32 rigid = sRig.bone(point.second);
                    collect(root.get(), rigid);
                    for (const auto& child : root->getChildren()) collect(child.get(), rigid);
                }
            }
        }
    }

    void work(LLVOAvatar& av, F32 seconds, bool toGPU)
    {
        if (failed || (shell && next == pieces.size() && (!toGPU || uploaded == shell->parts.size())) || !dressed(av)) return;
        LLTimer timer;
        if (!shell) begin(av);
        else sRig.refresh();
        while (!failed)
        {
            // Unused parts go to the GPU here as well, or the first frame of the tunnel would have to wait for all.
            if (toGPU && uploaded < shell->parts.size()) shell->parts[uploaded++].upload();
            else if (next < pieces.size())
            {
                const Piece& piece = pieces[next++];
                if (auto* volume = dynamic_cast<LLVOVolume*>(piece.object.get()))
                    shell->attachment(av, *volume, piece.rigid, piece.pass);
            }
            else break;
            if (timer.getElapsedTimeF32() > seconds) break;
        }
    }
};
WalkerBuild sBuild;
std::unique_ptr<LLRenderTarget> sFrozen; // the last picture of the old region, under the tunnel while it fades in
LLFrameTimer sHold, sArrival;
bool sLanded = false; // the teleport is over, one way or the other

void noteLanding()
{
    const bool over = gAgent.getTeleportState() == LLAgent::TELEPORT_NONE;
    if (over && !sLanded) sArrival.reset();
    sLanded = over;
}

void drawShell(Shell& shell, const LLVector3& origin, F32 time, F32 mode, F32 age, F32 alpha, F32 aspect)
{
    static const LLStaticHashedString center("shell_center"), axis("shell_axis");
    static LLCachedControl<S32> theme(gSavedSettings, "FSMatrixWorldTheme", 0);
    LLGLDisable cull(GL_CULL_FACE);
    sSurface.bind();
    sSurface.uniform1i(styleUniform, llclamp(theme(), 0, 6));
    sSurface.uniform4f(walkUniform, aspect, sSide, sTravel, sStride);
    sSurface.uniform4f(center, origin.mV[0], origin.mV[1], origin.mV[2], (shell.low+shell.high)*.5f);
    sSurface.uniform4f(axis, shell.right.mV[0], shell.right.mV[1],
                       FSReverseZ::active() ? -1.f : 1.f, .91f/(shell.high-shell.low));
    auto submit = [&](bool sparks)
    {
        sSurface.uniform4f(stageUniform, time, sparks ? 3.f : mode, age, alpha);
        for (auto& part : shell.parts)
        {
            if (!part.upload()) continue;
            auto& vb = part.buffer;
            vb->setBuffer();
            if (sparks) vb->drawArrays(LLRender::POINTS, 0, vb->getNumVerts());
            else vb->drawRange(LLRender::TRIANGLES, 0, vb->getNumVerts()-1, vb->getNumIndices(), 0);
        }
    };
    if (age < .81f) submit(false);
    if (age > .2f)
    {
        glEnable(GL_PROGRAM_POINT_SIZE);
        submit(true);
        glDisable(GL_PROGRAM_POINT_SIZE);
    }
    sShader.bind();
}

struct Echo
{
    LLUUID id;
    LLVector3d origin;
    F32 birth;
    F32 asked; // birth waits for the shell from here on
    LLVector3 bones[15];
    ShellPtr shell;
    bool arriving = false; // breaks up over an avatar that is shown again, and follows it
};
std::vector<Echo> sGhosts, sLoading;

void uniformState(F32 time, F32 mode, F32 age, F32 alpha)
{
    static LLCachedControl<S32> theme(gSavedSettings, "FSMatrixWorldTheme", 0);
    sShader.uniform4f(stageUniform, time, mode, age, alpha);
    sShader.uniform1i(styleUniform, llclamp(theme(), 0, 6));
}

void quad(const LLVector3& center, const LLVector3& right, const LLVector3& up)
{
    gGL.begin(LLRender::TRIANGLES);
    for (auto i : {0, 1, 3, 0, 3, 2})
    {
        F32 x = (i & 1) ? 1.f : -1.f;
        F32 y = (i & 2) ? 1.f : -1.f;
        gGL.texCoord2f(x, y);
        gGL.vertex3fv((center + right*x + up*y).mV);
    }
    gGL.end();
    gGL.flush();
}

// ignoreFriendsOnly: whether it would qualify without "Render Only Friends", which also makes others invisible and too slow
bool eligible(LLVOAvatar& av, bool ignoreFriendsOnly = false)
{
    if (av.mIsDummy || av.isDead() || av.isUIAvatar() || av.isControlAvatar() || av.isInMuteList() ||
        av.isVisuallyMuted() || av.isTooComplex())
        return false;
    if (ignoreFriendsOnly)
        return av.mDrawable.notNull() && av.mDrawable->isVisible();
    return av.isVisible() && !av.isTooSlow();
}

Echo snapshot(LLVOAvatar& av)
{
    static constexpr const char* names[] = {
        "mPelvis", "mChest", "mHead",
        "mShoulderLeft", "mElbowLeft", "mWristLeft",
        "mShoulderRight", "mElbowRight", "mWristRight",
        "mHipLeft", "mKneeLeft", "mAnkleLeft",
        "mHipRight", "mKneeRight", "mAnkleRight"
    };
    Echo echo{};
    echo.id = av.getID();
    echo.birth = echo.asked = sClock.getElapsedTimeF32();
    const LLVector3 center = av.getRenderPosition();
    echo.origin = gAgent.getPosGlobalFromAgent(center);
    if (av.isBuilt())
    {
        for (U32 i = 0; i < std::size(names); ++i)
        {
            if (LLJoint* joint = av.getJoint(names[i]))
            {
                LLVector3 offset = joint->getWorldPosition() - center;
                if (offset.isFinite() && offset.lengthSquared() < 9.f)
                    echo.bones[i] = offset;
            }
        }
    }
    return echo;
}

// At most this many ghosts keep a full shell, so a crowd leaving at once is neither skinned nor drawn in full.
constexpr S32 maxShells = 8;

void addGhost(LLVOAvatar& av, bool arriving)
{
    if (sGhosts.size() >= 64)
        sGhosts.erase(sGhosts.begin());
    Echo echo = snapshot(av);
    echo.arriving = arriving;
    S32 shells = 0, fresh = 0;
    for (const auto& ghost : sGhosts)
    {
        if (!ghost.shell) continue;
        ++shells;
        if (echo.asked - ghost.asked < .1f) ++fresh;
    }
    if (fresh < maxShells)
    {
        echo.shell = previous(echo.id, 1.f);
        if (!echo.shell) echo.shell = capture(av);
        if (echo.shell && shells >= maxShells)
        {
            auto oldest = std::find_if(sGhosts.begin(), sGhosts.end(), [](const Echo& e) { return bool(e.shell); });
            oldest->shell.reset();
        }
    }
    sGhosts.push_back(std::move(echo));
}

// "Render Only Friends" was switched: everyone it hides leaves a ghost, everyone it shows again appears out of one.
void friendsOnlyChanged(bool hidden)
{
    const LLVector3 eye = LLViewerCamera::getInstance()->getOrigin();
    std::vector<std::pair<F32, LLVOAvatar*>> changed;
    for (LLCharacter* character : LLCharacter::sInstances)
    {
        auto* av = static_cast<LLVOAvatar*>(character);
        if (!av->isSelf() && !av->isBuddy() && eligible(*av, hidden) && (hidden || av->isFullyLoaded()))
            changed.emplace_back((av->getRenderPosition()-eye).lengthSquared(), av);
    }
    // The nearest get the full shells.
    std::sort(changed.begin(), changed.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    if (changed.size() > 64) changed.resize(64);
    for (const auto& entry : changed)
    {
        std::erase_if(sGhosts, [&](const Echo& e) { return e.id == entry.second->getID(); });
        addGhost(*entry.second, !hidden);
    }
}
}

void FSMatrixWorld::loadShader(S32 level)
{
    sShader.mName = "Matrix world";
    sShader.mShaderLevel = level;
    sShader.mShaderFiles = {{"interface/fsMatrixWorldV.glsl", GL_VERTEX_SHADER},
                            {"interface/fsMatrixWorldF.glsl", GL_FRAGMENT_SHADER}};
    sSurface.mName = "Matrix avatar shell";
    sSurface.mShaderLevel = level;
    sSurface.mShaderFiles = {{"interface/fsMatrixShellV.glsl", GL_VERTEX_SHADER},
                             {"interface/fsMatrixWorldF.glsl", GL_FRAGMENT_SHADER}};
    sSurface.addPermutation("FS_MATRIX_SHELL", "1");
    sWalkShader.mName = "Matrix local avatar";
    sWalkShader.mShaderLevel = level;
    sWalkShader.mShaderFiles = {{"interface/fsMatrixWalkV.glsl", GL_VERTEX_SHADER},
                                {"interface/fsMatrixWalkF.glsl", GL_FRAGMENT_SHADER}};
    sReady = sShader.createShader() && sSurface.createShader() && sWalkShader.createShader();
    if (!sReady)
    {
        LL_WARNS() << "Matrix world unavailable, using stock loading effects" << LL_ENDL;
    }
}

bool FSMatrixWorld::enabled()
{
    static LLCachedControl<bool> on(gSavedSettings, "FSMatrixWorld", false);
    return on() && sReady && sShader.isComplete();
}

void FSMatrixWorld::beginTeleport(U64 destination)
{
    const bool other = gAgent.getRegion() && gAgent.getRegion()->getHandle() != destination;
    if (enabled() && other && sActive && sPresented)
    {
        // The next teleport started before the tunnel of the last one closed: stay in it.
        sDestination = destination;
        sHold.reset();
        gViewerWindow->setShowProgress(true, true);
        return;
    }
    WalkerBuild build = std::move(sBuild);
    endTeleport();
    sGhosts.clear();
    if (!enabled() || !gAgent.getRegion())
        return;
    if (!other)
    {
        // Within the region the world stays in sight.
        sWaiting = true;
        return;
    }
    sSide = sYaw = sPace = sRun = sSpeed = sWalkTime = sLand = 0.f;
    sLeaving = View();
    sSteps = Steps();
    if (isAgentAvatarValid() && gAgentAvatarp->isBuilt())
    {
        // Kept for the rezzing effect on arrival, when the mesh body has yet to load again.
        capture(*gAgentAvatarp);
        build.work(*gAgentAvatarp, F32_MAX, false);
        if (build.shell && build.shell->indexCount && sRig.read(*gAgentAvatarp, sRig.start))
        {
            sWalker = build.shell;
            chooseClips(*gAgentAvatarp);
            sLeaving = worldView(F32(gViewerWindow->getWindowWidthRaw())/F32(llmax(1,gViewerWindow->getWindowHeightRaw())));
        }
    }
    sRig.lookup.clear();
    sActive = true;
    sPresented = false;
    sDestination = destination;
    sLast = sTravel = sStride = 0;
    // The fullscreen progress view owns focus and prevents agent key scans.
    gViewerWindow->setShowProgress(true, true);
}

void FSMatrixWorld::endTeleport()
{
    if (sActive && sPresented && gKeyboard)
    {
        // Discard pending key edges accumulated while the agent scanner was paused.
        gKeyboard->resetKeys();
        if (!gDisconnected && !LLApp::isExiting() && gAgent.getRegion())
        {
            // The agent missed these keys too: the run toggle, and letting go of a key held to run.
            if (sSteps.toggled)
            {
                if (gAgent.getAlwaysRun()) gAgent.clearAlwaysRun();
                else gAgent.setAlwaysRun();
            }
            if (gAgent.getTempRun() && !sSteps.sprinting) gAgent.clearTempRun();
        }
    }
    sBuild = WalkerBuild();
    sWalker.reset();
    sScene.reset();
    sFrozen.reset();
    sStandClip = sWalkClip = sRunClip = Clip();
    sSteps = Steps();
    sActive = sLanded = sWaiting = false;
}

bool FSMatrixWorld::worldLive()
{
    if (!enabled() || LLStartUp::getStartupState() < STATE_STARTED || !gAgent.getRegion() || !gAgent.getRegion()->isAlive() ||
        (sActive && sPresented))
        return false;
    const auto state = gAgent.getTeleportState();
    return state == LLAgent::TELEPORT_PENDING || state == LLAgent::TELEPORT_START || state == LLAgent::TELEPORT_REQUESTED;
}

bool FSMatrixWorld::holdScreen()
{
    if (!sActive || !enabled() || LLAppViewer::instance()->quitRequested() || !gAgent.getRegion() ||
        gAgent.getRegion()->getHandle() != sDestination)
        return false;
    if (!sPresented) return true;
    noteLanding();
    if (!sLanded) return false;
    // Long enough to be seen, and for the camera to settle behind the avatar. Then until the avatar is
    // dressed again, but never past the 5 seconds or for more than a second after a slower teleport.
    const F32 here = sArrival.getElapsedTimeF32(), trip = sHold.getElapsedTimeF32();
    if (here < .45f || trip < 2.f) return true;
    return (trip < 5.f || here < 1.f) && here < 3.f && isAgentAvatarValid() && !dressed(*gAgentAvatarp);
}

bool FSMatrixWorld::drawTunnel(S32 width, S32 height, F32 alpha)
{
    if (!enabled() || LLAppViewer::instance()->quitRequested() || height <= 0 || width <= 0)
        return false;
    if (!sActive)
    {
        // Leave the live scene visible behind status and cancel until the destination is known. It also stays
        // when that never comes: canceled, refused, or a place in the same region.
        const auto state = gAgent.getTeleportState();
        if (state == LLAgent::TELEPORT_PENDING || state == LLAgent::TELEPORT_START || state == LLAgent::TELEPORT_REQUESTED)
        {
            if (!sWaiting) sWait.reset();
            sWaiting = true;
            // Copy the avatar a little every frame, so the tunnel opens without a pause.
            if (isAgentAvatarValid() && gAgentAvatarp->isBuilt() && sWait.getElapsedTimeF32() > .1f)
            {
                gGL.flush();
                sBuild.work(*gAgentAvatarp, .003f, true);
            }
        }
        return sWaiting;
    }
    LLGLSUIDefault state;
    gGL.flush();
    const U32 w = U32(llmax(1,gViewerWindow->getWindowWidthRaw()));
    const U32 h = U32(llmax(1,gViewerWindow->getWindowHeightRaw()));
    if (!sPresented)
    {
        sTrip.reset();
        sHold.reset();
        sPresented = true;
        // The picture to fade from. The live scene behind jumps to the new region at any moment.
        if (!LLRenderTarget::getCurrentBoundTarget() && !gSnapshot)
        {
            sFrozen = std::make_unique<LLRenderTarget>();
            if (sFrozen->allocate(w,h,GL_RGBA) && sFrozen->isComplete())
            {
                sFrozen->bindTarget();
                glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
                glBlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
                sFrozen->flush();
            }
            else sFrozen.reset();
        }
    }
    noteLanding();
    const F32 t = sTrip.getElapsedTimeF32();
    const F32 dt = llclamp(t - sLast, 0.f, .1f);
    sLast = t;
    sLand = llclamp(sLand + (sLanded ? dt : -dt)/.7f, 0.f, 1.f);
    sSteps.read(t, !sLanded);
    const F32 x = sSteps.x, z = sSteps.z;
    const F32 aspect = F32(width) / F32(height);
    const F32 limit = llmin(.68f, aspect * .34f);
    // Damped input changes turn the whole body and track it with a trailing camera.
    const bool moving = x != 0.f || z != 0.f;
    const F32 response = 1.f-expf(-8.f*dt);
    sPace += ((moving ? 1.f : 0.f)-sPace)*response;
    sRun += ((moving && sSteps.running ? 1.f : 0.f)-sRun)*response;
    sSpeed += (z*(sSteps.running ? 4.2f : 1.9f)-sSpeed)*response;
    sYaw += (-x*(z < 0.f ? -.6f : .88f)-sYaw)*response;
    sSide = llclamp(sSide+x*dt*(sSteps.running ? .95f : .55f),-limit,limit);
    sTravel += sSpeed*dt;
    const F32 way = z < 0.f ? -1.f : 1.f;
    sStride += way*dt*lerp(6.4f,10.5f,sRun)*sPace;
    sWalkTime += way*dt;

    if (sScene && (sScene->getWidth()!=w || sScene->getHeight()!=h)) sScene.reset();
    if (!sScene)
    {
        sScene = std::make_unique<LLRenderTarget>();
        if (!sScene->allocate(w,h,GL_RGBA,true) || !sScene->isComplete())
        {
            sScene.reset();
            endTeleport();
            return false;
        }
    }
    // From the world camera to the one behind the avatar, and to the world camera of the new region.
    const F32 around = sLeaving.ok ? acosf(llclamp((LLVector3::z_axis*sLeaving.turn)*LLVector3(-1.f,0.f,0.f),-1.f,1.f))/F_PI : 0.f;
    View view = mixView(sLeaving, tunnelView(aspect,t), smooth((t-.2f)/(1.f+.8f*around)));
    const View world = sLand > 0.f ? worldView(aspect) : View();
    if (world.ok) view = mixView(view, world, smooth(sLand));
    const LLVector3 axes[] = {LLVector3::x_axis*view.turn, LLVector3::y_axis*view.turn, LLVector3::z_axis*view.turn};
    LLVector4 rows[3];
    const F32 scale = 1.f/sRig.height;
    for (S32 i = 0; i < 3; ++i)
        rows[i].set(axes[i].mV[0]*scale, axes[i].mV[1]*scale, axes[i].mV[2]*scale, view.at.mV[i]-(sRig.center*axes[i])*scale);
    LLVector3 shade(sSide, -.74f, 1.f);
    if (sWalker)
    {
        // The shadow goes with the feet. It is only right on the floor of the tunnel.
        LLVector3 feet;
        for (S32 i = 0; i < 3; ++i) feet.mV[i] = rows[i].mV[2]*sRig.foot + rows[i].mV[3];
        const F32 depth = llmax(.1f,-feet.mV[2]);
        shade.set(feet.mV[0]*view.focal/depth + view.shiftX*aspect, feet.mV[1]*view.focal/depth + view.shiftY,
                  smooth((t-.2f)/1.2f)*(world.ok ? 1.f-smooth(sLand) : 1.f));
    }
    {
        LLGLDisable scissor(GL_SCISSOR_TEST);
        LLGLDisable blend(GL_BLEND);
        LLGLDisable cull(GL_CULL_FACE);
        sScene->bindTarget();
        gGL.setColorMask(true,true);
        {
            LLGLDepthTest depth(GL_TRUE,GL_TRUE);
            sScene->clear(GL_DEPTH_BUFFER_BIT);
        }
        sShader.bind();
        uniformState(t,0,sWalker ? 1.f : 0.f,1.f);
        // The stand-in figure takes smaller steps as it slows down.
        sShader.uniform4f(walkUniform,aspect,sSide,sTravel,asinf(llclamp(sinf(sStride)*sPace,-1.f,1.f)));
        static const LLStaticHashedString shadow("shadow_at");
        sShader.uniform3fv(shadow,1,shade.mV);
        // The tunnel fills clip space. UI scale and origin must not move it.
        quad(LLVector3::zero,LLVector3::x_axis,LLVector3::y_axis);
        if (sWalker)
        {
            static const LLStaticHashedString camera("walk_view"), lens("walk_lens"), material("material"), cut("cutoff");
            static LLCachedControl<S32> theme(gSavedSettings,"FSMatrixWorldTheme",0);
            LLGLDepthTest depth(GL_TRUE,GL_TRUE);
            sWalkShader.bind();
            Pose pose;
            currentPose(pose,t);
            sRig.upload(pose,sYaw*(1.f-smooth(sLand)));
            sWalkShader.uniform4fv(camera,3,rows[0].mV);
            sWalkShader.uniform4f(lens,view.focal/aspect,view.focal,view.shiftX,view.shiftY);
            sWalkShader.uniform1i(styleUniform,llclamp(theme(),0,6));
            sWalkShader.uniform4f(walkUniform,t,sPace,FSReverseZ::active() ? -1.f : 1.f,sYaw);
            for (auto& part : sWalker->parts)
            {
                if (!part.upload()) continue;
                if (!part.texture || !gGL.getTexUnit(0)->bind(part.texture.get()))
                    gGL.getTexUnit(0)->bind(LLViewerFetchedTexture::sWhiteImagep);
                sWalkShader.uniform4fv(material,1,part.tint.mV);
                sWalkShader.uniform1f(cut,part.cutoff);
                part.buffer->setBuffer();
                part.buffer->drawRange(LLRender::TRIANGLES,0,part.buffer->getNumVerts()-1,part.buffer->getNumIndices(),0);
            }
            gGL.getTexUnit(0)->unbind(LLTexUnit::TT_TEXTURE);
        }
        sScene->flush();
        gGL.setColorMask(true,false);
    }
    gUIProgram.bind();
    const F32 fade = smooth(t/.65f);
    if (fade >= 1.f || alpha < 1.f) sFrozen.reset();
    if (sFrozen)
    {
        LLGLDisable blend(GL_BLEND);
        gGL.color4f(1,1,1,1);
        gGL.getTexUnit(0)->bind(sFrozen.get());
        gl_rect_2d_simple_tex(width,height);
        gGL.flush();
    }
    gGL.color4f(1,1,1,fade*smooth(alpha));
    gGL.getTexUnit(0)->bind(sScene.get());
    gl_rect_2d_simple_tex(width,height);
    gGL.flush();
    gGL.getTexUnit(0)->unbind(LLTexUnit::TT_TEXTURE);
    gGL.color4f(1,1,1,1);
    return true;
}

void FSMatrixWorld::drawStatus(S32 width, S32 height, const std::string& status, F32 percent, F32 alpha)
{
    const F32 t = sActive ? sTrip.getElapsedTimeF32() : 0.f;
    auto text = [&](const LLFontGL* font, const std::string& words, S32 y, F32 opacity)
    {
        font->renderUTF8(words, 0, width/2, y, LLColor4(1.f,1.f,1.f,opacity), LLFontGL::HCENTER, LLFontGL::VCENTER,
                         LLFontGL::NORMAL, LLFontGL::DROP_SHADOW_SOFT);
    };
    const F32 appear = sActive ? 1.f : smooth(sWait.getElapsedTimeF32()/.3f);
    text(LLFontGL::getFontSansSerif(), status + llformat("   %.0f%%", percent), height-32, smooth(alpha)*appear);
    // Only once there is somebody to steer
    const F32 hint = sActive ? smooth(t-.7f)*(1.f-smooth(sLand)) : 0.f;
    if (hint > 0.f)
        text(LLFontGL::getFontSansSerifSmall(), LLTrans::getString("FSMatrixWalk"), 24, smooth(alpha)*hint);
}

void FSMatrixWorld::depart(LLVOAvatar& av)
{
    if (!enabled() || av.isSelf() || gAgent.getTeleportState() != LLAgent::TELEPORT_NONE ||
        !RlvActions::canShowNearbyAgents() || !eligible(av))
        return;
    for (auto& ghost : sGhosts)
        if (ghost.id == av.getID() && !ghost.arriving)
            return;
    addGhost(av, false);
}

void FSMatrixWorld::remember(LLVOAvatar& av)
{
    if (!enabled() || sActive || !av.isFullyLoaded() || !eligible(av) ||
        gAgent.getTeleportState() != LLAgent::TELEPORT_NONE) return;
    if (previous(av.getID(), 1.f)) return;
    capture(av);
}

void FSMatrixWorld::release()
{
    dropJobs();
    sHistory.clear();
    sScene.reset();
    sFrozen.reset();
    sWalker.reset();
    sBuild = WalkerBuild();
    sGhosts.clear();
    sLoading.clear();
}

void FSMatrixWorld::radarLeave(const LLUUID& id)
{
    if (enabled())
    {
        if (auto* av = dynamic_cast<LLVOAvatar*>(gObjectList.findObject(id)))
        {
            depart(*av);
        }
    }
}

bool FSMatrixWorld::prepareAvatars()
{
    sLoading.clear();
    static LLCachedControl<bool> friendsOnly(gSavedSettings, "RenderAvatarFriendsOnly", false);
    static bool wasFriendsOnly = friendsOnly();
    const bool switched = wasFriendsOnly != friendsOnly();
    wasFriendsOnly = friendsOnly();
    if (!enabled())
    {
        if (!sHistory.empty() || !sGhosts.empty() || !sJobs.empty() || sWalker || sBuild.shell) release();
        return false;
    }
    workJobs();
    if (sActive || gAgent.getTeleportState() != LLAgent::TELEPORT_NONE)
    {
        sGhosts.clear();
        return false;
    }
    const F32 now = sClock.getElapsedTimeF32();
    while (!sHistory.empty() && now - sHistory.back().when > 60.f) sHistory.pop_back();
    // Limit expensive re-skinning while the region streams in.
    std::erase_if(sGhosts, [now](const Echo& e) { return now - e.birth >= lifetime; });
    for (auto& e : sGhosts)
    {
        // The simple figure stands in until the shell is there, and breaks up itself when that takes too long.
        if (!e.shell || e.shell->state == Shell::READY) continue;
        if (e.shell->state == Shell::FAILED || now - e.asked > 1.f) e.shell.reset();
        else e.birth = now;
    }
    if (!RlvActions::canShowNearbyAgents())
        sGhosts.clear();
    else if (switched)
        friendsOnlyChanged(friendsOnly());
    // An arriving ghost stays on its avatar, and goes when the avatar does.
    std::erase_if(sGhosts, [](Echo& e)
    {
        if (!e.arriving) return false;
        auto* av = dynamic_cast<LLVOAvatar*>(gObjectList.findObject(e.id));
        if (!av || av->isDead() || !av->isVisible()) return true;
        e.origin = gAgent.getPosGlobalFromAgent(av->getRenderPosition());
        return false;
    });
    for (LLCharacter* character : LLCharacter::sInstances)
    {
        auto* av = static_cast<LLVOAvatar*>(character);
        if (!av->isFullyLoaded() && !(av->isSelf() && gAgentCamera.cameraMouselook()) && eligible(*av))
        {
            Echo echo = snapshot(*av);
            echo.shell = previous(echo.id);
            if (!echo.shell && now >= sNextAttempt && av->isBuilt() && av->getAttachmentCount() > 0)
            {
                sNextAttempt = now + .25f;
                // Not over and over for a crowd that is loading: only a few shells are kept.
                echo.shell = capture(*av, 5.f);
            }
            sLoading.push_back(std::move(echo));
        }
    }
    return !sGhosts.empty() || !sLoading.empty();
}

void FSMatrixWorld::drawAvatars()
{
    LLViewerCamera* camera = LLViewerCamera::getInstance();
    const LLVector3 right = -camera->getLeftAxis(), up = camera->getUpAxis();
    const F32 now = sClock.getElapsedTimeF32();
    gGL.flush();
    sShader.bind();
    auto draw = [&](const Echo& echo, bool ghost)
    {
        LLVector3 pos = gAgent.getPosAgentFromGlobal(echo.origin);
        if (echo.arriving)
        {
            // The avatar is drawn too: a little towards the camera, so the two surfaces don't flicker
            LLVector3 toCamera = camera->getOrigin() - pos;
            toCamera.normalize();
            pos += toCamera * .03f;
        }
        if (!camera->sphereInFrustum(pos, 3.f))
            return;
        if (echo.shell && echo.shell->state == Shell::READY)
        {
            drawShell(*echo.shell, pos, fmodf(now, 1024.f), ghost ? 2.f : 1.f,
                      ghost ? (now-echo.birth)/lifetime : 0.f, 1.f, 1.f);
            return;
        }
        F32 pose[30];
        F32 radius = 1.25f;
        for (U32 i = 0; i < std::size(echo.bones); ++i)
        {
            pose[2*i] = echo.bones[i] * right;
            pose[2*i+1] = echo.bones[i] * up;
            radius = llmax(radius, echo.bones[i].length() + .35f);
        }
        F32 age = ghost ? (now - echo.birth)/lifetime : 0.f;
        radius += age * .85f;
        uniformState(fmodf(now, 1024.f), ghost ? 2.f : 1.f, age, 1);
        sShader.uniform4f(walkUniform, radius, 0, 0, 0);
        sShader.uniform2fv(poseUniform, 15, pose);
        quad(pos, right*radius, up*radius);
    };
    for (const auto& e : sLoading) draw(e, false);
    for (const auto& e : sGhosts) draw(e, true);
    gUIProgram.bind();
}
