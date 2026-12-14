/**
 * @file fsshelter.h
 * @brief Weather: overhead shelter map, the depth of the static scene seen straight down around the camera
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

#ifndef FS_SHELTER_H
#define FS_SHELTER_H

#include "llframetimer.h"
#include "llglstates.h"
#include "llrendertarget.h"
#include "llsingleton.h"
#include "v2math.h"
#include "v3math.h"

#include "glm/mat4x4.hpp"

#include <memory>

class LLGLSLShader;
class LLVertexBuffer;

// An orthographic depth map looking straight down on a square around the camera: what keeps rain
// and snow off. It holds the static scene only (terrain, trees, region objects); avatars,
// attachments, rigged meshes, animesh and physical objects are left out. Faint, fullbright and
// glowing blended surfaces are left out too (fsweather::shelterCountsBlended).
//
// Drawn with LLPipeline::renderShadow under LLPipeline::sShelterRender, after the sun shadow maps
// and before the main stateSort. It doesn't depend on RenderShadowDetail.
// Redrawn only on need (fsweather::shelterNeedsRedraw): the camera moved 4 m, a second passed, or
// the region, a want() (which sets the params) or the allocation changed. Between draws the map, its centre, top and
// matrix stay as last drawn, so a consumer must place itself by those, never by the camera.
//
// In a shader (after bindUniforms):
//   uniform sampler2D fs_shelter_map;  // raw depth, no compare mode, nearest filtering
//   uniform mat4 fs_shelter_mat;       // agent space -> map clip space (worldToMap)
//   uniform vec2 fs_shelter_range;     // x: z of the map's top (agent space), y: its depth in metres
//
//   vec4 c = fs_shelter_mat * vec4(pos_agent, 1.0);  // orthographic: c.w is 1
//   vec2 uv = c.xy * 0.5 + 0.5;                      // outside [0, 1]: not covered by the map
//   float d = texture(fs_shelter_map, uv).r;         // 0 at the top, 1 at the bottom (standard depth)
//   float surface_z = fs_shelter_range.x - d * fs_shelter_range.y;
//   // d == 1.0 (the clear value) means nothing in the column, within the map's height range
//
// Shaders that start from eye space positions multiply by the inverse view first.
//
// Foliage is porous, not a roof: alpha tested casters (leaves, LL trees, grass, fences) write no depth in the pass but
// their own top into a colour attachment (the nearest, GL_MIN; porous()): red for a porous texture, green for a whole
// one (mean alpha from 0.7, an opaque texture in alpha mask mode, which stays a roof). A combine pass
// (fsShelterCombineF.glsl) writes what the shaders sample: r the solid surfaces' depth (the map above), g the
// foliage's top over them (1: none), b how much foliage stands over a place, 0..1, blurred over about a metre
// (fs_foliage_through, fsShelterF.glsl).
class FSShelterMap : public LLSingleton<FSShelterMap>
{
    LLSINGLETON_EMPTY_CTOR(FSShelterMap);

public:
    struct Params
    {
        F32 size_m = 80.f;   // side of the square, centred on the camera
        F32 above_m = 60.f;  // the map's top, above the camera
        F32 below_m = 60.f;  // its bottom, below the camera
        U32 resolution = 512;
    };

    // Reference counted: drawn while anyone wants it. The last user's params apply. The target is
    // allocated when next drawn and released with the last user.
    void want(bool on, const Params& p = Params());

    // Once per frame, from the display loop: no-op unless wanted.
    void render();

    // nullptr until the map has been drawn
    LLRenderTarget* target();
    const glm::mat4& worldToMap() const { return mWorldToMap; }
    // Weather: lying snow. The square's centre (agent space, as of the last draw) and side in metres.
    const LLVector2& centre() const { return mCentre; }
    F32 size() const { return llmax(mParams.size_m, 1.f); }

    // fs_shelter_map on the texture unit after the program's own (shader.mActiveTextureChannels), or on
    // unit when given (a caller that takes units past the program's own first), fs_shelter_mat and
    // fs_shelter_range. Without a map fs_shelter_range is (0, 0): the sampler still names its own unit,
    // but what is bound there is not to be sampled. False when no texture unit is left (logged once):
    // fs_shelter_range is (0, 0) and the sampler is left as it was.
    bool bindUniforms(LLGLSLShader& shader, S32 unit = -1);

    // The GL buffers (context loss, shader reload); allocated again when next drawn.
    void release();

    // FSWeatherShelterDebug: the map's depth in the lower right corner of dst (red: darker is higher).
    void drawDebug(LLRenderTarget* dst, LLVertexBuffer* screen_tri);

    // During the map's pass (LLPipeline::sShelterRender): the porous casters drawn between on and off (see above)
    void porous(bool on);

private:
    U32 mUsers = 0;
    bool mDebugUser = false;
    bool mValid = false;
    Params mParams;
    LLRenderTarget mTarget; // the pass: depth (solid), colour (the foliage's top)
    LLRenderTarget mOut;    // the combined map the shaders sample
    LLRenderTarget mRows;   // the foliage tent along x, the combine's first pass
    std::unique_ptr<LLGLDepthTest> mPorousDepth;
    std::unique_ptr<LLGLEnable> mPorousBlend;
    LLVector2 mCentre;
    F32 mTop = 0.f;
    F32 mDepth = 0.f;
    glm::mat4 mWorldToMap = glm::mat4(1.f);
    // the last draw: camera origin, region, age; mForce: draw next frame whatever the camera did
    LLVector3 mDrawnAt;
    U64 mDrawnRegion = 0;
    LLFrameTimer mSinceDraw;
    bool mForce = true;
};

#endif // FS_SHELTER_H
