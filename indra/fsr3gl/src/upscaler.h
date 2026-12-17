// fsr3-opengl - FSR 3.1 upscaler host logic (GL port of ffx_fsr3upscaler.cpp, FidelityFX SDK v1.1.4).
#pragma once

#include "context.h"

namespace fsr3gl { namespace detail {

// Mirrors Fsr3UpscalerConstants (ffx_fsr3upscaler_private.h) == cbFSR3Upscaler std140 layout.
struct UpscalerConstants
{
    int32_t renderSize[2];
    int32_t previousFrameRenderSize[2];
    int32_t upscaleSize[2];
    int32_t previousFrameUpscaleSize[2];
    int32_t maxRenderSize[2];
    int32_t maxUpscaleSize[2];
    float   deviceToViewDepth[4];
    float   jitterOffset[2];
    float   previousFrameJitterOffset[2];
    float   motionVectorScale[2];
    float   downscaleFactor[2];
    float   motionVectorJitterCancellation[2];
    float   tanHalfFOV;
    float   jitterPhaseCount;
    float   deltaTime;
    float   deltaPreExposure;
    float   viewSpaceToMetersFactor;
    float   frameIndex;
    float   velocityFactor;
    float   reactivenessScale;
    float   shadingChangeScale;
    float   accumulationAddedPerFrame;
    float   minDisocclusionAccumulation;
};
static_assert(sizeof(UpscalerConstants) == 148, "must match cbFSR3Upscaler (std140)");

class Upscaler
{
public:
    explicit Upscaler(ContextImpl& ctx) : m_ctx(ctx) {}
    ~Upscaler();

    Result createPrograms();
    Result createResources(uint32_t maxRenderW, uint32_t maxRenderH, uint32_t displayW, uint32_t displayH);
    void   destroyResources();
    Result dispatch(const UpscaleDesc& desc);
    Result setTunable(Tunable key, float value);

private:
    enum Owned
    {
        ACCUMULATION_1, ACCUMULATION_2, LUMA_1, LUMA_2, INTERMEDIATE_FP16X1, SHADING_CHANGE, NEW_LOCKS,
        UPSCALED_1, UPSCALED_2, SPD_MIPS, FARTHEST_DEPTH_MIP1, LUMA_HISTORY_1, LUMA_HISTORY_2,
        DILATED_REACTIVE_MASKS, LANCZOS_LUT, DEFAULT_REACTIVITY, DEFAULT_EXPOSURE, FRAME_INFO,
        DILATED_DEPTH, DILATED_MV, RECONSTRUCTED_PREV_DEPTH, OWNED_COUNT
    };

    enum Pass
    {
        PASS_PREPARE_INPUTS, PASS_LUMA_PYRAMID, PASS_SHADING_CHANGE_PYRAMID, PASS_SHADING_CHANGE,
        PASS_PREPARE_REACTIVITY, PASS_LUMA_INSTABILITY, PASS_ACCUMULATE, PASS_ACCUMULATE_SHARPEN,
        PASS_RCAS, PASS_DEBUG_VIEW, PASS_COUNT
    };

    void setupDeviceDepthToViewSpaceDepthParams(const UpscaleDesc& d);

    ContextImpl& m_ctx;
    ProgramInfo m_programs[PASS_COUNT];
    Tex2D m_tex[OWNED_COUNT];
    gl::GLuint m_atomicBuffer = 0;   // two SPD counters (luma pyramid, shading change pyramid)
    size_t m_atomicStride = 256;

    UpscalerConstants m_constants = {};
    uint32_t m_maxRender[2] = {};
    uint32_t m_display[2] = {};
    bool  m_firstExecution = true;
    uint32_t m_resourceFrameIndex = 0;
    float m_previousJitterOffset[2] = {};
    float m_preExposure = 0.0f;
    float m_previousFramePreExposure = 0.0f;
};

} }
