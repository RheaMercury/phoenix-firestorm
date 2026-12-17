// fsr3-opengl - OpenGL function table loaded through the host's getProcAddress callback.
// The library never links opengl32 / libGL symbols; every call goes through this table so the
// host may hand out proxies (e.g. a command-recording render thread).
#pragma once

#include <cstddef>
#include <cstdint>

#if defined(_WIN32)
#define FSR3GL_APIENTRY __stdcall
#else
#define FSR3GL_APIENTRY
#endif

namespace fsr3gl { namespace gl {

typedef unsigned int  GLenum;
typedef unsigned int  GLuint;
typedef int           GLint;
typedef int           GLsizei;
typedef unsigned char GLboolean;
typedef unsigned int  GLbitfield;
typedef char          GLchar;
typedef float         GLfloat;
typedef std::ptrdiff_t GLintptr;
typedef std::ptrdiff_t GLsizeiptr;
typedef unsigned char GLubyte;

// --- constants used by the library ----------------------------------------------------------
enum : GLenum {
    NO_ERROR_                        = 0,
    FALSE_                           = 0,
    TRUE_                            = 1,
    UNSIGNED_BYTE                    = 0x1401,
    SHORT                            = 0x1402,
    UNSIGNED_INT                     = 0x1405,
    FLOAT                            = 0x1406,
    HALF_FLOAT                       = 0x140B,
    RED                              = 0x1903,
    RG                               = 0x8227,
    RGBA                             = 0x1908,
    RED_INTEGER                      = 0x8D94,
    TEXTURE_2D                       = 0x0DE1,
    TEXTURE_MIN_FILTER               = 0x2801,
    TEXTURE_MAG_FILTER               = 0x2800,
    TEXTURE_WRAP_S                   = 0x2802,
    TEXTURE_WRAP_T                   = 0x2803,
    TEXTURE_WRAP_R                   = 0x8072,
    TEXTURE_COMPARE_MODE             = 0x884C,
    NEAREST                          = 0x2600,
    LINEAR                           = 0x2601,
    LINEAR_MIPMAP_NEAREST            = 0x2701,
    LINEAR_MIPMAP_LINEAR             = 0x2703,
    CLAMP_TO_EDGE                    = 0x812F,
    NONE                             = 0,
    // internal formats
    R8                               = 0x8229,
    RG8                              = 0x822B,
    RGBA8                            = 0x8058,
    R16F                             = 0x822D,
    RG16F                            = 0x822F,
    RGBA16F                          = 0x881A,
    R32F                             = 0x822E,
    RG32F                            = 0x8230,
    RGBA32F                          = 0x8814,
    R32UI                            = 0x8236,
    R16_SNORM                        = 0x8F98,
    R11F_G11F_B10F                   = 0x8C3A,
    RGB10_A2                         = 0x8059,
    RGBA16                           = 0x805B,
    R8UI                             = 0x8232,
    RG16I                            = 0x8239,
    INT                              = 0x1404,
    // shaders / programs
    COMPUTE_SHADER                   = 0x91B9,
    COMPILE_STATUS                   = 0x8B81,
    LINK_STATUS                      = 0x8B82,
    INFO_LOG_LENGTH                  = 0x8B84,
    UNIFORM                          = 0x92E1,
    UNIFORM_BLOCK                    = 0x92E2,
    SHADER_STORAGE_BLOCK             = 0x92E6,
    ACTIVE_RESOURCES                 = 0x92F5,
    MAX_NAME_LENGTH                  = 0x92F6,
    TYPE                             = 0x92FA,
    LOCATION                         = 0x930E,
    BUFFER_BINDING                   = 0x9302,
    // sampler / image uniform types
    SAMPLER_2D                       = 0x8B5E,
    INT_SAMPLER_2D                   = 0x8DCA,
    UNSIGNED_INT_SAMPLER_2D          = 0x8DD2,
    IMAGE_2D                         = 0x904D,
    INT_IMAGE_2D                     = 0x9058,
    UNSIGNED_INT_IMAGE_2D            = 0x9063,
    IMAGE_2D_ARRAY                   = 0x9053,
    // buffers
    UNIFORM_BUFFER                   = 0x8A11,
    SHADER_STORAGE_BUFFER            = 0x90D2,
    DYNAMIC_STORAGE_BIT              = 0x0100,
    // access
    READ_ONLY                        = 0x88B8,
    WRITE_ONLY                       = 0x88B9,
    READ_WRITE                       = 0x88BA,
    // queries (init time only)
    MAJOR_VERSION                    = 0x821B,
    MINOR_VERSION                    = 0x821C,
    NUM_EXTENSIONS                   = 0x821D,
    EXTENSIONS                       = 0x1F03,
    VENDOR                           = 0x1F00,
    RENDERER                         = 0x1F01,
    VERSION                          = 0x1F02,
    MAX_IMAGE_UNITS                  = 0x8F38,
    MAX_COMPUTE_IMAGE_UNIFORMS       = 0x91BD,
    MAX_COMPUTE_TEXTURE_IMAGE_UNITS  = 0x91BC,
    MAX_COMBINED_TEXTURE_IMAGE_UNITS = 0x8B4D,
    MAX_UNIFORM_BUFFER_BINDINGS      = 0x8A2F,
    MAX_SHADER_STORAGE_BUFFER_BINDINGS = 0x90DD,
    UNIFORM_BUFFER_OFFSET_ALIGNMENT  = 0x8A34,
    SHADER_STORAGE_BUFFER_OFFSET_ALIGNMENT = 0x90DF,
    SUBGROUP_SIZE_KHR                = 0x9532,
    SUBGROUP_SUPPORTED_STAGES_KHR    = 0x9533,
    SUBGROUP_SUPPORTED_FEATURES_KHR  = 0x9534,
    SUBGROUP_QUAD_ALL_STAGES_KHR     = 0x9535,
    // debug
    DEBUG_SOURCE_APPLICATION         = 0x824A,
    // object label namespaces
    TEXTURE                          = 0x1702,
    PROGRAM                          = 0x82E2,
    BUFFER                           = 0x82E0,
};

enum : GLbitfield {
    SHADER_IMAGE_ACCESS_BARRIER_BIT  = 0x00000020,
    TEXTURE_FETCH_BARRIER_BIT        = 0x00000008,
    UNIFORM_BARRIER_BIT              = 0x00000004,
    TEXTURE_UPDATE_BARRIER_BIT       = 0x00000100,
    FRAMEBUFFER_BARRIER_BIT          = 0x00000400,
    SHADER_STORAGE_BARRIER_BIT       = 0x00002000,
    BUFFER_UPDATE_BARRIER_BIT        = 0x00000200,
    PIXEL_BUFFER_BARRIER_BIT         = 0x00000080,
    SUBGROUP_FEATURE_BASIC_BIT_KHR   = 0x00000001,
    SUBGROUP_FEATURE_VOTE_BIT_KHR    = 0x00000002,
    SUBGROUP_FEATURE_ARITHMETIC_BIT_KHR = 0x00000004,
    SUBGROUP_FEATURE_BALLOT_BIT_KHR  = 0x00000008,
    SUBGROUP_FEATURE_SHUFFLE_BIT_KHR = 0x00000010,
    SUBGROUP_FEATURE_QUAD_BIT_KHR    = 0x00000080,
    COMPUTE_SHADER_BIT               = 0x00000020,
};

// X-macro list of every GL entry point the library uses: (return type, name, parameters).
// "required" functions must resolve or context creation fails; "optional" may be null.
#define FSR3GL_GL_REQUIRED_FUNCTIONS(X) \
    X(const GLubyte*, GetString,            (GLenum name)) \
    X(const GLubyte*, GetStringi,           (GLenum name, GLuint index)) \
    X(void,   GetIntegerv,                  (GLenum pname, GLint* data)) \
    X(GLuint, CreateShader,                 (GLenum type)) \
    X(void,   ShaderSource,                 (GLuint shader, GLsizei count, const GLchar* const* string, const GLint* length)) \
    X(void,   CompileShader,                (GLuint shader)) \
    X(void,   GetShaderiv,                  (GLuint shader, GLenum pname, GLint* params)) \
    X(void,   GetShaderInfoLog,             (GLuint shader, GLsizei bufSize, GLsizei* length, GLchar* infoLog)) \
    X(void,   DeleteShader,                 (GLuint shader)) \
    X(GLuint, CreateProgram,                (void)) \
    X(void,   AttachShader,                 (GLuint program, GLuint shader)) \
    X(void,   DetachShader,                 (GLuint program, GLuint shader)) \
    X(void,   LinkProgram,                  (GLuint program)) \
    X(void,   GetProgramiv,                 (GLuint program, GLenum pname, GLint* params)) \
    X(void,   GetProgramInfoLog,            (GLuint program, GLsizei bufSize, GLsizei* length, GLchar* infoLog)) \
    X(void,   DeleteProgram,                (GLuint program)) \
    X(void,   UseProgram,                   (GLuint program)) \
    X(void,   GetProgramInterfaceiv,        (GLuint program, GLenum programInterface, GLenum pname, GLint* params)) \
    X(void,   GetProgramResourceName,       (GLuint program, GLenum programInterface, GLuint index, GLsizei bufSize, GLsizei* length, GLchar* name)) \
    X(void,   GetProgramResourceiv,         (GLuint program, GLenum programInterface, GLuint index, GLsizei propCount, const GLenum* props, GLsizei count, GLsizei* length, GLint* params)) \
    X(void,   GetUniformiv,                 (GLuint program, GLint location, GLint* params)) \
    X(void,   ProgramUniform4f,             (GLuint program, GLint location, GLfloat v0, GLfloat v1, GLfloat v2, GLfloat v3)) \
    X(void,   ProgramUniform4ui,            (GLuint program, GLint location, GLuint v0, GLuint v1, GLuint v2, GLuint v3)) \
    X(void,   ProgramUniform4i,             (GLuint program, GLint location, GLint v0, GLint v1, GLint v2, GLint v3)) \
    X(void,   ProgramUniform2i,             (GLuint program, GLint location, GLint v0, GLint v1)) \
    X(void,   DispatchCompute,              (GLuint x, GLuint y, GLuint z)) \
    X(void,   MemoryBarrier,                (GLbitfield barriers)) \
    X(void,   CreateTextures,               (GLenum target, GLsizei n, GLuint* textures)) \
    X(void,   TextureStorage2D,             (GLuint texture, GLsizei levels, GLenum internalformat, GLsizei width, GLsizei height)) \
    X(void,   TextureSubImage2D,            (GLuint texture, GLint level, GLint xoffset, GLint yoffset, GLsizei width, GLsizei height, GLenum format, GLenum type, const void* pixels)) \
    X(void,   TextureParameteri,            (GLuint texture, GLenum pname, GLint param)) \
    X(void,   DeleteTextures,               (GLsizei n, const GLuint* textures)) \
    X(void,   ClearTexImage,                (GLuint texture, GLint level, GLenum format, GLenum type, const void* data)) \
    X(void,   BindTextureUnit,              (GLuint unit, GLuint texture)) \
    X(void,   BindImageTexture,             (GLuint unit, GLuint texture, GLint level, GLboolean layered, GLint layer, GLenum access, GLenum format)) \
    X(void,   CreateSamplers,               (GLsizei n, GLuint* samplers)) \
    X(void,   SamplerParameteri,            (GLuint sampler, GLenum pname, GLint param)) \
    X(void,   DeleteSamplers,               (GLsizei count, const GLuint* samplers)) \
    X(void,   BindSampler,                  (GLuint unit, GLuint sampler)) \
    X(void,   CreateBuffers,                (GLsizei n, GLuint* buffers)) \
    X(void,   NamedBufferStorage,           (GLuint buffer, GLsizeiptr size, const void* data, GLbitfield flags)) \
    X(void,   NamedBufferSubData,           (GLuint buffer, GLintptr offset, GLsizeiptr size, const void* data)) \
    X(void,   ClearNamedBufferData,         (GLuint buffer, GLenum internalformat, GLenum format, GLenum type, const void* data)) \
    X(void,   DeleteBuffers,                (GLsizei n, const GLuint* buffers)) \
    X(void,   BindBufferBase,               (GLenum target, GLuint index, GLuint buffer)) \
    X(void,   BindBufferRange,              (GLenum target, GLuint index, GLuint buffer, GLintptr offset, GLsizeiptr size)) \
    X(GLenum, GetError,                     (void))

#define FSR3GL_GL_OPTIONAL_FUNCTIONS(X) \
    X(void,   ObjectLabel,                  (GLenum identifier, GLuint name, GLsizei length, const GLchar* label)) \
    X(void,   PushDebugGroup,               (GLenum source, GLuint id, GLsizei length, const GLchar* message)) \
    X(void,   PopDebugGroup,                (void))

struct Api
{
#define FSR3GL_DECLARE_FN(ret, name, params) typedef ret (FSR3GL_APIENTRY* PFN_##name) params; PFN_##name name = nullptr;
    FSR3GL_GL_REQUIRED_FUNCTIONS(FSR3GL_DECLARE_FN)
    FSR3GL_GL_OPTIONAL_FUNCTIONS(FSR3GL_DECLARE_FN)
#undef FSR3GL_DECLARE_FN

    // Loads all functions. Returns false and names the first missing required function.
    bool load(void* (*getProcAddress)(const char*), const char** missing);
};

} } // namespace fsr3gl::gl
