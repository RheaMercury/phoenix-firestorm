/**
 * @file fschainmath_test.cpp
 * @brief Tests for the curve, spacing and shapes of particle chains (fschainmath.cpp).
 */

#include "../llviewerprecompiledheaders.h"

#include "../test/lltut.h"

#include "../fschainmath.h"

#include "llpartdata.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <map>
#include <vector>

namespace tut
{
    using namespace fschain;

    // OpenCollar's defaults
    static Stream oc(const LLVector3& to)
    {
        Stream s;
        s.to = to;
        s.accel.set(0.f, 0.f, -1.f);
        s.life = 3.5f;
        return s;
    }

    // One step of LLViewerPartGroup::updateParticles for a target position particle.
    static void viewerStep(const Stream& s, F32 dt, F32& age, LLVector3& pos, LLVector3& vel)
    {
        const F32 remaining = s.life - age;
        const F32 step = llclamp(dt / remaining, 0.f, 0.1f) * 5.f;
        LLVector3 delta = s.to - pos;
        delta /= remaining;
        vel *= 1.f - step;
        vel += step * delta;
        pos += dt * vel;
        pos += 0.5f * dt * dt * s.accel;
        vel += s.accel * dt;
        age += dt;
    }

    static F32 lowest(const std::vector<LLVector3>& path)
    {
        F32 z = F32_MAX;
        for (const LLVector3& p : path) z = llmin(z, p.mV[VZ]);
        return z;
    }

    static F32 lengthOf(const std::vector<LLVector3>& path)
    {
        F32 len = 0.f;
        for (size_t i = 1; i < path.size(); ++i) len += (path[i] - path[i - 1]).length();
        return len;
    }

    // Degrees between two rotations. From the vector part: acos of the dot is noise near zero.
    static F32 degreesBetween(const LLQuaternion& a, const LLQuaternion& b)
    {
        const LLQuaternion d = a * ~b;
        const F32 v = std::sqrt(d.mQ[VX] * d.mQ[VX] + d.mQ[VY] * d.mQ[VY] + d.mQ[VZ] * d.mQ[VZ]);
        return 2.f * std::atan2(v, std::fabs(d.mQ[VW])) * RAD_TO_DEG;
    }

    static void linksOf(const Stream& s, LLVector3& reference, std::vector<Point>& points, std::vector<LLQuaternion>& rot)
    {
        std::vector<LLVector3> path;
        ensure("traced", tracePath(s, path));
        resample(path, 0.03f, false, points);
        carryFrames(points, true, reference, rot);
        ensure_equals("a turn per point", rot.size(), points.size());
    }

    struct fschainmath_data {};
    typedef test_group<fschainmath_data> fschainmath_group;
    typedef fschainmath_group::object fschainmath_object;
    tut::fschainmath_group fschainmath_testgroup("fschainmath");

    template<> template<> void fschainmath_object::test<1>()
    {
        set_test_name("the curve is where the viewer's particles fly");
        const Stream s = oc(LLVector3(3.f, 0.f, -0.3f));
        std::vector<LLVector3> path;
        ensure("traced", tracePath(s, path));
        ensure("fine enough", path.size() > 100);
        for (const F32 fps : { 20.f, 45.f, 144.f })
        {
            F32 age = 0.f;
            LLVector3 pos, vel;
            while (age + 1.f / fps < s.life)
            {
                viewerStep(s, 1.f / fps, age, pos, vel);
                const F32 at = age / s.life * (F32)(path.size() - 1);
                const size_t i = llmin((size_t)at, path.size() - 2);
                const LLVector3 want = lerp(path[i], path[i + 1], at - (F32)i);
                ensure("within 5 cm", (want - pos).length() < 0.05f);
            }
        }
    }

    template<> template<> void fschainmath_object::test<2>()
    {
        set_test_name("starts at the source and ends on the target");
        for (const LLVector3& to : { LLVector3(1.f, 0.f, 0.f), LLVector3(3.f, 0.f, -0.3f), LLVector3(8.f, 0.f, 0.f) })
        {
            std::vector<LLVector3> path;
            ensure("traced", tracePath(oc(to), path));
            ensure("source", path.front() == LLVector3::zero);
            ensure("target", (path.back() - to).length() < 1e-4f);
        }
    }

    template<> template<> void fschainmath_object::test<3>()
    {
        set_test_name("sags as OpenCollar's leash does");
        std::vector<LLVector3> path;
        ensure("traced", tracePath(oc(LLVector3(3.f, 0.f, -0.3f)), path));
        ensure("sag", lowest(path) > -0.78f && lowest(path) < -0.68f);
    }

    template<> template<> void fschainmath_object::test<4>()
    {
        set_test_name("ends in the same place: a slack loop");
        for (const LLVector3& to : { LLVector3(), LLVector3(0.01f, 0.f, 0.f) })
        {
            LLVector3 reference;
            std::vector<Point> points;
            std::vector<LLQuaternion> rot;
            std::vector<LLVector3> path;
            ensure("traced", tracePath(oc(to), path));
            ensure("hangs down", lowest(path) < -0.2f);
            linksOf(oc(to), reference, points, rot);
            ensure("has links", points.size() > 10);
            for (size_t i = 0; i < points.size(); ++i)
            {
                ensure("finite", points[i].pos.isFinite() && rot[i].isFinite());
                ensure("tangent has a direction", std::fabs(points[i].tangent.length() - 1.f) < 1e-3f);
                ensure("near the ends", points[i].pos.length() < 2.f);
            }
        }
    }

    template<> template<> void fschainmath_object::test<5>()
    {
        set_test_name("target linear is straight");
        Stream s = oc(LLVector3(3.f, 1.f, -2.f));
        s.from.set(0.f, 1.f, 0.f);
        s.linear = true;
        std::vector<LLVector3> path;
        ensure("traced", tracePath(s, path));
        const LLVector3 line = s.to - s.from;
        for (const LLVector3& p : path)
        {
            ensure("on the line", ((p - s.from) % line).length() / line.length() < 1e-4f);
        }
        ensure("target", (path.back() - s.to).length() < 1e-4f);
    }

    template<> template<> void fschainmath_object::test<6>()
    {
        set_test_name("nothing to hang a chain on is refused");
        std::vector<LLVector3> path;
        Stream s = oc(LLVector3(3.f, 0.f, 0.f));
        s.life = 0.f;
        ensure("no life", !tracePath(s, path));
        s = oc(LLVector3(std::numeric_limits<F32>::quiet_NaN(), 0.f, 0.f));
        ensure("not a number", !tracePath(s, path));
        s = oc(LLVector3(3.f, 0.f, 0.f));
        s.accel.set(0.f, 0.f, -1000.f);
        ensure("a kilometre of chain", !tracePath(s, path));
        s = oc(LLVector3(150.f, 0.f, 0.f));
        s.linear = true;
        ensure("too long", !tracePath(s, path));
        s = oc(LLVector3());
        s.linear = true;
        ensure("no length", !tracePath(s, path));
        ensure("straight down is fine", tracePath(oc(LLVector3(0.f, 0.f, -3.f)), path));
    }

    template<> template<> void fschainmath_object::test<7>()
    {
        set_test_name("links do not flip when the chain swings through straight down");
        LLVector3 reference;
        LLQuaternion before;
        for (S32 a = -20; a <= 20; ++a)
        {
            const F32 rad = (F32)a * DEG_TO_RAD;
            Stream s = oc(3.f * LLVector3(std::sin(rad), 0.f, -std::cos(rad)));
            s.linear = true;
            std::vector<Point> points;
            std::vector<LLQuaternion> rot;
            linksOf(s, reference, points, rot);
            if (a > -20)
            {
                ensure("the first link barely turns", degreesBetween(rot[0], before) < 3.f);
            }
            before = rot[0];
            const LLQuaternion quarter(F_PI_BY_TWO, LLVector3::x_axis);
            for (size_t i = 1; i < rot.size(); ++i)
            {
                const LLQuaternion want = i % 2 ? quarter * rot[i - 1] : ~quarter * rot[i - 1];
                ensure("a quarter turn from the last", degreesBetween(rot[i], want) < 1.f);
            }
        }
    }

    template<> template<> void fschainmath_object::test<8>()
    {
        set_test_name("a region crossing turns no link");
        LLVector3 reference;
        std::vector<Point> points, moved_points;
        std::vector<LLQuaternion> rot, moved_rot;
        Stream s = oc(LLVector3(3.f, 0.f, -0.3f));
        linksOf(s, reference, points, rot);
        s.from += LLVector3(256.f, 0.f, 0.f);
        s.to += LLVector3(256.f, 0.f, 0.f);
        linksOf(s, reference, moved_points, moved_rot);
        ensure_equals("as many links", moved_rot.size(), rot.size());
        for (size_t i = 0; i < rot.size(); ++i)
        {
            // a position 256 m out is only good to 0.015 mm, which turns a 30 mm step by up to 0.05 degrees
            ensure("same turn", degreesBetween(rot[i], moved_rot[i]) < 0.2f);
        }
    }

    template<> template<> void fschainmath_object::test<9>()
    {
        set_test_name("even spacing, and both kinds of end");
        const Stream s = oc(LLVector3(3.f, 0.f, -0.3f));
        std::vector<LLVector3> path;
        ensure("traced", tracePath(s, path));
        const F32 len = lengthOf(path);
        std::vector<Point> points;
        resample(path, 0.03f, false, points);
        for (size_t i = 1; i < points.size(); ++i)
        {
            ensure("even along the curve", std::fabs(points[i].s - points[i - 1].s - 0.03f) < 1e-5f);
            const F32 apart = (points[i].pos - points[i - 1].pos).length();
            ensure("even in space", apart < 0.0301f && apart > 0.029f);
        }
        ensure("starts at the source", points[0].pos == s.from);
        ensure("reaches the target", std::fabs(points.back().s - len) < 0.016f);
        resample(path, 0.03f, true, points);
        ensure("exactly on the target", (points.back().pos - s.to).length() < 1e-4f);
        ensure("no gap before it", points.back().s - points[points.size() - 2].s < 0.0301f);
    }

    template<> template<> void fschainmath_object::test<10>()
    {
        set_test_name("a longer chain gets its new links at the target");
        std::vector<LLVector3> path;
        std::vector<Point> near_points, far_points;
        Stream s = oc(LLVector3(3.f, 0.f, 0.f));
        s.linear = true;
        ensure("near", tracePath(s, path));
        resample(path, 0.03f, false, near_points);
        s.to.set(3.5f, 0.f, 0.f);
        ensure("far", tracePath(s, path));
        resample(path, 0.03f, false, far_points);
        ensure("more links", far_points.size() > near_points.size());
        for (size_t i = 0; i < 100; ++i)
        {
            ensure("the others stay", (far_points[i].pos - near_points[i].pos).length() < 1e-4f);
        }
    }

    template<> template<> void fschainmath_object::test<11>()
    {
        set_test_name("the nearest chains get the links there are");
        std::vector<bool> got = allot(std::vector<U32>(45, 240), std::vector<bool>(45, true));
        ensure_equals("an answer each", got.size(), (size_t)45);
        for (size_t i = 0; i < got.size(); ++i) ensure_equals("first 41", (bool)got[i], i < 41);

        got = allot({ 1201, 10 }, { true, false });
        ensure("too long for one chain", !got[0] && got[1]);

        got = allot({ 1200, 1200, 1200, 1200, 1200, 1200, 1200, 1200, 600, 200 }, std::vector<bool>(10, true));
        ensure("does not fit", !got[8]);
        ensure("a shorter one still does", got[9]);
    }

    template<> template<> void fschainmath_object::test<12>()
    {
        set_test_name("size on screen");
        ensure("too thin", !bigEnough(0.9f, false));
        ensure("stays until thinner", bigEnough(0.9f, true));
        ensure("then goes", !bigEnough(0.75f, true));
        ensure("thick enough", bigEnough(1.f, false));
        ensure_equals("close", detailFor(24.f), 0U);
        ensure_equals("nearer", detailFor(23.9f), 1U);
        ensure_equals("middle", detailFor(8.f), 1U);
        ensure_equals("far", detailFor(7.9f), 2U);
    }

    template<> template<> void fschainmath_object::test<13>()
    {
        set_test_name("a clean link at every level of detail");
        for (U32 detail = 0; detail < 3; ++detail)
        {
            const Mesh m = linkMesh(detail);
            ensure("has triangles", !m.index.empty() && m.index.size() % 3 == 0);
            ensure_equals("a normal each", m.normal.size(), m.pos.size());
            std::map<std::pair<U16, U16>, S32> edges;
            F32 longest = 0.f;
            for (size_t v = 0; v < m.pos.size(); ++v)
            {
                const LLVector3& p = m.pos[v];
                longest = llmax(longest, p.mV[VX]);
                ensure("inside its box", std::fabs(p.mV[VX]) < 0.7001f && std::fabs(p.mV[VY]) < 0.5001f && std::fabs(p.mV[VZ]) < 0.1001f);
                ensure("unit normal", std::fabs(m.normal[v].length() - 1.f) < 1e-4f);
                // the wire's centre line: two half circles of radius 0.4 joined by straight sides
                LLVector3 centre(llclamp(p.mV[VX], -0.2f, 0.2f), 0.f, 0.f);
                LLVector3 out(p.mV[VX] - centre.mV[VX], p.mV[VY], 0.f);
                out.normalize();
                centre += 0.4f * out;
                ensure("on the wire", std::fabs((p - centre).length() - 0.1f) < 1e-3f);
                ensure("normal points out", ((p - centre) * m.normal[v]) > 0.0999f);
            }
            ensure("as long as it says", std::fabs(longest - LINK_LENGTH / 2.f) < 1e-3f);
            for (size_t t = 0; t < m.index.size(); t += 3)
            {
                const LLVector3 p[3] = { m.pos[m.index[t]], m.pos[m.index[t + 1]], m.pos[m.index[t + 2]] };
                const LLVector3 face = (p[1] - p[0]) % (p[2] - p[0]);
                ensure("faces out", face * m.normal[m.index[t]] > 0.f);
                for (S32 k = 0; k < 3; ++k)
                {
                    const LLVector3 a = p[(k + 1) % 3] - p[k];
                    const LLVector3 b = p[(k + 2) % 3] - p[k];
                    ensure("no sliver", std::acos(a * b / (a.length() * b.length())) * RAD_TO_DEG > 10.f);
                    const U16 i = m.index[t + k], j = m.index[t + (k + 1) % 3];
                    ++edges[{ i, j }];
                }
            }
            for (const auto& [edge, count] : edges)
            {
                ensure_equals("one triangle each way", count, 1);
                ensure("closed", edges.count({ edge.second, edge.first }) == 1);
            }
        }
    }

    template<> template<> void fschainmath_object::test<14>()
    {
        set_test_name("neighbouring links touch inside each other");
        const F32 inside_end = LINK_LENGTH / 2.f - LINK_WIRE;
        ensure("touch", std::fabs(inside_end - (LINK_PITCH - inside_end)) < 1e-6f);
    }

    template<> template<> void fschainmath_object::test<15>()
    {
        set_test_name("average velocity at birth");
        const LLQuaternion none;
        ensure("drop", meanVelocity(LLPartSysData::LL_PART_SRC_PATTERN_DROP, 0.f, 0.f, 1.f, 3.f, true, none).isExactlyZero());
        ensure("explode", meanVelocity(LLPartSysData::LL_PART_SRC_PATTERN_EXPLODE, 0.f, 0.f, 1.f, 3.f, true, none).isExactlyZero());
        const LLVector3 up = meanVelocity(LLPartSysData::LL_PART_SRC_PATTERN_ANGLE, 0.f, 0.f, 1.f, 3.f, true, none);
        ensure("angle", (up - LLVector3(0.f, 0.f, 2.f)).length() < 1e-5f);
        const LLVector3 side = meanVelocity(LLPartSysData::LL_PART_SRC_PATTERN_ANGLE_CONE, 0.f, 0.f, 1.f, 3.f, true,
                                            LLQuaternion(F_PI_BY_TWO, LLVector3::y_axis));
        ensure("turned with the source", (side - LLVector3(2.f, 0.f, 0.f)).length() < 1e-5f);
    }

    template<> template<> void fschainmath_object::test<16>()
    {
        set_test_name("a rope tube is one unit long and faces out");
        for (U32 detail = 0; detail < 3; ++detail)
        {
            const Mesh m = ropeMesh(detail);
            ensure("has triangles", !m.index.empty());
            for (size_t t = 0; t < m.index.size(); t += 3)
            {
                const LLVector3& a = m.pos[m.index[t]];
                const LLVector3 face = (m.pos[m.index[t + 1]] - a) % (m.pos[m.index[t + 2]] - a);
                ensure("faces out", face * m.normal[m.index[t]] > 0.f);
                ensure("along x", a.mV[VX] >= 0.f && a.mV[VX] <= 1.f);
                ensure("round", std::fabs(LLVector3(0.f, a.mV[VY], a.mV[VZ]).length() - 1.f) < 1e-4f);
            }
        }
    }

    template<> template<> void fschainmath_object::test<17>()
    {
        set_test_name("a close link looks round");
        const Mesh m = linkMesh(0);
        F32 off = 0.f; // how far the middle of an edge lies inside the round wire, in link widths
        for (size_t t = 0; t < m.index.size(); t += 3)
        {
            // along the chain in every first triangle, round the wire in every second: not the diagonals
            const LLVector3 p = 0.5f * (m.pos[m.index[t]] + m.pos[m.index[t % 2 ? t + 2 : t + 1]]);
            LLVector3 centre(llclamp(p.mV[VX], -0.2f, 0.2f), 0.f, 0.f);
            LLVector3 out(p.mV[VX] - centre.mV[VX], p.mV[VY], 0.f);
            out.normalize();
            centre += 0.4f * out;
            off = llmax(off, 0.1f - (p - centre).length());
        }
        ensure("round to a third of a percent", off < 0.003f);
    }

    template<> template<> void fschainmath_object::test<18>()
    {
        set_test_name("a click meets the chain it is on");
        const std::vector<LLVector3> path { { 5.f, -1.f, 0.f }, { 5.f, 1.f, 0.f }, { 9.f, 1.f, 0.f } };
        const LLVector3 eye;
        F32 distance = 0.f;
        ensure("on it, between two points", rayMeets(eye, LLVector3(20.f, 0.f, 0.f), path, 0.05f, 0.f, distance));
        ensure("at its distance", std::fabs(distance - 5.f) < 1e-4f);
        ensure("on its edge", rayMeets(eye, LLVector3(20.f, 0.f, 0.16f), path, 0.05f, 0.f, distance));
        ensure("above it", !rayMeets(eye, LLVector3(20.f, 0.f, 0.4f), path, 0.05f, 0.f, distance));
        ensure("above a thin one, near enough to click", rayMeets(eye, LLVector3(20.f, 0.f, 0.4f), path, 0.05f, 0.03f, distance));
        ensure("past its end", !rayMeets(eye, LLVector3(20.f, -5.f, 0.f), path, 0.05f, 0.f, distance));
        ensure("behind what was clicked", !rayMeets(eye, LLVector3(4.f, 0.f, 0.f), path, 0.05f, 0.f, distance));
        ensure("behind the camera", !rayMeets(eye, LLVector3(-20.f, 0.f, 0.f), path, 0.05f, 0.f, distance));
        ensure("the nearest of two places", rayMeets(eye, LLVector3(18.f, 3.6f, 0.f), path, 0.05f, 0.03f, distance) && distance < 5.3f);
        ensure("no chain", !rayMeets(eye, LLVector3(20.f, 0.f, 0.f), {}, 0.05f, 0.f, distance));
    }

    template<> template<> void fschainmath_object::test<19>()
    {
        set_test_name("a link more or less does not make a chain blink");
        for (U32 rest : { 0U, 9000U }) // the limit of one chain, and that of all
        {
            std::vector<U32> counts(rest / 1000, 1000);
            std::vector<bool> shown(counts.size(), true);
            counts.push_back(0);
            shown.push_back(true);
            U32 switches = 0;
            for (U32 frame = 0; frame < 20; ++frame)
            {
                counts.back() = (rest ? 1000 : 1200) + frame % 2;
                const std::vector<bool> got = allot(counts, shown);
                switches += got.back() != shown.back();
                shown = got;
            }
            ensure("switched once at most", switches <= 1);
            counts.back() = 800;
            ensure("back when there is room", allot(counts, shown).back());
        }
    }

    template<> template<> void fschainmath_object::test<20>()
    {
        set_test_name("a clean hexagonal link at every level of detail");
        for (U32 detail = 0; detail < 3; ++detail)
        {
            const Mesh m = hexMesh(detail);
            ensure("has triangles", !m.index.empty() && m.index.size() % 3 == 0);
            ensure_equals("a normal each", m.normal.size(), m.pos.size());
            typedef std::array<S32, 3> place_t; // flat faces share no vertices, so edges are matched by place
            const auto at = [&](U16 v) { return place_t{ ll_round(m.pos[v].mV[VX] * 1e4f), ll_round(m.pos[v].mV[VY] * 1e4f), ll_round(m.pos[v].mV[VZ] * 1e4f) }; };
            std::map<std::pair<place_t, place_t>, S32> edges;
            LLVector3 most;
            for (const LLVector3& p : m.pos)
            {
                for (S32 k = 0; k < 3; ++k) most.mV[k] = llmax(most.mV[k], std::fabs(p.mV[k]));
            }
            ensure("as big as it says", (most - LLVector3(LINK_LENGTH / 2.f, 0.5f, LINK_WIRE / 2.f)).length() < 1e-4f);
            for (size_t t = 0; t < m.index.size(); t += 3)
            {
                const LLVector3 p[3] = { m.pos[m.index[t]], m.pos[m.index[t + 1]], m.pos[m.index[t + 2]] };
                LLVector3 face = (p[1] - p[0]) % (p[2] - p[0]);
                face.normalize();
                for (S32 k = 0; k < 3; ++k)
                {
                    ensure("faces out, hardly rounded", face * m.normal[m.index[t + k]] > 0.9f);
                    ensure("unit normal", std::fabs(m.normal[m.index[t + k]].length() - 1.f) < 1e-4f);
                    ++edges[{ at(m.index[t + k]), at(m.index[t + (k + 1) % 3]) }];
                }
                // Where the next link, turned a quarter, passes through this one's end
                const LLVector3 middle = (p[0] + p[1] + p[2]) / 3.f;
                ensure("room for the next link", std::fabs(middle.mV[VX]) > LINK_LENGTH / 2.f - LINK_WIRE - 1e-4f || std::fabs(middle.mV[VY]) > LINK_WIRE / 2.f);
            }
            for (const auto& [edge, count] : edges)
            {
                ensure_equals("one triangle each way", count, 1);
                ensure("closed", edges.count({ edge.second, edge.first }) == 1);
            }
        }
    }

    template<> template<> void fschainmath_object::test<21>()
    {
        set_test_name("the colour a texture's chain is made of");
        LLColor3 color;
        // A black chain: more than half black, a white glint, and a clear red background
        std::vector<U8> pixels;
        const auto add = [&](U32 count, U8 r, U8 g, U8 b, U8 a) { while (count--) pixels.insert(pixels.end(), { r, g, b, a }); };
        add(80, 0, 0, 0, 255);
        add(20, 255, 255, 255, 255);
        add(300, 255, 0, 0, 0);
        ensure("read", midColor(pixels.data(), 4, 400, color));
        ensure("black, not grey or red", color.mV[VRED] < 0.001f && color.mV[VGREEN] < 0.001f && color.mV[VBLUE] < 0.001f);

        // Gold with dark and light parts
        pixels.clear();
        add(20, 10, 8, 2, 255);
        add(60, 188, 160, 90, 255);
        add(20, 255, 250, 240, 255);
        ensure("read", midColor(pixels.data(), 4, 100, color));
        ensure("gold, linear", std::fabs(color.mV[VRED] - 0.503f) < 0.01f && std::fabs(color.mV[VGREEN] - 0.352f) < 0.01f &&
                                   std::fabs(color.mV[VBLUE] - 0.102f) < 0.01f);

        const U8 rgb[] = { 255, 0, 0, 255, 0, 0 };
        ensure("without alpha", midColor(rgb, 3, 2, color) && color.mV[VRED] > 0.99f && color.mV[VGREEN] < 0.01f);

        pixels.assign(40, 0);
        ensure("nothing to see", !midColor(pixels.data(), 4, 10, color));
        ensure("not a colour picture", !midColor(pixels.data(), 1, 10, color));
    }
}
