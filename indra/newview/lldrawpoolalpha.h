/**
 * @file lldrawpoolalpha.h
 * @brief LLDrawPoolAlpha class definition
 *
 * $LicenseInfo:firstyear=2002&license=viewerlgpl$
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

#ifndef LL_LLDRAWPOOLALPHA_H
#define LL_LLDRAWPOOLALPHA_H

#include "lldrawpool.h"
#include "llrender.h"
#include "llframetimer.h"
#include "fsrender/gpudriven/fsgpudrivenalpha.h" // <FS:Trish/> EFSGDDAlphaPass

class LLFace;
class LLColor4;
class LLGLSLShader;

class LLDrawPoolAlpha final: public LLRenderPass
{
public:

    // set by llsettingsvo so lldrawpoolalpha has quick access to the water plane in eye space
    static LLVector4 sWaterPlane;

    enum
    {
        VERTEX_DATA_MASK =  LLVertexBuffer::MAP_VERTEX |
                            LLVertexBuffer::MAP_NORMAL |
                            LLVertexBuffer::MAP_COLOR |
                            LLVertexBuffer::MAP_TEXCOORD0
    };
    virtual U32 getVertexDataMask() { return VERTEX_DATA_MASK; }

    LLDrawPoolAlpha(U32 type);
    /*virtual*/ ~LLDrawPoolAlpha();

    /*virtual*/ S32 getNumPostDeferredPasses();
    /*virtual*/ void renderPostDeferred(S32 pass);
    /*virtual*/ S32  getNumPasses() { return 1; }

    // <FS:Trish> Weighted blended order-independent transparency (FSRenderAlphaWBOIT)
    enum EWBOITPhase
    {
        WBOIT_OFF = 0,      // stock sorted alpha, every draw
        WBOIT_ACCUMULATE,   // source-over draws only, into the WBOIT targets, no glow, no depth writes
        WBOIT_RESIDUAL,     // custom blend draws only, sorted over the composite, plus every draw's glow
        WBOIT_DEPTH,        // depth only for the accumulated draws, where stock alpha writes depth
        WBOIT_SPLAT,        // FSRenderAlphaVBOIT: the accumulated draws' extinction, colour off, no depth test
    };
    // </FS:Trish>

    // <FS:Trish> WBOIT phase
    //void forwardRender(bool write_depth = false);
    void forwardRender(bool write_depth = false, EWBOITPhase wboit_phase = WBOIT_OFF);
    // </FS:Trish>
    /*virtual*/ void prerender();

    void renderDebugAlpha();

    void renderGroupAlpha(LLSpatialGroup* group, U32 type, U32 mask, bool texture = true);
    // <FS:Trish> WBOIT phase
    //void renderAlpha(U32 mask, bool depth_only = false, bool rigged = false);
    void renderAlpha(U32 mask, bool depth_only = false, bool rigged = false, EWBOITPhase wboit_phase = WBOIT_OFF);
    // </FS:Trish>
    void renderAlphaHighlight();

    static bool sShowDebugAlpha;
    static bool sShowDebugAlphaRigged;

private:
    LLGLSLShader* target_shader;

    // setup by beginFooPass, [0] is static variant, [1] is rigged variant
    LLGLSLShader* simple_shader = nullptr;
    LLGLSLShader* fullbright_shader = nullptr;
    LLGLSLShader* emissive_shader = nullptr;
    LLGLSLShader* pbr_emissive_shader = nullptr;
    LLGLSLShader* pbr_shader = nullptr;

    void drawEmissive(LLDrawInfo* draw);
    void renderEmissives(std::vector<LLDrawInfo*>& emissives);
    void renderRiggedEmissives(std::vector<LLDrawInfo*>& emissives);
    void renderPbrEmissives(std::vector<LLDrawInfo*>& emissives);
    void renderRiggedPbrEmissives(std::vector<LLDrawInfo*>& emissives);
    bool TexSetup(LLDrawInfo* draw, bool use_material);
    void RestoreTexSetup(bool tex_setup);

    // <FS:Trish> Switch the non-rigged alpha shaders between stock and WBOIT output (FSVBOIT::EOutput)
    //void setWBOITOutput(bool enable);
    void setWBOITOutput(S32 output);
    // One order-independent accumulation of the source-over draws: WBOIT, with FSRenderAlphaVBOIT the extinction
    // splat and integration first. with_rigged: the rigged draws too (hybrid OIT). False without the targets.
    bool renderOITAccumulation(bool with_rigged);
    // FSRenderAlphaGlassScattering: the shaders' fs_glass bits. SPLIT: glass-like fragments leave the hybrid's core
    // pass for its fringe; WRITE: the accumulation writes the glass terms (uniforms from LLPipeline::fsCopyGlassScene)
    enum EGlassMode
    {
        FS_GLASS_OFF = 0,
        FS_GLASS_SPLIT = 1,
        FS_GLASS_WRITE = 2,
    };
    void setGlassUniforms(S32 mode);
    // Whether any draw this pool's accumulation takes could be glass-like by the shaders' rule (a conservative
    // superset: textures and specular AA can only make fewer fragments glass-like). False: no scene copy, mips,
    // glass attachment or glass composite for this pool this frame. False too while the setting is off.
    bool fsPoolHasGlass();
    // </FS:Trish>

    // <FS:Trish> Two-pass rigged alpha (FSRenderHairTwoPass). The values are the shaders' fs_hair_pass.
    enum EHairPass
    {
        HAIR_OFF = 0,   // stock: one sorted, blended, depth writing pass
        HAIR_CORE,      // coverage at or above the threshold only, blended, writes depth
        HAIR_FRINGE,    // coverage below the threshold only, blended over the core, no depth writes
        HAIR_DEPTH,     // depth only, every fragment the stock pass would have written
        HAIR_OPAQUE,    // FSRenderAlphaCorePrepass: depth only, the fully opaque part of the core, ahead of the core pass
    };
    // FSRenderAlphaCorePrepass: the core's fully opaque fragments as depth first, so the layers they hide are
    // rejected before the core pass lights them
    void renderCorePrepass(bool vboit_only = false);
    void renderGLTFAlpha();             // <FS:Trish/> FSRenderAlphaVBOIT on its own: the GLTF alpha the core pass drew
    bool renderRiggedAlphaTwoPass();
    void setHairUniforms(F32 threshold, bool reset);
    EHairPass mHairPass = HAIR_OFF;
    // Hybrid order-independent transparency (FSRenderAlphaHybridOIT): solid cores of all blended alpha
    // depth sorted, the soft rest accumulated by WBOIT. False when the stock or older paths apply.
    bool renderHybridOIT();
    bool mFSHybridOIT = false;          // inside renderHybridOIT
    // FSRenderAlphaHybridOITDistance: which groups renderAlpha takes while the hybrid OIT splits them by distance
    enum EFSDistanceSplit : U8 { FS_SPLIT_ALL, FS_SPLIT_NEAR, FS_SPLIT_FAR };
    EFSDistanceSplit mFSDistanceSplit = FS_SPLIT_ALL;
    F32 mFSSplitDistance = 0.f;         // metres from the camera to the group's box
    // </FS:Trish>

    // <FS:Trish> Whether the current forwardRender pass writes depth (FSPerfAlphaGlowSkip)
    bool mFSWriteDepth = false;
    // </FS:Trish>

    // <FS:Trish> FSRenderLowResParticles (fslowresparticles.h): the FSLowResParticles::EMode of the passes, OFF
    // (0) but in the main view's post-water pool. renderLowResParticles draws the particles its passes skipped.
    S32 mFSLowRes = 0;
    void renderLowResParticles();
    // Parts of renderPostDeferred, forwardRender and renderAlpha (fsdrawpoolalpha.cpp)
    void fsBeginLowResParticles();
    void fsPassDepthWrites(bool& write_depth, EWBOITPhase wboit_phase);
    void fsRenderDebugAlpha();
    EFSGDDAlphaPass fsGDDAlphaPassKind(bool depth_only, EWBOITPhase wboit_phase);
    void fsDrawBlendFunc(LLDrawInfo& params, EWBOITPhase wboit_phase);
    // </FS:Trish>

    // our 'normal' alpha blend function for this pass
    LLRender::eBlendFactor mColorSFactor;
    LLRender::eBlendFactor mColorDFactor;
    LLRender::eBlendFactor mAlphaSFactor;
    LLRender::eBlendFactor mAlphaDFactor;

    // if true, we're executing a rigged render pass
    bool mRigged = false;
};

#endif // LL_LLDRAWPOOLALPHA_H
