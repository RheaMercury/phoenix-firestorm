/**
 * @file fssnowpass.h
 * @brief Weather: the lying snow's cover, worked out once per pixel before the lighting
 *
 * $LicenseInfo:firstyear=2026:license=fsviewerlgpl$
 * Phoenix Firestorm Viewer Source Code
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

#ifndef FS_SNOWPASS_H
#define FS_SNOWPASS_H

#include "llrendertarget.h"
#include "llsingleton.h"

#include <vector>

class LLGLSLShader;
class LLVertexBuffer;

// The lying snow's cover, one full-screen draw (fsSnowPassF.glsl) at the start of each lighting pass
// (LLPipeline::renderDeferredLighting: the main view, reflection probe faces with the cheap cover, mirrors), over
// the G-buffer as drawn (deep snow included). It reads the G-buffer and writes five targets of its own, so the
// G-buffer itself is never changed (no feedback loop, and screen-space reflections and the rest still read it bare):
//   0-2: the covered G-buffer (albedo RGBA16F, specular/ORM RGBA16F, normal in the G-buffer's own format), the
//        surface the local lights light, as fs_snow_gbuffer covered it in each light pass before: a PBR pixel's
//        albedo, ORM and normal; a partly covered legacy pixel stays legacy (sRGB albedo and specular, gloss,
//        environment intensity); a wholly covered legacy pixel turns PBR (flag GBUFFER_FLAG_HAS_PBR, its geometric
//        normal packed in blue), so every light takes the PBR branch there.
//   3:   rgb the snow's own colour (linear), a its roughness
//   4:   xyz the snow's own normal (eye space), w the cover as the sun pass shows it
// The sun pass (softenLightF.glsl) reads 3 and 4 and mixes the snow over its wet material, as fs_apply_snow did.
// The local light passes read 0-2 in place of the G-buffer (bindLight), as plain G-buffer data.
// One set of targets per G-buffer drawn into (main view, probe faces, mirrors), sized as it is. Nothing is drawn or
// allocated while no snow lies.
class FSSnowPass : public LLSingleton<FSSnowPass>
{
    LLSINGLETON_EMPTY_CTOR(FSSnowPass);

public:
    // The pass over gPipeline.mRT's G-buffer, before the sun pass. Not drawn (no snow, no program, a failed
    // allocation): the sun and light passes show no snow this lighting pass.
    void render(LLVertexBuffer* screen_tri);
    // The sun pass: targets 3 and 4 on unit and unit + 1 (fs_snow_pass_c, fs_snow_pass_n); false when the pass did
    // not draw this lighting pass
    bool bindLayer(LLGLSLShader& shader, S32 unit);
    // The sun pass with no snow: both layer samplers on unit (a 2D sampler's, so no unit holds two sampler types)
    static void unbindLayer(LLGLSLShader& shader, S32 unit);
    // A local light pass, after bindDeferredShader: the covered G-buffer on its G-buffer samplers
    void bindLight(LLGLSLShader& shader);
    // After the local lights: the G-buffer back on the units bindLight took (later programs bound fast expect it
    // there), and this lighting pass's cover done
    void endLighting();
    // The GL objects (snow gone, context loss); allocated when next drawn
    void release();

private:
    struct Slot
    {
        const LLRenderTarget* mKey = nullptr; // the G-buffer these targets go with
        LLRenderTarget mCovered;              // attachments 0-3
        LLRenderTarget mLayerN;               // attachment 4, attached to mCovered's framebuffer
    };
    Slot* slotFor(const LLRenderTarget& gbuffer);

    static constexpr U32 SLOTS = 3;
    Slot mSlots[SLOTS];
    Slot* mActive = nullptr;         // drawn for this lighting pass
    std::vector<S32> mLightUnits;    // unit, attachment pairs bindLight took
    bool mAllocated = false;
    bool mFailed = false;            // an allocation failed: not tried again at this size
    U32 mFailedWidth = 0;            // the size it failed at; another size tries again
    U32 mFailedHeight = 0;
};

#endif // FS_SNOWPASS_H
