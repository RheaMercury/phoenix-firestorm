/**
 * @file fsweathermath_test.cpp
 * @brief Tests for the weather wind, fall speed and shelter math (fsweathermath.cpp).
 */

#include "../llviewerprecompiledheaders.h"

#include "../test/lltut.h"

#include "../fsweathermath.h"

#include <cmath>
#include <algorithm>
#include <limits>
#include <vector>
#include <set>
#include <string>

namespace tut
{
    static void ensure_near(const char* msg, F32 actual, F32 expected, F32 tol)
    {
        ensure(msg, std::fabs(actual - expected) <= tol);
    }

    struct fsweathermath_data {};
    typedef test_group<fsweathermath_data, 140> fsweathermath_group;
    typedef fsweathermath_group::object fsweathermath_object;
    tut::fsweathermath_group fsweathermath_testgroup("fsweathermath");

    template<> template<> void fsweathermath_object::test<1>()
    {
        set_test_name("wind stays between lull and gust");
        fsweather::WindParams p{0.1f, 0.35f, true};
        fsweather::WindState s;
        const F32 lo = 18.f * std::pow(0.1f, 1.5f) - 1e-3f;
        const F32 hi = 18.f * std::pow(0.35f, 1.5f) + 1e-3f;
        for (int i = 0; i < 10000; ++i)
        {
            fsweather::advanceWind(s, p, 0.05f, 1.f);
            const F32 v = s.velocity.length();
            ensure("speed in range", v >= lo && v <= hi);
        }
    }

    template<> template<> void fsweathermath_object::test<2>()
    {
        set_test_name("drift never jumps");
        fsweather::WindParams p{0.1f, 0.35f, false};
        fsweather::WindState s;
        for (int i = 0; i < 10000; ++i)
        {
            const LLVector2 before = s.drift;
            fsweather::advanceWind(s, p, 0.05f, (i / 500) * 0.7f);
            ensure("no jump", (s.drift - before).length() <= s.velocity.length() * 0.05f + 1e-4f);
        }
    }

    template<> template<> void fsweathermath_object::test<3>()
    {
        set_test_name("dt is capped at a second");
        fsweather::WindParams p{0.1f, 0.35f, true};
        fsweather::WindState a, b;
        fsweather::advanceWind(a, p, 30.f, 0.5f);
        fsweather::advanceWind(b, p, 1.f, 0.5f);
        ensure("same drift", (a.drift - b.drift).length() <= 1e-5f);
    }

    template<> template<> void fsweathermath_object::test<4>()
    {
        set_test_name("west wind blows east");
        const LLVector2 w = fsweather::windDirFromCompass(270.f);
        ensure_near("w.x", w.mV[VX], 1.f, 1e-5f);
        ensure_near("w.y", w.mV[VY], 0.f, 1e-5f);
        const LLVector2 n = fsweather::windDirFromCompass(0.f);
        ensure_near("n.x", n.mV[VX], 0.f, 1e-5f);
        ensure_near("n.y", n.mV[VY], -1.f, 1e-5f);
    }

    template<> template<> void fsweathermath_object::test<5>()
    {
        set_test_name("centre follows a metre at a time");
        const F32 texel = 0.15625f;
        const LLVector2 prev(10.f, 10.f);
        const LLVector2 near_cam(10.9f, 10.f);
        const LLVector2 far_cam(11.1f, 10.f);
        const LLVector2 kept = fsweather::shelterCentre(prev, near_cam, texel);
        ensure_near("kept x", kept.mV[VX], 10.f, 0.f);
        ensure_near("kept y", kept.mV[VY], 10.f, 0.f);
        const LLVector2 moved = fsweather::shelterCentre(prev, far_cam, texel);
        ensure_near("moved x", moved.mV[VX], 11.1f, texel * 0.5f + 1e-4f);
        ensure_near("on grid x", (F32)std::fmod(moved.mV[VX], texel), 0.f, 1e-6f);
        ensure_near("on grid y", (F32)std::fmod(moved.mV[VY], texel), 0.f, 1e-6f);
    }

    template<> template<> void fsweathermath_object::test<6>()
    {
        set_test_name("centre after a big jump");
        const F32 texel = 0.15625f;
        const LLVector2 c = fsweather::shelterCentre(LLVector2(0.f, 0.f), LLVector2(500.f, -300.3f), texel);
        ensure_near("x", c.mV[VX], 500.f, texel * 0.5f + 1e-4f);
        ensure_near("y", c.mV[VY], -300.3f, texel * 0.5f + 1e-4f);
    }

    template<> template<> void fsweathermath_object::test<7>()
    {
        set_test_name("cover rule");
        ensure("opaque", fsweather::shelterCountsBlended(0.5f, false, 0.f));
        ensure("faint", !fsweather::shelterCountsBlended(0.2f, false, 0.f));
        ensure("fullbright", !fsweather::shelterCountsBlended(0.9f, true, 0.f));
        ensure("glow", !fsweather::shelterCountsBlended(0.9f, false, 0.1f));
    }

    template<> template<> void fsweathermath_object::test<8>()
    {
        set_test_name("fall speed");
        ensure_near("2mm", fsweather::rainFallSpeed(2.f), 6.55f, 0.05f);
        ensure_near("6mm", fsweather::rainFallSpeed(6.f), 9.37f, 0.05f);
    }

    template<> template<> void fsweathermath_object::test<9>()
    {
        set_test_name("slanted shelter");
        // 40 m grid at 0.25 m texels. Room footprint x,y in [15,25): topmost surface 3 m (roof over walls).
        fsweather::HeightGrid g;
        g.origin = LLVector2(0.f, 0.f);
        g.texel = 0.25f;
        g.size = 160;
        g.top.assign(g.size * g.size, 0.f);
        for (S32 iy = 60; iy < 100; ++iy)
            for (S32 ix = 60; ix < 100; ++ix)
                g.top[iy * g.size + ix] = 3.f;
        const LLVector2 west_wind = fsweather::windDirFromCompass(270.f);

        ensure("open ground", !fsweather::shelteredSlanted(g, LLVector3(2.f, 20.f, 0.1f), west_wind, 1.f, false));
        ensure("room centre", fsweather::shelteredSlanted(g, LLVector3(20.f, 20.f, 0.1f), west_wind, 1.f, false));
        ensure("upwind wall inside", fsweather::shelteredSlanted(g, LLVector3(15.3f, 20.f, 0.1f), west_wind, 1.f, false));
        ensure("3 m in", fsweather::shelteredSlanted(g, LLVector3(18.f, 20.f, 0.1f), west_wind, 1.f, false));
        ensure("near ceiling, light wind", fsweather::shelteredSlanted(g, LLVector3(20.f, 20.f, 2.5f), west_wind, 0.2f, true));

        // 20 degree hillside rising to the west, calm air (slope 0): only the column above counts.
        fsweather::HeightGrid h;
        h.origin = LLVector2(0.f, 0.f);
        h.texel = 0.25f;
        h.size = 160;
        h.top.resize(h.size * h.size);
        for (S32 iy = 0; iy < h.size; ++iy)
            for (S32 ix = 0; ix < h.size; ++ix)
                h.top[iy * h.size + ix] = 0.364f * (40.f - (ix + 0.5f) * 0.25f);
        const F32 gz = 0.364f * (40.f - 30.f);
        ensure("hillside", !fsweather::shelteredSlanted(h, LLVector3(30.f, 20.f, gz + 0.1f), west_wind, 0.f, false));
    }

    static fsweather::HeightGrid flatGrid()
    {
        fsweather::HeightGrid g;
        g.origin = LLVector2(0.f, 0.f);
        g.texel = 0.25f;
        g.size = 160;
        g.top.assign(g.size * g.size, 0.f);
        return g;
    }

    static void fillBox(fsweather::HeightGrid& g, F32 x0, F32 x1, F32 y0, F32 y1, F32 z)
    {
        for (S32 iy = (S32)(y0 / g.texel); iy < (S32)(y1 / g.texel); ++iy)
            for (S32 ix = (S32)(x0 / g.texel); ix < (S32)(x1 / g.texel); ++ix)
                g.top[iy * g.size + ix] = z;
    }

    static fsweather::HeightGrid hillGrid(F32 degrees)
    {
        fsweather::HeightGrid g = flatGrid();
        const F32 t = std::tan(degrees * 0.0174533f);
        for (S32 iy = 0; iy < g.size; ++iy)
            for (S32 ix = 0; ix < g.size; ++ix)
                g.top[iy * g.size + ix] = t * (40.f - (ix + 0.5f) * 0.25f);
        return g;
    }

    template<> template<> void fsweathermath_object::test<10>()
    {
        set_test_name("wind slope");
        ensure_near("rain 1", fsweather::windSlope(6.5f, false), 1.f, 1e-5f);
        ensure_near("rain cap", fsweather::windSlope(100.f, false), 2.75f, 1e-5f);
        ensure_near("snow divides by 1", fsweather::windSlope(2.f, true), 2.f, 1e-5f);
        ensure_near("snow cap", fsweather::windSlope(100.f, true), 5.5f, 1e-5f);
    }

    template<> template<> void fsweathermath_object::test<11>()
    {
        set_test_name("hillside upwind is open");
        const LLVector2 w = fsweather::windDirFromCompass(270.f);
        const F32 gz20 = 0.36397f * 10.f;
        ensure("20 deg, slope 1", !fsweather::shelteredSlanted(hillGrid(20.f), LLVector3(30.f, 20.f, gz20 + 0.1f), w, 1.f, false));
        const F32 gz15 = 0.26795f * 10.f;
        ensure("15 deg, slope 2.75", !fsweather::shelteredSlanted(hillGrid(15.f), LLVector3(30.f, 20.f, gz15 + 0.1f), w, 2.75f, false));
    }

    template<> template<> void fsweathermath_object::test<12>()
    {
        set_test_name("thin wall between samples");
        fsweather::HeightGrid g = flatGrid();
        fillBox(g, 18.f, 18.25f, 10.f, 30.f, 4.f);
        const LLVector2 w = fsweather::windDirFromCompass(270.f);
        ensure("behind wall", fsweather::shelteredSlanted(g, LLVector3(20.f, 20.f, 0.1f), w, 1.f, false));
    }

    template<> template<> void fsweathermath_object::test<13>()
    {
        set_test_name("closed room stays dry at its upwind wall");
        // Roof over walls: the map cannot tell a wall under the eave from a doorway, so every covered point is dry.
        fsweather::HeightGrid g = flatGrid();
        fillBox(g, 15.f, 25.f, 15.f, 25.f, 3.f);
        const LLVector2 w = fsweather::windDirFromCompass(270.f);
        for (bool snow : {false, true})
        {
            for (F32 slope : {0.2f, 1.f, 2.75f, 5.5f})
            {
                for (F32 z : {0.1f, 1.5f, 2.9f})
                {
                    ensure("just inside the upwind wall", fsweather::shelteredSlanted(g, LLVector3(15.1f, 20.f, z), w, slope, snow));
                    ensure("0.5 m in", fsweather::shelteredSlanted(g, LLVector3(15.5f, 20.f, z), w, slope, snow));
                    ensure("3 m in", fsweather::shelteredSlanted(g, LLVector3(18.f, 20.f, z), w, slope, snow));
                }
                ensure("outside the upwind wall", !fsweather::shelteredSlanted(g, LLVector3(14.5f, 20.f, 0.1f), w, slope, snow));
            }
        }
    }

    template<> template<> void fsweathermath_object::test<14>()
    {
        set_test_name("snow reaches 12 m, rain does not");
        fsweather::HeightGrid g = flatGrid();
        fillBox(g, 17.5f, 18.5f, 10.f, 30.f, 20.f);
        const LLVector2 w = fsweather::windDirFromCompass(270.f);
        ensure("snow sheltered", fsweather::shelteredSlanted(g, LLVector3(30.f, 20.f, 0.1f), w, 5.5f, true));
        ensure("rain open", !fsweather::shelteredSlanted(g, LLVector3(30.f, 20.f, 0.1f), w, 2.75f, false));
    }

    template<> template<> void fsweathermath_object::test<15>()
    {
        set_test_name("heading turns the short way");
        fsweather::WindParams p{0.1f, 0.35f, false};
        fsweather::WindState s;
        s.heading_rad = 3.1f;
        fsweather::advanceWind(s, p, 1.f, -3.1f);
        const F32 d = std::fabs(s.heading_rad - 3.1f);
        ensure("small turn", std::min(d, 6.2831853f - d) < 0.3f);
        ensure("did not cross zero", std::fabs(s.heading_rad) > 3.0f);
    }

    template<> template<> void fsweathermath_object::test<16>()
    {
        set_test_name("drift wrap keeps the box phase");
        const LLVector2 d(123456.7f, -98765.4f);
        const LLVector2 w = fsweather::wrapDrift(d, fsweather::DRIFT_PERIOD_M);
        ensure("bounded", std::fabs(w.mV[VX]) < fsweather::DRIFT_PERIOD_M && std::fabs(w.mV[VY]) < fsweather::DRIFT_PERIOD_M);
        for (int a = 0; a < 2; ++a)
        {
            const F64 diff = std::fmod((F64)d.mV[a] - (F64)w.mV[a], 44.0);
            ensure("phase kept", std::fabs(diff) < 1e-3 || std::fabs(std::fabs(diff) - 44.0) < 1e-3);
        }
    }

    template<> template<> void fsweathermath_object::test<17>()
    {
        set_test_name("wet fills in rain");
        fsweather::GroundState g;
        for (int i = 0; i < 30; ++i) fsweather::advanceGround(g, 1.f, true, 0.8f);
        ensure("wet", g.wet >= 0.95f * 0.8f);
    }

    template<> template<> void fsweathermath_object::test<18>()
    {
        set_test_name("wet dries");
        fsweather::GroundState g;
        g.wet = 0.8f;
        for (int i = 0; i < 360; ++i) fsweather::advanceGround(g, 1.f, false, 0.f);
        ensure("dry", g.wet <= 0.05f);
    }

    template<> template<> void fsweathermath_object::test<19>()
    {
        set_test_name("puddles fill slower");
        fsweather::GroundState g;
        for (int i = 0; i < 10; ++i) fsweather::advanceGround(g, 1.f, true, 1.f);
        ensure("puddle < wet", g.puddle < g.wet);
        g.wet = g.puddle = 1.f;
        for (int i = 0; i < 360; ++i) fsweather::advanceGround(g, 1.f, false, 0.f);
        ensure("puddle gone", g.puddle <= 0.1f);
    }

    template<> template<> void fsweathermath_object::test<20>()
    {
        set_test_name("dt capped");
        fsweather::GroundState a, b;
        fsweather::advanceGround(a, 30.f, true, 1.f);
        fsweather::advanceGround(b, 1.f, true, 1.f);
        ensure_near("wet", a.wet, b.wet, 1e-6f);
        ensure_near("puddle", a.puddle, b.puddle, 1e-6f);
    }

    template<> template<> void fsweathermath_object::test<21>()
    {
        set_test_name("rain then snow");
        fsweather::GroundState g;
        for (int i = 0; i < 60; ++i) fsweather::advanceGround(g, 1.f, true, 1.f);
        const fsweather::GroundState wet = g;
        for (int i = 0; i < 60; ++i) fsweather::advanceGround(g, 1.f, false, 1.f);
        ensure("wet fell", g.wet < wet.wet);
        ensure("puddle fell", g.puddle < wet.puddle);
        fsweather::GroundState z;
        for (int i = 0; i < 60; ++i) fsweather::advanceGround(z, 1.f, false, 1.f);
        ensure_near("stays 0 wet", z.wet, 0.f, 0.f);
        ensure_near("stays 0 puddle", z.puddle, 0.f, 0.f);
    }

    template<> template<> void fsweathermath_object::test<22>()
    {
        set_test_name("puddle threshold");
        ensure_near("0", fsweather::puddleThreshold(0.f), 0.78f, 1e-4f);
        ensure_near("1", fsweather::puddleThreshold(1.f), 0.53f, 1e-4f);
        F32 prev = fsweather::puddleThreshold(0.f);
        for (int i = 1; i <= 10; ++i)
        {
            const F32 t = fsweather::puddleThreshold(i * 0.1f);
            ensure("monotonic", t <= prev);
            prev = t;
        }
    }

    template<> template<> void fsweathermath_object::test<23>()
    {
        set_test_name("advanceGround ignores NaN dt");
        fsweather::GroundState g;
        for (int i = 0; i < 30; ++i) fsweather::advanceGround(g, 1.f, true, 1.f);
        const fsweather::GroundState before = g;
        fsweather::advanceGround(g, std::numeric_limits<F32>::quiet_NaN(), true, 1.f);
        ensure_near("wet", g.wet, before.wet, 0.f);
        ensure_near("puddle", g.puddle, before.puddle, 0.f);
    }

    // <FS:Trish> Weather: lying snow
    template<> template<> void fsweathermath_object::test<24>()
    {
        set_test_name("snow builds");
        F32 l = 0.f;
        for (int i = 0; i < 200; ++i) fsweather::advanceSnow(l, 1.f, true, false, 1.f); // tau 200 s: 0.63
        ensure("built", l >= 0.6f);
    }

    template<> template<> void fsweathermath_object::test<25>()
    {
        set_test_name("no melt while snowing");
        F32 l = 0.5f;
        for (int i = 0; i < 100; ++i)
        {
            const F32 before = l;
            fsweather::advanceSnow(l, 1.f, true, false, 0.1f);
            ensure("not lower", l >= before);
        }
    }

    template<> template<> void fsweathermath_object::test<26>()
    {
        set_test_name("snow melts dry");
        F32 l = 1.f;
        for (int i = 0; i < 2400; ++i) fsweather::advanceSnow(l, 1.f, false, false, 0.f);
        ensure("gone", l <= 0.1f);
    }

    template<> template<> void fsweathermath_object::test<27>()
    {
        set_test_name("rain melts fast");
        F32 l = 1.f;
        for (int i = 0; i < 300; ++i) fsweather::advanceSnow(l, 1.f, false, true, 1.f);
        ensure("gone", l <= 0.1f);
    }

    template<> template<> void fsweathermath_object::test<28>()
    {
        set_test_name("snow dt ignored");
        F32 l = 0.4f;
        fsweather::advanceSnow(l, std::numeric_limits<F32>::quiet_NaN(), true, false, 1.f);
        ensure_near("nan", l, 0.4f, 0.f);
        fsweather::advanceSnow(l, 0.f, true, false, 1.f);
        ensure_near("zero", l, 0.4f, 0.f);
        F32 a = 0.f, b = 0.f;
        fsweather::advanceSnow(a, 30.f, true, false, 1.f);
        fsweather::advanceSnow(b, 1.f, true, false, 1.f);
        ensure_near("capped", a, b, 1e-6f);
    }

    template<> template<> void fsweathermath_object::test<29>()
    {
        set_test_name("share");
        ensure_near("lee 0", fsweather::snowShare(0.f), 1.f, 1e-6f);
        ensure_near("negative", fsweather::snowShare(-3.f), 1.f, 1e-6f);
        ensure_near("lee 1", fsweather::snowShare(1.f), 0.f, 1e-6f);
        F32 prev = 1.f;
        for (int i = 1; i <= 20; ++i)
        {
            const F32 s = fsweather::snowShare(i * 0.05f);
            ensure("monotonic", s <= prev);
            prev = s;
        }
        ensure_near("new cell: the general level", fsweather::snowNewCell(0.5f), 0.5f, 1e-6f);
    }

    template<> template<> void fsweathermath_object::test<30>()
    {
        set_test_name("cell step");
        F32 d = 0.8f;
        F32 rise = 0.f;
        {
            F32 u = 0.f;
            for (int i = 0; i < 100; ++i) u = fsweather::snowCellStep(u, 0.6f, 1.f, 1.f, true, false);
            rise = u; // 0 to 0.6 over 100 s
        }
        for (int i = 0; i < 100; ++i)
        {
            const F32 n = fsweather::snowCellStep(d, 0.2f, 1.f, 1.f, true, false);
            ensure("a lee thins while it snows", n < d && n >= 0.2f);
            d = n;
        }
        ensure("a lee thins slower than the cover grows", 0.8f - d < 0.5f * rise);
        for (int i = 0; i < 20000; ++i) d = fsweather::snowCellStep(d, 0.2f, 1.f, 1.f, true, false);
        ensure_near("a lee reaches its share", d, 0.2f, 0.01f);
        d = 0.f;
        for (int i = 0; i < 3000; ++i) d = fsweather::snowCellStep(d, 0.6f, 1.f, 1.f, true, false);
        ensure_near("reaches share", d, 0.6f, 0.01f);
        d = 0.6f;
        for (int i = 0; i < 300; ++i) d = fsweather::snowCellStep(d, 0.6f, 1.f, 0.f, false, true);
        ensure("melts in rain", d <= 0.06f);
    }

    template<> template<> void fsweathermath_object::test<31>()
    {
        set_test_name("surface changed");
        ensure("0.31", fsweather::snowSurfaceChanged(1.f, 1.31f));
        ensure("0.29", !fsweather::snowSurfaceChanged(1.f, 1.29f));
        ensure("down", fsweather::snowSurfaceChanged(1.f, 0.69f));
    }

    template<> template<> void fsweathermath_object::test<32>()
    {
        set_test_name("reached height: wall reach");
        fsweather::HeightGrid g;
        g.origin = LLVector2(0.f, 0.f);
        g.texel = 0.25f;
        g.size = 400;
        g.top.assign((size_t)g.size * g.size, 0.f);
        const LLVector2 wind(1.f, 0.f);
        const LLVector2 p(50.f, 50.f);
        ensure_near("flat", fsweather::reachedHeight(g, p, wind, 1.f, false), 0.f, 1e-4f);
        // 2 m wall one metre upwind
        for (S32 iy = 0; iy < g.size; ++iy) g.top[(size_t)iy * g.size + (S32)(49.f / g.texel)] = 2.f;
        ensure_near("wall", fsweather::reachedHeight(g, p, wind, 1.f, false), 1.f, 0.3f);
        ensure_near("calm", fsweather::reachedHeight(g, p, wind, 0.f, false), 0.f, 1e-4f);
        // own surface is the floor, and no surface stays the sentinel
        ensure_near("own surface", fsweather::reachedHeight(g, LLVector2(50.f, 50.f), wind, 5.f, false), 2.f - 1.f / 5.f, 0.3f);
        ensure("outside", fsweather::reachedHeight(g, LLVector2(-50.f, 0.f), wind, 1.f, false) <= -1e8f);
        // own surface higher than anything upwind reaches
        g.top[(size_t)(50.f / g.texel) * g.size + (S32)(50.f / g.texel)] = 5.f;
        ensure_near("own higher", fsweather::reachedHeight(g, p, wind, 1.f, false), 5.f, 1e-4f);
    }

    template<> template<> void fsweathermath_object::test<33>()
    {
        set_test_name("reached height: no surface cell");
        fsweather::HeightGrid g;
        g.origin = LLVector2(0.f, 0.f);
        g.texel = 0.25f;
        g.size = 400;
        g.top.assign((size_t)g.size * g.size, 0.f);
        g.top[(size_t)(50.f / g.texel) * g.size + (S32)(50.f / g.texel)] = -1e9f;
        g.top[(size_t)(50.f / g.texel) * g.size + (S32)(49.f / g.texel)] = 2.f;
        ensure("no surface", fsweather::reachedHeight(g, LLVector2(50.1f, 50.1f), LLVector2(1.f, 0.f), 1.f, false) <= -1e8f);
    }
    // </FS:Trish>

    // <FS:Trish> Weather: snow trails
    template<> template<> void fsweathermath_object::test<34>()
    {
        set_test_name("foot tracker: warm up, set down, rest, drag, lift, carry");
        fsweather::FootTracker f;
        ensure("warming up", f.advance(LLVector3(0, 0, 0), 0.f) == fsweather::NONE);
        ensure("warming up 2", f.advance(LLVector3(0, 0, 0), 0.3f) == fsweather::NONE);
        ensure("standing when warm presses once", f.advance(LLVector3(0, 0, 0), 0.5f) == fsweather::PRESS);
        ensure("lifted", f.advance(LLVector3(0, 0, 0.05f), 0.6f) == fsweather::NONE);
        ensure("down presses", f.advance(LLVector3(0, 0, 0), 0.7f) == fsweather::PRESS);
        ensure("rest", f.advance(LLVector3(0, 0, 0), 0.8f) == fsweather::NONE);
        ensure("drag", f.advance(LLVector3(0.1f, 0, 0), 0.9f) == fsweather::PRESS);
        ensure("small drag", f.advance(LLVector3(0.11f, 0, 0), 0.95f) == fsweather::NONE);
        ensure("lifted 2", f.advance(LLVector3(0.11f, 0, 0.05f), 1.0f) == fsweather::NONE);
        ensure("set down again", f.advance(LLVector3(0.11f, 0, 0.f), 1.1f) == fsweather::PRESS);
        ensure("carried", f.advance(LLVector3(5.11f, 0, 0.f), 1.2f) == fsweather::NONE);
        ensure("carried, warming up", f.advance(LLVector3(5.11f, 0, 0.05f), 1.3f) == fsweather::NONE);
        ensure("carried, set down while warming up", f.advance(LLVector3(5.11f, 0, 0.f), 1.4f) == fsweather::NONE);
    }

    template<> template<> void fsweathermath_object::test<35>()
    {
        set_test_name("stride tracker alternates every 0.7 m");
        fsweather::StrideTracker s;
        ensure_equals("first", s.advance(LLVector3(0, 0, 0), 0.f), 0);
        ensure_equals("short", s.advance(LLVector3(0.5f, 0, 0), 0.1f), 0);
        ensure_equals("left", s.advance(LLVector3(0.75f, 0, 0), 0.2f), 1);
        ensure_equals("right", s.advance(LLVector3(1.5f, 0, 0), 0.3f), -1);
        ensure_equals("left again", s.advance(LLVector3(2.25f, 0, 0), 0.4f), 1);
        ensure_equals("jump", s.advance(LLVector3(20.f, 0, 0), 0.5f), 0);
    }

    template<> template<> void fsweathermath_object::test<36>()
    {
        set_test_name("body part and object rules");
        ensure("body high", !fsweather::bodyPartPresses(0.25f, 0.f));
        ensure("body low", fsweather::bodyPartPresses(0.15f, 0.f));
        ensure("still", !fsweather::objectPresses(0.f, false, false, 0.5f));
        ensure("ridden", fsweather::objectPresses(0.f, false, true, 0.5f));
        ensure("physical", fsweather::objectPresses(0.f, true, false, 0.5f));
        ensure("moving", fsweather::objectPresses(1.f, false, false, 0.5f));
        ensure("huge", !fsweather::objectPresses(1.f, true, true, 2.5f));
    }

    template<> template<> void fsweathermath_object::test<37>()
    {
        set_test_name("print strength fades and goes");
        ensure_near("fresh", fsweather::printStrength(10.f, 10.f), 1.f, 1e-6f);
        ensure_near("older than now", fsweather::printStrength(5.f, 10.f), 1.f, 1e-6f);
        ensure_near("840", fsweather::printStrength(840.f, 0.f), 0.03f, 0.002f);
        ensure("gone", fsweather::printGone(fsweather::printStrength(900.f, 0.f)));
        ensure("kept", !fsweather::printGone(fsweather::printStrength(100.f, 0.f)));
    }

    template<> template<> void fsweathermath_object::test<38>()
    {
        set_test_name("print store cap");
        fsweather::PrintStore st;
        fsweather::SnowPrint p{};
        for (int i = 0; i < 16390; ++i) { p.x = (F32)i; st.add(1, p); }
        const auto* d = st.region(1);
        ensure("exists", d != nullptr);
        ensure_equals("cap", (int)d->size(), 16384);
        ensure_near("oldest dropped", d->front().x, 6.f, 1e-6f);
        ensure("no other region", st.region(2) == nullptr);
    }

    template<> template<> void fsweathermath_object::test<39>()
    {
        set_test_name("print store keep, clear, buried");
        fsweather::PrintStore st;
        fsweather::SnowPrint p{};
        st.add(1, p); st.add(2, p);
        st.keepRegions({2});
        ensure("1 dropped", st.region(1) == nullptr);
        ensure("2 kept", st.region(2) != nullptr);
        st.clear();
        ensure("cleared", st.region(2) == nullptr);
        p.fallen_at = 0.f; st.add(3, p);
        p.fallen_at = 900.f; st.add(3, p);
        st.dropBuried(3, 1000.f);
        ensure_equals("one left", (int)st.region(3)->size(), 1);
        ensure_near("fresh one", st.region(3)->front().fallen_at, 900.f, 1e-6f);
    }

    template<> template<> void fsweathermath_object::test<40>()
    {
        set_test_name("snow thickness and print depth");
        ensure_near("thick", fsweather::snowThickness(1.f), 0.25f, 1e-6f);
        ensure_near("capped", fsweather::printDepth(1.f, 0.25f), 0.15f, 1e-6f);
        ensure_near("thin", fsweather::printDepth(0.5f, 0.1f), 0.05f, 1e-6f);
    }

    template<> template<> void fsweathermath_object::test<41>()
    {
        set_test_name("foot tracker: a standing foot presses once after a reset");
        fsweather::FootTracker f;
        f.advance(LLVector3(0, 0, 0), 0.f);
        f.reset();
        int presses = 0;
        for (int i = 0; i <= 10; ++i)
        {
            const F32 t = 1.f + 0.1f * (F32)i;
            const bool pressed = f.advance(LLVector3(1, 0, 0), t) == fsweather::PRESS;
            ensure("silent while warming up", !pressed || t >= 1.45f);
            presses += pressed ? 1 : 0;
        }
        ensure_equals("standing presses once", presses, 1);
        ensure("lifted", f.advance(LLVector3(1, 0, 0.05f), 2.2f) == fsweather::NONE);
        ensure("set down", f.advance(LLVector3(1, 0, 0), 2.3f) == fsweather::PRESS);
    }

    template<> template<> void fsweathermath_object::test<42>()
    {
        set_test_name("foot tracker: old low sample ages out");
        fsweather::FootTracker f;
        f.advance(LLVector3(0, 0, 0), 0.f);
        // foot rises 0.1 and stays: counts as lifted until the low sample is older than 0.5 s, then down again
        ensure("rising", f.advance(LLVector3(0, 0, 0.1f), 0.2f) == fsweather::NONE);
        ensure("still up", f.advance(LLVector3(0, 0, 0.1f), 0.4f) == fsweather::NONE);
        ensure("settled", f.advance(LLVector3(0, 0, 0.1f), 0.8f) == fsweather::PRESS);
    }

    template<> template<> void fsweathermath_object::test<43>()
    {
        set_test_name("stride tracker: horizontal only");
        fsweather::StrideTracker s;
        s.advance(LLVector3(0, 0, 0), 0.f);
        ensure_equals("vertical", s.advance(LLVector3(0, 0, 5.f), 0.1f), 0);
    }

    template<> template<> void fsweathermath_object::test<44>()
    {
        set_test_name("lower legs press only at ground level");
        ensure("kneeling knee", fsweather::lowerLegPresses(0.03f, 0.f));
        ensure("standing shin", !fsweather::lowerLegPresses(0.11f, 0.f));
        ensure("standing shin is a body press", fsweather::bodyPartPresses(0.11f, 0.f));
    }

    template<> template<> void fsweathermath_object::test<45>()
    {
        set_test_name("deep snow grid per quality");
        ensure_equals("q0 n", fsweather::deepSnowGrid(0, 15.f).n, 128);
        ensure_equals("q1 n", fsweather::deepSnowGrid(1, 15.f).n, 192);
        ensure_equals("q2 n", fsweather::deepSnowGrid(2, 15.f).n, 256);
        ensure_equals("clamp n", fsweather::deepSnowGrid(7, 15.f).n, 256);
        ensure_near("reach follows range", fsweather::deepSnowGrid(0, 22.f).reach, 22.f, 1e-6f);
        ensure_near("reach low clamp", fsweather::deepSnowGrid(1, 1.f).reach, 5.f, 1e-6f);
        ensure_near("reach high clamp", fsweather::deepSnowGrid(2, 90.f).reach, 35.f, 1e-6f);
    }

    template<> template<> void fsweathermath_object::test<46>()
    {
        set_test_name("deep snow lattice ends");
        ensure_near("0", fsweather::deepSnowAxis(0, 5, 128), 0.f, 1e-6f);
        ensure_near("fine ring", fsweather::deepSnowAxis(44, 5, 128), 44.f, 1e-6f);
        ensure("symmetric span", std::fabs(fsweather::deepSnowAxis(128, 0, 128) + fsweather::deepSnowAxis(-128, 0, 128)) <= 32.f);
    }

    template<> template<> void fsweathermath_object::test<47>()
    {
        set_test_name("deep snow fine cell a quarter of the mean");
        fsweather::DeepSnowGrid g = fsweather::deepSnowGrid(2, 15.f);
        F32 mean_cell = g.reach * 2.f / g.n;
        ensure_near("fine cell", fsweather::deepSnowFineCell(g), mean_cell * 0.25f, 1e-6f);
    }

    template<> template<> void fsweathermath_object::test<48>()
    {
        set_test_name("deep snow centre snaps to whole fine cells");
        fsweather::DeepSnowGrid g = fsweather::deepSnowGrid(2, 15.f);
        const F64 c = fsweather::deepSnowFineCell(g);
        const F64 base = 1000.5 * c; // mid-cell, away from any floor boundary
        LLVector3d a = fsweather::deepSnowCentre(LLVector3d(base + 0.1 * c, base + 0.3 * c, 21.5), g);
        LLVector3d b = fsweather::deepSnowCentre(LLVector3d(base + 0.1 * c + 0.01, base + 0.3 * c, 21.5), g);
        ensure("same cell x", a.mdV[VX] == b.mdV[VX]);
        ensure("same cell y", a.mdV[VY] == b.mdV[VY]);
        ensure_equals("z kept", a.mdV[VZ], 21.5);
        LLVector3d d = fsweather::deepSnowCentre(LLVector3d(base + 1.1 * c, base + 0.3 * c, 21.5), g);
        ensure("one cell", std::fabs((d.mdV[VX] - a.mdV[VX]) - (F64)(F32)c) < 1e-6);
        ensure("y unmoved", d.mdV[VY] == a.mdV[VY]);
    }

    template<> template<> void fsweathermath_object::test<49>()
    {
        set_test_name("deep snow thickness");
        ensure_near("0.65", fsweather::deepSnowThickness(0.65f), 0.f, 1e-6f);
        ensure_near("0.9", fsweather::deepSnowThickness(0.9f), 0.25f * 0.9f, 1e-6f);
        ensure_near("0.95", fsweather::deepSnowThickness(0.95f), 0.25f * 0.95f, 1e-6f);
        ensure_near("1", fsweather::deepSnowThickness(1.f), 0.25f, 1e-6f);
    }

    template<> template<> void fsweathermath_object::test<50>()
    {
        set_test_name("deep snow height");
        const F32 t = fsweather::deepSnowThickness(1.f);
        ensure_near("pressed", fsweather::deepSnowHeight(1.f, 1.f, 1.f, 1.f, 1.f), t * 0.1f + 0.008f, 1e-6f);
        ensure_near("rim 0", fsweather::deepSnowHeight(1.f, 0.f, 1.f, 0.f, 1.f), 0.008f, 1e-6f);
        ensure_near("full", fsweather::deepSnowHeight(1.f, 0.f, 1.f, 1.f, 1.f), t + 0.008f, 1e-6f);
    }

    template<> template<> void fsweathermath_object::test<51>()
    {
        set_test_name("deep snow rim and map fade");
        ensure_near("rim in", fsweather::deepSnowRim(0.67f, 0.f), 1.f, 1e-6f);
        ensure_near("rim out", fsweather::deepSnowRim(0.f, -0.95f), 0.f, 1e-6f);
        ensure_near("map edge", fsweather::deepSnowMapFade(0.f), 0.f, 1e-6f);
        ensure_near("map 3 m", fsweather::deepSnowMapFade(3.f), 1.f, 1e-6f);
        ensure_near("map far", fsweather::deepSnowMapFade(30.f), 1.f, 1e-6f);
        ensure_near("fade", fsweather::deepSnowFade(0.f, 0.f, 3.f), 1.f, 1e-6f);
        ensure_near("fade map", fsweather::deepSnowFade(0.f, 0.f, 0.f), 0.f, 1e-6f);
        ensure_near("fade rim", fsweather::deepSnowFade(1.f, 0.f, 9.f), 0.f, 1e-6f);
    }

    template<> template<> void fsweathermath_object::test<52>()
    {
        set_test_name("deep snow jump and bank");
        // 45 degree slope over 0.156 m: dz equals the slope prediction
        ensure("slope", !fsweather::deepSnowJump(0.156f, 0.156f));
        ensure("kerb 0.11", fsweather::deepSnowJump(0.11f, 0.f));
        ensure("kerb 0.09", !fsweather::deepSnowJump(0.09f, 0.f));
        ensure("kerb down", fsweather::deepSnowJump(-0.11f, 0.f));
        // the bank: 0 at the edge field's 0 contour, half way at half its width, whole from DEEP_SNOW_BANK m
        ensure_near("bank at the end", fsweather::deepSnowBank(0.f), 0.f, 1e-6f);
        ensure_near("bank inside the end", fsweather::deepSnowBank(-0.2f), 0.f, 1e-6f);
        ensure_near("bank half way", fsweather::deepSnowBank(0.5f * fsweather::DEEP_SNOW_BANK), 0.5f, 1e-6f);
        ensure_near("bank whole", fsweather::deepSnowBank(fsweather::DEEP_SNOW_BANK), 1.f, 1e-6f);
        ensure("bank within 0.3 to 0.5 m", fsweather::DEEP_SNOW_BANK >= 0.3f && fsweather::DEEP_SNOW_BANK <= 0.5f);
    }

    template<> template<> void fsweathermath_object::test<53>()
    {
        set_test_name("deep snow valid");
        const F32 none = -1.0e9f;
        ensure("ok", fsweather::deepSnowValid(10.f, 0.f, 1.f, true));
        ensure("no surface", !fsweather::deepSnowValid(none, 0.f, 1.f, true));
        ensure("below water", !fsweather::deepSnowValid(0.04f, 0.f, 1.f, true));
        ensure("at water + 0.05", fsweather::deepSnowValid(0.05f, 0.f, 1.f, true));
        ensure("level 0.65", !fsweather::deepSnowValid(10.f, 0.f, 0.65f, true));
        ensure("not in maps", !fsweather::deepSnowValid(10.f, 0.f, 1.f, false));
    }

    template<> template<> void fsweathermath_object::test<54>()
    {
        set_test_name("deep snow triangle");
        const F32 hard = fsweather::DEEP_SNOW_HARD;
        const F32 low = fsweather::DEEP_SNOW_LOW;
        ensure("drawn", fsweather::deepSnowTriangle(0.1f, 0.1f, 0.1f));
        ensure("hard invalid corner", !fsweather::deepSnowTriangle(0.1f, hard, 0.1f));
        ensure("one valid, two low: drawn, cut per pixel", fsweather::deepSnowTriangle(low, 0.1f, low));
        ensure("all low", !fsweather::deepSnowTriangle(low, low, low));
        ensure("low beside hard", !fsweather::deepSnowTriangle(0.1f, low, hard));
        // across a jump the triangle stays, its corners above the jump lowered to the lowest corner
        ensure("kerb corner lowered", fsweather::deepSnowLowered(5.12f, 5.f, 0.f));
        ensure("level corner kept", !fsweather::deepSnowLowered(5.05f, 5.f, 0.f) && !fsweather::deepSnowLowered(5.f, 5.f, 0.f));
        ensure("slope allowed", !fsweather::deepSnowLowered(5.12f, 5.f, 0.05f));
        // a rough corner (a chair's seat) over a valid floor corner: lowered, so the triangle stays; rough corners on a
        // canopy with no jump drop theirs
        const F32 rough = fsweather::DEEP_SNOW_ROUGH;
        ensure("rough is neither hard nor low", fsweather::deepSnowRoughNode(rough) && !fsweather::deepSnowHardInvalid(rough)
                                                && !fsweather::deepSnowRoughNode(low));
        ensure("seat over the floor kept", fsweather::deepSnowTriangle(0.1f, rough, 0.1f)
                                           && !fsweather::deepSnowRoughDrops(rough, fsweather::deepSnowLowered(21.45f, 21.f, 0.f)));
        ensure("rough beside rough, no jump: dropped", fsweather::deepSnowRoughDrops(rough, fsweather::deepSnowLowered(25.05f, 25.f, 0.f)));
        ensure("a rough node lifts its neighbours", fsweather::deepSnowLiftsNeighbour(rough));
        // the slope allowance from valid corners only: a low corner's steep slope (a canopy's side) adds nothing
        {
            const F32 r[3] = { 0.1f, low, 0.1f };
            const F32 sx[3] = { 0.1f, 3.f, 0.f };
            const F32 sy[3] = { 0.f, 3.f, 0.2f };
            ensure_near("valid corners' steepest", fsweather::deepSnowSlopeAllow(r, sx, sy, 0.3f, 0.3f), 0.06f, 1e-6f);
            const F32 v[3] = { 0.1f, 0.1f, 0.1f };
            ensure_near("a valid steep corner counts", fsweather::deepSnowSlopeAllow(v, sx, sy, 0.3f, 0.3f), 1.8f, 1e-5f);
        }
        // what stands above the layer: a seat 0.45 m over the floor stands over the lift and a 0.2 m layer, the floor
        // itself never; on a 0.5 slope a neighbouring texel 0.08 m higher is the slope, not something standing
        ensure("seat over the lift", fsweather::deepSnowStands(21.45f, 21.008f, 0.f, 0.156f));
        ensure("seat over a deep layer", fsweather::deepSnowStands(21.45f, 21.2f, 0.f, 0.156f));
        ensure("the floor itself", !fsweather::deepSnowStands(21.f, 21.008f, 0.f, 0.156f));
        ensure("a pebble under the band", !fsweather::deepSnowStands(21.05f, 21.008f, 0.f, 0.156f));
        ensure("slope's next texel", !fsweather::deepSnowStands(21.088f, 21.008f, 0.5f, 0.156f));
        ensure("covers above 0.65", fsweather::deepSnowCovers(0.66f) && !fsweather::deepSnowCovers(0.65f));
        ensure_near("a low node at the lift", fsweather::deepSnowGridHeight(low, false), 0.008f, 1e-6f);
    }

    template<> template<> void fsweathermath_object::test<55>()
    {
        set_test_name("deep snow rough surface");
        ensure("smooth", !fsweather::deepSnowRough(0));
        ensure("one edge (kerb, hedge top)", !fsweather::deepSnowRough(1) && !fsweather::deepSnowRough(8));
        ensure("corner -x -y (roof corner)", !fsweather::deepSnowRough(2 | 8));
        ensure("corner +x +y", !fsweather::deepSnowRough(1 | 4));
        ensure("strip +x -x", fsweather::deepSnowRough(1 | 2));
        ensure("strip +y -y", fsweather::deepSnowRough(4 | 8));
        ensure("three directions", fsweather::deepSnowRough(1 | 2 | 4));
        ensure("canopy", fsweather::deepSnowRough(15));
    }

    template<> template<> void fsweathermath_object::test<56>()
    {
        set_test_name("deep snow rim: metric, it ends inside the grid on every phase");
        // the fade ends at 0.95 reach; the grid's nearest side reaches past it on every phase
        for (S32 half : { 64, 96, 128 })
        {
            const fsweather::DeepSnowGrid g{ half * 2, 15.f };
            const F32 reach_cells = g.reach / fsweather::deepSnowFineCell(g);
            for (S32 ph = 0; ph < 16; ++ph)
            {
                const F32 lo = -fsweather::deepSnowAxis(-half, ph, half) / reach_cells;
                const F32 hi = fsweather::deepSnowAxis(half, ph, half) / reach_cells;
                ensure("past the fade", lo >= 0.95f && hi >= 0.95f);
            }
        }
        ensure_near("whole to 0.67", fsweather::deepSnowRim(0.6f, -0.6f), 1.f, 1e-6f);
        ensure("halfway", fsweather::deepSnowRim(0.81f, 0.f) > 0.3f && fsweather::deepSnowRim(0.81f, 0.f) < 0.7f);
    }

    template<> template<> void fsweathermath_object::test<57>()
    {
        set_test_name("deep snow goes by the flat cover's depth");
        ensure("full cover, facing 0.5: invalid",
               !fsweather::deepSnowValid(10.f, 0.f, fsweather::deepSnowEffectiveLevel(1.f, 0.5f), true));
        ensure("full cover, facing 1: valid",
               fsweather::deepSnowValid(10.f, 0.f, fsweather::deepSnowEffectiveLevel(1.f, 1.f), true));
        ensure("facing 0: invalid", !fsweather::deepSnowValid(10.f, 0.f, fsweather::deepSnowEffectiveLevel(1.f, 0.f), true));
    }

    template<> template<> void fsweathermath_object::test<58>()
    {
        set_test_name("fill snow: the level full, a new cell at the general level, a lee thinning from it");
        F32 l = 0.2f;
        fsweather::fillSnow(l);
        ensure_near("full", l, 1.f, 0.f);
        F32 d = fsweather::snowNewCell(l);
        ensure_near("a lee starts full: no pop on a re-centre", d, 1.f, 1e-6f);
        const F32 share = fsweather::snowShare(0.5f);
        for (int i = 0; i < 10; ++i) d = fsweather::snowCellStep(d, share, 1.f, 1.f, true, false);
        ensure("ten seconds on, still about full", d > 0.98f);
        for (int i = 0; i < 20000; ++i) d = fsweather::snowCellStep(d, share, 1.f, 1.f, true, false);
        ensure_near("then the lee forms", d, share, 0.01f);
    }

    template<> template<> void fsweathermath_object::test<59>()
    {
        set_test_name("snow hex cells repeat every 768 m");
        const LLVector2 pts[] = { LLVector2(13.37f, 41.9f), LLVector2(250.3f, 3.1f), LLVector2(97.7f, 511.2f) };
        const LLVector2 steps[] = { LLVector2(768.f, 0.f), LLVector2(0.f, 768.f), LLVector2(768.f, 768.f) };
        for (const LLVector2& w : pts)
        {
            const LLVector2 s0 = fsweather::snowHexSkewed(w);
            const LLVector2 id0 = fsweather::snowHexId(LLVector2(std::floor(s0.mV[VX]), std::floor(s0.mV[VY])));
            for (const LLVector2& d : steps)
            {
                const LLVector2 s1 = fsweather::snowHexSkewed(w + d);
                const LLVector2 shift = s1 - s0;
                ensure_near("whole x step", shift.mV[VX], std::round(shift.mV[VX]), 2e-3f);
                ensure_near("whole y step", shift.mV[VY], std::round(shift.mV[VY]), 2e-3f);
                const LLVector2 id1 = fsweather::snowHexId(LLVector2(std::floor(s1.mV[VX]), std::floor(s1.mV[VY])));
                ensure_near("same id x", id1.mV[VX], id0.mV[VX], 0.f);
                ensure_near("same id y", id1.mV[VY], id0.mV[VY], 0.f);
            }
        }
        // the steps themselves: x (896, 0), y (-512, 1024)
        const LLVector2 sx = fsweather::snowHexSkewed(LLVector2(768.f, 0.f));
        const LLVector2 sy = fsweather::snowHexSkewed(LLVector2(0.f, 768.f));
        ensure_near("x step x", sx.mV[VX], 896.f, 2e-3f);
        ensure_near("x step y", sx.mV[VY], 0.f, 2e-3f);
        ensure_near("y step x", sy.mV[VX], -512.f, 2e-3f);
        ensure_near("y step y", sy.mV[VY], 1024.f, 2e-3f);
    }

    template<> template<> void fsweathermath_object::test<60>()
    {
        set_test_name("deep snow rounds down into a lee from the level field");
        // a level falling 1 per m: level - 0.65 is the distance to the isoline in m
        ensure_near("at the isoline", fsweather::deepSnowLeeEdge(0.65f, 1.f, 0.30f, 0.65f), 0.f, 1e-5f);
        ensure_near("past it", fsweather::deepSnowLeeEdge(0.5f, 1.f, 0.30f, 0.5f), 0.f, 1e-5f);
        ensure_near("0.30 m away", fsweather::deepSnowLeeEdge(0.95f, 1.f, 0.30f, 0.95f), 1.f, 1e-5f);
        ensure_near("halfway", fsweather::deepSnowLeeEdge(0.8f, 1.f, 0.30f, 0.8f), 0.5f, 1e-5f);
        ensure_near("flat whole field: no lee", fsweather::deepSnowLeeEdge(0.95f, 0.f, 0.30f, 0.95f), 1.f, 1e-5f);
        // flat ground at level 0.8: the thickness applies the 0.65 to 0.9 band once, the edge leaves it at 1
        ensure_near("flat 0.8: band not twice", fsweather::deepSnowLeeEdge(0.8f, 0.f, 0.30f, 0.8f), 1.f, 1e-5f);
        // a crest (a narrow tongue between two lees): no gradient, but the blurred level is low against the node's
        ensure("crest: capped by the level", fsweather::deepSnowLeeEdge(0.68f, 0.f, 0.30f, 0.9f) < 0.1f);
        ensure_near("crest: the blur's lowering only", fsweather::deepSnowLeeEdge(0.75f, 0.f, 0.30f, 0.8f),
                    fsweather::deepSnowThickness(0.75f) / 0.75f / (fsweather::deepSnowThickness(0.8f) / 0.8f), 1e-4f);
        // continuous: a small step in level is a small step in the scale (no terraces)
        F32 a = fsweather::deepSnowLeeEdge(0.79f, 1.f, 0.30f, 0.79f);
        F32 b = fsweather::deepSnowLeeEdge(0.80f, 1.f, 0.30f, 0.80f);
        ensure("continuous", b > a && b - a < 0.06f);
        // steeper fall: the same level is nearer the isoline, a lower bank
        ensure("steeper is nearer",
               fsweather::deepSnowLeeEdge(0.8f, 2.f, 0.30f, 0.8f) < fsweather::deepSnowLeeEdge(0.8f, 1.f, 0.30f, 0.8f));
        // wider (coarse memory cells): the same distance is further down the ramp
        ensure_near("wider ramp", fsweather::deepSnowLeeEdge(0.8f, 1.f, 0.60f, 0.8f), 0.15625f, 1e-5f);
    }

    // A roof map of size x size texels (0.15625 m, the map's 80 m over 512) whose end mask is end(x, y) at each texel's
    // centre, and its edge field (deepSnowEdgeField) per texel
    static const F32 DS_TEXEL = 80.f / 512.f;
    template <typename End>
    static std::vector<F32> ds_edge_field(S32 size, End end)
    {
        std::vector<U8> mask((size_t)size * size);
        for (S32 y = 0; y < size; ++y)
            for (S32 x = 0; x < size; ++x)
                mask[(size_t)y * size + x] = end((x + 0.5f) * DS_TEXEL, (y + 0.5f) * DS_TEXEL) ? 1 : 0;
        std::vector<F32> field((size_t)size * size);
        for (S32 y = 0; y < size; ++y)
            for (S32 x = 0; x < size; ++x)
                field[(size_t)y * size + x] = fsweather::deepSnowEdgeField(mask, size, x, y, DS_TEXEL);
        return field;
    }

    // The edge field at map metres (x, y), bilinear between the texels' centres, as the shaders read it
    static F32 ds_field_at(const std::vector<F32>& field, S32 size, F32 x, F32 y)
    {
        const F32 sx = x / DS_TEXEL - 0.5f;
        const F32 sy = y / DS_TEXEL - 0.5f;
        const S32 x0 = std::min(std::max((S32)std::floor(sx), 0), size - 2);
        const S32 y0 = std::min(std::max((S32)std::floor(sy), 0), size - 2);
        const F32 fx = std::min(std::max(sx - x0, 0.f), 1.f);
        const F32 fy = std::min(std::max(sy - y0, 0.f), 1.f);
        auto at = [&](S32 i, S32 j) { return field[(size_t)(y0 + j) * size + x0 + i]; };
        return (at(0, 0) * (1.f - fx) + at(1, 0) * fx) * (1.f - fy) + (at(0, 1) * (1.f - fx) + at(1, 1) * fx) * fy;
    }

    template<> template<> void fsweathermath_object::test<61>()
    {
        set_test_name("deep snow edge field: where the layer ends, and the distance to it");
        // the mask: surface 21 m, water 20 m
        ensure("whole cover on dry ground", !fsweather::deepSnowEdgeEnd(21.f, 20.f, 0.9f, false));
        ensure("no surface", fsweather::deepSnowEdgeEnd(-1.0e9f, 20.f, 0.9f, false));
        ensure("under water + 0.05", fsweather::deepSnowEdgeEnd(20.04f, 20.f, 0.9f, false));
        ensure("just above it", !fsweather::deepSnowEdgeEnd(20.06f, 20.f, 0.9f, false));
        ensure("a lee or a steep slope", fsweather::deepSnowEdgeEnd(21.f, 20.f, 0.65f, false));
        ensure("a jump's upper side", fsweather::deepSnowEdgeEnd(21.f, 20.f, 0.9f, true));
        // the field: a straight end at 0, 10, 30 and 45 degrees, the end beyond a line through the map's middle (off the
        // texels' lattice). Within 2 texels of the line the field is the signed distance to it within half a texel (the
        // texels only place the line that well), and along the line it wobbles by much less: a smooth curve, not the
        // staircase the texels make of an oblique line (the staircase is half a texel either way).
        const S32 size = 48;
        const F32 mid = 0.5f * size * DS_TEXEL + 0.037f;
        for (F32 deg : { 0.f, 10.f, 30.f, 45.f })
        {
            const F32 nx = std::cos(deg * F_PI / 180.f);
            const F32 ny = std::sin(deg * F_PI / 180.f);
            auto dist = [&](F32 x, F32 y) { return (x - mid) * nx + (y - mid) * ny; }; // + where the layer may lie
            const std::vector<F32> field = ds_edge_field(size, [&](F32 x, F32 y) { return dist(x, y) < 0.f; });
            F32 sum = 0.f, sum2 = 0.f;
            S32 count = 0;
            for (S32 j = 0; j < 200; ++j)
            {
                // points along the line, from one side of the map's middle third to the other, at 0, 1 and 2 texels out
                const F32 t = (j / 199.f - 0.5f) * size * DS_TEXEL / 3.f;
                for (F32 off : { 0.f, 1.f, 2.f })
                {
                    const F32 x = mid - ny * t + nx * off * DS_TEXEL;
                    const F32 y = mid + nx * t + ny * off * DS_TEXEL;
                    const F32 err = ds_field_at(field, size, x, y) - dist(x, y);
                    ensure("near the distance", std::fabs(err) <= 0.5f * DS_TEXEL + 1e-4f);
                    if (off == 0.f)
                    {
                        sum += err;
                        sum2 += err * err;
                        ++count;
                    }
                }
            }
            const F32 mean = sum / count;
            ensure("the 0 contour is smooth", std::sqrt(std::max(sum2 / count - mean * mean, 0.f)) < 0.15f * DS_TEXEL);
        }
        // far from any end the field is past the bank, deep inside one below 0
        {
            const std::vector<F32> field = ds_edge_field(size, [&](F32 x, F32) { return x < 4.f * DS_TEXEL; });
            ensure("past the bank", ds_field_at(field, size, 20.f * DS_TEXEL, mid) >= fsweather::DEEP_SNOW_BANK);
            ensure("inside the end", ds_field_at(field, size, 1.5f * DS_TEXEL, mid) < -0.2f);
        }
        // the mask per texel from a roof map along x (deepSnowEndTexel): ground at 21 m, water 20 m, whole level
        {
            const S32 n = 32;
            auto end_at = [&](auto top_x, S32 x, F32 lvl)
            {
                std::vector<F32> top(n * n), level(n * n, lvl);
                for (S32 j = 0; j < n; ++j)
                    for (S32 i = 0; i < n; ++i)
                        top[j * n + i] = top_x(i);
                return fsweather::deepSnowEndTexel(top, level, n, x, n / 2, DS_TEXEL, 20.f);
            };
            // a block 1 m high from texel 16: its top's first texel is the upper side of the jump, the ground at its
            // foot is not, nor the top one texel in
            auto block = [](S32 i) { return i >= 16 ? 22.f : 21.f; };
            ensure("block: the top's edge ends", end_at(block, 16, 1.f));
            ensure("block: one texel in does not", !end_at(block, 17, 1.f));
            ensure("block: the foot does not", !end_at(block, 15, 1.f));
            // a 50 degree ramp from texel 10 to a top at 22 m: the ramp ends (its facing), and the top's first texel
            // above it (so the bank reaches about 0 before the crease); the ground at its foot and the top 2 in do not
            const F32 rise = std::tan(50.f * F_PI / 180.f) * DS_TEXEL;
            auto ramp = [&](S32 i) { return std::min(21.f + std::max(i - 9, 0) * rise, 22.f); };
            S32 crease = 10;
            while (ramp(crease + 1) > ramp(crease)) ++crease;
            ensure("ramp: its face ends", end_at(ramp, crease - 2, 1.f));
            ensure("ramp: the top above it ends", end_at(ramp, crease, 1.f) || end_at(ramp, crease + 1, 1.f));
            ensure("ramp: the top 2 in does not", !end_at(ramp, crease + 3, 1.f));
            ensure("ramp: the foot does not", !end_at(ramp, 9, 1.f));
            // a 10 degree slope keeps its cover, a low level does not, nor under water
            const F32 rise10 = std::tan(10.f * F_PI / 180.f) * DS_TEXEL;
            auto gentle = [&](S32 i) { return 21.f + i * rise10; };
            ensure("10 degrees covered", !end_at(gentle, 16, 1.f));
            ensure("a low level ends", end_at(gentle, 16, 0.5f));
            ensure("under water ends", end_at([](S32) { return 20.02f; }, 16, 1.f));
            // a block (x from 16, 2 m above the slope) on ground sloping up along y at 25 degrees: the snow reaches the
            // wall's foot all along it (the jump to the wall is not the slope that judges the texel above the foot)
            {
                const F32 rise25 = std::tan(25.f * F_PI / 180.f) * DS_TEXEL;
                std::vector<F32> top(n * n), level(n * n, 1.f);
                for (S32 j = 0; j < n; ++j)
                    for (S32 i = 0; i < n; ++i)
                        top[j * n + i] = 21.f + j * rise25 + (i >= 16 ? 2.f : 0.f);
                bool foot_kept = true;
                for (S32 j = 4; j < n - 4; ++j)
                    for (S32 i = 12; i <= 15; ++i)
                        foot_kept = foot_kept && !fsweather::deepSnowEndTexel(top, level, n, i, j, DS_TEXEL, 20.f);
                ensure("25 degree slope: the snow reaches the wall's foot", foot_kept);
            }
        }
    }

    template<> template<> void fsweathermath_object::test<62>()
    {
        set_test_name("deep snow coarse cells: fixed rough probes, lee width, grid lift");
        // the rough rule's probes do not grow with the cell (a 1 m block top at range 35 is not a ragged strip)
        ensure_near("rough probe 0", fsweather::deepSnowRoughProbe(0), 0.06f, 1e-6f);
        ensure_near("rough probe 1", fsweather::deepSnowRoughProbe(1), 0.15f, 1e-6f);
        ensure_near("rough probe 2", fsweather::deepSnowRoughProbe(2), 0.30f, 1e-6f);
        ensure("rough probes stay under 0.6 m apart", 2.f * fsweather::deepSnowRoughProbe(2) <= 0.6f + 1e-6f);
        // the lee bank: two 31 cm memory cells, never under the edge field's bank; not the grid's cells, so it does not
        // move as the rings' spacing changes under it
        ensure_near("two memory cells", fsweather::deepSnowLeeWidth(80.f / 256.f), 0.625f, 1e-5f);
        ensure_near("never under the bank", fsweather::deepSnowLeeWidth(0.f), fsweather::DEEP_SNOW_BANK, 1e-6f);
        ensure_near("lift next to a hole", fsweather::deepSnowGridHeight(0.2f, true), 0.008f, 1e-6f);
        ensure_near("own height", fsweather::deepSnowGridHeight(0.2f, false), 0.2f, 1e-6f);
        ensure("a hard node lifts", fsweather::deepSnowLiftsNeighbour(fsweather::DEEP_SNOW_HARD));
        ensure("a rough node lifts", fsweather::deepSnowLiftsNeighbour(fsweather::DEEP_SNOW_ROUGH));
        // a low node is the edge field's end: its neighbours' bank is already about 0
        ensure("a low node lifts nothing", !fsweather::deepSnowLiftsNeighbour(fsweather::DEEP_SNOW_LOW));
        ensure("a valid node lifts nothing", !fsweather::deepSnowLiftsNeighbour(0.2f));
    }

    // What lies beyond the border in deep_border_slope: a lee (level 0.3), a slope too steep for whole cover (1.2, the
    // facing band thins it to about 0.2; the surface's rise itself is left out), a hole (no surface: hard invalid nodes)
    // or a block 1 m high (its cap's bank, the mask from deepSnowEndTexel; pairs across the jump are left out)
    enum { DEEP_BORDER_LEE, DEEP_BORDER_SLOPE, DEEP_BORDER_HOLE, DEEP_BORDER_JUMP };

    static F32 dsTestSmoothstep(F32 e0, F32 e1, F32 x)
    {
        const F32 t = std::min(std::max((x - e0) / (e1 - e0), 0.f), 1.f);
        return t * t * (3.f - 2.f * t);
    }

    // A flat floor with whole cover on one side of a straight border at angle_deg and the border's kind on the other;
    // the edge field from a roof map of it (deepSnowEdgeEnd per texel), nodes on a grid of cells cell m wide, each as
    // the node pass makes it (hard beyond a hole's border, low where the cover is not whole or the field is <= 0, else
    // the height with the bank from the field) and drawn as the grid draws it (deepSnowGridHeight, lifted next to a
    // node that lifts its neighbours). Returns the steepest rise between any two neighbouring drawn nodes (axis and
    // diagonal), over their distance, triangles with a hard corner left out (they are dropped).
    static F32 deep_border_slope(F32 cell, F32 angle_deg, S32 border)
    {
        const F32 nx = std::cos(angle_deg * F_PI / 180.f);
        const F32 ny = std::sin(angle_deg * F_PI / 180.f);
        const S32 size = 64;
        const F32 mid = 0.5f * size * DS_TEXEL + 0.0137f; // off the texels' lattice
        auto inside = [&](F32 x, F32 y) { return (x - mid) * nx + (y - mid) * ny > 0.f; };
        auto level = [&](F32 x, F32 y) { return border != DEEP_BORDER_LEE || inside(x, y) ? 1.f : 0.3f; };
        auto facing = [&](F32 x, F32 y)
        {
            const F32 slope = border == DEEP_BORDER_SLOPE && !inside(x, y) ? 1.2f : 0.f;
            return dsTestSmoothstep(0.55f, 0.85f, 1.f / std::sqrt(1.f + slope * slope));
        };
        auto surface = [&](F32 x, F32 y)
        {
            return inside(x, y) ? 21.f : (border == DEEP_BORDER_HOLE ? -1.0e9f : (border == DEEP_BORDER_JUMP ? 22.f : 21.f));
        };
        auto eff = [&](F32 x, F32 y) { return fsweather::deepSnowEffectiveLevel(level(x, y), facing(x, y)); };
        std::vector<F32> tops(size * size), levels(size * size, 1.f);
        for (S32 j = 0; j < size; ++j)
            for (S32 i = 0; i < size; ++i)
                tops[j * size + i] = surface((i + 0.5f) * DS_TEXEL, (j + 0.5f) * DS_TEXEL);
        const std::vector<F32> field = ds_edge_field(size, [&](F32 x, F32 y)
        {
            if (border == DEEP_BORDER_JUMP)
            {
                return fsweather::deepSnowEndTexel(tops, levels, size, (S32)(x / DS_TEXEL), (S32)(y / DS_TEXEL), DS_TEXEL, 20.f);
            }
            return fsweather::deepSnowEdgeEnd(surface(x, y), 20.f, eff(x, y), false);
        });
        // nodes over the map's middle, off the texels' lattice
        const S32 m = std::max((S32)(0.5f * size * DS_TEXEL / cell), 8);
        const F32 origin = mid - 0.5f * m * cell + 0.0071f;
        std::vector<F32> h((m + 1) * (m + 1));
        for (S32 j = 0; j <= m; ++j)
        {
            for (S32 i = 0; i <= m; ++i)
            {
                const F32 x = origin + i * cell;
                const F32 y = origin + j * cell;
                const F32 f = ds_field_at(field, size, x, y);
                F32& r = h[j * (m + 1) + i];
                if (!fsweather::deepSnowValid(surface(x, y), 20.f, 1.f, true)) r = fsweather::DEEP_SNOW_HARD;
                else if (!fsweather::deepSnowCovers(eff(x, y)) || f <= 0.f) r = fsweather::DEEP_SNOW_LOW;
                else r = fsweather::deepSnowHeight(eff(x, y), 0.f, fsweather::deepSnowBank(f), 1.f, 1.f);
            }
        }
        auto lifts = [&](S32 i, S32 j)
        {
            return i >= 0 && j >= 0 && i <= m && j <= m && fsweather::deepSnowLiftsNeighbour(h[j * (m + 1) + i]);
        };
        auto hard = [&](S32 i, S32 j) { return fsweather::deepSnowHardInvalid(h[j * (m + 1) + i]); };
        std::vector<F32> drawn(h);
        for (S32 j = 0; j <= m; ++j)
        {
            for (S32 i = 0; i <= m; ++i)
            {
                bool touches = false;
                for (S32 b = -1; b <= 1; ++b)
                    for (S32 a = -1; a <= 1; ++a)
                        touches = touches || ((a || b) && lifts(i + a, j + b));
                drawn[j * (m + 1) + i] = fsweather::deepSnowGridHeight(h[j * (m + 1) + i], touches);
            }
        }
        F32 steepest = 0.f;
        for (S32 j = 0; j < m; ++j)
        {
            for (S32 i = 0; i < m; ++i)
            {
                // the cell's two triangles' edges: (0,0)-(1,0), (0,0)-(0,1), (0,0)-(1,1), (1,0)-(1,1), (0,1)-(1,1)
                static const S32 e[5][4] = { { 0, 0, 1, 0 }, { 0, 0, 0, 1 }, { 0, 0, 1, 1 }, { 1, 0, 1, 1 }, { 0, 1, 1, 1 } };
                for (S32 k = 0; k < 5; ++k)
                {
                    const S32 ai = i + e[k][0], aj = j + e[k][1], bi = i + e[k][2], bj = j + e[k][3];
                    if (hard(ai, aj) || hard(bi, bj)) continue;
                    const F32 sa = surface(origin + ai * cell, origin + aj * cell);
                    const F32 sb = surface(origin + bi * cell, origin + bj * cell);
                    if (fsweather::deepSnowJump(sb - sa, 0.f)) continue; // the grid lowers across a jump
                    const F32 run = cell * std::sqrt((F32)((bi - ai) * (bi - ai) + (bj - aj) * (bj - aj)));
                    steepest = std::max(steepest, std::fabs(drawn[bj * (m + 1) + bi] - drawn[aj * (m + 1) + ai]) / run);
                }
            }
        }
        return steepest;
    }

    template<> template<> void fsweathermath_object::test<63>()
    {
        set_test_name("deep snow: every node's bank is no steeper than the edge field's at any border, cells and angle");
        // the bank's own steepest: the full 0.25 m over smoothstep's steepest, 1.5 / DEEP_SNOW_BANK; the field's
        // distance is exact to a few per cent. Beside a hole the lift (a dropped triangle's open edge at 8 mm) takes a node
        // up to 1.4 cells from it down, a step of up to 1.7 x that (55 degrees at 16 cm cells, where a fin stood at 83)
        const F32 bank_max = 0.25f * 1.5f / fsweather::DEEP_SNOW_BANK;
        const F32 cells[5] = { 0.029f, 0.068f, 0.16f, 0.27f, 0.45f };
        const F32 angles[4] = { 0.f, 20.f, 30.f, 45.f };
        for (F32 c : cells)
        {
            for (F32 a : angles)
            {
                ensure("lee: no cliff", deep_border_slope(c, a, DEEP_BORDER_LEE) <= 1.15f * bank_max);
                ensure("slope's brow: no cliff", deep_border_slope(c, a, DEEP_BORDER_SLOPE) <= 1.15f * bank_max);
                ensure("hole: no cliff", deep_border_slope(c, a, DEEP_BORDER_HOLE) <= 1.7f * bank_max);
                ensure("block's cap: no cliff", deep_border_slope(c, a, DEEP_BORDER_JUMP) <= 1.15f * bank_max);
            }
        }
    }

    template<> template<> void fsweathermath_object::test<64>()
    {
        set_test_name("snow trails: a foot print lies where the avatar stands");
        // a skeleton whose feet float 0.15 m over the floor (21 m): the print's underside is the avatar's ground
        const F32 ground = 21.f;
        ensure_near("floating foot", fsweather::footPrintUnderside(21.15f, ground), ground, 1e-6f);
        ensure("the floor then takes it", fsweather::printReaches(fsweather::footPrintUnderside(21.15f, ground),
                                                                   fsweather::PRINT_ALLOW_FOOT, 21.f));
        ensure("the floating foot alone would not", !fsweather::printReaches(21.15f, fsweather::PRINT_ALLOW_FOOT, 21.f));
        ensure_near("a foot on the ground", fsweather::footPrintUnderside(21.f, ground), ground, 1e-6f);
        ensure_near("a foot carried higher keeps its own", fsweather::footPrintUnderside(21.5f, ground), 21.5f, 1e-6f);
        ensure_near("a foot below the estimate keeps its own", fsweather::footPrintUnderside(20.95f, ground), 20.95f, 1e-6f);
        // a seat 0.45 m over the floor is no surface for a foot on the floor, nor for a floating one
        ensure("no print on a seat top", !fsweather::printReaches(ground, fsweather::PRINT_ALLOW_FOOT, 21.45f));
        ensure("a roof 2 m up stays clean", !fsweather::printReaches(ground, fsweather::PRINT_ALLOW_FOOT, 23.f));

        // the server's foot plane (n . p = w, region coordinates) gives the print's underside, whatever the skeleton
        F32 z = 0.f;
        const F32 flat[4] = { 0.f, 0.f, 1.f, 21.f };
        ensure("flat plane", fsweather::footPlaneHeight(flat, 10.f, 20.f, z));
        ensure_near("flat height", z, 21.f, 1e-6f);
        const F32 none[4] = { 0.f, 0.f, 0.f, 0.f };
        ensure("no plane: the estimate", !fsweather::footPlaneHeight(none, 10.f, 20.f, z));
        const F32 wall[4] = { 1.f, 0.f, 0.f, 5.f };
        ensure("a wall is no ground", !fsweather::footPlaneHeight(wall, 10.f, 20.f, z));
        // a slope rising 0.2 m per metre along x: 21 m at x = 0, 22 m at x = 5
        const F32 k = 1.f / sqrtf(1.04f);
        const F32 slope[4] = { -0.2f * k, 0.f, k, 21.f * k };
        ensure("slope", fsweather::footPlaneHeight(slope, 5.f, 3.f, z));
        ensure_near("slope height", z, 22.f, 1e-4f);
        // a bridge 2 m over the snow: the deck's plane prints on the deck, never on the snow below it
        const F32 bridge[4] = { 0.f, 0.f, 1.f, 23.f };
        ensure("bridge", fsweather::footPlaneHeight(bridge, 0.f, 0.f, z));
        ensure("the deck takes it", fsweather::printReaches(z, fsweather::PRINT_ALLOW_FOOT, 23.f));
        ensure("the snow below does not", !fsweather::printReaches(z, fsweather::PRINT_ALLOW_FOOT, 21.f));
        // hover and heels move the skeleton's feet, not the plane: the floor takes the print
        ensure("flat again", fsweather::footPlaneHeight(flat, 0.f, 0.f, z));
        ensure("heels and hover print on the floor", fsweather::printReaches(z, fsweather::PRINT_ALLOW_FOOT, 21.f));
    }

    template<> template<> void fsweathermath_object::test<65>()
    {
        set_test_name("deep snow: two lattices give the same bank at the same world points");
        // a 30 degree block face's foot (the end beyond it), nodes of spacing s and 2 s from the same origin, as a ring
        // boundary passing the face switches them. The height is a function of the world point alone: equal where the
        // nodes coincide, and where the coarse lattice interpolates between its nodes the drawn surface stays within
        // the interpolation's error of the fine one (about 0.75 x 0.25 m x (2 s / bank)^2), so walking does not move it
        const S32 size = 48;
        const F32 mid = 0.5f * size * DS_TEXEL + 0.041f;
        const F32 nx = std::cos(30.f * F_PI / 180.f);
        const F32 ny = std::sin(30.f * F_PI / 180.f);
        const std::vector<F32> field = ds_edge_field(size, [&](F32 x, F32 y) { return (x - mid) * nx + (y - mid) * ny < 0.f; });
        auto height = [&](F32 x, F32 y)
        {
            const F32 f = ds_field_at(field, size, x, y);
            return f <= 0.f ? 0.008f : fsweather::deepSnowHeight(1.f, 0.f, fsweather::deepSnowBank(f), 1.f, 1.f);
        };
        for (F32 s : { 0.029f, 0.059f, 0.117f })
        {
            const F32 tol = 0.75f * 0.25f * (2.f * s / fsweather::DEEP_SNOW_BANK) * (2.f * s / fsweather::DEEP_SNOW_BANK) + 1e-3f;
            const F32 x0 = mid - 1.2f;
            for (S32 j = 0; j < (S32)(2.f / s); ++j)
            {
                for (S32 i = 0; i < (S32)(2.f / s); ++i)
                {
                    // the fine node, and the coarse lattice's surface at it: the coarse cell's bilinear surface
                    const F32 x = x0 + i * s;
                    const F32 y = mid - 1.f + j * s;
                    const S32 ci = i / 2, cj = j / 2;
                    const F32 cx = x0 + ci * 2.f * s, cy = mid - 1.f + cj * 2.f * s;
                    const F32 fx = (x - cx) / (2.f * s), fy = (y - cy) / (2.f * s);
                    const F32 coarse = (height(cx, cy) * (1.f - fx) + height(cx + 2.f * s, cy) * fx) * (1.f - fy)
                                     + (height(cx, cy + 2.f * s) * (1.f - fx) + height(cx + 2.f * s, cy + 2.f * s) * fx) * fy;
                    if (i % 2 == 0 && j % 2 == 0)
                    {
                        ensure_near("same height on a shared node", coarse, height(x, y), 1e-6f);
                    }
                    ensure("within the interpolation's error", std::fabs(coarse - height(x, y)) <= tol);
                }
            }
        }
    }

    template<> template<> void fsweathermath_object::test<66>()
    {
        set_test_name("deep snow: the grid's nodes lie on world-fixed lattices");
        for (S32 half : { 64, 96, 128 })
        {
            const fsweather::DeepSnowGrid g{ half * 2, 15.f };
            for (S32 ph = 0; ph < 16; ++ph)
            {
                ensure_near("centre", fsweather::deepSnowAxis(0, ph, half), 0.f, 1e-6f);
                F32 prev = fsweather::deepSnowAxis(-half - 4, ph, half);
                for (S32 m = -half - 3; m <= half + 4; ++m)
                {
                    const F32 x = fsweather::deepSnowAxis(m, ph, half);
                    const F32 gap = x - prev;
                    ensure("rising, at most 16 cells apart", gap >= 1.f - 1e-6f && gap <= 16.f + 1e-6f);
                    ensure("on a whole cell", std::fabs(x - std::round(x)) < 1e-6f);
                    prev = x;
                }
            }
            // about the reach on each side
            const F32 ext = fsweather::deepSnowAxis(half, 0, half) * fsweather::deepSnowFineCell(g);
            ensure("reach", ext > 14.5f && ext < 16.5f);
            // walking one fine cell: every node's world point was a node's before, but for at most one new node per ring
            // (a ring's first, where the ring inside it grew past the old first)
            for (S32 ph = 0; ph < 16; ++ph)
            {
                const S32 ph1 = (ph + 1) % 16;
                S32 fresh = 0;
                for (S32 m = 1; m <= half - 2; ++m)
                {
                    const F32 world = 1.f + fsweather::deepSnowAxis(m, ph1, half); // the centre moved +1 cell
                    bool found = false;
                    for (S32 k = m - 2; k <= m + 2 && !found; ++k)
                    {
                        found = std::fabs(fsweather::deepSnowAxis(k, ph, half) - world) < 1e-4f;
                    }
                    fresh += found ? 0 : 1;
                }
                ensure("stable", fresh <= 5);
            }
            ensure("phase", fsweather::deepSnowPhase(17.0 * fsweather::deepSnowFineCell(g), g) == 1
                            && fsweather::deepSnowPhase(-1.0 * fsweather::deepSnowFineCell(g), g) == 15);
        }
    }

    template<> template<> void fsweathermath_object::test<67>()
    {
        set_test_name("foliage is porous: the tent, the share let through, and what is on top");
        // the tent: 2..8..2 over -6..6, every second texel; separable, so x then y equals the 2D weights
        F32 sum = 0.f;
        for (S32 o = -6; o <= 6; o += 2) sum += fsweather::foliageTentWeight(o);
        ensure_near("tent sum", sum, 32.f, 1e-6f);
        ensure_near("tent middle", fsweather::foliageTentWeight(0), 8.f, 1e-6f);
        ensure_near("tent end", fsweather::foliageTentWeight(6), 2.f, 1e-6f);
        // a lone foliage texel in the middle: (8 / 32)^2 of the cover there
        ensure_near("lone texel", fsweather::foliageTentWeight(0) * fsweather::foliageTentWeight(0) / (sum * sum), 0.0625f, 1e-6f);
        ensure_near("open", fsweather::foliageThrough(0.f), 1.f, 1e-6f);
        ensure_near("whole canopy", fsweather::foliageThrough(1.f), 0.2f, 1e-6f);
        ensure_near("clamped", fsweather::foliageThrough(3.f), 0.2f, 1e-6f);
        ensure_near("ground under a canopy", fsweather::foliageOnTop(1.f, 1.f, 0.f), 0.2f, 1e-6f);
        ensure_near("the canopy's top", fsweather::foliageOnTop(0.f, 1.f, 1.f), 1.f, 1e-6f);
        ensure_near("under a roof", fsweather::foliageOnTop(0.f, 0.f, 0.f), 0.f, 1e-6f);
    }

    template<> template<> void fsweathermath_object::test<68>()
    {
        set_test_name("deep snow: the cells' size by distance is continuous and at least the node's spacing");
        for (S32 half : { 64, 96, 128 })
        {
            F32 prev = fsweather::deepSnowSpacing(0.f, half);
            for (S32 i = 1; i <= 20 * half; ++i)
            {
                const F32 v = fsweather::deepSnowSpacing(0.05f * (F32)i, half);
                ensure("continuous", std::fabs(v - prev) < 0.05f);
                prev = v;
            }
            for (S32 ph = 0; ph < 16; ++ph)
            {
                for (S32 m = 1; m <= half + 2; ++m)
                {
                    const F32 x = fsweather::deepSnowAxis(m, ph, half);
                    // the node's spacing: its gap inward (at a ring's first node the gap outward is the ring's own)
                    const F32 in = x - fsweather::deepSnowAxis(m - 1, ph, half);
                    const F32 out = fsweather::deepSnowAxis(m + 1, ph, half) - x;
                    const F32 sp = fsweather::deepSnowSpacing(x, half);
                    ensure("at least the spacing", sp >= std::min(in, out) - 1e-4f);
                    ensure("at most twice", sp <= 2.f * std::max(in, out) + 1e-4f);
                }
            }
        }
    }

    template<> template<> void fsweathermath_object::test<69>()
    {
        set_test_name("avatar snow: builds to full within 200 s of snowfall, none gained under cover");
        F32 s = 0.f;
        for (S32 i = 0; i < 200; ++i) s = fsweather::avatarSnowStep(s, 1.f, 1.f, 0.f, false);
        ensure("full", s >= 1.f - 1e-4f);
        F32 c = 0.3f;
        for (S32 i = 0; i < 60; ++i) c = fsweather::avatarSnowStep(c, 1.f, 1.f, 0.f, true);
        ensure("covered", c <= 0.3f);
    }

    template<> template<> void fsweathermath_object::test<70>()
    {
        set_test_name("avatar snow: melts in rain within 70 s, under cover within 130 s, dry open air within 660 s");
        F32 r = 1.f, c = 1.f, o = 1.f;
        for (S32 i = 0; i < 70; ++i) r = fsweather::avatarSnowStep(r, 1.f, 0.f, 1.f, false);
        ensure("rain", r == 0.f);
        for (S32 i = 0; i < 130; ++i) c = fsweather::avatarSnowStep(c, 1.f, 0.f, 0.f, true);
        ensure("cover", c == 0.f);
        for (S32 i = 0; i < 300; ++i) o = fsweather::avatarSnowStep(o, 1.f, 0.f, 0.f, false);
        ensure("still there at 300 s", o > 0.f);
        for (S32 i = 300; i < 660; ++i) o = fsweather::avatarSnowStep(o, 1.f, 0.f, 0.f, false);
        ensure("open", o == 0.f);
    }

    template<> template<> void fsweathermath_object::test<71>()
    {
        set_test_name("avatar snow and wetness: dt clamped to 1 s, negative as 0, NaN ignored, result in 0..1");
        ensure_near("dt 5 as 1", fsweather::avatarSnowStep(0.f, 5.f, 1.f, 0.f, false), (0.2f + 1.f) / 180.f, 1e-6f);
        ensure_near("negative dt", fsweather::avatarSnowStep(0.4f, -3.f, 1.f, 0.f, false), 0.4f, 1e-6f);
        const F32 nan = std::numeric_limits<F32>::quiet_NaN();
        ensure_near("snow NaN", fsweather::avatarSnowStep(0.4f, nan, 1.f, 0.f, false), 0.4f, 0.f);
        ensure_near("wet NaN", fsweather::avatarWetStep(0.4f, nan, 1.f, 0.f, false), 0.4f, 0.f);
        const F32 hi = fsweather::avatarSnowStep(1.f, 1.f, 1.f, 0.f, false);
        ensure("snow cap", hi >= 0.f && hi <= 1.f);
        const F32 wi = fsweather::avatarWetStep(1.f, 1.f, 1.f, 0.5f, false);
        ensure("wet cap", wi >= 0.f && wi <= 1.f);
        ensure("floor", fsweather::avatarWetStep(0.f, 1.f, 0.f, 0.f, false) == 0.f);
    }

    template<> template<> void fsweathermath_object::test<72>()
    {
        set_test_name("avatar wetness: soaked within 80 s of heavy rain, none gained under cover");
        F32 w = 0.f;
        for (S32 i = 0; i < 80; ++i) w = fsweather::avatarWetStep(w, 1.f, 1.f, 0.f, false);
        ensure("soaked", w >= 1.f - 1e-4f);
        ensure("covered", fsweather::avatarWetStep(0.4f, 1.f, 1.f, 0.f, true) <= 0.4f);
    }

    template<> template<> void fsweathermath_object::test<73>()
    {
        set_test_name("avatar wetness: dries within 200 s in the open, 320 s under cover");
        F32 o = 1.f, c = 1.f;
        for (S32 i = 0; i < 200; ++i)
        {
            o = fsweather::avatarWetStep(o, 1.f, 0.f, 0.f, false);
            c = fsweather::avatarWetStep(c, 1.f, 0.f, 0.f, true);
        }
        ensure("open", o == 0.f);
        ensure("covered at 200 s", c > 0.f);
        for (S32 i = 200; i < 320; ++i) c = fsweather::avatarWetStep(c, 1.f, 0.f, 0.f, true);
        ensure("covered", c == 0.f);
    }

    template<> template<> void fsweathermath_object::test<74>()
    {
        set_test_name("avatar wetness: melting snow wets; snow to rain melts it all and soaks");
        ensure("melt wets", fsweather::avatarWetStep(0.f, 1.f, 0.f, 0.25f, true) >= 0.25f - 1e-4f);
        F32 snow = 1.f, wet = 0.f;
        for (S32 i = 0; i < 90; ++i)
        {
            const F32 n = fsweather::avatarSnowStep(snow, 1.f, 0.f, 1.f, false);
            wet = fsweather::avatarWetStep(wet, 1.f, 1.f, snow - n, false);
            snow = n;
        }
        ensure("snow gone", snow == 0.f);
        ensure("soaked", wet >= 0.9f);
    }

    template<> template<> void fsweathermath_object::test<75>()
    {
        set_test_name("avatar slots: from none, the nearest 32 of 40 get distinct slots 1..32");
        std::vector<fsweather::SlotCandidate> c;
        for (S32 i = 0; i < 40; ++i) c.push_back({ (U64)i, (F32)(40 - i), 0 }); // farthest first
        fsweather::assignSlots(c, 5.f);
        std::vector<bool> seen(fsweather::AVATAR_SLOTS + 1, false);
        for (const auto& x : c)
        {
            if (x.dist <= 32.f)
            {
                ensure("in range", x.slot >= 1 && x.slot <= fsweather::AVATAR_SLOTS);
                ensure("distinct", !seen[x.slot]);
                seen[x.slot] = true;
            }
            else
            {
                ensure_equals("beyond the 32 nearest", x.slot, 0);
            }
        }
    }

    template<> template<> void fsweathermath_object::test<76>()
    {
        set_test_name("avatar slots: a newcomer takes the farthest slot only when 5 m nearer; repeats change nothing");
        std::vector<fsweather::SlotCandidate> c;
        for (S32 i = 0; i < 32; ++i) c.push_back({ (U64)i, (F32)(i + 1), 0 });
        fsweather::assignSlots(c, 5.f);
        const S32 far_slot = c[31].slot;
        ensure("32 m slotted", far_slot > 0);

        c.push_back({ 100, 33.5f, 0 });
        auto before = c;
        fsweather::assignSlots(c, 5.f);
        for (size_t i = 0; i < c.size(); ++i) ensure_equals("33.5 m: no change", c[i].slot, before[i].slot);

        c.back().dist = 30.f; // only 2 m nearer than the 32 m one
        before = c;
        fsweather::assignSlots(c, 5.f);
        for (size_t i = 0; i < c.size(); ++i) ensure_equals("30 m: no change", c[i].slot, before[i].slot);

        c.back().dist = 26.f;
        fsweather::assignSlots(c, 5.f);
        ensure_equals("26 m takes the 32 m one's slot", c.back().slot, far_slot);
        ensure_equals("32 m one loses it", c[31].slot, 0);

        before = c;
        fsweather::assignSlots(c, 5.f);
        for (size_t i = 0; i < c.size(); ++i) ensure_equals("repeat: no change", c[i].slot, before[i].slot);
    }

    template<> template<> void fsweathermath_object::test<77>()
    {
        set_test_name("avatar slots: a slot whose avatar left is given to the nearest unslotted one");
        std::vector<fsweather::SlotCandidate> c;
        for (S32 i = 0; i < 34; ++i) c.push_back({ (U64)i, (F32)(i + 1), 0 });
        fsweather::assignSlots(c, 5.f);
        const S32 freed = c[0].slot;
        c.erase(c.begin()); // the 1 m one left
        fsweather::assignSlots(c, 5.f);
        ensure_equals("33 m one gets the freed slot", c[31].slot, freed);
        ensure_equals("34 m one still waits", c[32].slot, 0);
    }

    template<> template<> void fsweathermath_object::test<78>()
    {
        set_test_name("avatar wetness: under cover in rain it dries at the covered rate");
        F32 w = 1.f;
        for (S32 i = 0; i < 200; ++i) w = fsweather::avatarWetStep(w, 1.f, 1.f, 0.f, true);
        ensure("covered in rain at 200 s", w > 0.f);
        for (S32 i = 200; i < 300; ++i) w = fsweather::avatarWetStep(w, 1.f, 1.f, 0.f, true);
        ensure_near("covered in rain at 300 s", w, 0.f, 1e-3f);
    }

    template<> template<> void fsweathermath_object::test<79>()
    {
        set_test_name("storm rain: three times the amount, clamped, none in snow");
        ensure_near("0.2", fsweather::stormRain(0.2f, false), 0.6f, 1e-5f);
        ensure_near("0.5 clamps", fsweather::stormRain(0.5f, false), 1.f, 1e-5f);
        ensure_near("snow", fsweather::stormRain(0.5f, true), 0.f, 1e-5f);
    }

    template<> template<> void fsweathermath_object::test<80>()
    {
        set_test_name("strike interval: short in a downpour, long in moderate rain, 4x at the slider's ends");
        ensure("downpour", fsweather::thunderMeanInterval(1.f, 0.5f) < 15.f);
        ensure("moderate", fsweather::thunderMeanInterval(0.4f, 0.5f) > 60.f);
        const F32 mid = fsweather::thunderMeanInterval(0.7f, 0.5f);
        ensure_near("seldom", fsweather::thunderMeanInterval(0.7f, 0.f) / mid, 4.f, 1e-3f);
        ensure_near("often", fsweather::thunderMeanInterval(0.7f, 1.f) / mid, 0.25f, 1e-3f);
    }

    template<> template<> void fsweathermath_object::test<81>()
    {
        set_test_name("thunder: a strike at 1715 m is heard after 5 s");
        fsweather::ThunderRng rng(7);
        const fsweather::Strike s = fsweather::makeStrike(rng, 1715.f);
        const F32 d = fsweather::thunderDelay(s.distance);
        ensure("over 4.9", d > 4.9f);
        ensure("under 5.1", d < 5.1f);
    }

    template<> template<> void fsweathermath_object::test<82>()
    {
        set_test_name("flash: bright after the first stroke, dark before it and after 1.5 s");
        fsweather::ThunderRng rng(11);
        const fsweather::Strike s = fsweather::makeStrike(rng, 1000.f);
        ensure_near("before the leader ends", fsweather::flashAt(s, 0.f), 0.f, 0.f);
        ensure("just after the first stroke", fsweather::flashAt(s, s.leader + 0.005f) > 0.5f);
        ensure("late afterglow is faint", fsweather::flashAt(s, 1.4f) < 0.1f);
        ensure_near("forgotten", fsweather::flashAt(s, 1.6f), 0.f, 0.f);
    }

    template<> template<> void fsweathermath_object::test<83>()
    {
        set_test_name("strikes: no bolt beyond 4.5 km, most within it have one");
        fsweather::ThunderRng rng(3);
        ensure("5.5 km", !fsweather::makeStrike(rng, 5500.f).bolt);
        S32 bolts = 0;
        for (S32 i = 0; i < 200; ++i) if (fsweather::makeStrike(rng, 1000.f).bolt) ++bolts;
        ensure("85 percent of 200", bolts >= 140 && bolts <= 200);
    }

    template<> template<> void fsweathermath_object::test<84>()
    {
        set_test_name("strike: two to four strokes in order, 40 to 180 ms apart, random distance 300 m to 6 km, or close 80 to 250 m");
        fsweather::ThunderRng rng(5);
        for (S32 i = 0; i < 200; ++i)
        {
            const fsweather::Strike s = fsweather::makeStrike(rng, -1.f);
            ensure("distance", s.close ? (s.distance >= 80.f && s.distance <= 250.f) : (s.distance >= 300.f && s.distance <= 6000.f));
            ensure("leader", s.leader >= 0.05f && s.leader <= 0.12f);
            ensure("count", s.strokes.size() >= 2 && s.strokes.size() <= 4);
            ensure_near("first at the leader's end", s.strokes[0].at, s.leader, 1e-5f);
            for (size_t k = 1; k < s.strokes.size(); ++k)
            {
                const F32 gap = s.strokes[k].at - s.strokes[k - 1].at;
                ensure("gap", gap >= 0.04f - 1e-5f && gap <= 0.18f + 1e-5f);
                ensure("dimmer", s.strokes[k].amp >= 0.4f * s.strokes[0].amp - 1e-5f && s.strokes[k].amp <= s.strokes[0].amp);
            }
        }
    }

    template<> template<> void fsweathermath_object::test<85>()
    {
        set_test_name("bolt: 64 joined segments from the cloud base to the ground, forks thinner");
        fsweather::ThunderRng rng(9);
        for (S32 n = 0; n < 50; ++n)
        {
            const std::vector<fsweather::BoltSegment> b = fsweather::makeBolt(rng);
            std::vector<fsweather::BoltSegment> main, forks;
            for (const fsweather::BoltSegment& s : b)
            {
                ensure("above -50 (a)", s.a.mV[VZ] >= -50.f);
                ensure("above -50 (b)", s.b.mV[VZ] >= -50.f);
                (s.fork ? forks : main).push_back(s);
            }
            ensure_equals("64 main segments", (S32)main.size(), 64);
            for (size_t i = 0; i + 1 < main.size(); ++i) ensure("joined", main[i].b == main[i + 1].a);
            ensure("starts high", main[0].a.mV[VZ] >= 1200.f);
            ensure_near("ends on the ground", main[63].b.mV[VZ], 0.f, 1e-3f);
            ensure("forks exist", !forks.empty());
            for (const fsweather::BoltSegment& s : forks) ensure("fork weight", s.weight < 0.56f);
        }
        fsweather::ThunderRng r1(9);
        const std::vector<fsweather::BoltSegment> a = fsweather::makeBolt(r1);
        const std::vector<fsweather::BoltSegment> c = fsweather::makeBolt(r1);
        ensure("two bolts differ", !(a[5].b == c[5].b));
    }

    template<> template<> void fsweathermath_object::test<86>()
    {
        set_test_name("bolt forks: 2 to 5 of them");
        fsweather::ThunderRng rng(13);
        for (S32 n = 0; n < 100; ++n)
        {
            const std::vector<fsweather::BoltSegment> b = fsweather::makeBolt(rng);
            S32 first_weights = 0; // each fork's first segment is the only one of its weight run to start a new weight
            F32 w = -1.f;
            for (const fsweather::BoltSegment& s : b)
            {
                if (s.fork && s.weight != w) { ++first_weights; w = s.weight; }
            }
            ensure("2 to 5 forks", first_weights >= 2 && first_weights <= 5);
        }
    }

    template<> template<> void fsweathermath_object::test<87>()
    {
        set_test_name("bolt light: a fork ignores strokes after the first");
        fsweather::ThunderRng rng(17);
        const fsweather::Strike s = fsweather::makeStrike(rng, 1000.f);
        const F32 t = s.strokes[1].at + 0.02f;
        fsweather::Strike first = s;
        first.strokes.resize(1);
        ensure_near("fork", fsweather::boltLight(s, t, true), fsweather::boltLight(first, t, true), 1e-6f);
        ensure("main channel sees the second", fsweather::boltLight(s, t, false) > fsweather::boltLight(first, t, false));
    }

    template<> template<> void fsweathermath_object::test<88>()
    {
        set_test_name("thunder: clips by distance, gain floor");
        const F32 rs[] = { 0.f, 0.5f, 0.99f };
        for (F32 r : rs)
        {
            const fsweather::ThunderClip c = fsweather::thunderClip(800.f, r);
            ensure("near", c == fsweather::CLIP_CRACK1 || c == fsweather::CLIP_CRACK2 || c == fsweather::CLIP_DOUBLE);
        }
        ensure("middle", fsweather::thunderClip(2000.f, 0.2f) == fsweather::CLIP_ROLL);
        ensure("far", fsweather::thunderClip(5000.f, 0.3f) == fsweather::CLIP_FAR);
        ensure("gain floor", fsweather::thunderGain(6000.f) >= 0.12f);
        ensure_near("gain 1 km", fsweather::thunderGain(1000.f), 0.6f, 1e-5f);
        ensure_near("gain 3 km", fsweather::thunderGain(3000.f), 900.f / 3500.f, 1e-5f);
        ensure_near("gain 6 km", fsweather::thunderGain(6000.f), 900.f / 6500.f, 1e-5f);
        ensure("close is a crack", fsweather::thunderClip(150.f, 0.1f, true) == fsweather::CLIP_CRACK1
                                       && fsweather::thunderClip(150.f, 0.9f, true) == fsweather::CLIP_CRACK2);
    }

    template<> template<> void fsweathermath_object::test<89>()
    {
        set_test_name("rain mix: none without rain, equal power with it, a closed sky and height quieter");
        const fsweather::RainMix z = fsweather::rainMix(0.f, 1.f, 0.f, 15.f, 0.f, 0.f);
        ensure_near("no rain", z.light + z.heavy + z.roof, 0.f, 1e-6f);
        for (F32 rain = 0.1f; rain <= 1.001f; rain += 0.1f)
        {
            const fsweather::RainMix m = fsweather::rainMix(rain, 1.f, 0.f, 15.f, 0.f, 0.f);
            const F32 want = 0.55f * 0.55f * rain;
            ensure_near("equal power", (m.light / 0.49f) * (m.light / 0.49f) + m.heavy * m.heavy, want, 1e-3f);
        }
        const fsweather::RainMix open = fsweather::rainMix(0.5f, 1.f, 0.f, 15.f, 0.f, 0.f);
        const fsweather::RainMix shut = fsweather::rainMix(0.5f, 0.f, 0.f, 15.f, 0.f, 0.f);
        ensure_near("light closed", shut.light, 0.15f * open.light, 1e-5f);
        ensure_near("heavy closed", shut.heavy, 0.15f * open.heavy, 1e-5f);
        const fsweather::RainMix high = fsweather::rainMix(0.5f, 1.f, 0.f, 15.f, 40.f, 0.f);
        ensure_near("high", high.light + high.heavy, 0.25f * (open.light + open.heavy), 1e-5f);
    }

    template<> template<> void fsweathermath_object::test<90>()
    {
        set_test_name("rain mix: the roof loop needs cover, close above; under water it fades and the roof stops");
        ensure_near("little cover", fsweather::rainMix(1.f, 1.f, 0.3f, 3.f, 0.f, 0.f).roof, 0.f, 1e-6f);
        ensure("covered", fsweather::rainMix(1.f, 1.f, 0.9f, 3.f, 0.f, 0.f).roof > 0.f);
        const fsweather::RainMix dry = fsweather::rainMix(1.f, 1.f, 0.f, 15.f, 0.f, 0.f);
        const fsweather::RainMix wet = fsweather::rainMix(1.f, 1.f, 0.f, 15.f, 0.f, 3.f);
        ensure_near("heavy under water", wet.heavy, std::exp(-1.f) * 0.7f * dry.heavy, 1e-5f);
        ensure_near("no roof under water", fsweather::rainMix(1.f, 1.f, 0.9f, 3.f, 0.f, 3.f).roof, 0.f, 1e-6f);
    }

    template<> template<> void fsweathermath_object::test<91>()
    {
        set_test_name("thunder waits: 20 to 120 strikes in 10 minutes of downpour at the middle Strikes setting");
        fsweather::ThunderRng rng(12345);
        F32 next = fsweather::thunderNextWait(rng, 1.f, 0.5f, true);
        S32 strikes = 0;
        for (S32 t = 0; t < 600; ++t)
        {
            next -= 1.f;
            if (next <= 0.f)
            {
                ++strikes;
                next = fsweather::thunderNextWait(rng, 1.f, 0.5f, false);
            }
        }
        ensure("at least 20, got " + std::to_string(strikes), strikes >= 20);
        ensure("at most 120, got " + std::to_string(strikes), strikes <= 120);
    }

    template<> template<> void fsweathermath_object::test<92>()
    {
        set_test_name("thunder waits: always 2 to 480 s, at any rain and Strikes setting");
        fsweather::ThunderRng rng(777);
        for (F32 rain = 0.f; rain <= 1.001f; rain += 0.1f)
        {
            for (F32 f = 0.f; f <= 1.001f; f += 0.25f)
            {
                for (S32 i = 0; i < 200; ++i)
                {
                    const F32 w = fsweather::thunderNextWait(rng, rain, f, false);
                    ensure("in range", w >= 2.f && w <= 480.f);
                }
            }
        }
    }

    template<> template<> void fsweathermath_object::test<93>()
    {
        set_test_name("thunder waits: a storm just begun strikes within 3 to 8 s");
        fsweather::ThunderRng rng(99);
        for (S32 i = 0; i < 200; ++i)
        {
            const F32 w = fsweather::thunderNextWait(rng, 0.3f, 0.f, true);
            ensure("3..8", w >= 3.f && w <= 8.f);
        }
    }

    template<> template<> void fsweathermath_object::test<94>()
    {
        set_test_name("strike: 1 in 15 lands close (80-250 m) with a brighter flash, the rest 300 m to 6 km");
        fsweather::ThunderRng rng(2026);
        S32 close = 0;
        for (S32 i = 0; i < 3000; ++i)
        {
            const fsweather::Strike s = fsweather::makeStrike(rng, -1.f);
            if (s.close)
            {
                ++close;
                ensure("close range", s.distance >= 80.f && s.distance <= 250.f);
                ensure("close flash cap", s.strokes[0].amp <= 2.4f + 1e-5f && s.strokes[0].amp > 2.1f);
            }
            else
            {
                ensure("ordinary range", s.distance >= 300.f && s.distance <= 6000.f);
                ensure("ordinary flash cap", s.strokes[0].amp <= 1.6f + 1e-5f);
            }
        }
        ensure("rate 4-9 %", close >= 120 && close <= 270);
        ensure("given distance is never close", !fsweather::makeStrike(rng, 150.f).close);
    }

    template<> template<> void fsweathermath_object::test<95>()
    {
        set_test_name("storm boost: rain with thunder on 20 % heavier up to the max, snow and thunder off untouched");
        ensure_near("boosted", fsweather::stormBoost(0.5f, true, false, 1.f), 0.6f, 1e-6f);
        ensure_near("capped", fsweather::stormBoost(0.9f, true, false, 1.f), 1.f, 1e-6f);
        ensure_near("snow", fsweather::stormBoost(0.5f, true, true, 1.f), 0.5f, 1e-6f);
        ensure_near("thunder off", fsweather::stormBoost(0.5f, false, false, 1.f), 0.5f, 1e-6f);
    }

    // Footsteps: the oracle is the GLSL fs_rain_hash written out in floats
    static float t_fract(float x) { return x - std::floor(x); }
    static float t_hash(float px, float py)
    {
        float qx = t_fract(px * 0.1031f), qy = t_fract(py * 0.1031f), qz = t_fract(px * 0.1031f);
        const float d = qx * (qy + 33.33f) + qy * (qz + 33.33f) + qz * (qx + 33.33f);
        qx += d; qy += d; qz += d;
        return t_fract((qx + qy) * qz);
    }

    template<> template<> void fsweathermath_object::test<96>()
    {
        set_test_name("rainHash: the GLSL hash, at fixed points and in [0,1]");
        const float pts[][2] = { {0, 0}, {1, 0}, {3, 7}, {45, 100}, {127, 127}, {-5, 12} };
        for (const auto& p : pts)
            ensure_near("hash", fsweather::rainHash(p[0], p[1]), t_hash(p[0], p[1]), 1e-6f);
        for (int y = 0; y < 64; ++y)
            for (int x = 0; x < 64; ++x)
            {
                const float h = fsweather::rainHash((float)x, (float)y);
                ensure("hash range", h >= 0.f && h <= 1.f);
            }
    }

    template<> template<> void fsweathermath_object::test<97>()
    {
        set_test_name("rainNoise: cells equal the hash, range, period");
        ensure_near("origin", fsweather::rainNoise(0.f, 0.f, 128.f), fsweather::rainHash(0.f, 0.f), 1e-6f);
        ensure_near("cell", fsweather::rainNoise(5.f, 9.f, 128.f), fsweather::rainHash(5.f, 9.f), 1e-6f);
        // wrapped cell: 130 -> 2
        ensure_near("wrap cell", fsweather::rainNoise(130.f, 3.f, 128.f), fsweather::rainHash(2.f, 3.f), 1e-6f);
        for (int y = 0; y < 64; ++y)
            for (int x = 0; x < 64; ++x)
            {
                const float px = x * 0.73f, py = y * 0.41f;
                const float n = fsweather::rainNoise(px, py, 128.f);
                ensure("noise range", n >= 0.f && n <= 1.f);
                ensure_near("period x", fsweather::rainNoise(px + 128.f, py, 128.f), n, 1e-5f);
                ensure_near("period y", fsweather::rainNoise(px, py + 128.f, 128.f), n, 1e-5f);
            }
    }

    template<> template<> void fsweathermath_object::test<98>()
    {
        set_test_name("groundPattern: the two octaves, 0.65 and 0.35");
        const float gx = 37.3f, gy = 411.9f;
        const float want = fsweather::rainNoise(gx / 6.f, gy / 6.f, 128.f) * 0.65f + fsweather::rainNoise(gx / 2.f, gy / 2.f, 384.f) * 0.35f;
        ensure_near("pattern", fsweather::groundPattern(gx, gy), want, 1e-6f);
    }

    template<> template<> void fsweathermath_object::test<99>()
    {
        set_test_name("puddleAt: 0 below the threshold, 1 above, monotone in level");
        for (float level : { 0.1f, 0.5f, 1.f })
        {
            const float th = fsweather::puddleThreshold(level);
            ensure_near("below", fsweather::puddleAt(th - 0.01f, level), 0.f, 1e-6f);
            ensure_near("above", fsweather::puddleAt(th + 0.05f, level), 1.f, 1e-6f);
        }
        float prev = -1.f;
        for (int i = 0; i <= 20; ++i)
        {
            const float v = fsweather::puddleAt(0.6f, i / 20.f);
            ensure("monotone", v >= prev);
            prev = v;
        }
    }

    template<> template<> void fsweathermath_object::test<100>()
    {
        set_test_name("snowCoverAt: none at level 0, full at 0.6, a mix at 0.15");
        bool zero = false, one = false;
        for (int i = 0; i <= 100; ++i)
        {
            const float p = i / 100.f;
            ensure_near("none", fsweather::snowCoverAt(p, 0.f), 0.f, 1e-6f);
            ensure_near("full", fsweather::snowCoverAt(p, 0.6f), 1.f, 1e-6f);
            const float v = fsweather::snowCoverAt(p, 0.15f);
            zero |= v == 0.f;
            one |= v == 1.f;
        }
        ensure("some bare at 0.15", zero);
        ensure("some covered at 0.15", one);
    }

    template<> template<> void fsweathermath_object::test<101>()
    {
        set_test_name("chooseStep: snow beats puddle beats wet, and the gates");
        using namespace fsweather;
        StepInputs in;
        in.weather_on = true; in.lying_snow = true; in.puddles_on = true;
        in.snow_level = 0.6f; in.wet_level = 1.f; in.puddle_level = 1.f;
        in.pattern = 1.f; in.normal_z = 0.98f; in.outdoors = true;
        ensure("snow", chooseStep(in) == STEP_SNOW);
        StepInputs p = in; p.lying_snow = false;
        ensure("puddle", chooseStep(p) == STEP_PUDDLE);
        StepInputs w = p; w.puddles_on = false;
        ensure("wet", chooseStep(w) == STEP_WET);
        StepInputs n = in; n.outdoors = false;
        ensure("indoors snow", chooseStep(n) == STEP_NORMAL);
        n.lying_snow = false;
        ensure("indoors puddle", chooseStep(n) == STEP_NORMAL);
        n.puddles_on = false;
        ensure("indoors wet", chooseStep(n) == STEP_NORMAL);
        StepInputs s = in; s.normal_z = 0.6f;
        ensure("steep: not snow", chooseStep(s) != STEP_SNOW);
        s.normal_z = 0.9f;
        ensure("tilted: snow", chooseStep(s) == STEP_SNOW);
        s.lying_snow = false;
        ensure("tilted: not puddle", chooseStep(s) == STEP_WET);
        StepInputs off = in; off.weather_on = false;
        ensure("weather off", chooseStep(off) == STEP_NORMAL);
        StepInputs lo = in; lo.snow_level = 0.1f;
        ensure("level 0.1 no snow", chooseStep(lo) != STEP_SNOW);
        StepInputs dry = w; dry.wet_level = 0.2f;
        ensure("wet 0.2 no wet", chooseStep(dry) == STEP_NORMAL);
        StepInputs gentle = p; gentle.normal_z = 0.975f;
        ensure("normal z 0.975: not puddle", chooseStep(gentle) == STEP_WET);
    }

    template<> template<> void fsweathermath_object::test<102>()
    {
        set_test_name("TakePicker: never repeats, reaches every take");
        fsweather::ThunderRng rng(42);
        fsweather::TakePicker pk;
        bool seen[6] = {};
        U32 prev = ~0u;
        for (int i = 0; i < 1000; ++i)
        {
            const U32 t = pk.pick(6, rng.next());
            ensure("range", t < 6);
            ensure("no repeat", t != prev);
            seen[t] = true;
            prev = t;
        }
        for (bool b : seen) ensure("every take", b);
        ensure("single take", fsweather::TakePicker().pick(1, 0.5f) == 0);
    }

    template<> template<> void fsweathermath_object::test<103>()
    {
        set_test_name("hushGain: 0.3 x snow x (0.35 + 0.65 openness)");
        ensure_near("open", fsweather::hushGain(1.f, 1.f), 0.25f, 1e-6f);
        ensure_near("closed", fsweather::hushGain(1.f, 0.f), 0.0875f, 1e-6f);
        ensure_near("no snow", fsweather::hushGain(0.f, 1.f), 0.f, 1e-6f);
        ensure_near("clamped", fsweather::hushGain(2.f, 3.f), 0.25f, 1e-6f);
    }

    template<> template<> void fsweathermath_object::test<104>()
    {
        set_test_name("chooseStep: below the water line the normal step plays");
        using namespace fsweather;
        StepInputs in;
        in.weather_on = true; in.lying_snow = true; in.puddles_on = true;
        in.snow_level = 0.6f; in.wet_level = 1.f; in.puddle_level = 1.f;
        in.pattern = 1.f; in.normal_z = 1.f; in.outdoors = true; in.below_water = true;
        ensure("snow under water", chooseStep(in) == STEP_NORMAL);
        in.lying_snow = false;
        ensure("puddle under water", chooseStep(in) == STEP_NORMAL);
        in.puddles_on = false;
        ensure("wet under water", chooseStep(in) == STEP_NORMAL);
        in.below_water = false;
        ensure("wet above water", chooseStep(in) == STEP_WET);
    }

    // A foot's elevation over 5 s at 60 fps: lowest at `low`, lifted by up to `lift` for half of each 1 s stride
    static int count_footfalls(F32 low, F32 lift, F32 phase, F32 jitter = 0.f)
    {
        fsweather::FootfallDetector d;
        int steps = 0;
        for (int i = 0; i < 300; ++i)
        {
            const F64 t = i / 60.0;
            const F32 e = low + lift * std::max(0.f, (F32)std::sin(6.283185307179586 * (t + phase)))
                        + jitter * (F32)std::sin(t * 97.0);
            steps += d.update(e, t) ? 1 : 0;
        }
        return steps;
    }

    template<> template<> void fsweathermath_object::test<105>()
    {
        set_test_name("FootfallDetector: heels 0.12 m off the ground step once per foot per stride");
        ensure_equals("left", count_footfalls(0.12f, 0.15f, 0.f), 5);
        ensure_equals("right", count_footfalls(0.12f, 0.15f, 0.5f), 5);
        ensure_equals("heels with 1 cm jitter", count_footfalls(0.12f, 0.15f, 0.f, 0.01f), 5);
        ensure_equals("hovering 0.4 m", count_footfalls(0.4f, 0.12f, 0.f), 5);
    }

    template<> template<> void fsweathermath_object::test<106>()
    {
        set_test_name("FootfallDetector: standing still or 2 cm of jitter is no step, nor a restart after a gap");
        ensure_equals("standing", count_footfalls(0.12f, 0.f, 0.f), 0);
        ensure_equals("jitter 2 cm", count_footfalls(0.12f, 0.f, 0.f, 0.02f), 0);
        fsweather::FootfallDetector d;
        ensure("lifted", !d.update(0.3f, 0.0));
        ensure("down after 3 s without the animation", !d.update(0.12f, 3.0));
    }

    template<> template<> void fsweathermath_object::test<107>()
    {
        set_test_name("FootfallDetector: flat feet (baseline <= 0) step exactly as the old 0.05 m rule, once warmed up");
        for (F32 phase : { 0.f, 0.3f, 0.5f })
        {
            fsweather::FootfallDetector d;
            bool was_on_ground = true;
            int steps = 0;
            for (int i = 0; i < 300; ++i)
            {
                const F64 t = i / 60.0;
                const F32 e = std::max(-0.02f, 0.2f * (F32)std::sin(6.283185307179586 * (t + phase)) + 0.003f * (F32)std::sin(t * 97.0));
                const bool on_ground = e <= 0.05f;
                const bool old_step = on_ground && !was_on_ground;
                was_on_ground = on_ground;
                const bool step = d.update(e, t);
                if (t < 1.5) continue; // a cold start takes its first baseline from the first sample
                ensure_equals("same frame", step, old_step);
                steps += old_step ? 1 : 0;
            }
            ensure("steps happen", steps >= 3);
        }
    }

    template<> template<> void fsweathermath_object::test<108>()
    {
        set_test_name("FootfallDetector: feet resting a few mm up still step on a shallow 0.07 m lift");
        fsweather::FootfallDetector d;
        int steps = 0;
        for (int i = 0; i < 300; ++i)
        {
            const F64 t = i / 60.0;
            const F32 e = 0.005f + 0.035f * (1.f - (F32)std::cos(6.283185307179586 * t)); // 0.005 .. 0.075 m, 1 Hz
            const bool step = d.update(e, t);
            if (t >= 1.5) steps += step ? 1 : 0;
        }
        ensure("one step a stride", steps >= 3 && steps <= 4);
    }

    template<> template<> void fsweathermath_object::test<109>()
    {
        set_test_name("puddle grid: corner and shift, a jump over the grid starts over");
        using namespace fsweather;
        ensure_equals(gridCorner(100.0, 0.05, 512), (S64)(2000 - 256));
        GridShift s = gridShift(0, 0, 3, -2, 512);
        ensure(!s.restart); ensure_equals(s.x, 3); ensure_equals(s.y, -2);
        ensure(gridShift(0, 0, 512, 0, 512).restart);
    }

    template<> template<> void fsweathermath_object::test<110>()
    {
        set_test_name("puddleDip: scales with foot length and speed, both clamped");
        using namespace fsweather;
        ensure_distance(puddleDip(0.25f, 0.f), -0.0105f, 1e-5f);
        ensure_distance(puddleDip(0.25f, 3.f), -0.015f * 1.6f, 1e-5f);
        ensure_distance(puddleDip(10.f, 0.f), -0.015f * 2.f * 0.7f, 1e-5f);
    }

    template<> template<> void fsweathermath_object::test<111>()
    {
        set_test_name("footSourceKind: dip on press, drag when moving, calm when still");
        using namespace fsweather;
        ensure_equals(footSourceKind(PRESS, 0.f), FOOT_DIP);
        ensure_equals(footSourceKind(NONE, 0.03f), FOOT_DRAG);
        ensure_equals(footSourceKind(NONE, 0.f), FOOT_NONE);
    }

    template<> template<> void fsweathermath_object::test<112>()
    {
        set_test_name("keepMaps: held 6 s after the last source, never when the feature is off");
        using namespace fsweather;
        ensure(keepMaps(true, 10.f, 4.5f));
        ensure(!keepMaps(true, 10.f, 3.9f));
        ensure(!keepMaps(false, 10.f, 10.f));
    }

    template<> template<> void fsweathermath_object::test<113>()
    {
        set_test_name("shelterNeedsRedraw: invalid, changed, 1 s old or moved 4 m redraw; otherwise held");
        using namespace fsweather;
        const LLVector3 at(100.f, 100.f, 30.f);
        ensure("never drawn redraws", shelterNeedsRedraw(false, at, at, 0.f, false));
        ensure("changed inputs redraw", shelterNeedsRedraw(true, at, at, 0.f, true));
        ensure("half a second still is held", !shelterNeedsRedraw(true, at, at, 0.5f, false));
        ensure("one second old redraws", shelterNeedsRedraw(true, at, at, 1.f, false));
        ensure("3.9 m east is held", !shelterNeedsRedraw(true, at, LLVector3(103.9f, 100.f, 30.f), 0.1f, false));
        ensure("4 m east redraws", shelterNeedsRedraw(true, at, LLVector3(104.f, 100.f, 30.f), 0.1f, false));
        ensure("4 m diagonally redraws", shelterNeedsRedraw(true, at, LLVector3(102.83f, 102.83f, 30.f), 0.1f, false));
        ensure("4 m up redraws", shelterNeedsRedraw(true, at, LLVector3(100.f, 100.f, 34.f), 0.1f, false));
    }

    template<> template<> void fsweathermath_object::test<114>()
    {
        set_test_name("parseWeatherCommand: rain with an amount");
        using namespace fsweather;
        ScriptWeather w;
        ensure("valid", parseWeatherCommand("weather: rain 70", w) == CommandParse::Valid);
        ensure_equals("kind", (int)w.kind, (int)ScriptWeather::RAIN);
        ensure_near("amount", w.amount, 0.7f, 1e-5f);
        ensure("no wind", !w.has_wind);
        ensure("no from", !w.has_from);
        ensure_equals("thunder", w.thunder, 0u);
    }

    template<> template<> void fsweathermath_object::test<115>()
    {
        set_test_name("parseWeatherCommand: case, spaces, snow with wind and from");
        using namespace fsweather;
        ScriptWeather w;
        ensure("valid", parseWeatherCommand("  WEATHER: Snow 40 wind 10 30 from 270", w) == CommandParse::Valid);
        ensure_equals("kind", (int)w.kind, (int)ScriptWeather::SNOW);
        ensure_near("amount", w.amount, 0.4f, 1e-5f);
        ensure("wind", w.has_wind);
        ensure_near("lull", w.wind_min, 0.1f, 1e-5f);
        ensure_near("gust", w.wind_max, 0.3f, 1e-5f);
        ensure("from", w.has_from);
        ensure_near("from deg", w.from, 270.f, 1e-4f);
    }

    template<> template<> void fsweathermath_object::test<116>()
    {
        set_test_name("parseWeatherCommand: default amount and off");
        using namespace fsweather;
        ScriptWeather w;
        ensure("rain valid", parseWeatherCommand("weather: rain", w) == CommandParse::Valid);
        ensure_near("default amount", w.amount, 0.5f, 1e-5f);
        ensure("off valid", parseWeatherCommand("weather: off", w) == CommandParse::Valid);
        ensure_equals("off kind", (int)w.kind, (int)ScriptWeather::OFF);
    }

    template<> template<> void fsweathermath_object::test<117>()
    {
        set_test_name("parseWeatherCommand: thunder only for rain, clamped to 3");
        using namespace fsweather;
        ScriptWeather w;
        ensure("rain", parseWeatherCommand("weather: rain 90 thunder 2", w) == CommandParse::Valid);
        ensure_equals("rain thunder", w.thunder, 2u);
        ensure("snow", parseWeatherCommand("weather: snow 50 thunder 2", w) == CommandParse::Valid);
        ensure_equals("snow thunder", w.thunder, 0u);
        ensure("big", parseWeatherCommand("weather: rain 50 thunder 9", w) == CommandParse::Valid);
        ensure_equals("clamped", w.thunder, 3u);
    }

    template<> template<> void fsweathermath_object::test<118>()
    {
        set_test_name("parseWeatherCommand: clamps amount, gust raised to lull, negative from wraps");
        using namespace fsweather;
        ScriptWeather w;
        ensure("valid", parseWeatherCommand("weather: rain 150 wind 50 20 from -90", w) == CommandParse::Valid);
        ensure_near("amount", w.amount, 1.f, 1e-5f);
        ensure_near("lull", w.wind_min, 0.5f, 1e-5f);
        ensure_near("gust", w.wind_max, 0.5f, 1e-5f);
        ensure_near("from", w.from, 270.f, 1e-4f);
    }

    template<> template<> void fsweathermath_object::test<119>()
    {
        set_test_name("parseWeatherCommand: unknown word and its numbers are skipped");
        using namespace fsweather;
        ScriptWeather w;
        ensure("valid", parseWeatherCommand("weather: rain 70 sparkle 3 wind 10 20", w) == CommandParse::Valid);
        ensure_near("amount", w.amount, 0.7f, 1e-5f);
        ensure("wind", w.has_wind);
        ensure_near("lull", w.wind_min, 0.1f, 1e-5f);
        ensure_near("gust", w.wind_max, 0.2f, 1e-5f);
    }

    template<> template<> void fsweathermath_object::test<120>()
    {
        set_test_name("parseWeatherCommand: malformed text is Invalid and leaves out unchanged");
        using namespace fsweather;
        ScriptWeather w;
        w.kind = ScriptWeather::SNOW;
        w.amount = 0.9f;
        const ScriptWeather before = w;
        const char* bad[] = { "weather: rain abc", "weather:", "weather: hail", "weather: rain 70 wind 10" };
        for (const char* s : bad)
        {
            ensure(std::string("invalid: ") + s, parseWeatherCommand(s, w) == CommandParse::Invalid);
            ensure(std::string("unchanged: ") + s, w == before);
        }
    }

    template<> template<> void fsweathermath_object::test<121>()
    {
        set_test_name("parseWeatherCommand: other text is NotController");
        using namespace fsweather;
        ScriptWeather w;
        ensure("hello", parseWeatherCommand("hello", w) == CommandParse::NotController);
        ensure("empty", parseWeatherCommand("", w) == CommandParse::NotController);
        ensure("prefix inside", parseWeatherCommand("the weather: rain", w) == CommandParse::NotController);
    }

    template<> template<> void fsweathermath_object::test<122>()
    {
        set_test_name("parseWeatherCommand: only the first line counts");
        using namespace fsweather;
        ScriptWeather w;
        ensure("valid", parseWeatherCommand("weather: snow 40\nsecond line", w) == CommandParse::Valid);
        ensure_equals("kind", (int)w.kind, (int)ScriptWeather::SNOW);
        ensure_near("amount", w.amount, 0.4f, 1e-5f);
    }

    template<> template<> void fsweathermath_object::test<123>()
    {
        set_test_name("thunderStrikes maps 1/2/3 to 0, 0.5, 1");
        using namespace fsweather;
        ensure_near("1", thunderStrikes(1), 0.f, 1e-6f);
        ensure_near("2", thunderStrikes(2), 0.5f, 1e-6f);
        ensure_near("3", thunderStrikes(3), 1.f, 1e-6f);
    }

    template<> template<> void fsweathermath_object::test<124>()
    {
        set_test_name("controllerRank: parcel owner 2, region owner or trusted 1, null never");
        using namespace fsweather;
        LLUUID parcel, region, other;
        parcel.generate(); region.generate(); other.generate();
        ensure_equals("parcel owner", controllerRank(parcel, parcel, region, false), 2);
        ensure_equals("region owner", controllerRank(region, parcel, region, false), 1);
        ensure_equals("other", controllerRank(other, parcel, region, false), 0);
        ensure_equals("trusted other", controllerRank(other, parcel, region, true), 1);
        ensure_equals("parcel owner and trusted", controllerRank(parcel, parcel, region, true), 2);
        ensure_equals("null owner null parcel trusted", controllerRank(LLUUID::null, LLUUID::null, region, true), 0);
        ensure_equals("parcel == region", controllerRank(parcel, parcel, parcel, false), 2);
    }

    template<> template<> void fsweathermath_object::test<125>()
    {
        set_test_name("normalizeUsername and parseTrustedNames");
        using namespace fsweather;
        ensure_equals("a", normalizeUsername("Ann Resident"), std::string("ann"));
        ensure_equals("b", normalizeUsername("ann.resident"), std::string("ann"));
        ensure_equals("c", normalizeUsername("Bob Smith"), std::string("bob.smith"));
        ensure_equals("d", normalizeUsername("  BOB.Smith "), std::string("bob.smith"));
        std::set<std::string> want = { "ann", "bob.smith", "cat.dee" };
        ensure("list", parseTrustedNames("Ann Resident, bob.smith, Cat Dee") == want);
        ensure("empty", parseTrustedNames("").empty());
        std::set<std::string> ab = { "ann", "bob" };
        ensure("gaps", parseTrustedNames("ann,,bob") == ab);
    }

    template<> template<> void fsweathermath_object::test<126>()
    {
        set_test_name("chooseController: rank, nearest, 2 m hysteresis");
        using namespace fsweather;
        LLUUID a, b, none, gone;
        a.generate(); b.generate(); gone.generate();
        std::vector<ControllerCandidate> c = { { a, 1, 10.f }, { b, 2, 50.f } };
        ensure("higher rank wins", chooseController(c, none) == b);
        c = { { a, 2, 10.f }, { b, 2, 9.f } };
        ensure("current stays", chooseController(c, a) == a);
        c = { { a, 2, 10.f }, { b, 2, 7.9f } };
        ensure("clearly nearer wins", chooseController(c, a) == b);
        c = { { a, 2, 10.f }, { b, 2, 9.f } };
        ensure("no current picks nearest", chooseController(c, none) == b);
        c = { { a, 0, 1.f }, { b, 0, 2.f } };
        ensure("rank 0 never", chooseController(c, none).isNull());
        c = { { a, 1, 10.f }, { b, 1, 20.f } };
        ensure("current missing picks best", chooseController(c, gone) == a);
        ensure("empty", chooseController({}, a).isNull());
    }

    template<> template<> void fsweathermath_object::test<127>()
    {
        set_test_name("advanceScriptHold: on at once, off after 10 s lost; scriptApplyDue at 0.5 s");
        using namespace fsweather;
        ScriptHold s;
        ensure("found", advanceScriptHold(s, 0.1f, true));
        for (int i = 0; i < 99; ++i) ensure("still holding", advanceScriptHold(s, 0.1f, false));
        advanceScriptHold(s, 0.1f, false);
        ensure("past 10 s", !advanceScriptHold(s, 0.1f, false));
        ensure("found again", advanceScriptHold(s, 0.1f, true));
        ensure_near("lost_for reset", s.lost_for, 0.f, 1e-6f);
        ScriptHold p;
        p.since_apply = 0.4f;
        ensure("0.4 not due", !scriptApplyDue(p));
        p.since_apply = 0.5f;
        ensure("0.5 due", scriptApplyDue(p));
        ScriptHold q;
        q.since_apply = 0.f;
        advanceScriptHold(q, 0.25f, false);
        ensure_near("since_apply grows", q.since_apply, 0.25f, 1e-6f);
    }

    template<> template<> void fsweathermath_object::test<128>()
    {
        set_test_name("weatherGates: all 16 combinations");
        using namespace fsweather;
        // user_on, keep_ready, sim_hold, sim_off -> loaded, showing
        const bool rows[16][6] = {
            { false, false, false, false, false, false },
            { true, false, false, false, true, true },
            { false, true, false, false, true, false },
            { true, true, false, false, true, true },
            { false, false, true, false, true, true },
            { true, false, true, false, true, true },
            { false, true, true, false, true, true },
            { true, true, true, false, true, true },
            { false, false, false, true, false, false },
            { true, false, false, true, true, true },
            { false, true, false, true, true, false },
            { true, true, false, true, true, true },
            { false, false, true, true, true, false },
            { true, false, true, true, true, false },
            { false, true, true, true, true, false },
            { true, true, true, true, true, false },
        };
        for (int m = 0; m < 16; ++m)
        {
            const bool* r = rows[m];
            const WeatherGates g = weatherGates(r[0], r[1], r[2], r[3]);
            ensure_equals("loaded " + std::to_string(m), g.loaded, r[4]);
            ensure_equals("showing " + std::to_string(m), g.showing, r[5]);
        }
    }

    // </FS:Trish>
}
