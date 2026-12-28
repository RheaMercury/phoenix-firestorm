/**
 * @file fsgpudrivenalpha.cpp
 * @brief GPU-driven draws for the forward alpha pass (the GPU-driven alpha pass)
 *
 * $LicenseInfo:firstyear=2026&license=viewerlgpl$
 * Phoenix Firestorm Viewer Source Code
 * Copyright (C) 2026, The Phoenix Firestorm Project, Inc.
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

// The forward alpha pass (LLDrawPoolAlpha::renderAlpha) draws the alpha groups back to front, and within a
// group its draws in their sorted order, one at a time: per draw a program switch (it goes back and forth
// between the legacy alpha, fullbright alpha, material and rigged programs), the specular colour,
// environment intensity and brightness uniforms, up to 16 texture binds (or one and a texture matrix), the
// model matrix, a joint palette range for rigged ones, the blend function, a vertex buffer bind and a
// glDrawRangeElements: about 11 GL calls a draw, 500 to 2000 draws a frame in a crowd.
//
// With GPU-driven drawing on, runs of consecutive draws that share their program and plain source-over blending,
// across groups too, are drawn as one glMultiDrawElementsIndirect each, out of a vertex arena (fsgddarena.h),
// in the stock place in the loop. A multi-draw keeps the order of its commands and of their primitives, and
// nothing else is drawn in between, so the blending is exactly the stock blending. Every command has a record
// (an instanced attribute its base instance selects): its matrices (a storage buffer of the matrices the stock
// path would have computed, computed the same way), its texture matrix, and its textures and material:
// - the legacy alpha and fullbright alpha draws (gDeferredAlphaProgram, gDeferredFullbrightAlphaMaskAlphaProgram)
//   as in the GPU-driven legacy passes (fsgpudrivenlegacy.cpp): a header with the pass's minimum alpha and the texture
//   count, then the bindless handle of every texture LLDrawPoolAlpha::TexSetup binds, in unit order, which the
//   vertex shader (alphaV.glsl, fullbrightV.glsl built with FS_GDD_LEGACY) picks by the vertex's texture index
//   as diffuseLookup picks a unit;
// - the legacy material draws in blend mode (gDeferredMaterialProgram[mask | DIFFUSE_ALPHA_MODE_BLEND]) as in
//   the GPU-driven legacy material passes (fsgpudrivenmaterials.cpp): the specular colour, environment intensity and
//   brightness the stock loop sets, and the handles of the diffuse, normal and specular maps
//   (materialV.glsl / materialF.glsl built with FS_GDD_MATERIAL).
// Rigged draws (with the palette buffer, fsskinpalettebuffer.h) come from a second arena that also holds the
// joint weights; the record's w names where the draw's palette starts in this frame's palette buffer, bound
// whole as a storage buffer, as in the opaque rigged multi-draws.
//
// Everything else is the stock code: the programs are the stock programs with only the per draw inputs
// replaced, bound the way the stock loop binds its programs (the caller's bind: bindDeferredShaderFast, the
// pass uniforms once), prepared as it prepares them (prepare_alpha_shader: gamma, water plane, minimum alpha,
// fog), and gGL.syncMatrices runs before every multi-draw as before every stock draw: it sets the light
// uniforms the forward lighting reads and the projection the skinned branches read. Per draw the stock loop
// still applies the model matrix (the group's glow pass draws with the last one), keeps the lighting state it
// tracks, and collects the glow draws, which are drawn after the group as before.
//
// Drawn the stock way, in place: PBR (glTF) draws; custom blend functions;
// a texture missing or without a handle, a texture list on a material draw, a normal or specular map the
// program samples but the draw doesn't have; material draws not in blend mode; empty draws, 32 bit indices,
// buffers mapped or lacking an attribute the program reads, arena full or the copy budget used up; and rigged
// runs shorter than FS_GDD_ALPHA_MIN_RUN, which would cost more than they save. The whole pass is stock for HUDs,
// impostors, reflection probes, the depth of field pass, the WBOIT residual phase, the plain WBOIT pass's depth
// phase, the WBOIT accumulation without FSRenderAlphaVBOIT (or with GPU-driven drawing off), and
// FSRenderAlphaPlainCorePrepass's depth pass (LLDrawPoolAlpha::renderAlpha decides, EFSGDDAlphaPass).
//
// The passes taken besides the plain sorted one, the same way (the draws in their sorted order, a run of one
// program and plain source-over blending, nothing drawn in between):
// - the VBOIT splat and accumulation (GPU-driven drawing), with the pass's blend function (the
//   accumulation's ONE, ONE, which the stock loop sets for every draw) and, in the splat, the copies of the
//   splat programs; in the hybrid OIT's fringe the rigged draws too, with the rigged copies of both;
// - the hybrid OIT's passes (FSRenderAlphaHybridOIT): the core prepass (depth only), the core, the fringe (its
//   splat and accumulation, or drawn sorted without the WBOIT targets) and the depth pass, rigged and not. The
//   stock loop sets fs_hair_pass per draw: the pass for a draw it splits (its program has the uniform and it
//   blends source-over), else it draws it once, unsplit, in the core and skips it in the other passes. A run
//   takes only split draws, so all of its draws have the pass's value, which the caller's bind sets on the
//   program (fs_hair_cut is set on the copies with the stock programs', LLDrawPoolAlpha::setHairUniforms). The
//   other draws go stock, as before;
// - the depth only passes (the prepass, the hybrid's depth pass and its WBOIT depth phase): the same draws and
//   programs, colour masked off by the caller. The core prepass and the core see the same draws through the same
//   filter, so they make the same decisions and draw a draw the same way in both.
// Glow: a run's draws queue their glow where the stock loop would queue a split draw's (the plain pass, the
// fringe drawn sorted; never the core, whose glow the residual phase queues, nor the splat or accumulation).
//
// Draws that aren't rigged: all groups of the pass are got ready before its loop (fsGDDAlphaPrepare) and go up in one
// upload (commands, records, matrices, textures, materials), so a run can go on from one group into the next, until a
// stock draw, a glow pass or another program ends it. What was built for a group is kept across frames while its draw
// list stays the same.
// Rigged draws: one upload per group, all palettes of the group placed in
// the palette buffer before its loop (FSSkinPaletteBuffer::place, the stock rigged draws' too); should the
// buffer still be replaced mid group, the palettes are placed again and the records uploaded again before the
// next run.
//
// FSPerfGPUDrivenAlphaStats: every 10 seconds while GPU-driven drawing is on, a line (FSGPUDrivenAlpha) per kind of
// pass: the passes taken, the draws drawn as multi-draws in how many multi-draw calls, the draws drawn the stock way
// and why, and the passes left stock whole and why.

#include "llviewerprecompiledheaders.h"

#include "fsrender/gpudriven/fsgpudrivenalpha.h"
#include "fsreversez.h"

#include "fsavatarweather.h"
#include "fsrender/transparency/fsalphacopies.h"
#include "fsrender/transparency/fsavataralpha.h"
#include "fsrender/gpudriven/fsgddarena.h"
#include "fsrender/gpudriven/fsgddcommon.h"
#include "fsrender/gpudriven/fsgpudrivenlegacy.h"
#include "fsrender/gpudriven/fsgpudrivenmaterials.h"
#include "fsrender/gpudriven/fsgpudrivenpbr.h"
#include "fsrender/geometry/fsskinpalettebuffer.h"
#include "fsrender/transparency/fsvboit.h"

#include "lldrawpool.h"
#include "llframetimer.h"
#include "llgl.h"
#include "llglslshader.h"
#include "llmaterial.h"
#include "llrender.h"
#include "llshadermgr.h"
#include "llspatialpartition.h"
#include "llvertexbuffer.h"
#include "llviewercontrol.h"
#include "llviewershadermgr.h"
#include "llviewertexture.h"
#include "llvoavatar.h"
#include "pipeline.h"

#include <algorithm>
#include <cstring>
#include <iterator>
#include <memory>
#include <sstream>
#include <unordered_map>
#include <vector>

namespace
{
    // the other GPU-driven passes use the same bindings; each binds its buffers and clears them again
    constexpr GLuint FS_GDD_ALPHA_MATRIX_BINDING = 5;   // FSGDDLegacyMatrices / FSGDDMaterialMatrices
    constexpr GLuint FS_GDD_ALPHA_DATA_BINDING = 6;     // FSGDDLegacyTextures / FSGDDMaterialRecords
    constexpr GLuint FS_GDD_ALPHA_SKIN_BINDING = 7;     // FSGDDSkinPalettes (objectSkinV.glsl, rigged)
    // A rigged run this short goes the stock way: its program bind, inputs and multi-draw cost about as much as the
    // stock draws they replace. Any other run may go on in the groups before and after it.
    constexpr U32 FS_GDD_ALPHA_MIN_RUN = 3;
    constexpr U32 FS_GDD_ALPHA_MAX_TEXTURES = 16;       // a legacy draw's texture list, as many as TexSetup binds
    // the attributes the arenas can feed; a program wanting any other is not used (the weights only the rigged
    // arena has; the texture index is the w of the positions)
    constexpr U32 FS_GDD_ALPHA_ATTRIBS = LLVertexBuffer::MAP_VERTEX | LLVertexBuffer::MAP_NORMAL | LLVertexBuffer::MAP_TEXCOORD0 |
                                         LLVertexBuffer::MAP_COLOR | LLVertexBuffer::MAP_TANGENT | LLVertexBuffer::MAP_TEXCOORD1 |
                                         LLVertexBuffer::MAP_TEXCOORD2 | LLVertexBuffer::MAP_TEXTURE_INDEX |
                                         LLVertexBuffer::MAP_WEIGHT4;

    // Everything the alpha, fullbright and material vertex shaders read; normals (fullbright buffers have
    // none), tangents and the second and third texture coordinates only where the buffer has them (a program
    // that reads them turns a buffer without them down). The size limit of the GPU-driven legacy material passes', each.
    FSGDDArena sArena("GPU-driven alpha arena",
                      { LLVertexBuffer::TYPE_VERTEX, LLVertexBuffer::TYPE_NORMAL, LLVertexBuffer::TYPE_TEXCOORD0,
                        LLVertexBuffer::TYPE_COLOR, LLVertexBuffer::TYPE_TANGENT, LLVertexBuffer::TYPE_TEXCOORD1,
                        LLVertexBuffer::TYPE_TEXCOORD2 },
                      768, 8,
                      LLVertexBuffer::MAP_NORMAL | LLVertexBuffer::MAP_TANGENT | LLVertexBuffer::MAP_TEXCOORD1 |
                          LLVertexBuffer::MAP_TEXCOORD2);
    // the same plus the joint weights, for the rigged pass
    FSGDDArena sRiggedArena("GPU-driven rigged alpha arena",
                            { LLVertexBuffer::TYPE_VERTEX, LLVertexBuffer::TYPE_NORMAL, LLVertexBuffer::TYPE_TEXCOORD0,
                              LLVertexBuffer::TYPE_COLOR, LLVertexBuffer::TYPE_TANGENT, LLVertexBuffer::TYPE_TEXCOORD1,
                              LLVertexBuffer::TYPE_TEXCOORD2, LLVertexBuffer::TYPE_WEIGHT4 },
                            768, 8,
                            LLVertexBuffer::MAP_NORMAL | LLVertexBuffer::MAP_TANGENT | LLVertexBuffer::MAP_TEXCOORD1 |
                                LLVertexBuffer::MAP_TEXCOORD2);

    struct Record       // fs_gdd_draw
    {
        U32 mMatrix;    // modelview; modelview projection and normal matrix follow
        U32 mTexMatrix;
        U32 mData;      // legacy: first entry in the texture buffer (the header); material: the material
        U32 mSkin;      // rigged: the palette's first vec4 in the palette buffer (FSSkinPaletteBuffer::place)
    };

    static_assert(sizeof(FSGDDTexEntry) == 8, "FSGDDLegacyTextures layout");

    struct Material     // FSGDDLegacyMaterial, std430 (FSGDDMaterialRecords)
    {
        F32 mSpecular[4];   // specular_color
        F32 mParams[4];     // env_intensity, minimum_alpha, emissive_brightness, 0
        U32 mTex[8];        // handles (low, high): diffuseMap, bumpMap, specularMap, unused
    };
    static_assert(sizeof(Material) == 64, "FSGDDLegacyMaterial layout");

    // The program families; a slot is a family, plus F_COUNT for its skinned program
    enum EFamily
    {
        F_ALPHA = 0,        // gDeferredAlphaProgram
        F_FULLBRIGHT,       // gDeferredFullbrightAlphaMaskAlphaProgram
        F_ALPHA_NO_DISCARD, // gFSDeferredSkinnedAlphaNoDiscardProgram (FSRenderAlphaRiggedNoDiscard): the rigged slot only
        F_MATERIAL,         // gDeferredMaterialProgram[(k << 2) | DIFFUSE_ALPHA_MODE_BLEND], k = 0..3: F_MATERIAL + k
        F_COUNT = F_MATERIAL + 4
    };
    constexpr U32 SLOT_COUNT = F_COUNT * 2;

    LLGLSLShader sPrograms[SLOT_COUNT];
    GLint sRecordAttrib[SLOT_COUNT] = { -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1 };
    S32 sInputsReady[SLOT_COUNT] = {};      // bind_inputs done: 0 not yet, 1 yes, -1 failed
    // FSRenderAlphaVBOIT: the same of the stock programs' splat copies (FSVBOIT::splatProgram), for its splat pass;
    // only they hold the splat's image atomics
    LLGLSLShader sSplatPrograms[SLOT_COUNT];
    GLint sSplatRecordAttrib[SLOT_COUNT] = { -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1 };
    S32 sSplatInputsReady[SLOT_COUNT] = {};
    // The rigged programs without what a pass has no use for (fsalphacopies.h), by family: depth only for the hybrid
    // OIT's core prepass and depth pass, and without the weather for the colour passes while no avatar shows any. The
    // draws are classified for the whole program; a run takes the copy as it is drawn (pass_copy).
    enum ECopy : S32 { COPY_NONE = -1, COPY_DEPTH_ONLY, COPY_CLEAR_WEATHER, COPY_COUNT };
    LLGLSLShader sCopyPrograms[COPY_COUNT][F_COUNT];
    GLint sCopyRecordAttrib[COPY_COUNT][F_COUNT] = { { -1, -1, -1, -1, -1, -1, -1 }, { -1, -1, -1, -1, -1, -1, -1 } };
    S32 sCopyInputsReady[COPY_COUNT][F_COUNT] = {};

    bool slot_rigged(U32 slot)
    {
        return slot >= F_COUNT;
    }

    U32 slot_family(U32 slot)
    {
        return slot % F_COUNT;
    }

    bool slot_material(U32 slot)
    {
        return slot_family(slot) >= F_MATERIAL;
    }

    // the stock program of a slot, nullptr if there is none
    LLGLSLShader* stock_of(U32 slot)
    {
        const U32 family = slot_family(slot);
        LLGLSLShader* stock = nullptr;
        if (family == F_ALPHA)
        {
            stock = &gDeferredAlphaProgram;
        }
        else if (family == F_FULLBRIGHT)
        {
            stock = &gDeferredFullbrightAlphaMaskAlphaProgram;
        }
        else if (family == F_ALPHA_NO_DISCARD)
        {   // rigged only, and only while built (the setting off leaves it unloaded)
            return slot_rigged(slot) && gFSDeferredSkinnedAlphaNoDiscardProgram.isComplete() ? &gFSDeferredSkinnedAlphaNoDiscardProgram : nullptr;
        }
        else
        {
            stock = &gDeferredMaterialProgram[((family - F_MATERIAL) << 2) | LLMaterial::DIFFUSE_ALPHA_MODE_BLEND];
        }
        if (slot_rigged(slot))
        {
            stock = stock->mRiggedVariant != stock ? stock->mRiggedVariant : nullptr;
        }
        return stock;
    }

    const char* slot_name(U32 slot)
    {
        static const char* names[SLOT_COUNT] =
        {
            "FS GPU-Driven Alpha Shader", "FS GPU-Driven Fullbright Alpha Shader", "FS GPU-Driven Alpha No Discard Shader (unused)",
            "FS GPU-Driven Alpha Material Shader 1", "FS GPU-Driven Alpha Material Shader 5",
            "FS GPU-Driven Alpha Material Shader 9", "FS GPU-Driven Alpha Material Shader 13",
            "FS GPU-Driven Skinned Alpha Shader", "FS GPU-Driven Skinned Fullbright Alpha Shader", "FS GPU-Driven Skinned Alpha No Discard Shader",
            "FS GPU-Driven Skinned Alpha Material Shader 1", "FS GPU-Driven Skinned Alpha Material Shader 5",
            "FS GPU-Driven Skinned Alpha Material Shader 9", "FS GPU-Driven Skinned Alpha Material Shader 13",
        };
        return names[slot];
    }

    // the pass
    bool sPassOn = false;
    bool sPassRigged = false;
    bool sPassNoDiscard = false;    // FSRenderAlphaRiggedNoDiscard: the pass may use the no discard program
    bool sPassSplat = false;        // FSRenderAlphaVBOIT: the splat pass, drawn with the splat programs
    bool sPassHair = false;         // a hybrid OIT hair pass: split draws only (fs_hair_pass)
    bool sPassAccumulatedOnly = false;  // the loop draws only fsGDDAlphaAccumulated draws
    EFSGDDAlphaPass sPassKind = FS_GDD_ALPHA_PASS_FORWARD;
    LLRender::eBlendFactor sAlphaS = LLRender::BF_ZERO;
    LLRender::eBlendFactor sAlphaD = LLRender::BF_ONE_MINUS_SOURCE_ALPHA;
    LLRender::eBlendFactor sColorS = LLRender::BF_SOURCE_ALPHA;            // FSRenderAlphaVBOIT: the pass's colour factors
    LLRender::eBlendFactor sColorD = LLRender::BF_ONE_MINUS_SOURCE_ALPHA;
    F32 sMinimumAlpha = 0.f;

    // the group: a candidate per draw (phase one), then the commands of the runs kept (phase two)
    struct Candidate
    {
        LLDrawInfo* mParams;
        const FSGDDArenaEntry* mEntry;
        S32 mSlot;              // -1: the stock way
        U32 mFirstHandle;       // in sHandles
        U32 mHandleCount;       // legacy: the textures; material: 3 (diffuse, normal, specular; 0 where unused)
        bool mTexMatrix;        // legacy: the single texture's matrix applies
        U32 mReason;            // mSlot -1: why (EReason)
    };
    std::vector<Candidate> sCandidates;     // by the draw's index in the group
    std::vector<U64> sHandles;
    FSGDDMatrixTable sMatrices;

    // What was built for a group: its commands and what they read, on the CPU and on the GPU. The hybrid OIT draws a
    // near group in up to six passes (core prepass, tag depth, core, splat, accumulation, depth), and each built and
    // uploaded the same commands again. A group's build is kept for the rest of the frame instead: the passes after
    // the first find it (reusable) and only draw. Nothing it was built from changes in between: the draw lists hold
    // from the cull to the end of the frame, and the upload ring keeps a slice for the whole frame it was written in.
    //
    // The groups that aren't rigged go further (fsGDDAlphaPrepare): all of a pass's groups are built before its loop
    // and go up in one upload, a Stream, so that groups drawn one after the other can share a multi-draw. And their
    // builds are kept across frames, like the opaque passes' (the build cache, fsgddcommon.cpp): while a group's draw
    // list is the same, only its matrices are looked up again.
    struct Stream
    {
        FSGDDBuffer mIndirectBuffer;
        FSGDDBuffer mRecordBuffer;
        FSGDDBuffer mTextureBuffer;
        FSGDDBuffer mMaterialBuffer;

        void release()
        {
            mIndirectBuffer.release();
            mRecordBuffer.release();
            mTextureBuffer.release();
            mMaterialBuffer.release();
        }
    };

    struct GroupBuild
    {
        // what it was built from
        const LLPointer<LLDrawInfo>* mDraws = nullptr;
        size_t mDrawCount = 0;
        bool mRigged = false;
        bool mNoDiscard = false;
        bool mSplat = false;
        bool mHair = false;
        bool mAccumulatedOnly = false;
        F32 mMinimumAlpha = 0.f;
        const FSGDDMatrixStore* mMatrixStore = nullptr;
        U32 mMatrixSerial = 0;
        U32 mArenaEpoch = 0;
        U32 mPalettesAt = 0;            // rigged: the palette buffer's generation

        // what it depends on, for a pass of another kind
        bool mAllAccumulated = true;    // every draw is fsGDDAlphaAccumulated: that filter changes nothing
        U32 mSlots = 0;                 // a bit for each program its draws go to, or would but for the hair split
        std::vector<U16> mReasons;      // the draws left to the stock loop, by EReason (statistics)

        // every draw the pass doesn't skip is a command, and one wearer's (or no one's): fsGDDAlphaQueueGroup takes it
        bool mWhole = false;
        LLDrawInfo* mLast = nullptr;    // the last of them
        bool mNothing = false;          // the pass skips every one of its draws
        bool mGlowFree = true;          // none of its commands' draws has any glow

        std::vector<S32> mDrawCommand;  // by the draw's index in the group; -1: the stock way
        std::vector<FSGDDDrawCommand> mCommands;
        std::vector<Record> mRecords;
        std::vector<U32> mCommandSlot;
        std::vector<U32> mCommandSource;    // FSPerfGeometryStore: per command, FSGDDArenaEntry::mSource; a run reads one
        std::vector<LLDrawInfo*> mCommandParams;
        std::vector<FSGDDTexEntry> mTextures;
        std::vector<Material> mMaterials;
        // rigged: the group's draws drawn the stock way (their palettes go into the buffer too), the offsets and
        // the generation they hold for
        std::vector<LLDrawInfo*> mStockRigged;
        std::vector<U32> mPaletteOffsets;
        U32 mPaletteGeneration = 0;

        Stream mOwnStream;              // rigged: its own upload
        Stream* mStream = nullptr;      // where its commands are, the first at mBase
        U32 mBase = 0;

        // kept across frames (not rigged)
        std::vector<LLPointer<LLDrawInfo>> mHeld;   // the draw list, held so no other draw can take an address in it
        FSGDDKeptUses mUses;
        U64 mWeatherSalt = 0;           // fsGDDWeatherCacheSalt: the weather slots in the records
        U32 mLastFrame = 0;             // it was last wanted in
        U32 mStreamFrame = U32_MAX;     // the frame and cull mStream and mBase hold for
        U32 mStreamCull = 0;
        bool mKeep = false;             // nothing in it may turn out otherwise next frame (an arena short of room)
    };
    std::vector<std::unique_ptr<GroupBuild>> sGroups;   // the first sGroupsUsed are this frame's, the rest wait for use
    size_t sGroupsUsed = 0;
    std::unordered_map<const void*, U32> sGroupIndex;   // by its draw list, into sGroups: the last one built of it
    U32 sGroupsFrame = U32_MAX;
    U32 sGroupsCull = 0;
    GroupBuild* sGroup = nullptr;                       // the group being built or drawn
    // The groups that aren't rigged, by draw list: one build for each kind of pass that needs its own. Never deleted:
    // they hold draw infos, which can't be let go of once the viewer's static objects are being destroyed.
    std::unordered_map<const void*, std::vector<std::unique_ptr<GroupBuild>>>& sKeptGroups =
        *new std::unordered_map<const void*, std::vector<std::unique_ptr<GroupBuild>>>;
    std::vector<GroupBuild*> sPrepared;                 // this pass's, in the order its loop comes to them
    size_t sPreparedNext = 0;
    std::vector<std::unique_ptr<Stream>> sStreams;      // the first sStreamsUsed are this frame's
    size_t sStreamsUsed = 0;
    U32 sStreamsFrame = U32_MAX;
    U32 sStreamsCull = 0;
    U32 sKeptSwept = 0;
    U32 sStatKept = 0;
    U32 sStatBuilt = 0;                                 // FSPerfGPUDrivenAlphaStats
    U32 sStatReused = 0;

    // the run waiting to be drawn
    S32 sPendingSlot = -1;
    Stream* sPendingStream = nullptr;
    U32 sPendingFirst = 0;      // in the stream
    U32 sPendingSource = 0;     // FSPerfGeometryStore: the source all of it reads
    U32 sPendingCount = 0;

    // Statistics (FSPerfGPUDrivenAlphaStats), per kind of pass
    enum EReason        // why a draw of a pass taken is drawn the stock way
    {
        R_PBR = 0,          // glTF material
        R_EMPTY,            // no indices or no buffer
        R_BLEND,            // custom blend function
        R_MATERIAL_MODE,    // legacy material not in blend mode
        R_PROGRAM,          // no usable copy of its program (or of its splat program)
        R_HAIR,             // hair pass, its program has no fs_hair_pass: the stock loop doesn't split it
        R_TEXTURE,          // a texture missing or without a handle, a texture list on a material draw
        R_ARENA,            // buffer lacks an attribute, or not in the arena (full, copy budget, mapped, 32 bit)
        R_UNDRAWABLE,       // rigged: no avatar, skin or palette yet
        R_SHORT_RUN,        // its run is shorter than FS_GDD_ALPHA_MIN_RUN
        R_PALETTES,         // rigged: the palettes couldn't be placed
        R_PARTICLES,        // particle groups are never taken
        R_COUNT
    };
    const char* reason_name(U32 reason)
    {
        static const char* names[R_COUNT] =
        {
            "pbr", "empty", "custom blend", "material not blend mode", "no program", "not hair split",
            "textures", "arena", "no palette yet", "short run", "palettes", "particles"
        };
        return reason < R_COUNT ? names[reason] : "?";
    }
    enum EPassReason    // why a pass of a kind taken stays stock whole
    {
        PR_UNSUPPORTED = 0, // no multi-draw support, or bindless textures not ready
        PR_STATE,           // shadow, HUD or impostor render
        PR_PROGRAMS,        // the pass's programs aren't the ones copied, or none of the copies is built
        PR_RIGGED,          // the rigged multi-draws can't run (fsGDDRiggedEnabled)
        PR_VBOIT,           // splat or accumulation without FSRenderAlphaVBOIT, or GPU-driven drawing off
        PR_COUNT
    };
    const char* pass_reason_name(U32 reason)
    {
        static const char* names[PR_COUNT] = { "unsupported", "shadow, HUD or impostor", "programs", "rigged off", "VBOIT not GPU-driven" };
        return reason < PR_COUNT ? names[reason] : "?";
    }
    const char* kind_name(U32 kind)
    {
        static const char* names[FS_GDD_ALPHA_PASS_COUNT] = { "forward", "core prepass", "core", "fringe sorted", "splat", "accumulate", "depth" };
        return kind < FS_GDD_ALPHA_PASS_COUNT ? names[kind] : "?";
    }
    U32 sStatPasses[FS_GDD_ALPHA_PASS_COUNT] = {};
    U32 sStatDrawn[FS_GDD_ALPHA_PASS_COUNT] = {};      // draws in multi-draws
    U32 sStatCalls[FS_GDD_ALPHA_PASS_COUNT] = {};      // multi-draw calls
    U32 sStatStock[FS_GDD_ALPHA_PASS_COUNT] = {};      // draws the stock way, in the passes taken
    U32 sStatReasons[FS_GDD_ALPHA_PASS_COUNT][R_COUNT] = {};
    U32 sStatRefused[FS_GDD_ALPHA_PASS_COUNT][PR_COUNT] = {};

    void log_stats()
    {
        static LLCachedControl<bool> stats(gSavedSettings, "FSPerfGPUDrivenAlphaStats", true);
        static LLFrameTimer timer;
        if (timer.getElapsedTimeF32() < 10.f)
        {
            return;
        }
        timer.reset();
        if (stats)
        {
            std::ostringstream out;
            for (U32 k = 0; k < FS_GDD_ALPHA_PASS_COUNT; ++k)
            {
                U32 refused = 0;
                for (U32 r = 0; r < PR_COUNT; ++r)
                {
                    refused += sStatRefused[k][r];
                }
                if (!sStatPasses[k] && !refused)
                {
                    continue;
                }
                out << (out.tellp() ? "; " : "") << kind_name(k) << ": " << sStatPasses[k] << " passes, " << sStatDrawn[k]
                    << " draws in " << sStatCalls[k] << " multi-draws, " << sStatStock[k] << " stock ("
                    << fsGDDCountList(sStatReasons[k], R_COUNT, reason_name) << ")";
                if (refused)
                {
                    out << ", " << refused << " passes stock (" << fsGDDCountList(sStatRefused[k], PR_COUNT, pass_reason_name) << ")";
                }
            }
            LL_INFOS("FSGPUDrivenAlpha") << "GPU-driven alpha, last 10 s: " << (out.tellp() ? out.str() : std::string("no pass"))
                                         << "; groups built " << sStatBuilt << ", found built by an earlier pass " << sStatReused
                                         << ", kept from an earlier frame " << sStatKept
                                         << "; arena " << fsGDDArenaSummary(sArena) << "; rigged arena "
                                         << fsGDDArenaSummary(sRiggedArena) << LL_ENDL;
            sArena.clearCounts();
            sRiggedArena.clearCounts();
        }
        sStatBuilt = sStatReused = sStatKept = 0;
        for (U32 k = 0; k < FS_GDD_ALPHA_PASS_COUNT; ++k)
        {
            sStatPasses[k] = sStatDrawn[k] = sStatCalls[k] = sStatStock[k] = 0;
            std::fill(std::begin(sStatReasons[k]), std::end(sStatReasons[k]), 0u);
            std::fill(std::begin(sStatRefused[k]), std::end(sStatRefused[k]), 0u);
        }
    }

    void note_stock(U32 reason, U32 count = 1)
    {
        sStatStock[sPassKind] += count;
        sStatReasons[sPassKind][reason] += count;
    }
}

//-----------------------------------------------------------------------------
// Programs

namespace
{
    // splat: the copy of the stock program's splat copy (FSRenderAlphaVBOIT), which must exist
    // copy: the rigged slot's depth only or clear weather copy instead; true without building one if it takes none
    bool create_program(U32 slot, bool splat = false, ECopy copy = COPY_NONE)
    {
        const LLGLSLShader& stock = splat ? *FSVBOIT::splatProgram(stock_of(slot)) : *stock_of(slot);
        if (copy != COPY_NONE && !FSAlphaCopies::wanted(stock))
        {
            return true;
        }
        LLGLSLShader& shader = copy != COPY_NONE ? sCopyPrograms[copy][slot_family(slot)] : splat ? sSplatPrograms[slot] : sPrograms[slot];
        shader.mName = std::string(slot_name(slot)) + (copy == COPY_DEPTH_ONLY ? " (Depth Only)" :
                                                       copy == COPY_CLEAR_WEATHER ? " (Clear Weather)" : splat ? " (VBOIT Splat)" : "");
        shader.mFeatures = stock.mFeatures;
        // no indexed texture units: the vertex shader reads texture_index itself and diffuseLookup samples a handle
        shader.mFeatures.mIndexedTextureChannels = 0;
        // As the stock programs were built (LLViewerShaderMgr::loadShadersDeferred sets these after building
        // them, so the lighting objects aren't linked); put back below, they decide whether gGL syncs the lights
        if (slot_family(slot) == F_ALPHA || slot_family(slot) == F_ALPHA_NO_DISCARD)
        {
            shader.mFeatures.calculatesLighting = false;
            shader.mFeatures.hasLighting = false;
        }
        else if (slot_material(slot))
        {
            shader.mFeatures.hasLighting = false;
        }
        // rigged (HAS_SKIN among the stock defines): the skinning object that reads the palettes from the storage buffer
        shader.mFeatures.mFSGDDSkinning = slot_rigged(slot);
        shader.mShaderFiles = stock.mShaderFiles;
        shader.mShaderLevel = stock.mShaderLevel;
        shader.mShaderGroup = stock.mShaderGroup;
        shader.clearPermutations();
        shader.mDefines = stock.mDefines;   // the stock permutations (HAS_SKIN, FS_WBOIT, FS_HAIR, ...), then ours
        shader.addPermutation(slot_material(slot) ? "FS_GDD_MATERIAL" : "FS_GDD_LEGACY", "1");
        if (copy != COPY_NONE && !FSAlphaCopies::strip(shader, copy == COPY_DEPTH_ONLY))
        {
            shader.unload();
            return true;
        }
        const bool success = copy != COPY_NONE ? LLShaderMgr::instance()->fsCreateOptional(&shader) : shader.createShader();
        // Not marked dirty here: with batched loading the program is linked later, inside setShaders, and
        // mapUniforms binds it there; a dirty program would then pull the environment uniforms before the
        // environment exists (a crash at startup). LLEnvironment::update marks these programs dirty every
        // frame (fsGDDAlphaMarkUniformsDirty), so they get the uniforms before their first draw.
        shader.mFeatures.calculatesLighting = stock.mFeatures.calculatesLighting;
        shader.mFeatures.hasLighting = stock.mFeatures.hasLighting;
        return success;
    }

    // the storage block bindings, where the driver put the per command record, and whether the arenas can
    // feed every attribute the program reads
    bool bind_inputs(U32 slot, LLGLSLShader& shader, GLint& record_attrib)
    {
        const bool material = slot_material(slot);
        const bool rigged = slot_rigged(slot);
        const GLuint matrices = glGetProgramResourceIndex(shader.mProgramObject, GL_SHADER_STORAGE_BLOCK,
                                                          material ? "FSGDDMaterialMatrices" : "FSGDDLegacyMatrices");
        const GLuint data = glGetProgramResourceIndex(shader.mProgramObject, GL_SHADER_STORAGE_BLOCK,
                                                      material ? "FSGDDMaterialRecords" : "FSGDDLegacyTextures");
        const GLuint palettes = rigged ? glGetProgramResourceIndex(shader.mProgramObject, GL_SHADER_STORAGE_BLOCK, "FSGDDSkinPalettes")
                                       : GL_INVALID_INDEX;
        record_attrib = glGetAttribLocation(shader.mProgramObject, "fs_gdd_draw");
        const U32 mask = shader.mAttributeMask;
        if (matrices == GL_INVALID_INDEX || data == GL_INVALID_INDEX || (rigged && palettes == GL_INVALID_INDEX) ||
            record_attrib < 0 || (mask & ~FS_GDD_ALPHA_ATTRIBS) || !(mask & LLVertexBuffer::MAP_VERTEX) ||
            (!material && !(mask & LLVertexBuffer::MAP_TEXTURE_INDEX)) ||
            (rigged != ((mask & LLVertexBuffer::MAP_WEIGHT4) != 0)))
        {
            return false;
        }
        glShaderStorageBlockBinding(shader.mProgramObject, matrices, FS_GDD_ALPHA_MATRIX_BINDING);
        glShaderStorageBlockBinding(shader.mProgramObject, data, FS_GDD_ALPHA_DATA_BINDING);
        if (rigged)
        {
            glShaderStorageBlockBinding(shader.mProgramObject, palettes, FS_GDD_ALPHA_SKIN_BINDING);
        }
        return true;
    }

    // Complete, and (the first time, without binding it) its inputs found: one of a slot's programs, with its state
    bool program_usable(U32 slot, LLGLSLShader& shader, S32& ready, GLint& record_attrib)
    {
        if (!shader.isComplete())
        {
            return false;
        }
        if (!ready)
        {
            ready = bind_inputs(slot, shader, record_attrib) ? 1 : -1;
            if (ready < 0)
            {
                LL_WARNS("Rendering") << "GPU-driven alpha: " << shader.mName << " lacks its storage blocks or "
                                      << "draw record attribute, or reads an attribute the arena doesn't hold; its draws "
                                      << "are drawn as before" << LL_ENDL;
            }
        }
        return ready > 0;
    }

    // splat: the splat copy (FSRenderAlphaVBOIT)
    bool program_usable(U32 slot, bool splat = false)
    {
        return splat ? program_usable(slot, sSplatPrograms[slot], sSplatInputsReady[slot], sSplatRecordAttrib[slot]) :
                       program_usable(slot, sPrograms[slot], sInputsReady[slot], sRecordAttrib[slot]);
    }

    bool copy_usable(U32 family, ECopy copy)
    {
        return program_usable(family + F_COUNT, sCopyPrograms[copy][family], sCopyInputsReady[copy][family], sCopyRecordAttrib[copy][family]);
    }

    // the program the pass draws a slot with
    LLGLSLShader& pass_program(U32 slot)
    {
        return sPassSplat ? sSplatPrograms[slot] : sPrograms[slot];
    }

    // The copy a run of the slot is drawn with in this pass, if it has one that can stand in for the slot's program:
    // it reads no attribute the draws weren't checked for, and takes the hair split where the pass sets it
    ECopy pass_copy(U32 slot)
    {
        static LLStaticHashedString fs_hair_pass("fs_hair_pass");
        if (!sPassRigged || sPassSplat)
        {
            return COPY_NONE;
        }
        const bool depth_only = sPassKind == FS_GDD_ALPHA_PASS_PREPASS || (sPassKind == FS_GDD_ALPHA_PASS_DEPTH && sPassHair);
        if (!depth_only && FSAvatarWeather::fast().anyWeather())
        {
            return COPY_NONE;
        }
        const ECopy copy = depth_only ? COPY_DEPTH_ONLY : COPY_CLEAR_WEATHER;
        const U32 family = slot_family(slot);
        if (!copy_usable(family, copy))
        {
            return COPY_NONE;
        }
        LLGLSLShader& shader = sCopyPrograms[copy][family];
        const bool stands_in = !(shader.mAttributeMask & ~sPrograms[slot].mAttributeMask) &&
            (!sPassHair || shader.getUniformLocation(fs_hair_pass) >= 0);
        return stands_in ? copy : COPY_NONE;
    }
}

// After a shader load (fsGDDPrepareInputs): every built program's inputs found now, not at its first draw
void fsGDDAlphaPrepareInputs()
{
    for (U32 slot = 0; slot < SLOT_COUNT; ++slot)
    {
        program_usable(slot, false);
        program_usable(slot, true);
    }
    for (U32 family = 0; family < F_COUNT; ++family)
    {
        copy_usable(family, COPY_DEPTH_ONLY);
        copy_usable(family, COPY_CLEAR_WEATHER);
    }
}

void fsGDDAlphaUnloadShaders()
{
    for (U32 slot = 0; slot < SLOT_COUNT; ++slot)
    {
        sPrograms[slot].unload();
        sInputsReady[slot] = 0;
        sRecordAttrib[slot] = -1;
        sSplatPrograms[slot].unload();
        sSplatInputsReady[slot] = 0;
        sSplatRecordAttrib[slot] = -1;
    }
    for (S32 copy = 0; copy < COPY_COUNT; ++copy)
    {
        for (U32 family = 0; family < F_COUNT; ++family)
        {
            sCopyPrograms[copy][family].unload();
            sCopyInputsReady[copy][family] = 0;
            sCopyRecordAttrib[copy][family] = -1;
        }
    }
    fsGDDAlphaReleaseGL();
}

void fsGDDAlphaLoadShaders()
{
    fsGDDAlphaUnloadShaders();

    if (!fsGDDBindlessEnabled())
    {
        return;
    }
    if (!gGLManager.mFSHasGPUDrivenDraws)
    {
        LL_INFOS_ONCE("ShaderLoading") << "GPU-driven alpha: needs OpenGL 4.3 with GL_ARB_multi_draw_indirect and "
                                       << "GL_ARB_shader_storage_buffer_object; alpha draws are drawn as before" << LL_ENDL;
        return;
    }
    GLint vs_blocks = 0;
    glGetIntegerv(GL_MAX_VERTEX_SHADER_STORAGE_BLOCKS, &vs_blocks);
    if (vs_blocks < 2)
    {
        LL_INFOS_ONCE("ShaderLoading") << "GPU-driven alpha: needs two shader storage blocks in the vertex shader, "
                                       << "the driver offers " << vs_blocks << "; alpha draws are drawn as before" << LL_ENDL;
        return;
    }
    // every draw has its own textures; binding them is much of what this saves
    if (!fsGDDBindlessSetup())
    {
        LL_INFOS_ONCE("ShaderLoading") << "GPU-driven alpha: needs bindless textures (NVIDIA GPUs only); "
                                       << "alpha draws are drawn as before" << LL_ENDL;
        return;
    }

    // The GPU-driven rigged draws: the skinned programs too (optional: without them rigged alpha stays stock)
    const bool rigged = fsGDDRiggedLoadable(vs_blocks);
    for (U32 slot = 0; slot < SLOT_COUNT; ++slot)
    {
        if (slot_rigged(slot) && !rigged)
        {
            break;
        }
        const LLGLSLShader* stock = stock_of(slot);
        if (!stock || stock->mShaderFiles.empty())
        {
            continue;
        }
        if (!create_program(slot))
        {
            LL_WARNS("ShaderLoading") << "GPU-driven alpha: " << sPrograms[slot].mName << " failed to build, "
                                      << "its draws are drawn as before" << LL_ENDL;
            sPrograms[slot].unload();
            continue;
        }
        // FSRenderAlphaVBOIT: the copy of its splat copy, where it has one (the splat programs are built first)
        if (FSVBOIT::splatProgram(stock) && !create_program(slot, true))
        {
            LL_WARNS("ShaderLoading") << "GPU-driven alpha: " << sSplatPrograms[slot].mName << " failed to build, "
                                      << "its splat draws are drawn as before" << LL_ENDL;
            sSplatPrograms[slot].unload();
        }
        // and the copies without the lighting or the weather: one that fails to build is left out (pass_copy)
        if (slot_rigged(slot))
        {
            create_program(slot, false, COPY_DEPTH_ONLY);
            create_program(slot, false, COPY_CLEAR_WEATHER);
        }
    }
}

void fsGDDAlphaReleaseGL()
{
    sArena.releaseGL();
    sRiggedArena.releaseGL();
    for (std::unique_ptr<GroupBuild>& group : sGroups)
    {
        group->mOwnStream.release();
    }
    for (std::unique_ptr<Stream>& stream : sStreams)
    {
        stream->release();
    }
    sStreamsUsed = 0;
    sStreamsFrame = U32_MAX;
    sPrepared.clear();
    sKeptGroups.clear();
    sGroupIndex.clear();    // what they were built into is gone
    sGroupsUsed = 0;
    sGroup = nullptr;
    sPassOn = false;
    sPendingSlot = -1;
    sPendingCount = 0;
}

void fsGDDAlphaPrograms(std::vector<LLGLSLShader*>& programs)
{
    for (LLGLSLShader& shader : sPrograms)
    {
        if (shader.isComplete())
        {
            programs.push_back(&shader);
        }
    }
    for (auto& copies : sCopyPrograms)
    {
        for (LLGLSLShader& shader : copies)
        {
            if (shader.isComplete())
            {
                programs.push_back(&shader);
            }
        }
    }
}

void fsGDDAlphaSplatPrograms(std::vector<LLGLSLShader*>& programs)
{
    for (LLGLSLShader& shader : sSplatPrograms)
    {
        if (shader.isComplete())
        {
            programs.push_back(&shader);
        }
    }
}

void fsGDDAlphaMarkUniformsDirty()
{
    // the environment uniforms: LLEnvironment marks the programs of the shader list dirty when it updates
    // them, and ours (not in that list) with them, so they take the current values at their next bind
    for (LLGLSLShader& shader : sPrograms)
    {
        shader.mUniformsDirty = true;
    }
    for (LLGLSLShader& shader : sSplatPrograms)
    {
        shader.mUniformsDirty = true;
    }
    for (auto& copies : sCopyPrograms)
    {
        for (LLGLSLShader& shader : copies)
        {
            shader.mUniformsDirty = true;
        }
    }
}

//-----------------------------------------------------------------------------
// The pass

bool fsGDDAlphaAccumulated(const LLDrawInfo& params)
{
    return params.mBlendFuncSrc == LLRender::BF_SOURCE_ALPHA && params.mBlendFuncDst == LLRender::BF_ONE_MINUS_SOURCE_ALPHA &&
        (!params.mMaterial || params.mGLTFMaterial.notNull() || (params.mShaderMask & 0x3) == LLMaterial::DIFFUSE_ALPHA_MODE_BLEND);
}

bool fsGDDAlphaBeginPass(EFSGDDAlphaPass kind, bool rigged, LLGLSLShader* simple, LLGLSLShader* fullbright,
                         LLRender::eBlendFactor alpha_s, LLRender::eBlendFactor alpha_d, F32 minimum_alpha, bool no_discard,
                         LLRender::eBlendFactor color_s, LLRender::eBlendFactor color_d, bool hair, bool accumulated_only)
{
    sPassOn = false;
    sPassSplat = false;
    sPassHair = false;
    sPassAccumulatedOnly = false;
    sPendingSlot = -1;
    sPendingCount = 0;

    if (!fsGDDBindlessEnabled() || kind < 0 || kind >= FS_GDD_ALPHA_PASS_COUNT)
    {
        return false;
    }
    // every pass while the feature is on, so the line comes whether or not anything is drawn
    log_stats();
    auto refuse = [kind](EPassReason reason)
    {
        ++sStatRefused[kind][reason];
        return false;
    };
    if (!gGLManager.mFSHasGPUDrivenDraws || !fsGDDBindlessReady())
    {
        return refuse(PR_UNSUPPORTED);
    }
    if (LLPipeline::sShadowRender || LLPipeline::sRenderingHUDs || LLPipeline::sImpostorRender)
    {
        return refuse(PR_STATE);
    }
    // the programs the stock loop picks must be the ones ours are copies of
    if (simple != &gDeferredAlphaProgram || fullbright != &gDeferredFullbrightAlphaMaskAlphaProgram)
    {
        return refuse(PR_PROGRAMS);
    }
    if (rigged && !fsGDDRiggedEnabled())
    {
        return refuse(PR_RIGGED);
    }
    // the splat and the accumulation only inside a VBOIT pass that lets them
    const bool splat = kind == FS_GDD_ALPHA_PASS_SPLAT;
    if ((splat || kind == FS_GDD_ALPHA_PASS_ACCUMULATE) && !FSVBOIT::gpuDriven())
    {
        return refuse(PR_VBOIT);
    }
    bool any = false;
    for (U32 slot = rigged ? F_COUNT : 0; slot < (rigged ? SLOT_COUNT : (U32)F_COUNT); ++slot)
    {
        any = any || (splat ? sSplatPrograms[slot] : sPrograms[slot]).isComplete();
    }
    if (!any)
    {
        return refuse(PR_PROGRAMS);
    }

    ++sStatPasses[kind];
    sPassKind = kind;
    sPassOn = true;
    sPassSplat = splat;
    sPassHair = hair;
    sPassAccumulatedOnly = accumulated_only;
    sPassRigged = rigged;
    sPassNoDiscard = rigged && no_discard && sPrograms[F_ALPHA_NO_DISCARD + F_COUNT].isComplete();
    sAlphaS = alpha_s;
    sAlphaD = alpha_d;
    sColorS = color_s;
    sColorD = color_d;
    sMinimumAlpha = minimum_alpha;
    return true;
}

void fsGDDAlphaNoteParticles(size_t draws)
{
    if (sPassOn && draws)
    {
        note_stock(R_PARTICLES, (U32)draws);
    }
}

void fsGDDAlphaEndPass()
{
    sPassOn = false;
    sPendingSlot = -1;
    sPendingCount = 0;
}

namespace
{
    // The bindless handle of a texture the stock loop binds, or 0
    U64 handle_of(LLViewerTexture* tex, U32 frame)
    {
        return tex ? fsGDDPassTextureHandle(tex, frame) : 0;
    }

    // Whether the stock loop splits the draws of a slot's program in a hybrid OIT hair pass, and ours can
    bool hair_split(U32 slot, bool splat)
    {
        static LLStaticHashedString fs_hair_pass("fs_hair_pass");
        LLGLSLShader* stock = stock_of(slot);
        LLGLSLShader* loop_program = stock && splat ? FSVBOIT::splatProgram(stock) : stock;
        return loop_program && loop_program->getUniformLocation(fs_hair_pass) >= 0 &&
            (splat ? sSplatPrograms[slot] : sPrograms[slot]).getUniformLocation(fs_hair_pass) >= 0;
    }

    // Whether what a pass built for a draw list has the draws this pass would take, with the programs this one uses
    bool same_draws(const GroupBuild& g)
    {
        if (g.mRigged != sPassRigged || g.mNoDiscard != sPassNoDiscard || g.mMinimumAlpha != sMinimumAlpha ||
            (g.mAccumulatedOnly != sPassAccumulatedOnly && !g.mAllAccumulated))
        {
            return false;
        }
        if (g.mSplat == sPassSplat && g.mHair == sPassHair)
        {
            return true;
        }
        // a pass of another kind: its programs must take the same draws
        for (U32 slot = 0; slot < SLOT_COUNT; ++slot)
        {
            if (!(g.mSlots & (1u << slot)))
            {
                continue;
            }
            if (g.mSplat != sPassSplat &&
                (!program_usable(slot, sPassSplat) ||
                 // it may read fewer attributes than the draws were checked for, but none more
                 (pass_program(slot).mAttributeMask & ~(g.mSplat ? sSplatPrograms[slot] : sPrograms[slot]).mAttributeMask)))
            {
                return false;
            }
            if ((g.mHair && !hair_split(slot, g.mSplat)) || (sPassHair && !hair_split(slot, sPassSplat)))
            {
                return false;
            }
        }
        return true;
    }

    // Whether what an earlier pass of this frame built for the group is what this pass would build
    bool reusable(const GroupBuild& g, const std::vector<LLPointer<LLDrawInfo>>& draws, const FSGDDArena& arena)
    {
        return g.mDraws == draws.data() && g.mDrawCount == draws.size() && g.mMatrixStore == sMatrices.store() &&
            g.mMatrixSerial == sMatrices.store()->mSerial && g.mArenaEpoch == arena.epoch() &&
            (!g.mRigged || g.mPalettesAt == FSSkinPaletteBuffer::generation()) && same_draws(g);
    }

    // Phase one: which program (slot) a draw goes to and what it needs, or why not (mSlot -1)
    void classify(Candidate& c, U32 frame, FSGDDArena& arena)
    {
        LLDrawInfo& params = *c.mParams;
        c.mSlot = -1;
        c.mFirstHandle = (U32)sHandles.size();
        c.mHandleCount = 0;
        c.mTexMatrix = false;
        c.mEntry = nullptr;
        c.mReason = R_COUNT;

        // PBR (the stock loop's glTF branch, also for glTF materials not in blend mode, whose TexSetup differs),
        // empty draws and custom blend functions (they also reset the minimum alpha, and a hair pass doesn't split
        // them) stay stock
        if (params.mGLTFMaterial.notNull())
        {
            c.mReason = R_PBR;
            return;
        }
        if (!params.mCount || params.mVertexBuffer.isNull())
        {
            c.mReason = R_EMPTY;
            return;
        }
        if (params.mBlendFuncSrc != LLRender::BF_SOURCE_ALPHA || params.mBlendFuncDst != LLRender::BF_ONE_MINUS_SOURCE_ALPHA)
        {
            c.mReason = R_BLEND;
            return;
        }

        // the program the stock loop picks (renderAlpha: material, else simple or fullbright; HUDs excluded)
        U32 family = 0;
        LLMaterial* mat = params.mMaterial.get();
        if (mat)
        {
            const U32 mask = params.mShaderMask;
            if (mask >= LLMaterial::SHADER_COUNT || (mask & 0x3) != LLMaterial::DIFFUSE_ALPHA_MODE_BLEND)
            {
                c.mReason = R_MATERIAL_MODE;
                return;
            }
            family = F_MATERIAL + (mask >> 2);
        }
        else
        {
            family = params.mFullbright ? F_FULLBRIGHT : F_ALPHA;
            // FSRenderAlphaRiggedNoDiscard: as the stock loop picks the no discard program for such a draw
            if (family == F_ALPHA && sPassNoDiscard && FSAvatarAlpha::noDiscardDraw(params))
            {
                family = F_ALPHA_NO_DISCARD;
            }
        }
        const U32 slot = family + (sPassRigged ? F_COUNT : 0);
        LLGLSLShader* stock = stock_of(slot);
        if (!stock || !program_usable(slot) || (sPassSplat && !program_usable(slot, true)))
        {
            c.mReason = R_PROGRAM;
            return;
        }
        // A hybrid OIT hair pass: the stock loop splits a source-over draw (the pass's fs_hair_pass) when the program
        // it binds has the uniform, else draws it unsplit in the core and skips it in the other passes. A run takes
        // split draws only, so all of them get the pass's value; ours must have the uniform to take it.
        sGroup->mSlots |= 1u << slot;
        if (sPassHair && !hair_split(slot, sPassSplat))
        {
            c.mReason = R_HAIR;
            return;
        }

        // the textures TexSetup binds
        c.mReason = R_TEXTURE;  // for the returns below
        if (mat)
        {
            // material: the diffuse map on its channel (a texture list would go on units 0..n instead), and the
            // normal and specular maps where the program samples them and the draw has them (else the stock
            // loop leaves an earlier draw's on the unit)
            if (params.mTextureList.size() > 1)
            {
                return;
            }
            const bool normal_map = stock->getTextureChannel(LLShaderMgr::BUMP_MAP) > -1;
            const bool spec_map = stock->getTextureChannel(LLShaderMgr::SPECULAR_MAP) > -1;
            const U64 diffuse = handle_of(params.mTexture.get(), frame);
            const U64 normal = normal_map ? handle_of(params.mNormalMap.get(), frame) : 0;
            const U64 spec = spec_map ? handle_of(params.mSpecularMap.get(), frame) : 0;
            if (!diffuse || (normal_map && !normal) || (spec_map && !spec))
            {
                return;
            }
            sHandles.push_back(diffuse);
            sHandles.push_back(normal);
            sHandles.push_back(spec);
            c.mHandleCount = 3;
            c.mTexMatrix = true;
        }
        else if (params.mTextureList.size() > 1)
        {
            // every texture of the list on its unit, the texture matrix untouched (identity); picked by the
            // vertex's texture index, which buffers without it don't have
            if (params.mTextureList.size() > FS_GDD_ALPHA_MAX_TEXTURES ||
                !(params.mVertexBuffer->getTypeMask() & LLVertexBuffer::MAP_TEXTURE_INDEX))
            {
                return;
            }
            for (const LLPointer<LLViewerTexture>& tex : params.mTextureList)
            {
                const U64 handle = handle_of(tex.get(), frame);
                if (!handle)
                {   // a missing one keeps an earlier draw's texture on its unit on the stock path
                    sHandles.resize(c.mFirstHandle);
                    return;
                }
                sHandles.push_back(handle);
            }
            c.mHandleCount = (U32)params.mTextureList.size();
        }
        else
        {
            // one texture on unit 0, and the texture matrix if there is one (an unbound unit 0 stays stock)
            const U64 handle = handle_of(params.mTexture.get(), frame);
            if (!handle)
            {
                return;
            }
            sHandles.push_back(handle);
            c.mHandleCount = 1;
            c.mTexMatrix = true;
        }

        // the vertex data: the attributes the program reads (the texture index comes with the positions)
        c.mReason = R_ARENA;
        const U32 needed = pass_program(slot).mAttributeMask & FS_GDD_ALPHA_ATTRIBS & ~(U32)LLVertexBuffer::MAP_TEXTURE_INDEX;
        U32 fail = 0;
        const FSGDDArenaEntry* entry = nullptr;
        if ((params.mVertexBuffer->getTypeMask() & needed) != needed ||
            !(entry = arena.find(params.mVertexBuffer.get(), frame, &fail)) ||
            (entry->mTypeMask & needed) != needed ||
            params.mOffset + params.mCount > entry->mNumIndices || params.mEnd >= entry->mNumVerts)
        {
            sHandles.resize(c.mFirstHandle);
            c.mHandleCount = 0;
            return;
        }
        c.mEntry = entry;
        c.mSlot = (S32)slot;
    }

    // Phase two: the command of a candidate kept
    void emit(const Candidate& c, const glm::mat4& proj, const glm::mat4& view)
    {
        LLDrawInfo& params = *c.mParams;
        const U32 slot = (U32)c.mSlot;
        const U32 tex_matrix = c.mTexMatrix ? sMatrices.textureIndex(params.mTextureMatrix.get()) : 0;
        U32 data = 0;
        if (slot_material(slot))
        {
            // the uniforms the stock loop sets for a material draw, and its maps
            Material record = {};
            for (U32 i = 0; i < 4; ++i)
            {
                record.mSpecular[i] = params.mSpecColor.mV[i];
            }
            record.mParams[0] = params.mEnvIntensity;
            record.mParams[1] = sMinimumAlpha;     // the blend mode reads none
            record.mParams[2] = params.mFullbright ? 1.f : 0.f;
            for (U32 i = 0; i < 3; ++i)
            {
                const U64 handle = sHandles[c.mFirstHandle + i];
                record.mTex[i * 2] = (U32)(handle & 0xFFFFFFFFull);
                record.mTex[i * 2 + 1] = (U32)(handle >> 32);
            }
            // consecutive draws mostly share their material
            if (sGroup->mMaterials.empty() || memcmp(&sGroup->mMaterials.back(), &record, sizeof(Material)) != 0)
            {
                sGroup->mMaterials.push_back(record);
            }
            data = (U32)sGroup->mMaterials.size() - 1;
        }
        else
        {
            // the header: the minimum alpha the pass set on the stock program, the texture count; then the handles
            data = (U32)sGroup->mTextures.size();
            U32 cutoff_bits = 0;
            memcpy(&cutoff_bits, &sMinimumAlpha, sizeof(cutoff_bits));
            sGroup->mTextures.push_back({ cutoff_bits, c.mHandleCount });
            for (U32 i = 0; i < c.mHandleCount; ++i)
            {
                const U64 handle = sHandles[c.mFirstHandle + i];
                sGroup->mTextures.push_back({ (U32)(handle & 0xFFFFFFFFull), (U32)(handle >> 32) });
            }
        }

        const U32 command = (U32)sGroup->mCommands.size();
        sGroup->mCommands.push_back({ params.mCount, 1, c.mEntry->mIndex + params.mOffset, (GLint)c.mEntry->mVertex, command });
        sGroup->mRecords.push_back({ sMatrices.modelIndex(params.mModelMatrix, proj, view), tex_matrix, data,
                                     fsGDDWeatherSlotBits(params) }); // the wearer's weather slot in bits 24-29
        sGroup->mCommandSlot.push_back(slot);
        sGroup->mCommandSource.push_back(c.mEntry->mSource);
        sGroup->mCommandParams.push_back(&params);
    }

    // Rigged: every palette the group draws with into the palette buffer, and the offsets into the records
    bool assign_palettes()
    {
        if (!FSSkinPaletteBuffer::place(sGroup->mCommandParams, sGroup->mStockRigged, sGroup->mPaletteOffsets, sGroup->mPaletteGeneration) ||
            sGroup->mPaletteOffsets.size() != sGroup->mRecords.size())
        {
            return false;
        }
        for (size_t c = 0; c < sGroup->mRecords.size(); ++c)
        {
            sGroup->mRecords[c].mSkin = (sGroup->mRecords[c].mSkin & FS_GDD_SKIN_KEPT_BITS) | sGroup->mPaletteOffsets[c]; // the weather slot kept
        }
        return true;
    }

    void unbind_uploads()
    {
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
        glBindBuffer(GL_DRAW_INDIRECT_BUFFER, 0);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        LLVertexBuffer::sGLRenderBuffer = 0;    // or the next setBuffer of the buffer it named skips binding it
    }

    // Turns a group's draw list into commands, records and what they read, on the CPU
    void build_group(GroupBuild& group, const std::vector<LLPointer<LLDrawInfo>>& draws, FSGDDArena& arena, U32 frame,
                     const glm::mat4& proj, const glm::mat4& view)
    {
        sGroup = &group;
        group.mDraws = draws.data();
        group.mDrawCount = draws.size();
        group.mRigged = sPassRigged;
        group.mNoDiscard = sPassNoDiscard;
        group.mSplat = sPassSplat;
        group.mHair = sPassHair;
        group.mAccumulatedOnly = sPassAccumulatedOnly;
        group.mMinimumAlpha = sMinimumAlpha;
        group.mMatrixStore = sMatrices.store();
        group.mMatrixSerial = group.mMatrixStore->mSerial;
        group.mAllAccumulated = true;
        group.mSlots = 0;
        group.mReasons.assign(R_COUNT, 0);
        group.mWhole = false;
        group.mNothing = false;
        group.mGlowFree = true;
        group.mLast = nullptr;
        group.mDrawCommand.assign(draws.size(), -1);

        fsGDDBeginTexturePass();

        // phase one: what each draw would be, in the loop's order (the draws the loop skips have none)
        sCandidates.assign(draws.size(), { nullptr, nullptr, -1, 0, 0, false, R_COUNT });
        sHandles.clear();
        for (size_t i = 0; i < draws.size(); ++i)
        {
            LLDrawInfo* params = draws[i].get();
            if (!params || (bool)params->mAvatar != sPassRigged)
            {   // renderAlpha skips it
                continue;
            }
            // the hybrid OIT's core, prepass, splat, accumulation and WBOIT depth phase: renderAlpha skips the draws they
            // don't take before it gets to the multi-draws, so these don't end a run either
            if (!fsGDDAlphaAccumulated(*params))
            {
                group.mAllAccumulated = false;
                if (sPassAccumulatedOnly)
                {
                    continue;
                }
            }
            sCandidates[i].mParams = params;
            // rigged: the stock loop draws nothing for a draw without avatar, skin or palette yet
            if (sPassRigged && !FSSkinPaletteBuffer::drawable(*params))
            {
                sCandidates[i].mReason = R_UNDRAWABLE;
                continue;
            }
            classify(sCandidates[i], frame, arena);
        }

        // runs: consecutive candidates of one program, a draw the stock loop draws ending them; short ones go stock
        for (size_t i = 0; i < draws.size(); )
        {
            if (sCandidates[i].mSlot < 0)
            {
                ++i;
                continue;
            }
            size_t end = i + 1;
            // the draws the loop skips (another pass's, rigged or not) don't end a run, nothing is drawn for them
            while (end < draws.size() && (sCandidates[end].mSlot == sCandidates[i].mSlot || !sCandidates[end].mParams))
            {
                ++end;
            }
            U32 length = 0;
            for (size_t j = i; j < end; ++j)
            {
                length += sCandidates[j].mSlot >= 0 ? 1 : 0;
            }
            if (sPassRigged && length < FS_GDD_ALPHA_MIN_RUN)
            {
                for (size_t j = i; j < end; ++j)
                {
                    if (sCandidates[j].mSlot >= 0)
                    {
                        sCandidates[j].mSlot = -1;
                        sCandidates[j].mReason = R_SHORT_RUN;
                    }
                }
            }
            i = end;
        }

        // phase two: the commands, in order, so a run's are consecutive
        sGroup->mCommands.clear();
        sGroup->mRecords.clear();
        sGroup->mCommandSlot.clear();
        sGroup->mCommandSource.clear();
        sGroup->mCommandParams.clear();
        sGroup->mTextures.clear();
        sGroup->mMaterials.clear();
        sGroup->mStockRigged.clear();
        bool whole = true;
        for (size_t i = 0; i < draws.size(); ++i)
        {
            const Candidate& c = sCandidates[i];
            if (!c.mParams)
            {
                continue;
            }
            if (c.mSlot < 0)
            {
                if (sPassRigged)
                {
                    sGroup->mStockRigged.push_back(c.mParams);
                }
                const U32 reason = c.mReason < R_COUNT ? c.mReason : (U32)R_PROGRAM;
                ++group.mReasons[reason];
                whole = false;
                continue;
            }
            sGroup->mDrawCommand[i] = (S32)sGroup->mCommands.size();
            whole = whole && (!group.mLast || group.mLast->mAvatar == c.mParams->mAvatar);
            group.mLast = c.mParams;
            group.mGlowFree = group.mGlowFree && (c.mParams->mFSGlowFree || !c.mParams->mVertexBuffer->hasDataType(LLVertexBuffer::TYPE_EMISSIVE));
            emit(c, proj, view);
        }
        group.mWhole = whole && !group.mCommands.empty();
        group.mNothing = whole && group.mCommands.empty();
    }

    void note_reasons(const GroupBuild& group)
    {
        for (U32 r = 0; r < R_COUNT; ++r)
        {
            if (group.mReasons[r])
            {
                note_stock(r, group.mReasons[r]);
            }
        }
    }

    // fsGDDAlphaPrepare's upload, gathered from the groups in it
    std::vector<FSGDDDrawCommand> sStreamCommands;
    std::vector<Record> sStreamRecords;
    std::vector<FSGDDTexEntry> sStreamTextures;
    std::vector<Material> sStreamMaterials;

    void append_to_stream(GroupBuild& g, Stream* stream, U32 frame, U32 cull)
    {
        g.mStream = stream;
        g.mBase = (U32)sStreamCommands.size();
        g.mStreamFrame = frame;
        g.mStreamCull = cull;
        const U32 textures = (U32)sStreamTextures.size();
        const U32 materials = (U32)sStreamMaterials.size();
        const size_t count = g.mCommands.size();
        sStreamCommands.insert(sStreamCommands.end(), g.mCommands.begin(), g.mCommands.end());
        sStreamRecords.insert(sStreamRecords.end(), g.mRecords.begin(), g.mRecords.end());
        for (size_t c = 0; c < count; ++c)
        {
            sStreamCommands[g.mBase + c].mBaseInstance += g.mBase;
            sStreamRecords[g.mBase + c].mData += slot_material(g.mCommandSlot[c]) ? materials : textures;
        }
        sStreamTextures.insert(sStreamTextures.end(), g.mTextures.begin(), g.mTextures.end());
        sStreamMaterials.insert(sStreamMaterials.end(), g.mMaterials.begin(), g.mMaterials.end());
    }

    // Lets go of the builds no pass wanted for a while: they hold draw infos, and through them buffers and textures
    void sweep_kept(U32 frame)
    {
        constexpr U32 IDLE_FRAMES = 8;
        if (frame - sKeptSwept < IDLE_FRAMES)
        {
            return;
        }
        sKeptSwept = frame;
        for (auto it = sKeptGroups.begin(); it != sKeptGroups.end(); )
        {
            auto& builds = it->second;
            builds.erase(std::remove_if(builds.begin(), builds.end(),
                                        [frame](const std::unique_ptr<GroupBuild>& g) { return frame - g->mLastFrame > IDLE_FRAMES; }),
                         builds.end());
            it = builds.empty() ? sKeptGroups.erase(it) : std::next(it);
        }
    }

    // The same draws, in the same order: every one of them is held, so an address can't have become another draw's
    bool same_list(const GroupBuild& g, const std::vector<LLPointer<LLDrawInfo>>& draws)
    {
        const size_t count = draws.size();
        if (g.mHeld.size() != count)
        {
            return false;
        }
        for (size_t i = 0; i < count; ++i)
        {
            if (g.mHeld[i].get() != draws[i].get())
            {
                return false;
            }
        }
        return true;
    }

    // The group of the pass's loop, among those fsGDDAlphaPrepare got ready
    bool begin_prepared(const std::vector<LLPointer<LLDrawInfo>>& draws)
    {
        sGroup = nullptr;
        // the loop skips none of them, so it's the next one; looked for from there in case it ever does
        for (size_t i = sPreparedNext; i < sPrepared.size(); ++i)
        {
            if (sPrepared[i]->mDraws == draws.data())
            {
                sPreparedNext = i + 1;
                sGroup = sPrepared[i];
                note_reasons(*sGroup);
                return !sGroup->mCommands.empty();
            }
        }
        return false;
    }
}

void fsGDDAlphaPrepare(const std::vector<const std::vector<LLPointer<LLDrawInfo>>*>& groups, std::vector<void*>& known)
{
    sPrepared.clear();
    sPreparedNext = 0;
    if (!sPassOn || sPassRigged || groups.empty())
    {
        if (groups.empty())
        {   // nothing transparent in view: the kept builds still go
            sweep_kept(LLFrameTimer::getFrameCount());
        }
        known.clear();
        return;
    }
    known.resize(groups.size(), nullptr);
    LL_RECORD_BLOCK_TIME(FTM_FS_GDD_BUILD);
    LL_RECORD_BLOCK_TIME(FTM_FS_GDD_BUILD_ALPHA);
    LL_PROFILE_ZONE_SCOPED_CATEGORY_DRAWPOOL;

    const U32 frame = LLFrameTimer::getFrameCount();
    const U32 cull = fsGDDCullCount();
    const U64 salt = fsGDDWeatherCacheSalt();
    const glm::mat4 proj = FSReverseZ::rasterProjection(gGL.getProjectionMatrix()); // as LLRender::syncMatrices gives the shaders (FSRenderReverseZ)
    const glm::mat4 view = get_current_modelview();
    sMatrices.begin(proj, view, true);   // texture matrix 0: identity
    const FSGDDMatrixStore* store = sMatrices.store();
    if (sStreamsFrame != frame || sStreamsCull != cull)
    {
        sStreamsFrame = frame;
        sStreamsCull = cull;
        sStreamsUsed = 0;
        sweep_kept(frame);
    }
    if (sStreamsUsed == sStreams.size())
    {
        sStreams.push_back(std::make_unique<Stream>());
    }
    Stream* stream = sStreams[sStreamsUsed].get();
    sStreamCommands.clear();
    sStreamRecords.clear();
    sStreamTextures.clear();
    sStreamMaterials.clear();

    FSGDDBuildScope scope(FS_GDD_BUILDER_ALPHA);
    sArena.beginFrame(frame);
    static std::vector<U32> remap;
    for (size_t n = 0; n < groups.size(); ++n)
    {
        // what an earlier pass of this view had for it, if it's in the uploads and suits this pass
        if (GroupBuild* k = (GroupBuild*)known[n])
        {
            if (k->mStreamFrame == frame && k->mStreamCull == cull && k->mMatrixStore == store && k->mMatrixSerial == store->mSerial &&
                k->mArenaEpoch == sArena.epoch() && k->mWeatherSalt == salt && same_draws(*k))
            {
                ++sStatReused;
                sPrepared.push_back(k);
                continue;
            }
        }
        const std::vector<LLPointer<LLDrawInfo>>& draws = *groups[n];
        scope.addBatches(draws.size());
        std::vector<std::unique_ptr<GroupBuild>>& builds = sKeptGroups[draws.data()];
        GroupBuild* g = nullptr;
        for (size_t i = 0; i < builds.size(); )
        {
            if (!same_list(*builds[i], draws))
            {   // the group was rebuilt: gone for every kind of pass
                builds.erase(builds.begin() + i);
                continue;
            }
            if (same_draws(*builds[i]) && builds[i]->mWeatherSalt == salt)
            {
                g = builds[i].get();
                break;
            }
            ++i;
        }

        const bool uploaded = g && g->mStreamFrame == frame && g->mStreamCull == cull && g->mMatrixStore == store &&
            g->mMatrixSerial == store->mSerial;
        if (uploaded && g->mArenaEpoch == sArena.epoch())
        {   // by an earlier pass of the frame
            ++sStatReused;
        }
        else if (g && g->mKeep && g->mUses.stillThere(sArena, frame))
        {
            ++sStatKept;
            g->mArenaEpoch = sArena.epoch();
            if (!uploaded)
            {
                sMatrices.record(nullptr);
                if (!sMatrices.replay(g->mUses.mMatrices, proj, view, remap))
                {   // the matrices are at other indices this frame
                    for (Record& record : g->mRecords)
                    {
                        record.mMatrix = record.mMatrix < remap.size() ? remap[record.mMatrix] : record.mMatrix;
                        record.mTexMatrix = record.mTexMatrix < remap.size() ? remap[record.mTexMatrix] : record.mTexMatrix;
                    }
                }
                g->mMatrixStore = store;
                g->mMatrixSerial = store->mSerial;
                append_to_stream(*g, stream, frame, cull);
            }
        }
        else
        {
            ++sStatBuilt;
            if (!g)
            {
                builds.push_back(std::make_unique<GroupBuild>());
                g = builds.back().get();
                g->mHeld = draws;
            }
            g->mUses.mTextures.clear();
            g->mUses.mArena.clear();
            g->mUses.mMatrices.clear();
            g->mUses.resetChecks();
            fsGDDRecordTextureUses(&g->mUses.mTextures);
            sMatrices.record(&g->mUses.mMatrices);
            build_group(*g, draws, sArena, frame, proj, view);
            sMatrices.record(nullptr);
            fsGDDRecordTextureUses(nullptr);
            FSGDDMatrixTable::finishUses(g->mUses.mMatrices);
            for (size_t c = 0; c < g->mCommands.size(); ++c)
            {
                g->mUses.mArena.push_back({ g->mCommandParams[c]->mVertexBuffer.get(), (U32)g->mCommands[c].mBaseVertex,
                                            g->mCommands[c].mFirstIndex - g->mCommandParams[c]->mOffset, g->mCommandSource[c] });
            }
            g->mArenaEpoch = sArena.epoch();
            g->mWeatherSalt = salt;
            g->mKeep = !g->mReasons[R_ARENA] && !g->mReasons[R_PROGRAM];
            append_to_stream(*g, stream, frame, cull);
        }
        g->mLastFrame = frame;
        known[n] = g;
        sPrepared.push_back(g);
    }
    sGroup = nullptr;

    if (!sStreamCommands.empty())
    {
        ++sStreamsUsed;
        stream->mIndirectBuffer.upload(GL_DRAW_INDIRECT_BUFFER, sStreamCommands.data(), sStreamCommands.size() * sizeof(FSGDDDrawCommand));
        stream->mRecordBuffer.upload(GL_ARRAY_BUFFER, sStreamRecords.data(), sStreamRecords.size() * sizeof(Record));
        sMatrices.upload();
        stream->mTextureBuffer.upload(GL_SHADER_STORAGE_BUFFER, sStreamTextures.data(), sStreamTextures.size() * sizeof(FSGDDTexEntry));
        stream->mMaterialBuffer.upload(GL_SHADER_STORAGE_BUFFER, sStreamMaterials.data(), sStreamMaterials.size() * sizeof(Material));
        unbind_uploads();
    }
}

bool fsGDDAlphaBeginGroup(const std::vector<LLPointer<LLDrawInfo>>& draws, bool& palettes_moved)
{
    palettes_moved = false;
    if (!sPassOn || draws.empty())
    {
        sGroup = nullptr;
        return false;
    }
    if (!sPassRigged)
    {
        return begin_prepared(draws);
    }
    LL_RECORD_BLOCK_TIME(FTM_FS_GDD_BUILD);
    LL_RECORD_BLOCK_TIME(FTM_FS_GDD_BUILD_ALPHA);
    LL_PROFILE_ZONE_SCOPED_CATEGORY_DRAWPOOL;

    const U32 start_generation = FSSkinPaletteBuffer::generation();
    const U32 frame = LLFrameTimer::getFrameCount();
    FSGDDArena& arena = sRiggedArena;
    const glm::mat4 proj = FSReverseZ::rasterProjection(gGL.getProjectionMatrix()); // as LLRender::syncMatrices gives the shaders (FSRenderReverseZ)
    const glm::mat4 view = get_current_modelview();
    sMatrices.begin(proj, view, true);   // texture matrix 0: identity

    // Built by an earlier pass of the frame? Not across culls: each starts the matrix tables again (snapshot tiles
    // draw several in one frame).
    if (sGroupsFrame != frame || sGroupsCull != fsGDDCullCount())
    {
        sGroupsFrame = frame;
        sGroupsCull = fsGDDCullCount();
        sGroupIndex.clear();
        sGroupsUsed = 0;
    }
    const auto known = sGroupIndex.find(draws.data());
    if (known != sGroupIndex.end() && reusable(*sGroups[known->second], draws, arena))
    {
        sGroup = sGroups[known->second].get();
        note_reasons(*sGroup);
        ++sStatReused;
        return !sGroup->mCommands.empty();
    }
    ++sStatBuilt;
    if (sGroupsUsed == sGroups.size())
    {
        sGroups.push_back(std::make_unique<GroupBuild>());
    }
    sGroupIndex[draws.data()] = (U32)sGroupsUsed;
    GroupBuild& group = *sGroups[sGroupsUsed++];
    group.mStream = &group.mOwnStream;
    group.mBase = 0;

    FSGDDBuildScope scope(FS_GDD_BUILDER_ALPHA);
    scope.addBatches(draws.size());
    arena.beginFrame(frame);
    build_group(group, draws, arena, frame, proj, view);
    note_reasons(group);
    group.mArenaEpoch = arena.epoch();
    group.mPalettesAt = FSSkinPaletteBuffer::generation();
    if (sGroup->mCommands.empty())
    {
        return false;
    }

    if (sPassRigged && !assign_palettes())
    {   // no buffer, or it never held still: the group goes the stock way
        LL_WARNS_ONCE("Rendering") << "GPU-driven alpha: the joint palettes could not be put in the palette buffer; "
                                   << "a rigged alpha group is drawn as before" << LL_ENDL;
        note_stock(R_PALETTES, (U32)sGroup->mCommands.size());
        sGroup->mDrawCommand.assign(draws.size(), -1);
        sGroup->mWhole = false;
        sGroupIndex.erase(draws.data());    // the next pass tries again
        palettes_moved = FSSkinPaletteBuffer::generation() != start_generation;
        return false;
    }
    palettes_moved = FSSkinPaletteBuffer::generation() != start_generation;

    sGroup->mStream->mIndirectBuffer.upload(GL_DRAW_INDIRECT_BUFFER, sGroup->mCommands.data(), sGroup->mCommands.size() * sizeof(FSGDDDrawCommand));
    sGroup->mStream->mRecordBuffer.upload(GL_ARRAY_BUFFER, sGroup->mRecords.data(), sGroup->mRecords.size() * sizeof(Record));
    sMatrices.upload();
    sGroup->mStream->mTextureBuffer.upload(GL_SHADER_STORAGE_BUFFER, sGroup->mTextures.data(), sGroup->mTextures.size() * sizeof(FSGDDTexEntry));
    sGroup->mStream->mMaterialBuffer.upload(GL_SHADER_STORAGE_BUFFER, sGroup->mMaterials.data(), sGroup->mMaterials.size() * sizeof(Material));
    unbind_uploads();
    group.mPalettesAt = sPassRigged ? group.mPaletteGeneration : 0;
    return true;
}

LLDrawInfo* fsGDDAlphaWholeGroup(U32& commands)
{
    if (!sPassOn || !sGroup || !sGroup->mWhole)
    {
        return nullptr;
    }
    commands = (U32)sGroup->mCommands.size();
    return sGroup->mLast;
}

void fsGDDAlphaQueueGroup(const fs_gdd_alpha_bind_t& bind)
{
    const S32 count = sGroup ? (S32)sGroup->mCommands.size() : 0;
    for (S32 command = 0; command < count; ++command)
    {
        fsGDDAlphaQueue(command, bind);
    }
}

bool fsGDDAlphaQueueWhole(size_t index, bool glow_free, const fs_gdd_alpha_bind_t& bind)
{
    if (index >= sPrepared.size() || !(sPrepared[index]->mWhole || sPrepared[index]->mNothing) ||
        (glow_free && !sPrepared[index]->mGlowFree))
    {
        return false;
    }
    sGroup = sPrepared[index];
    sPreparedNext = index + 1;
    fsGDDAlphaQueueGroup(bind);
    return true;
}

S32 fsGDDAlphaCommand(size_t index)
{
    return sGroup && index < sGroup->mDrawCommand.size() ? sGroup->mDrawCommand[index] : -1;
}

void fsGDDAlphaQueue(S32 command, const fs_gdd_alpha_bind_t& bind)
{
    if (!sGroup || command < 0 || (size_t)command >= sGroup->mCommands.size())
    {
        return;
    }
    const S32 slot = (S32)sGroup->mCommandSlot[command];
    const U32 index = sGroup->mBase + (U32)command;
    if (sPendingCount && slot == sPendingSlot && sGroup->mStream == sPendingStream && index == sPendingFirst + sPendingCount &&
        sGroup->mCommandSource[command] == sPendingSource) // FSPerfGeometryStore: one source per multi-draw
    {
        ++sPendingCount;
        return;
    }
    fsGDDAlphaFlush(bind);
    sPendingSlot = slot;
    sPendingStream = sGroup->mStream;
    sPendingFirst = index;
    sPendingSource = sGroup->mCommandSource[command];
    sPendingCount = 1;
}

void fsGDDAlphaFlush(const fs_gdd_alpha_bind_t& bind)
{
    if (!sPendingCount || sPendingSlot < 0 || !sPendingStream)
    {
        sPendingCount = 0;
        return;
    }
    const U32 slot = (U32)sPendingSlot;
    const U32 first = sPendingFirst;
    const U32 count = sPendingCount;
    sPendingSlot = -1;
    sPendingCount = 0;
    LL_PROFILE_ZONE_NAMED_CATEGORY_DRAWPOOL("gdd alpha run");

    Stream& stream = *sPendingStream;
    if (sPassRigged && sGroup && FSSkinPaletteBuffer::generation() != sGroup->mPaletteGeneration)
    {   // the palette buffer was replaced since the group's palettes were placed (not expected: they all were
        // before its loop): place them again, and the records with them
        LL_WARNS_ONCE("Rendering") << "GPU-driven alpha: the palette buffer was replaced mid group" << LL_ENDL;
        if (!assign_palettes())
        {
            LL_WARNS_ONCE("Rendering") << "GPU-driven alpha: the joint palettes could not be placed again; a run of "
                                       << "rigged alpha draws is left out" << LL_ENDL;
            return;
        }
        sGroup->mStream->mRecordBuffer.upload(GL_ARRAY_BUFFER, sGroup->mRecords.data(), sGroup->mRecords.size() * sizeof(Record));
        sGroup->mPalettesAt = sGroup->mPaletteGeneration;
        unbind_uploads();
    }

    const ECopy copy = pass_copy(slot);
    LLGLSLShader& shader = copy != COPY_NONE ? sCopyPrograms[copy][slot_family(slot)] : pass_program(slot);
    // as the stock loop sets it for every one of these draws (plain source-over, also in the hybrid's core, fringe
    // and depth only passes, or the accumulation's and splat's ONE, ONE; the pass's alpha factors)
    gGL.blendFunc(sColorS, sColorD, sAlphaS, sAlphaD);
    bind(shader);
    if (LLGLSLShader::sCurBoundShaderPtr != &shader)
    {
        LL_WARNS_ONCE("Rendering") << "GPU-driven alpha: " << shader.mName << " failed to bind; a run of alpha draws "
                                   << "is left out" << LL_ENDL;
        return;
    }
    LLRenderPass::fsApplyAvatarWeatherView(); // weather: the slots are in the records, the view isn't
    if (slot_family(slot) == F_FULLBRIGHT)
    {   // as the stock loop does when it switches to a fullbright program: the exposure map, if the program reads it
        LLGLSLShader::sFSLazyTextureEnable = true;
        const S32 channel = shader.enableTexture(LLShaderMgr::EXPOSURE_MAP);
        LLGLSLShader::sFSLazyTextureEnable = false;
        if (channel > -1)
        {
            gGL.getTexUnit(channel)->bind(&gPipeline.mExposureMap);
        }
    }
    // What every stock draw syncs before it draws: the light uniforms the forward lighting reads (the program's
    // features ask for them), and the projection the skinned branches read. The model matrices it would set
    // are the records' here.
    gGL.syncMatrices();

    // the inputs; the attributes go into the global vertex array object, never a buffer's own
    LLVertexBuffer::fsUseDefaultVAO();
    sMatrices.bindBase(FS_GDD_ALPHA_MATRIX_BINDING);
    (slot_material(slot) ? stream.mMaterialBuffer : stream.mTextureBuffer).bindBase(GL_SHADER_STORAGE_BUFFER, FS_GDD_ALPHA_DATA_BINDING);
    if (sPassRigged)
    {   // the palette buffer whole; the records hold the offsets
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, FS_GDD_ALPHA_SKIN_BINDING, FSSkinPaletteBuffer::glName());
    }
    stream.mIndirectBuffer.bind(GL_DRAW_INDIRECT_BUFFER);
    const GLuint record = (GLuint)(copy != COPY_NONE ? sCopyRecordAttrib[copy][slot_family(slot)] :
                                          sPassSplat ? sSplatRecordAttrib[slot] : sRecordAttrib[slot]);
    stream.mRecordBuffer.bind(GL_ARRAY_BUFFER);
    glEnableVertexAttribArray(record);
    glVertexAttribIPointer(record, 4, GL_UNSIGNED_INT, sizeof(Record), stream.mRecordBuffer.at(0));
    glVertexAttribDivisor(record, 1);
    // every attribute the program reads (bind_inputs checked the arenas hold them, classify that the draws have
    // them), texture_index included
    FSGDDArena& arena = sPassRigged ? sRiggedArena : sArena;
    arena.bindForDraw(shader.mAttributeMask);

    // FSPerfGeometryStore: the run's source (one per run, fsGDDAlphaQueue); skipped if it can't be bound (not expected)
    if (arena.useSource(sPendingSource))
    {
        glMultiDrawElementsIndirect(GL_TRIANGLES, GL_UNSIGNED_SHORT, stream.mIndirectBuffer.at((size_t)first * sizeof(FSGDDDrawCommand)),
                                    (GLsizei)count, 0);
        sStatDrawn[sPassKind] += count;
        ++sStatCalls[sPassKind];
    }

    // undo the inputs: the program's attribute mask doesn't have the record's location, so LLVertexBuffer
    // expects it off and undivided
    glVertexAttribDivisor(record, 0);
    glDisableVertexAttribArray(record);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, FS_GDD_ALPHA_MATRIX_BINDING, 0);
    if (sPassRigged)
    {
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, FS_GDD_ALPHA_SKIN_BINDING, 0);
    }
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, FS_GDD_ALPHA_DATA_BINDING, 0);  // also unbinds the generic binding
    glBindBuffer(GL_DRAW_INDIRECT_BUFFER, 0);
    LLVertexBuffer::unbind();   // the next setBuffer() binds and sets up its own attributes again
    STOP_GLERROR;
}
