// fsr3-opengl - shared context: GL table, logging, samplers, constant ring buffer and the
// generic "bind program resources by name + dispatch" machinery used by every effect.
#pragma once

#include "fsr3gl/fsr3gl.h"
#include "gl_api.h"
#include "shader_library.h"

#include <cstdarg>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace fsr3gl {
namespace detail {

class Logger
{
public:
    MessageFn fn = nullptr;
    void* user = nullptr;
    void info(const char* fmt, ...) const;
    void warn(const char* fmt, ...) const;
    void error(const char* fmt, ...) const;
private:
    void emit(int severity, const char* fmt, va_list args) const;
};

struct Caps
{
    int  glMajor = 0, glMinor = 0;
    int  maxImageUnits = 0;
    int  maxComputeImageUniforms = 0;
    int  maxComputeTextureUnits = 0;
    int  maxUniformBufferBindings = 0;
    int  maxStorageBufferBindings = 0;
    int  uboAlignment = 256;
    int  ssboAlignment = 256;
    bool subgroupQuad = false;         // GL_KHR_shader_subgroup with quad ops in compute
    bool subgroupArithmetic = false;   // ... arithmetic + basic + ballot + shuffle in compute
    int  subgroupSize = 0;
    std::string vendor, renderer, version;
};

// An owned GL_TEXTURE_2D with immutable storage.
struct Tex2D
{
    gl::GLuint tex = 0;
    gl::GLenum format = 0;
    uint32_t width = 0, height = 0, levels = 1;
};

// What gets bound for a shader resource name.
struct View
{
    gl::GLuint tex = 0;
    gl::GLenum format = 0;      // internal format (needed for image units)
    int32_t    level = 0;       // image units only
    int32_t    levels = 1;      // mip count available (texture units)

    static View of(const Tex2D& t, int32_t level = 0)
    {
        View v; v.tex = t.tex; v.format = t.format; v.level = level; v.levels = static_cast<int32_t>(t.levels); return v;
    }
    static View external(gl::GLuint tex, gl::GLenum format = 0)
    {
        View v; v.tex = tex; v.format = format; return v;
    }
};

struct BufferRange
{
    gl::GLuint buffer = 0;
    gl::GLintptr offset = 0;
    gl::GLsizeiptr size = 0;
};

// Resolves the GLSL name of a sampler/image/block to what must be bound.
struct PassResources
{
    std::function<View(const std::string&)> texture;          // sampler uniforms
    std::function<View(const std::string&)> image;            // image uniforms
    std::function<BufferRange(const std::string&)> uniformBlock;
    std::function<BufferRange(const std::string&)> storageBlock;
};

class Upscaler;
class FrameInterpolation;

class ContextImpl
{
public:
    ContextImpl();
    ~ContextImpl();

    Result init(const ContextDesc& desc);

    // --- helpers used by the effects -------------------------------------------------------
    Tex2D createTexture(uint32_t w, uint32_t h, uint32_t levels, gl::GLenum format, const char* label);
    void  destroyTexture(Tex2D* t);
    void  label(gl::GLenum ns, gl::GLuint obj, const char* text);

    // Writes constants into the per-frame ring and returns the bound range.
    BufferRange uploadConstants(const void* data, size_t size);
    void beginFrameConstants();

    void zeroTexture(const Tex2D& t);                        // all levels, glClearTexImage(NULL)
    void clearTextureFloat(const Tex2D& t, const float v[4]);   // via compute (rgba32f/r16f/...)
    void clearTextureUint(const Tex2D& t, uint32_t v);          // r32ui via compute

    // Binds everything the program reflects, dispatches, and inserts the inter-pass barrier.
    bool dispatch(const ProgramInfo& program, const PassResources& res, uint32_t gx, uint32_t gy, uint32_t gz = 1);

    void pushGroup(const char* name);
    void popGroup();
    void unbindAll();           // reset every binding the library may have touched

    ShaderBuildOptions baseOptions() const;

    // --- state ------------------------------------------------------------------------------
    gl::Api gl;
    Logger log;
    Caps caps;
    ShaderLibrary shaders;
    ContextDesc desc;

    gl::GLuint samplerLinear = 0;      // MIN/MAG linear, no mips (safe for host textures)
    gl::GLuint samplerLinearMip = 0;   // trilinear for internally created mip chains
    gl::GLuint samplerPoint = 0;       // nearest (integer textures)

    gl::GLuint constantRing = 0;
    size_t constantRingSize = 0;
    size_t constantRingCursor = 0;
    size_t constantFrameStart = 0;

    // Clear-to-value programs, one per image format (precompiled at init; see context.cpp).
    std::vector<std::pair<gl::GLenum, ProgramInfo>> clearPrograms;

    // Highest units touched since the last unbindAll().
    uint32_t touchedTextureUnits = 0;   // bit mask relative to textureUnitBase
    uint32_t touchedImageUnits = 0;     // bit mask relative to imageUnitBase
    uint32_t touchedUbo = 0, touchedSsbo = 0;

    std::unique_ptr<Upscaler> upscaler;
    std::unique_ptr<FrameInterpolation> frameInterpolation;
};

const char* glslImageFormat(gl::GLenum internalFormat);   // "rgba16f", ... or nullptr

} // namespace detail

struct Context
{
    detail::ContextImpl impl;
};

} // namespace fsr3gl
