/**
 * @file fsgpu.h
 * @brief GPU synchronisation and compute dispatch for the fork's render passes, in the terms an explicit API (Vulkan)
 * needs: what a pass wrote, how the next one reads it, and what a dispatch binds. On OpenGL they become the same calls the
 * passes made by hand.
 *
 * $LicenseInfo:firstyear=2026&license=viewerlgpl$
 * Phoenix Firestorm Viewer Source Code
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

#ifndef FS_GPU_H
#define FS_GPU_H

#include "llgl.h"

#include <vector>

namespace FSGPU
{
    // How a resource is written or read, for barrier(). Combine with |.
    enum Access : U32
    {
        NONE            = 0,
        SAMPLED_READ    = 1 << 0,   // a sampler in any shader (GL_TEXTURE_FETCH_BARRIER_BIT)
        IMAGE_READ      = 1 << 1,   // imageLoad (GL_SHADER_IMAGE_ACCESS_BARRIER_BIT)
        IMAGE_WRITE     = 1 << 2,   // imageStore, image atomics (GL_SHADER_IMAGE_ACCESS_BARRIER_BIT)
        STORAGE_READ    = 1 << 3,   // a shader storage block (GL_SHADER_STORAGE_BARRIER_BIT)
        STORAGE_WRITE   = 1 << 4,   // likewise, written or atomics
        ATTACHMENT      = 1 << 5,   // a colour or depth attachment (GL_FRAMEBUFFER_BARRIER_BIT)
        INDIRECT_READ   = 1 << 6,   // indirect draw or dispatch arguments (GL_COMMAND_BARRIER_BIT)
        VERTEX_READ     = 1 << 7,   // vertex attributes (GL_VERTEX_ATTRIB_ARRAY_BARRIER_BIT)
        INDEX_READ      = 1 << 8,   // indices (GL_ELEMENT_ARRAY_BARRIER_BIT)
        UNIFORM_READ    = 1 << 9,   // a uniform block (GL_UNIFORM_BARRIER_BIT)
        BUFFER_TRANSFER = 1 << 10,  // buffer copies, reads back and updates (GL_BUFFER_UPDATE_BARRIER_BIT)
        TEXTURE_TRANSFER= 1 << 11,  // texture copies, reads back and updates (GL_TEXTURE_UPDATE_BARRIER_BIT)
        PIXEL_TRANSFER  = 1 << 12,  // pixel buffer packs and unpacks (GL_PIXEL_BUFFER_BARRIER_BIT)
    };

    // A pass wrote resources as written_as, and the next reads them as read_as. Call it between the two.
    // OpenGL: glMemoryBarrier with the bits read_as needs (written_as only documents the producer: OpenGL orders
    // attachment and transfer writes by itself). Vulkan: a pipeline barrier from written_as to read_as.
    void barrier(U32 written_as, U32 read_as);

    // The glMemoryBarrier bits for read_as
    GLbitfield glBarrierBits(U32 read_as);
}

// One compute dispatch, or several of the same program: its program, sampled textures, images and storage
// buffers, the dispatch, and the barrier for what reads the result. end() (or the destructor) unbinds everything
// it bound and puts back the program LLGLSLShader has bound, so the state around the pass is as it was.
// Uniforms are still set by the caller with glUniform*, between the constructor and dispatch().
class FSComputePass
{
public:
    explicit FSComputePass(GLuint program);
    ~FSComputePass();

    FSComputePass(const FSComputePass&) = delete;
    FSComputePass& operator=(const FSComputePass&) = delete;

    // A sampled 2D or 3D texture on a texture unit. Units below LL_NUM_TEXTURE_LAYERS go through LLTexUnit so its
    // cache stays right; units above (kept clear of LLRender's) are bound directly.
    void texture(U32 unit, GLuint texture, GLenum target = GL_TEXTURE_2D);
    // An image for imageLoad and imageStore. layered: every layer of an array or 3D texture, else layer alone.
    void image(U32 binding, GLuint texture, GLenum access, GLenum format, S32 level = 0, bool layered = false, S32 layer = 0);
    // A shader storage block
    void storage(U32 binding, GLuint buffer);

    // Groups of group_x by group_y invocations covering width by height
    void dispatch2D(U32 width, U32 height, U32 group_x, U32 group_y);
    void dispatch(U32 groups_x, U32 groups_y, U32 groups_z);

    // After the last dispatch: barrier(written_as, read_as), then unbind and restore
    void end(U32 written_as, U32 read_as);

private:
    struct Image
    {
        U32 mBinding;
        GLenum mAccess;
        GLenum mFormat;
    };
    struct Texture
    {
        U32 mUnit;
        GLenum mTarget;
    };
    std::vector<Image> mImages;
    std::vector<Texture> mTextures;
    std::vector<U32> mStorage;
    U32 mPrevUnit = 0;
    bool mEnded = false;

    void restore();
};

#endif // FS_GPU_H
