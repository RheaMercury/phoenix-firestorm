/**
 * @file fsweathermath.cpp
 * @brief Weather: wind, rain fall speed and shelter math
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

#include "llviewerprecompiledheaders.h"

#include "fsweathermath.h"

#include <algorithm>
#include <cmath>
#include <cctype>
#include <cstdlib>

namespace fsweather
{
    namespace
    {
        const F32 NO_SURFACE = -1e9f;
        const F32 TWO_PI = 6.2831853f;

        F32 wrapPi(F32 a)
        {
            a = std::fmod(a + 3.1415927f, TWO_PI);
            if (a < 0.f) a += TWO_PI;
            return a - 3.1415927f;
        }
    }

    F32 gustiness(F64 t)
    {
        // Periods in seconds, deliberately not multiples of each other.
        static const F64 period[] = {60.0, 27.0, 13.0, 7.3, 4.1};
        static const F64 weight[] = {1.0, 0.8, 0.6, 0.4, 0.3};
        F64 sum = 0., total = 0.;
        for (int i = 0; i < 5; ++i)
        {
            sum += weight[i] * std::sin(TWO_PI * t / period[i] + i * 1.7);
            total += weight[i];
        }
        const F64 n = 0.5 + 0.5 * sum / total;
        return (F32)std::pow(std::min(1.0, std::max(0.0, n)), 1.4);
    }

    LLVector2 windDirFromCompass(F32 from_deg)
    {
        const F32 r = from_deg * DEG_TO_RAD;
        return LLVector2(-std::sin(r), -std::cos(r));
    }

    LLVector2 wrapDrift(const LLVector2& drift, F32 period_m)
    {
        return LLVector2(std::fmod(drift.mV[VX], period_m), std::fmod(drift.mV[VY], period_m));
    }

    void advanceWind(WindState& s, const WindParams& p, F32 dt, F32 target_heading_rad)
    {
        dt = std::min(1.f, std::max(0.f, dt));
        s.time += dt;
        const F32 g = gustiness(s.time);
        const F32 level = p.lull + (p.gust - p.lull) * g;
        const F32 speed = 18.f * std::pow(std::max(0.f, level), 1.5f);

        const F32 tau = p.follow_region ? 20.f : 3.f;
        s.heading_rad = wrapPi(s.heading_rad + wrapPi(target_heading_rad - s.heading_rad) * (1.f - std::exp(-dt / tau)));
        const F32 swing = 0.18f * g * std::sin((F32)(s.time * 0.9));
        const F32 h = s.heading_rad + swing;
        s.velocity = LLVector2(std::cos(h), std::sin(h)) * speed;
        s.drift = wrapDrift(s.drift + s.velocity * dt, DRIFT_PERIOD_M);
    }

    F32 rainFallSpeed(F32 diameter_mm)
    {
        return std::max(0.f, 9.65f - 10.3f * std::exp(-0.6f * diameter_mm));
    }

    LLVector2 shelterCentre(const LLVector2& prev, const LLVector2& camera, F32 texel_m, F32 follow_m)
    {
        if (std::fabs(camera.mV[VX] - prev.mV[VX]) < follow_m && std::fabs(camera.mV[VY] - prev.mV[VY]) < follow_m)
        {
            return prev;
        }
        return LLVector2(std::floor(camera.mV[VX] / texel_m + 0.5f) * texel_m,
                         std::floor(camera.mV[VY] / texel_m + 0.5f) * texel_m);
    }

    bool shelterNeedsRedraw(bool valid, const LLVector3& drawn_at, const LLVector3& camera, F32 seconds_since_draw, bool changed,
                            F32 move_m, F32 max_age_s)
    {
        const F32 dx = camera.mV[VX] - drawn_at.mV[VX];
        const F32 dy = camera.mV[VY] - drawn_at.mV[VY];
        return !valid || changed || seconds_since_draw >= max_age_s
            || dx * dx + dy * dy >= move_m * move_m
            || std::fabs(camera.mV[VZ] - drawn_at.mV[VZ]) >= move_m;
    }

    bool shelterCountsBlended(F32 alpha, bool fullbright, F32 glow)
    {
        return alpha >= SHELTER_MIN_ALPHA && !fullbright && glow <= 0.f;
    }

    F32 HeightGrid::heightAt(const LLVector2& xy) const
    {
        const S32 ix = (S32)std::floor((xy.mV[VX] - origin.mV[VX]) / texel);
        const S32 iy = (S32)std::floor((xy.mV[VY] - origin.mV[VY]) / texel);
        if (ix < 0 || iy < 0 || ix >= size || iy >= size) return NO_SURFACE;
        return top[(size_t)iy * size + ix];
    }

    F32 windSlope(F32 wind_speed, bool snow)
    {
        const F32 s = wind_speed / (snow ? 1.f : 6.5f);
        return std::min(s, snow ? 5.5f : 2.75f);
    }

    // Shared with fs_sheltered_slanted (app_settings/shaders/class3/deferred/fsShelterF.glsl), which
    // mirrors this function line for line. Keep both in step:
    //   no surface        -1e9
    //   bias              0.05 m (a surface counts when higher than the point or path + bias)
    //   slope cap         rain 2.75, snow 5.5 (horizontal metres per metre of fall)
    //   covered           a surface above the point (bias included): sheltered, whatever the wind. The map
    //                     holds only the topmost surface, so a doorway and a wall under the eave look the same;
    //                     treating the roof's upwind edge as open let rain and snow into closed rooms.
    //   calm              slope < 1e-4: only the column above the point counts
    //   reach upwind      rain 8 m, snow 12 m, the last sample clamped to the reach
    //   step              max(texel, 0.05 m), one map texel (80 m / 512 = 0.156 m)
    //   first sample      one step upwind
    //   path height       z + min(d / slope, 12 m)
    //   heights           nearest texel, floor((xy - map origin) / texel), nothing outside the map
    bool shelteredSlanted(const HeightGrid& g, const LLVector3& pos, const LLVector2& wind_dir, F32 slope, bool snow)
    {
        // Horizontal reach upwind: rain 8 m, snow 12 m. The path climbs 1/slope metres per metre upwind, capped at 12 m up.
        const F32 reach = snow ? 12.f : 8.f;
        const F32 bias = 0.05f;
        const F32 z0 = pos.mV[VZ];
        const LLVector2 xy(pos.mV[VX], pos.mV[VY]);
        slope = std::min(std::max(slope, 0.f), snow ? 5.5f : 2.75f);

        if (g.heightAt(xy) > z0 + bias) return true; // covered: a wall under the eave looks like a doorway in the map
        if (slope < 1e-4f) return false;             // calm and open

        // The walk is dense, so a thin wall between two samples still blocks.
        const F32 step = std::max(g.texel, 0.05f);
        for (F32 d = step; d < reach + step * 0.5f; d += step)
        {
            const F32 dd = std::min(d, reach);
            const F32 path_z = z0 + std::min(dd / slope, 12.f);
            if (g.heightAt(xy - wind_dir * dd) > path_z + bias) return true;
        }
        return false;
    }

    void advanceGround(GroundState& g, F32 dt, bool raining, F32 amount)
    {
        if (!(dt > 0.f)) return; // NaN, zero or negative: leave the levels alone
        dt = std::min(dt, 1.f);
        amount = std::min(std::max(amount, 0.f), 1.f);
        const F32 wet_target = raining ? amount : 0.f;
        const F32 wet_tau = raining ? 8.f : 120.f;
        const F32 puddle_tau = raining ? 25.f / (0.5f + amount) : 150.f;
        g.wet += (wet_target - g.wet) * (1.f - std::exp(-dt / wet_tau));
        g.puddle += (wet_target - g.puddle) * (1.f - std::exp(-dt / puddle_tau));
    }

    // Mirrored by fs_puddle_threshold (app_settings/shaders/class3/deferred/softenLightF.glsl); keep both in step
    F32 puddleThreshold(F32 puddle_level)
    {
        return 0.78f - 0.25f * std::sqrt(std::min(std::max(puddle_level, 0.f), 1.f));
    }
    // Weather: lying snow
    // snowMelt, snowRate, snowShare, snowSurfaceChanged and snowCellStep are mirrored by the snow memory pass
    // (app_settings/shaders/class3/deferred/fsSnowMemoryF.glsl, fs_snow_*); keep both in step (rate amount/200
    // per s, so at full snow the cover reaches the 0.6 "full" depth in about 3 minutes; melt tau 120 s in
    // rain, 900 s dry, lee 0.05..1.0 m, surface change 0.3 m, dt capped at 1 s).
    namespace
    {
        F32 snowMelt(F32 v, F32 dt, bool raining)
        {
            return v * std::exp(-dt / (raining ? 120.f : 900.f));
        }
        F32 snowRate(F32 dt, F32 amount)
        {
            if (!(amount > 0.f)) amount = 0.f; // NaN too
            return 1.f - std::exp(-dt * std::min(amount, 1.f) / 200.f);
        }
    }

    void advanceSnow(F32& level, F32 dt, bool snowing, bool raining, F32 amount)
    {
        if (!(dt > 0.f)) return;
        dt = std::min(dt, 1.f);
        level = snowing ? level + (1.f - level) * snowRate(dt, amount) : snowMelt(level, dt, raining);
    }

    void fillSnow(F32& level)
    {
        level = 1.f;
    }

    LLVector2 snowHexSkewed(const LLVector2& w)
    {
        const F32 st_x = w.mV[VX] / 1.5f * 1.75f;
        const F32 st_y = w.mV[VY] / 1.5f * 1.7320508f;
        return LLVector2(st_x - 0.57735027f * st_y, 1.15470054f * st_y);
    }

    LLVector2 snowHexId(const LLVector2& vtx)
    {
        const F32 k = std::floor(vtx.mV[VY] / 1024.f);
        const F32 x = vtx.mV[VX] + 512.f * k;
        return LLVector2(x - 896.f * std::floor(x / 896.f), vtx.mV[VY] - 1024.f * k);
    }

    F32 snowShare(F32 lee)
    {
        if (!(lee > 0.05f)) return 1.f;
        const F32 t = std::min((lee - 0.05f) / 0.95f, 1.f);
        return 1.f - t * t * (3.f - 2.f * t);
    }

    F32 snowNewCell(F32 general)
    {
        return general;
    }

    bool snowSurfaceChanged(F32 stored, F32 now)
    {
        return std::fabs(now - stored) > 0.3f;
    }

    F32 snowCellStep(F32 depth, F32 share, F32 dt, F32 amount, bool snowing, bool raining)
    {
        if (!(dt > 0.f)) return depth;
        dt = std::min(dt, 1.f);
        if (snowing)
        {
            const F32 rate = snowRate(dt, amount);
            return depth + (share > depth ? (share - depth) * rate : (share - depth) * 0.25f * rate);
        }
        return snowMelt(depth, dt, raining);
    }

    // Same march as shelteredSlanted (reach, slope cap, step, nearest texel); keep both and the GLSL twin
    // fs_reached_height (app_settings/shaders/class3/deferred/fsShelterF.glsl, reach 12 m for snow) in step.
    F32 reachedHeight(const HeightGrid& g, const LLVector2& xy, const LLVector2& wind_dir, F32 slope, bool snow)
    {
        const F32 own = g.heightAt(xy);
        if (own < NO_SURFACE * 0.5f) return own; // no surface here: nothing lies on it
        slope = std::min(std::max(slope, 0.f), snow ? 5.5f : 2.75f);
        if (slope < 1e-4f) return own;
        const F32 reach = snow ? 12.f : 8.f;
        const F32 step = std::max(g.texel, 0.05f);
        F32 best = own;
        for (F32 d = step; d < reach + step * 0.5f; d += step)
        {
            const F32 dd = std::min(d, reach);
            const F32 h = g.heightAt(xy - wind_dir * dd);
            if (h > NO_SURFACE * 0.5f) best = std::max(best, h - std::min(dd / slope, 12.f));
        }
        return best;
    }

    // Weather: snow trails
    namespace
    {
        constexpr F32 FOOT_DOWN_TOL = 0.04f;
        constexpr F32 FOOT_WINDOW_S = 0.5f;
        constexpr F32 FOOT_DRAG_M = 0.04f;
        constexpr F32 JUMP_RESET_M = 4.f;
        constexpr F32 STRIDE_M = 0.7f;
        F32 horizDist(const LLVector3& a, const LLVector3& b)
        {
            return std::hypot(a.mV[VX] - b.mV[VX], a.mV[VY] - b.mV[VY]);
        }
    }

    void FootTracker::reset()
    {
        mHistory.clear();
        mHasLast = false;
        mDown = false;
        mPressed = false;
    }

    F32 footPrintUnderside(F32 foot_low, F32 ground)
    {
        return foot_low >= ground && foot_low - ground <= 0.35f ? ground : foot_low;
    }

    bool footPlaneHeight(const F32 plane[4], F32 x, F32 y, F32& z)
    {
        if (!(plane[2] >= 0.3f))
        {
            return false; // none (0, 0, 0, 0), a wall or worse, or NaN
        }
        z = (plane[3] - plane[0] * x - plane[1] * y) / plane[2];
        return true;
    }

    F32 foliageTentWeight(S32 offset)
    {
        return (F32)(6 + 2 - std::abs(offset));
    }

    F32 foliageThrough(F32 cover)
    {
        return 1.f - 0.8f * std::clamp(cover, 0.f, 1.f);
    }

    F32 foliageOnTop(F32 solid_on_top, F32 cover, F32 leaves_on_top)
    {
        return std::max(solid_on_top * foliageThrough(cover), leaves_on_top);
    }

    bool printReaches(F32 underside, F32 allowance, F32 texel_top)
    {
        return underside <= texel_top + allowance && underside >= texel_top - 0.3f;
    }

    PrintEvent FootTracker::advance(const LLVector3& foot, F32 now)
    {
        if (mHasLast && (foot - mLast).length() > JUMP_RESET_M)
        {
            reset(); // carried: starts over
        }
        if (mHistory.empty())
        {
            mStart = now;
        }
        mHistory.emplace_back(now, foot.mV[VZ]);
        while (mHistory.front().first < now - FOOT_WINDOW_S) mHistory.pop_front();
        F32 lowest = foot.mV[VZ];
        for (const auto& h : mHistory) lowest = std::min(lowest, h.second);
        const bool down = foot.mV[VZ] - lowest <= FOOT_DOWN_TOL;
        PrintEvent ev = NONE;
        if (down && now - mStart < FOOT_WINDOW_S)
        {
            mAnchor = foot; // warming up: a foot that is down now is not a new press later
        }
        else if (down && (!mDown || !mPressed || horizDist(foot, mAnchor) >= FOOT_DRAG_M))
        {
            ev = PRESS; // !mPressed: down when the warm-up ended, the spot it stands on
            mAnchor = foot;
            mPressed = true;
        }
        mDown = down;
        mLast = foot;
        mHasLast = true;
        return ev;
    }

    int StrideTracker::advance(const LLVector3& root, F32 now)
    {
        (void)now;
        if (!mHasLast || (root - mLast).length() > JUMP_RESET_M)
        {
            mTravel = 0.f;
            mLast = root;
            mHasLast = true;
            return 0;
        }
        mTravel += horizDist(root, mLast);
        mLast = root;
        if (mTravel < STRIDE_M) return 0;
        mTravel -= STRIDE_M;
        const int side = mSide;
        mSide = -mSide;
        return side;
    }

    bool bodyPartPresses(F32 underside, F32 lowest_volume_underside)
    {
        return underside - lowest_volume_underside <= 0.2f;
    }

    bool lowerLegPresses(F32 underside, F32 lowest_volume_underside)
    {
        return underside - lowest_volume_underside <= LOWER_LEG_REACH;
    }

    bool objectPresses(F32 speed, bool physical, bool ridden, F32 half_size_max)
    {
        return (physical || speed > 0.2f || ridden) && half_size_max < 2.f;
    }

    F32 printStrength(F32 fallen_now, F32 fallen_at)
    {
        return std::exp(-std::max(fallen_now - fallen_at, 0.f) / 240.f);
    }

    bool printGone(F32 strength)
    {
        return strength < 0.03f;
    }

    void PrintStore::add(U64 region, const SnowPrint& p)
    {
        auto& d = mRegions[region];
        d.push_back(p);
        while (d.size() > MAX_PER_REGION) d.pop_front();
    }

    void PrintStore::keepRegions(const std::set<U64>& keep)
    {
        for (auto it = mRegions.begin(); it != mRegions.end();)
            it = keep.count(it->first) ? std::next(it) : mRegions.erase(it);
    }

    void PrintStore::clear()
    {
        mRegions.clear();
    }

    const std::deque<SnowPrint>* PrintStore::region(U64 r) const
    {
        auto it = mRegions.find(r);
        return it == mRegions.end() ? nullptr : &it->second;
    }

    void PrintStore::dropBuried(U64 region, F32 fallen_now)
    {
        auto it = mRegions.find(region);
        if (it == mRegions.end()) return;
        auto& d = it->second;
        d.erase(std::remove_if(d.begin(), d.end(), [&](const SnowPrint& p) { return printGone(printStrength(fallen_now, p.fallen_at)); }), d.end());
    }

    // Mirrored by fs_snow_thickness and fs_print_depth (app_settings/shaders/class3/deferred/softenLightF.glsl); keep both in step
    F32 snowThickness(F32 level)
    {
        return level * 0.25f;
    }

    F32 printDepth(F32 pressed, F32 thickness)
    {
        return pressed * std::min(thickness, 0.15f);
    }

    // Mirrored by the deep snow GLSL twins; keep both in step
    static F32 dsSmoothstep(F32 a, F32 b, F32 x)
    {
        F32 t = std::min(std::max((x - a) / (b - a), 0.f), 1.f);
        return t * t * (3.f - 2.f * t);
    }

    constexpr F32 DEEP_SNOW_NONE = -1.0e9f; // FS_SHELTER_NONE

    DeepSnowGrid deepSnowGrid(U32 quality, F32 range)
    {
        const F32 reach = std::min(std::max(range, 5.f), 35.f); // the FSWeatherDeepSnowRange slider's span
        if (quality == 0) return { 128, reach };
        if (quality == 1) return { 192, reach };
        return { 256, reach };
    }

    F32 deepSnowFineCell(const DeepSnowGrid& g)
    {
        return g.reach * 0.25f * 2.f / (F32)g.n;
    }

    LLVector3d deepSnowCentre(const LLVector3d& avatar_global, const DeepSnowGrid& g)
    {
        const F64 cell = (F64)deepSnowFineCell(g);
        return LLVector3d(std::floor(avatar_global.mdV[VX] / cell) * cell,
                          std::floor(avatar_global.mdV[VY] / cell) * cell,
                          avatar_global.mdV[VZ]);
    }

    namespace
    {
        // node counts of rings 1..4 in 32nds of N/2 (ring 0: 11)
        constexpr S32 DS_RING_32NDS[4] = { 8, 6, 4, 3 };

        F32 dsAxisPos(S32 m, S32 ph, S32 half)
        {
            const S32 m0 = half * 11 / 32;
            if (m <= m0) return (F32)m;
            S32 e = m0;   // offset of the last node of the ring inside
            S32 idx = m0; // and its node
            for (S32 k = 1; k <= 4; ++k)
            {
                const S32 step = 1 << k;
                const S32 mk = half * DS_RING_32NDS[k - 1] / 32;
                const S32 start = e + step - (((ph + e) % step) + step) % step;
                if (m <= idx + mk || k == 4) return (F32)(start + (m - idx - 1) * step);
                e = start + (mk - 1) * step;
                idx += mk;
            }
            return (F32)m; // not reached
        }
    }

    F32 deepSnowAxis(S32 m, S32 phase, S32 half)
    {
        return m >= 0 ? dsAxisPos(m, phase, half) : -dsAxisPos(-m, (16 - phase) % 16, half);
    }

    F32 deepSnowSpacing(F32 p, S32 half)
    {
        F32 b = (F32)(half * 11 / 32);
        if (p <= b) return 1.f + p / b;
        for (S32 k = 1; k <= 4; ++k)
        {
            const F32 step = (F32)(1 << k);
            const F32 nb = b + step * (F32)(half * DS_RING_32NDS[k - 1] / 32);
            if (p <= nb || k == 4) return step * std::min(1.f + (p - b) / (nb - b), 2.f);
            b = nb;
        }
        return 32.f; // not reached
    }

    S32 deepSnowPhase(F64 centre_global, const DeepSnowGrid& g)
    {
        const F64 idx = std::floor(centre_global / (F64)deepSnowFineCell(g) + 0.5);
        const F64 ph = std::fmod(idx, 16.0);
        return (S32)(ph < 0.0 ? ph + 16.0 : ph);
    }

    F32 deepSnowThickness(F32 level)
    {
        return level * 0.25f * dsSmoothstep(0.65f, 0.9f, level);
    }

    F32 deepSnowHeight(F32 level, F32 pressed, F32 edge, F32 rim, F32 facing)
    {
        return deepSnowThickness(level) * (1.f - 0.9f * pressed) * edge * rim * facing + 0.008f;
    }

    F32 deepSnowRim(F32 u, F32 v)
    {
        return 1.f - dsSmoothstep(0.67f, 0.95f, std::max(std::fabs(u), std::fabs(v)));
    }

    F32 deepSnowMapFade(F32 dist_to_map_edge)
    {
        return dsSmoothstep(0.f, 3.f, dist_to_map_edge);
    }

    F32 deepSnowFade(F32 u, F32 v, F32 dist_to_map_edge)
    {
        return deepSnowRim(u, v) * deepSnowMapFade(dist_to_map_edge);
    }

    bool deepSnowJump(F32 dz, F32 slope_dz)
    {
        return std::fabs(dz - slope_dz) > 0.10f;
    }

    bool deepSnowEdgeEnd(F32 surface, F32 water_z, F32 eff_level, bool upper_of_jump)
    {
        return !(surface > DEEP_SNOW_NONE) || surface < water_z + 0.05f || !deepSnowCovers(eff_level) || upper_of_jump;
    }

    // Twin of fs_deep_erfinv_share: erfinv(1 - 2 share), share in (0, 1), single precision (M. Giles, 2010), from the
    // share itself so the tails keep their precision
    static F32 dsErfinvShare(F32 share)
    {
        F32 w = -std::log(4.f * share * (1.f - share));
        F32 p;
        if (w < 5.f)
        {
            w -= 2.5f;
            p = 2.81022636e-08f;
            p = 3.43273939e-07f + p * w;
            p = -3.5233877e-06f + p * w;
            p = -4.39150654e-06f + p * w;
            p = 0.00021858087f + p * w;
            p = -0.00125372503f + p * w;
            p = -0.00417768164f + p * w;
            p = 0.246640727f + p * w;
            p = 1.50140941f + p * w;
        }
        else
        {
            w = std::sqrt(w) - 3.f;
            p = -0.000200214257f;
            p = 0.000100950558f + p * w;
            p = 0.00134934322f + p * w;
            p = -0.00367342844f + p * w;
            p = 0.00573950773f + p * w;
            p = -0.0076224613f + p * w;
            p = 0.00943887047f + p * w;
            p = 1.00167406f + p * w;
            p = 2.83297682f + p * w;
        }
        return p * (1.f - 2.f * share);
    }

    // the roof map's top at texel (x, y), no surface outside it (fs_shelter_texel_height)
    static F32 dsTop(const std::vector<F32>& top, S32 size, S32 x, S32 y)
    {
        return x < 0 || y < 0 || x >= size || y >= size ? DEEP_SNOW_NONE : top[(size_t)y * size + x];
    }

    static bool dsHas(F32 h)
    {
        return h > 0.5f * DEEP_SNOW_NONE;
    }

    // twin of fs_deep_pair_jumps
    static bool dsPairJumps(F32 a0, F32 a, F32 b, F32 b1)
    {
        if (!dsHas(a) || !dsHas(b))
        {
            return true;
        }
        const F32 dz = b - a;
        if (!dsHas(a0) && !dsHas(b1))
        {
            return deepSnowJump(dz, 0.f);
        }
        return (!dsHas(a0) || deepSnowJump(dz, a - a0)) && (!dsHas(b1) || deepSnowJump(dz, b1 - b));
    }

    // twin of fs_deep_slope
    static F32 dsSlope(F32 sm, F32 s0, F32 sp, F32 step_m)
    {
        const F32 dm = s0 - sm;
        const F32 dp = sp - s0;
        const F32 d = dsHas(sm) && dsHas(sp) ? (std::fabs(dm) < std::fabs(dp) ? dm : dp)
                                             : (dsHas(sm) ? dm : (dsHas(sp) ? dp : 0.f));
        return d / step_m;
    }

    // twin of fs_deep_steep_slope
    static F32 dsSteepSlope(F32 smm, F32 sm, F32 s0, F32 sp, F32 spp, F32 step_m)
    {
        const F32 dm = dsHas(sm) && !dsPairJumps(sp, s0, sm, smm) ? s0 - sm : 0.f;
        const F32 dp = dsHas(sp) && !dsPairJumps(sm, s0, sp, spp) ? sp - s0 : 0.f;
        return (std::fabs(dm) > std::fabs(dp) ? dm : dp) / step_m;
    }

    // twin of fs_deep_soft_end_texel
    static bool dsSoftEnd(const std::vector<F32>& top, const std::vector<F32>& level, S32 size, S32 x, S32 y, F32 texel,
                          bool steep)
    {
        const F32 h = dsTop(top, size, x, y);
        if (!dsHas(h))
        {
            return false;
        }
        auto at = [&](S32 dx, S32 dy) { return dsTop(top, size, x + dx, y + dy); };
        const F32 gx = steep ? dsSteepSlope(at(-2, 0), at(-1, 0), h, at(1, 0), at(2, 0), texel)
                             : dsSlope(at(-1, 0), h, at(1, 0), texel);
        const F32 gy = steep ? dsSteepSlope(at(0, -2), at(0, -1), h, at(0, 1), at(0, 2), texel)
                             : dsSlope(at(0, -1), h, at(0, 1), texel);
        const F32 facing = dsSmoothstep(0.55f, 0.85f, 1.f / std::sqrt(1.f + gx * gx + gy * gy));
        return !deepSnowCovers(deepSnowEffectiveLevel(level[(size_t)y * size + x], facing));
    }

    bool deepSnowEndTexel(const std::vector<F32>& top, const std::vector<F32>& level, S32 size, S32 x, S32 y, F32 texel,
                          F32 water_z)
    {
        auto at = [&](S32 dx, S32 dy) { return dsTop(top, size, x + dx, y + dy); };
        const F32 h = at(0, 0);
        const bool jump = (h > at(1, 0) && dsPairJumps(at(-1, 0), h, at(1, 0), at(2, 0)))
                  || (h > at(-1, 0) && dsPairJumps(at(1, 0), h, at(-1, 0), at(-2, 0)))
                  || (h > at(0, 1) && dsPairJumps(at(0, -1), h, at(0, 1), at(0, 2)))
                  || (h > at(0, -1) && dsPairJumps(at(0, 1), h, at(0, -1), at(0, -2)));
        static const S32 d[4][2] = { { -1, 0 }, { 1, 0 }, { 0, -1 }, { 0, 1 } };
        bool crease = false;
        for (const auto& o : d)
        {
            crease = crease || (h - at(o[0], o[1]) > 0.05f && dsSoftEnd(top, level, size, x + o[0], y + o[1], texel, true));
        }
        return deepSnowEdgeEnd(h, water_z, dsSoftEnd(top, level, size, x, y, texel, false) ? 0.f : 1.f, jump || crease);
    }

    F32 deepSnowEdgeField(const std::vector<U8>& end, S32 size, S32 x, S32 y, F32 texel)
    {
        F32 share = 0.f;
        F32 wsum = 0.f;
        for (S32 j = -4; j <= 4; ++j)
        {
            for (S32 i = -4; i <= 4; ++i)
            {
                const F32 w = std::exp(-0.5f * (F32)(i * i + j * j));
                const S32 tx = std::min(std::max(x + i, 0), size - 1);
                const S32 ty = std::min(std::max(y + j, 0), size - 1);
                share += w * (end[(size_t)ty * size + tx] ? 1.f : 0.f);
                wsum += w;
            }
        }
        share = std::min(std::max(share / wsum, 1.0e-6f), 1.f - 1.0e-6f);
        return 1.41421356f * dsErfinvShare(share) * texel; // sigma 1 texel
    }

    F32 deepSnowBank(F32 dist)
    {
        return dsSmoothstep(0.f, DEEP_SNOW_BANK, dist);
    }

    F32 deepSnowLeeEdge(F32 lee_level, F32 grad_len, F32 width, F32 eff_level)
    {
        const F32 cap = std::min(dsSmoothstep(0.65f, 0.9f, lee_level) / std::max(dsSmoothstep(0.65f, 0.9f, eff_level), 1.0e-4f), 1.f);
        return std::min(dsSmoothstep(0.f, width, (lee_level - 0.65f) / std::max(grad_len, 1.0e-4f)), cap);
    }

    bool deepSnowValid(F32 surface, F32 water_z, F32 level, bool in_maps)
    {
        return surface > DEEP_SNOW_NONE && surface >= water_z + 0.05f && level > 0.65f && in_maps;
    }

    bool deepSnowHardInvalid(F32 r)
    {
        return r < 0.f && r > -1.5f;
    }

    bool deepSnowRoughNode(F32 r)
    {
        return r < -2.5f;
    }

    bool deepSnowRoughDrops(F32 r, bool lowered)
    {
        return deepSnowRoughNode(r) && !lowered;
    }

    bool deepSnowTriangle(F32 r0, F32 r1, F32 r2)
    {
        if (deepSnowHardInvalid(r0) || deepSnowHardInvalid(r1) || deepSnowHardInvalid(r2)) return false;
        return r0 >= 0.f || r1 >= 0.f || r2 >= 0.f;
    }

    F32 deepSnowSlopeAllow(const F32 r[3], const F32 sx[3], const F32 sy[3], F32 ex, F32 ey)
    {
        F32 allow = 0.f;
        for (S32 i = 0; i < 3; ++i)
        {
            if (r[i] >= 0.f) allow = std::max(allow, std::fabs(sx[i]) * ex + std::fabs(sy[i]) * ey);
        }
        return allow;
    }

    bool deepSnowLowered(F32 s, F32 s_min, F32 slope_allow)
    {
        return s - s_min > 0.10f + slope_allow;
    }

    bool deepSnowStands(F32 h, F32 top, F32 slope, F32 texel)
    {
        return h - top > 0.05f + std::min(slope * texel * 1.5f, 0.15f);
    }

    bool deepSnowCovers(F32 eff_level)
    {
        return eff_level > 0.65f;
    }

    bool deepSnowRough(S32 jumping_mask)
    {
        const S32 m = jumping_mask & 15;
        const S32 count = (m & 1) + ((m >> 1) & 1) + ((m >> 2) & 1) + ((m >> 3) & 1);
        return count >= 3 || m == 3 || m == 12;
    }

    F32 deepSnowEffectiveLevel(F32 level, F32 facing)
    {
        return level * facing;
    }

    F32 deepSnowRoughProbe(S32 probe)
    {
        static const F32 dist[3] = { 0.06f, 0.15f, 0.30f };
        return dist[std::min(std::max(probe, 0), 2)];
    }

    F32 deepSnowLeeWidth(F32 mem_cell)
    {
        return std::max(DEEP_SNOW_BANK, 2.f * mem_cell);
    }

    bool deepSnowLiftsNeighbour(F32 r)
    {
        return deepSnowHardInvalid(r) || deepSnowRoughNode(r);
    }

    F32 deepSnowGridHeight(F32 r, bool lifted)
    {
        return lifted || r < 0.f ? 0.008f : r;
    }

    F32 avatarSnowStep(F32 snow, F32 dt, F32 snowing, F32 raining, bool covered)
    {
        if (std::isnan(dt)) return snow;
        dt = std::min(std::max(dt, 0.f), 1.f);
        F32 rate;
        if (snowing > 0.f && !covered) rate = (0.2f + std::min(snowing, 1.f)) / 180.f;
        else if (raining > 0.f) rate = -1.f / 60.f;
        else rate = covered ? -1.f / 120.f : -1.f / 600.f;
        return std::min(std::max(snow + rate * dt, 0.f), 1.f);
    }

    F32 avatarWetStep(F32 wet, F32 dt, F32 raining, F32 snow_melted, bool covered)
    {
        if (std::isnan(dt)) return wet;
        dt = std::min(std::max(dt, 0.f), 1.f);
        snow_melted = std::max(snow_melted, 0.f);
        wet += snow_melted;
        if (raining > 0.f && !covered) wet += (0.2f + std::min(raining, 1.f)) / 75.f * dt;
        else if (snow_melted <= 0.f) wet -= (covered ? 1.f / 300.f : 1.f / 180.f) * dt;
        return std::min(std::max(wet, 0.f), 1.f);
    }

    void assignSlots(std::vector<SlotCandidate>& c, F32 margin)
    {
        bool used[AVATAR_SLOTS + 1] = {};
        std::vector<SlotCandidate*> waiting;
        for (SlotCandidate& x : c)
        {
            if (x.slot >= 1 && x.slot <= AVATAR_SLOTS && !used[x.slot])
            {
                used[x.slot] = true;
            }
            else
            {
                x.slot = 0;
                waiting.push_back(&x);
            }
        }
        std::sort(waiting.begin(), waiting.end(), [](const SlotCandidate* a, const SlotCandidate* b) { return a->dist < b->dist; });

        S32 next = 1;
        for (SlotCandidate* x : waiting)
        {
            while (next <= AVATAR_SLOTS && used[next]) ++next;
            if (next <= AVATAR_SLOTS)
            {
                x->slot = next;
                used[next] = true;
                continue;
            }
            SlotCandidate* farthest = nullptr;
            for (SlotCandidate& y : c)
            {
                if (y.slot > 0 && (!farthest || y.dist > farthest->dist)) farthest = &y;
            }
            if (!farthest || x->dist + margin > farthest->dist) break; // the rest wait farther still
            x->slot = farthest->slot;
            farthest->slot = 0;
        }
    }
    F32 stormRain(F32 amount, bool snow)
    {
        return snow ? 0.f : std::clamp(3.f * amount, 0.f, 1.f);
    }

    F32 stormBoost(F32 amount, bool thunder_on, bool snow, F32 max)
    {
        return thunder_on && !snow ? std::min(amount * 1.2f, max) : amount;
    }

    F32 thunderMeanInterval(F32 rain, F32 strikes)
    {
        const F32 t = std::clamp((rain - 0.4f) / 0.6f, 0.f, 1.f);
        return 70.f * std::pow(10.f / 70.f, t) * std::pow(4.f, 1.f - 2.f * strikes);
    }

    F32 ThunderRng::next()
    {
        s ^= s << 13;
        s ^= s >> 7;
        s ^= s << 17;
        return (F32)(s >> 40) / 16777216.f;
    }

    F32 thunderNextWait(ThunderRng& rng, F32 rain, F32 strikes, bool storm_begun)
    {
        if (storm_begun)
        {
            return 3.f + 5.f * rng.next();
        }
        return std::clamp(-thunderMeanInterval(rain, strikes) * std::log(1.f - rng.next()), 2.f, 480.f);
    }

    F32 ThunderRng::signedNext()
    {
        return next() * 2.f - 1.f;
    }

    Strike makeStrike(ThunderRng& rng, F32 distance)
    {
        Strike k;
        if (distance >= 0.f)
        {
            k.distance = distance;
        }
        else if (rng.next() < 1.f / 15.f)
        {
            k.close = true;
            k.distance = 80.f + 170.f * rng.next();
        }
        else
        {
            k.distance = 300.f * std::pow(20.f, rng.next());
        }
        const F32 a = rng.next() * 6.2831853f;
        k.dir = LLVector2(std::cos(a), std::sin(a));
        k.leader = 0.05f + 0.07f * rng.next();
        const F32 amp0 = std::clamp(1400.f / (400.f + k.distance), 0.15f, k.close ? 2.4f : 1.6f);
        const S32 n = 2 + (S32)(rng.next() * 3.f) % 3; // 2..4
        F32 at = k.leader;
        for (S32 i = 0; i < n; ++i)
        {
            if (i > 0) at += 0.04f + 0.14f * rng.next();
            k.strokes.push_back({ at, i == 0 ? amp0 : amp0 * (0.4f + 0.6f * rng.next()) });
        }
        k.bolt = rng.next() < 0.85f && k.distance <= 4500.f;
        return k;
    }

    F32 flashAt(const Strike& s, F32 t)
    {
        if (t > 1.5f) return 0.f;
        F32 sum = 0.f;
        for (const Stroke& k : s.strokes)
        {
            if (t < k.at) continue;
            const F32 d = t - k.at;
            sum += k.amp * (std::exp(-d / 0.06f) + 0.25f * std::exp(-d / 0.4f));
        }
        return sum;
    }

    F32 boltLight(const Strike& s, F32 t, bool fork)
    {
        if (s.strokes.empty()) return 0.f;
        F32 sum = 0.f;
        for (const Stroke& k : s.strokes)
        {
            if (t < k.at) continue;
            const F32 d = t - k.at;
            sum += (k.amp / s.strokes[0].amp) * (std::exp(-d / 0.045f) + 0.15f * std::exp(-d / 0.25f));
            if (fork) break;
        }
        return sum;
    }

    F32 thunderDelay(F32 d)
    {
        return d / 343.f;
    }

    F32 thunderGain(F32 d)
    {
        return std::clamp(900.f / (500.f + d), 0.12f, 0.6f);
    }

    ThunderClip thunderClip(F32 d, F32 r, bool close)
    {
        if (close) return r < 0.5f ? CLIP_CRACK1 : CLIP_CRACK2;
        if (d < 1200.f) return r < 1.f / 3.f ? CLIP_CRACK1 : (r < 2.f / 3.f ? CLIP_CRACK2 : CLIP_DOUBLE);
        if (d < 3000.f) return r < 0.5f ? CLIP_ROLL : CLIP_CRACK2;
        return r < 0.6f ? CLIP_FAR : CLIP_ROLL;
    }

    namespace
    {
        // Midpoint displacement of the polyline a..b; each midpoint is pushed (+-1, +-0.6, +-0.25) x length x rough
        std::vector<LLVector3> displace(ThunderRng& rng, const LLVector3& a, const LLVector3& b, S32 levels, F32 rough)
        {
            std::vector<LLVector3> p{ a, b };
            for (S32 l = 0; l < levels; ++l)
            {
                std::vector<LLVector3> q;
                q.reserve(p.size() * 2);
                for (size_t i = 0; i + 1 < p.size(); ++i)
                {
                    const F32 len = (p[i + 1] - p[i]).length();
                    LLVector3 m = (p[i] + p[i + 1]) * 0.5f;
                    m += LLVector3(rng.signedNext(), rng.signedNext() * 0.6f, rng.signedNext() * 0.25f) * (len * rough);
                    q.push_back(p[i]);
                    q.push_back(m);
                }
                q.push_back(p.back());
                p.swap(q);
            }
            return p;
        }
    }

    std::vector<BoltSegment> makeBolt(ThunderRng& rng)
    {
        std::vector<BoltSegment> out;
        const LLVector3 top(rng.signedNext() * 150.f, rng.signedNext() * 100.f, 1200.f + 800.f * rng.next());
        const LLVector3 foot(rng.signedNext() * 200.f, 0.f, 0.f);
        const std::vector<LLVector3> main = displace(rng, top, foot, 6, 0.22f);
        for (size_t i = 0; i + 1 < main.size(); ++i) out.push_back({ main[i], main[i + 1], 1.f, false });

        const S32 n = 2 + (S32)(rng.next() * 4.f) % 4; // 2..5
        for (S32 k = 0; k < n; ++k)
        {
            // from the upper two thirds: the first 42 of the 64 segments
            const LLVector3 from = main[(size_t)(rng.next() * 42.f) % 42];
            const F32 len = top.mV[VZ] * (0.15f + 0.3f * rng.next());
            LLVector3 dir(rng.signedNext(), rng.signedNext() * 0.6f, -(0.3f + 0.7f * rng.next()));
            dir.normalize();
            LLVector3 end = from + dir * len;
            end.mV[VZ] = std::max(end.mV[VZ], 0.f);
            const std::vector<LLVector3> f = displace(rng, from, end, 4, 0.25f);
            const F32 w = 0.55f * (1.f - 0.7f * (F32)k / (F32)n);
            for (size_t i = 0; i + 1 < f.size(); ++i) out.push_back({ f[i], f[i + 1], w, true });
        }
        return out;
    }

    RainMix rainMix(F32 rain, F32 openness, F32 roof_cover, F32 roof_dist, F32 height_above, F32 underwater_depth)
    {
        const F32 level = 0.55f * std::sqrt(std::max(rain, 0.f));
        const F32 open = (0.15f + 0.85f * std::clamp(openness, 0.f, 1.f)) * (1.f - 0.75f * std::clamp((height_above - 6.f) / 32.f, 0.f, 1.f));
        const F32 a = rain * 1.5707963f;
        const F32 c = std::clamp((roof_cover - 0.35f) / 0.5f, 0.f, 1.f);
        RainMix m;
        m.light = std::cos(a) * level * open * 0.49f;
        m.heavy = std::sin(a) * level * open;
        m.roof = level * c * c * (3.f - 2.f * c) * std::clamp(3.f / std::max(roof_dist, 0.01f), 0.2f, 1.f) * 0.49f;
        if (underwater_depth > 0.f)
        {
            const F32 f = std::exp(-underwater_depth / 3.f) * 0.7f;
            m.light *= f;
            m.heavy *= f;
            m.roof = 0.f;
        }
        return m;
    }

    // Mirrors fs_rain_hash / fs_rain_noise (fsRainNoiseF.glsl) in floats; keep both in step
    static F32 fractf(F32 x) { return x - std::floor(x); }
    F32 rainHash(F32 x, F32 y)
    {
        F32 qx = fractf(x * 0.1031f), qy = fractf(y * 0.1031f), qz = fractf(x * 0.1031f);
        const F32 d = qx * (qy + 33.33f) + qy * (qz + 33.33f) + qz * (qx + 33.33f);
        qx += d; qy += d; qz += d;
        return fractf((qx + qy) * qz);
    }

    F32 rainNoise(F32 x, F32 y, F32 period)
    {
        const F32 ix = std::floor(x), iy = std::floor(y);
        F32 fx = x - ix, fy = y - iy;
        fx = fx * fx * (3.f - 2.f * fx);
        fy = fy * fy * (3.f - 2.f * fy);
        auto m = [period](F32 v) { return v - period * std::floor(v / period); };
        const F32 a = rainHash(m(ix), m(iy));
        const F32 b = rainHash(m(ix + 1.f), m(iy));
        const F32 c = rainHash(m(ix), m(iy + 1.f));
        const F32 d = rainHash(m(ix + 1.f), m(iy + 1.f));
        const F32 top = a + (b - a) * fx, bot = c + (d - c) * fx;
        return top + (bot - top) * fy;
    }

    F32 groundPattern(F32 gx, F32 gy)
    {
        return rainNoise(gx / 6.f, gy / 6.f, 128.f) * 0.65f + rainNoise(gx / 2.f, gy / 2.f, 384.f) * 0.35f;
    }

    static F32 smoothstepf(F32 e0, F32 e1, F32 x)
    {
        const F32 t = std::clamp((x - e0) / (e1 - e0), 0.f, 1.f);
        return t * t * (3.f - 2.f * t);
    }

    F32 puddleAt(F32 pattern, F32 puddle_level)
    {
        const F32 th = puddleThreshold(puddle_level);
        return smoothstepf(th, th + 0.04f, pattern);
    }

    F32 snowCoverAt(F32 pattern, F32 snow_level)
    {
        const F32 field = 0.7f * pattern + 0.15f;
        const F32 t = 1.f - 1.12f * std::clamp(snow_level / 0.6f, 0.f, 1.f);
        return smoothstepf(t, t + 0.12f, field);
    }

    StepSurface chooseStep(const StepInputs& in)
    {
        if (!in.weather_on || !in.outdoors || in.below_water) return STEP_NORMAL;
        if (in.lying_snow && in.snow_level >= 0.15f && in.normal_z > 0.7f && snowCoverAt(in.pattern, in.snow_level) > 0.5f)
            return STEP_SNOW;
        if (in.puddles_on && in.normal_z >= 0.98f && puddleAt(in.pattern, in.puddle_level) > 0.5f)
            return STEP_PUDDLE;
        if (in.wet_level > 0.3f) return STEP_WET;
        return STEP_NORMAL;
    }

    U32 TakePicker::pick(U32 count, F32 r)
    {
        if (count == 0) return 0;
        U32 t;
        if (count < 2 || last >= count)
            t = std::min((U32)(r * count), count - 1);
        else
        {
            t = std::min((U32)(r * (count - 1)), count - 2);
            if (t >= last) ++t;
        }
        last = t;
        return t;
    }

    F32 hushGain(F32 snow, F32 openness)
    {
        return 0.25f * std::clamp(snow, 0.f, 1.f) * (0.35f + 0.65f * std::clamp(openness, 0.f, 1.f));
    }

    F32 FootfallDetector::baseline() const
    {
        return std::max(std::min(min_now, min_before), 0.f);
    }

    bool FootfallDetector::update(F32 elev, F64 now)
    {
        constexpr F64 BUCKET_S = 0.75;
        constexpr F32 LAND_M = 0.05f;
        constexpr F32 LIFT_M = 0.08f;
        if (bucket_start < 0.0 || now - bucket_start > 2.0 * BUCKET_S)
        {
            min_now = min_before = elev;
            bucket_start = now;
            raised = false;
        }
        else if (now - bucket_start >= BUCKET_S)
        {
            min_before = std::min(min_now, elev);
            min_now = elev;
            bucket_start = now;
        }
        else
        {
            min_now = std::min(min_now, elev);
        }
        const F32 base = baseline();
        // flat feet raise above 0.05 m as before; the margin grows smoothly to 0.08 m with a raised baseline (heels, hover)
        if (elev > base + LAND_M + std::min(LIFT_M - LAND_M, std::max(0.f, base)))
        {
            raised = true;
            return false;
        }
        if (raised && elev <= base + LAND_M)
        {
            raised = false;
            return true;
        }
        return false;
    }

    GridShift gridShift(S64 old_x, S64 old_y, S64 new_x, S64 new_y, S32 cells)
    {
        const S64 dx = new_x - old_x;
        const S64 dy = new_y - old_y;
        if (std::llabs(dx) >= cells || std::llabs(dy) >= cells)
        {
            return { 0, 0, true };
        }
        return { (S32)dx, (S32)dy, false };
    }

    S64 gridCorner(F64 camera_global, F64 cell, S32 cells)
    {
        return (S64)std::floor(camera_global / cell) - cells / 2;
    }

    F32 puddleDip(F32 foot_length, F32 speed)
    {
        return -0.015f * std::min(std::max(foot_length / 0.25f, 0.5f), 2.f)
            * std::min(std::max(0.7f + 0.3f * speed, 0.7f), 1.6f);
    }

    FootSource footSourceKind(PrintEvent press, F32 moved_while_down)
    {
        if (press == PRESS) return FOOT_DIP;
        return moved_while_down >= 0.02f ? FOOT_DRAG : FOOT_NONE;
    }

    bool keepMaps(bool feature_on, F32 now, F32 last_source)
    {
        return feature_on && now - last_source <= 6.f;
    }
    // <FS:Trish> Weather: script control rules
    namespace
    {
        bool parseNumber(const std::string& tok, F64& v)
        {
            char* end = nullptr;
            v = std::strtod(tok.c_str(), &end);
            return !tok.empty() && end == tok.c_str() + tok.size() && std::isfinite(v);
        }
    }

    CommandParse parseWeatherCommand(const std::string& text, ScriptWeather& out)
    {
        static const std::string prefix = "weather:";
        // every hover text in view comes here: check the prefix before allocating anything
        size_t p = 0;
        while (p < text.size() && text[p] != '\r' && text[p] != '\n' && std::isspace((unsigned char)text[p])) ++p;
        if (text.size() - p < prefix.size()) return CommandParse::NotController;
        for (size_t k = 0; k < prefix.size(); ++k)
        {
            if (std::tolower((unsigned char)text[p + k]) != prefix[k]) return CommandParse::NotController;
        }

        const std::string line = text.substr(0, text.find_first_of("\r\n"));
        std::vector<std::string> tok;
        std::string cur;
        for (char ch : line)
        {
            if (std::isspace((unsigned char)ch)) { if (!cur.empty()) { tok.push_back(cur); cur.clear(); } }
            else cur += (char)std::tolower((unsigned char)ch);
        }
        if (!cur.empty()) tok.push_back(cur);

        if (tok.empty() || tok[0].compare(0, prefix.size(), prefix) != 0) return CommandParse::NotController;
        if (tok[0].size() > prefix.size()) tok[0] = tok[0].substr(prefix.size());
        else tok.erase(tok.begin());
        if (tok.empty()) return CommandParse::Invalid;

        ScriptWeather r;
        if (tok[0] == "rain") r.kind = ScriptWeather::RAIN;
        else if (tok[0] == "snow") r.kind = ScriptWeather::SNOW;
        else if (tok[0] == "off") r.kind = ScriptWeather::OFF;
        else return CommandParse::Invalid;

        size_t i = 1;
        F64 v;
        if (i < tok.size() && parseNumber(tok[i], v))
        {
            r.amount = (F32)std::min(std::max(v, 0.0), 100.0) / 100.f;
            ++i;
        }
        while (i < tok.size())
        {
            const std::string& w = tok[i++];
            F64 a, b;
            if (w == "wind")
            {
                if (i + 1 >= tok.size() || !parseNumber(tok[i], a) || !parseNumber(tok[i + 1], b)) return CommandParse::Invalid;
                i += 2;
                a = std::min(std::max(a, 0.0), 100.0) / 100.0;
                b = std::min(std::max(b, 0.0), 100.0) / 100.0;
                r.has_wind = true;
                r.wind_min = (F32)a;
                r.wind_max = (F32)std::max(a, b);
            }
            else if (w == "from")
            {
                if (i >= tok.size() || !parseNumber(tok[i], a)) return CommandParse::Invalid;
                ++i;
                a = std::fmod(a, 360.0);
                if (a < 0) a += 360.0;
                r.has_from = true;
                r.from = (F32)a;
            }
            else if (w == "thunder")
            {
                if (i >= tok.size() || !parseNumber(tok[i], a)) return CommandParse::Invalid;
                ++i;
                r.thunder = (U32)std::min(std::max(a, 0.0), 3.0);
            }
            else
            {
                // unknown word: skip its numbers, but a word with none is a typo
                if (i >= tok.size() || !parseNumber(tok[i], a)) return CommandParse::Invalid;
                while (i < tok.size() && parseNumber(tok[i], a)) ++i;
            }
        }
        if (r.kind != ScriptWeather::RAIN) r.thunder = 0;
        out = r;
        return CommandParse::Valid;
    }

    F32 thunderStrikes(U32 thunder)
    {
        return thunder >= 3 ? 1.f : thunder == 2 ? 0.5f : 0.f;
    }
    // </FS:Trish>
    // <FS:Trish> Weather: script controllers
    int controllerRank(const LLUUID& owner, const LLUUID& parcel_owner, const LLUUID& region_owner, bool trusted)
    {
        if (owner.isNull()) return 0;
        if (owner == parcel_owner) return 2;
        return (owner == region_owner || trusted) ? 1 : 0;
    }

    std::string normalizeUsername(const std::string& name)
    {
        std::vector<std::string> w;
        std::string cur;
        for (char ch : name)
        {
            if (std::isspace((unsigned char)ch)) { if (!cur.empty()) { w.push_back(cur); cur.clear(); } }
            else cur += (char)std::tolower((unsigned char)ch);
        }
        if (!cur.empty()) w.push_back(cur);
        if (w.empty()) return std::string();
        std::string r = w[0];
        if (w.size() > 1) r += (w[1] == "resident") ? std::string() : "." + w[1];
        static const std::string suffix = ".resident";
        if (r.size() > suffix.size() && r.compare(r.size() - suffix.size(), suffix.size(), suffix) == 0)
            r.erase(r.size() - suffix.size());
        return r;
    }

    std::set<std::string> parseTrustedNames(const std::string& list)
    {
        std::set<std::string> out;
        size_t start = 0;
        while (start <= list.size())
        {
            size_t end = list.find(',', start);
            if (end == std::string::npos) end = list.size();
            const std::string n = normalizeUsername(list.substr(start, end - start));
            if (!n.empty()) out.insert(n);
            start = end + 1;
        }
        return out;
    }

    LLUUID chooseController(const std::vector<ControllerCandidate>& c, const LLUUID& current)
    {
        const ControllerCandidate* best = nullptr;
        const ControllerCandidate* cur = nullptr;
        for (const ControllerCandidate& k : c)
        {
            if (k.rank <= 0) continue;
            if (k.id == current) cur = &k;
            if (!best || k.rank > best->rank || (k.rank == best->rank && k.distance < best->distance)) best = &k;
        }
        if (!best) return LLUUID::null;
        if (cur && cur->rank == best->rank && best->distance >= cur->distance - 2.f) return cur->id;
        return best->id;
    }

    bool advanceScriptHold(ScriptHold& s, F32 dt, bool found)
    {
        s.since_apply += dt;
        if (found)
        {
            s.holding = true;
            s.lost_for = 0.f;
        }
        else if (s.holding)
        {
            s.lost_for += dt;
            if (s.lost_for >= 10.f) s.holding = false;
        }
        return s.holding;
    }

    bool scriptApplyDue(const ScriptHold& s)
    {
        return s.since_apply >= 0.5f;
    }

    WeatherGates weatherGates(bool user_on, bool keep_ready, bool sim_hold, bool sim_off)
    {
        return { user_on || keep_ready || sim_hold, sim_hold ? !sim_off : user_on };
    }
    // </FS:Trish>
}
