// fsr3-opengl - OpenGL 4.6 port of AMD FidelityFX Super Resolution 3.1 (FSR 3.1).
//
// Public API. See README.md for conventions (motion vectors, jitter, depth), the GL state the
// library touches, and the extension requirements.
//
// Threading / GL rules:
//  * Every function that takes a Context must be called on a thread where the host's GL context
//    (the one passed implicitly through getProcAddress) is current - or, for a host that proxies
//    GL calls to a render thread, wherever the host's proxies are valid.
//  * createContext()/resize()/destroyContext() may issue synchronous GL calls (glGet*, shader
//    compile/link status, program introspection). dispatch*() never does: no glGet*, no
//    glGetError, no queries, no mapping, no fences, no client memory of unknown size.
//
// Copyright (c) 2026 fsr3-opengl contributors. MIT licence (see LICENSE).
// Shader code comes from the AMD FidelityFX SDK (MIT, see THIRD_PARTY_NOTICES.md).
#pragma once

#include <cstdint>

namespace fsr3gl {

// Host GL loader: return the address of a GL entry point ("glDispatchCompute", ...) or null.
typedef void* (*GetProcAddressFn)(const char* name);

// Severity: 0 = info, 1 = warning, 2 = error.
typedef void (*MessageFn)(int severity, const char* message, void* user);

enum class Result : int32_t
{
    Ok = 0,
    InvalidArgument,
    MissingGLFunction,      // a required GL entry point could not be loaded
    UnsupportedGL,          // GL < 4.5 or a hard limit (image units, ...) too small
    ShaderCompileFailed,    // see the message callback for the driver log
    OutOfRange,             // e.g. render size above the context maximum
    NotCreated,             // feature disabled at context creation (e.g. frame interpolation)
};

const char* resultToString(Result r);

enum ContextFlags : uint32_t
{
    CONTEXT_HDR_COLOR                    = 1u << 0,  // colour input is linear HDR (e.g. RGBA16F, values > 1)
    CONTEXT_DEPTH_INVERTED               = 1u << 1,  // reverse-Z: near = 1, far = 0
    CONTEXT_DEPTH_INFINITE               = 1u << 2,  // infinite far plane
    CONTEXT_AUTO_EXPOSURE                = 1u << 3,  // compute exposure internally (ignore UpscaleDesc::exposure)
    CONTEXT_DISPLAY_RES_MOTION_VECTORS   = 1u << 4,  // motion vectors are at display (upscale) resolution
    CONTEXT_MOTION_VECTORS_JITTERED      = 1u << 5,  // motion vectors include the jitter delta (library cancels it)
    CONTEXT_ENABLE_FRAME_INTERPOLATION   = 1u << 6,  // also create optical flow + frame interpolation passes
    CONTEXT_DISABLE_SUBGROUP_OPS         = 1u << 7,  // never use GL_KHR_shader_subgroup even if available
    CONTEXT_DEBUG_GROUPS                 = 1u << 8,  // wrap passes in glPushDebugGroup / label objects (KHR_debug)
};

enum class QualityMode : int32_t
{
    NativeAA         = 0,  // 1.0x
    Quality          = 1,  // 1.5x
    Balanced         = 2,  // 1.7x
    Performance      = 3,  // 2.0x
    UltraPerformance = 4,  // 3.0x
};

// A host-owned GL texture (GL_TEXTURE_2D). Only mip level 0 is read/written.
struct Texture
{
    uint32_t name   = 0;   // GL texture name; 0 = not provided
    uint32_t width  = 0;   // informational / validation only
    uint32_t height = 0;
};

struct ContextDesc
{
    uint32_t maxRenderWidth   = 0;   // largest render resolution that will ever be dispatched
    uint32_t maxRenderHeight  = 0;
    uint32_t displayWidth     = 0;   // upscale (output) resolution
    uint32_t displayHeight    = 0;
    uint32_t flags            = 0;   // ContextFlags

    // GL internal format of every UpscaleDesc::output texture. Supported: GL_RGBA16F (default),
    // GL_RGBA32F, GL_RGBA8, GL_RGB10_A2, GL_R11F_G11F_B10F, GL_RGBA16.
    uint32_t outputFormat     = 0x881A;
    // Same for frame interpolation outputs and the colour it reads (CONTEXT_ENABLE_FRAME_INTERPOLATION).
    uint32_t interpolationOutputFormat = 0x881A;

    GetProcAddressFn getProcAddress = nullptr;

    // Binding ranges the library may use (see README "GL state"). Defaults use the low slots.
    uint32_t textureUnitBase          = 0;  // uses [base, base + 16) texture units (+ sampler objects)
    uint32_t imageUnitBase            = 0;  // uses [base, base + 8) image units; base + 8 must be <= GL_MAX_IMAGE_UNITS
    uint32_t uniformBufferBindingBase = 0;  // uses [base, base + 2)
    uint32_t storageBufferBindingBase = 0;  // uses [base, base + 1)

    MessageFn messageCallback = nullptr;
    void*     messageUserData = nullptr;
};

// Per-frame upscaler input. All render-resolution inputs must be at least renderWidth x renderHeight
// and are read from texel (0,0) (GL texture origin, i.e. bottom-left of the image).
struct UpscaleDesc
{
    Texture color;                       // required. Jittered scene colour, render resolution (RGBA16F for HDR).
    Texture depth;                       // required. Device depth in [0,1] (GL_DEPTH_COMPONENT*/R32F), render resolution.
    Texture motionVectors;               // required. RG16F/RG32F, see README "Motion vectors".
    Texture exposure;                    // optional. 1x1, .r = exposure multiplier. Ignored with CONTEXT_AUTO_EXPOSURE. 0 = 1.0
    Texture reactive;                    // optional. R8/R16F render-res mask [0,1]: 1 = rely on current frame.
    Texture transparencyAndComposition;  // optional. R8 render-res mask [0,1] for non-occluding transparency/animation.
    Texture output;                      // required. displayWidth x displayHeight, format == ContextDesc::outputFormat.

    uint32_t renderWidth   = 0;          // 0 = color.width. Can change every frame (dynamic resolution).
    uint32_t renderHeight  = 0;
    uint32_t upscaleWidth  = 0;          // 0 = ContextDesc::displayWidth. Must be <= display size.
    uint32_t upscaleHeight = 0;

    float jitterX = 0.0f;                // sub-pixel jitter in render pixels, [-0.5, 0.5]; see README
    float jitterY = 0.0f;
    float motionVectorScaleX = 1.0f;     // multiplies the stored vectors to get UV-space (prev - current)
    float motionVectorScaleY = 1.0f;

    float frameTimeDeltaMs = 16.6f;      // milliseconds since the previous frame
    float cameraNear = 0.1f;             // world units, always the near plane distance (> 0)
    float cameraFar  = 1000.0f;          // world units (ignored with CONTEXT_DEPTH_INFINITE)
    float cameraFovAngleVertical = 1.0f; // radians
    float viewSpaceToMetersFactor = 1.0f;// world units -> metres (SL: 1.0)
    float preExposure = 1.0f;            // value the colour was multiplied by before the library sees it

    float sharpness = 0.0f;              // [0,1], used when enableSharpening
    bool  enableSharpening = false;      // run RCAS after accumulation
    bool  reset = false;                 // discard history (camera cut, teleport, first frame)
    bool  debugView = false;             // overwrite output with the FSR debug view
};

// Tunables (FSR 3.1 "configure" keys). All persist until changed.
enum class Tunable : int32_t
{
    VelocityFactor = 0,              // [0,1] default 1
    ReactivenessScale,               // >= 0 default 1
    ShadingChangeScale,              // >= 0 default 1
    AccumulationAddedPerFrame,       // [0,1] default 1/3
    MinDisocclusionAccumulation,     // [-1,1] default -1/3
};

// --- Frame interpolation (CONTEXT_ENABLE_FRAME_INTERPOLATION) ----------------------
// Per real (rendered) frame, after the upscaler: records depth / motion data for the frame.
struct FrameGenPrepareDesc
{
    Texture depth;                       // same conventions as UpscaleDesc
    Texture motionVectors;
    uint32_t renderWidth  = 0;
    uint32_t renderHeight = 0;
    float jitterX = 0.0f, jitterY = 0.0f;
    float motionVectorScaleX = 1.0f, motionVectorScaleY = 1.0f;
    float frameTimeDeltaMs = 16.6f;
    float cameraNear = 0.1f, cameraFar = 1000.0f, cameraFovAngleVertical = 1.0f;
    float viewSpaceToMetersFactor = 1.0f;
    uint64_t frameID = 0;                // must increase by exactly 1 per real frame
};

// How the interpolation source colour is encoded (FfxBackbufferTransferFunction).
enum class TransferFunction : uint32_t
{
    SRGB  = 0,   // display-referred [0,1] (tonemapped, sRGB or linear-LDR values)
    PQ    = 1,   // HDR10 / PQ encoded
    SCRGB = 2,   // linear scRGB HDR
};

// Produces the frame halfway between the previous and the current real frame.
struct InterpolateDesc
{
    Texture currentColor;                // required. Real frame N, display resolution, WITHOUT UI (HUD-less)
    Texture currentColorWithUi;          // optional. Same frame WITH UI; if given, UI is re-composited onto
                                         // the interpolated frame (FSR "HUD-less" mode), see DESIGN_FRAME_PACING.md
    Texture output;                      // required. Receives the interpolated frame (N-1 -> N), RGBA format == interpolationOutputFormat
    uint32_t renderWidth  = 0;           // render size of frame N (as given to dispatchFrameGenPrepare)
    uint32_t renderHeight = 0;
    float frameTimeDeltaMs = 16.6f;
    float cameraNear = 0.1f, cameraFar = 1000.0f, cameraFovAngleVertical = 1.0f;
    float viewSpaceToMetersFactor = 1.0f;
    bool  reset = false;                 // camera cut: output will be a copy, not an interpolation
    TransferFunction transferFunction = TransferFunction::SRGB;
    float minLuminance = 0.0f, maxLuminance = 1.0f; // nits, for PQ/scRGB
    uint64_t frameID = 0;                // id given to the matching dispatchFrameGenPrepare call (frame N)
    bool  debugView = false;
};

struct Context;

Result createContext(const ContextDesc& desc, Context** outContext);
void   destroyContext(Context* context);

// Recreates size-dependent resources (history is reset). Programs are kept.
Result resizeContext(Context* context, uint32_t maxRenderWidth, uint32_t maxRenderHeight,
                     uint32_t displayWidth, uint32_t displayHeight);

Result dispatchUpscale(Context* context, const UpscaleDesc& desc);
Result setTunable(Context* context, Tunable key, float value);

Result dispatchFrameGenPrepare(Context* context, const FrameGenPrepareDesc& desc);
Result dispatchInterpolation(Context* context, const InterpolateDesc& desc);

// --- helpers (no GL) -------------------------------------------------------------------------
float  getUpscaleRatio(QualityMode mode);
void   getRenderResolution(QualityMode mode, uint32_t displayWidth, uint32_t displayHeight,
                           uint32_t* renderWidth, uint32_t* renderHeight);
// Length of the Halton(2,3) jitter cycle for the given ratio (8 * (display/render)^2).
int32_t getJitterPhaseCount(uint32_t renderWidth, uint32_t displayWidth);
// Jitter for frameIndex in render pixels, each component in [-0.5, 0.5].
void   getJitterOffset(int32_t frameIndex, int32_t phaseCount, float* jitterX, float* jitterY);

} // namespace fsr3gl
