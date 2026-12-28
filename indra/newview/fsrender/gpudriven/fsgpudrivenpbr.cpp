/**
 * @file fsgpudrivenpbr.cpp
 * @brief GPU-driven draws for the deferred GLTF PBR opaque pass (the GPU-driven PBR pass)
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

// The stock deferred PBR opaque pass (LLRenderPass::pushGLTFBatches) costs, for every batch, a vertex buffer
// bind and attribute setup, a model matrix (modelview, modelview projection and normal matrix uniforms), a
// texture matrix when animated, a cull face toggle for double sided materials, a glDrawRangeElements, and on
// every material change four texture binds and a dozen uniforms. genDrawInfo gives every batch its own
// vertex buffer, so nothing there can be merged.
//
// With GPU-driven drawing on, the batches of the pass come out of a vertex arena instead (fsgddarena.h: a GPU
// side copy of the position, normal, tangent, texcoord0 and colour regions and the 16 bit indices of their
// vertex buffers, refreshed when a buffer's content serial changes), and each batch is one 20 byte indirect
// draw command plus a record: which model matrices (in a storage buffer, the exact matrices the stock path
// would have computed, computed the same way), which texture matrix (identity or the animation's), and which
// material (the KHR texture transforms, alpha cutoff, roughness, metallic and emissive factors bind() would
// have set, and with the bindless program the four texture handles). pbropaqueV.glsl and pbropaqueF.glsl
// built with FS_GDD read those in place of their uniforms; everything else in them is the stock code.
//
// The batches are grouped rather than drawn in the stock order (emit_grouped): all bindless batches go out as
// one glMultiDrawElementsIndirect per face culling state, the others (whose textures are bound the stock way,
// LLFetchedGLTFMaterial::bind) as one run per material and face culling state, and after them, drawn by the
// stock code, the batches that can't come from the arena at all (no material, rigged, empty, 32 bit indices,
// buffer mapped or lacking an attribute, arena full or the copy budget used up). In the stock order the
// batches without handles (media, textures waiting for their options), the stock fallbacks and the double
// sided ones are spread through a busy pass and cut it into thousands of runs, each a multi-draw, a program
// switch or four texture binds. The depth test decides what a G-buffer pass leaves, so only where two surfaces
// have exactly the same depth can a different one win than in the stock order.
//
// Bindless textures: a texture with a handle is immutable (no glTexImage, no glTexParameter). The handles are
// made with glGetTextureSamplerHandleARB and a sampler object of our own per texture, set up as LLTexUnit
// would set up the texture (filter, mipmaps, wrap, anisotropy). Before LLImageGL or LLTexUnit respecify a
// texture or change its parameters they call LLImageGL::sFSTextureUnlock, which makes its handles non
// resident and deletes its samplers, which deletes the handles and makes the texture mutable again (checked
// once per GL context: if a driver keeps the texture immutable, bindless is not used). Handles are looked up
// by the texture's current GL name every pass, so a reallocated texture (a new name) gets a new handle. Making
// a handle needs the GL thread, so while FSRenderThread records, a missing handle is queued (the batch takes
// bound textures this time, unless the image's previous texture still has a handle: see previous_handle), the
// queued ones are made together on the render thread at the next frame's first lookup without waiting for it,
// and filed at a later frame's first lookup once made. Only fetched textures (any channel count) that are
// complete, uncompressed, not waiting for their options to be applied, and not media get handles; a batch with
// any other texture is drawn with bound textures. Why lookups found no handle is in the 10 s stats line.
//
// FSPerfGPUDrivenPBRVerify: after the pass, the batches it drew from the arena are drawn again the stock way
// with colour and depth writes off and depth test GL_LESS under a GL_SAMPLES_PASSED query: a sample passes
// only where the stock geometry is nearer than what the multi-draws left, which is logged. It also reads back
// a couple of arena entries per pass and compares them with their vertex buffers, checks for GL errors, and
// logs statistics every 10 seconds (FSPerfGPUDrivenPBRStats logs only the statistics).
//
// Rigged (with the palette buffer, fsskinpalettebuffer.h): the rigged opaque passes
// (PASS_GLTF_PBR_RIGGED, PASS_GLTF_PBR_ALPHA_MASK_RIGGED: LLRenderPass::pushRiggedGLTFBatches with the skinned
// variant of gDeferredPBROpaqueProgram bound) the same way, both with bound textures and bindless, as in the
// legacy material passes (fsgpudrivenmaterials.cpp). The skinned programs are built from the stock skinned
// one with FS_GDD (and FS_GDD_BINDLESS) and LLShaderFeatures::mFSGDDSkinning, which links the copy of
// objectSkinV.glsl built with FS_GDD_RIGGED. Their batches come from a second arena that also holds the joint
// weights, and each record names (its w, Record::mSkin) where the batch's palette starts in this frame's
// palette buffer, which the pass binds whole as a storage buffer: the palette the stock loop would bind, the
// same floats the stock programs read through FSSkinPalette, read by the same skinning code. The skinned
// branch of pbropaqueV.glsl projects with the projection_matrix uniform, which only gGL.syncMatrices sets: it
// runs before the multi-draws. A batch without avatar, skin or palette yet is skipped, as the stock loop skips
// it. All palettes of the pass go into the buffer before it draws (FSSkinPaletteBuffer::place), the stock
// fallbacks' too; should the buffer still be replaced mid pass, the multi-draws left are drawn the stock way.

#include "llviewerprecompiledheaders.h"

#include "fsrender/gpudriven/fsgpudrivenpbr.h"
#include "fsreversez.h"

#include "fsgeometrystore.h"
#include "fsglretire.h"
#include "fsglstream.h"

#include "fsrender/gpudriven/fsgddarena.h"
#include "fsrender/gpudriven/fsgddcommon.h"
#include "fsrender/gpudriven/fsgpudrivenmaterials.h"
#include "fsrender/geometry/fsskinpalettebuffer.h"

#include "llappviewer.h"
#include "lldrawpool.h"
#include "llfetchedgltfmaterial.h"
#include "llframetimer.h"
#include "llgl.h"
#include "llglslshader.h"
#include "llimagegl.h"
#include "llrender.h"
#include "llspatialpartition.h"
#include "llthread.h"
#include "llvertexbuffer.h"
#include "llviewercontrol.h"
#include "llviewershadermgr.h"
#include "llviewertexture.h"
#include "llvoavatar.h"
#include "pipeline.h"

#include <atomic>
#include <cstring>
#include <memory>
#include <sstream>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <vector>

#if defined(GL_ARB_bindless_texture) && !LL_DARWIN
#define FS_GDD_BINDLESS_API 1
#else
#define FS_GDD_BINDLESS_API 0
#endif

LLGLSLShader gFSGDDPBRProgram;
LLGLSLShader gFSGDDPBRBindlessProgram;

extern bool gCubeSnapshot;  // the build cache: the reflection probe faces' passes are kept apart

namespace
{
    constexpr GLuint FS_GDD_PBR_MATRIX_BINDING = 5;     // shader storage binding of FSGDDPBRMatrices
    constexpr GLuint FS_GDD_PBR_MATERIAL_BINDING = 6;   // and of FSGDDPBRMaterials
    constexpr GLuint FS_GDD_PBR_SKIN_BINDING = 7;       // and of FSGDDSkinPalettes (objectSkinV.glsl, rigged)
    constexpr U32 FS_GDD_PBR_RIGGED = 2;                // program index bit of the rigged programs (bit 0: bindless)
    constexpr U32 FS_GDD_PBR_PROGRAMS = 4;
    constexpr U32 FS_GDD_PBR_ATTRIBS = LLVertexBuffer::MAP_VERTEX | LLVertexBuffer::MAP_NORMAL | LLVertexBuffer::MAP_TANGENT |
                                       LLVertexBuffer::MAP_TEXCOORD0 | LLVertexBuffer::MAP_COLOR;
    constexpr U32 FS_GDD_HANDLE_IDLE_FRAMES = 300;      // frames a handle may go unused before it is made non resident
    constexpr U32 FS_GDD_HANDLE_DROP_FRAMES = 1800;     // and before it is deleted
    constexpr U32 FS_GDD_HANDLE_RETRY_FRAMES = 60;      // frames before a texture/sampler pair that got no handle is tried again
    constexpr U32 FS_GDD_HANDLE_REFRESH_FRAMES = 32;    // frames a texture's cached handle stands before the table is asked again
    // frames after a texture last had a handle of its own (asked again every FS_GDD_HANDLE_REFRESH_FRAMES) that its
    // previous texture's handle may stand in while the new one is made (a frame or two)
    constexpr U32 FS_GDD_PREVIOUS_HANDLE_FRAMES = FS_GDD_HANDLE_REFRESH_FRAMES + 8;
    static_assert(FS_GDD_HANDLE_REFRESH_FRAMES < FS_GDD_HANDLE_IDLE_FRAMES / 4, "a handle in use must never look idle to the sweep");

    // everything pbropaqueV.glsl reads, an eighth of the arena's size limit for indices
    FSGDDArena sArena("GPU-driven PBR arena",
                      { LLVertexBuffer::TYPE_VERTEX, LLVertexBuffer::TYPE_NORMAL, LLVertexBuffer::TYPE_TANGENT,
                        LLVertexBuffer::TYPE_TEXCOORD0, LLVertexBuffer::TYPE_COLOR },
                      1024, 8);
    // Rigged: the same plus the joint weights, for the rigged passes, so rigged buffers neither
    // crowd the static ones out nor make every vertex of the first arena carry weights. The same size limit, its own.
    FSGDDArena sRiggedArena("GPU-driven rigged PBR arena",
                            { LLVertexBuffer::TYPE_VERTEX, LLVertexBuffer::TYPE_NORMAL, LLVertexBuffer::TYPE_TANGENT,
                              LLVertexBuffer::TYPE_TEXCOORD0, LLVertexBuffer::TYPE_COLOR, LLVertexBuffer::TYPE_WEIGHT4 },
                            1024, 8);

    struct Record       // fs_gdd_draw
    {
        U32 mMatrix;    // modelview; modelview projection and normal matrix follow
        U32 mTexMatrix;
        U32 mMaterial;
        U32 mSkin;      // rigged: the palette's first vec4 in the palette buffer (FSSkinPaletteBuffer::place)
    };

    struct Material     // FSGDDMaterial, std430
    {
        F32 mTransform[8][4];
        F32 mFactors[4];
        F32 mEmissive[4];
        U32 mTex[8];
    };
    static_assert(sizeof(Material) == 192, "FSGDDMaterial layout");

    enum EOpKind : U8
    {
        OP_BINDLESS = 0,    // gFSGDDPBRBindlessProgram
        OP_BOUND,           // gFSGDDPBRProgram, the material's textures bound
        OP_STOCK            // gDeferredPBROpaqueProgram, LLRenderPass::pushGLTFBatch
    };

    struct Op
    {
        EOpKind mKind;
        bool mDoubleSided;
        U32 mFirst;                     // first command
        U32 mCount;                     // commands
        LLFetchedGLTFMaterial* mMat;    // OP_BOUND
        LLViewerTexture* mTex;          // OP_BOUND: media override
        LLDrawInfo* mParams;            // OP_STOCK
        U32 mSource = 0;                // FSPerfGeometryStore: where its commands' vertices are (FSGDDArenaEntry::mSource)
    };

    // why a batch went the stock way, or (bindless on) with bound textures
    enum EReason
    {
        R_NO_MATERIAL = 0,
        R_RIGGED,
        R_EMPTY,
        R_RANGE,
        R_ARENA,                        // + FSGDDArena::EFail
        R_BOUND_MEDIA = R_ARENA + FSGDDArena::FAIL_COUNT,
        R_BOUND_TEXTURE,
        R_COUNT
    };
    const char* reason_name(U32 reason)
    {
        static const char* names[] = { "no material", "rigged", "empty", "index range" };
        if (reason < R_ARENA)
        {
            return names[reason];
        }
        if (reason < R_BOUND_MEDIA)
        {
            return FSGDDArena::failName(reason - R_ARENA);
        }
        return reason == R_BOUND_MEDIA ? "media (bound textures)" : "texture without handle (bound textures)";
    }

    FSGDDBuffer sIndirectBuffer;
    FSGDDBuffer sRecordBuffer;
    FSGDDBuffer sMaterialBuffer;
    GLuint sQuery = 0;
    GLint sRecordAttrib[FS_GDD_PBR_PROGRAMS] = { -1, -1, -1, -1 };  // location of fs_gdd_draw, by program()
    S32 sInputsReady[FS_GDD_PBR_PROGRAMS] = {};                     // bind_inputs done: 0 not yet, 1 yes, -1 failed
    LLGLSLShader sRiggedProgram;            // the skinned gFSGDDPBRProgram
    LLGLSLShader sRiggedBindlessProgram;    // and gFSGDDPBRBindlessProgram
    // the pass being drawn: rigged, its stock program (gDeferredPBROpaqueProgram or its skinned variant), its arena
    bool sRiggedPass = false;
    LLGLSLShader* sStockProgram = &gDeferredPBROpaqueProgram;
    FSGDDArena* sPassArena = &sArena;
    // rigged pass: the batches drawn the stock way (their palettes go into the buffer too), the palette
    // offsets' generation (FSSkinPaletteBuffer)
    std::vector<LLDrawInfo*> sStockRigged;
    std::vector<U32> sPaletteOffsets;
    U32 sPaletteGeneration = 0;

    FSGDDMatrixTable sMatrices;

    // The build cache: per material record, the material it was made from, and what of it the build
    // used besides the record (its face culling, whether it got handles)
    struct MaterialSource
    {
        LLFetchedGLTFMaterial* mMat;    // held by a draw info the kept pass holds
        bool mDoubleSided;
        bool mBindless;
        U32 mCheckedFrame = 0;          // a kept pass's: when its record was last made again and found the same
    };

    // What a build makes of a pass besides the buffers: its ops, commands, records, materials
    struct PassLists
    {
        std::vector<Op> mOps;
        std::vector<FSGDDDrawCommand> mCommands;
        std::vector<Record> mRecords;
        std::vector<Material> mMaterials;
        std::vector<MaterialSource> mSources;   // per material: the build cache
        std::vector<LLDrawInfo*> mParams;       // per command: its batch (verify, and the stock fallback)

        void swap(PassLists& other)
        {
            mOps.swap(other.mOps);
            mCommands.swap(other.mCommands);
            mRecords.swap(other.mRecords);
            mMaterials.swap(other.mMaterials);
            mSources.swap(other.mSources);
            mParams.swap(other.mParams);
        }
    };
    // The build writes its lists here (the names below); keep() trades them with a kept pass's
    PassLists sBuild;
    std::vector<Op>& sOps = sBuild.mOps;
    std::vector<FSGDDDrawCommand>& sCommands = sBuild.mCommands;
    std::vector<Record>& sRecords = sBuild.mRecords;
    std::vector<Material>& sMaterials = sBuild.mMaterials;
    std::vector<MaterialSource>& sMaterialSources = sBuild.mSources;
    std::vector<LLDrawInfo*>& sCommandParams = sBuild.mParams;
    // The lists of the pass being drawn: sBuild, or with the build cache a kept pass's, used where it is
    PassLists* sCur = &sBuild;

    // The buffers the pass being drawn reads (the ones above, or with the build cache a kept pass's), and
    // which of them execute uploads to
    enum EUpload
    {
        UPLOAD_COMMANDS = 1,
        UPLOAD_RECORDS = 2,
        UPLOAD_MATERIALS = 4,
        UPLOAD_ALL = 7
    };
    FSGDDBuffer* sCurIndirect = &sIndirectBuffer;
    FSGDDBuffer* sCurRecords = &sRecordBuffer;
    FSGDDBuffer* sCurMaterials = &sMaterialBuffer;
    U32 sUploads = UPLOAD_ALL;

    // The build cache: the kept passes (static passes only), and by their slot what the build made besides
    // the buffers
    // Room for the main view's passes and each reflection probe face's (cube_face_key): a probe's irradiance pass
    // draws its six faces, its radiance pass the same six again from the sixth frame on, so a face's kept pass is
    // held for 16 frames unused, and the realtime and mirror probes' faces come round every frame or two.
    constexpr U32 FS_GDD_PBR_KEPT = 48;
    FSGDDBuildCache sCache(FS_GDD_BUILDER_PBR, FS_GDD_PBR_KEPT, 16);

    // A reflection probe face's view: its rotation one of the six cube face directions (entries 0 or 1 either way).
    // Its bits then key the face's kept pass (above the type's flags), so each face keeps its own. Any other view in
    // a cube snapshot (the planar mirror's, which follows the camera) isn't kept: a new key every frame would only
    // push the faces' kept passes out. 0: not a face's view.
    U64 cube_face_key(const glm::mat4& view)
    {
        for (int c = 0; c < 3; ++c)
        {
            for (int r = 0; r < 3; ++r)
            {
                const F32 a = fabsf(view[c][r]);
                if (a > 1e-4f && fabsf(a - 1.f) > 1e-4f)
                {
                    return 0;
                }
            }
        }
        const U64 hash = FSGDDBuildCache::hash((const uintptr_t*)&view[0][0], sizeof(glm::mat4) / sizeof(uintptr_t));
        return ((hash & 0xFFFFFFull) << 8) | 0x80; // never 0
    }
    struct Kept
    {
        PassLists mLists;
        U32 mCheckedEpoch = 0;          // the handle table's epoch when every material was last found the same
        // The arena check: when every arena entry was last found where it was, the arena's epoch and the
        // geometry store's releases then, and whether every entry is a store view (FSPerfGeometryStore)
        U32 mArenaCheckedFrame = 0;
        U32 mArenaEpoch = 0;
        U32 mStoreReleases = 0;
        bool mAllStore = false;
    };
    std::vector<Kept> sKept(FS_GDD_PBR_KEPT);   // never resized: sCur may point into it
    U32 sBuildEpoch = 0;                // the handle table's epoch when the pass being built started
    U32 sBuildArenaEpoch = 0;           // and the arena's, and the geometry store's releases
    U32 sBuildStoreReleases = 0;
    // what a build that may be kept looked up, and whether it may be
    std::vector<FSGDDArenaUse> sArenaUses;
    std::vector<FSGDDMatrixUse> sMatrixUses;
    bool sKeepable = false;
    std::vector<U32> sRemap;

    struct MaterialInfo
    {
        U32 mIndex;
        bool mBindless;
    };
    U32 sMaterialPass = 1;  // the pass being built; materials remember their record by it (mFSGDDPass)

    // stats, every 10 seconds with FSPerfGPUDrivenPBRVerify or FSPerfGPUDrivenPBRStats
    U64 sStatBatches = 0;
    U64 sStatBindless = 0;
    U64 sStatBound = 0;
    U64 sStatCalls = 0;
    U64 sStatSwitches = 0;
    U64 sStatPasses = 0;
    U64 sStatReasons[R_COUNT] = {};
    U64 sStatMismatches = 0;

    // which: bit 0 bindless, bit 1 rigged (FS_GDD_PBR_RIGGED)
    LLGLSLShader& program(U32 which)
    {
        static LLGLSLShader* const programs[FS_GDD_PBR_PROGRAMS] = { &gFSGDDPBRProgram, &gFSGDDPBRBindlessProgram,
                                                                     &sRiggedProgram, &sRiggedBindlessProgram };
        return *programs[which & 3];
    }
}

//-----------------------------------------------------------------------------
// Bindless texture handles

namespace
{
#if FS_GDD_BINDLESS_API
    PFNGLGETTEXTURESAMPLERHANDLEARBPROC sGetTextureSamplerHandle = nullptr;
    PFNGLMAKETEXTUREHANDLERESIDENTARBPROC sMakeResident = nullptr;
    PFNGLMAKETEXTUREHANDLENONRESIDENTARBPROC sMakeNonResident = nullptr;

    // The bindless entry points are loaded here, not through llglheaders.h, so FSRenderThread's
    // GL command stream doesn't proxy them: run them where the context is, in stream order
    // (runSync and recordCall call them directly when the stream isn't recording). Residency
    // changes return nothing, so they are recorded rather than waited for.
    GLuint64 fsGetHandle(GLuint texture, GLuint sampler)
    {
        GLuint64 handle = 0;
        FSGLStream::runSync([&]() { handle = sGetTextureSamplerHandle(texture, sampler); });
        return handle;
    }

    void fsMakeResidentNow(U64 handle)
    {
        sMakeResident((GLuint64)handle);
    }

    void fsMakeNonResidentNow(U64 handle)
    {
        sMakeNonResident((GLuint64)handle);
    }

    void fsMakeResident(GLuint64 handle)
    {
        FSGLStream::recordCall(&fsMakeResidentNow, (U64)handle);
    }

    void fsMakeNonResident(GLuint64 handle)
    {
        FSGLStream::recordCall(&fsMakeNonResidentNow, (U64)handle);
    }
#endif

    struct SamplerState
    {
        GLint mMag = GL_LINEAR;
        GLint mMin = GL_LINEAR;
        GLint mWrap = GL_REPEAT;
        F32 mAniso = 0.f;               // 0: not set (no anisotropic filtering support)

        bool operator==(const SamplerState& rhs) const
        {
            return mMag == rhs.mMag && mMin == rhs.mMin && mWrap == rhs.mWrap && mAniso == rhs.mAniso;
        }
    };

    struct HandleSlot
    {
        SamplerState mState;
        GLuint mSampler = 0;
        GLuint64 mHandle = 0;           // 0: the driver gave none at mLastFrame (no sampler then), tried again later
        bool mResident = false;
        U32 mLastFrame = 0;
        const LLImageGL* mOwner = nullptr;  // the image the handle was made for (compared, never used)
    };

    // A handle wanted while the render thread records: made with the others at the next frame's first lookup
    struct HandleRequest
    {
        LLPointer<LLViewerTexture> mTex;
        U32 mName;
        SamplerState mState;
        GLuint mSampler;                // while being made
    };

    std::mutex sHandleMutex;                                    // the hook may come from the texture thread
    std::unordered_map<U32, std::vector<HandleSlot>> sHandles;  // by texture GL name
    std::atomic<U32> sHandleTextures{ 0 };                      // sHandles.size() + sHandleQueue.size(), for the hook's fast path
    std::unordered_map<U32, std::vector<HandleRequest>> sHandleQueue;   // by texture GL name; changed on the main thread only
    U32 sHandleQueueFrame = 0;                                  // the frame the queue was last worked off

    // Handles being made on the render thread (FSGLStream::recordCall, in stream order, no wait), taken in at
    // a later frame's first lookup. The main thread owns a batch; the render thread only fills mHandles and
    // then sets mDone. A request unlocked meanwhile is cancelled and its sampler deleted right away, which in
    // stream order comes after its handle was made, so the texture is mutable again before it is changed.
    struct HandleBatch
    {
        std::vector<HandleRequest> mRequests;
        std::vector<GLuint64> mHandles;
        std::vector<U8> mCancelled;                             // main thread
        std::atomic<bool> mDone{ false };
    };
    std::vector<HandleBatch*> sHandleBatches;                   // oldest first; sHandleMutex held
    std::unordered_map<U32, std::vector<SamplerState>> sHandlesInFlight;    // by texture GL name; sHandleMutex held
    U32 sResident = 0;
    U32 sStatHandlesMade = 0;
    U32 sStatHandleFailures = 0;
    U32 sStatUnlocks = 0;
    // Why texture_handle gave no handle (per lookup: the GDD passes look a texture up once per pass), and how
    // often the handle of the image's previous texture stood in while its new one was being made
    enum ENoHandle : U32
    {
        NH_NOT_FETCHED = 0,     // not a fetched (or LOD) texture
        NH_NOT_LOADED,          // no GL texture yet
        NH_NOT_2D,
        NH_OPTIONS,             // its filtering and wrapping not applied yet (at its next stock bind)
        NH_MOVED,               // moved off a locked texture by a partial update a short while ago
        NH_COMPRESSED,
        NH_FAILED,              // the driver gave none; tried again later
        NH_PENDING,             // being made (asked for this frame or the last)
        NH_COUNT
    };
    U32 sStatNoHandle[NH_COUNT] = {};
    U32 sStatPreviousHandle = 0;
    S32 sBindlessTested = 0;                                    // 0 not yet, 1 works, -1 doesn't
    U32 sLastHandleSweep = 0;
    // Moves on whenever a handle stops being usable (dropped, or made non resident): the kept passes then check
    // all they hold again. Main thread only.
    U32 sHandleEpoch = 1;
    // The same for one texture, by its GL name (names that share an entry only cost each other a lookup), which
    // invalidates the handle the texture remembers (LLViewerTexture::mFSGDDCacheHandle) and the records of the
    // materials that use it. While the camera moves, textures change size every frame; with the one epoch for them
    // all, each such change had every texture of every material looked up again. Main thread only.
    constexpr U32 FS_GDD_NAME_EPOCHS = 65536;
    U32 sNameEpochs[FS_GDD_NAME_EPOCHS] = {};

    U32& name_epoch(U32 name)
    {
        return sNameEpochs[name & (FS_GDD_NAME_EPOCHS - 1)];
    }
    static_assert(sizeof(SamplerState) == sizeof(LLViewerTexture::mFSGDDCacheState), "cache layout");

    // As LLTexUnit::setTextureAddressModeFast and setTextureFilteringOptionFast would set the texture up.
    SamplerState sampler_state(const LLImageGL* gl)
    {
        SamplerState state;
        const LLTexUnit::eTextureFilterOptions option = gl->getFilteringOption();
        const bool mips = gl->getFSHasMipMaps();
        state.mMag = option == LLTexUnit::TFO_POINT ? GL_NEAREST : GL_LINEAR;
        if (option >= LLTexUnit::TFO_TRILINEAR && mips)
        {
            state.mMin = GL_LINEAR_MIPMAP_LINEAR;
        }
        else if (option >= LLTexUnit::TFO_BILINEAR)
        {
            state.mMin = mips ? GL_LINEAR_MIPMAP_NEAREST : GL_LINEAR;
        }
        else
        {
            state.mMin = mips ? GL_NEAREST_MIPMAP_NEAREST : GL_NEAREST;
        }
        static const GLint wrap[] = { GL_REPEAT, GL_MIRRORED_REPEAT, GL_CLAMP_TO_EDGE };
        const U32 mode = (U32)gl->getAddressMode();
        state.mWrap = mode < 3 ? wrap[mode] : GL_REPEAT;
        if (gGLManager.mHasAnisotropic)
        {
            state.mAniso = (option == LLTexUnit::TFO_ANISOTROPIC && LLRender::sAnisotropicFilteringLevel > 1.f)
                               ? llclamp(LLRender::sAnisotropicFilteringLevel, 1.f, gGLManager.mMaxAnisotropy)
                               : 1.f;
        }
        return state;
    }

    // Drops every handle of a texture: no lookup finds them from now on, and they are retired (FSGLRetire):
    // made non resident and their samplers deleted (which deletes the handles) once the GPU has finished the
    // frames already recorded, which may sample them. Releasing them right away made the GPU read through a
    // handle that was gone. name: the texture's. sHandleMutex held, main thread.
    void drop_slots(U32 name, std::vector<HandleSlot>& slots)
    {
        ++sHandleEpoch;
        ++name_epoch(name);
#if FS_GDD_BINDLESS_API
        for (HandleSlot& slot : slots)
        {
            if (slot.mResident)
            {
                --sResident;
            }
            FSGLRetire::retireHandle(slot.mHandle, slot.mResident, slot.mSampler);
        }
#endif
        slots.clear();
    }

    // A texture locked for a handle it didn't get (the driver gave none, or the request was dropped) and that has
    // no other handle: unlocked, so its next change goes ahead in place instead of moving it to a copy (and,
    // for a partial update, keeping it without a handle for a while). sHandleMutex held, main thread.
    void release_unused_lock(U32 name)
    {
        if (sHandlesInFlight.count(name))
        {
            return;
        }
        auto it = sHandles.find(name);
        if (it != sHandles.end())
        {
            for (const HandleSlot& slot : it->second)
            {
                if (slot.mHandle)
                {
                    return;
                }
            }
        }
        LLImageGL::fsReleaseLock(name);
    }

    // sHandleMutex held
    void update_handle_count()
    {
        sHandleTextures.store((U32)(sHandles.size() + sHandleQueue.size() + sHandlesInFlight.size()), std::memory_order_relaxed);
    }

    // sHandleMutex held
    bool handle_in_flight(U32 name, const SamplerState& state)
    {
        auto it = sHandlesInFlight.find(name);
        if (it == sHandlesInFlight.end())
        {
            return false;
        }
        for (const SamplerState& in_flight : it->second)
        {
            if (in_flight == state)
            {
                return true;
            }
        }
        return false;
    }

    // sHandleMutex held
    void forget_in_flight(U32 name, const SamplerState& state)
    {
        auto it = sHandlesInFlight.find(name);
        if (it == sHandlesInFlight.end())
        {
            return;
        }
        std::vector<SamplerState>& states = it->second;
        for (size_t i = 0; i < states.size(); ++i)
        {
            if (states[i] == state)
            {
                states.erase(states.begin() + i);
                break;
            }
        }
        if (states.empty())
        {
            sHandlesInFlight.erase(it);
        }
    }

    // Cancels the requests of tex_name (of every texture with 0) still being made: their samplers are
    // deleted, which deletes the handles once made. sHandleMutex held, main thread.
    void cancel_in_flight(U32 tex_name)
    {
#if FS_GDD_BINDLESS_API
        if (sHandlesInFlight.empty())
        {
            return;
        }
        for (HandleBatch* batch : sHandleBatches)
        {
            for (size_t i = 0; i < batch->mRequests.size(); ++i)
            {
                HandleRequest& request = batch->mRequests[i];
                if (batch->mCancelled[i] || (tex_name && request.mName != tex_name))
                {
                    continue;
                }
                batch->mCancelled[i] = 1;
                glDeleteSamplers(1, &request.mSampler);
                forget_in_flight(request.mName, request.mState);
            }
        }
#endif
    }

    // LLImageGL::sFSTextureUnlock: tex_name is about to be respecified or get new parameters.
    void unlock_texture(U32 tex_name)
    {
        if (!sHandleTextures.load(std::memory_order_relaxed))
        {
            return;
        }
        // Released after the lock: dropping the last reference to a texture deletes it, which comes back here
        std::vector<HandleRequest> dropped;
        std::lock_guard<std::mutex> lock(sHandleMutex);
        auto it = sHandles.find(tex_name);
        if (!on_main_thread())
        {   // handles are only made for textures the main thread owns; the texture thread works on new names
            // (and a queued request, which holds a texture reference, is checked again before its handle is made)
            if (it != sHandles.end())
            {
                LL_WARNS_ONCE("Rendering") << "GPU-driven bindless textures: texture " << tex_name
                                           << " with bindless handles changed off the main thread" << LL_ENDL;
            }
            return;
        }
        auto queued = sHandleQueue.find(tex_name);
        if (queued != sHandleQueue.end())
        {   // respecified or deleted before its handle was made
            dropped.swap(queued->second);
            sHandleQueue.erase(queued);
            update_handle_count();
        }
        if (sHandlesInFlight.count(tex_name))
        {   // respecified or deleted while its handle is being made
            cancel_in_flight(tex_name);
            update_handle_count();
        }
        if (it == sHandles.end())
        {
            return;
        }
        drop_slots(tex_name, it->second);
        sHandles.erase(it);
        update_handle_count();
        ++sStatUnlocks;
    }

    void release_handles()
    {
        std::unordered_map<U32, std::vector<HandleRequest>> queue;  // released after the lock (unlock_texture)
        std::vector<std::unique_ptr<HandleBatch>> finished;         // as queue
        std::lock_guard<std::mutex> lock(sHandleMutex);
        ++sHandleEpoch;     // no texture's cached handle stands after this
        for (U32& epoch : sNameEpochs)
        {
            ++epoch;
        }
        queue.swap(sHandleQueue);
        cancel_in_flight(0);
        for (auto it = sHandleBatches.begin(); it != sHandleBatches.end(); )
        {   // a batch the render thread hasn't got to yet stays until it has
            if ((*it)->mDone.load(std::memory_order_acquire))
            {
                finished.emplace_back(*it);
                it = sHandleBatches.erase(it);
            }
            else
            {
                ++it;
            }
        }
        for (auto& texture : sHandles)
        {
            drop_slots(texture.first, texture.second);
        }
        sHandles.clear();
        sHandleTextures.store(0, std::memory_order_relaxed);
        sResident = 0;
        // Rare (shader reloads, the GL going away): wait for the GPU in stream order and release them all now
        FSGLRetire::finish();
    }

    // Once per GL context: can a texture/sampler handle be made, used and released without a GL error?
    bool bindless_self_test()
    {
#if FS_GDD_BINDLESS_API
        sGetTextureSamplerHandle = (PFNGLGETTEXTURESAMPLERHANDLEARBPROC)gGLManager.mFSBindlessProcs[0];
        sMakeResident = (PFNGLMAKETEXTUREHANDLERESIDENTARBPROC)gGLManager.mFSBindlessProcs[1];
        sMakeNonResident = (PFNGLMAKETEXTUREHANDLENONRESIDENTARBPROC)gGLManager.mFSBindlessProcs[2];
        if (!sGetTextureSamplerHandle || !sMakeResident || !sMakeNonResident)
        {
            return false;
        }
        for (U32 i = 0; i < 16 && glGetError() != GL_NO_ERROR; ++i)
        {
        }

        GLint previous = 0;
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &previous);
        GLuint tex = 0;
        glGenTextures(1, &tex);
        glBindTexture(GL_TEXTURE_2D, tex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 4, 4, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        GLuint sampler = 0;
        glGenSamplers(1, &sampler);
        glSamplerParameteri(sampler, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        const GLuint64 handle = fsGetHandle(tex, sampler);
        // Which step failed, with its GL error, logged below where it isn't filtered out.
        // Textures stay immutable once they had a handle (LLImageGL moves to a copy before changing one),
        // so only making, using and releasing handles is tested.
        const char* failed_step = nullptr;
        GLenum failed_error = glGetError();
        bool ok = handle != 0 && failed_error == GL_NO_ERROR;
        if (!ok)
        {
            failed_step = "making the handle";
        }
        else
        {
            fsMakeResident(handle);
            fsMakeNonResident(handle);
            glDeleteSamplers(1, &sampler);
            sampler = 0;
            failed_error = glGetError();
            if (failed_error != GL_NO_ERROR)
            {
                failed_step = "residency or deleting the sampler";
            }
            ok = !failed_step;
        }
        if (failed_step)
        {
            LL_WARNS("Rendering") << "Bindless texture self test failed at " << failed_step << " (GL error 0x"
                                  << std::hex << failed_error << std::dec << ", handle " << handle
                                  << "); GPU-driven passes bind textures instead. Driver: " << gGLManager.mDriverVersionVendorString
                                  << LL_ENDL;
        }
        else
        {
            LL_INFOS("Rendering") << "Bindless texture self test passed" << LL_ENDL;
            FSGLRetire::setNonResidentFunc(&fsMakeNonResidentNow); // retired handles go non resident through it
        }
        if (sampler)
        {
            glDeleteSamplers(1, &sampler);
        }
        glBindTexture(GL_TEXTURE_2D, previous);
        glDeleteTextures(1, &tex);
        for (U32 i = 0; i < 16 && glGetError() != GL_NO_ERROR; ++i)
        {
        }
        gGL.invalidateFastBinds();
        return ok;
#else
        return false;
#endif
    }

#if FS_GDD_BINDLESS_API
    // A sampler set up as state; recorded, no wait
    GLuint make_sampler(const SamplerState& state)
    {
        GLuint sampler = 0;
        glGenSamplers(1, &sampler);
        glSamplerParameteri(sampler, GL_TEXTURE_MAG_FILTER, state.mMag);
        glSamplerParameteri(sampler, GL_TEXTURE_MIN_FILTER, state.mMin);
        glSamplerParameteri(sampler, GL_TEXTURE_WRAP_S, state.mWrap);
        glSamplerParameteri(sampler, GL_TEXTURE_WRAP_T, state.mWrap);
        if (state.mAniso > 0.f)
        {
            glSamplerParameterf(sampler, GL_TEXTURE_MAX_ANISOTROPY, state.mAniso);
        }
        return sampler;
    }

    // Files a handle just made under name, or (handle 0) that the driver gave none, so the pair isn't asked
    // for again every frame. sHandleMutex held, main thread.
    void add_slot(U32 name, const SamplerState& state, GLuint sampler, GLuint64 handle, U32 frame, const LLImageGL* owner)
    {
        HandleSlot slot;
        slot.mState = state;
        slot.mLastFrame = frame;
        slot.mOwner = owner;
        if (!handle)
        {
            glDeleteSamplers(1, &sampler);
            ++sStatHandleFailures;
            sHandles[name].push_back(slot);
            release_unused_lock(name);
            return;
        }
        else
        {
            slot.mSampler = sampler;
            slot.mHandle = handle;
            fsMakeResident(handle);
            slot.mResident = true;
            ++sResident;
            ++sStatHandlesMade;
        }
        sHandles[name].push_back(slot);
    }

    // Render thread (directly when not recording), in stream order: makes the handles of a batch.
    void make_handles_gl(U64 ptr)
    {
        HandleBatch* batch = reinterpret_cast<HandleBatch*>((uintptr_t)ptr);
        for (size_t i = 0; i < batch->mRequests.size(); ++i)
        {
            // 0 (and GL_INVALID_OPERATION) for a texture that isn't complete with this sampler
            batch->mHandles[i] = sGetTextureSamplerHandle(batch->mRequests[i].mName, batch->mRequests[i].mSampler);
            if (!batch->mHandles[i])
            {
                for (U32 j = 0; j < 4 && glGetError() != GL_NO_ERROR; ++j)
                {
                }
            }
        }
        batch->mDone.store(true, std::memory_order_release);
    }

    // Files the handles of the batches the render thread has made, oldest first, of the textures still as
    // they were asked for. The batches go to finished, to be deleted after the lock: dropping the last
    // reference to a texture deletes it, which calls unlock_texture. sHandleMutex held, main thread.
    void take_made_handles(U32 frame, std::vector<std::unique_ptr<HandleBatch>>& finished)
    {
        while (!sHandleBatches.empty() && sHandleBatches.front()->mDone.load(std::memory_order_acquire))
        {
            HandleBatch* batch = sHandleBatches.front();
            sHandleBatches.erase(sHandleBatches.begin());
            for (size_t i = 0; i < batch->mRequests.size(); ++i)
            {
                if (batch->mCancelled[i])
                {   // its sampler is already deleted
                    continue;
                }
                HandleRequest& request = batch->mRequests[i];
                forget_in_flight(request.mName, request.mState);
                LLImageGL* gl = request.mTex->getGLTexture();
                bool keep = gl && gl->getTexName() == request.mName && !gl->getFSTexOptionsDirty() &&
                            sampler_state(gl) == request.mState;
                auto it = sHandles.find(request.mName);
                if (keep && it != sHandles.end())
                {
                    for (const HandleSlot& slot : it->second)
                    {
                        keep = keep && !(slot.mState == request.mState);
                    }
                }
                if (keep)
                {
                    add_slot(request.mName, request.mState, request.mSampler, batch->mHandles[i], frame, gl);
                }
                else
                {   // changed since or made twice: deleting the sampler deletes the handle
                    glDeleteSamplers(1, &request.mSampler);
                    release_unused_lock(request.mName);
                }
            }
            finished.emplace_back(batch);
        }
    }

    // The handles asked for while the render thread recorded, of the textures still as they were then, all
    // made together on the render thread without waiting for it; they are filed at a later frame's first
    // lookup (the batch takes bound textures meanwhile). Once per frame, at its first lookup or sweep. Main
    // thread.
    void make_queued_handles(U32 frame)
    {
        if (frame == sHandleQueueFrame)
        {
            return;
        }
        sHandleQueueFrame = frame;
        // released after the lock: dropping the last reference to a texture deletes it, which calls unlock_texture
        std::unordered_map<U32, std::vector<HandleRequest>> queue;
        std::vector<std::unique_ptr<HandleBatch>> finished;
        std::lock_guard<std::mutex> lock(sHandleMutex);
        take_made_handles(frame, finished);
        if (sHandleQueue.empty())
        {
            update_handle_count();
            return;
        }
        queue.swap(sHandleQueue);
        HandleBatch* batch = new HandleBatch;
        for (auto& texture : queue)
        {
            for (HandleRequest& request : texture.second)
            {
                LLImageGL* gl = request.mTex->getGLTexture();
                // one and two channel textures too: their swizzle is texture state, which the handle keeps
                if (!gl || gl->getTexName() != request.mName || gl->getFSTexOptionsDirty() ||
                    gl->getTarget() != LLTexUnit::TT_TEXTURE || !(sampler_state(gl) == request.mState))
                {   // changed since: asked for again if still wanted
                    continue;
                }
                bool made = handle_in_flight(request.mName, request.mState);
                auto it = sHandles.find(request.mName);
                if (it != sHandles.end())
                {
                    for (const HandleSlot& slot : it->second)
                    {
                        made = made || slot.mState == request.mState;
                    }
                }
                if (!made)
                {
                    LLImageGL::fsLockTexture(request.mName, gl); // immutable once the render thread makes the handle
                    request.mSampler = make_sampler(request.mState);
                    sHandlesInFlight[request.mName].push_back(request.mState);
                    batch->mRequests.push_back(request);
                }
            }
        }

        if (batch->mRequests.empty())
        {
            delete batch;
        }
        else
        {
            batch->mHandles.assign(batch->mRequests.size(), 0);
            batch->mCancelled.assign(batch->mRequests.size(), 0);
            sHandleBatches.push_back(batch);
            FSGLStream::recordCall(&make_handles_gl, (U64)(uintptr_t)batch);
            // made right away when the render thread isn't recording
            take_made_handles(frame, finished);
        }
        update_handle_count();
    }
#endif

    // While the image's new texture has no handle yet (asked for, made over the next frame or two), the handle
    // of its previous texture, if that one is still there (in LLImageGL's delete queue until the start of the
    // next frame, which then drops its handles; they and the texture are released once the GPU has finished
    // the frames that used them, FSGLRetire) and was sampled the same way: the batch keeps its multi-draw
    // instead of falling back to the stock path, drawing the previous levels (the same image, at the old
    // resolution) for those frames. sHandleMutex held, main thread.
    GLuint64 previous_handle(LLViewerTexture* tex, const LLImageGL* gl, U32 name, const SamplerState& state, U32 frame)
    {
        const U32 previous = tex->mFSGDDCacheName;
        if (!previous || previous == name || memcmp(tex->mFSGDDCacheState, &state, sizeof(state)))
        {
            return 0;
        }
        // Only in the frames right after the texture last had a handle of its own, and only while that texture is
        // still there (locked: not yet deleted, so its name can't belong to another texture). The remembered name
        // doesn't move on while this stands in, so without these a handle of a texture long since replaced could
        // stand in for as long as the new one went without a handle.
        if (frame - tex->mFSGDDCacheFrame > FS_GDD_PREVIOUS_HANDLE_FRAMES || !LLImageGL::fsIsTextureLocked(previous))
        {
            return 0;
        }
        auto it = sHandles.find(previous);
        if (it == sHandles.end())
        {
            return 0;
        }
        for (HandleSlot& slot : it->second)
        {
            if (slot.mHandle && slot.mOwner == gl && slot.mState == state)
            {
#if FS_GDD_BINDLESS_API
                if (!slot.mResident)
                {
                    fsMakeResident(slot.mHandle);
                    slot.mResident = true;
                    ++sResident;
                }
#endif
                slot.mLastFrame = frame;
                ++sStatPreviousHandle;
                return slot.mHandle;
            }
        }
        return 0;
    }

    // The resident handle of tex as the stock path would sample it, or 0 if it can't have one. While the
    // render thread records, a missing handle is queued (0 this time) and made at the next frame's first
    // lookup together with the others: one wait for the render thread per frame, not one per texture.
    GLuint64 texture_handle(LLViewerTexture* tex, U32 frame)
    {
#if FS_GDD_BINDLESS_API
        if (!tex)
        {
            return 0;
        }
        const S8 type = tex->getType();
        LLImageGL* gl = tex->getGLTexture();
        if (type != LLViewerTexture::FETCHED_TEXTURE && type != LLViewerTexture::LOD_TEXTURE)
        {
            ++sStatNoHandle[NH_NOT_FETCHED];
            return 0;
        }
        const U32 name = gl ? gl->getTexName() : 0;
        // nor for a texture that moved off a locked one (it keeps changing), nor a compressed one; one
        // and two channel textures do get handles (their swizzle is texture state, which the handle keeps)
        if (!name || gl->getTarget() != LLTexUnit::TT_TEXTURE || gl->getFSTexOptionsDirty() ||
            gl->getFSNoBindless() || gl->fsIsCompressed())
        {   // a texture with pending options gets them at its next bind, which would drop its handle mid pass
            const ENoHandle reason = !name ? NH_NOT_LOADED
                                   : gl->getTarget() != LLTexUnit::TT_TEXTURE ? NH_NOT_2D
                                   : gl->getFSTexOptionsDirty() ? NH_OPTIONS
                                   : gl->getFSNoBindless() ? NH_MOVED
                                   : NH_COMPRESSED;
            ++sStatNoHandle[reason];
            return 0;
        }
        const SamplerState state = sampler_state(gl);
        // Every pass of every frame asks again, for every material. While the texture's handles are unchanged (its
        // epoch: one made non resident or dropped changes it) the cached handle stands, with no lock and no table search.
        // The table is asked again every FS_GDD_HANDLE_REFRESH_FRAMES, which keeps the handle's last use recent, so
        // the sweep never takes a handle still in use as idle.
        if (frame - tex->mFSGDDCacheFrame < FS_GDD_HANDLE_REFRESH_FRAMES && tex->mFSGDDCacheEpoch == name_epoch(name) &&
            tex->mFSGDDCacheName == name && !memcmp(tex->mFSGDDCacheState, &state, sizeof(state)))
        {
            return tex->mFSGDDCacheHandle;
        }
        auto remember = [tex, frame, name, &state](GLuint64 handle)
        {
            tex->mFSGDDCacheFrame = frame;
            tex->mFSGDDCacheEpoch = name_epoch(name);
            tex->mFSGDDCacheName = name;
            memcpy(tex->mFSGDDCacheState, &state, sizeof(state));
            tex->mFSGDDCacheHandle = handle;
            return handle;
        };
        make_queued_handles(frame);

        std::lock_guard<std::mutex> lock(sHandleMutex);
        auto it = sHandles.find(name);
        if (it != sHandles.end())
        {
            std::vector<HandleSlot>& slots = it->second;
            for (size_t i = 0; i < slots.size(); ++i)
            {
                HandleSlot& slot = slots[i];
                if (!(slot.mState == state))
                {
                    continue;
                }
                if (!slot.mHandle)
                {   // the driver gave none
                    if (frame - slot.mLastFrame < FS_GDD_HANDLE_RETRY_FRAMES)
                    {
                        ++sStatNoHandle[NH_FAILED];
                        return 0;
                    }
                    slots.erase(slots.begin() + i);
                    if (slots.empty())
                    {
                        sHandles.erase(it);
                        update_handle_count();
                    }
                    break;
                }
                if (!slot.mResident)
                {
                    fsMakeResident(slot.mHandle);
                    slot.mResident = true;
                    ++sResident;
                }
                slot.mLastFrame = frame;
                return remember(slot.mHandle);
            }
        }

        if (!FSGLStream::isRecording())
        {   // GL is on this thread: made right away, nothing to wait for
            LLImageGL::fsLockTexture(name, gl); // immutable from the handle on
            const GLuint sampler = make_sampler(state);
            // 0 (and GL_INVALID_OPERATION) for a texture that isn't complete with this sampler
            const GLuint64 handle = sGetTextureSamplerHandle(name, sampler);
            if (!handle)
            {
                for (U32 i = 0; i < 4 && glGetError() != GL_NO_ERROR; ++i)
                {
                }
            }
            add_slot(name, state, sampler, handle, frame, gl);
            update_handle_count();
            if (!handle)
            {
                ++sStatNoHandle[NH_FAILED];
            }
            return handle;
        }

        bool asked = handle_in_flight(name, state);
        auto queued = sHandleQueue.find(name);
        if (!asked && queued != sHandleQueue.end())
        {
            for (const HandleRequest& request : queued->second)
            {
                asked = asked || request.mState == state;
            }
        }
        if (!asked)
        {
            sHandleQueue[name].push_back({ tex, name, state, 0 });
            update_handle_count();
        }
        const GLuint64 previous = previous_handle(tex, gl, name, state, frame);
        if (!previous)
        {
            ++sStatNoHandle[NH_PENDING];
        }
        return previous;
#else
        return 0;
#endif
    }

    // Every so often: handles not used for a while go non resident, and later away.
    void sweep_handles(U32 frame)
    {
#if FS_GDD_BINDLESS_API
        make_queued_handles(frame);
#endif
        if (frame - sLastHandleSweep < 120)
        {
            return;
        }
        sLastHandleSweep = frame;
#if FS_GDD_BINDLESS_API
        std::lock_guard<std::mutex> lock(sHandleMutex);
        for (auto it = sHandles.begin(); it != sHandles.end(); )
        {
            std::vector<HandleSlot>& slots = it->second;
            for (size_t i = 0; i < slots.size(); )
            {
                HandleSlot& slot = slots[i];
                const U32 idle = frame - slot.mLastFrame;
                if (idle >= FS_GDD_HANDLE_DROP_FRAMES)
                {
                    std::vector<HandleSlot> one(1, slot);
                    drop_slots(it->first, one);
                    slots.erase(slots.begin() + i);
                    continue;
                }
                if (idle >= FS_GDD_HANDLE_IDLE_FRAMES && slot.mResident)
                {
                    ++sHandleEpoch;
                    ++name_epoch(it->first);
                    fsMakeNonResident(slot.mHandle);
                    slot.mResident = false;
                    --sResident;
                }
                ++i;
            }
            it = slots.empty() ? sHandles.erase(it) : std::next(it);
        }
        update_handle_count();
#endif
    }
}

//-----------------------------------------------------------------------------
// Programs

namespace
{
    // stock: gDeferredPBROpaqueProgram, or (rigged) its skinned variant
    bool create_program(LLGLSLShader& shader, const LLGLSLShader& stock, const char* name, bool bindless, bool rigged)
    {
        shader.mName = name;
        shader.mFeatures = stock.mFeatures;
        shader.mShaderFiles = stock.mShaderFiles;
        shader.mShaderLevel = stock.mShaderLevel;
        shader.mShaderGroup = stock.mShaderGroup;
        shader.clearPermutations();
        shader.mDefines = stock.mDefines;   // the stock permutations (HAS_EMISSIVE, FS_SPECULAR_AA, ...), then ours
        shader.addPermutation("FS_GDD", "1");
        if (bindless)
        {
            shader.addPermutation("FS_GDD_BINDLESS", "1");
        }
        // rigged (HAS_SKIN among the stock defines): the skinning object that reads the palettes from the storage buffer
        shader.mFeatures.mFSGDDSkinning = rigged;
        return shader.createShader();
    }

    // the storage block bindings, and where the driver put the per command record
    bool bind_inputs(LLGLSLShader& shader, bool rigged, GLint& record_attrib)
    {
        const GLuint matrices = glGetProgramResourceIndex(shader.mProgramObject, GL_SHADER_STORAGE_BLOCK, "FSGDDPBRMatrices");
        const GLuint materials = glGetProgramResourceIndex(shader.mProgramObject, GL_SHADER_STORAGE_BLOCK, "FSGDDPBRMaterials");
        const GLuint palettes = rigged ? glGetProgramResourceIndex(shader.mProgramObject, GL_SHADER_STORAGE_BLOCK, "FSGDDSkinPalettes")
                                       : GL_INVALID_INDEX;
        record_attrib = glGetAttribLocation(shader.mProgramObject, "fs_gdd_draw");
        if (matrices == GL_INVALID_INDEX || materials == GL_INVALID_INDEX || (rigged && palettes == GL_INVALID_INDEX) ||
            record_attrib < 0 || (rigged && !(shader.mAttributeMask & LLVertexBuffer::MAP_WEIGHT4)))
        {
            return false;
        }
        glShaderStorageBlockBinding(shader.mProgramObject, matrices, FS_GDD_PBR_MATRIX_BINDING);
        glShaderStorageBlockBinding(shader.mProgramObject, materials, FS_GDD_PBR_MATERIAL_BINDING);
        if (rigged)
        {
            glShaderStorageBlockBinding(shader.mProgramObject, palettes, FS_GDD_PBR_SKIN_BINDING);
        }
        return true;
    }

    // Binds a GPU-driven program; the first time, also finds its inputs. False (for good) when they aren't there.
    bool bind_program(U32 which)
    {
        LLGLSLShader& shader = program(which);
        shader.bind();
        if (LLGLSLShader::sCurBoundShaderPtr != &shader)
        {
            return false;
        }
        LLRenderPass::fsApplyAvatarWeatherView(); // weather: the slots are in the records, the view isn't
        if (!sInputsReady[which])
        {
            sInputsReady[which] = bind_inputs(shader, (which & FS_GDD_PBR_RIGGED) != 0, sRecordAttrib[which]) ? 1 : -1;
            if (sInputsReady[which] < 0)
            {
                LL_WARNS("Rendering") << "GPU-driven PBR: " << shader.mName << " lacks its storage blocks or draw "
                                      << "record attribute, PBR batches are drawn as before" << LL_ENDL;
            }
        }
        return sInputsReady[which] > 0;
    }

    bool program_usable(U32 which)
    {
        return program(which).isComplete() && sInputsReady[which] >= 0;
    }
}

// After a shader load (fsGDDPrepareInputs): find every built program's inputs now, while the load holds the GL
// context. At the first draw they cost a wait for the render thread each, mid-frame, as programs came into use.
void fsGDDPBRPrepareInputs()
{
    for (U32 which = 0; which < FS_GDD_PBR_PROGRAMS; ++which)
    {
        if (program(which).isComplete() && !sInputsReady[which])
        {
            bind_program(which);
        }
    }
}

void fsGDDPBRUnloadShaders()
{
    for (U32 which = 0; which < FS_GDD_PBR_PROGRAMS; ++which)
    {
        program(which).unload();
        sInputsReady[which] = 0;
        sRecordAttrib[which] = -1;
    }
    fsGDDPBRReleaseGL();
}

void fsGDDPBRLoadShaders()
{
    fsGDDPBRUnloadShaders();

    if (!fsGDDEnabled())
    {
        return;
    }
    const bool bindless = fsGDDBindlessEnabled();
    if (!gGLManager.mFSHasGPUDrivenDraws)
    {
        LL_INFOS_ONCE("ShaderLoading") << "GPU-driven PBR: needs OpenGL 4.3 with GL_ARB_multi_draw_indirect and "
                                       << "GL_ARB_shader_storage_buffer_object; PBR batches are drawn as before" << LL_ENDL;
        return;
    }
    // mFSHasGPUDrivenDraws asks for one vertex shader storage block (the shadow pass); this program uses two
    GLint vs_blocks = 0;
    glGetIntegerv(GL_MAX_VERTEX_SHADER_STORAGE_BLOCKS, &vs_blocks);
    if (vs_blocks < 2)
    {
        LL_INFOS_ONCE("ShaderLoading") << "GPU-driven PBR: needs two shader storage blocks in the vertex shader, "
                                       << "the driver offers " << vs_blocks << "; PBR batches are drawn as before" << LL_ENDL;
        return;
    }
    if (gDeferredPBROpaqueProgram.mShaderFiles.empty())
    {
        return;
    }

    if (!create_program(gFSGDDPBRProgram, gDeferredPBROpaqueProgram, "FS GPU-Driven PBR Opaque Shader", false, false))
    {
        LL_WARNS("ShaderLoading") << "GPU-driven PBR: the multi-draw PBR program failed to build, "
                                  << "PBR batches are drawn as before" << LL_ENDL;
        fsGDDPBRUnloadShaders();
        return;
    }

    if (bindless && !gGLManager.mIsNVIDIA)
    {   // only tested on NVIDIA; elsewhere drivers may want handles uniform within a multi-draw wave,
        // which the commands of a batch don't guarantee
        LL_INFOS_ONCE("ShaderLoading") << "GPU-driven bindless textures: only used on NVIDIA GPUs, "
                                       << "PBR textures are bound as before" << LL_ENDL;
    }
    else if (bindless)
    {
        if (!sBindlessTested)
        {
            sBindlessTested = bindless_self_test() ? 1 : -1;
            LL_INFOS("ShaderLoading") << "GPU-driven bindless textures: bindless textures "
                                      << (sBindlessTested > 0 ? "usable" : "not usable (missing, or the driver keeps textures "
                                                                           "immutable after their handles are gone)")
                                      << LL_ENDL;
        }
        if (sBindlessTested > 0)
        {
            if (create_program(gFSGDDPBRBindlessProgram, gDeferredPBROpaqueProgram, "FS GPU-Driven PBR Opaque Bindless Shader",
                               true, false))
            {
                LLImageGL::sFSTextureUnlock = &unlock_texture;  // stays set; does nothing while there are no handles
            }
            else
            {
                LL_WARNS("ShaderLoading") << "GPU-driven bindless textures: the bindless program failed to build, "
                                          << "PBR textures are bound as before" << LL_ENDL;
                gFSGDDPBRBindlessProgram.unload();
            }
        }
    }

    // Rigged: the skinned programs, from the stock skinned one; the bindless one only next to the
    // static bindless one. Optional: without them the rigged passes stay stock.
    const LLGLSLShader* stock_rigged = gDeferredPBROpaqueProgram.mRiggedVariant;
    if (stock_rigged && stock_rigged != &gDeferredPBROpaqueProgram && !stock_rigged->mShaderFiles.empty() &&
        fsGDDRiggedLoadable(vs_blocks))
    {
        if (!create_program(sRiggedProgram, *stock_rigged, "FS GPU-Driven Skinned PBR Opaque Shader", false, true))
        {
            LL_WARNS("ShaderLoading") << "GPU-driven rigged: the skinned multi-draw PBR program failed to build, "
                                      << "rigged PBR batches are drawn as before" << LL_ENDL;
            sRiggedProgram.unload();
        }
        else if (gFSGDDPBRBindlessProgram.isComplete() &&
                 !create_program(sRiggedBindlessProgram, *stock_rigged, "FS GPU-Driven Skinned PBR Opaque Bindless Shader",
                                 true, true))
        {
            LL_WARNS("ShaderLoading") << "GPU-driven rigged: the skinned bindless PBR program failed to build, "
                                      << "rigged PBR textures are bound as before" << LL_ENDL;
            sRiggedBindlessProgram.unload();
        }
    }
}

void fsGDDPBRReleaseGL()
{
    sCache.release();
    for (Kept& kept : sKept)
    {
        kept = Kept();
    }
    sCurIndirect = &sIndirectBuffer;
    sCurRecords = &sRecordBuffer;
    sCurMaterials = &sMaterialBuffer;
    sArena.releaseGL();
    sRiggedArena.releaseGL();
    sIndirectBuffer.release();
    sRecordBuffer.release();
    sMaterialBuffer.release();
    fsGDDDeleteQuery(sQuery);
    release_handles();
    sBindlessTested = 0;    // per GL context: tested again at the next load
}

//-----------------------------------------------------------------------------
// Bindless handles for the GPU-driven legacy passes (fsgpudrivenlegacy.cpp), shared with the PBR pass

bool fsGDDBindlessSetup()
{
    if (!gGLManager.mIsNVIDIA)
    {   // as for the PBR pass's bindless program: only tested on NVIDIA
        return false;
    }
    if (!sBindlessTested)
    {
        sBindlessTested = bindless_self_test() ? 1 : -1;
        LL_INFOS("ShaderLoading") << "GPU-driven draws: bindless textures "
                                  << (sBindlessTested > 0 ? "usable" : "not usable (missing, or the driver keeps textures "
                                                                       "immutable after their handles are gone)")
                                  << LL_ENDL;
    }
    if (sBindlessTested > 0)
    {
        LLImageGL::sFSTextureUnlock = &unlock_texture;  // stays set; does nothing while there are no handles
    }
    return sBindlessTested > 0;
}

bool fsGDDBindlessReady()
{
    return sBindlessTested > 0;
}

U64 fsGDDTextureHandle(LLViewerTexture* tex, U32 frame)
{
    return (U64)texture_handle(tex, frame);
}

U32 fsGDDHandleEpoch()
{
    return sHandleEpoch;
}

void fsGDDSweepHandles(U32 frame)
{
    sweep_handles(frame);
}

//-----------------------------------------------------------------------------
// The pass

namespace
{
    // The material's record: what LLFetchedGLTFMaterial::bind(nullptr) sets in the deferred pass, and, when
    // bindless is wanted and every texture can have a handle, the handles of what it would bind. True when
    // it has handles (then its textures were marked in use, as a bind would). The build and the check of a
    // kept pass (the build cache) both make it here, so they find the same. names: the textures' GL names; all 0
    // when a handle isn't the texture's own (none, or its previous texture's while its own is being made).
    bool make_material(LLFetchedGLTFMaterial* mat, bool want_bindless, U32 frame, Material& record, U32 (&names)[4])
    {
        record = {};
        memset(names, 0, sizeof(names));
        static const LLGLTFMaterial::TextureInfo infos[4] = { LLGLTFMaterial::GLTF_TEXTURE_INFO_BASE_COLOR,
                                                              LLGLTFMaterial::GLTF_TEXTURE_INFO_NORMAL,
                                                              LLGLTFMaterial::GLTF_TEXTURE_INFO_METALLIC_ROUGHNESS,
                                                              LLGLTFMaterial::GLTF_TEXTURE_INFO_EMISSIVE };
        for (U32 i = 0; i < 4; ++i)
        {
            F32 packed[8];
            mat->mTextureTransform[infos[i]].getPacked(packed);
            memcpy(record.mTransform[i * 2], packed, sizeof(packed));
        }
        record.mFactors[0] = mat->mAlphaMode == LLGLTFMaterial::ALPHA_MODE_MASK ? mat->mAlphaCutoff : -1.f;
        record.mFactors[1] = mat->mRoughnessFactor;
        record.mFactors[2] = mat->mMetallicFactor;
        record.mEmissive[0] = mat->mEmissiveColor.mV[0];
        record.mEmissive[1] = mat->mEmissiveColor.mV[1];
        record.mEmissive[2] = mat->mEmissiveColor.mV[2];

        bool bindless = want_bindless;
        if (bindless)
        {   // the textures bind() picks without a media override
            LLViewerTexture* textures[4] =
            {
                mat->mBaseColorTexture.notNull() ? (LLViewerTexture*)mat->mBaseColorTexture.get() : LLViewerFetchedTexture::sWhiteImagep.get(),
                (mat->mNormalTexture.notNull() && mat->mNormalTexture->getDiscardLevel() <= 4)
                    ? (LLViewerTexture*)mat->mNormalTexture.get() : LLViewerFetchedTexture::sFlatNormalImagep.get(),
                mat->mMetallicRoughnessTexture.notNull() ? (LLViewerTexture*)mat->mMetallicRoughnessTexture.get() : LLViewerFetchedTexture::sWhiteImagep.get(),
                mat->mEmissiveTexture.notNull() ? (LLViewerTexture*)mat->mEmissiveTexture.get() : LLViewerFetchedTexture::sWhiteImagep.get(),
            };
            for (U32 i = 0; i < 4 && bindless; ++i)
            {
                const GLuint64 handle = texture_handle(textures[i], frame);
                bindless = handle != 0;
                record.mTex[i * 2] = (U32)(handle & 0xFFFFFFFFull);
                record.mTex[i * 2 + 1] = (U32)(handle >> 32);
            }
            if (bindless)
            {
                bool own = true;
                for (U32 i = 0; i < 4; ++i)
                {
                    LLViewerTexture* tex = textures[i];
                    tex->setActive();   // as LLTexUnit::bindFast does, so the texture stays wanted
                    // and counts as bound this frame (isJustBound, getBoundRecently), as a real bind would
                    if (LLImageGL* gl = tex->getGLTexture())
                    {
                        gl->updateBindStats();
                        names[i] = gl->getTexName();
                    }
                    own = own && names[i] && tex->mFSGDDCacheName == names[i];
                }
                if (!own)
                {
                    memset(names, 0, sizeof(names));
                }
            }
        }
        return bindless;
    }

    // Frames between two checks of a material whose handles are unchanged (a kept pass's, or one with a record kept
    // from an earlier frame): up to 8, and at most about a quarter second, so its textures still count as bound
    // within half a second (LLImageGL::isJustBound) and their handles' last use stays well inside
    // FS_GDD_HANDLE_REFRESH_FRAMES
    U32 material_check_frames()
    {
        constexpr U32 MOST = 8;
        static_assert(MOST < FS_GDD_HANDLE_REFRESH_FRAMES, "a checked material keeps its handles' last use recent");
        const F32 interval = gFrameIntervalSeconds.value();
        return interval > 0.f ? (U32)llclamp((S32)(0.25f / interval), 1, (S32)MOST) : 1;
    }

    // The materials' records, kept from frame to frame. One with handles of its textures' own stands until one of
    // those textures drops its handle (name_epoch), and is made again every material_check_frames, so a material's
    // changed values show a few frames later, as in a kept pass. Any other is made once a frame, for all its passes.
    // While the camera moves few passes can be kept, and making each material's record again every frame was half of
    // their build.
    struct MaterialRecord
    {
        Material mRecord;
        const LLFetchedGLTFMaterial* mMat;  // compared, never used
        U32 mNames[4];                      // its textures' GL names, 0 when it stands for its frame only
        U32 mNameEpochs[4];
        U32 mEpoch;                         // the handle table's when made
        U32 mFrame;                         // made in it
        U32 mCheckedFrame;                  // as mFrame, but the first ones spread, so they aren't all due at once
        bool mWantBindless;
        bool mBindless;
    };
    std::vector<MaterialRecord> sMaterialRecords;
    constexpr size_t FS_GDD_MATERIAL_RECORDS = 32768;   // then started again: materials that are gone leave theirs

    // make_material, or the record it made before while that stands. fresh: only one made this frame will do (the
    // check of a kept pass, which has its own count of the frames). checked: the frame it counts as checked in.
    bool frame_material(LLFetchedGLTFMaterial* mat, bool want_bindless, U32 frame, bool fresh, Material& record,
                        U32& checked)
    {
        MaterialRecord* made = mat->mFSGDDRecordSlot < sMaterialRecords.size() ? &sMaterialRecords[mat->mFSGDDRecordSlot] : nullptr;
        if (made && made->mMat != mat)
        {
            made = nullptr;
        }
        if (made && made->mWantBindless == want_bindless)
        {
            bool stands = made->mFrame == frame && made->mEpoch == sHandleEpoch;
            if (!stands && made->mNames[0] && (made->mFrame == frame || (!fresh && frame - made->mCheckedFrame < material_check_frames())))
            {
                stands = true;
                for (U32 i = 0; i < 4; ++i)
                {
                    stands = stands && name_epoch(made->mNames[i]) == made->mNameEpochs[i];
                }
            }
            if (stands)
            {
                record = made->mRecord;
                checked = made->mCheckedFrame;
                return made->mBindless;
            }
        }
        checked = frame;
        if (!made)
        {
            if (sMaterialRecords.size() >= FS_GDD_MATERIAL_RECORDS)
            {
                sMaterialRecords.clear();
            }
            mat->mFSGDDRecordSlot = (U32)sMaterialRecords.size();
            sMaterialRecords.emplace_back();
            made = &sMaterialRecords.back();
            made->mMat = mat;
            checked = frame - (mat->mFSGDDRecordSlot & 7);
        }
        made->mBindless = make_material(mat, want_bindless, frame, record, made->mNames);
        for (U32 i = 0; i < 4; ++i)
        {
            made->mNameEpochs[i] = name_epoch(made->mNames[i]);
        }
        made->mRecord = record;
        made->mWantBindless = want_bindless;
        made->mEpoch = sHandleEpoch;
        made->mFrame = frame;
        made->mCheckedFrame = checked;
        return made->mBindless;
    }

    MaterialInfo material_index(LLFetchedGLTFMaterial* mat, bool want_bindless, U32 frame)
    {
        if (mat->mFSGDDPass == sMaterialPass)
        {
            return { mat->mFSGDDIndex, mat->mFSGDDBindless };
        }
        Material record;
        U32 checked = frame;
        const bool bindless = frame_material(mat, want_bindless, frame, false, record, checked);
        const MaterialInfo info = { (U32)sMaterials.size(), bindless };
        sMaterials.push_back(record);
        sMaterialSources.push_back({ mat, mat->mDoubleSided, bindless, checked });  // the build cache
        mat->mFSGDDPass = sMaterialPass;
        mat->mFSGDDIndex = info.mIndex;
        mat->mFSGDDBindless = info.mBindless;
        return info;
    }

    void count(U32 reason)
    {
        ++sStatReasons[reason];
    }

    // The batches of the pass, collected before they become commands (emit_grouped)
    struct Pending
    {
        LLDrawInfo* mParams;
        LLFetchedGLTFMaterial* mMat;
        LLViewerTexture* mTex;      // media override
        GLuint mCount;
        GLuint mFirstIndex;
        GLint mBaseVertex;
        Record mRecord;
        EOpKind mKind;
        bool mDoubleSided;
        U32 mSeq;                   // stock order, the last sort key (std::sort without stable_sort's buffer)
        U32 mSource = 0;            // FSPerfGeometryStore: FSGDDArenaEntry::mSource; a run never spans two
    };
    std::vector<Pending> sPending;
    std::vector<LLDrawInfo*> sStockParams;

    // What build reads of a batch before it changes anything: the draw info's fields it goes on, the checks that
    // need nothing else, and with an arena given the entry the buffer remembers (FSGDDArena::findRemembered).
    // The parallel walk has the workers make these for a whole pass; the main thread's walk then reads them
    // in place of the scattered draw infos, buffers and entries.
    struct Walked
    {
        LLDrawInfo* mParams;
        LLFetchedGLTFMaterial* mMat;
        LLViewerTexture* mMedia;            // media override (mTexture)
        LLVertexBuffer* mVB;
        const LLMatrix4* mModelMatrix;
        const LLMatrix4* mTexMatrix;
        const FSGDDArenaEntry* mFound;      // nullptr: build asks find()
        U32 mCount;
        U32 mOffset;
        U32 mEnd;
        S32 mReason;                        // R_NO_MATERIAL, R_RIGGED or R_EMPTY; -1 when none of those
        bool mDoubleSided;
    };
    std::vector<Walked> sWalked;            // the parallel walk: one per batch of the pass

    // Reads only (raw pointers, no LLPointer copies): safe on any thread while nothing changes the draw infos,
    // their materials and buffers, or the arena. Not for a rigged pass (drawable() builds palettes).
    void walk_batch(LLDrawInfo& params, const FSGDDArena* arena, Walked& w)
    {
        w.mParams = &params;
        w.mMat = params.mGLTFMaterial.get();
        w.mMedia = params.mTexture.get();
        w.mVB = params.mVertexBuffer.get();
        w.mModelMatrix = params.mModelMatrix;
        w.mTexMatrix = params.mTextureMatrix.get();
        w.mFound = nullptr;
        w.mCount = params.mCount;
        w.mOffset = params.mOffset;
        w.mEnd = params.mEnd;
        w.mDoubleSided = w.mMat && w.mMat->mDoubleSided;
        w.mReason = -1;
        if (!w.mMat)
        {
            w.mReason = R_NO_MATERIAL;
        }
        else if (!sRiggedPass && (params.mAvatar.notNull() || params.mSkinInfo.notNull()))
        {
            w.mReason = R_RIGGED;
        }
        else if (!params.mCount || !w.mVB)
        {
            w.mReason = R_EMPTY;
        }
        else if (arena)
        {
            w.mFound = arena->findRemembered(w.mVB);
        }
    }

    // Grouped order: all bindless batches as one multi-draw per face culling state, then the bound ones as
    // one run per material (and media override and culling state), then the stock fallbacks. Within a group
    // batches keep their stock order (the render map's material sort).
    void emit_grouped()
    {
        auto emit_run = [](std::vector<Pending>::const_iterator first, std::vector<Pending>::const_iterator last)
        {
            const U32 start = (U32)sCommands.size();
            for (auto it = first; it != last; ++it)
            {
                const U32 command = (U32)sCommands.size();
                sCommands.push_back({ it->mCount, 1, it->mFirstIndex, it->mBaseVertex, command });
                sRecords.push_back(it->mRecord);
                sCommandParams.push_back(it->mParams);
            }
            sOps.push_back({ first->mKind, first->mDoubleSided, start, (U32)(last - first),
                             first->mKind == OP_BOUND ? first->mMat : nullptr, first->mKind == OP_BOUND ? first->mTex : nullptr,
                             nullptr, first->mSource });
        };

        const auto less = [](const Pending& a, const Pending& b)
        {
            if (a.mKind != b.mKind)
            {
                return a.mKind < b.mKind;   // OP_BINDLESS first
            }
            if (a.mKind == OP_BOUND)
            {
                if (a.mMat != b.mMat)
                {
                    return a.mMat < b.mMat;
                }
                if (a.mTex != b.mTex)
                {
                    return a.mTex < b.mTex;
                }
            }
            if (a.mDoubleSided != b.mDoubleSided)
            {
                return a.mDoubleSided < b.mDoubleSided;
            }
            if (a.mSource != b.mSource)
            {   // FSPerfGeometryStore: one run per store chunk (0, the arena's own buffers, first)
                return a.mSource < b.mSource;
            }
            return a.mSeq < b.mSeq;
        };
        // Bindless batches often already share a culling state and are collected in stock order.
        // Avoid sorting those runs while preserving exactly the same ordering when a sort is needed.
        if (!std::is_sorted(sPending.begin(), sPending.end(), less))
        {
            std::sort(sPending.begin(), sPending.end(), less);
        }

        auto first = sPending.cbegin();
        for (auto it = sPending.cbegin(); it != sPending.cend(); ++it)
        {
            if (it->mKind != first->mKind || it->mDoubleSided != first->mDoubleSided || it->mSource != first->mSource ||
                (it->mKind == OP_BOUND && (it->mMat != first->mMat || it->mTex != first->mTex)))
            {
                emit_run(first, it);
                first = it;
            }
        }
        if (first != sPending.cend())
        {
            emit_run(first, sPending.cend());
        }
        for (LLDrawInfo* params : sStockParams)
        {
            sOps.push_back({ OP_STOCK, false, 0, 0, nullptr, nullptr, params });
        }
    }

    // The build cache: the kept pass, if a build now would make the same of it: every material record made
    // again (its values, the textures bind() would pick, their handles) is the kept one, with the same face culling,
    // and every arena copy is still where it was. Then its ops, commands, records and materials are the pass's, its
    // buffers the ones drawn from, and the matrix table holds its matrices. False, with nothing taken, otherwise.
    bool use_kept(FSGDDKeptPass& kept, FSGDDArena& arena, U32 frame, const glm::mat4& proj, const glm::mat4& view,
                  bool bindless)
    {
        Kept& k = sKept[sCache.slotOf(&kept)];
        // The material records first: a material's values or textures can change under the same draw infos (its
        // asset arriving, a normal map reaching the detail bind() wants), and its handles with its textures.
        // While the handle table is unchanged every handle in the kept records is still resident and valid (any
        // handle made non resident or dropped moves the epoch on), so each material is checked only every few
        // frames, spread over the frames; such a change then shows a few frames later. Otherwise all are checked.
        const bool all = k.mCheckedEpoch != sHandleEpoch;
        const U32 every = material_check_frames();
        const U32 epoch = sHandleEpoch;
        const size_t materials = k.mLists.mSources.size();
        for (size_t m = 0; m < materials; ++m)
        {
            MaterialSource& source = k.mLists.mSources[m];
            if (!all && frame - source.mCheckedFrame < every)
            {
                continue;
            }
            Material record;
            U32 checked = frame;
            if (frame_material(source.mMat, bindless, frame, true, record, checked) != source.mBindless ||
                source.mMat->mDoubleSided != source.mDoubleSided || memcmp(&record, &k.mLists.mMaterials[m], sizeof(Material)))
            {
                return false;
            }
            source.mCheckedFrame = frame;
        }
        k.mCheckedEpoch = epoch;
        // The check's own parts are split into the stages a build has (one pass in eight), so the statistics line
        // shows what a reused pass costs: the material records, the arena, the copies, the matrix table
        fsGDDLap(FS_GDD_STAGE_TEXTURES);
        // Then the arena: every batch's entry where the kept commands say. A store view (FSPerfGeometryStore) is
        // its buffer's slice, which only a release can move or free, and an entry only goes with the arena's epoch
        // moving on; so a pass of store views alone needs no lookups while neither moved since the last check.
        // That check still comes every FS_GDD_ARENA_CHECK_FRAMES, which marks the entries used (no copy of the
        // pass goes stale, FS_GDD_TIGHT_STALE_EVICT_AFTER in fsgddarena.cpp). A copy's room can be given back
        // and used again without the epoch moving on, so a pass with copies is looked up every time.
        constexpr U32 FS_GDD_ARENA_CHECK_FRAMES = 16;
        const U32 releases = FSGeometryStore::releases();
        if (!k.mAllStore || k.mArenaEpoch != arena.epoch() || k.mStoreReleases != releases ||
            frame - k.mArenaCheckedFrame >= FS_GDD_ARENA_CHECK_FRAMES || FSGeometryStore::verify())
        {
            const size_t count = kept.mArena.size();
            for (size_t i = 0; i < count; ++i)
            {
                if (i + 8 < count)
                {
                    arena.prefetchBuffer(kept.mArena[i + 8].mBuffer);
                }
                if (i + 4 < count)
                {
                    arena.prefetchEntry(kept.mArena[i + 4].mBuffer);
                }
                const FSGDDArenaUse& use = kept.mArena[i];
                const FSGDDArenaEntry* entry = arena.find(use.mBuffer, frame);
                if (!entry || entry->mVertex != use.mVertex || entry->mIndex != use.mIndex ||
                    entry->mSource != use.mSource) // FSPerfGeometryStore: the same chunk too
                {
                    return false;
                }
            }
            // every entry found as it was, now: an eviction during the lookups left this frame's alone
            k.mArenaCheckedFrame = frame;
            k.mArenaEpoch = arena.epoch();
            k.mStoreReleases = releases;
        }
        fsGDDLap(FS_GDD_STAGE_ARENA);

        // the kept lists are the pass's, drawn from where they are
        sCur = &k.mLists;
        sUploads = 0;
        fsGDDLap(FS_GDD_STAGE_RECORDS);
        sMatrices.begin(proj, view, true);
        if (!sMatrices.replay(kept.mMatrices, proj, view, sRemap))
        {   // the matrices are at other indices than the kept records say (the shared matrix table): the
            // records follow, kept so, and go up again
            for (Record& record : k.mLists.mRecords)
            {
                record.mMatrix = record.mMatrix < sRemap.size() ? sRemap[record.mMatrix] : record.mMatrix;
                record.mTexMatrix = record.mTexMatrix < sRemap.size() ? sRemap[record.mTexMatrix] : record.mTexMatrix;
            }
            sUploads = UPLOAD_RECORDS;
        }
        fsGDDLap(FS_GDD_STAGE_MATRICES);
        sCurIndirect = &kept.mCommandBuffer;
        sCurRecords = &kept.mRecordBuffer;
        sCurMaterials = &kept.mDataBuffer;
        sStatBatches += kept.mBatches;
        return true;
    }

    // The build cache: keeps the pass just built, which then uploads to and draws from the kept buffers
    void keep(U64 key, U64 hash, LLCullResult::drawinfo_iterator begin, LLCullResult::drawinfo_iterator end, U32 batches)
    {
        FSGDDKeptPass* kept = sCache.claim(key);
        if (!kept)
        {
            sCache.countUnkept();
            return;
        }
        kept->keepInput(key, hash, (const uintptr_t*)begin, (size_t)(end - begin), 1);
        kept->mArena.swap(sArenaUses);
        FSGDDMatrixTable::finishUses(sMatrixUses);
        kept->mMatrices.swap(sMatrixUses);
        kept->mBatches = batches;
        kept->mValid = true;
        Kept& k = sKept[sCache.slotOf(kept)];
        // the lists move to the kept pass, which is drawn from now (sBuild gets its old ones, cleared at the next build)
        k.mLists.swap(sBuild);
        sCur = &k.mLists;
        const U32 frame = LLFrameTimer::getFrameCount();
        k.mCheckedEpoch = sBuildEpoch;  // a handle dropped during the build makes the next use check them all
        // the arena entries as the build found them; anything moved since its start makes the next use look again
        k.mArenaCheckedFrame = frame;
        k.mArenaEpoch = sBuildArenaEpoch;
        k.mStoreReleases = sBuildStoreReleases;
        k.mAllStore = true;
        for (const FSGDDArenaUse& use : kept->mArena)
        {
            if (!use.mSource)
            {
                k.mAllStore = false;
                break;
            }
        }
        sCurIndirect = &kept->mCommandBuffer;
        sCurRecords = &kept->mRecordBuffer;
        sCurMaterials = &kept->mDataBuffer;
        sCache.countKept();
    }

    // Turns the pass's batches into ops (grouped, emit_grouped) and commands. cache: the build cache may keep the
    // pass, or use a kept one (key: which pass this is).
    void build(LLCullResult::drawinfo_iterator begin, LLCullResult::drawinfo_iterator end, bool bindless, bool cache,
               U64 key)
    {
        LL_RECORD_BLOCK_TIME(FTM_FS_GDD_BUILD);
        LL_RECORD_BLOCK_TIME(FTM_FS_GDD_BUILD_PBR);
        FSGDDBuildScope scope(FS_GDD_BUILDER_PBR);
        scope.addBatches((size_t)(end - begin));
        sCurIndirect = &sIndirectBuffer;
        sCurRecords = &sRecordBuffer;
        sCurMaterials = &sMaterialBuffer;
        sUploads = UPLOAD_ALL;
        sCur = &sBuild;
        sBuildEpoch = sHandleEpoch;

        const U32 frame = LLFrameTimer::getFrameCount();
        FSGDDArena& arena = *sPassArena;
        arena.beginFrame(frame);
        sBuildArenaEpoch = arena.epoch();   // after beginFrame, whose sweep may move it on
        sBuildStoreReleases = FSGeometryStore::releases();
        const glm::mat4 proj = FSReverseZ::rasterProjection(gGL.getProjectionMatrix()); // as LLRender::syncMatrices gives the shaders (FSRenderReverseZ)
        const glm::mat4 view = get_current_modelview();

        U64 hash = 0;
        cache = cache && !sRiggedPass;  // a rigged pass's palettes move every frame
        if (cache)
        {
            hash = FSGDDBuildCache::hash((const uintptr_t*)begin, (size_t)(end - begin)) ^ fsGDDWeatherCacheSalt();
            FSGDDKeptPass* kept = sCache.find(key, (const uintptr_t*)begin, (size_t)(end - begin), hash);
            const bool used = kept && use_kept(*kept, arena, frame, proj, view, bindless);
            if (kept && !used)
            {
                sCache.reject(kept);
            }
            fsGDDLap(FS_GDD_STAGE_CACHE);
            if (used)
            {
                scope.setReused();
                sCache.countHit();
                return;
            }
            sArenaUses.clear();
            sMatrixUses.clear();
            sKeepable = true;
        }

        sPending.clear();
        sStockParams.clear();
        sStockRigged.clear();
        sOps.clear();
        sCommands.clear();
        sRecords.clear();
        sMaterials.clear();
        sMaterialSources.clear();
        sCommandParams.clear();
        if (++sMaterialPass == 0)
        {
            sMaterialPass = 1; // 0 is what a material starts with
        }

        sMatrices.begin(proj, view, true);   // texture matrix 0: identity
        U32 batches = 0;
        if (cache)
        {
            sMatrices.record(&sMatrixUses);
        }

        // One batch, from what walk_batch read of it. Everything here changes shared state (the arena, handles,
        // the matrix table, the ops), so it runs on the main thread in the batches' order. epoch: the arena's when
        // walk_batch looked its entries up (FSGDDArena::findAgain).
        auto handle = [&](const Walked& w, U32 epoch)
        {
            LLDrawInfo& params = *w.mParams;
            LLFetchedGLTFMaterial* mat = w.mMat;
            S32 reason = w.mReason;
            const FSGDDArenaEntry* entry = nullptr;
            if (reason >= 0)
            {   // no material, rigged or empty
            }
            else
            {
                fsGDDLap(FS_GDD_STAGE_WALK);
                U32 fail = 0;
                entry = arena.findAgain(w.mVB, w.mFound, epoch, frame, &fail);
                if (!entry)
                {
                    reason = R_ARENA + fail;
                }
                else if (w.mOffset + w.mCount > entry->mNumIndices || w.mEnd >= entry->mNumVerts)
                {   // never for a valid batch; anything else is left to the stock path rather than read past the copy
                    reason = R_RANGE;
                }
                fsGDDLap(FS_GDD_STAGE_ARENA);
            }

            if (reason >= 0)
            {
                count(reason);
                if (reason == R_RIGGED || reason >= R_ARENA)
                {   // a rigged batch's avatar mustn't be held; the others may come out differently next frame
                    sKeepable = false;
                }
                if (sRiggedPass)
                {
                    sStockRigged.push_back(&params);
                }
                sStockParams.push_back(&params);
                return;
            }

            // the media override replaces the base colour and emissive textures (bind()), so such a batch binds
            // its textures even when its material has handles
            LLViewerTexture* media = w.mMedia;
            const MaterialInfo info = material_index(mat, bindless, frame);
            EOpKind kind = OP_BOUND;
            if (info.mBindless && !media)
            {
                kind = OP_BINDLESS;
                ++sStatBindless;
            }
            else
            {
                ++sStatBound;
                if (bindless)
                {
                    count(media ? R_BOUND_MEDIA : R_BOUND_TEXTURE);
                }
            }
            const bool double_sided = w.mDoubleSided;   // mat->mDoubleSided
            fsGDDLap(FS_GDD_STAGE_TEXTURES);
            const U32 model_matrix = sMatrices.modelIndex(w.mModelMatrix, proj, view);
            // skin SSS: the skin exclusion rides in the palette offset's top bit (assign_palettes keeps it)
            // and the wearer's weather slot in bits 24-29 (fsGDDWeatherSlotBits)
            const U32 skin_exclude = sRiggedPass && LLRenderPass::fsSkinExcluded(params) ? FS_GDD_SKIN_EXCLUDE_BIT : 0;
            const Record record = { model_matrix, sMatrices.textureIndex(w.mTexMatrix), info.mIndex,
                                    skin_exclude | fsGDDWeatherSlotBits(params) };
            fsGDDLap(FS_GDD_STAGE_MATRICES);
            if (cache)
            {
                sArenaUses.push_back({ w.mVB, entry->mVertex, entry->mIndex, entry->mSource });
            }

            sPending.push_back({ &params, mat, media, w.mCount, entry->mIndex + w.mOffset, (GLint)entry->mVertex,
                                 record, kind, double_sided, (U32)sPending.size(), entry->mSource });
            fsGDDLap(FS_GDD_STAGE_RECORDS);
        };

        const size_t total = (size_t)(end - begin);
        if (!sRiggedPass && fsGDDParallelBuild(total))
        {   // the parallel walk: the reading on the workers, then the rest here in order, as the walk below does
            sWalked.resize(total);
            Walked* walked = sWalked.data();
            const FSGDDArena* shared_arena = &arena;
            const U32 epoch = arena.epoch();
            fsGDDParallelFor(total, [begin, walked, shared_arena](size_t from, size_t to)
            {
                for (size_t n = from; n < to; ++n)
                {
                    shared_arena->prefetchAhead(begin + n, (ptrdiff_t)(to - n));
                    walk_batch(*begin[n], shared_arena, walked[n]);
                }
            });
            for (size_t n = 0; n < total; ++n)
            {
                if (n + 4 < total)
                {
                    _mm_prefetch((const char*)&walked[n + 4], _MM_HINT_T0);
                }
                ++sStatBatches;
                ++batches;
                handle(walked[n], epoch);
            }
        }
        else
        {
            for (LLCullResult::drawinfo_iterator i = begin; i != end; )
            {
                arena.prefetchAhead(i, end - i);
                LLDrawInfo& params = **i;
                LLCullResult::increment_iterator(i, end);
                ++sStatBatches;
                ++batches;

                // rigged: as pushRiggedGLTFBatch, which draws nothing (and binds nothing) for a batch without avatar,
                // skin or palette yet
                if (sRiggedPass && !FSSkinPaletteBuffer::drawable(params))
                {
                    continue;
                }
                Walked w;
                walk_batch(params, nullptr, w); // no arena: handle asks find()
                handle(w, 0);
            }
        }

        emit_grouped();
        fsGDDLap(FS_GDD_STAGE_RECORDS);

        if (cache)
        {
            sMatrices.record(nullptr);
            fsGDDLap(FS_GDD_STAGE_RECORDS);
            if (sKeepable && !sCommands.empty())
            {
                keep(key, hash, begin, end, batches);
            }
            else
            {
                sCache.countUnkept();
            }
            fsGDDLap(FS_GDD_STAGE_CACHE);
        }
    }

    // the arena, the record attribute and the storage buffers for program `which` (bound)
    void setup_inputs(U32 which)
    {
        // the record attribute goes into the global vertex array object, never a buffer's own
        LLVertexBuffer::fsUseDefaultVAO();
        if (sRiggedPass)
        {   // the skinned branch of pbropaqueV.glsl projects with the projection_matrix uniform (the static one only
            // reads the records' matrices). Only gGL's sync sets it, which every stock draw goes through and a
            // multi-draw doesn't: left unset it is all zeros and every rigged vertex collapses to one point.
            gGL.syncMatrices();
        }
        sMatrices.bindBase(FS_GDD_PBR_MATRIX_BINDING);
        sCurMaterials->bindBase(GL_SHADER_STORAGE_BUFFER, FS_GDD_PBR_MATERIAL_BINDING);
        if (sRiggedPass)
        {   // the palette buffer whole; the records hold the offsets
            glBindBufferBase(GL_SHADER_STORAGE_BUFFER, FS_GDD_PBR_SKIN_BINDING, FSSkinPaletteBuffer::glName());
        }
        sCurIndirect->bind(GL_DRAW_INDIRECT_BUFFER);
        const GLuint record = (GLuint)sRecordAttrib[which];
        sCurRecords->bind(GL_ARRAY_BUFFER);
        glEnableVertexAttribArray(record);
        glVertexAttribIPointer(record, 4, GL_UNSIGNED_INT, sizeof(Record), sCurRecords->at(0));
        glVertexAttribDivisor(record, 1);
        sPassArena->bindForDraw(FS_GDD_PBR_ATTRIBS | (sRiggedPass ? LLVertexBuffer::MAP_WEIGHT4 : 0));
    }

    // undo setup_inputs: the program's attribute mask doesn't have the record's location, so LLVertexBuffer
    // expects it off and undivided
    void finish_inputs(U32 which)
    {
        const GLuint record = (GLuint)sRecordAttrib[which];
        glVertexAttribDivisor(record, 0);
        glDisableVertexAttribArray(record);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, FS_GDD_PBR_MATRIX_BINDING, 0);
        if (sRiggedPass)
        {
            glBindBufferBase(GL_SHADER_STORAGE_BUFFER, FS_GDD_PBR_SKIN_BINDING, 0);
        }
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, FS_GDD_PBR_MATERIAL_BINDING, 0);  // also unbinds the generic binding
        glBindBuffer(GL_DRAW_INDIRECT_BUFFER, 0);
        LLVertexBuffer::unbind();   // the next setBuffer() binds and sets up its own attributes again
    }

    // Where the multi-draws find the command `offset` bytes in
    const void* indirect_at(size_t offset)
    {
        return sCurIndirect->at(offset);
    }

    // One multi-draw op
    void multi_draw(const Op& op)
    {
        if (!sPassArena->useSource(op.mSource))
        {   // FSPerfGeometryStore: its vertices can't be bound (not expected)
            return;
        }
        glMultiDrawElementsIndirect(GL_TRIANGLES, GL_UNSIGNED_SHORT, indirect_at((size_t)op.mFirst * sizeof(FSGDDDrawCommand)),
                                    (GLsizei)op.mCount, 0);
    }

    // One batch the stock way: pushGLTFBatch, or for a rigged pass pushRiggedGLTFBatch (its palette's range
    // first; build left only batches that have one). The pass's stock program must be bound.
    void push_stock(LLDrawInfo& params, LLFetchedGLTFMaterial*& last_mat, LLViewerTexture*& last_tex)
    {
        if (sRiggedPass && !LLRenderPass::uploadMatrixPalette(params.mAvatar, params.mSkinInfo.get()))
        {
            return;
        }
        LLRenderPass::pushGLTFBatch(params, last_mat, last_tex);
    }

    // Rigged pass: every palette it draws with into the palette buffer, and the offsets into the records
    bool assign_palettes()
    {
        if (!FSSkinPaletteBuffer::place(sCur->mParams, sStockRigged, sPaletteOffsets, sPaletteGeneration) ||
            sPaletteOffsets.size() != sCur->mRecords.size())
        {
            return false;
        }
        for (size_t c = 0; c < sCur->mRecords.size(); ++c)
        {
            sCur->mRecords[c].mSkin = (sCur->mRecords[c].mSkin & FS_GDD_SKIN_KEPT_BITS) | sPaletteOffsets[c];
        }
        return true;
    }

    // Draws the ops. The stock program is bound on entry and on return. False if a GPU-driven program
    // couldn't be bound before anything was drawn (then nothing was).
    bool execute(U32& calls, U32& switches)
    {
        LL_PROFILE_ZONE_NAMED_CATEGORY_DRAWPOOL("gdd pbr execute");
        LL_PROFILE_GPU_ZONE("gdd pbr");
        // the rigged pass apart: zone "gbuffer rigged" of the FSGPUTimings log, inside the pass's zone
        std::optional<LLFSGPUZone::Scope> rigged_zone;
        if (sRiggedPass)
        {
            rigged_zone.emplace("gbuffer rigged");
        }

        // a kept pass used again (the build cache) has its commands, records and materials up already
        if (sUploads & UPLOAD_COMMANDS)
        {
            sCurIndirect->upload(GL_DRAW_INDIRECT_BUFFER, sCur->mCommands.data(), sCur->mCommands.size() * sizeof(FSGDDDrawCommand));
        }
        if (sUploads & UPLOAD_RECORDS)
        {
            sCurRecords->upload(GL_ARRAY_BUFFER, sCur->mRecords.data(), sCur->mRecords.size() * sizeof(Record));
        }
        sMatrices.upload();
        if (sUploads & UPLOAD_MATERIALS)
        {
            sCurMaterials->upload(GL_SHADER_STORAGE_BUFFER, sCur->mMaterials.data(), sCur->mMaterials.size() * sizeof(Material));
        }
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
        glBindBuffer(GL_DRAW_INDIRECT_BUFFER, 0);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        LLVertexBuffer::sGLRenderBuffer = 0;    // or the next setBuffer of the buffer it named skips binding it

        LLGLSLShader* stock = sStockProgram;
        const U32 base = sRiggedPass ? FS_GDD_PBR_RIGGED : 0;
        S32 current = -1;                       // GPU-driven program bound (program()), -1 stock
        bool drew = false;
        LLFetchedGLTFMaterial* stock_mat = nullptr;     // pushGLTFBatch's material cache
        LLViewerTexture* stock_tex = nullptr;
        LLFetchedGLTFMaterial* bound_mat = nullptr;     // last material bound for gFSGDDPBRProgram
        LLViewerTexture* bound_tex = nullptr;

        for (const Op& op : sCur->mOps)
        {
            if (op.mKind == OP_STOCK)
            {
                if (current >= 0)
                {
                    finish_inputs(current);
                    stock->bind();
                    current = -1;
                    stock_mat = nullptr;    // the GPU-driven program may have bound other textures on the units
                    ++switches;
                }
                push_stock(*op.mParams, stock_mat, stock_tex);
                drew = true;
                continue;
            }

            if (sRiggedPass && FSSkinPaletteBuffer::generation() != sPaletteGeneration)
            {   // the palette buffer was replaced after the offsets were taken (not expected: place() put every
                // palette of the pass in it); the run the stock way, which binds each palette again
                LL_WARNS_ONCE("Rendering") << "GPU-driven rigged: the palette buffer was replaced mid PBR pass" << LL_ENDL;
                if (current >= 0)
                {
                    finish_inputs(current);
                    stock->bind();
                    current = -1;
                    stock_mat = nullptr;
                    ++switches;
                }
                for (U32 c = op.mFirst; c < op.mFirst + op.mCount; ++c)
                {
                    push_stock(*sCur->mParams[c], stock_mat, stock_tex);
                }
                drew = true;
                continue;
            }

            const S32 which = (S32)(base + (op.mKind == OP_BINDLESS ? 1 : 0));
            if (current != which)
            {
                if (current >= 0)
                {
                    finish_inputs(current);
                }
                if (!bind_program(which))
                {
                    stock->bind();
                    if (!drew)
                    {
                        return false;
                    }
                    // not expected (fsGDDDrawPBR bound both programs once already); the rest of the pass goes
                    // the stock way, in order
                    LL_WARNS_ONCE("Rendering") << "GPU-driven PBR: a program failed to bind mid pass" << LL_ENDL;
                    stock_mat = nullptr;
                    for (size_t i = &op - sCur->mOps.data(); i < sCur->mOps.size(); ++i)
                    {
                        const Op& rest = sCur->mOps[i];
                        if (rest.mKind == OP_STOCK)
                        {
                            push_stock(*rest.mParams, stock_mat, stock_tex);
                        }
                        else
                        {
                            for (U32 c = rest.mFirst; c < rest.mFirst + rest.mCount; ++c)
                            {
                                push_stock(*sCur->mParams[c], stock_mat, stock_tex);
                            }
                        }
                    }
                    return true;
                }
                if (current < 0)
                {
                    ++switches;
                }
                current = which;
                setup_inputs(which);
                bound_mat = nullptr;
            }
            if (op.mKind == OP_BOUND && (op.mMat != bound_mat || op.mTex != bound_tex))
            {
                op.mMat->bind(op.mTex);
                bound_mat = op.mMat;
                bound_tex = op.mTex;
            }
            LLGLDisable cull_face(op.mDoubleSided ? GL_CULL_FACE : 0);
            multi_draw(op);
            ++calls;
            drew = true;
        }
        if (current >= 0)
        {
            finish_inputs(current);
            stock->bind();
        }
        STOP_GLERROR;
        return true;
    }

    // FSPerfGPUDrivenPBRVerify: the batches drawn from the arena again, the stock way, colour and depth writes
    // off, depth test GL_LESS against what the multi-draws left. The stock program must be bound.
    void verify_against_stock()
    {
        if (sCur->mParams.empty())
        {
            return;
        }
        LL_PROFILE_ZONE_NAMED_CATEGORY_DRAWPOOL("gdd pbr verify");

        static LLFrameTimer error_timer;
        fsGDDCheckGLError(error_timer, "FSPerfGPUDrivenPBRVerify", "PBR");

        // arena copies against their sources, a couple per pass
        sStatMismatches += fsGDDVerifyArenaCopies(*sPassArena, sCur->mParams,
                                                  [](LLDrawInfo* params) { return params->mVertexBuffer.get(); },
                                                  "FSPerfGPUDrivenPBRVerify");

        const GLuint samples = fsGDDNearerSamples(sQuery, false, [&]()
        {
            LLFetchedGLTFMaterial* last_mat = nullptr;
            LLViewerTexture* last_tex = nullptr;
            for (LLDrawInfo* params : sCur->mParams)
            {
                push_stock(*params, last_mat, last_tex);
            }
        });
        if (samples)
        {
            ++sStatMismatches;
            static LLFrameTimer warn_timer;
            if (fsGDDWarnDue(warn_timer))
            {
                LL_WARNS("Rendering") << "FSPerfGPUDrivenPBRVerify: " << samples << " samples of " << sCur->mParams.size()
                                      << " stock PBR batches are nearer than the multi-draw depth; "
                                      << sStatMismatches << " mismatches so far" << LL_ENDL;
            }
        }
    }

    void log_stats()
    {
        static LLFrameTimer timer;
        if (timer.getElapsedTimeF32() < 10.f)
        {
            return;
        }
        timer.reset();
        const std::string reasons = fsGDDCountList(sStatReasons, R_COUNT, reason_name);
        U32 handle_textures = 0;
        {
            std::lock_guard<std::mutex> lock(sHandleMutex);
            handle_textures = (U32)sHandles.size();
        }
        // texture lookups without a handle by cause, across every GDD pass (PBR, materials, legacy, alpha, shadows)
        static const char* no_handle_names[NH_COUNT] = { "not a fetched texture", "not loaded", "not 2D", "options pending",
                                                         "moved by a partial update", "compressed", "driver gave none",
                                                         "being made" };
        const std::string no_handle = fsGDDCountList(sStatNoHandle, NH_COUNT, [](U32 r) { return no_handle_names[r]; });
        // handles and textures held until the GPU finished the frames that may sample them (FSGLRetire)
        const FSGLRetire::Stats retire = FSGLRetire::takeStats();
        LL_INFOS("FSGPUDrivenPBR") << "GPU-driven PBR, last 10 s: " << sStatPasses << " passes, " << sStatBatches
                                   << " batches (" << sStatBindless << " bindless, " << sStatBound
                                   << " bound textures) in " << sStatCalls << " multi-draw calls, "
                                   << sStatSwitches << " program switches; stock path or bound textures for: "
                                   << reasons << "; arena "
                                   << fsGDDArenaSummary(sArena) << "; rigged arena "
                                   << fsGDDArenaSummary(sRiggedArena) << "; bindless "
                                   << handle_textures << " textures, " << sResident << " resident handles, "
                                   << sStatHandlesMade << " made, " << sStatHandleFailures << " failed, "
                                   << sStatUnlocks << " dropped for texture changes, " << sStatPreviousHandle
                                   << " lookups served by the previous texture's handle; retired behind GPU fences: "
                                   << retire.mHandlesRetired << " handles, " << retire.mTexturesRetired << " textures, "
                                   << retire.mWaiting << " waiting, " << retire.mReleasedEarly
                                   << " released early; lookups without a handle: "
                                   << no_handle << "; " << sStatMismatches
                                   << " verify mismatches" << LL_ENDL;
        sStatPasses = sStatBatches = sStatBindless = sStatBound = sStatCalls = sStatSwitches = 0;
        sStatHandlesMade = sStatHandleFailures = sStatUnlocks = sStatPreviousHandle = 0;
        sArena.clearCounts();
        sRiggedArena.clearCounts();
    }
}

namespace
{
    // fsGDDDrawPBR (rigged false) and fsGDDDrawRiggedPBR (rigged true)
    bool draw_pbr(U32 type, bool rigged);
}

bool fsGDDDrawPBR(U32 type)
{
    // before any early return, so idle handles go non resident and away also while no PBR batch (or no
    // bindless one) is drawn; cheap, it does something every 120 frames
    sweep_handles(LLFrameTimer::getFrameCount());
    return draw_pbr(type, false);
}

bool fsGDDDrawRiggedPBR(U32 type)
{
    if (!fsGDDRiggedEnabled())
    {
        return false;
    }
    return draw_pbr(type, true);
}

namespace
{
bool draw_pbr(U32 type, bool rigged)
{
    // the stock program the pool bound: gDeferredPBROpaqueProgram, or for the rigged pass its skinned variant
    LLGLSLShader* stock = rigged ? gDeferredPBROpaqueProgram.mRiggedVariant : &gDeferredPBROpaqueProgram;
    const U32 base = rigged ? FS_GDD_PBR_RIGGED : 0;
    if (!fsGDDEnabled() || !gGLManager.mFSHasGPUDrivenDraws || !stock || (rigged && stock == &gDeferredPBROpaqueProgram) ||
        !program_usable(base) || LLGLSLShader::sCurBoundShaderPtr != stock || LLPipeline::sShadowRender)
    {
        return false;
    }
    auto* begin = gPipeline.beginRenderMap(type);
    auto* end = gPipeline.endRenderMap(type);
    if (begin == end)
    {
        return false;
    }
    LL_PROFILE_ZONE_SCOPED_CATEGORY_DRAWPOOL;
    static LLCachedControl<bool> verify(gSavedSettings, "FSPerfGPUDrivenPBRVerify", false);
    static LLCachedControl<bool> stats(gSavedSettings, "FSPerfGPUDrivenPBRStats", false);

    // The first bind of each program finds its inputs; do that now, so a failure leaves the whole pass
    // to the stock loop rather than part of it
    if (!sInputsReady[base])
    {
        const bool ready = bind_program(base);
        stock->bind();
        if (!ready)
        {
            return false;
        }
    }
    bool bindless = fsGDDBindlessEnabled() && sBindlessTested > 0 && program_usable(base + 1);
    if (bindless && !sInputsReady[base + 1])
    {
        bindless = bind_program(base + 1);
        stock->bind();
    }

    // The environment uniforms (LLEnvironment marks the programs of the shader list dirty when they change,
    // and the stock program took them when the pool bound it); ours aren't in that list, so they take the
    // current values at their first bind in each pass
    program(base).mUniformsDirty = true;
    program(base + 1).mUniformsDirty = true;

    sRiggedPass = rigged;
    sStockProgram = stock;
    sPassArena = rigged ? &sRiggedArena : &sArena;
    {
        LL_PROFILE_ZONE_NAMED_CATEGORY_DRAWPOOL("gdd pbr build");
        // The build cache: not while verifying, which checks what a build makes. The key keeps the main view's pass
        // apart from the reflection probe faces' (gCubeSnapshot), and each face's apart (cube_face_key): the probes
        // render first in a frame, and a face is drawn again a few frames on (the radiance pass, the realtime probe).
        U64 key = ((U64)type << 32) | (gCubeSnapshot ? 4 : 0) | (bindless ? 2 : 0);
        const U64 face_key = gCubeSnapshot ? cube_face_key(get_current_modelview()) : 0;
        key |= face_key;
        const bool cache = !verify && (!gCubeSnapshot || face_key);
        build(begin, end, bindless, cache, key);
    }
    if (rigged && !sCur->mCommands.empty() && !assign_palettes())
    {   // no buffer, or it never held still: the stock loop draws the pass
        LL_WARNS_ONCE("Rendering") << "GPU-driven rigged: the joint palettes could not be put in the palette buffer; "
                                   << "a rigged PBR pass is drawn as before" << LL_ENDL;
        return false;
    }
    if (sCur->mCommands.empty())
    {   // nothing from the arena: the stock loop draws exactly the same
        if (verify || stats)
        {
            ++sStatPasses;
            log_stats();
        }
        return false;
    }

    U32 calls = 0;
    U32 switches = 0;
    if (!execute(calls, switches))
    {
        return false;
    }

    if (verify)
    {
        verify_against_stock();
    }
    gGL.loadMatrix(gGLModelView);
    gGLLastMatrix = NULL;

    if (verify || stats)
    {
        ++sStatPasses;
        sStatCalls += calls;
        sStatSwitches += switches;
        log_stats();
    }
    return true;
}
} // namespace

void fsGDDPBRMaterialChanged(const LLFetchedGLTFMaterial* mat)
{
    if (mat->mFSGDDRecordSlot < sMaterialRecords.size() && sMaterialRecords[mat->mFSGDDRecordSlot].mMat == mat)
    {
        sMaterialRecords[mat->mFSGDDRecordSlot].mNames[0] = 0; // it no longer stands past its epoch
        ++sHandleEpoch; // and the kept passes check theirs now, not in a few frames
    }
}

U32 fsGDDKeptCheckFrames()
{
    return material_check_frames();
}
