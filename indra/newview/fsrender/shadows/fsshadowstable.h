/**
 * @file fsshadowstable.h
 * @brief Keeps shadows still while the view and the sun change: sun map sizes and texel grid, projector map slots
 *
 * $LicenseInfo:firstyear=2026&license=viewerlgpl$
 * Phoenix Firestorm Viewer Source Code
 * Copyright (C) 2026, The Phoenix Firestorm Project, Inc.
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

#ifndef FS_SHADOWSTABLE_H
#define FS_SHADOWSTABLE_H

#include <cmath>

// Every change of a snapped cascade's size changes its texels, and every shadow edge in it moves at once.
// Plain numbers only, so scripts can compile this file on its own and test it.
namespace FSShadowStable
{
    constexpr double FAR_HOLD = 3.0;        // seconds a shorter range must be enough before it is used
    constexpr double NEAR_HOLD = 4.0;       // the same for the near end, which matters much less for sharpness
    constexpr float FAR_STEP = 1.12f;       // the far end of the range moves in steps of this factor
    constexpr float NEAR_STEP = 2.f;        // and the near end in steps of this one

    inline float stepUp(float x, float step)
    {
        return powf(step, ceilf(logf(x) / logf(step) - 1.e-3f));
    }

    // A value that grows at once, a whole step at a time, and shrinks in a single jump once a smaller step has
    // been enough for hold seconds. Shrinking smoothly moved all the shadows about ten times in a second.
    struct Held
    {
        float used = 0.f;       // 0: nothing yet
        float peak = 0.f;       // the largest value wanted since the smaller step was enough
        double since = -1.0;    // when that began; negative: it isn't

        float update(float want, float step, double hold, double now)
        {
            if (!(used > 0.f) || want > used * 1.001f)
            {
                used = stepUp(want, step);
                since = -1.0;
            }
            // 5 % spare, so a value right at a step doesn't go back and forth
            else if (stepUp(want * 1.05f, step) < used * 0.999f)
            {
                if (since < 0.0)
                {
                    since = now;
                    peak = want;
                }
                peak = want > peak ? want : peak;
                if (now - since >= hold)
                {
                    used = stepUp(peak * 1.05f, step);
                    since = -1.0;
                }
            }
            else
            {
                since = -1.0;
            }
            return used;
        }
    };

    constexpr float CASTER_PIXELS = 80.f;   // things at least this tall on screen aren't left out of a far map

    // How many times RenderShadowMinCasterTexels a thing must span to be drawn into a far map: scale (the setting),
    // but no more than makes it CASTER_PIXELS on screen where that map begins. Counted in texels alone, houses 11 m
    // across lost their shadow at 20 m, and it came and went as the map's near end swept over them with the camera.
    // min_size: RenderShadowMinCasterTexels in metres. near_dist: where the map begins. pixel_angle: a pixel's size
    // a metre away.
    inline float farCasterScale(float scale, float min_size, float near_dist, float pixel_angle)
    {
        const float limit = CASTER_PIXELS * near_dist * pixel_angle;
        if (!(min_size > 0.f) || !(limit > 0.f) || min_size * scale <= limit)
        {
            return scale;
        }
        return limit > min_size ? limit / min_size : 1.f;
    }

    // Where a cascade's texel grid sits. The grid was fixed to the region's corner, so a moving sun turned it
    // around a point up to 360 m away, and the texels slid across everything in view by centimetres a second.
    // Here it turns around the middle of the cascade.
    struct Grid
    {
        bool set = false;
        float anchor[3] = { 0.f, 0.f, 0.f };    // world position the grid is tied to
        float phase[2] = { 0.f, 0.f };          // light space distance from the anchor to a grid line
        float right[3] = { 0.f, 0.f, 0.f };     // the light space axes the grid was last used with
        float up[3] = { 0.f, 0.f, 0.f };

        static float dot(const float* a, const float* b)
        {
            return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
        }

        static bool finite(const float* a, int count)
        {
            for (int i = 0; i < count; ++i)
            {
                if (!std::isfinite(a[i]))
                {
                    return false;
                }
            }
            return true;
        }

        // new_right, new_up: this frame's light space axes in the world. centre: the cascade's middle.
        // With the axes unchanged nothing moves. Otherwise the grid is tied to centre, where it was there.
        // Each phase is made from the last one, so a single one that isn't a number would stay for good. Input
        // that isn't finite leaves the grid as it was, and false is returned.
        bool update(const float* new_right, const float* new_up, const float* centre, float texel_x, float texel_y)
        {
            if (!finite(new_right, 3) || !finite(new_up, 3) || !finite(centre, 3) ||
                !std::isfinite(texel_x) || !std::isfinite(texel_y) || !(texel_x > 0.f) || !(texel_y > 0.f))
            {
                return false;
            }
            bool same = set;
            for (int i = 0; i < 3 && same; ++i)
            {
                same = right[i] == new_right[i] && up[i] == new_up[i];
            }
            if (same)
            {
                return true;
            }
            if (set)
            {
                const float d[3] = { centre[0] - anchor[0], centre[1] - anchor[1], centre[2] - anchor[2] };
                const float x = dot(right, d) - phase[0];
                const float y = dot(up, d) - phase[1];
                phase[0] = floorf(x / texel_x) * texel_x - x;
                phase[1] = floorf(y / texel_y) * texel_y - y;
                for (int i = 0; i < 3; ++i)
                {
                    anchor[i] = centre[i];
                }
                if (!finite(phase, 2))
                {
                    phase[0] = phase[1] = 0.f; // finite but huge input overflowed
                }
            }
            for (int i = 0; i < 3; ++i)
            {
                right[i] = new_right[i];
                up[i] = new_up[i];
            }
            set = true;
            return true;
        }
    };

    // Hands out count projector shadow maps. wanted: the best ranked of the lights drawn last frame, null past them.
    // in_view: whether a light can be seen this frame. fade: how much of each light's shadow shows; amount: its step.
    // held, set here: the light is out of view, so its map isn't drawn and nothing may sample it. idle, kept here:
    // how close a light that isn't wanted is to giving up its map, at 1.
    // A light out of view isn't drawn and so never wanted. It used to lose its map, and each turn back to it showed
    // it with no shadow at all, fading in over a second. It keeps the map until another light has waited a second for one.
    template <typename LIGHT, typename IN_VIEW>
    void updateSlots(LIGHT* lights, float* fade, bool* held, float* idle, const LIGHT* wanted, int count, float amount,
                     const IN_VIEW& in_view)
    {
        auto among = [count](const LIGHT& light, const LIGHT* list)
        {
            for (int i = 0; i < count; ++i)
            {
                if (list[i] == light)
                {
                    return true;
                }
            }
            return false;
        };
        // the best ranked light without a map, or count
        auto waiting = [&]()
        {
            int i = 0;
            while (i < count && (!wanted[i] || among(wanted[i], lights)))
            {
                ++i;
            }
            return i;
        };
        // Of the lights in view that lost their place, only the one faded furthest goes on fading. All of them faded
        // together, so when the camera moved from one pair of projectors to another there was a moment with no
        // projector shadow at all, and what they had darkened flashed. None fades while a light out of view is about to
        // give up its map to a waiting one: that one goes unseen.
        int leaving = -1;
        const bool wait = waiting() < count;
        for (int i = 0; i < count; ++i)
        {
            if (!lights[i] || among(lights[i], wanted))
            {
                continue;
            }
            if (!in_view(lights[i]))
            {
                if (wait && idle[i] < 1.f)
                {
                    leaving = -1;
                    break;
                }
            }
            else if (idle[i] >= 1.f && (leaving < 0 || fade[i] < fade[leaving]))
            {
                leaving = i;
            }
        }
        for (int i = 0; i < count; ++i)
        {
            held[i] = false;
            if (lights[i])
            {
                if (among(lights[i], wanted))
                {
                    idle[i] = 0.f;
                    fade[i] = fade[i] + amount < 1.f ? fade[i] + amount : 1.f;
                    continue;
                }
                if (!in_view(lights[i]))
                {
                    idle[i] = waiting() == count ? 0.f : idle[i] + amount;
                    if (idle[i] < 1.f)
                    {
                        held[i] = true;
                        continue;
                    }
                    fade[i] = 0.f; // nobody sees it go
                }
                else if (idle[i] < 1.f)
                {
                    idle[i] += 0.3f; // it may have come into view just now, and is ranked with this frame's lights
                    continue;
                }
                else if (i != leaving)
                {
                    continue; // its turn comes, with its shadow as it is until then
                }
                else
                {
                    fade[i] = fade[i] > amount ? fade[i] - amount : 0.f;
                }
                if (fade[i] > 0.f)
                {
                    continue;
                }
            }
            const int next = waiting();
            lights[i] = next < count ? wanted[next] : LIGHT();
            fade[i] = 0.f;
            idle[i] = 0.f;
        }
    }
}

#endif // FS_SHADOWSTABLE_H
