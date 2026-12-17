// fsr3-opengl - shared context implementation.
#include "context.h"
#include "upscaler.h"
#include "frame_interpolation.h"

#include <cstdio>
#include <cstring>

namespace fsr3gl { namespace detail {

using namespace gl;

// ---------------------------------------------------------------------------------------------
// Logger
// ---------------------------------------------------------------------------------------------
void Logger::emit(int severity, const char* fmt, va_list args) const
{
    if (!fn)
        return;
    char stackBuf[1024];
    va_list copy;
    va_copy(copy, args);
    const int n = std::vsnprintf(stackBuf, sizeof(stackBuf), fmt, copy);
    va_end(copy);
    if (n < static_cast<int>(sizeof(stackBuf)))
    {
        fn(severity, stackBuf, user);
        return;
    }
    std::string big(static_cast<size_t>(n) + 1, '\0');
    std::vsnprintf(&big[0], big.size(), fmt, args);
    fn(severity, big.c_str(), user);
}
void Logger::info(const char* fmt, ...) const  { va_list a; va_start(a, fmt); emit(0, fmt, a); va_end(a); }
void Logger::warn(const char* fmt, ...) const  { va_list a; va_start(a, fmt); emit(1, fmt, a); va_end(a); }
void Logger::error(const char* fmt, ...) const { va_list a; va_start(a, fmt); emit(2, fmt, a); va_end(a); }

const char* glslImageFormat(GLenum f)
{
    switch (f)
    {
    case RGBA32F:        return "rgba32f";
    case RGBA16F:        return "rgba16f";
    case RGBA8:          return "rgba8";
    case RGBA16:         return "rgba16";
    case RGB10_A2:       return "rgb10_a2";
    case R11F_G11F_B10F: return "r11f_g11f_b10f";
    case RG16F:          return "rg16f";
    case RG32F:          return "rg32f";
    case RG8:            return "rg8";
    case R32F:           return "r32f";
    case R16F:           return "r16f";
    case R8:             return "r8";
    case R32UI:          return "r32ui";
    case R8UI:           return "r8ui";
    case RG16I:          return "rg16i";
    default:             return nullptr;
    }
}

static const GLenum kClearFloatFormats[] = { RGBA32F, RGBA16F, RG16F, RG32F, R32F, R16F, R8, RGBA8 };

// ---------------------------------------------------------------------------------------------
// ContextImpl
// ---------------------------------------------------------------------------------------------
ContextImpl::ContextImpl() : shaders(gl, log) {}

ContextImpl::~ContextImpl()
{
    frameInterpolation.reset();
    upscaler.reset();
    if (!gl.DeleteProgram)
        return;
    for (auto& p : clearPrograms)
        shaders.destroy(&p.second);
    if (samplerLinear)    gl.DeleteSamplers(1, &samplerLinear);
    if (samplerLinearMip) gl.DeleteSamplers(1, &samplerLinearMip);
    if (samplerPoint)     gl.DeleteSamplers(1, &samplerPoint);
    if (constantRing)     gl.DeleteBuffers(1, &constantRing);
}

ShaderBuildOptions ContextImpl::baseOptions() const
{
    ShaderBuildOptions o;
    o.defines.push_back("FFX_GPU 1");
    o.defines.push_back("FFX_GLSL 1");
    o.defines.push_back("FFX_HALF 0");
    o.defines.push_back("FSR3GL_TEX_BASE " + std::to_string(desc.textureUnitBase));
    o.defines.push_back("FSR3GL_IMG_BASE " + std::to_string(desc.imageUnitBase));
    o.defines.push_back("FSR3GL_UBO_BASE " + std::to_string(desc.uniformBufferBindingBase));
    o.defines.push_back("FSR3GL_SSBO_BASE " + std::to_string(desc.storageBufferBindingBase));
    o.defines.push_back("FSR3GL_TEX(x) (FSR3GL_TEX_BASE + (x))");
    o.defines.push_back("FSR3GL_IMG(x) (FSR3GL_IMG_BASE + (x))");
    o.defines.push_back("FSR3GL_UBO(x) (FSR3GL_UBO_BASE + (x))");
    o.defines.push_back("FSR3GL_SSBO(x) (FSR3GL_SSBO_BASE + (x))");
    return o;
}

Result ContextImpl::init(const ContextDesc& d)
{
    desc = d;
    log.fn = d.messageCallback;
    log.user = d.messageUserData;

    const char* missing = nullptr;
    if (!gl.load(d.getProcAddress, &missing))
    {
        log.error("fsr3gl: required GL function %s not available", missing ? missing : "(loader is null)");
        return Result::MissingGLFunction;
    }

    // --- capabilities (init-time synchronous queries are acceptable) -------------------------
    gl.GetIntegerv(MAJOR_VERSION, &caps.glMajor);
    gl.GetIntegerv(MINOR_VERSION, &caps.glMinor);
    auto str = [&](GLenum e) { const GLubyte* s = gl.GetString(e); return s ? std::string(reinterpret_cast<const char*>(s)) : std::string(); };
    caps.vendor = str(VENDOR);
    caps.renderer = str(RENDERER);
    caps.version = str(VERSION);
    if (caps.glMajor < 4 || (caps.glMajor == 4 && caps.glMinor < 5))
    {
        log.error("fsr3gl: OpenGL 4.5 or newer required, context is %d.%d (%s)", caps.glMajor, caps.glMinor, caps.version.c_str());
        return Result::UnsupportedGL;
    }
    gl.GetIntegerv(MAX_IMAGE_UNITS, &caps.maxImageUnits);
    gl.GetIntegerv(MAX_COMPUTE_IMAGE_UNIFORMS, &caps.maxComputeImageUniforms);
    gl.GetIntegerv(MAX_COMPUTE_TEXTURE_IMAGE_UNITS, &caps.maxComputeTextureUnits);
    gl.GetIntegerv(MAX_UNIFORM_BUFFER_BINDINGS, &caps.maxUniformBufferBindings);
    gl.GetIntegerv(MAX_SHADER_STORAGE_BUFFER_BINDINGS, &caps.maxStorageBufferBindings);
    gl.GetIntegerv(UNIFORM_BUFFER_OFFSET_ALIGNMENT, &caps.uboAlignment);
    gl.GetIntegerv(SHADER_STORAGE_BUFFER_OFFSET_ALIGNMENT, &caps.ssboAlignment);
    if (caps.uboAlignment <= 0) caps.uboAlignment = 256;
    if (caps.ssboAlignment <= 0) caps.ssboAlignment = 256;

    GLint numExt = 0;
    gl.GetIntegerv(NUM_EXTENSIONS, &numExt);
    bool hasSubgroup = false;
    for (GLint i = 0; i < numExt; ++i)
    {
        const GLubyte* e = gl.GetStringi(EXTENSIONS, static_cast<GLuint>(i));
        if (e && std::strcmp(reinterpret_cast<const char*>(e), "GL_KHR_shader_subgroup") == 0)
            hasSubgroup = true;
    }
    if (hasSubgroup && !(d.flags & CONTEXT_DISABLE_SUBGROUP_OPS))
    {
        GLint stages = 0, features = 0, size = 0;
        gl.GetIntegerv(SUBGROUP_SUPPORTED_STAGES_KHR, &stages);
        gl.GetIntegerv(SUBGROUP_SUPPORTED_FEATURES_KHR, &features);
        gl.GetIntegerv(SUBGROUP_SIZE_KHR, &size);
        const bool compute = (static_cast<GLuint>(stages) & COMPUTE_SHADER_BIT) != 0;
        const GLuint f = static_cast<GLuint>(features);
        caps.subgroupSize = size;
        caps.subgroupQuad = compute && (f & SUBGROUP_FEATURE_BASIC_BIT_KHR) && (f & SUBGROUP_FEATURE_QUAD_BIT_KHR);
        caps.subgroupArithmetic = compute && (f & SUBGROUP_FEATURE_BASIC_BIT_KHR) && (f & SUBGROUP_FEATURE_ARITHMETIC_BIT_KHR) &&
                                  (f & SUBGROUP_FEATURE_BALLOT_BIT_KHR) && (f & SUBGROUP_FEATURE_SHUFFLE_BIT_KHR) &&
                                  (f & SUBGROUP_FEATURE_QUAD_BIT_KHR);
    }
    shaders.setGlslVersion((caps.glMajor > 4 || caps.glMinor >= 6) ? 460 : 450);
    // Drain any error our queries may have raised on exotic drivers (init only).
    while (gl.GetError() != NO_ERROR_) {}

    log.info("fsr3gl: GL %d.%d '%s' / '%s'; image units %d, compute image uniforms %d, compute texture units %d; subgroup quad %d arithmetic %d (size %d)",
             caps.glMajor, caps.glMinor, caps.vendor.c_str(), caps.renderer.c_str(), caps.maxImageUnits, caps.maxComputeImageUniforms,
             caps.maxComputeTextureUnits, caps.subgroupQuad ? 1 : 0, caps.subgroupArithmetic ? 1 : 0, caps.subgroupSize);

    const int imageUnitsNeeded = static_cast<int>(d.imageUnitBase) + 8;
    if (caps.maxImageUnits < imageUnitsNeeded || caps.maxComputeImageUniforms < 8)
    {
        log.error("fsr3gl: needs image units [%u, %u) and 8 compute image uniforms; driver has %d / %d",
                  d.imageUnitBase, d.imageUnitBase + 8, caps.maxImageUnits, caps.maxComputeImageUniforms);
        return Result::UnsupportedGL;
    }
    if (caps.maxComputeTextureUnits < 16 || static_cast<int>(d.textureUnitBase) + 16 > caps.maxComputeTextureUnits)
    {
        log.error("fsr3gl: needs texture units [%u, %u); driver exposes %d compute texture units",
                  d.textureUnitBase, d.textureUnitBase + 16, caps.maxComputeTextureUnits);
        return Result::UnsupportedGL;
    }

    // --- samplers -----------------------------------------------------------------------------
    GLuint s[3] = {};
    gl.CreateSamplers(3, s);
    samplerLinear = s[0]; samplerLinearMip = s[1]; samplerPoint = s[2];
    const GLuint all[3] = { samplerLinear, samplerLinearMip, samplerPoint };
    for (GLuint smp : all)
    {
        gl.SamplerParameteri(smp, TEXTURE_WRAP_S, CLAMP_TO_EDGE);
        gl.SamplerParameteri(smp, TEXTURE_WRAP_T, CLAMP_TO_EDGE);
        gl.SamplerParameteri(smp, TEXTURE_WRAP_R, CLAMP_TO_EDGE);
        gl.SamplerParameteri(smp, TEXTURE_COMPARE_MODE, NONE);
    }
    gl.SamplerParameteri(samplerLinear, TEXTURE_MIN_FILTER, LINEAR);
    gl.SamplerParameteri(samplerLinear, TEXTURE_MAG_FILTER, LINEAR);
    gl.SamplerParameteri(samplerLinearMip, TEXTURE_MIN_FILTER, LINEAR_MIPMAP_LINEAR);
    gl.SamplerParameteri(samplerLinearMip, TEXTURE_MAG_FILTER, LINEAR);
    gl.SamplerParameteri(samplerPoint, TEXTURE_MIN_FILTER, NEAREST);
    gl.SamplerParameteri(samplerPoint, TEXTURE_MAG_FILTER, NEAREST);

    // --- constant ring --------------------------------------------------------------------------
    constantRingSize = 256 * 1024;
    gl.CreateBuffers(1, &constantRing);
    gl.NamedBufferStorage(constantRing, static_cast<GLsizeiptr>(constantRingSize), nullptr, DYNAMIC_STORAGE_BIT);
    label(BUFFER, constantRing, "fsr3gl constants");

    // --- clear programs -----------------------------------------------------------------------
    for (GLenum f : kClearFloatFormats)
    {
        ShaderBuildOptions o = baseOptions();
        o.defines.push_back("FSR3GL_CLEAR_UINT 0");
        o.defines.push_back(std::string("FSR3GL_CLEAR_FORMAT ") + glslImageFormat(f));
        ProgramInfo p;
        if (!shaders.buildCompute(std::string("fsr3gl clear ") + glslImageFormat(f), "common/clear.comp", o, &p))
            return Result::ShaderCompileFailed;
        clearPrograms.emplace_back(f, p);
    }
    {
        ShaderBuildOptions o = baseOptions();
        o.defines.push_back("FSR3GL_CLEAR_UINT 1");
        o.defines.push_back("FSR3GL_CLEAR_FORMAT r32ui");
        ProgramInfo p;
        if (!shaders.buildCompute("fsr3gl clear r32ui", "common/clear.comp", o, &p))
            return Result::ShaderCompileFailed;
        clearPrograms.emplace_back(R32UI, p);
    }
    return Result::Ok;
}

void ContextImpl::label(GLenum ns, GLuint obj, const char* text)
{
    if ((desc.flags & CONTEXT_DEBUG_GROUPS) && gl.ObjectLabel && obj)
        gl.ObjectLabel(ns, obj, static_cast<GLsizei>(std::strlen(text)), text);
}

Tex2D ContextImpl::createTexture(uint32_t w, uint32_t h, uint32_t levels, GLenum format, const char* name)
{
    Tex2D t;
    if (w == 0) w = 1;
    if (h == 0) h = 1;
    if (levels == 0)
    {
        levels = 1;
        uint32_t m = w > h ? w : h;
        while (m > 1) { m >>= 1; ++levels; }
    }
    gl.CreateTextures(TEXTURE_2D, 1, &t.tex);
    gl.TextureStorage2D(t.tex, static_cast<GLsizei>(levels), format, static_cast<GLsizei>(w), static_cast<GLsizei>(h));
    t.format = format;
    t.width = w;
    t.height = h;
    t.levels = levels;
    label(TEXTURE, t.tex, name);
    return t;
}

void ContextImpl::destroyTexture(Tex2D* t)
{
    if (t->tex)
        gl.DeleteTextures(1, &t->tex);
    *t = Tex2D();
}

void ContextImpl::beginFrameConstants()
{
    constantFrameStart = constantRingCursor;
}

BufferRange ContextImpl::uploadConstants(const void* data, size_t size)
{
    const size_t align = static_cast<size_t>(caps.uboAlignment);
    size_t offset = (constantRingCursor + align - 1) / align * align;
    if (offset + size > constantRingSize)
        offset = 0;
    gl.NamedBufferSubData(constantRing, static_cast<GLintptr>(offset), static_cast<GLsizeiptr>(size), data);
    constantRingCursor = offset + size;
    BufferRange r;
    r.buffer = constantRing;
    r.offset = static_cast<GLintptr>(offset);
    r.size = static_cast<GLsizeiptr>((size + 15) / 16 * 16);
    return r;
}

void ContextImpl::zeroTexture(const Tex2D& t)
{
    if (!t.tex)
        return;
    GLenum fmt = RGBA, type = FLOAT;
    if (t.format == R32UI || t.format == R8UI || t.format == RG16I)
    {
        fmt = RED_INTEGER;
        type = UNSIGNED_INT;
    }
    for (uint32_t l = 0; l < t.levels; ++l)
        gl.ClearTexImage(t.tex, static_cast<GLint>(l), fmt, type, nullptr);
}

void ContextImpl::clearTextureFloat(const Tex2D& t, const float v[4])
{
    for (auto& p : clearPrograms)
    {
        if (p.first != t.format || p.first == R32UI)
            continue;
        const GLuint prog = p.second.program;
        gl.ProgramUniform4f(prog, 0, v[0], v[1], v[2], v[3]);
        gl.ProgramUniform2i(prog, 1, static_cast<GLint>(t.width), static_cast<GLint>(t.height));
        gl.UseProgram(prog);
        gl.BindImageTexture(desc.imageUnitBase, t.tex, 0, FALSE_, 0, WRITE_ONLY, t.format);
        touchedImageUnits |= 1u;
        gl.DispatchCompute((t.width + 7) / 8, (t.height + 7) / 8, 1);
        gl.MemoryBarrier(SHADER_IMAGE_ACCESS_BARRIER_BIT | TEXTURE_FETCH_BARRIER_BIT | TEXTURE_UPDATE_BARRIER_BIT);
        return;
    }
    log.error("fsr3gl: no clear program for format 0x%x", t.format);
}

void ContextImpl::clearTextureUint(const Tex2D& t, uint32_t v)
{
    for (auto& p : clearPrograms)
    {
        if (p.first != R32UI)
            continue;
        const GLuint prog = p.second.program;
        gl.ProgramUniform4ui(prog, 0, v, v, v, v);
        gl.ProgramUniform2i(prog, 1, static_cast<GLint>(t.width), static_cast<GLint>(t.height));
        gl.UseProgram(prog);
        gl.BindImageTexture(desc.imageUnitBase, t.tex, 0, FALSE_, 0, WRITE_ONLY, R32UI);
        touchedImageUnits |= 1u;
        gl.DispatchCompute((t.width + 7) / 8, (t.height + 7) / 8, 1);
        gl.MemoryBarrier(SHADER_IMAGE_ACCESS_BARRIER_BIT | TEXTURE_FETCH_BARRIER_BIT | TEXTURE_UPDATE_BARRIER_BIT);
        return;
    }
}

bool ContextImpl::dispatch(const ProgramInfo& program, const PassResources& res, uint32_t gx, uint32_t gy, uint32_t gz)
{
    if (!program.program || gx == 0 || gy == 0 || gz == 0)
        return false;

    pushGroup(program.label.c_str());
    gl.UseProgram(program.program);

    bool ok = true;
    for (const ProgramInfo::Binding& b : program.samplers)
    {
        View v = res.texture ? res.texture(b.name) : View();
        if (!v.tex)
            ok = false;
        GLuint smp = samplerLinear;
        if (b.type == UNSIGNED_INT_SAMPLER_2D || b.type == INT_SAMPLER_2D)
            smp = samplerPoint;
        else if (v.levels > 1)
            smp = samplerLinearMip;
        gl.BindTextureUnit(b.unit, v.tex);
        gl.BindSampler(b.unit, smp);
        touchedTextureUnits |= 1u << (b.unit - desc.textureUnitBase);
    }
    for (const ProgramInfo::Binding& b : program.images)
    {
        View v = res.image ? res.image(b.name) : View();
        if (!v.tex || !v.format)
        {
            ok = false;
            gl.BindImageTexture(b.unit, 0, 0, FALSE_, 0, READ_ONLY, R8);
        }
        else
        {
            gl.BindImageTexture(b.unit, v.tex, v.level, FALSE_, 0, READ_WRITE, v.format);
        }
        touchedImageUnits |= 1u << (b.unit - desc.imageUnitBase);
    }
    for (const ProgramInfo::Binding& b : program.uniformBlocks)
    {
        BufferRange r = res.uniformBlock ? res.uniformBlock(b.name) : BufferRange();
        if (!r.buffer)
            ok = false;
        else
            gl.BindBufferRange(UNIFORM_BUFFER, b.unit, r.buffer, r.offset, r.size);
        touchedUbo |= 1u << (b.unit - desc.uniformBufferBindingBase);
    }
    for (const ProgramInfo::Binding& b : program.storageBlocks)
    {
        BufferRange r = res.storageBlock ? res.storageBlock(b.name) : BufferRange();
        if (!r.buffer)
            ok = false;
        else
            gl.BindBufferRange(SHADER_STORAGE_BUFFER, b.unit, r.buffer, r.offset, r.size);
        touchedSsbo |= 1u << (b.unit - desc.storageBufferBindingBase);
    }

    gl.DispatchCompute(gx, gy, gz);
    // Every pass reads what the previous ones wrote through images, samplers or SSBOs.
    gl.MemoryBarrier(SHADER_IMAGE_ACCESS_BARRIER_BIT | TEXTURE_FETCH_BARRIER_BIT | SHADER_STORAGE_BARRIER_BIT);
    popGroup();
    return ok;
}

void ContextImpl::pushGroup(const char* name)
{
    if ((desc.flags & CONTEXT_DEBUG_GROUPS) && gl.PushDebugGroup)
        gl.PushDebugGroup(DEBUG_SOURCE_APPLICATION, 0, static_cast<GLsizei>(std::strlen(name)), name);
}

void ContextImpl::popGroup()
{
    if ((desc.flags & CONTEXT_DEBUG_GROUPS) && gl.PopDebugGroup)
        gl.PopDebugGroup();
}

void ContextImpl::unbindAll()
{
    for (uint32_t i = 0; i < 32; ++i)
    {
        if (touchedTextureUnits & (1u << i))
        {
            gl.BindTextureUnit(desc.textureUnitBase + i, 0);
            gl.BindSampler(desc.textureUnitBase + i, 0);
        }
        if (touchedImageUnits & (1u << i))
            gl.BindImageTexture(desc.imageUnitBase + i, 0, 0, FALSE_, 0, READ_ONLY, R8);
        if (touchedUbo & (1u << i))
            gl.BindBufferBase(UNIFORM_BUFFER, desc.uniformBufferBindingBase + i, 0);
        if (touchedSsbo & (1u << i))
            gl.BindBufferBase(SHADER_STORAGE_BUFFER, desc.storageBufferBindingBase + i, 0);
    }
    touchedTextureUnits = touchedImageUnits = touchedUbo = touchedSsbo = 0;
    gl.UseProgram(0);
}

} }
