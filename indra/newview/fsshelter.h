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
#include "llquaternion.h"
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
// When it is drawn (FSPerfShelterScroll, after the sun shadow cache's scrolling): the map's square stays put while
// the camera is within 4 m of its centre. Past that it moves to the camera, snapped to whole texels, and the map in
// use is copied into the other pass target shifted by those texels; only the strips the shift uncovered are drawn,
// each culled to its own box, so walking costs a thin strip now and then instead of the whole square. Its top stays
// too, until the camera has risen or sunk a quarter of the space above it (a full draw then, as the stored depths
// count from the top). A full draw only for no map yet, a region change, a want() (which sets the params), a new
// allocation, a shift of half the square or more, or a ridden linkset that moves (its roof moves with the camera).
// The scene under the map has no cheap change signal, so it is refreshed in 8 bands of rows: a second after the
// object count changed by enough (objects arrived or left), one band a frame until all are done; otherwise one band
// every 1.25 s, a full pass over the map every 10 s (a door that moved, a prim that was resized), at an eighth of a
// full draw's cost each. With FSPerfShelterScroll off it is drawn whole on those occasions, as before. Between draws
// the map, its centre, top and matrix stay as last drawn, so a consumer must place itself by those, never by the
// camera.
//
// The lee map (bindLee): R32F, the map's own texels, each the height below which a drop arriving along the current
// wind's slant is blocked (fs_lee_height, fsShelterF.glsl; FS_SHELTER_NONE for nothing). Baked by a small pass
// (fsShelterLeeF.glsl) right after each redraw, and when the wind's slant turned more than about a degree or its
// slope changed by 2 % (at most five times a second), or rain turned to snow. For the current precipitation only:
// rain's reach and slope cap, or snow's.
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
//
// The far map: the same map, coarser and much wider, so the ground's weather (wet ground, puddles, their rings, the
// lying cover and deep snow) reaches far past the near map's edge without a visible edge or a guess about roofs. A
// square of 2 x (the ground reach (by FSWeatherQuality) + FAR_MOVE_M) metres at FAR_RES texels (about 0.44 m a texel at the default 200 m
// reach), drawn only while the near map is wanted and the reach is past the near map's half side. Its schedule is
// the near map's, slower: it scrolls once the camera is half of FAR_MOVE_M from its centre, refreshes a band every
// FAR_SAFETY_REDRAW_S / 8 and FAR_CHANGED_REDRAW_S after a scene change; its top moves after 25 m of height. At most
// one of the two maps draws a full map or a scroll in a frame (unless riding), so they never stack into one long
// frame. A full draw costs about what one sun shadow cascade does. No lee map.
// Its shader side (fs_shelter_far_*) is in fsDeepSnowUtilF.glsl: the weather pass and the deep snow read it beyond the
// near map, fading out over its last stretch.
// <ID> Outside FSShelterMap: GCC can't use a nested struct's member initializers in a default argument of its enclosing class
struct FSShelterMapParams
{
    F32 size_m = 80.f;   // side of the square, centred on the camera
    F32 above_m = 60.f;  // the map's top, above the camera
    F32 below_m = 60.f;  // its bottom, below the camera
    U32 resolution = 512;
};
// </ID>

class FSShelterMap : public LLSingleton<FSShelterMap>
{
    LLSINGLETON_EMPTY_CTOR(FSShelterMap);

public:
    using Params = FSShelterMapParams; // <ID/>

    // Reference counted: drawn while anyone wants it. The last user's params apply. The target is
    // allocated when next drawn and released with the last user.
    void want(bool on, const Params& p = Params());

    // Once per frame, from the display loop: no-op unless wanted.
    void render();

    // nullptr until the map has been drawn
    LLRenderTarget* target();
    // Counts the map's draws: a consumer that bakes from it (the trail map) redraws when it changes
    U32 drawSerial() const { return mDrawSerial; }
    const glm::mat4& worldToMap() const { return mNear.mWorldToMap; }
    // Weather: lying snow. The square's centre (agent space, as of the last draw) and side in metres.
    const LLVector2& centre() const { return mNear.mCentre; }
    F32 size() const { return llmax(mParams.size_m, 1.f); }

    // fs_shelter_map on the texture unit after the program's own (shader.mActiveTextureChannels), or on
    // unit when given (a caller that takes units past the program's own first), fs_shelter_mat and
    // fs_shelter_range. Without a map fs_shelter_range is (0, 0): the sampler still names its own unit,
    // but what is bound there is not to be sampled. False when no texture unit is left (logged once):
    // fs_shelter_range is (0, 0) and the sampler is left as it was.
    bool bindUniforms(LLGLSLShader& shader, S32 unit = -1);

    // The lee map (see above) as fs_shelter_lee on unit (its own; after bindUniforms' unit), and fs_has_lee: 1 when it
    // is baked for this precipitation (snow or rain) on the map bindUniforms binds, else 0 and the shader marches the
    // map itself (fs_sheltered_slanted, fs_reached_height). False when fs_has_lee is 0.
    bool bindLee(LLGLSLShader& shader, S32 unit, bool snow);

    // The GL buffers (context loss, shader reload); allocated again when next drawn.
    void release();

    // FSWeatherShelterDebug: the map's depth in the lower right corner of dst (red: darker is higher).
    void drawDebug(LLRenderTarget* dst, LLVertexBuffer* screen_tri);

    // During the map's pass (LLPipeline::sShelterRender): the porous casters drawn between on and off (see above)
    void porous(bool on);

    // The far map (see above). How far it reaches from the camera (m, the ground reach (by FSWeatherQuality)), 0 when off.
    static F32 farReach();
    // Drawn and valid for the current region
    bool farValid() const { return mFar.mValid && mFar.mOut.isComplete(); }
    // Its square's centre (agent space, as last drawn) and side (m)
    const LLVector2& farCentre() const { return mFar.mCentre; }
    F32 farSize() const { return mFar.mSize; }
    // fs_shelter_far_map on unit, fs_shelter_far_mat and fs_shelter_far_range. Without a far map (off, not drawn yet,
    // or unit past the last) the range is (0, 0) and the sampler names fallback_unit (a unit holding a 2D sampler of
    // the program, or -1 to leave it), so it never shares a unit with a sampler of another type. False then.
    bool bindFarUniforms(LLGLSLShader& shader, S32 unit, S32 fallback_unit);

    static constexpr U32 FAR_RES = 1024;
    static constexpr F32 FAR_MOVE_M = 25.f;
    static constexpr F32 FAR_CHANGED_REDRAW_S = 5.f;
    static constexpr F32 FAR_SAFETY_REDRAW_S = 30.f;

private:
    // One map, near or far (FSPerfShelterScroll, see above): two pass targets (depth: the solid surfaces, colour: the
    // foliage's top) used in turn, so a scroll copies the one in use into the other shifted by whole texels; the
    // combined map the shaders sample (mOut, through mRows); its square, top and matrix as last drawn; its schedule.
    struct Layer
    {
        LLRenderTarget mPass[2];
        U32 mCur = 0;
        LLRenderTarget mOut;
        LLRenderTarget mRows;
        LLVector2 mCentre;
        F32 mTop = 0.f;
        F32 mDepth = 0.f;
        F32 mSize = 0.f;
        U32 mRes = 0;
        glm::mat4 mWorldToMap = glm::mat4(1.f);
        bool mValid = false;
        bool mForce = true;
        U64 mDrawnRegion = 0;
        S32 mDrawnObjects = -1;     // the object count the last refresh started from
        LLFrameTimer mSinceFull;    // since the last full draw (FSPerfShelterScroll off: since the last draw)
        LLFrameTimer mSinceBand;    // since the last band of the rolling refresh
        LLFrameTimer mSinceScene;   // since a scene change last started a refresh
        U32 mNextBand = 0;          // the rolling refresh's next band
        U32 mFastBands = 0;         // bands left of a refresh after a scene change, one a frame
        LLRenderTarget& pass() { return mPass[mCur]; }
    };
    // What a layer's schedule asks for this frame
    enum EWork { WORK_NONE, WORK_FULL, WORK_SCROLL, WORK_BAND };

    // Allocates the layer's targets at res (the same formats for both maps); false when it could not
    bool ensureLayer(Layer& layer, U32 res);
    void releaseLayer(Layer& layer);
    // One step of a layer's schedule: draws what is due (a full draw, a scroll with its strips, or a band), at most
    // one of them. size, above and below (m) give the square; follow_m how far the camera may stray from its centre
    // before it scrolls; full_s and band_s the safety refresh (a full draw with FSPerfShelterScroll off, else one band
    // every band_s); changed_s how soon after a scene change the map is refreshed. Returns what it did.
    EWork updateLayer(Layer& layer, const LLVector3& origin, U64 region, S32 objects, F32 size, F32 above, F32 below,
                      F32 follow_m, F32 full_s, F32 band_s, F32 changed_s, bool force_full);
    // Draws the static scene straight down into the given rectangles of target (texels of the layer's square, whose
    // centre, top and depth are set), each culled to its own box and drawn through a viewport and scissor of its own,
    // after clearing them when clear; then the combine into the layer's mOut (through mRows).
    void drawRects(Layer& layer, LLRenderTarget& target, const S32 (*rects)[4], U32 count, bool clear);
    // The combined map from the pass target in use (fsShelterCombineF.glsl)
    void combine(Layer& layer);
    void releaseFar();

    // Bakes the lee map when it is stale (see above); the map must be valid
    void updateLee();

    U32 mUsers = 0;
    bool mDebugUser = false;
    U32 mDrawSerial = 0; // see drawSerial()
    Params mParams;
    Layer mNear;
    Layer mFar;
    LLRenderTarget mLee;    // the lee map (see above)
    std::unique_ptr<LLGLDepthTest> mPorousDepth;
    std::unique_ptr<LLGLEnable> mPorousBlend;
    // riding: where the ridden linkset's root was, and how it was turned, at the last draw
    LLVector3 mRiddenAt;
    LLQuaternion mRiddenRot;
    LLFrameTimer mSinceRide;
    // the lee map's bake: valid for the map as drawn, and the wind it was baked for
    bool mLeeValid = false;
    bool mLeeSnow = false;
    LLVector2 mLeeDir;
    F32 mLeeSlope = 0.f;
    LLFrameTimer mSinceLee;
    // FSWeatherShelterDebug: what the schedules did since the last stats line
    U32 mStatFull[2] = {};
    U32 mStatScroll[2] = {};
    U32 mStatBand[2] = {};
    U64 mStatTexels[2] = {};
    LLFrameTimer mSinceStats;
};

#endif // FS_SHELTER_H
