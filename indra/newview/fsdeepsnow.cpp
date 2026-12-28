/**
 * @file fsdeepsnow.cpp
 * @brief Weather: deep snow, a raised layer of lying snow around the user's avatar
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

#include "fsdeepsnow.h"

#include "fsreversez.h"
#include "fsshelter.h"
#include "fssnowmemory.h"
#include "fssnowtrails.h"
#include "fsweather.h"
#include "llagent.h"
#include "llagentcamera.h"
#include "llappviewer.h"
#include "llframetimer.h"
#include "llgl.h"
#include "llglheaders.h"
#include "llglslshader.h"
#include "llglstates.h"
#include "llrender.h"
#include "llvertexbuffer.h"
#include "llviewercamera.h"
#include "llviewercontrol.h"
#include "llviewerregion.h"
#include "llviewershadermgr.h"
#include "llvlcomposition.h"
#include "llvoavatarself.h"
#include "pipeline.h"

#include "glm/gtc/type_ptr.hpp"

extern bool gCubeSnapshot; // llviewerdisplay.cpp

namespace
{
    // Deep snow carving: full out to the trails' range (FSSnowTrails::range, where the trail map's prints have faded out),
    // so the nodes, too far apart for a print, draw none anywhere they show. CARVE_FADE_M past the range the nodes would
    // take over, with nothing left.
    constexpr F32 CARVE_FADE_M = 1.f;
}

void FSDeepSnow::update()
{
    // No cover whole anywhere near: the general level, with a margin, since the memory can run a little above it
    // (it holds while the roof map is gone and the general level melts, and steps once per tile in tiled snapshots).
    // Below 0.6 the memory's cells are at most transiently above 0.65, where the layer's thickness is still about 0.
    const FSWeather& weather = FSWeather::instance();
    // Weather: lying sand (mostly sand) has no deep layer, only the flat cover
    if (!weather.active() || !weather.lyingSnow() || !weather.deepSnow() || !weather.snowLying()
        || weather.snowLevel() <= 0.6f || weather.sand() > 0.5f)
    {
        fsweathersnap::note(fsweathersnap::DEEP_SNOW, "off (setting, lying level 0.6 or below, or sand)", false);
        if (mNodes.isComplete() || mVAO || mFailed)
        {
            release();
        }
        return;
    }

    // No roof map or snow memory (first frames, context loss, shader reload), no avatar in the world (logging in,
    // teleporting), or 2 bit G-buffer flags (no room for the deep snow mark): not drawn this frame
    FSShelterMap& shelter = FSShelterMap::instance();
    FSSnowMemory& memory = FSSnowMemory::instance();
    LLGLSLShader& program = gFSDeepSnowNodeProgram;
    LLGLSLShader& vert_program = gFSDeepSnowVertProgram;
    LLVertexBuffer* screen_tri = gPipeline.mScreenTriangleVB;
    if (gCubeSnapshot || LLPipeline::isAvatarOnlyRender() || mFailed || !shelter.target() || !memory.current() || !program.isComplete() || !vert_program.isComplete()
        || !gFSDeepSnowProgram.isComplete() || !screen_tri || !LLRender::sGBufferNormHDR
        || !isAgentAvatarValid() || !gAgent.getRegion() || gAgent.getTeleportState() != LLAgent::TELEPORT_NONE)
    {
        fsweathersnap::note(fsweathersnap::DEEP_SNOW, (!shelter.target() || !memory.current()) ? "no roof map or snow memory"
                                                      : !LLRender::sGBufferNormHDR ? "G-buffer has no room for its mark"
                                                      : "not ready (program, avatar or teleport)", false);
        return;
    }

    const U32 roof_res = shelter.target()->getWidth();
    const F32 cell = shelter.size() / (F32)roof_res; // the roof map's texel: a node on each
    const fsweather::DeepSnowGrid grid = fsweather::deepSnowGrid(weather.deepSnowRange(), cell);
    // Inside both the roof map and the snow memory: the memory's square is the roof map's with its corner floored to
    // whole cells, so the roof map's square less one cell each side lies inside both. Past it the far roof map, when
    // drawn, carries the layer on; without it the layer fades out there.
    const F32 half = 0.5f * shelter.size() - shelter.size() / (F32)FSSnowMemory::RES;
    const F32 outer = fsweather::deepSnowHalfSide(grid);
    const bool far_map = shelter.farValid();
    const S32 cells = grid.n; // per side
    const U32 res = (U32)cells + 1;
    const U32 map_res = roof_res;
    if (!mNodes.isComplete() || mNodes.getWidth() != res || !mVerts.isComplete() || !mVAO || mEdge.getWidth() != map_res)
    {
        release();
        glGenVertexArrays(1, &mVAO);
        if (!mVAO || !mNodes.allocate(res, res, GL_RGBA32F) || !mVerts.allocate(res, res, GL_RGBA32F)
            || !mVerts.addColorAttachment(GL_RGBA32F) || !mEnd.allocate(map_res, map_res, GL_R16F)
            || !mEdge.allocate(map_res, map_res, GL_R16F) || !mTop.allocate(map_res, map_res, GL_RG32F)
            || !mShade.allocate(map_res, map_res, GL_RGBA16F, false, LLTexUnit::TT_TEXTURE, LLTexUnit::TMG_AUTO))
        {
            LL_WARNS("FSWeather") << "Could not allocate the " << res << "x" << res << " deep snow nodes or the "
                                  << map_res << "x" << map_res << " edge field" << LL_ENDL;
            release();
            mFailed = true;
            return;
        }
        // only the texels around the grid are drawn, but the mips take the whole map
        LLGLDisable no_scissor(GL_SCISSOR_TEST);
        gGL.setColorMask(true, true);
        mShade.bindTarget();
        glClearColor(0.f, 0.f, 0.f, 0.f);
        mShade.clear(GL_COLOR_BUFFER_BIT);
        mShade.flush();
        mFieldsBaked = -1.0;
    }

    // The nodes lie on the roof map's texel centres, so each patch of ground keeps its nodes, and its snow, wherever the
    // grid is: moving it only adds cells on one side and drops them on the other, 35 m out. It stays where it is while
    // the focus moves inside HOLD_M of its centre, then slides by the excess, a whole cell at a time, so its fade at the
    // rim holds still too.
    const bool keep_anchor = mNodesFrame != 0 && mGrid.n == grid.n && mGrid.cell == grid.cell;
    mGrid = grid;
    mOuter = outer;
    const LLVector3d camera_global = gAgent.getPosGlobalFromAgent(LLViewerCamera::getInstance()->getOrigin());
    LLVector3d target = gAgentCamera.cameraMouselook() ? camera_global : gAgentCamera.getFocusGlobal();
    constexpr F64 DEEP_FOCUS_MAX = 10.0;
    constexpr F64 HOLD_M = 1.5;
    const F64 box = llmin(DEEP_FOCUS_MAX, llmin(0.5 * (F64)outer, 0.5 * (F64)half));
    for (S32 axis = VX; axis <= VY; ++axis)
    {
        const F64 eye = camera_global.mdV[axis];
        target.mdV[axis] = llclamp(target.mdV[axis], eye - box, eye + box);
        if (keep_anchor)
        {
            target.mdV[axis] = llclamp(mAnchorGlobal.mdV[axis], target.mdV[axis] - HOLD_M, target.mdV[axis] + HOLD_M);
        }
    }
    target.mdV[VZ] = camera_global.mdV[VZ];
    mCentre = gAgent.getPosAgentFromGlobal(target);
    for (S32 axis = VX; axis <= VY; ++axis)
    {
        mCentre.mV[axis] = fsweather::deepSnowNode(mCentre.mV[axis], shelter.centre().mV[axis], cell);
        mPhase[axis] = fsweather::deepSnowPhase(mCentre.mV[axis], cell);
    }
    mAnchorGlobal = gAgent.getPosGlobalFromAgent(mCentre);
    const LLVector2& map_centre = shelter.centre();
    mMaps.set(map_centre.mV[VX] - half, map_centre.mV[VY] - half, map_centre.mV[VX] + half, map_centre.mV[VY] + half);
    if (far_map)
    {
        // a texel in from its edge, so the surface's bilinear taps stay inside
        const F32 far_half = 0.5f * shelter.farSize() - shelter.farSize() / (F32)FSShelterMap::FAR_RES;
        const LLVector2& far_centre = shelter.farCentre();
        mFar.set(far_centre.mV[VX] - far_half, far_centre.mV[VY] - far_half, far_centre.mV[VX] + far_half, far_centre.mV[VY] + far_half);
    }
    else
    {
        mFar.set(0.f, 0.f, 0.f, 0.f);
    }
    // The grid's square wholly outside the maps (the maps not yet re-centred under the camera): every node would be
    // invalid, so no node pass; mNodesFrame stays stale and render() draws nothing
    const LLVector4& reach_maps = far_map ? mFar : mMaps;
    if (mCentre.mV[VX] + outer <= reach_maps.mV[VX] || mCentre.mV[VX] - outer >= reach_maps.mV[VZ]
        || mCentre.mV[VY] + outer <= reach_maps.mV[VY] || mCentre.mV[VY] - outer >= reach_maps.mV[VW])
    {
        fsweathersnap::note(fsweathersnap::DEEP_SNOW, "grid outside the maps", false);
        return;
    }

    static LLStaticHashedString s_grid("fs_deep_grid");
    static LLStaticHashedString s_maps("fs_deep_maps");
    static LLStaticHashedString s_far("fs_deep_far");
    static LLStaticHashedString s_water("fs_snow_water_z");
    static LLStaticHashedString s_region_count("fs_snow_region_count");
    static LLStaticHashedString s_region_rect("fs_snow_region_rect");
    static LLStaticHashedString s_region_water("fs_snow_region_water");
    static LLStaticHashedString s_pass("fs_deep_pass");
    static LLStaticHashedString s_end("fs_deep_end");
    static LLStaticHashedString s_edge("fs_deep_edge");
    static LLStaticHashedString s_top("fs_deep_top");

    // Carving: the grid's fragments carve the near prints, so the nodes leave them out there (fs_deep_carve). Decided
    // here once a frame; render() draws with the carving program exactly when the nodes were drawn for it.
    const bool carve = gFSDeepSnowCarveProgram.isComplete()
                    && FSSnowTrails::instance().target() != nullptr;

    // FSPerfDeepSnowNodeRate: the nodes are baked again at most this many times a second while nothing they are placed
    // by changed: the grid's square, the maps' squares, the carving (with the camera it is centred on), a roof map or
    // trail map draw. Between bakes only
    // the snow memory moves (snow building up or melting, a few millimetres a second), which the nodes then show up
    // to one bake late; the layer's per pixel end and the carved prints read the memory and the trails live.
    // 0: baked every frame, as before.
    static LLCachedControl<F32> node_rate(gSavedSettings, "FSPerfDeepSnowNodeRate", 10.f);
    NodeKey key;
    key.mGeom[0] = mCentre.mV[VX];
    key.mGeom[1] = mCentre.mV[VY];
    key.mGeom[2] = cell; // the grid does not depend on the camera's height
    key.mGeom[3] = mOuter;
    for (S32 i = 0; i < 4; ++i)
    {
        key.mGeom[4 + i] = mMaps.mV[i];
        key.mGeom[8 + i] = mFar.mV[i];
    }
    key.mGeom[12] = gAgent.getRegion()->getWaterHeight();
    if (carve)
    {
        const LLVector3 cam = LLViewerCamera::getInstance()->getOrigin();
        key.mGeom[13] = cam.mV[VX];
        key.mGeom[14] = cam.mV[VY];
        key.mGeom[15] = FSSnowTrails::range();
    }
    key.mSerial[0] = shelter.drawSerial();
    key.mSerial[1] = FSSnowTrails::instance().drawSerial();
    key.mSerial[2] = (U32)cells;
    key.mSerial[3] = carve ? 1 : 0;
    const F64 now = LLFrameTimer::getElapsedSeconds();
    if (node_rate > 0.f && mNodesFrame != 0 && mNodesFrame + 1 == gFrameCount && carve == mCarve
        && now - mNodesBaked < 1.0 / (F64)node_rate && std::memcmp(&key, &mNodesKey, sizeof(NodeKey)) == 0)
    {
        mNodesFrame = gFrameCount; // last bake's nodes stand for this frame
        fsweathersnap::note(fsweathersnap::DEEP_SNOW, "nodes kept from the last bake, layer not drawn yet", false);
        return;
    }
    mNodesKey = key;
    mNodesBaked = now;
    mCarve = carve;

    LL_PROFILE_ZONE_SCOPED_CATEGORY_PIPELINE;
    LL_PROFILE_GPU_ZONE("deep snow nodes");

    gGL.flush();
    LLGLDepthTest depth(GL_FALSE, GL_FALSE);
    LLGLDisable blend(GL_BLEND);
    LLGLDisable cull(GL_CULL_FACE);
    LLGLDisable scissor(GL_SCISSOR_TEST);
    gGL.setColorMask(true, true);

    program.bind();
    shelter.bindUniforms(program, 0);
    memory.bindUniforms(program, 1);
    FSSnowTrails::instance().bindUniforms(program, 2); // no trail map: fs_trail_rect.w 0, the layer unpressed
    bindCarve(program);
    program.uniform4f(s_grid, mCentre.mV[VX], mCentre.mV[VY], mOuter, (F32)cells);
    bindLattice(program);
    program.uniform4f(s_maps, mMaps.mV[VX], mMaps.mV[VY], mMaps.mV[VZ], mMaps.mV[VW]);
    program.uniform4f(s_far, mFar.mV[VX], mFar.mV[VY], mFar.mV[VZ], mFar.mV[VW]);
    shelter.bindFarUniforms(program, 5, 0); // the surface past the near map; none: the sampler on the near map's unit
    program.uniform1f(s_water, gAgent.getRegion()->getWaterHeight()); // outside every listed region
    fs_bind_region_waters(program, s_region_count, s_region_rect, s_region_water);
    screen_tri->setBuffer();
    // The edge field and the snow's slope lie on the ground, not on the grid: while only the grid moves they stand. Drawn
    // FIELD_MARGIN_M past the grid, and again when it moved that far, when what they are made from changed, or at the
    // nodes' rate for the snow memory.
    constexpr F32 FIELD_MARGIN_M = 2.f;
    NodeKey field_key;
    for (S32 i = 0; i < 4; ++i)
    {
        field_key.mGeom[i] = mMaps.mV[i];
    }
    field_key.mGeom[4] = mOuter;
    field_key.mGeom[5] = key.mGeom[12]; // the water
    field_key.mSerial[0] = key.mSerial[0];
    field_key.mSerial[1] = key.mSerial[2];
    const bool fields_stand = node_rate > 0.f && mFieldsBaked >= 0.0 && now - mFieldsBaked < 1.0 / (F64)node_rate
        && std::fabs(mCentre.mV[VX] - mFieldsCentre.mV[VX]) < FIELD_MARGIN_M
        && std::fabs(mCentre.mV[VY] - mFieldsCentre.mV[VY]) < FIELD_MARGIN_M
        && std::memcmp(&field_key, &mFieldsKey, sizeof(NodeKey)) == 0;
    if (!fields_stand)
    {
        mFieldsKey = field_key;
        mFieldsBaked = now;
        mFieldsCentre = mCentre;
        // the edge field at the roof map's texels: the end mask, then the distance from it
        LL_PROFILE_GPU_ZONE("deep snow edge field");
        // only the texels the nodes and the grid's fragments read (the grid's square, a texel more for the bilinear
        // reads), and the end mask 4 more for the blur: the map's corners through its own matrix, so its axes' signs
        // need not be known
        const glm::mat4& to_map = shelter.worldToMap();
        const F32 extent = mOuter;
        auto texel_rect = [&](F32 margin_texels)
        {
            const F32 out = extent + FIELD_MARGIN_M + (margin_texels + 1.f) * shelter.size() / (F32)map_res;
            glm::vec4 a = to_map * glm::vec4(mCentre.mV[VX] - out, mCentre.mV[VY] - out, 0.f, 1.f);
            glm::vec4 b = to_map * glm::vec4(mCentre.mV[VX] + out, mCentre.mV[VY] + out, 0.f, 1.f);
            const F32 x0 = (std::min(a.x, b.x) * 0.5f + 0.5f) * map_res, x1 = (std::max(a.x, b.x) * 0.5f + 0.5f) * map_res;
            const F32 y0 = (std::min(a.y, b.y) * 0.5f + 0.5f) * map_res, y1 = (std::max(a.y, b.y) * 0.5f + 0.5f) * map_res;
            const S32 l = llclamp((S32)std::floor(x0), 0, (S32)map_res), r = llclamp((S32)std::ceil(x1), 0, (S32)map_res);
            const S32 d = llclamp((S32)std::floor(y0), 0, (S32)map_res), u = llclamp((S32)std::ceil(y1), 0, (S32)map_res);
            glScissor(l, d, r - l, u - d);
        };
        LLGLEnable scissor(GL_SCISSOR_TEST);
        program.uniform1i(s_pass, 0);
        mEnd.bindTarget();
        texel_rect(9.f); // the blur's 4, and the field's own reach
        screen_tri->drawArrays(LLRender::TRIANGLES, 0, 3);
        mEnd.flush();
        LLTexUnit* end_unit = gGL.getTexUnit(3);
        end_unit->bind(&mEnd);
        end_unit->setTextureFilteringOption(LLTexUnit::TFO_POINT); // texelFetch only
        end_unit->setTextureAddressMode(LLTexUnit::TAM_CLAMP);
        program.uniform1i(s_end, 3);
        program.uniform1i(s_pass, 1);
        mEdge.bindTarget();
        texel_rect(5.f); // the slope reads the tops 3 texels around
        screen_tri->drawArrays(LLRender::TRIANGLES, 0, 3);
        mEdge.flush();
        end_unit->unbind(LLTexUnit::TT_TEXTURE);

        // the snow's top per texel, then its slope: what the snow is lit by, so its light stays on the ground
        LL_PROFILE_GPU_ZONE("deep snow slope");
        end_unit->bind(&mEdge);
        end_unit->setTextureFilteringOption(LLTexUnit::TFO_POINT);
        end_unit->setTextureAddressMode(LLTexUnit::TAM_CLAMP);
        program.uniform1i(s_edge, 3);
        program.uniform1i(s_pass, 3);
        mTop.bindTarget();
        texel_rect(5.f);
        screen_tri->drawArrays(LLRender::TRIANGLES, 0, 3);
        mTop.flush();
        end_unit->unbind(LLTexUnit::TT_TEXTURE);
        LLTexUnit* top_unit = gGL.getTexUnit(6);
        top_unit->bind(&mTop);
        top_unit->setTextureFilteringOption(LLTexUnit::TFO_POINT); // texelFetch only
        top_unit->setTextureAddressMode(LLTexUnit::TAM_CLAMP);
        program.uniform1i(s_top, 6);
        program.uniform1i(s_pass, 4);
        mShade.bindTarget();
        texel_rect(1.f);
        screen_tri->drawArrays(LLRender::TRIANGLES, 0, 3);
        mShade.flush(); // makes the mips, on unit 0
        top_unit->unbind(LLTexUnit::TT_TEXTURE);
        shelter.bindUniforms(program, 0); // back on its unit
    }
    LLTexUnit* edge_unit = gGL.getTexUnit(4);
    edge_unit->bind(&mEdge);
    edge_unit->setTextureFilteringOption(LLTexUnit::TFO_BILINEAR);
    edge_unit->setTextureAddressMode(LLTexUnit::TAM_CLAMP);
    program.uniform1i(s_edge, 4);
    program.uniform1i(s_pass, 2);
    mNodes.bindTarget();
    screen_tri->drawArrays(LLRender::TRIANGLES, 0, 3);
    mNodes.flush();
    edge_unit->unbind(LLTexUnit::TT_TEXTURE);
    gGL.getTexUnit(5)->unbind(LLTexUnit::TT_TEXTURE);
    gGL.getTexUnit(2)->unbind(LLTexUnit::TT_TEXTURE);
    gGL.getTexUnit(1)->unbind(LLTexUnit::TT_TEXTURE);
    gGL.getTexUnit(0)->unbind(LLTexUnit::TT_TEXTURE);
    program.unbind();
    {
        // each node's vertex, once per bake: its 5 x 5 block, the open edge test, the smoothed heights, and the normal. The grid's vertex shader did all this for each of the up to six triangles at a node,
        // every frame; now it reads the result (render()).
        LL_PROFILE_GPU_ZONE("deep snow vertices");
        static LLStaticHashedString s_nodes("fs_deep_nodes");
        vert_program.bind();
        LLTexUnit* node_unit = gGL.getTexUnit(0);
        node_unit->bind(&mNodes);
        node_unit->setTextureFilteringOption(LLTexUnit::TFO_POINT); // texelFetch only
        node_unit->setTextureAddressMode(LLTexUnit::TAM_CLAMP);
        vert_program.uniform1i(s_nodes, 0);
        vert_program.uniform4f(s_grid, mCentre.mV[VX], mCentre.mV[VY], mOuter, (F32)cells);
        bindLattice(vert_program);
        screen_tri->setBuffer();
        mVerts.bindTarget();
        screen_tri->drawArrays(LLRender::TRIANGLES, 0, 3);
        mVerts.flush();
        node_unit->unbind(LLTexUnit::TT_TEXTURE);
        vert_program.unbind();
    }

    mNodesFrame = gFrameCount;
    fsweathersnap::note(fsweathersnap::DEEP_SNOW, "nodes drawn, layer not drawn yet", false);
}

void FSDeepSnow::render(LLCamera& camera)
{
    // the carving program exactly when this frame's nodes left the near prints to it, and then only for the cells that
    // reach into the carving: the plain program draws the rest, keeping its conservative depth (early depth rejection)
    const bool split = mCarve && gFSDeepSnowCarveProgram.isComplete();
    if (mNodesFrame != gFrameCount || !mNodes.isComplete() || !mVerts.isComplete() || !mVAO || !gFSDeepSnowProgram.isComplete()
        || &camera != LLViewerCamera::getInstance() || LLViewerCamera::sCurCameraID != LLViewerCamera::CAMERA_WORLD
        || gCubeSnapshot || LLPipeline::sShadowRender || LLPipeline::sShelterRender || LLPipeline::sReflectionRender
        || LLPipeline::sImpostorRender || LLPipeline::sRenderingHUDs || LLPipeline::isAvatarOnlyRender())
    {
        return;
    }

    static LLStaticHashedString s_nodes("fs_deep_nodes");
    static LLStaticHashedString s_grid("fs_deep_grid");
    static LLStaticHashedString s_cam("fs_deep_cam");
    static LLStaticHashedString s_view_rot("fs_deep_view_rot");
    static LLStaticHashedString s_proj("fs_deep_proj");
    static LLStaticHashedString s_pbr("fs_deep_pbr");
    static LLStaticHashedString s_below("fs_deep_below");
    static LLStaticHashedString s_below_on("fs_deep_below_on");
    static LLStaticHashedString s_maps("fs_deep_maps");
    static LLStaticHashedString s_edge("fs_deep_edge");

    LL_PROFILE_ZONE_SCOPED_CATEGORY_PIPELINE;
    LL_PROFILE_GPU_ZONE("deep snow");

    // Vertices relative to the camera, turned by the view's rotation only: agent space metres stay small in F32
    const LLVector3 cam = LLViewerCamera::getInstance()->getOrigin();
    const glm::mat4 view_rot = glm::mat4(glm::mat3(get_current_modelview()));
    const glm::mat4 proj = FSReverseZ::rasterProjection(get_current_projection());

    gGL.flush();
    LLVertexBuffer::unbind();
    const bool below = copyBelow();
    LLGLDepthTest depth(GL_TRUE, GL_TRUE, GL_LEQUAL);
    LLGLDisable cull(GL_CULL_FACE); // seen from below through glass floors; every triangle turns the same way
    LLGLDisable blend(GL_BLEND);
    gGL.setColorMask(true, true); // the G-buffer's alpha channels carry data (the normal's flag)

    LLTexUnit* unit = gGL.getTexUnit(0);
    LLTexUnit* verts_units[2] = { gGL.getTexUnit(7), gGL.getTexUnit(8) };
    LLTexUnit* below_unit = gGL.getTexUnit(1);
    LLTexUnit* edge_unit = gGL.getTexUnit(4);
    const S32 cells = mGrid.n; // per side
    // the grid's tiles in view (fsweather::DEEP_SNOW_TILE cells a side, numbered row by row as fsDeepSnowV.glsl takes
    // them), each with how near and how far it lies from the carving's centre
    struct Tile
    {
        S32 mIndex;
        F32 mNear;
        F32 mFar;
    };
    static std::vector<Tile> tiles;
    tiles.clear();
    {
        const S32 side = cells / fsweather::DEEP_SNOW_TILE;
        const F32 tile_half = 0.5f * (F32)fsweather::DEEP_SNOW_TILE * mGrid.cell;
        for (S32 i = 0; i < side * side; ++i)
        {
            const F32 x = mCentre.mV[VX] - mOuter + (F32)(2 * (i % side) + 1) * tile_half;
            const F32 y = mCentre.mV[VY] - mOuter + (F32)(2 * (i / side) + 1) * tile_half;
            // any height: the ground's is known to the GPU only
            constexpr F32 ANY_HEIGHT_M = 100.f;
            LLVector4a at, radius;
            at.set(x, y, cam.mV[VZ]);
            radius.set(tile_half, tile_half, ANY_HEIGHT_M);
            if (!camera.AABBInFrustumNoFarClip(at, radius))
            {
                continue;
            }
            const F32 dx = std::fabs(x - cam.mV[VX]);
            const F32 dy = std::fabs(y - cam.mV[VY]);
            tiles.push_back({ i, std::hypot(llmax(dx - tile_half, 0.f), llmax(dy - tile_half, 0.f)),
                              std::hypot(dx + tile_half, dy + tile_half) });
        }
    }
    bool far_bound = false;
    // one draw of the grid with one program; split: 0 every cell, 1 the carved cells, 2 the others (fsDeepSnowV.glsl)
    auto draw_cells = [&](LLGLSLShader& program, S32 split_mode)
    {
        program.bind();
        unit->bind(&mNodes);
        unit->setTextureFilteringOption(LLTexUnit::TFO_POINT); // texelFetch only
        unit->setTextureAddressMode(LLTexUnit::TAM_CLAMP);
        program.uniform1i(s_nodes, 0);
        // each node's vertex (update(), fsDeepSnowVertF.glsl)
        static LLStaticHashedString s_verts0("fs_deep_verts0");
        static LLStaticHashedString s_verts1("fs_deep_verts1");
        for (U32 i = 0; i < 2; ++i)
        {
            verts_units[i]->bindManual(LLTexUnit::TT_TEXTURE, mVerts.getTexture(i));
            verts_units[i]->setTextureFilteringOption(LLTexUnit::TFO_POINT); // texelFetch only
            verts_units[i]->setTextureAddressMode(LLTexUnit::TAM_CLAMP);
        }
        program.uniform1i(s_verts0, 7);
        program.uniform1i(s_verts1, 8);
        program.uniform4f(s_grid, mCentre.mV[VX], mCentre.mV[VY], mOuter, (F32)cells);
        bindLattice(program);
        program.uniform3fv(s_cam, 1, cam.mV);
        program.uniformMatrix4fv(s_view_rot, 1, GL_FALSE, glm::value_ptr(view_rot));
        program.uniformMatrix4fv(s_proj, 1, GL_FALSE, glm::value_ptr(proj));
        // Each pixel is written as the surface below it writes itself, PBR or legacy, from the copied flag, so soften
        // lights the layer as it lights the flat cover around it (a PBR floor on legacy terrain too). Where the copy holds
        // no surface (or there is none) the terrain decides, PBR or legacy as LLDrawPoolTerrain::renderFullShader tests.
        if (below)
        {
            below_unit->bind(&mBelow);
            below_unit->setTextureFilteringOption(LLTexUnit::TFO_POINT); // texelFetch only
            program.uniform1i(s_below, 1);
        }
        program.uniform1f(s_below_on, below ? 1.f : 0.f);
        // the layer's end is cut per pixel on the memory's level, as soften reads it for the flat cover
        FSSnowMemory::instance().bindUniforms(program, 2);
        // and where something stands above it on the roof map (as the flat cover ends), and where the fade reaches 0
        FSShelterMap::instance().bindUniforms(program, 3);
        // the region's global origin, wrapped, for the world-fixed wobble of that test (fs_shelter_warp), as the flat
        // cover takes it (fs_bind_rain_ground), so both end on the same line
        static LLStaticHashedString s_rain_offset("fs_rain_offset");
        const LLVector2 rain_offset = FSWeather::instance().rainOffset();
        program.uniform2f(s_rain_offset, rain_offset.mV[VX], rain_offset.mV[VY]);
        program.uniform4f(s_maps, mMaps.mV[VX], mMaps.mV[VY], mMaps.mV[VZ], mMaps.mV[VW]);
        // the trail map (its own unit) and the carving's fade: the carving, and in both programs where the nodes press
        // the prints, whose light is then the grid's (fs_deep_shade_normal)
        FSSnowTrails::instance().bindUniforms(program, 5);
        bindCarve(program);
        // the slope the snow is lit by (update())
        static LLStaticHashedString s_shade("fs_deep_shade");
        mShade.bindTexture(0, 9, LLTexUnit::TFO_ANISOTROPIC);
        gGL.getTexUnit(9)->setTextureAddressMode(LLTexUnit::TAM_CLAMP);
        program.uniform1i(s_shade, 9);
        static LLStaticHashedString s_split("fs_deep_split");
        program.uniform4f(s_split, cam.mV[VX], cam.mV[VY], FSSnowTrails::range() + CARVE_FADE_M, (F32)split_mode);
        // past the near map, the far map's square for the fade, and the far map itself: the fragments end the layer per
        // pixel there too, where the ground is too steep for it and where it floats over the ground (fsDeepSnowF.glsl).
        // Without the far map (none drawn, no unit) its sampler goes on the near map's unit and fs_shelter_far_range is 0.
        static LLStaticHashedString s_far("fs_deep_far");
        program.uniform4f(s_far, mFar.mV[VX], mFar.mV[VY], mFar.mV[VZ], mFar.mV[VW]);
        far_bound = FSShelterMap::instance().bindFarUniforms(program, 6, 3);
        // and on the edge field's 0 contour (update())
        edge_unit->bind(&mEdge);
        edge_unit->setTextureFilteringOption(LLTexUnit::TFO_BILINEAR);
        edge_unit->setTextureAddressMode(LLTexUnit::TAM_CLAMP);
        program.uniform1i(s_edge, 4);
        LLViewerRegion* region = gAgent.getRegion();
        LLVLComposition* comp = region ? region->getComposition() : nullptr;
        const bool pbr_terrain = gLocalTerrainMaterials.makeMaterialsReady(false, false)
            || (comp && comp->getMaterialType() != LLTerrainMaterials::Type::TEXTURE);
        program.uniform1f(s_pbr, pbr_terrain ? 1.f : 0.f);
        static S32 s_logged_pbr = -1;
        if (s_logged_pbr != (S32)pbr_terrain)
        {
            s_logged_pbr = (S32)pbr_terrain;
            LL_INFOS("FSWeather") << "Deep snow over no surface written as " << (pbr_terrain ? "PBR" : "legacy") << " terrain"
                                  << LL_ENDL;
        }

        // An empty vertex array object of its own: the global one may hold enabled arrays of some other buffer.
        // The global object goes back afterwards, known by name: asking GL for the binding stalls on the GL stream.
        LLVertexBuffer::fsUseDefaultVAO(); // the trackers then agree with what is bound after the draw
        glBindVertexArray(mVAO);
        // tiles wholly on the other program's side of the carving's edge are left to it; neighbours go in one draw
        const F32 edge = FSSnowTrails::range() + CARVE_FADE_M;
        constexpr S32 TILE_VERTS = fsweather::DEEP_SNOW_TILE * fsweather::DEEP_SNOW_TILE * 6;
        S32 first = -1;
        S32 count = 0;
        for (const Tile& tile : tiles)
        {
            if ((split_mode == 1 && tile.mNear > edge + 0.1f) || (split_mode == 2 && tile.mFar < edge - 0.1f))
            {
                continue;
            }
            if (count > 0 && tile.mIndex == first + count)
            {
                ++count;
                continue;
            }
            if (count > 0)
            {
                glDrawArrays(GL_TRIANGLES, first * TILE_VERTS, count * TILE_VERTS);
            }
            first = tile.mIndex;
            count = 1;
        }
        if (count > 0)
        {
            glDrawArrays(GL_TRIANGLES, first * TILE_VERTS, count * TILE_VERTS);
        }
        glBindVertexArray(LLVertexBuffer::fsDefaultVAO());
    };
    if (split)
    {
        draw_cells(gFSDeepSnowCarveProgram, 1); // near first: its depth then rejects the plain cells it hides
        draw_cells(gFSDeepSnowProgram, 2);
    }
    else
    {
        draw_cells(gFSDeepSnowProgram, 0);
    }

    edge_unit->unbind(LLTexUnit::TT_TEXTURE);
    if (far_bound)
    {
        gGL.getTexUnit(6)->unbind(LLTexUnit::TT_TEXTURE);
    }
    gGL.getTexUnit(9)->unbind(LLTexUnit::TT_TEXTURE);
    gGL.getTexUnit(5)->unbind(LLTexUnit::TT_TEXTURE);
    gGL.getTexUnit(3)->unbind(LLTexUnit::TT_TEXTURE);
    gGL.getTexUnit(2)->unbind(LLTexUnit::TT_TEXTURE);
    if (below)
    {
        below_unit->unbind(LLTexUnit::TT_TEXTURE);
    }
    verts_units[1]->unbind(LLTexUnit::TT_TEXTURE);
    verts_units[0]->unbind(LLTexUnit::TT_TEXTURE);
    unit->unbind(LLTexUnit::TT_TEXTURE);
    gFSDeepSnowProgram.unbind();

    mDrawnFrame = gFrameCount;
    fsweathersnap::note(fsweathersnap::DEEP_SNOW, "drawn", true);
}

bool FSDeepSnow::copyBelow()
{
    LLRenderTarget* gbuffer = LLRenderTarget::getCurrentBoundTarget();
    if (!gbuffer || gbuffer->getNumTextures() < 3 || !gbuffer->getFSInternalFormat(2))
    {
        return false;
    }
    const U32 w = gbuffer->getWidth();
    const U32 h = gbuffer->getHeight();
    const U32 format = gbuffer->getFSInternalFormat(2); // RGBA16 with the HDR G-buffer, which deep snow needs
    if (mBelow.getWidth() != w || mBelow.getHeight() != h || mBelow.getFSInternalFormat(0) != format)
    {
        mBelow.release();
        if (!mBelow.allocate(w, h, format))
        {
            return false;
        }
    }
    LL_PROFILE_GPU_ZONE("deep snow below");
    const U32 gbuffer_fbo = LLRenderTarget::sCurFBO;
    mBelow.bindTarget(); // sets sCurFBO to its own
    const U32 below_fbo = LLRenderTarget::sCurFBO;
    glBindFramebuffer(GL_READ_FRAMEBUFFER, gbuffer_fbo);
    glReadBuffer(GL_COLOR_ATTACHMENT2);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, below_fbo);
    glBlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glReadBuffer(GL_COLOR_ATTACHMENT0); // the read buffer belongs to the G-buffer's framebuffer: back to its default
    glBindFramebuffer(GL_FRAMEBUFFER, below_fbo);
    mBelow.flush(); // binds the G-buffer again with its draw buffers and its whole viewport (no glGet: it stalls on the GL stream)
    return true;
}

bool FSDeepSnow::active() const
{
    return mDrawnFrame != 0 && mDrawnFrame == gFrameCount;
}

void FSDeepSnow::bindUniforms(LLGLSLShader& shader)
{
    static LLStaticHashedString s_rect("fs_deep_rect");
    static LLStaticHashedString s_maps("fs_deep_maps");
    static LLStaticHashedString s_far("fs_deep_far");
    const bool on = active();
    shader.uniform4f(s_rect, mCentre.mV[VX], mCentre.mV[VY], on ? mOuter : 1.f, on ? 1.f : 0.f);
    shader.uniform4f(s_maps, mMaps.mV[VX], mMaps.mV[VY], mMaps.mV[VZ], mMaps.mV[VW]);
    shader.uniform4f(s_far, mFar.mV[VX], mFar.mV[VY], mFar.mV[VZ], mFar.mV[VW]);
    bindLattice(shader);
}

void FSDeepSnow::bindCarve(LLGLSLShader& shader) const
{
    static LLStaticHashedString s_carve("fs_deep_carve");
    const LLVector3 cam = LLViewerCamera::getInstance()->getOrigin();
    const F32 reach = FSSnowTrails::range();
    shader.uniform4f(s_carve, cam.mV[VX], cam.mV[VY], reach, mCarve ? reach + CARVE_FADE_M : 0.f);
}

void FSDeepSnow::bindLattice(LLGLSLShader& shader) const
{
    static LLStaticHashedString s_lattice("fs_deep_lattice");
    shader.uniform4f(s_lattice, 0.5f * (F32)mGrid.n, (F32)mPhase[0], (F32)mPhase[1], mGrid.n > 0 ? mGrid.cell : 1.f);
}

void FSDeepSnow::release()
{
    mNodes.release();
    mVerts.release();
    mEnd.release();
    mEdge.release();
    mTop.release();
    mShade.release();
    mFieldsBaked = -1.0;
    mBelow.release();
    if (mVAO)
    {
        glDeleteVertexArrays(1, &mVAO);
        mVAO = 0;
    }
    mFailed = false;
    mNodesFrame = 0;
    mDrawnFrame = 0;
    mCarve = false;
}
