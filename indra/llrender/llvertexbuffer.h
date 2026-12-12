/**
 * @file llvertexbuffer.h
 * @brief LLVertexBuffer wrapper for OpengGL vertex buffer objects
 *
 * $LicenseInfo:firstyear=2003&license=viewerlgpl$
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

#ifndef LL_LLVERTEXBUFFER_H
#define LL_LLVERTEXBUFFER_H

#include "llgl.h"
#include "v2math.h"
#include "v3math.h"
#include "v4math.h"
#include "v4coloru.h"
#include "llstrider.h"
#include "llrender.h"
#include "lltrace.h"
#include "fsgeometrystore.h" // <FS:Trish/> FSPerfGeometryStore
#include <set>
#include <vector>
#include <list>
#include <glm/gtc/matrix_transform.hpp>

#define LL_MAX_VERTEX_ATTRIB_LOCATION 64

//============================================================================
// NOTES
// Threading:
//  All constructors should take an 'create' paramater which should only be
//  'true' when called from the main thread. Otherwise createGLBuffer() will
//  be called as soon as getVertexPointer(), etc is called (which MUST ONLY be
//  called from the main (i.e OpenGL) thread)


//============================================================================
// base class
class LLPrivateMemoryPool;
class LLVertexBuffer;

class LLVertexBufferData
{
public:
    LLVertexBufferData()
        : mVB(nullptr)
        , mMode(0)
        , mCount(0)
        , mTexName(0)
        , mProjection(glm::identity<glm::mat4>())
        , mModelView(glm::identity<glm::mat4>())
        , mTexture0(glm::identity<glm::mat4>())
    {}
    LLVertexBufferData(LLVertexBuffer* buffer, U8 mode, U32 count, U32 tex_name, const glm::mat4& model_view, const glm::mat4& projection, const glm::mat4& texture0)
        : mVB(buffer)
        , mMode(mode)
        , mCount(count)
        , mTexName(tex_name)
        , mProjection(model_view)
        , mModelView(projection)
        , mTexture0(texture0)
    {}
    void drawWithMatrix();
    void draw();
    LLPointer<LLVertexBuffer> mVB;
    U8 mMode;
    U32 mCount;
    U32 mTexName;
    glm::mat4 mProjection;
    glm::mat4 mModelView;
    glm::mat4 mTexture0;
};
typedef std::list<LLVertexBufferData> buffer_data_list_t;

class LLVertexBuffer final : public LLRefCount
{
public:
    struct MappedRegion
    {
        U32 mStart;
        U32 mEnd;
    };

    LLVertexBuffer(const LLVertexBuffer& rhs) = delete;
    const LLVertexBuffer& operator=(const LLVertexBuffer& rhs) = delete;

    static void initClass(LLWindow* window);
    static void cleanupClass();
    static void setupClientArrays(U32 data_mask);
    static void drawArrays(U32 mode, const std::vector<LLVector3>& pos);
    static void drawElements(U32 mode, const LLVector4a* pos, const LLVector2* tc, U32 num_indices, const U16* indicesp);

    static void unbind(); //unbind any bound vertex buffer

    // <FS:Beq> Make external VAO changes invalidate the layout cache.
    // Call after switching/creating the current VAO or otherwise changing its
    // attribute pointers outside setupVertexBuffer(). Does not issue GL calls.
    static void invalidateAttributeSetup();
    // </FS:Beq>

    //get the size of a vertex with the given typemask
    static U32 calcVertexSize(const U32& typemask);

    //get the size of a buffer with the given typemask and vertex count
    //fill offsets with the offset of each vertex component array into the buffer
    // indexed by the following enum
    static U32 calcOffsets(const U32& typemask, U32* offsets, U32 num_vertices);

    // flush any pending mapped buffers
    static void flushBuffers();

    // <FS:Trish> Parallel geometry (FSPerfParallelGeometry, newview/fsparallelgeometry.cpp).
    // mapVertexBuffer/mapIndexBuffer touch the per-buffer region lists and the global mapped
    // buffer list, which only the main thread may do. A worker filling vertex data installs a
    // recorder for its thread: the map calls then only return the pointer and log the call,
    // and the main thread replays the log (fsReplayMap) before anything is flushed.
    struct FSMapRecord
    {
        LLVertexBuffer* mBuffer;
        S32 mType;      // AttributeType, or -1 for the index buffer
        U32 mIndex;
        S32 mCount;
    };
    struct FSMapRecorder
    {
        static constexpr U32 MAX_RECORDS = 16;
        FSMapRecord mRecords[MAX_RECORDS];
        U32 mCount = 0;
        bool mOverflow = false;
    };
    // main thread: true while any thread may have a recorder installed
    static void fsSetMapRecordingActive(bool active);
    // install (or with nullptr remove) the recorder for the calling thread
    static void fsSetThreadMapRecorder(FSMapRecorder* recorder);
    // main thread: perform a recorded map call for real
    static void fsReplayMap(const FSMapRecord& record);
    // </FS:Trish>

    // <FS:Trish> FSPerfVertexArrayObjects: a buffer drawn more than once keeps vertex array
    // objects of its own, one per shader attribute mask (up to FS_VAOS_PER_BUFFER), holding its
    // attribute layout, enabled arrays and index buffer. setBuffer() then binds one object
    // instead of binding both buffers and setting every attribute pointer again; buffers drawn
    // in only one frame (immediate mode batches, often drawn several times within it) keep the
    // old path, or objects were made and thrown away every frame. Everything else, including code that
    // sets attributes itself, works on the global object LLRender::init creates: it calls
    // fsUseDefaultVAO() first, and so do unbind(), setupClientArrays() and every path that binds
    // an index buffer for an upload. Main thread only.
    static void fsSetVAOEnabled(bool enabled);
    // LLRender::init: the global object, bound; a new context invalidates every buffer's objects
    static void fsSetDefaultVAO(U32 vao);
    // binds the global object if a buffer's own is bound
    static void fsUseDefaultVAO()
    {
        if (sFSBoundVAO != sFSDefaultVAO)
        {
            fsBindDefaultVAO();
        }
    }
    // a buffer name is about to be deleted: the binding trackers must not take it for bound
    static void fsForgetDeletedBuffer(U32 name);
    // </FS:Trish>

    //WARNING -- when updating these enums you MUST
    // 1 - update LLVertexBuffer::sTypeSize
    // 2 - update LLVertexBuffer::vb_type_name
    // 3 - add a strider accessor
    // 4 - modify LLVertexBuffer::setupVertexBuffer
    // 6 - modify LLViewerShaderMgr::mReservedAttribs

    // clang-format off
    enum AttributeType {                      // Shader attribute name, set in LLShaderMgr::initAttribsAndUniforms()
        TYPE_VERTEX = 0,        //  "position"
        TYPE_NORMAL,            //  "normal"
        TYPE_TEXCOORD0,         //  "texcoord0"
        TYPE_TEXCOORD1,         //  "texcoord1"
        TYPE_TEXCOORD2,         //  "texcoord2"
        TYPE_TEXCOORD3,         //  "texcoord3"
        TYPE_COLOR,             //  "diffuse_color"
        TYPE_EMISSIVE,          //  "emissive"
        TYPE_TANGENT,           //  "tangent"
        TYPE_WEIGHT,            //  "weight"
        TYPE_WEIGHT4,           //  "weight4"
        TYPE_CLOTHWEIGHT,       //  "clothing"
        TYPE_JOINT,             //  "joint"
        TYPE_TEXTURE_INDEX,     //  "texture_index"
        TYPE_MAX,   // TYPE_MAX is the size/boundary marker for attributes that go in the vertex buffer
        TYPE_INDEX, // TYPE_INDEX is beyond _MAX because it lives in a separate (index) buffer
    };
    // clang-format on

    enum {
        MAP_VERTEX = (1<<TYPE_VERTEX),
        MAP_NORMAL = (1<<TYPE_NORMAL),
        MAP_TEXCOORD0 = (1<<TYPE_TEXCOORD0),
        MAP_TEXCOORD1 = (1<<TYPE_TEXCOORD1),
        MAP_TEXCOORD2 = (1<<TYPE_TEXCOORD2),
        MAP_TEXCOORD3 = (1<<TYPE_TEXCOORD3),
        MAP_COLOR = (1<<TYPE_COLOR),
        MAP_EMISSIVE = (1<<TYPE_EMISSIVE),
        MAP_TANGENT = (1<<TYPE_TANGENT),
        MAP_WEIGHT = (1<<TYPE_WEIGHT),
        MAP_WEIGHT4 = (1<<TYPE_WEIGHT4),
        MAP_CLOTHWEIGHT = (1<<TYPE_CLOTHWEIGHT),
        MAP_JOINT = (1<<TYPE_JOINT),
        MAP_TEXTURE_INDEX = (1<<TYPE_TEXTURE_INDEX),
    };

protected:
    friend class LLRender;

    ~LLVertexBuffer(); // use unref()

    void setupVertexBuffer();

    void    genBuffer(U32 size);
    void    genIndices(U32 size);
    bool    createGLBuffer(U32 size);
    bool    createGLIndices(U32 size);
    void    destroyGLBuffer();
    void    destroyGLIndices();
    bool    updateNumVerts(U32 nverts);
    bool    updateNumIndices(U32 nindices);

public:
    LLVertexBuffer(U32 typemask);

    // allocate buffer
    bool    allocateBuffer(U32 nverts, U32 nindices);

    // map for data access (see also getFooStrider below)
    U8*     mapVertexBuffer(AttributeType type, U32 index, S32 count = -1);
    U8*     mapIndexBuffer(U32 index, S32 count = -1);

    // synonym for flushBuffers
    void    unmapBuffer();

    // set for rendering
    // assumes (and will assert on) the following:
    //      - this buffer has no pending unmapBuffer call
    //      - a shader is currently bound
    //      - This buffer has sufficient attributes within it to satisfy the needs of the currently bound shader
    void    setBuffer();

    // Only call each getVertexPointer, etc, once before calling unmapBuffer()
    // call unmapBuffer() after calls to getXXXStrider() before any calls to setBuffer()
    // example:
    //   vb->getVertexBuffer(verts);
    //   vb->getNormalStrider(norms);
    //   setVertsNorms(verts, norms);
    //   vb->unmapBuffer();
    bool getVertexStrider(LLStrider<LLVector3>& strider, U32 index=0, S32 count = -1);
    bool getVertexStrider(LLStrider<LLVector4a>& strider, U32 index=0, S32 count = -1);
    bool getIndexStrider(LLStrider<U16>& strider, U32 index=0, S32 count = -1);
    bool getTexCoord0Strider(LLStrider<LLVector2>& strider, U32 index=0, S32 count = -1);
    bool getTexCoord1Strider(LLStrider<LLVector2>& strider, U32 index=0, S32 count = -1);
    bool getTexCoord2Strider(LLStrider<LLVector2>& strider, U32 index=0, S32 count = -1);
    bool getNormalStrider(LLStrider<LLVector3>& strider, U32 index=0, S32 count = -1);
    bool getNormalStrider(LLStrider<LLVector4a>& strider, U32 index = 0, S32 count = -1);
    bool getTangentStrider(LLStrider<LLVector3>& strider, U32 index=0, S32 count = -1);
    bool getTangentStrider(LLStrider<LLVector4a>& strider, U32 index=0, S32 count = -1);
    bool getColorStrider(LLStrider<LLColor4U>& strider, U32 index=0, S32 count = -1);
    bool getEmissiveStrider(LLStrider<LLColor4U>& strider, U32 index=0, S32 count = -1);
    bool getWeightStrider(LLStrider<F32>& strider, U32 index=0, S32 count = -1);
    // <FS:Ansariel> Vectorized Weight4Strider and ClothWeightStrider by Drake Arconis
    //bool getWeight4Strider(LLStrider<LLVector4>& strider, U32 index=0, S32 count = -1);
    //bool getClothWeightStrider(LLStrider<LLVector4>& strider, U32 index=0, S32 count = -1);
    bool getWeight4Strider(LLStrider<LLVector4a>& strider, U32 index=0, S32 count = -1);
    bool getClothWeightStrider(LLStrider<LLVector4a>& strider, U32 index=0, S32 count = -1);
    // </FS:Ansariel>

    void setPositionData(const LLVector4a* data);
    void setNormalData(const LLVector4a* data);
    void setTangentData(const LLVector4a* data);
    void setWeight4Data(const LLVector4a* data);
    void setJointData(const U64* data);
    void setTexCoord0Data(const LLVector2* data);
    void setTexCoord1Data(const LLVector2* data);
    void setColorData(const LLColor4U* data);
    void setIndexData(const U16* data);
    void setIndexData(const U32* data);

    void setPositionData(const LLVector4a* data, U32 offset, U32 count);
    void setNormalData(const LLVector4a* data, U32 offset, U32 count);
    void setTangentData(const LLVector4a* data, U32 offset, U32 count);
    void setWeight4Data(const LLVector4a* data, U32 offset, U32 count);
    void setJointData(const U64* data, U32 offset, U32 count);
    void setTexCoord0Data(const LLVector2* data, U32 offset, U32 count);
    void setTexCoord1Data(const LLVector2* data, U32 offset, U32 count);
    void setColorData(const LLColor4U* data, U32 offset, U32 count);
    void setIndexData(const U16* data, U32 offset, U32 count);
    void setIndexData(const U32* data, U32 offset, U32 count);


    U32 getNumVerts() const                 { return mNumVerts; }
    U32 getNumIndices() const               { return mNumIndices; }

    U32 getTypeMask() const                 { return mTypeMask; }
    bool hasDataType(AttributeType type) const { return ((1 << type) & getTypeMask()); }
    U32 getSize() const                     { return mSize; }
    U32 getIndicesSize() const              { return mIndicesSize; }
    U8* getMappedData() const               { return mMappedData; }
    U8* getMappedIndices() const            { return mMappedIndexData; }
    U32 getOffset(AttributeType type) const { return mOffsets[type]; }

    // these functions assume (and assert on) the current VBO being bound
    // Detailed error checking can be enabled by setting gDebugGL to true
    void draw(U32 mode, U32 count, U32 indices_offset) const;
    void drawArrays(U32 mode, U32 offset, U32 count) const;
    void drawRange(U32 mode, U32 start, U32 end, U32 count, U32 indices_offset) const;

    // draw without syncing matrices.  If you're positive there have been no matrix
    // since the last call to syncMatrices, this is much faster than drawRange
    void drawRangeFast(U32 mode, U32 start, U32 end, U32 count, U32 indices_offset) const;

    //for debugging, validate data in given range is valid
    bool validateRange(U32 start, U32 end, U32 count, U32 offset) const;

    #if LL_PROFILER_ENABLE_RENDER_DOC
    void setLabel(const char* label);
    #endif

    void clone(LLVertexBuffer& target) const;

    // <FS:Trish> Changes whenever vertex data is written (the GPU-driven draws' arena copies);
    // it is drawn from one counter for all buffers, so a new buffer at a freed buffer's address
    // never repeats the old value.
    U32 getFSContentSerial() const          { return mFSContentSerial; }
    // </FS:Trish>
    // <FS:Trish> Single pass sun shadow cascades (FSPerfShadowSinglePass): while non-zero, drawRange()
    // draws this many instances, one per cascade the batch goes to. Zero everywhere else.
    static U32 sFSInstanceCount;
    // </FS:Trish>
    // <FS:Trish> FSRenderSkinOnce (newview/fsskinonce.cpp): drawRange() calls the hook before each draw made with
    // an object skinning program. The hook may point the position, normal and tangent attributes at vertices
    // skinned earlier in the frame (fsBindPreskinned: one region of capacity vertices of 16 bytes each per
    // attribute in gl_buffer, the draw's vertex i at first + i) or put them back (fsEndPreskinned). Only ever
    // done in the global vertex array object, never in a buffer's own one; any setupVertexBuffer(), program
    // bind or layout invalidation puts the buffer's own attributes back. Null: nothing changes.
    typedef void (*fs_skin_once_hook_t)(const LLVertexBuffer* vb, U32 start, U32 end);
    static fs_skin_once_hook_t sFSSkinOnceHook;
    // Asked by setBuffer() (FSPerfVertexArrayObjects): the draws of this buffer with the bound program will read
    // its skinned copy, so it is set up in the global object they use instead of in its own one
    typedef bool (*fs_skin_once_serves_t)(const LLVertexBuffer* vb);
    static fs_skin_once_serves_t sFSSkinOnceServes;
    bool fsBindPreskinned(U32 gl_buffer, U32 first, U32 capacity) const; // true: pointers changed
    void fsEndPreskinned() const;
    // </FS:Trish>
    // <FS:Trish> GPU-driven draws (FSPerfGPUDrivenDraws, newview/fsgpudrivendraws.cpp) copy the positions and
    // indices of this buffer into shared arenas on the GPU.
    U32 getFSGLBuffer() const               { return mGLBuffer; }
    U32 getFSGLIndices() const              { return mGLIndices; }
    // <FS:Trish> The GPU-driven arenas (newview/fsgddarena.cpp) remember this buffer's entry here, so
    // a lookup is a pointer read instead of a hash map search. The arena's epoch moves on whenever it
    // drops entries, which makes every remembered one stale.
    // the shadow, PBR, legacy (FSPerfGPUDrivenLegacy), material (FSPerfGPUDrivenMaterials), their three rigged ones
    // (FSPerfGPUDrivenRigged), alpha tested shadow (FSPerfGPUDrivenShadowAlpha) and alpha and rigged alpha
    // (FSPerfGPUDrivenAlpha) arenas: one slot each (FSGDDArena asserts it)
    static constexpr U32 FS_ARENA_SLOTS = 10;
    void* getFSArenaEntry(U32 slot, U32 epoch) const
    {
        return slot < FS_ARENA_SLOTS && mFSArenaEpoch[slot] == epoch ? mFSArenaEntry[slot] : nullptr;
    }
    void setFSArenaEntry(U32 slot, void* entry, U32 epoch) const
    {
        if (slot < FS_ARENA_SLOTS)
        {
            mFSArenaEntry[slot] = entry;
            mFSArenaEpoch[slot] = epoch;
        }
    }
    // </FS:Trish>
    U32 getFSIndicesType() const            { return mIndicesType; }
    bool isFSMapped() const                 { return mMapped; }
    // <FS:Trish> FSPerfGeometryStore (fsgeometrystore.h). A buffer in the store has no GL buffers of its own: its
    // vertices and indices are a slice of a store chunk, one GL buffer per attribute and one for the indices,
    // shared with the other buffers of its format. getFSGLBuffer() is then the chunk's position buffer and
    // getFSGLIndices() its index buffer, and getOffset() is only where an attribute is in the CPU copy: code that
    // reads the GPU copy itself asks fsAttributeLocation and fsIndexLocation, which are right for both kinds.
    bool fsInStore() const                  { return mFSStore.mChunk != nullptr; }
    const FSGeomSlice& fsStoreSlice() const { return mFSStore; }
    // The GL buffer holding type's data and the byte offset of vertex 0's value in it
    void fsAttributeLocation(AttributeType type, U32& gl_buffer, U32& offset) const;
    // The GL buffer holding the indices and the byte offset of index 0 in it
    void fsIndexLocation(U32& gl_buffer, U32& offset) const
    {
        gl_buffer = mGLIndices;
        offset = mFSIndexByteBase;
    }
    // Once a frame, main thread (llappviewer.cpp): the settings, then the store's fences and retired slices
    static void fsStoreFrame(bool enabled, U32 chunk_mb, bool verify);
    // </FS:Trish>
    // <FS:Trish> Starts loading the fields an arena lookup reads (spread over a few cache lines) into the
    // cache, a few draws ahead of the lookup, so walking a long draw list doesn't wait on each buffer
    void fsPrefetchArenaFields(U32 slot) const
    {
        _mm_prefetch((const char*)&mGLBuffer, _MM_HINT_T0);
        _mm_prefetch((const char*)&mTypeMask, _MM_HINT_T0);
        _mm_prefetch((const char*)&mFSArenaEntry[slot < FS_ARENA_SLOTS ? slot : 0], _MM_HINT_T0);
        _mm_prefetch((const char*)&mFSArenaEpoch[slot < FS_ARENA_SLOTS ? slot : 0], _MM_HINT_T0);
        _mm_prefetch((const char*)&mMapped, _MM_HINT_T0);
    }
    // </FS:Trish>
    // </FS:Trish>

protected:
    U32     mGLBuffer = 0;      // GL VBO handle
    U32     mGLIndices = 0;     // GL IBO handle
    U32     mNumVerts = 0;      // Number of vertices allocated
    U32     mNumIndices = 0;    // Number of indices allocated
    U32     mIndicesType = GL_UNSIGNED_SHORT; // type of indices in index buffer
    U32     mIndicesStride = 2;     // size of each index in bytes
    U32     mOffsets[TYPE_MAX]; // byte offsets into mMappedData of each attribute

    U8* mMappedData = nullptr;  // pointer to currently mapped data (NULL if unmapped)
    U8* mMappedIndexData = nullptr; // pointer to currently mapped indices (NULL if unmapped)

    U32     mTypeMask = 0;      // bitmask of present vertex attributes

    U32     mSize = 0;          // size in bytes of mMappedData
    U32     mIndicesSize = 0;   // size in bytes of mMappedIndexData

    std::vector<MappedRegion> mMappedVertexRegions;  // list of mMappedData byte ranges that must be sent to GL
    std::vector<MappedRegion> mMappedIndexRegions;   // list of mMappedIndexData byte ranges that must be sent to GL

    // <FS:Trish> FSPerfGeometryStore: the slice (no chunk: a stock buffer), and the byte offset of index 0 in the
    // index buffer the draws add (the slice's first index; 0 for a stock buffer)
    FSGeomSlice mFSStore;
    U32     mFSIndexByteBase = 0;
    S32     fsStoreAllocate(U32 nverts, U32 nindices);  // 1 done, 0 failed, -1 not for the store: the stock path
    void    fsStoreFree();
    void    fsStoreEvict(U32 reason);   // back to the pool with its contents (FSGeometryStore::EStock reason)
    void    fsStoreFlush(U32 target, U32 start, U32 end, const void* data, U8* dst);
    void    fsSetupStoreAttributes(U32 data_mask);
    void    fsStoreCheckDraw(U32 start, U32 end, U32 count, U32 indices_offset, bool elements) const;
    bool    fsAllocateBufferStore(U32 nverts, U32 nindices, bool& result); // allocateBuffer(): true when handled, result says how
    bool    fsFlushVBO(GLenum target, U32 start, U32 end, void* data, U8* dst); // flush_vbo(): true when nothing below applies
    bool    fsDrawRange(U32 mode, U32 start, U32 end, U32 count, U32 indices_offset) const; // drawRange(): true when drawn here
    // </FS:Trish>
    U32     mFSContentSerial;   // <FS:Trish/> see getFSContentSerial()
    mutable void* mFSArenaEntry[FS_ARENA_SLOTS] = {};   // <FS:Trish/> see getFSArenaEntry()
    mutable U32   mFSArenaEpoch[FS_ARENA_SLOTS] = {}; // <FS:Trish/> see getFSArenaEntry()

    // <FS:Trish> FSPerfVertexArrayObjects
    // six, replaced least recently used first: a buffer drawn with more attribute masks than it
    // has objects would build one on every draw
    static constexpr U32 FS_VAOS_PER_BUFFER = 6;
    struct FSVAO
    {
        U32 mMask = 0;
        U32 mVAO = 0;
        U32 mLastUse = 0;   // sFSVAOClock when last bound
    };
    FSVAO   mFSVAO[FS_VAOS_PER_BUFFER];
    U32     mFSVAOGeneration = 0;   // the context's generation the objects belong to
    U8      mFSUses = 0;            // frames the buffer was drawn in, counted to 2
    U32     mFSLastUseFrame = 0;    // sFSFrame of the last counted one
    void    fsReleaseVAOs();
    void    fsNoteArenaDeath(); // FSGDDArenaReleaseFreed, from the destructor
    static void fsBindDefaultVAO();
    static void fsDeleteDeadVAOs();     // setBuffer(): the objects of buffers destroyed off the main thread
    void    fsBindForUpload(GLenum target); // flush_vbo() without DSA: never upload into a buffer's own object
    bool    fsSetBufferVAO(U32 data_mask); // setBuffer(): true when the buffer's own object is bound
    static bool sFSVAOEnabled;
    static U32  sFSDefaultVAO;
    static U32  sFSBoundVAO;
    static U32  sFSDefaultIndices;  // the global object's index buffer while another is bound
    static U32  sFSVAOGenerationNow;
    static U32  sFSFrame;           // advanced by fsSetVAOEnabled, once a frame
    static U32  sFSVAOClock;        // advanced by every bind of a buffer's own object
    // </FS:Trish>
    // <FS:Trish> FSRenderSkinOnce: the layout (mAttributeLayoutID, 0: none) whose position, normal and tangent
    // pointers in the global object read pre-skinned vertices, and from where (fsBindPreskinned)
    static U64  sFSPreskinLayout;
    static U32  sFSPreskinBuffer;
    static U32  sFSPreskinFirst;
    static U32  sFSPreskinCapacity;
    // </FS:Trish>

private:
    // DEPRECATED
    // These function signatures are deprecated, but for some reason
    // there are classes in an external package that depend on LLVertexBuffer

    // TODO: move these classes into viewer repository
    friend class LLNavShapeVBOManager;
    friend class LLNavMeshVBOManager;

    void flush_vbo(GLenum target, U32 start, U32 end, void* data, U8* dst);

    U8* fsRecordMap(S32 type, U32 index, S32 count); // <FS:Trish/> see FSMapRecorder

    LLVertexBuffer(U32 typemask, U32 usage)
        : LLVertexBuffer(typemask)
    {}

    bool    allocateBuffer(S32 nverts, S32 nindices, bool create) { return allocateBuffer(nverts, nindices); }

    // actually unmap buffer
    void _unmapBuffer();

    // add to set of mapped buffers
    void _mapBuffer();
    bool mMapped = false;

    // <FS:Beq> Distinguish layouts even when pooled storage reuses the GL name.
    // Unique across buffer lifetimes; renewed when storage/layout changes.
    // A GL name alone cannot identify the attribute layout of pooled storage.
    U64 mAttributeLayoutID = 0;
    // </FS:Beq>

public:

    static U64 getBytesAllocated();
    // <FS:Trish> Vertex memory held outside the pool (the GPU-driven draw arenas, fsgddarena.cpp):
    // counted in getBytesAllocated, so the texture budget sees it
    static void fsAddExternalBytes(S64 delta);
    // </FS:Trish>
    // <FS:Trish> The vertex memory breakdown (FSVertexMemory, newview/fsgddarena.cpp): the bytes added above; the
    // pool's buffers as asked for, as held (rounded up to the pool's sizes) and freed ones kept for reuse
    static U64 fsGetExternalBytes();
    static void fsGetPoolStats(U64& asked, U64& held, U64& cached);
    // FSVBOPoolTightKeepSeconds: frees the freed buffers the pool kept for longer than keep_seconds (main thread)
    static U32 fsTrimPool(F32 keep_seconds, U64& freed_bytes);
    // FSGDDArenaReleaseFreed: a buffer that had an arena copy notes its address and content serial as it is
    // destroyed, and each arena reads the notes since its last read (read: its position) at its next frame
    struct FSDeadBuffer
    {
        const LLVertexBuffer* mBuffer;  // only compared, never followed
        U32 mSerial;
    };
    static void fsSetArenaDeathNotices(bool on);
    static void fsTakeArenaDeaths(U64& read, std::vector<FSDeadBuffer>& out);
    // </FS:Trish>
    static const U32 sTypeSize[TYPE_MAX];
    static const U32 sGLMode[LLRender::NUM_MODES];
    static U32 sGLRenderBuffer;
    static U32 sGLRenderIndices;
    static U32 sLastMask;
    static U32 sVertexCount;
};

#if LL_PROFILER_ENABLE_RENDER_DOC
#define LL_LABEL_VERTEX_BUFFER(buf, name) buf->setLabel(name)
#else
#define LL_LABEL_VERTEX_BUFFER(buf, name)
#endif


#endif // LL_LLVERTEXBUFFER_H
