/**
 * @file fsprecipitation.cpp
 * @brief Weather: the rain and snow draw pass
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

#include "fsprecipitation.h"
#include "fsrender/post/fsfsr.h"

#include "fsreversez.h"
#include "fsshelter.h"
#include "fsthunder.h" // Weather: lightning bolts
#include "fsweather.h"
#include "fsweathermath.h"
#include "llagent.h"
#include "llframetimer.h"
#include "llenvironment.h"
#include "llglslshader.h"
#include "llglstates.h"
#include "llrender.h"
#include "llvertexbuffer.h"
#include "llviewercamera.h"
#include "llviewercontrol.h"
#include "llviewershadermgr.h"
#include "pipeline.h"

#include "glm/gtc/type_ptr.hpp"

#include <cmath>

extern bool gCubeSnapshot;

namespace
{
    // The quad every drop is drawn from: x across, y along, triangle strip order
    LLPointer<LLVertexBuffer> sQuad;

    const F32 BOX[3] = { 44.f, 44.f, 30.f };
    const F32 FULL_COUNT = 135000.f; // amount 1 at high quality; tested in-world as heavy enough
    const F64 SPLASH_BOX = 36.0; // metres; SPLASH_BOX in fsPrecipitationV.glsl
    const F32 SPLASH_FULL_SPOTS = 4000.f; // amount 1 at high quality
    const U32 SPLASH_DROPLETS = 6; // per spot, the 6u in splash()
    const F32 QUALITY_SHARE[3] = { 0.45f, 0.7f, 1.f };
    // CYCLE in fsPrecipitationV.glsl: every fall and flutter there takes whole turns of it
    const F64 CYCLE = 600.0;

    // x modulo m in [0, m), in double so it stays exact far from the origin
    F32 wrap(F64 x, F64 m)
    {
        F64 r = std::fmod(x, m);
        if (r < 0.0)
        {
            r += m;
        }
        return (F32)llclamp(r, 0.0, m);
    }

    // Weather: lightning bolts, two camera facing ribbons per segment (core and halo), built each frame
    // a bolt is lit; nothing is made or drawn without one
    LLPointer<LLVertexBuffer> sBolts;

    struct BoltVert { LLVector3 pos; LLColor4U color; F32 across; };

    // a -> b relative to the camera; 1.08 x as long so neighbours meet
    void addRibbon(std::vector<BoltVert>& out, const LLVector3& a, const LLVector3& b, F32 width, const LLColor4U& color)
    {
        const LLVector3 mid = (a + b) * 0.5f;
        const LLVector3 half = (b - a) * 0.54f;
        LLVector3 side = half % mid; // across the segment, facing the camera
        const F32 len = side.length();
        if (len < 1e-6f)
        {
            return;
        }
        side *= 0.5f * width / len;
        const LLVector3 p0 = mid - half - side, p1 = mid - half + side, p2 = mid + half - side, p3 = mid + half + side;
        out.push_back({ p0, color, -1.f });
        out.push_back({ p1, color, 1.f });
        out.push_back({ p2, color, -1.f });
        out.push_back({ p2, color, -1.f });
        out.push_back({ p1, color, 1.f });
        out.push_back({ p3, color, 1.f });
    }

    LLColor4U boltColor(const LLColor3& near_c, const LLColor3& far_c, F32 air, F32 alpha)
    {
        const LLColor3 c = lerp(far_c, near_c, air);
        return LLColor4U((U8)ll_round(c.mV[0]), (U8)ll_round(c.mV[1]), (U8)ll_round(c.mV[2]),
                         (U8)ll_round(llclamp(alpha, 0.f, 1.f) * 255.f));
    }

    // Additive into the HDR scene and its glow (alpha), behind anything the scene drew. Call with the screen bound.
    void drawBolts(const LLVector3& cam_agent, const glm::mat4& view_rot, const glm::mat4& proj, const glm::mat4& inv_proj)
    {
        LLGLSLShader& shader = gFSLightningProgram;
        if (!FSThunder::instanceExists() || !shader.isComplete())
        {
            return;
        }
        static std::vector<BoltVert> verts;
        verts.clear();
        const F32 reach_far = 0.97f * LLViewerCamera::getInstance()->getFar();
        FSThunder::instance().forEachBolt(
            [&](const std::vector<fsweather::BoltSegment>& segments, const LLVector3& origin, const LLVector2& dir,
                F32 distance, F32 light_main, F32 light_fork, F32 leader_reach)
            {
                const F32 air = std::exp(-distance / 3500.f);
                const F32 dim = 0.35f + 0.65f * air;
                const LLVector3 across(-dir.mV[VY], dir.mV[VX], 0.f);
                const LLVector3 away(dir.mV[VX], dir.mV[VY], 0.f);
                // the segments are around the strike's own foot (y = 0 there): out along dir by the distance
                const LLVector3 base = origin - cam_agent + away * distance;
                auto place = [&](const LLVector3& p)
                { return base + across * p.mV[VX] + away * p.mV[VY] + LLVector3(0.f, 0.f, p.mV[VZ]); };
                F32 farthest = 0.f;
                for (const fsweather::BoltSegment& s : segments)
                {
                    farthest = llmax(farthest, place(s.a).length(), place(s.b).length());
                }
                // beyond the draw distance: toward the camera, the same size on screen, behind all the frame draws
                const F32 scale = farthest > reach_far ? reach_far / farthest : 1.f;
                const F32 top = segments[0].a.mV[VZ];
                const F32 base_width = (2.f + 0.0025f * distance) * scale;
                for (const fsweather::BoltSegment& s : segments)
                {
                    F32 lit;
                    if (leader_reach >= 0.f)
                    {
                        // the leader: the segments it has reached from the top, faint; no forks yet
                        lit = !s.fork && llmax(s.a.mV[VZ], s.b.mV[VZ]) >= top * (1.f - leader_reach) ? 0.25f * s.weight * dim : 0.f;
                    }
                    else
                    {
                        lit = (s.fork ? light_fork : light_main) * s.weight * dim;
                    }
                    if (lit < 0.02f)
                    {
                        continue;
                    }
                    const LLVector3 a = place(s.a) * scale, b = place(s.b) * scale;
                    const F32 width = base_width * llmax(s.weight, 0.35f);
                    addRibbon(verts, a, b, 7.f * width,
                              boltColor(LLColor3(150.f, 160.f, 255.f), LLColor3(130.f, 138.f, 190.f), air, lit * 90.f / 255.f));
                    addRibbon(verts, a, b, width,
                              boltColor(LLColor3(240.f, 242.f, 255.f), LLColor3(185.f, 192.f, 225.f), air, lit));
                }
            });
        if (verts.empty())
        {
            return;
        }

        const U32 count = (U32)verts.size();
        if (sBolts.isNull() || sBolts->getNumVerts() < count)
        {
            LLPointer<LLVertexBuffer> vb = new LLVertexBuffer(LLVertexBuffer::MAP_VERTEX | LLVertexBuffer::MAP_COLOR |
                                                              LLVertexBuffer::MAP_TEXCOORD0);
            if (!vb->allocateBuffer(count + count / 2, 0)) // room to grow as the forks light
            {
                sBolts = nullptr;
                return;
            }
            sBolts = vb;
        }
        LLStrider<LLVector3> pos;
        LLStrider<LLColor4U> color;
        LLStrider<LLVector2> tc;
        if (!sBolts->getVertexStrider(pos) || !sBolts->getColorStrider(color) || !sBolts->getTexCoord0Strider(tc))
        {
            return;
        }
        for (const BoltVert& v : verts)
        {
            *(pos++) = v.pos;
            *(color++) = v.color;
            (tc++)->set(v.across, 0.f);
        }
        sBolts->unmapBuffer();

        static LLStaticHashedString s_view_rot("fs_view_rot");
        static LLStaticHashedString s_proj("fs_proj");
        static LLStaticHashedString s_inv_proj("fs_inv_proj");
        gPipeline.bindDeferredShader(shader); // scene depth, screen size
        shader.uniformMatrix4fv(s_view_rot, 1, GL_FALSE, glm::value_ptr(view_rot));
        shader.uniformMatrix4fv(s_proj, 1, GL_FALSE, glm::value_ptr(proj));
        shader.uniformMatrix4fv(s_inv_proj, 1, GL_FALSE, glm::value_ptr(inv_proj));
        gGL.setColorMask(true, true); // the light into the glow too
        gGL.setSceneBlendType(LLRender::BT_ADD);
        sBolts->setBuffer();
        sBolts->drawArrays(LLRender::TRIANGLES, 0, count);
        gGL.setSceneBlendType(LLRender::BT_ALPHA);
        gGL.setColorMask(true, false);
        gPipeline.unbindDeferredShader(shader);
    }
}

void FSPrecipitation::release()
{
    sQuad = nullptr;
    sBolts = nullptr; // Weather: lightning bolts
}

namespace
{
    enum class Part { All, Scene, Display };
    void render_part(Part part, LLRenderTarget* display_target);
    // The scene camera, as render_scene() found it: after the upscale the current matrices may no longer be the
    // camera's, and the drops' depth test against the walls and roofs then let them through indoors
    glm::mat4 sSceneView;
    glm::mat4 sSceneProj;
    U32 sSceneFrame = 0;
}

void FSPrecipitation::render()
{
    render_part(Part::All, nullptr);
}

void FSPrecipitation::render_scene()
{
    render_part(Part::Scene, nullptr);
}

void FSPrecipitation::render_display(LLRenderTarget& target)
{
    render_part(Part::Display, &target);
}

namespace
{
void render_part(Part part, LLRenderTarget* display_target)
{
    if (!FSWeather::instanceExists())
    {
        return;
    }
    const FSWeather& weather = FSWeather::instance();
    const bool display = part == Part::Display;
    LLGLSLShader& shader = display ? gFSPrecipitationDisplayProgram : gFSPrecipitationProgram;
    if (!weather.active() || gCubeSnapshot || LLPipeline::sUnderWaterRender || LLPipeline::sReflectionRender ||
        LLPipeline::sShadowRender || LLPipeline::sImpostorRender || LLPipeline::sRenderingHUDs || !shader.isComplete() ||
        !gPipeline.mRT || !gPipeline.mRT->screen.isComplete())
    {
        return;
    }
    const F32 SNOW_SHARE = 2.2f; // snow at amount 1 is denser than rain; 1.6 tested in-world as too light for a blizzard
    const F32 amount = llclamp(weather.amount(), 0.f, 1.f);
    // Weather: snow density setting; at 3 the most is about 900k instances, no buffers sized by it
    const U32 count = (U32)(amount * FULL_COUNT * (weather.snow() ? SNOW_SHARE * weather.snowDensity() : 1.f) *
                            QUALITY_SHARE[llmin(weather.quality(), 2U)] + 0.5f);
    if (count == 0)
    {
        return;
    }

    LL_PROFILE_ZONE_SCOPED_CATEGORY_PIPELINE;
    LL_PROFILE_GPU_ZONE("precipitation");

    if (sQuad.isNull())
    {
        LLPointer<LLVertexBuffer> vb = new LLVertexBuffer(LLVertexBuffer::MAP_VERTEX);
        if (!vb->allocateBuffer(4, 0))
        {
            return;
        }
        LLStrider<LLVector3> vert;
        vb->getVertexStrider(vert);
        (vert++)->set(-1.f, -1.f, 0.f);
        (vert++)->set(1.f, -1.f, 0.f);
        (vert++)->set(-1.f, 1.f, 0.f);
        (vert++)->set(1.f, 1.f, 0.f);
        vb->unmapBuffer();
        sQuad = vb;
    }

    const bool snow = weather.snow();
    const fsweather::WindState& wind = weather.wind();
    const F32 wind_speed = wind.velocity.length();
    const LLVector2 wind_dir = wind_speed > 1e-4f ? wind.velocity * (1.f / wind_speed) : LLVector2(0.f, 0.f);

    // The tile is fixed to global coordinates, which don't jump at region crossings as agent space
    // does. Its offset from the camera is wrapped here in double precision, so the shader only
    // ever sees numbers smaller than the box.
    const LLVector3 cam_agent = LLViewerCamera::getInstance()->getOrigin();
    const LLVector3d cam_global = gAgent.getPosGlobalFromAgent(cam_agent);
    const F32 origin[3] = {
        wrap((F64)wind.drift.mV[VX] - cam_global.mdV[VX] + 0.5 * BOX[0], BOX[0]),
        wrap((F64)wind.drift.mV[VY] - cam_global.mdV[VY] + 0.5 * BOX[1], BOX[1]),
        wrap(-cam_global.mdV[VZ] + 0.5 * BOX[2], BOX[2]) };
    const F32 time_frac = (F32)(std::fmod(wind.time, CYCLE) / CYCLE);

    if (part == Part::Scene)
    {
        sSceneView = get_current_modelview();
        sSceneProj = get_current_projection();
        sSceneFrame = LLFrameTimer::getFrameCount();
    }
    else if (display && sSceneFrame != LLFrameTimer::getFrameCount())
    {
        return; // no scene camera this frame
    }
    const glm::mat4 view_rot = glm::mat4(glm::mat3(display ? sSceneView : get_current_modelview()));
    const glm::mat4 proj = FSReverseZ::rasterProjection(display ? sSceneProj : get_current_projection());
    const glm::mat4 inv_proj = glm::inverse(proj);
    LLRenderTarget& screen = display ? *display_target : gPipeline.mRT->screen;
    const F32 pixel = 2.f / llmax(proj[1][1] * (F32)screen.getHeight(), 1e-3f);

    static LLStaticHashedString s_view_rot("fs_view_rot");
    static LLStaticHashedString s_proj("fs_proj");
    static LLStaticHashedString s_inv_proj("fs_inv_proj");
    static LLStaticHashedString s_cam_agent("fs_cam_agent");
    static LLStaticHashedString s_box("fs_box");
    static LLStaticHashedString s_origin("fs_origin");
    static LLStaticHashedString s_time_frac("fs_time_frac");
    static LLStaticHashedString s_wind_vel("fs_wind_vel");
    static LLStaticHashedString s_wind_dir("fs_wind_dir");
    static LLStaticHashedString s_slope("fs_slope");
    static LLStaticHashedString s_snow("fs_snow");
    static LLStaticHashedString s_pixel("fs_pixel");
    static LLStaticHashedString s_splash("fs_splash");
    static LLStaticHashedString s_splash_origin("fs_splash_origin");
    static LLStaticHashedString s_amount("fs_amount");
    static LLStaticHashedString s_visibility("fs_visibility");
    static LLStaticHashedString s_sky_dist("fs_sky_dist");
    static LLStaticHashedString s_flake_size("fs_flake_size"); // Weather

    LLGLDepthTest depth(GL_FALSE, GL_FALSE); // soft against the scene depth in the shader instead
    LLGLDisable cull(GL_CULL_FACE);

    screen.bindTarget();
    gGL.setColorMask(true, false); // the screen's alpha is glow
    LLGLEnable blend(GL_BLEND);
    gGL.setSceneBlendType(LLRender::BT_ALPHA);

    // The whiteout under the drops: the scene fades toward a lit white with distance
    // (fsWhiteoutF.glsl), the visibility falling with the amount squared
    LLGLSLShader& whiteout = gFSWhiteoutProgram;
    if (!display && whiteout.isComplete() && gPipeline.mScreenTriangleVB.notNull())
    {
        const F32 a2 = amount * amount;
        const F32 visibility = snow ? lerp(1500.f, 45.f, a2) : lerp(3000.f, 250.f, a2);
        gPipeline.bindDeferredShader(whiteout); // scene depth, screen size, sun and moon directions
        // Weather: the roof map, for how exposed the camera is (none under a roof)
        FSShelterMap::instance().bindUniforms(whiteout); // after the program's own samplers
        const S32 whiteout_shelter_unit = whiteout.mActiveTextureChannels;
        whiteout.uniform3fv(s_cam_agent, 1, cam_agent.mV);
        whiteout.uniform1i(LLShaderMgr::SUN_UP_FACTOR, LLEnvironment::instance().getIsSunUp() ? 1 : 0);
        whiteout.uniformMatrix4fv(s_inv_proj, 1, GL_FALSE, glm::value_ptr(inv_proj));
        whiteout.uniform1f(s_visibility, visibility);
        whiteout.uniform1f(s_sky_dist, LLViewerCamera::getInstance()->getFar());
        gPipeline.mScreenTriangleVB->setBuffer();
        gPipeline.mScreenTriangleVB->drawArrays(LLRender::TRIANGLES, 0, 3);
        // Weather
        if (whiteout_shelter_unit < llmin(gGLManager.mNumTextureImageUnits, (S32)LL_NUM_TEXTURE_LAYERS))
        {
            gGL.getTexUnit(whiteout_shelter_unit)->unbind(LLTexUnit::TT_TEXTURE);
            gGL.getTexUnit(0)->activate();
        }
        gPipeline.unbindDeferredShader(whiteout);
    }

    // Under FSR: the scene before the bolts and drops (the whiteout stays put, so it is left to the history), for its
    // reactive mask to count them at their own strength
    if (!display)
    {
        FSFSR::capturePreWeather(screen);
        drawBolts(cam_agent, view_rot, proj, inv_proj); // Weather: lightning, behind the drops
    }
    if (part == Part::Scene)
    {
        gGL.setColorMask(true, true);
        screen.flush();
        return;
    }

    gPipeline.bindDeferredShader(shader); // scene depth, screen size, sun and moon directions
    FSShelterMap::instance().bindUniforms(shader); // after the program's own samplers
    const S32 shelter_unit = shader.mActiveTextureChannels;
    if (display)
    {
        // as the tone mapping pass (pipeline_exposure.cpp), on the window sized image; the scene depth stays at
        // the render size, read by its share of the screen
        static LLStaticHashedString s_exposure("exposure");
        static LLStaticHashedString s_tonemap_mix("tonemap_mix");
        static LLStaticHashedString s_tonemap_type("tonemap_type");
        static LLCachedControl<F32> exposure(gSavedSettings, "RenderExposure", 1.f);
        static LLCachedControl<U32> tonemap_type(gSavedSettings, "RenderTonemapType", 0U);
        static LLCachedControl<bool> should_auto_adjust(gSavedSettings, "RenderSkyAutoAdjustLegacy", false);
        LLSettingsSky::ptr_t psky = LLEnvironment::instance().getCurrentSky();
        shader.bindTexture(LLShaderMgr::EXPOSURE_MAP, &gPipeline.mExposureMap);
        shader.uniform1f(s_exposure, llclamp((F32)exposure, 0.5f, 4.f));
        shader.uniform1i(s_tonemap_type, tonemap_type);
        shader.uniform1f(s_tonemap_mix, psky ? psky->getTonemapMix(should_auto_adjust) : 1.f);
        shader.uniform2f(LLShaderMgr::DEFERRED_SCREEN_RES, (F32)screen.getWidth(), (F32)screen.getHeight());
    }

    shader.uniform1i(LLShaderMgr::SUN_UP_FACTOR, LLEnvironment::instance().getIsSunUp() ? 1 : 0);
    shader.uniformMatrix4fv(s_view_rot, 1, GL_FALSE, glm::value_ptr(view_rot));
    shader.uniformMatrix4fv(s_proj, 1, GL_FALSE, glm::value_ptr(proj));
    shader.uniformMatrix4fv(s_inv_proj, 1, GL_FALSE, glm::value_ptr(inv_proj));
    shader.uniform3fv(s_cam_agent, 1, cam_agent.mV);
    shader.uniform3fv(s_box, 1, BOX);
    shader.uniform3fv(s_origin, 1, origin);
    shader.uniform1f(s_time_frac, time_frac);
    shader.uniform2f(s_wind_vel, wind.velocity.mV[VX], wind.velocity.mV[VY]);
    shader.uniform2f(s_wind_dir, wind_dir.mV[VX], wind_dir.mV[VY]);
    shader.uniform1f(s_slope, fsweather::windSlope(wind_speed, snow));
    shader.uniform1i(s_snow, snow ? 1 : 0);
    shader.uniform1f(s_pixel, pixel);
    shader.uniform1i(s_splash, 0);
    shader.uniform1f(s_amount, amount);
    shader.uniform1f(s_flake_size, weather.flakeSize()); // Weather

    sQuad->setBuffer();
    glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, (GLsizei)count);

    // Weather: splashes, the same quad and program in splash mode, where rain lands
    if (!snow && weather.splashes())
    {
        const U32 spots = (U32)(llclamp(weather.amount(), 0.f, 1.f) * SPLASH_FULL_SPOTS * QUALITY_SHARE[llmin(weather.quality(), 2U)] + 0.5f);
        if (spots > 0)
        {
            // world fixed (no drift), wrapped in double like the drops' origin
            shader.uniform1i(s_splash, 1);
            shader.uniform2f(s_splash_origin, wrap(-cam_global.mdV[VX] + 0.5 * SPLASH_BOX, SPLASH_BOX),
                             wrap(-cam_global.mdV[VY] + 0.5 * SPLASH_BOX, SPLASH_BOX));
            glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, (GLsizei)(spots * SPLASH_DROPLETS));
        }
    }

    if (shelter_unit < llmin(gGLManager.mNumTextureImageUnits, (S32)LL_NUM_TEXTURE_LAYERS))
    {
        gGL.getTexUnit(shelter_unit)->unbind(LLTexUnit::TT_TEXTURE);
        gGL.getTexUnit(0)->activate();
    }
    gPipeline.unbindDeferredShader(shader);

    gGL.setColorMask(true, true);
    screen.flush();
}
} // namespace
