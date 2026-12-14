/**
 * @file fsweathermath.h
 * @brief Weather: wind, rain fall speed and shelter math (no viewer dependencies)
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

#ifndef FS_WEATHERMATH_H
#define FS_WEATHERMATH_H

#include "stdtypes.h"
#include "v2math.h"
#include "v3math.h"
#include "v3dmath.h"
#include "lluuid.h"

#include <deque>
#include <map>
#include <string>
#include <set>
#include <utility>
#include <vector>

// Region space: +x east, +y north, +z up.
namespace fsweather
{
    // Slow and fast sines mixed so the wind swells and drops without a visible pattern; 0..1.
    F32 gustiness(F64 t);

    // Compass degrees say where the wind comes FROM; the particles need where it goes TO.
    LLVector2 windDirFromCompass(F32 from_deg);

    struct WindParams { F32 lull; F32 gust; bool follow_region; };

    struct WindState
    {
        F32 heading_rad = 0;
        LLVector2 drift;
        F64 time = 0;
        LLVector2 velocity;
    };

    // The precipitation box is 44 m; drift is wrapped by a multiple of it so F32 keeps its precision and nothing jumps.
    constexpr F32 DRIFT_PERIOD_M = 4400.f;
    LLVector2 wrapDrift(const LLVector2& drift, F32 period_m);

    // Steps the wind; drift is integrated so changing speed never makes the particles jump.
    void advanceWind(WindState& s, const WindParams& p, F32 dt, F32 target_heading_rad);

    // Terminal speed of a raindrop (m/s) from its diameter.
    F32 rainFallSpeed(F32 diameter_mm);

    // The shelter map only re-centres after the camera moves a metre, and stays on the texel grid so it never shimmers.
    LLVector2 shelterCentre(const LLVector2& prev, const LLVector2& camera, F32 texel_m, F32 follow_m = 1.f);

    // The roof map is redrawn only when the camera moved move_m (any axis), it is max_age_s old, or its inputs changed.
    bool shelterNeedsRedraw(bool valid, const LLVector3& drawn_at, const LLVector3& camera, F32 seconds_since_draw, bool changed,
                            F32 move_m = 4.f, F32 max_age_s = 1.f);
    // A ridden linkset (an avatar seated on it) moves above this speed (m/s): a low one leaves the shelter map
    // (lldrawable.cpp), and the map is redrawn every frame while the agent rides one (fsshelter.cpp).
    constexpr F32 SHELTER_RIDDEN_MOVING_MPS = 0.05f;

    // Faint, fullbright and glowing surfaces do not keep rain off.
    constexpr F32 SHELTER_MIN_ALPHA = 0.3f; // the shelter pass's shaders test the faint part (fs_shelter_min_alpha)
    // fs_shelter_min_alpha for alpha masked surfaces: above 0 turns the stipple off, too small to change their cutoff
    constexpr F32 SHELTER_NO_STIPPLE = 1e-4f;
    bool shelterCountsBlended(F32 alpha, bool fullbright, F32 glow);

    // Topmost-surface height per texel, as the overhead depth map holds it.
    struct HeightGrid
    {
        LLVector2 origin;
        F32 texel = 1.f;
        S32 size = 0;
        std::vector<F32> top; // -1e9f where nothing is there
        F32 heightAt(const LLVector2& xy) const;
    };

    // CPU twin of the GLSL fs_sheltered_slanted: walks back up the slanted fall path looking for something in the way.
    bool shelteredSlanted(const HeightGrid& g, const LLVector3& pos, const LLVector2& wind_dir, F32 slope, bool snow);

    // Horizontal travel per metre of fall; 0 means straight down.
    F32 windSlope(F32 wind_speed, bool snow);

    // How soaked the ground is (wet) and how much water stands on it (puddle), both 0..1.
    struct GroundState { F32 wet = 0.f; F32 puddle = 0.f; };

    // Rain fills the levels toward its amount (puddles slower), dry weather empties them (slower still).
    void advanceGround(GroundState& g, F32 dt, bool raining, F32 amount);

    // Noise value above which a texel holds a puddle; a higher level lowers it (0.78 down to 0.53).
    F32 puddleThreshold(F32 puddle_level);
    // Weather: lying snow. The general level builds while it snows and melts after (faster in rain).
    void advanceSnow(F32& level, F32 dt, bool snowing, bool raining, F32 amount);
    // "Fill snow now" (FSWeatherFillSnow, testing): the general level at once full; the memory's cells start over from it.
    void fillSnow(F32& level);
    // Twins of the snow detail's hex lattice (softenLightF.glsl FS_SNOW_HEX_*, fsHexTileF.glsl fsHexFetch): the
    // skewed lattice coordinate of w (agent xy + fs_rain_offset, metres), and a cell id wrapped into one 768 m period
    LLVector2 snowHexSkewed(const LLVector2& w);
    LLVector2 snowHexId(const LLVector2& vtx);

    // Share of the general level a cell keeps: 1 in the open, falling to 0 a metre under cover (lee = roof top - surface).
    F32 snowShare(F32 lee);
    // A new cell's depth (one entering the memory's square, after a clear, or whose surface moved): the plain general
    // level, as soften shows beyond the square, so a camera move never uncovers a lee at once.
    F32 snowNewCell(F32 general);
    // A cell's surface moved (a prim came or went); its snow starts over as a new cell.
    bool snowSurfaceChanged(F32 stored, F32 now);
    // One step of a cell's depth: while it snows, up toward its share at the rate and down toward it at a quarter of the
    // rate (a lee thins over time); melts like the general level otherwise.
    F32 snowCellStep(F32 depth, F32 share, F32 dt, F32 amount, bool snowing, bool raining);

    // CPU twin of the GLSL fs_reached_height (fsShelterF.glsl): the highest surface - d/slope over the upwind march, never below the cell's
    // own surface; -1e9 (no surface) when the cell has none.
    F32 reachedHeight(const HeightGrid& g, const LLVector2& xy, const LLVector2& wind_dir, F32 slope, bool snow);

    // Weather: snow trails. Prints are region-local metres.
    struct SnowPrint { F32 x, y; F32 heading; F32 half_len; F32 width_ratio; F32 underside; F32 allowance; F32 fallen_at; };
    constexpr F32 PRINT_ALLOW_FOOT = 0.1f;
    constexpr F32 PRINT_ALLOW_BODY = 0.15f;
    constexpr F32 PRINT_ALLOW_OBJECT = 0.3f;
    // A foot print's underside: the avatar's physical ground (its root less the pelvis-to-foot height) when the foot
    // volume's low point stands on or up to 0.35 m above it, so a skeleton whose feet float over the floor (a mesh body,
    // an animation, a shape) prints where the avatar stands; the volume's own low point otherwise (a foot below the
    // ground estimate, or one carried higher)
    F32 footPrintUnderside(F32 foot_low, F32 ground);
    // The height at x, y (region metres) of the plane the server reports an avatar standing on (LLVOAvatar::mFootPlane,
    // normal xyz and distance w, region coordinates: n . p = w). False with no plane (all zero: in the air, or never
    // sent) or one too steep to stand on (n.z under 0.3): the caller falls back to its own estimate.
    bool footPlaneHeight(const F32 plane[4], F32 x, F32 y, F32& z);

    // Foliage is porous (FSShelterMap, fsShelterCombineF.glsl, fsShelterF.glsl). Twins of the shaders' rules:
    // the tent's weight at an offset of -6..6 map texels (every second one), separable along x then y
    F32 foliageTentWeight(S32 offset);
    // the share of rain and snow a place under foliage cover 0..1 gets (fs_foliage_through)
    F32 foliageThrough(F32 cover);
    // how much of a surface is on top (fs_rain_on_top): the solid band's share thinned by the foliage over it, the
    // foliage's own top band in full
    F32 foliageOnTop(F32 solid_on_top, F32 cover, F32 leaves_on_top);
    // Whether a print's underside reaches a roof map texel's top: no higher than the top plus its allowance, no lower
    // than 0.3 m under it (a roof above someone walking under it stays clean). The trail map passes a print where any of
    // the four texels a bilinear read would take reaches (fsSnowTrailF.glsl), so a floor's or kerb's edge on 16 cm
    // texels does not lose the prints beside it.
    bool printReaches(F32 underside, F32 allowance, F32 texel_top);

    enum PrintEvent { NONE, PRESS };
    // Watches one foot: a press when it sets down, and one per 0.04 m it is dragged while down. Silent
    // until its history covers the 0.5 s window after a start or reset (it cannot tell down from up before);
    // a foot that is down when that window ends presses once, so the spot an avatar stands on prints.
    class FootTracker
    {
    public:
        PrintEvent advance(const LLVector3& foot, F32 now);
        void reset();
        bool down() const { return mDown; } // as of the last advance
    private:
        std::deque<std::pair<F32, F32>> mHistory; // (time, z)
        LLVector3 mLast;
        LLVector3 mAnchor; // where the last press happened
        F32 mStart = 0.f; // time of the first sample since the last reset
        bool mHasLast = false;
        bool mDown = false;
        bool mPressed = false; // pressed since the last reset
    };

    // Alternating +1/-1 for every 0.7 m of horizontal travel of the avatar root.
    class StrideTracker
    {
    public:
        int advance(const LLVector3& root, F32 now);
    private:
        LLVector3 mLast;
        F32 mTravel = 0.f;
        int mSide = 1;
        bool mHasLast = false;
    };

    bool bodyPartPresses(F32 underside, F32 lowest_volume_underside);
    // The lower legs press only at ground level (a kneeling knee); a standing shin is ~0.11 m up
    constexpr F32 LOWER_LEG_REACH = 0.05f;
    bool lowerLegPresses(F32 underside, F32 lowest_volume_underside);
    bool objectPresses(F32 speed, bool physical, bool ridden, F32 half_size_max);

    // A print fades as snow falls on it: 1 fresh, gone below 0.03 (about 842 of further fall).
    F32 printStrength(F32 fallen_now, F32 fallen_at);
    bool printGone(F32 strength);

    class PrintStore
    {
    public:
        static constexpr size_t MAX_PER_REGION = 16384;
        void add(U64 region, const SnowPrint& p);
        void keepRegions(const std::set<U64>& keep);
        void clear();
        const std::deque<SnowPrint>* region(U64 r) const;
        void dropBuried(U64 region, F32 fallen_now);
    private:
        std::map<U64, std::deque<SnowPrint>> mRegions;
    };

    F32 snowThickness(F32 level);
    F32 printDepth(F32 pressed, F32 thickness);

    // Deep snow (mirrored by GLSL twins): a grid of real depth around the avatar, fine at the centre
    struct DeepSnowGrid { S32 n; F32 reach; };
    DeepSnowGrid deepSnowGrid(U32 quality, F32 range); // N from quality, reach the range clamped to 5-35 m
    F32 deepSnowFineCell(const DeepSnowGrid& g);
    LLVector3d deepSnowCentre(const LLVector3d& avatar_global, const DeepSnowGrid& g);
    // The grid's nodes along one axis on world-fixed lattices, so walking does not resample the ground under them: node m
    // (-N/2..N/2, from the centre; on past the ends at the last spacing) at this many fine cells from the centre. Rings of
    // spacing 1, 2, 4, 8 and 16 fine cells, 11, 8, 6, 4 and 3 32nds of N/2 nodes each, about the reach in all; ring k's
    // nodes lie on the global multiples of its spacing (phase: the centre's global fine cell index mod 16), each ring
    // starting at the first after the ring inside it ends. Moving the centre one fine cell moves the nodes of ring k
    // over the same world points, by one node every 2^k cells, instead of sliding every node over the ground. Mirrored
    // by fs_deep_axis (fsDeepSnowUtilF.glsl).
    F32 deepSnowAxis(S32 m, S32 phase, S32 half);
    // The cells' size about an offset p (fine cells) along an axis: continuous, at least the spacing of the node there
    // and at most twice it (mirrored by fs_deep_spacing, fsDeepSnowUtilF.glsl)
    F32 deepSnowSpacing(F32 p, S32 half);
    // The centre's phase along one axis: its global fine cell index (centre / fine cell, whole) mod 16
    S32 deepSnowPhase(F64 centre_global, const DeepSnowGrid& g);
    F32 deepSnowThickness(F32 level);
    F32 deepSnowHeight(F32 level, F32 pressed, F32 edge, F32 rim, F32 facing);
    // 1 inside, 0 before the grid's edge; u, v: the offset from the grid centre in reaches (metric, so the fade stays
    // put on the ground while the rings' spacing changes under it)
    F32 deepSnowRim(F32 u, F32 v);
    F32 deepSnowMapFade(F32 dist_to_map_edge);
    F32 deepSnowFade(F32 u, F32 v, F32 dist_to_map_edge);
    bool deepSnowJump(F32 dz, F32 slope_dz);
    // The edge field's mask: whether a roof map texel ends the layer: no surface, under water (below water_z + 0.05, as
    // deepSnowValid), cover not whole (eff_level: level x foliage x facing, as deepSnowCovers), or the upper side of a
    // jump to a neighbouring texel (a block's top edge, a kerb's top; the ground at a wall's foot is the lower side and
    // keeps its snow up to the wall)
    bool deepSnowEdgeEnd(F32 surface, F32 water_z, F32 eff_level, bool upper_of_jump);
    // Twin of fsDeepSnowNodeF.glsl's fs_deep_end_texel, the mask at texel (x, y) of a size x size roof map (top, row
    // major; outside it no surface) with level (level x foliage, the same layout) and water_z: deepSnowEdgeEnd of the
    // texel (its facing from the slopes one texel either side, the side with the smaller change so a kerb does not tilt
    // it), the upper side of a jump (a pair that jumps against the slopes on both its sides: a block's or kerb's top
    // edge), or above a neighbour lower by more than 5 cm and itself too steep (by its steeper side) or too low: a
    // crease's top, so the bank reaches about 0 before the crease, not on it
    bool deepSnowEndTexel(const std::vector<F32>& top, const std::vector<F32>& level, S32 size, S32 x, S32 y, F32 texel,
                          F32 water_z);
    // The edge field at texel (x, y) of a size x size end mask (row major, deepSnowEdgeEnd; outside it the nearest texel's):
    // the signed distance (m, texel: the roof map's texel) to where the layer must end, + where it may lie. The mask
    // blurred by a Gaussian of one texel (9 x 9 taps), its share inverted through the Gaussian's own profile: exact for a
    // straight end at any angle out to about 3.3 texels, and its 0 contour a smooth curve, not the texels' staircase.
    // World-fixed, as the roof map's texels are.
    F32 deepSnowEdgeField(const std::vector<U8>& end, S32 size, S32 x, S32 y, F32 texel);
    // The width (m) of the bank where the layer ends, the edge field's distance over which it rises to its full height
    constexpr F32 DEEP_SNOW_BANK = 0.45f;
    // The height's scale at an edge field distance: smoothstep(0, DEEP_SNOW_BANK, dist). Depends on the world point
    // only, not on the grid's lattice, so a ring's spacing changing under the bank does not move it.
    F32 deepSnowBank(F32 dist);
    // The height's scale before a lee: the distance (m) to where the effective level falls to 0.65, level over its
    // gradient (per m), 0 there and 1 from width m (deepSnowLeeWidth).
    // Continuous, so the bank follows the level field. lee_level is the blurred effective level, eff_level the node's own.
    // Capped by the blur's extra lowering of the thickness's band, smoothstep(0.65, 0.9, lee_level) over the same of
    // eff_level, at most 1 (the thickness applies the band itself): on a crest of the field (a narrow tongue of whole
    // cover between two lees) the gradient is about 0 and only the blurred level shows the lee
    F32 deepSnowLeeEdge(F32 lee_level, F32 grad_len, F32 width, F32 eff_level);
    bool deepSnowValid(F32 surface, F32 water_z, F32 level, bool in_maps);
    // A node's r in the node target: its height (>= 0) where the cover is whole, DEEP_SNOW_LOW where only the level is too
    // low (drawn at the lift, the layer's end cut per pixel by deepSnowCovers), DEEP_SNOW_HARD where nothing may lie
    // (no surface, water, outside the maps), DEEP_SNOW_ROUGH on a ragged surface (a canopy, a chair's seat: deepSnowRough)
    constexpr F32 DEEP_SNOW_HARD = -1.f;
    constexpr F32 DEEP_SNOW_LOW = -2.f;
    constexpr F32 DEEP_SNOW_ROUGH = -3.f;
    bool deepSnowHardInvalid(F32 r);
    bool deepSnowRoughNode(F32 r);
    // A rough corner drops its triangle unless lowered (deepSnowLowered: it stands across a jump above the triangle's
    // lowest corner that is not rough), so the layer goes on at the floor under a seat or a canopy's edge
    bool deepSnowRoughDrops(F32 r, bool lowered);
    // Drawn when no corner is hard invalid and at least one corner is valid (r >= 0)
    bool deepSnowTriangle(F32 r0, F32 r1, F32 r2);
    // What the slope may change the surface across a cell of ex by ey m: the steepest of the corners' slopes (sx, sy:
    // dz/dx, dz/dy), valid corners only (r >= 0), so a low node's steep slope never lets a triangle hang as a curtain
    F32 deepSnowSlopeAllow(const F32 r[3], const F32 sx[3], const F32 sy[3], F32 ex, F32 ey);
    // Whether a drawn triangle's corner of surface s stands across a jump above its lowest corner's surface s_min: it
    // then goes down to that corner (its surface and height), so the layer goes on under an overhang or to a kerb's foot
    bool deepSnowLowered(F32 s, F32 s_min, F32 slope_allow);
    // Whether a roof map texel's top h stands above the layer's top: higher by more than the flat cover's band above a
    // surface (0.05 m, widened on a slope by slope x texel x 1.5, at most 0.15 m, as the flat cover's on_top). The
    // layer's fragments end where the four nearest texels, weighted bilinearly, do past one half.
    bool deepSnowStands(F32 h, F32 top, F32 slope, F32 texel);
    // Per pixel: whether the layer covers a point of effective level eff_level (level x facing), so it ends on the
    // level field's own 0.65 isoline, not on the grid
    bool deepSnowCovers(F32 eff_level);
    // Rough surface (a tree canopy): the probe directions in which the roof map jumps within 0.30 m, a bit each
    // (1 +x, 2 -x, 4 +y, 8 -y). True (the node is invalid) from 3 directions, or 2 opposite ones (a strip too narrow to
    // hold the layer); a kerb or hedge top's edge jumps in one, a corner of a roof or step in two neighbouring ones.
    bool deepSnowRough(S32 jumping_mask);
    // The level deep snow goes by: the flat cover's own depth, level x facing (its slope band), so the layer is valid
    // and whole only where the flat cover is
    F32 deepSnowEffectiveLevel(F32 level, F32 facing);
    // The rough rule's probe 0..2 distance: 0.06, 0.15, 0.30 m whatever the cell (deepSnowRough), so a roof or block top
    // of a metre or two keeps its layer far from the avatar, where the cells are coarse
    F32 deepSnowRoughProbe(S32 probe);
    // The width (m) of the bank before a lee (deepSnowLeeEdge): at least the edge field's bank and two snow memory cells,
    // so the bank does not show the memory's cells. Not the grid's cells: the bank stays where it is on the ground while
    // the rings' spacing changes under it.
    F32 deepSnowLeeWidth(F32 mem_cell);
    // Whether a node (r) brings its eight neighbours down to the lift: hard invalid (a hole) or rough, ends the edge field
    // does not see (outside the maps, a canopy). A slope's or a lee's end is the edge field's: its bank is already 0 there.
    bool deepSnowLiftsNeighbour(F32 r);
    // The height the grid draws a node at (r: the node's value): the 8 mm lift for a low node, or where any of its eight
    // neighbours lifts it (deepSnowLiftsNeighbour: a corner of a dropped triangle, so a hole ends at the flat cover, not
    // in a cliff), its own height otherwise
    F32 deepSnowGridHeight(F32 r, bool lifted);

    // Snow lying on an avatar (0..1), one step of dt s (a dt over 1 counts as 1, a negative one as 0, NaN leaves it): it
    // builds while snowing and not covered at (0.2 + snowing) / 180 per s; else it melts: -1/60 in rain, -1/120 under
    // cover, -1/600 in dry open air. snowing and raining are 0..1 (0 when that weather is not falling).
    F32 avatarSnowStep(F32 snow, F32 dt, F32 snowing, F32 raining, bool covered);
    // Wetness of an avatar (0..1): snow_melted (>= 0, the snow lost this step) adds first; then in rain and not covered it
    // grows (0.2 + raining) / 75 per s; else it dries (-1/300 under cover, -1/180 in the open), also in rain under
    // cover; a step that melted snow does not dry
    F32 avatarWetStep(F32 wet, F32 dt, F32 raining, F32 snow_melted, bool covered);

    // Avatars drawn with snow and wetness hold a slot 1..AVATAR_SLOTS (0: none). key: the avatar, dist: from the camera
    constexpr S32 AVATAR_SLOTS = 32;
    struct SlotCandidate { U64 key; F32 dist; S32 slot; };
    // Keeps every candidate's slot, gives the free ones to the nearest unslotted, then moves a slot from the farthest
    // slotted to an unslotted one only when that is at least margin nearer, so slots don't flip in a crowd. Candidates
    // missing from c (gone) free their slots; a slot out of range or held twice is dropped.
    void assignSlots(std::vector<SlotCandidate>& c, F32 margin);
    // Thunderstorm. rain: the amount on the scale before the maximum was tripled, clamp(3 x amount, 0, 1); 0 in snow
    F32 stormRain(F32 amount, bool snow);
    // Rain with thunder on is 20 % heavier (amount x 1.2, at most max); snow and thunder off are left alone
    F32 stormBoost(F32 amount, bool thunder_on, bool snow, F32 max);
    // Mean seconds between strikes: 70 x (10/70)^t x 4^(1 - 2f), t = (rain - 0.4) / 0.6 clamped, f the Strikes slider 0..1
    F32 thunderMeanInterval(F32 rain, F32 strikes);

    // xorshift64, so a seeded strike or bolt is the same every run
    struct ThunderRng
    {
        U64 s;
        explicit ThunderRng(U64 seed = 1) : s(seed | 1) {}
        F32 next();       // [0, 1)
        F32 signedNext(); // [-1, 1)
    };
    // Seconds until the next strike: exponential with mean thunderMeanInterval, clamped 2..480; the first of a storm
    // just begun (storm_begun) 3..8
    F32 thunderNextWait(ThunderRng& rng, F32 rain, F32 strikes, bool storm_begun);

    struct Stroke { F32 at; F32 amp; }; // s after the strike began; brightness
    struct Strike
    {
        F32 leader = 0;   // s of the stepped leader before the first stroke
        std::vector<Stroke> strokes;
        F32 distance = 0; // m
        LLVector2 dir;    // unit, toward the strike
        bool bolt = false;
        bool close = false; // now and then (1 in 15) a loud strike 80-250 m away
    };
    // distance < 0: random, 300 m to 6 km (log-uniform), or 1 in 15 close at 80-250 m
    Strike makeStrike(ThunderRng& rng, F32 distance);
    // The flash now (t: s since the strike began): the sum over strokes begun; 0 once the strike is forgotten (1.5 s)
    F32 flashAt(const Strike& s, F32 t);
    // The bolt's brightness relative to its first stroke; forks light with the first stroke only
    F32 boltLight(const Strike& s, F32 t, bool fork);

    F32 thunderDelay(F32 d); // s the clap comes after the flash
    F32 thunderGain(F32 d); // ordinary claps; a close strike's clap is 1.0 (Strike::close)
    enum ThunderClip { CLIP_CRACK1, CLIP_CRACK2, CLIP_DOUBLE, CLIP_ROLL, CLIP_FAR };
    ThunderClip thunderClip(F32 d, F32 r, bool close = false); // r: 0..1 random; close: always a crack

    // One segment of a bolt, in the strike's frame: x across the view, y away, z up from the strike's ground
    struct BoltSegment { LLVector3 a, b; F32 weight; bool fork; };
    // 64 joined segments of the main channel (weight 1) from the cloud base to the ground, then 2-5 thinner forks
    std::vector<BoltSegment> makeBolt(ThunderRng& rng);

    // Loop gains of the rain sound; the light and roof loops are recorded 6.2 dB louder than the heavy one, so they play at 0.49
    struct RainMix { F32 light, heavy, roof; };
    RainMix rainMix(F32 rain, F32 openness, F32 roof_cover, F32 roof_dist, F32 height_above, F32 underwater_depth);

    // Footsteps. rainHash, rainNoise and groundPattern mirror fs_rain_hash / fs_rain_noise and the puddle pattern in the
    // shaders (app_settings/shaders/class1/environment/fsRainNoiseF.glsl, class3/deferred/softenLightF.glsl); keep them in step
    F32 rainHash(F32 x, F32 y);
    F32 rainNoise(F32 x, F32 y, F32 period);
    // g: agent xy plus the region's fs_rain_offset
    F32 groundPattern(F32 gx, F32 gy);
    F32 puddleAt(F32 pattern, F32 puddle_level);
    F32 snowCoverAt(F32 pattern, F32 snow_level); // thin-snow cover with the detail term at its mean

    enum StepSurface { STEP_NORMAL, STEP_SNOW, STEP_PUDDLE, STEP_WET };
    struct StepInputs
    {
        bool weather_on = false, lying_snow = false, puddles_on = false;
        F32 snow_level = 0.f, wet_level = 0.f, puddle_level = 0.f, pattern = 0.f, normal_z = 1.f;
        bool outdoors = false;
        bool below_water = false; // ground under the water line + 0.05 m: the shaders draw no snow, puddle or wet there
    };
    // Outdoors and above water only; snow (level >= 0.15, normal z > 0.7, cover > 0.5), puddle (value > 0.5,
    // normal z >= 0.98, the shader's 0.985 less a margin), wet (> 0.3)
    StepSurface chooseStep(const StepInputs& in);

    // A take at random, never the one before (count >= 2)
    struct TakePicker
    {
        U32 last = ~0u;
        U32 pick(U32 count, F32 r);
    };

    F32 hushGain(F32 snow, F32 openness); // 0.25 x snow x (0.35 + 0.65 openness)

    // A foot landing, relative to the foot's own lowest elevation over the last 0.75-1.5 s (two 0.75 s buckets), so
    // heels, a hover height or an AO that keeps the ankle off the ground still step. A landing is the elevation falling
    // to baseline + 0.05 m after being above baseline + 0.08 m. A baseline at or below 0 is the old rule (step at
    // <= 0.05 m after being above it). A gap over 1.5 s (no footstep animation) starts afresh, raised = false.
    struct FootfallDetector
    {
        F32 min_now = 0.f;
        F32 min_before = 0.f;
        F64 bucket_start = -1.0;
        bool raised = false;
        bool update(F32 elev, F64 now); // true on a landing
        F32 baseline() const;
    };

    // Puddle trails: the ripple grid around the camera, the dip a foot makes, and when the maps are kept.
    constexpr S32 PUDDLE_GRID_CELLS = 512;
    constexpr F32 PUDDLE_CELL_M = 0.05f;
    struct GridShift { S32 x, y; bool restart; };
    GridShift gridShift(S64 old_x, S64 old_y, S64 new_x, S64 new_y, S32 cells); // restart when |shift| >= cells
    S64 gridCorner(F64 camera_global, F64 cell, S32 cells); // floor(camera / cell) - cells / 2
    F32 puddleDip(F32 foot_length, F32 speed); // metres, negative
    enum FootSource { FOOT_NONE, FOOT_DIP, FOOT_DRAG };
    FootSource footSourceKind(PrintEvent press, F32 moved_while_down);
    bool keepMaps(bool feature_on, F32 now, F32 last_source); // true up to 6 s after the last source
    // <FS:Trish> Weather: script control rules
    // Hover text "weather: rain|snow|off [amount 0-100] [wind lull gust] [from deg] [thunder 1-3]", first line only.
    struct ScriptWeather
    {
        enum Kind { OFF, RAIN, SNOW };
        Kind kind = OFF;
        F32 amount = 0.5f;          // 0..1
        bool has_wind = false;
        F32 wind_min = 0.f, wind_max = 0.f; // 0..1, max >= min
        bool has_from = false;
        F32 from = 0.f;             // compass degrees, [0, 360)
        U32 thunder = 0;            // 0..3, only kept for RAIN (0 otherwise)
        bool operator==(const ScriptWeather&) const = default;
    };
    enum class CommandParse { NotController, Invalid, Valid };
    CommandParse parseWeatherCommand(const std::string& text, ScriptWeather& out); // out written only when Valid
    F32 thunderStrikes(U32 thunder); // 1->0, 2->0.5, 3->1 (0 unused)
    // </FS:Trish>
    // <FS:Trish> Weather: script controllers
    // 2 parcel owner, 1 region owner or trusted, 0 untrusted. Null owner is untrusted. Parcel owner == region owner
    // gives 2. trusted: the owner's username is on the user's list (resolved by the caller).
    int controllerRank(const LLUUID& owner, const LLUUID& parcel_owner, const LLUUID& region_owner, bool trusted);
    // "Name Resident"/"name.resident" -> "name"; "First Last" -> "first.last"; lowercase, trimmed.
    std::string normalizeUsername(const std::string& name);
    // Split on commas; within a part, two words form one legacy name, a single word or dotted name stands alone.
    std::set<std::string> parseTrustedNames(const std::string& list);
    struct ControllerCandidate { LLUUID id; int rank; F32 distance; };
    // Highest rank wins; within a rank the nearest. The current one stays unless another of the same rank is more than
    // 2 m nearer or one of a higher rank exists. Rank 0 never chosen. Null when none.
    LLUUID chooseController(const std::vector<ControllerCandidate>& c, const LLUUID& current);
    struct ScriptHold { bool holding = false; F32 lost_for = 0.f; F32 since_apply = 1e9f; };
    // found: a valid controller this step. holding turns on at once, off after 10 s lost. Returns holding.
    bool advanceScriptHold(ScriptHold& s, F32 dt, bool found);
    // True when a new state may be applied (0.5 s since the last); the caller resets since_apply to 0 on apply.
    bool scriptApplyDue(const ScriptHold& s);
    struct WeatherGates { bool loaded; bool showing; };
    // loaded = user_on || keep_ready || sim_hold; showing = sim_hold ? !sim_off : user_on.
    WeatherGates weatherGates(bool user_on, bool keep_ready, bool sim_hold, bool sim_off);
    // </FS:Trish>
}

#endif // FS_WEATHERMATH_H
