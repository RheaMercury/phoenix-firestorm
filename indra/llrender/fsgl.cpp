/**
 * @file fsgl.cpp
 * @brief Firestorm's LLGLManager members and GL entry point pointers. Moved from llgl.cpp (2026-12-11), code unchanged.
 *
 * $LicenseInfo:firstyear=2026&license=fsviewerlgpl$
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

#include "linden_common.h"

#include "fsgl.h"

#include "llgl.h"

// Copied from llgl.cpp, where it is defined for the .cpp only (LLGLManager::fsInitExtensions)
#if LL_SDL_WINDOW
#  include "llwindowsdl.h"
#  include "SDL3/SDL.h"
#  define LL_GET_PROC_ADDRESS(func) SDL_GL_GetProcAddress(func)
#elif LL_WINDOWS
#  include "llwindowwin32.h"
#  define LL_GET_PROC_ADDRESS(func) LLWindowWin32::getProcAddress(func)
#endif

S32 LLGLManager::getAvailableVRAMMegabytes() const
{
    if (mHasNVXGpuMemoryInfo)
    {
        GLint available_kb = 0;
        glGetIntegerv(GL_GPU_MEMORY_INFO_CURRENT_AVAILABLE_VIDMEM_NVX, &available_kb);
        return available_kb > 0 ? available_kb / 1024 : -1;
    }
    if (mHasATIMemInfo)
    {
        // Free memory in the texture pool first, then the largest free block and the same for
        // shared memory. Only the first one matters here.
        GLint texture_free_kb[4] = {};
        glGetIntegerv(GL_TEXTURE_FREE_MEMORY_ATI, texture_free_kb);
        return texture_free_kb[0] > 0 ? texture_free_kb[0] / 1024 : -1;
    }
    return -1;
}

// Parallel shader compile
#if LL_GL_FUNC_POINTER
PFNGLMAXSHADERCOMPILERTHREADSKHRPROC fs_glMaxShaderCompilerThreads = nullptr;
#endif

void LLGLManager::fsSetMaxShaderCompilerThreads()
{
#if LL_GL_FUNC_POINTER
    if (mHasParallelShaderCompile && fs_glMaxShaderCompilerThreads)
    {
        // 0xFFFFFFFF asks for the implementation's maximum
        // FSRenderThread: this pointer isn't proxied, run it where the context is
        FSGLStream::runSync([]() { fs_glMaxShaderCompilerThreads(0xFFFFFFFFu); });
    }
#endif
}

// Called by LLGLManager::initExtensions() before it sets mInited and loads the versioned entry points.
void LLGLManager::fsInitExtensions()
{
    // OpenGL DSA (fe85b9f7a70)
    // The DSA call sites in this tree use the OpenGL 4.5 entry points loaded
    // below. Do not enable the path from the extension string alone.
    mHasDSA = mGLVersion >= 4.49f;

    // Parallel shader compile (FSPerfParallelShaderCompile). Loaded outside the
    // version-ordered loader below, which returns early on older contexts.
#if LL_GL_FUNC_POINTER
    fs_glMaxShaderCompilerThreads = nullptr;
    if (mGLExtensions.contains("GL_KHR_parallel_shader_compile"))
    {
        fs_glMaxShaderCompilerThreads = (PFNGLMAXSHADERCOMPILERTHREADSKHRPROC)LL_GET_PROC_ADDRESS("glMaxShaderCompilerThreadsKHR");
    }
    if (!fs_glMaxShaderCompilerThreads && mGLExtensions.contains("GL_ARB_parallel_shader_compile"))
    {
        fs_glMaxShaderCompilerThreads = (PFNGLMAXSHADERCOMPILERTHREADSKHRPROC)LL_GET_PROC_ADDRESS("glMaxShaderCompilerThreadsARB");
    }
    mHasParallelShaderCompile = fs_glMaxShaderCompilerThreads != nullptr;
#endif
    LL_INFOS("RenderInit") << "Parallel shader compile available: " << mHasParallelShaderCompile << LL_ENDL;

    // Representative fragment test for occlusion queries (FSPerfRepresentativeFragmentTest):
    // NVIDIA Turing and newer. State only, no entry points.
    mHasNVRepresentativeFragmentTest = mGLExtensions.contains("GL_NV_representative_fragment_test");
    LL_INFOS("RenderInit") << "NV representative fragment test available: " << mHasNVRepresentativeFragmentTest << LL_ENDL;

    // Single pass sun shadow cascades (FSPerfShadowSinglePass): the vertex shader picks the
    // viewport (gl_ViewportIndex). Needs viewport arrays (OpenGL 4.1, loaded below) and one of these.
    mFSVertexViewportIndex = 0;
    if (mGLVersion >= 4.09f)
    {
        if (mGLExtensions.contains("GL_ARB_shader_viewport_layer_array"))
        {
            mFSVertexViewportIndex = 1;
        }
        else if (mGLExtensions.contains("GL_NV_viewport_array2"))
        {
            mFSVertexViewportIndex = 2;
        }
        else if (mGLExtensions.contains("GL_AMD_vertex_shader_viewport_index"))
        {
            mFSVertexViewportIndex = 3;
        }
    }
    LL_INFOS("RenderInit") << "Vertex shader viewport index: " << mFSVertexViewportIndex << LL_ENDL;

    // GPU-driven draws (FSPerfGPUDriven): glMultiDrawElementsIndirect with base instances and
    // glCopyBufferSubData (OpenGL 4.3, loaded below), and a shader storage block the vertex shader can read.
    mFSHasGPUDrivenDraws = false;
    if (mGLVersion >= 4.29f && !mIsApple &&
        mGLExtensions.contains("GL_ARB_shader_storage_buffer_object") &&
        mGLExtensions.contains("GL_ARB_multi_draw_indirect"))
    {
        GLint vs_blocks = 0;
        glGetIntegerv(GL_MAX_VERTEX_SHADER_STORAGE_BLOCKS, &vs_blocks);
        mFSHasGPUDrivenDraws = vs_blocks >= 1;
    }
    LL_INFOS("RenderInit") << "GPU-driven draws available: " << mFSHasGPUDrivenDraws << LL_ENDL;
    // Bindless textures for the GPU-driven passes that use them (newview/fsgddcommon.h, fsGDDBindlessEnabled)
    for (void*& proc : mFSBindlessProcs)
    {
        proc = nullptr;
    }
#if LL_WINDOWS || LL_SDL_WINDOW // LL_GET_PROC_ADDRESS is only defined for these
    if (mFSHasGPUDrivenDraws && mGLExtensions.contains("GL_ARB_bindless_texture"))
    {
        mFSBindlessProcs[0] = (void*)LL_GET_PROC_ADDRESS("glGetTextureSamplerHandleARB");
        mFSBindlessProcs[1] = (void*)LL_GET_PROC_ADDRESS("glMakeTextureHandleResidentARB");
        mFSBindlessProcs[2] = (void*)LL_GET_PROC_ADDRESS("glMakeTextureHandleNonResidentARB");
        if (!mFSBindlessProcs[0] || !mFSBindlessProcs[1] || !mFSBindlessProcs[2])
        {
            mFSBindlessProcs[0] = mFSBindlessProcs[1] = mFSBindlessProcs[2] = nullptr;
        }
    }
#endif
    LL_INFOS("RenderInit") << "Bindless textures available: " << (mFSBindlessProcs[0] != nullptr) << LL_ENDL;

    // Reverse-Z depth (FSRenderReverseZ): glClipControl is core in OpenGL 4.5 (loaded with
    // the rest below), and GL_ARB_clip_control gives older contexts the same entry point
#if LL_GL_FUNC_POINTER
    if (mGLVersion < 4.49f && mGLExtensions.contains("GL_ARB_clip_control"))
    {
        glClipControl = (PFNGLCLIPCONTROLPROC)LL_GET_PROC_ADDRESS("glClipControl");
    }
#endif
}

// Called by LLGLManager::initExtensions() once the OpenGL 4.5 entry points are loaded.
void LLGLManager::fsCheckDSAEntryPoints()
{
#if LL_GL_FUNC_POINTER
    // OpenGL DSA (fe85b9f7a70): needs every entry point it calls; off on AMD/Windows
    if (mHasDSA && (!glCreateBuffers || !glNamedBufferData || !glNamedBufferSubData ||
                    !glCreateTextures || !glTextureSubImage2D))
    {
        LL_WARNS("RenderInit") << "Disabling OpenGL DSA: driver did not expose all required entry points ("
                               << mGLVendor << ", " << mGLRenderer << ", " << mDriverVersionVendorString << ")"
                               << LL_ENDL;
        mHasDSA = false;
    }

#if LL_WINDOWS
    if (mHasDSA && mIsAMD && mFSAllowAMDDSA)
    {
        // FSExperimentalAMDDSA: to find out whether today's AMD drivers still need DSA off
        LL_WARNS("RenderInit") << "Keeping OpenGL DSA on AMD/Windows (FSExperimentalAMDDSA) ("
                               << mGLRenderer << ", " << mDriverVersionVendorString << ")" << LL_ENDL;
    }
    else if (mHasDSA && mIsAMD)
    {
        LL_WARNS("RenderInit") << "Disabling OpenGL DSA on AMD/Windows; using legacy texture and VBO updates ("
                               << mGLRenderer << ", " << mDriverVersionVendorString << ")" << LL_ENDL;
        mHasDSA = false;
    }
#endif
#endif
}

// ---- sampler objects (fsgl.h) ----
namespace
{
    // One slot per texture unit LLRender manages; a unit past them is never attached to
    constexpr S32 FS_SAMPLER_UNITS = 32;
    // thread_local like gGL, whose destructor deletes them on each GL thread's exit: shared, a worker thread's exit
    // deleted the main thread's samplers with no GL context and crashed in the driver
    thread_local U32 sAttachedSampler[FS_SAMPLER_UNITS] = {};
    thread_local U32 sDepthValueSampler = 0;
}

U32 fsDepthValueSampler()
{
    if (sDepthValueSampler == 0 && gGLManager.mGLVersion >= 3.29f)
    {
        U32 name = 0;
        glGenSamplers(1, &name);
        const GLint params[][2] = {
            { GL_TEXTURE_COMPARE_MODE, GL_NONE },       // the stored depth, not a comparison against it
            { GL_TEXTURE_MIN_FILTER, GL_NEAREST },      // single texels: depth does not interpolate
            { GL_TEXTURE_MAG_FILTER, GL_NEAREST },
            { GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE },
            { GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE },
        };
        for (const auto& p : params)
        {
            glSamplerParameteri(name, p[0], p[1]);
        }
        sDepthValueSampler = name;
    }
    return sDepthValueSampler;
}

void fsAttachSampler(S32 unit, U32 sampler)
{
    if (unit < 0 || unit >= FS_SAMPLER_UNITS || sAttachedSampler[unit] == sampler)
    {
        return;
    }
    glBindSampler(unit, sampler);
    sAttachedSampler[unit] = sampler;
}

void fsRestoreSampler(S32 unit)
{
    if (unit >= 0 && unit < FS_SAMPLER_UNITS && sAttachedSampler[unit] != 0)
    {
        glBindSampler(unit, sAttachedSampler[unit]);
    }
}

void fsDeleteSamplers()
{
    for (S32 unit = 0; unit < FS_SAMPLER_UNITS; ++unit)
    {
        if (sAttachedSampler[unit] != 0)
        {
            glBindSampler(unit, 0);
            sAttachedSampler[unit] = 0;
        }
    }
    if (sDepthValueSampler != 0)
    {
        glDeleteSamplers(1, &sDepthValueSampler);
        sDepthValueSampler = 0;
    }
}
