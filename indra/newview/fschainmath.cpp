/**
 * @file fschainmath.cpp
 * @brief Particle chains: the curve, the spacing and the shapes (no viewer dependencies)
 *
 * $LicenseInfo:firstyear=2026:license=fsviewerlgpl$
 * Phoenix Firestorm Viewer Source Code
 * Copyright (C) 2026, Trish
 * Copyright (C) 2026, RheaMercury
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

#include "fschainmath.h"

#include "llpartdata.h"

#include <algorithm>
#include <cmath>

namespace
{
    constexpr F32 STEP_S = 1.f / 45.f; // about a frame, as the viewer steps

    // Metres from the start of a path to each of its points
    std::vector<F32> distances(const std::vector<LLVector3>& path)
    {
        std::vector<F32> s(path.size(), 0.f);
        for (size_t i = 1; i < path.size(); ++i)
        {
            s[i] = s[i - 1] + (path[i] - path[i - 1]).length();
        }
        return s;
    }

    // Where a path is after `at` metres; before its start it stays there, past its end it goes on along `last`.
    LLVector3 along(const std::vector<LLVector3>& path, const std::vector<F32>& s, const LLVector3& last, F32 at)
    {
        if (at <= 0.f)
        {
            return path.front();
        }
        if (at >= s.back())
        {
            return path.back() + (at - s.back()) * last;
        }
        const size_t i = std::upper_bound(s.begin(), s.end(), at) - s.begin();
        return lerp(path[i - 1], path[i], (at - s[i - 1]) / (s[i] - s[i - 1]));
    }

    LLVector3 perpendicularTo(const LLVector3& tangent)
    {
        LLVector3 a(std::fabs(tangent.mV[VX]), std::fabs(tangent.mV[VY]), std::fabs(tangent.mV[VZ]));
        LLVector3 axis = a.mV[VZ] <= a.mV[VX] && a.mV[VZ] <= a.mV[VY] ? LLVector3::z_axis
                       : a.mV[VY] <= a.mV[VX] ? LLVector3::y_axis : LLVector3::x_axis;
        axis -= (axis * tangent) * tangent;
        axis.normalize();
        return axis;
    }
}

LLVector3 fschain::meanVelocity(U8 pattern, F32 inner, F32 outer, F32 speed_min, F32 speed_max, bool new_angle,
                                const LLQuaternion& rot)
{
    // As LLViewerPartSourceScript::update picks them, checked in its order. Dropped particles stand still, exploding ones
    // go every way.
    if ((pattern & (LLPartSysData::LL_PART_SRC_PATTERN_DROP | LLPartSysData::LL_PART_SRC_PATTERN_EXPLODE)) ||
        !(pattern & (LLPartSysData::LL_PART_SRC_PATTERN_ANGLE | LLPartSysData::LL_PART_SRC_PATTERN_ANGLE_CONE)))
    {
        return LLVector3::zero;
    }
    // Both sides of the angle are as likely, so only the part along the axis is left
    LLVector3 velocity(0.f, 0.f, 0.5f * (speed_min + speed_max) * std::cos(0.5f * (inner + outer)));
    if (!new_angle)
    {
        velocity.rotVec(outer, 1.f, 0.f, 0.f);
    }
    return velocity * rot;
}

bool fschain::tracePath(const Stream& stream, std::vector<LLVector3>& path)
{
    path.clear();
    if (!stream.from.isFinite() || !stream.to.isFinite() || !stream.accel.isFinite() || !stream.velocity.isFinite() ||
        !std::isfinite(stream.life) || stream.life <= 0.f)
    {
        return false;
    }
    // From the source on: positions far from the agent's origin are coarse in F32
    const LLVector3 to = stream.to - stream.from;
    path.push_back(LLVector3::zero);
    if (stream.linear)
    {
        path.push_back(to);
    }
    else
    {
        const S32 steps = llclamp((S32)std::ceil(stream.life / STEP_S), 1, 4096);
        const F32 dt = stream.life / (F32)steps;
        LLVector3 pos;
        LLVector3 velocity = stream.velocity;
        for (S32 i = 0; i < steps; ++i)
        {
            const F32 remaining = stream.life - (F32)i * dt;
            const F32 pull = llclamp(dt / remaining, 0.f, 0.1f) * 5.f;
            velocity = (1.f - pull) * velocity + pull * ((to - pos) / remaining);
            pos += dt * velocity + 0.5f * dt * dt * stream.accel;
            velocity += dt * stream.accel;
            if (stream.bounce && pos.mV[VZ] < 0.f)
            {
                pos.mV[VZ] = -pos.mV[VZ];
                velocity.mV[VZ] *= -0.75f;
            }
            path.push_back(pos);
        }
        const LLVector3 miss = to - path.back();
        for (S32 i = 1; i <= steps; ++i)
        {
            const F32 t = (F32)i / (F32)steps;
            path[i] += (t * t * t * t) * miss;
        }
        path.back() = to;
    }

    const F32 length = distances(path).back();
    if (!std::isfinite(length) || length < 0.001f || length > MAX_LENGTH_M)
    {
        return false;
    }
    for (LLVector3& p : path)
    {
        p += stream.from;
    }
    return true;
}

void fschain::resample(const std::vector<LLVector3>& path, F32 step, bool exact_end, std::vector<Point>& points)
{
    points.clear();
    if (path.size() < 2 || step <= 0.f)
    {
        return;
    }
    const std::vector<F32> s = distances(path);
    const F32 length = s.back();
    LLVector3 last;
    for (size_t i = path.size() - 1; i > 0 && last.isExactlyZero(); --i)
    {
        last = path[i] - path[i - 1];
    }
    last.normalize();

    const S32 count = llmax((S32)(exact_end ? std::ceil(length / step - 1e-3f) : std::round(length / step)), 1);
    LLVector3 tangent = along(path, s, last, 0.5f * step) - path.front();
    points.reserve(count + 1);
    for (S32 i = 0; i <= count; ++i)
    {
        Point p;
        p.s = exact_end && i == count ? length : (F32)i * step;
        p.pos = along(path, s, last, p.s);
        // The chord a link of this length lies on. Where the path turns back on itself there is none: keep the last one.
        LLVector3 chord = along(path, s, last, p.s + 0.5f * step) - along(path, s, last, p.s - 0.5f * step);
        if (chord.length() > 0.01f * step)
        {
            tangent = chord;
        }
        tangent.normalize();
        p.tangent = tangent;
        points.push_back(p);
    }
}

void fschain::carryFrames(const std::vector<Point>& points, bool quarter, LLVector3& reference, std::vector<LLQuaternion>& rot)
{
    rot.clear();
    if (points.empty())
    {
        return;
    }
    LLVector3 z = reference - (reference * points[0].tangent) * points[0].tangent;
    if (z.normalize() < 1e-3f)
    {
        z = perpendicularTo(points[0].tangent);
    }
    reference = z;

    const LLQuaternion quarter_turn(F_PI_BY_TWO, LLVector3::x_axis);
    rot.reserve(points.size());
    for (size_t i = 0; i < points.size(); ++i)
    {
        const LLVector3& x = points[i].tangent;
        if (i > 0)
        {
            LLQuaternion bend;
            bend.shortestArc(points[i - 1].tangent, x);
            z = z * bend;
            z -= (z * x) * x;
            z.normalize();
        }
        LLQuaternion q(x, z % x, z);
        rot.push_back(quarter && (i & 1) ? quarter_turn * q : q);
    }
}

bool fschain::rayMeets(const LLVector3& from, const LLVector3& to, const std::vector<LLVector3>& path, F32 radius, F32 slack,
                       F32& distance)
{
    LLVector3 dir = to - from;
    const F32 reach = dir.normalize();
    distance = F32_MAX;
    for (size_t i = 1; i < path.size(); ++i)
    {
        // The two nearest points of the line and this piece of the path
        const LLVector3 piece = path[i] - path[i - 1];
        const LLVector3 start = path[i - 1] - from;
        const F32 along = dir * piece;
        const F32 square = piece * piece;
        const F32 apart = square - along * along; // zero: side by side
        F32 at = apart > 1e-9f ? llclamp((along * (dir * start) - piece * start) / apart, 0.f, 1.f) : 0.f;
        F32 t = dir * (start + at * piece);
        if (t < 0.f || t > reach)
        {
            t = llclamp(t, 0.f, reach);
            at = square > 0.f ? llclamp((piece * (t * dir - start)) / square, 0.f, 1.f) : 0.f;
        }
        if ((start + at * piece - t * dir).length() <= llmax(radius, slack * t))
        {
            distance = llmin(distance, t);
        }
    }
    return distance < F32_MAX;
}

bool fschain::bigEnough(F32 pixels, bool was_shown)
{
    return pixels >= (was_shown ? 0.8f : 1.f);
}

U32 fschain::detailFor(F32 pixels)
{
    return pixels >= 24.f ? 0 : pixels >= 8.f ? 1 : 2;
}

std::vector<bool> fschain::allot(const std::vector<U32>& counts, const std::vector<bool>& was_shown)
{
    std::vector<bool> fits(counts.size(), false);
    U32 left = MAX_TOTAL;
    for (size_t i = 0; i < counts.size(); ++i)
    {
        const U32 wanted = was_shown[i] ? counts[i] : counts[i] + counts[i] / 20 + 5;
        if (wanted <= MAX_PER_CHAIN && wanted <= left)
        {
            fits[i] = true;
            left -= counts[i];
        }
    }
    return fits;
}

fschain::Mesh fschain::linkMesh(U32 detail)
{
    static constexpr U32 BEND[] = { 16, 8, 4 }; // steps in each half circle; a straight side has two
    static constexpr U32 WIRE[] = { 14, 8, 5 };
    const U32 steps = BEND[llmin(detail, 2U)];
    const U32 around = 2 * (steps + 2);
    const U32 wire = WIRE[llmin(detail, 2U)];

    // The wire's centre line: two half circles joined by straight sides
    constexpr F32 wire_radius = LINK_WIRE / 2.f;
    constexpr F32 bend = 0.5f - wire_radius;
    constexpr F32 side = LINK_LENGTH / 2.f - 0.5f; // half of a straight side

    Mesh mesh;
    for (U32 i = 0; i < around; ++i)
    {
        // The half circle at +x, from -y to +y, and the middle of the side after it; then the same turned half round
        const bool second = i >= around / 2;
        const U32 step = i % (around / 2);
        const F32 angle = F_PI * (F32)llmin(step, steps) / (F32)steps - F_PI_BY_TWO;
        LLVector3 out(std::cos(angle), std::sin(angle), 0.f);
        LLVector3 centre = bend * out;
        centre.mV[VX] += step > steps ? 0.f : side;
        if (second)
        {
            out = -out;
            centre = -centre;
        }
        for (U32 j = 0; j < wire; ++j)
        {
            const F32 phi = F_TWO_PI * (F32)j / (F32)wire;
            const LLVector3 normal = std::cos(phi) * out + std::sin(phi) * LLVector3::z_axis;
            mesh.normal.push_back(normal);
            mesh.pos.push_back(centre + wire_radius * normal);
            const U16 a = (U16)(i * wire + j);
            const U16 b = (U16)((i + 1) % around * wire + j);
            const U16 c = (U16)((i + 1) % around * wire + (j + 1) % wire);
            const U16 d = (U16)(i * wire + (j + 1) % wire);
            mesh.index.insert(mesh.index.end(), { a, b, c, a, c, d });
        }
    }
    return mesh;
}

fschain::Mesh fschain::hexMesh(U32 detail)
{
    struct Side { F32 out, up; };
    // Across the bar, in half its thickness: a square with its edges taken off, far away just a square
    static const std::vector<Side> NEAR_BAR { { 1.f, -0.6f }, { 1.f, 0.6f }, { 0.6f, 1.f }, { -0.6f, 1.f }, { -1.f, 0.6f }, { -1.f, -0.6f }, { -0.6f, -1.f }, { 0.6f, -1.f } };
    static const std::vector<Side> FAR_BAR { { 1.f, -1.f }, { 1.f, 1.f }, { -1.f, 1.f }, { -1.f, -1.f } };
    const std::vector<Side>& bar = detail < 2 ? NEAR_BAR : FAR_BAR;
    constexpr F32 half = LINK_WIRE / 2.f;
    constexpr F32 end = LINK_LENGTH / 2.f;
    constexpr F32 narrow = 0.34f; // half the width at the ends
    constexpr U32 CORNERS = 6;
    const LLVector3 outline[CORNERS] = { { end, -narrow, 0.f }, { end, narrow, 0.f }, { 0.f, 0.5f, 0.f },
                                         { -end, narrow, 0.f }, { -end, -narrow, 0.f }, { 0.f, -0.5f, 0.f } };
    LLVector3 out[CORNERS]; // of the side after each corner
    for (U32 i = 0; i < CORNERS; ++i)
    {
        out[i] = (outline[(i + 1) % CORNERS] - outline[i]) % LLVector3::z_axis;
        out[i].normalize();
    }
    const auto place = [&](U32 corner, const Side& s)
    {
        const LLVector3& before = out[(corner + CORNERS - 1) % CORNERS];
        const LLVector3 mitre = (before + out[corner]) / (1.f + before * out[corner]);
        return outline[corner] - half * (1.f - s.out) * mitre + half * s.up * LLVector3::z_axis;
    };

    Mesh mesh;
    for (U32 i = 0; i < CORNERS; ++i)
    {
        const U32 next = (i + 1) % CORNERS;
        for (size_t k = 0; k < bar.size(); ++k)
        {
            const auto face = [&](size_t at)
            {
                const Side& from = bar[at % bar.size()];
                const Side& to = bar[(at + 1) % bar.size()];
                LLVector3 n = (to.up - from.up) * out[i] + (from.out - to.out) * LLVector3::z_axis;
                n.normalize();
                return n;
            };
            // A little rounded, as polishing leaves it: a flat mirror this small would show one tone from edge to edge
            const auto towards = [&](size_t neighbour)
            {
                LLVector3 n = 1.4f * face(k) + 0.6f * face(neighbour);
                n.normalize();
                return n;
            };
            const Side& a = bar[k];
            const Side& b = bar[(k + 1) % bar.size()];
            const LLVector3 at_a = towards(k + bar.size() - 1), at_b = towards(k + 1);
            const U16 first = (U16)mesh.pos.size();
            mesh.pos.insert(mesh.pos.end(), { place(i, a), place(next, a), place(next, b), place(i, b) });
            mesh.normal.insert(mesh.normal.end(), { at_a, at_a, at_b, at_b });
            for (U16 v : { 0, 1, 2, 0, 2, 3 })
            {
                mesh.index.push_back(first + v);
            }
        }
    }
    return mesh;
}

bool fschain::midColor(const U8* data, U32 components, U32 pixels, LLColor3& color)
{
    if (!data || (components != 3 && components != 4))
    {
        return false;
    }
    F32 linear[256];
    for (U32 i = 0; i < 256; ++i)
    {
        linear[i] = sRGBtoLinear((F32)i / 255.f);
    }
    F32 weight[256] {}; // by brightness
    LLColor3 sum[256];
    F32 total = 0.f;
    for (U32 i = 0; i < pixels; ++i, data += components)
    {
        const F32 alpha = components == 4 ? (F32)data[3] / 255.f : 1.f;
        const F32 w = alpha * alpha; // the colour of an edge is partly that of what is behind it
        const U32 bright = (54 * data[0] + 183 * data[1] + 19 * data[2]) / 256;
        weight[bright] += w;
        sum[bright] += w * LLColor3(linear[data[0]], linear[data[1]], linear[data[2]]);
        total += w;
    }
    if (total <= 0.f)
    {
        return false;
    }
    const F32 from = 0.25f * total, to = 0.75f * total;
    F32 before = 0.f;
    color.setToBlack();
    for (U32 i = 0; i < 256; ++i)
    {
        const F32 within = llmin(before + weight[i], to) - llmax(before, from);
        if (within > 0.f)
        {
            color += (within / weight[i]) * sum[i];
        }
        before += weight[i];
    }
    color *= 1.f / (to - from);
    return true;
}

fschain::Mesh fschain::ropeMesh(U32 detail)
{
    static constexpr U32 AROUND[] = { 36, 12, 6 };
    static constexpr U32 LONG[] = { 8, 3, 1 };
    const U32 around = AROUND[llmin(detail, 2U)];
    const U32 length = LONG[llmin(detail, 2U)];

    Mesh mesh;
    for (U32 i = 0; i <= length; ++i)
    {
        for (U32 j = 0; j < around; ++j)
        {
            const F32 phi = F_TWO_PI * (F32)j / (F32)around;
            const LLVector3 normal(0.f, std::cos(phi), std::sin(phi));
            mesh.normal.push_back(normal);
            mesh.pos.push_back(LLVector3((F32)i / (F32)length, 0.f, 0.f) + normal);
            if (i < length)
            {
                const U16 a = (U16)(i * around + j);
                const U16 b = (U16)(i * around + (j + 1) % around);
                mesh.index.insert(mesh.index.end(), { a, b, (U16)(b + around), a, (U16)(b + around), (U16)(a + around) });
            }
        }
    }
    return mesh;
}
