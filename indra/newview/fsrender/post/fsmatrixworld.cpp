// SPDX-License-Identifier: LGPL-2.1-only
// Local teleport stage and short-lived, depth-tested avatar echoes.
#include "llviewerprecompiledheaders.h"
#include "fsmatrixworld.h"
#include "llagent.h"
#include "llagentcamera.h"
#include "llappviewer.h"
#include "llframetimer.h"
#include "llgl.h"
#include "llglslshader.h"
#include "llrender.h"
#include "lljoint.h"
#include "llkeyboard.h"
#include "llviewercontrol.h"
#include "llviewercamera.h"
#include "llviewerobjectlist.h"
#include "llviewerregion.h"
#include "llviewerwindow.h"
#include "llvoavatar.h"
#include "llvoavatarself.h"
#include "llavatarjointmesh.h"
#include "llpolymesh.h"
#include "llmodel.h"
#include "llfetchedgltfmaterial.h"
#include "llviewertexture.h"
#include "llrender2dutils.h"
#include "llskinningutil.h"
#include "llviewerjointattachment.h"
#include "llvovolume.h"
#include "llvertexbuffer.h"
#include "llrendertarget.h"
#include "fsreversez.h"
#include "rlvactions.h"

namespace
{
LLGLSLShader sShader, sSurface, sWalkShader;
const LLStaticHashedString stageUniform("stage"), styleUniform("style_id"), walkUniform("walk"), poseUniform("pose");
bool sReady = false;
bool sActive = false;
bool sPresented = false;
LLFrameTimer sTrip, sClock;
U64 sDestination = 0;
F32 sLast = 0, sSide = 0, sTravel = 0, sStride = 0;
constexpr F32 lifetime = 2.4f;
// Detached locomotion rig. Copy joint frames once, including shape and attachment
// offsets. Never start a motion on the agent or change its simulator controls.
struct WalkRig
{
    enum Bone { Pelvis, Torso, Chest, Neck, Head, ShoulderL, ElbowL, WristL, ShoulderR, ElbowR, WristR,
                HipL, KneeL, AnkleL, HipR, KneeR, AnkleR, Count };
    struct BoneFrame
    {
        LLVector3 pivot, rest;
        LLQuaternion inverse;
    };
    BoneFrame frames[Count];
    std::unordered_map<LLJoint*, S32> lookup;
    static constexpr S32 parents[] = {-1, Pelvis, Torso, Chest, Neck, Chest, ShoulderL, ElbowL,
                                      Chest, ShoulderR, ElbowR, Pelvis, HipL, KneeL, Pelvis, HipR, KneeR};

    bool init(LLVOAvatar& av)
    {
        static const char* names[] = {"mPelvis","mTorso","mChest","mNeck","mHead",
            "mShoulderLeft","mElbowLeft","mWristLeft","mShoulderRight","mElbowRight","mWristRight",
            "mHipLeft","mKneeLeft","mAnkleLeft","mHipRight","mKneeRight","mAnkleRight"};
        lookup.clear();
        for (S32 i = 0; i < Count; ++i)
        {
            LLJoint* joint = av.getJoint(names[i]);
            if (!joint) return false;
            lookup[joint] = i;
            auto& b = frames[i];
            b.pivot = joint->getWorldPosition();
            b.inverse = ~joint->getWorldRotation();
            b.rest.clear();
            if (i)
            {
                const auto& parent = frames[parents[i]];
                b.rest = parent.rest + (b.pivot-parent.pivot)*parent.inverse;
            }
            if (!b.rest.isFinite()) return false;
        }
        return frames[Head].rest.mV[2] - frames[AnkleL].rest.mV[2] > .1f;
    }

    S32 bone(LLJoint* joint) const
    {
        while (joint)
        {
            auto it = lookup.find(joint);
            if (it != lookup.end()) return it->second;
            joint = joint->getParent();
        }
        return Pelvis;
    }

    LLVector3 rest(const LLVector3& world, S32 i) const
    {
        return (world-frames[i].pivot)*frames[i].inverse + frames[i].rest;
    }

    void animate(F32 phase, F32 pace, F32 yaw, F32 time)
    {
        LLQuaternion rot[Count];
        LLVector3 pos[Count];
        const F32 swing = sinf(phase)*pace;
        const F32 height = frames[Head].rest.mV[2]-frames[AnkleL].rest.mV[2];
        rot[Pelvis] = LLQuaternion(yaw+.045f*swing, LLVector3::z_axis);
        rot[Torso] = LLQuaternion(-.095f*swing, LLVector3::z_axis);
        rot[Chest] = LLQuaternion(.012f*sinf(time*2.2f), LLVector3::y_axis);
        rot[Neck] = LLQuaternion(.05f*swing, LLVector3::z_axis);
        for (S32 side : {0,1})
        {
            const F32 sign = side ? -1.f : 1.f;
            const S32 leg = side ? HipR : HipL, arm = side ? ShoulderR : ShoulderL;
            const F32 knee = .06f + pace*.68f*llmax(0.f,sign*cosf(phase));
            const F32 thigh = -.44f*sign*swing-.46f*knee;
            rot[leg] = LLQuaternion(thigh, LLVector3::y_axis);
            rot[leg+1] = LLQuaternion(knee, LLVector3::y_axis);
            rot[leg+2] = LLQuaternion(-thigh-knee, LLVector3::y_axis);
            rot[arm] = LLQuaternion(-sign*1.36f, LLVector3::x_axis) *
                       LLQuaternion(.32f*sign*swing+.10f, LLVector3::y_axis);
            rot[arm+1] = LLQuaternion(-sign*(.22f+.14f*pace), LLVector3::z_axis);
        }
        pos[Pelvis].set(0.f, height*.018f*swing, 0.f);
        for (S32 i = 1; i < Count; ++i)
        {
            const S32 p = parents[i];
            pos[i] = pos[p]+(frames[i].rest-frames[p].rest)*rot[p];
            rot[i] = rot[i]*rot[p];
        }
        // Anchor the lower foot. Both ankles use the wearer's own leg lengths.
        const F32 rise = llmin(frames[AnkleL].rest.mV[2],frames[AnkleR].rest.mV[2]) -
                         llmin(pos[AnkleL].mV[2],pos[AnkleR].mV[2]);
        LLVector4 rows[Count*3];
        for (S32 i = 0; i < Count; ++i)
        {
            const auto x = LLVector3::x_axis*rot[i], y = LLVector3::y_axis*rot[i], z = LLVector3::z_axis*rot[i];
            LLVector3 offset = pos[i]-frames[i].rest*rot[i];
            offset.mV[2] += rise;
            for (S32 j = 0; j < 3; ++j)
                rows[i*3+j].set(x.mV[j],y.mV[j],z.mV[j],offset.mV[j]);
        }
        static const LLStaticHashedString joints("walk_joints");
        sWalkShader.uniform4fv(joints, Count*3, rows[0].mV);
    }
};
WalkRig sRig;
F32 sYaw = 0.f, sPace = 0.f, sSpeed = 0.f;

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

struct Shell
{
    bool walker = false;
    std::vector<Surface> parts;
    U32 vertexCount = 0, indexCount = 0;
    F32 low = 0.f, high = 0.f;
    LLVector3 right;

    template<class Position, class Index>
    void append(U32 count, U32 indices, Position position, Index index)
    {
        if (!count || count > 65535 || indices < 3 || indices % 3 ||
            count > 360000 - vertexCount || indices > 1500000 - indexCount)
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
            auto* lod = dynamic_cast<LLAvatarJoint*>(av.getRootJoint()->findJoint(desc->mName));
            if (!lod) continue;
            for (auto* piece : lod->mMeshParts)
            {
                auto* mesh = piece->getMesh();
                if (!piece->getValid() || !mesh || !mesh->getCoords()) continue;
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
                const auto world = piece->getWorldMatrix();
                const auto before = vertexCount;
                const S32 rigid = walker ? sRig.bone(piece) : 0;
                append(mesh->getNumVertices(), U32(mesh->getNumFaces())*3,
                    [&](U32 i) -> LLVector3
                    {
                        LLVector3 p(mesh->getCoords()[i]);
                        if (matrices.empty())
                        {
                            if (!walker) return p * world - origin;
                            parts.back().weights[i].set(F32(rigid)+.5f,0,0,0);
                            return sRig.rest(p * world, rigid);
                        }
                        F32 w = llclamp(mesh->getWeights()[i], 0.f, F32(matrices.size()-1));
                        size_t j = size_t(w);
                        auto a = p * matrices[j];
                        auto b = p * matrices[llmin(j+1, matrices.size()-1)];
                        F32 fraction = w-F32(j);
                        if (!walker) return a + (b-a)*fraction - origin;
                        S32 first = bones[j], next = bones[llmin(j+1,bones.size()-1)];
                        parts.back().weights[i].set(F32(first)+.5f*(1.f-fraction), F32(next)+.5f*fraction, 0, 0);
                        return sRig.rest(a,first)*(1.f-fraction)+sRig.rest(b,next)*fraction;
                    },
                    [&](U32 i) { return U32(mesh->getFaces()[i/3][i%3]); });
                if (walker && vertexCount != before)
                {
                    auto& part = parts.back();
                    part.texture = av.getBakedTexture(U8(desc->mBakedID));
                    if (mesh->getTexCoords()) std::copy_n(mesh->getTexCoords(), part.uv.size(), part.uv.begin());
                }
                break;
            }
        }
    }

    void attachment(LLVOAvatar& av, LLVOVolume& obj, const LLVector3& origin, S32 rigid)
    {
        auto* volume = obj.getVolume();
        if (!volume || obj.isDead() || obj.isHUDAttachment() || obj.isAnimatedObject()) return;
        const auto* skin = obj.getSkinInfo();
        std::vector<LLMatrix4a> palette;
        std::vector<S32> bones;
        if (skin)
        {
            const U32 n = LLSkinningUtil::getMeshJointCount(skin);
            if (!n || skin->mInvBindMatrix.size() < n) return;
            palette.resize(n);
            LLSkinningUtil::initSkinningMatrixPalette(palette.data(), S32(n), skin, &av);
            if (walker)
                for (U32 j = 0; j < n; ++j)
                    bones.push_back(sRig.bone(av.getJoint(skin->mJointNums[j])));
        }
        const auto rotation = obj.getRenderRotation();
        const auto translation = obj.getRenderPosition() - origin;
        for (S32 f = 0; f < volume->getNumVolumeFaces() && f < obj.getNumTEs(); ++f)
        {
            const auto* te = obj.getTE(U8(f));
            if (!te || te->getColor().mV[3] <= .01f || te->getID() == IMG_INVISIBLE) continue;
            const auto& face = volume->getVolumeFace(f);
            if (!face.mPositions || !face.mIndices || (skin && !face.mWeights)) continue;
            if (walker && !face.mTexCoords) continue;
            const U32 before = vertexCount;
            append(U32(face.mNumVertices), U32(face.mNumIndices),
                [&](U32 i) -> LLVector3
                {
                    if (!skin)
                    {
                        LLVector3 p(face.mPositions[i]);
                        p.scaleVec(obj.getScale());
                        if (!walker) return p * rotation + translation;
                        parts.back().weights[i].set(F32(rigid)+.5f,0,0,0);
                        return sRig.rest(p * rotation + obj.getRenderPosition(), rigid);
                    }
                    if (walker)
                    {
                        LLVector4a bound;
                        skin->mBindShapeMatrix.affineTransform(face.mPositions[i], bound);
                        const F32* src = face.mWeights[i].getF32ptr();
                        LLVector3 neutral;
                        F32 packed[4] = {}, total = 0.f;
                        for (U32 k = 0; k < 4; ++k)
                        {
                            if (!(src[k] >= 0.f && src[k] < F32(palette.size()))) continue;
                            U32 j = U32(src[k]);
                            F32 amount = src[k]-F32(j);
                            if (amount <= 0.f) continue;
                            LLVector4a posed;
                            palette[j].affineTransform(bound, posed);
                            neutral += sRig.rest(LLVector3(posed),bones[j])*amount;
                            packed[k] = F32(bones[j])+.5f*amount;
                            total += amount;
                        }
                        parts.back().weights[i].set(packed[0],packed[1],packed[2],packed[3]);
                        return neutral / llmax(total,.00001f);
                    }
                    LLMatrix4a transform;
                    FSSkinningUtil::getPerVertexSkinMatrixSSE(face.mWeights[i], palette.data(),
                                                             false, transform, U32(palette.size()));
                    LLVector4a bound, posed;
                    skin->mBindShapeMatrix.affineTransform(face.mPositions[i], bound);
                    transform.affineTransform(bound, posed);
                    return LLVector3(posed) - origin;
                }, [&](U32 i) { return U32(face.mIndices[i]); });
            if (walker && before != vertexCount) parts.back().material(obj,U8(f),*te,face.mTexCoords);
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

ShellPtr capture(LLVOAvatar& av, bool walker = false)
{
    auto shell = std::make_shared<Shell>();
    shell->walker = walker;
    const auto center = av.getRenderPosition();
    shell->right = -LLVector3::y_axis * av.getRenderRotation();
    shell->right.mV[2] = 0;
    if (shell->right.normalize() < .01f) shell->right = -LLVector3::y_axis;
    if (av.isBuilt() && av.getRootJoint())
    {
        shell->classic(av, center);
        // Bodies and clothes get priority over rigid accessories.
        for (bool rigged : {true, false})
        {
            auto collect = [&](LLViewerObject* object, S32 rigid)
            {
                auto* volume = dynamic_cast<LLVOVolume*>(object);
                if (volume && volume->isRiggedMesh() == rigged)
                    shell->attachment(av, *volume, center, rigid);
            };
            for (const auto& point : av.mAttachmentPoints)
            {
                if (!point.second || point.second->getIsHUDAttachment()) continue;
                for (const auto& root : point.second->mAttachedObjects)
                {
                    if (!root || root->isDead() || root->isHUDAttachment()) continue;
                    const S32 rigid = walker ? sRig.bone(point.second) : 0;
                    collect(root.get(), rigid);
                    for (const auto& child : root->getChildren()) collect(child.get(), rigid);
                }
            }
        }
    }
    if (walker) return shell->indexCount ? shell : ShellPtr{};
    auto prior = previous(av.getID());
    if (!shell->indexCount || shell->high-shell->low < .25f ||
        (prior && !av.isFullyLoaded() && prior->vertexCount > shell->vertexCount))
        return prior;
    std::erase_if(sHistory, [&](const History& h) { return h.id == av.getID(); });
    sHistory.push_front({av.getID(), sClock.getElapsedTimeF32(), shell});
    while (sHistory.size() > 8) sHistory.pop_back();
    return shell;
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
    LLVector3 bones[15];
    ShellPtr shell;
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

bool eligible(LLVOAvatar& av)
{
    return !av.mIsDummy && !av.isDead() && !av.isUIAvatar() && !av.isControlAvatar() &&
           av.isVisible() && !av.isInMuteList() && !av.isVisuallyMuted() && !av.isTooComplex() && !av.isTooSlow();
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
    echo.birth = sClock.getElapsedTimeF32();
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
    endTeleport();
    sGhosts.clear();
    if (!enabled() || !gAgent.getRegion() || gAgent.getRegion()->getHandle() == destination)
        return;
    if (isAgentAvatarValid() && gAgentAvatarp->isBuilt() && sRig.init(*gAgentAvatarp))
        sWalker = capture(*gAgentAvatarp, true);
    sRig.lookup.clear();
    sYaw = sPace = sSpeed = 0.f;
    sActive = true;
    sPresented = false;
    sDestination = destination;
    sLast = sSide = sTravel = sStride = 0;
    // The fullscreen progress view owns focus and prevents agent key scans.
    gViewerWindow->setShowProgress(true, true);
}

void FSMatrixWorld::endTeleport()
{
    if (sActive && sPresented && gKeyboard)
    {
        // Discard pending key edges accumulated while the agent scanner was paused.
        gKeyboard->resetKeys();
    }
    sWalker.reset();
    sScene.reset();
    sActive = false;
}

bool FSMatrixWorld::holdScreen()
{
    return sActive && enabled() && !LLAppViewer::instance()->quitRequested() &&
           gAgent.getRegion() && gAgent.getRegion()->getHandle() == sDestination &&
           (!sPresented || sTrip.getElapsedTimeF32() < 5.f);
}

bool FSMatrixWorld::drawTunnel(S32 width, S32 height, F32 alpha)
{
    if (!enabled() || LLAppViewer::instance()->quitRequested() || height <= 0 || width <= 0)
        return false;
    if (!sActive)
    {
        // Leave the live scene visible behind status and cancel until the destination is known.
        auto state = gAgent.getTeleportState();
        return state == LLAgent::TELEPORT_PENDING || state == LLAgent::TELEPORT_START ||
               state == LLAgent::TELEPORT_REQUESTED;
    }
    if (!sPresented)
    {
        sTrip.reset();
        sPresented = true;
    }
    const F32 t = sTrip.getElapsedTimeF32();
    const F32 dt = llclamp(t - sLast, 0.f, .1f);
    sLast = t;
    auto down = [](KEY a, KEY b)
    {
        return gKeyboard && (gKeyboard->getKeyDown(a) || gKeyboard->getKeyDown(b)) ? 1.f : 0.f;
    };
    const F32 x = down('D', KEY_RIGHT) - down('A', KEY_LEFT);
    const F32 z = down('W', KEY_UP) - down('S', KEY_DOWN);
    const F32 aspect = F32(width) / F32(height);
    const F32 limit = llmin(.68f, aspect * .34f);
    // Damped input changes turn the whole body and track it with a trailing camera.
    const F32 response = 1.f-expf(-10.f*dt);
    const F32 forward = z == 0.f && x == 0.f ? .48f : z;
    sPace += (llmin(1.f, sqrtf(x*x+forward*forward))-sPace)*response;
    sSpeed += (forward-sSpeed)*response;
    sYaw += (-x*.88f-sYaw)*response;
    sSide = llclamp(sSide+x*dt*.55f,-limit,limit);
    sTravel += sSpeed*dt*2.7f;
    sStride += (sSpeed < 0 ? -1.f : 1.f)*dt*6.4f*sPace;

    LLGLSUIDefault state;
    gGL.flush();
    const U32 w = U32(llmax(1,gViewerWindow->getWindowWidthRaw()));
    const U32 h = U32(llmax(1,gViewerWindow->getWindowHeightRaw()));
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
        sShader.uniform4f(walkUniform,aspect,sSide,sTravel,sStride);
        // The tunnel fills clip space. UI scale and origin must not move it.
        quad(LLVector3::zero,LLVector3::x_axis,LLVector3::y_axis);
        if (sWalker)
        {
            static const LLStaticHashedString framing("framing"), material("material"), cut("cutoff");
            static LLCachedControl<S32> theme(gSavedSettings,"FSMatrixWorldTheme",0);
            LLGLDepthTest depth(GL_TRUE,GL_TRUE);
            sWalkShader.bind();
            sRig.animate(sStride,sPace,sYaw,t);
            auto foot = llmin(sRig.frames[WalkRig::AnkleL].rest.mV[2],sRig.frames[WalkRig::AnkleR].rest.mV[2]);
            F32 heightScale = sRig.frames[WalkRig::Head].rest.mV[2]-foot;
            sWalkShader.uniform4f(framing,aspect,sSide,foot,heightScale);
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
    const F32 fade = llclamp(t/.65f,0.f,1.f);
    const F32 opacity = llclamp(alpha,0.f,1.f);
    gGL.color4f(1,1,1,fade*fade*(3.f-2.f*fade)*opacity*opacity*(3.f-2.f*opacity));
    gGL.getTexUnit(0)->bind(sScene.get());
    gl_rect_2d_simple_tex(width,height);
    gGL.flush();
    gGL.getTexUnit(0)->unbind(LLTexUnit::TT_TEXTURE);
    gGL.color4f(1,1,1,1);
    return true;
}

void FSMatrixWorld::depart(LLVOAvatar& av)
{
    if (!enabled() || av.isSelf() || gAgent.getTeleportState() != LLAgent::TELEPORT_NONE ||
        !RlvActions::canShowNearbyAgents() || !eligible(av))
        return;
    for (auto& ghost : sGhosts)
        if (ghost.id == av.getID())
            return;
    if (sGhosts.size() >= 64)
        sGhosts.erase(sGhosts.begin());
    Echo echo = snapshot(av);
    echo.shell = previous(av.getID(), 1.f);
    if (!echo.shell) echo.shell = capture(av);
    // Limit simultaneous high-detail shells during a mass departure.
    if (sGhosts.size() >= 8) sGhosts[sGhosts.size()-8].shell.reset();
    sGhosts.push_back(std::move(echo));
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
    sHistory.clear();
    sScene.reset();
    sWalker.reset();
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
    if (!enabled())
    {
        if (!sHistory.empty() || !sGhosts.empty() || sWalker) release();
        return false;
    }
    if (sActive || gAgent.getTeleportState() != LLAgent::TELEPORT_NONE)
    {
        sGhosts.clear();
        return false;
    }
    const F32 now = sClock.getElapsedTimeF32();
    while (!sHistory.empty() && now - sHistory.back().when > 60.f) sHistory.pop_back();
    // Limit expensive re-skinning while the region streams in.
    std::erase_if(sGhosts, [now](const Echo& e) { return now - e.birth >= lifetime; });
    if (!RlvActions::canShowNearbyAgents())
        sGhosts.clear();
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
                echo.shell = capture(*av);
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
        const LLVector3 pos = gAgent.getPosAgentFromGlobal(echo.origin);
        if (!camera->sphereInFrustum(pos, 3.f))
            return;
        if (echo.shell)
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
