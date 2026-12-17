/**
 * @file pipeline_debug.cpp
 * @brief Rendering pipeline: snapshot guides, physics display and debug rendering. Split from pipeline.cpp.
 *
 * $LicenseInfo:firstyear=2005&license=viewerlgpl$
 * Second Life Viewer Source Code
 * Copyright (C) 2010, Linden Research, Inc.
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
 * Linden Research, Inc., 945 Battery Street, San Francisco, CA  94111  USA
 * $/LicenseInfo$
 */


#include "llviewerprecompiledheaders.h"

#include "fsrender/core/pipeline_internal.h"

// <FS:Beq> Rework Snapshot Guide Rendering
void LLPipeline::renderSnapshotGuidesOverlay()
{
    if (!mSnapshotGuideState.active || !mSnapshotGuideState.show_guides)
    {
        mSnapshotGuideState.active = false;
        return;
    }

    if (!gViewerWindow || !gPipeline.hasRenderDebugFeatureMask(LLPipeline::RENDER_DEBUG_FEATURE_UI))
    {
        mSnapshotGuideState.active = false;
        return;
    }

    LLRect view_rect = gViewerWindow->getWorldViewRectRaw();
    const F32 width = (F32)view_rect.getWidth();
    const F32 height = (F32)view_rect.getHeight();
    if (width <= 0.f || height <= 0.f)
    {
        mSnapshotGuideState.active = false;
        return;
    }

    const F32 left_norm = llmin(mSnapshotGuideState.left, mSnapshotGuideState.right);
    const F32 right_norm = llmax(mSnapshotGuideState.left, mSnapshotGuideState.right);
    const F32 bottom_norm = llmin(mSnapshotGuideState.bottom, mSnapshotGuideState.top);
    const F32 top_norm = llmax(mSnapshotGuideState.bottom, mSnapshotGuideState.top);

    const F32 left_px = left_norm * width;
    const F32 right_px = right_norm * width;
    const F32 bottom_px = bottom_norm * height;
    const F32 top_px = top_norm * height;

    const F32 frame_width = right_px - left_px;
    const F32 frame_height = top_px - bottom_px;
    if (frame_width <= 0.f || frame_height <= 0.f)
    {
        mSnapshotGuideState.active = false;
        return;
    }

    const F32 alpha = llclamp(mSnapshotGuideState.visibility, 0.f, 1.f);
    if (alpha <= 0.f)
    {
        mSnapshotGuideState.active = false;
        return;
    }

    LLGLDisable depth(GL_DEPTH_TEST);
    LLGLDisable cull(GL_CULL_FACE);
    LLGLDisable stencil(GL_STENCIL_TEST);
    LLGLEnable blend(GL_BLEND);
    gGL.setSceneBlendType(LLRender::BT_ALPHA);

    LLGLSLShader* ui_shader = &gUIProgram;
    ui_shader->bind();

    if (!LLViewerFetchedTexture::sWhiteImagep.isNull())
    {
        gGL.getTexUnit(0)->bind(LLViewerFetchedTexture::sWhiteImagep);
    }
    else
    {
        gGL.getTexUnit(0)->bindManual(LLTexUnit::TT_TEXTURE, LLTexUnit::sWhiteTexture);
    }

    gGL.matrixMode(LLRender::MM_PROJECTION);
    gGL.pushMatrix();
    gGL.loadIdentity();
    gGL.ortho(0.f, width, 0.f, height, -1.f, 1.f);

    gGL.matrixMode(LLRender::MM_MODELVIEW);
    gGL.pushMatrix();
    gGL.loadIdentity();
    gGLLastMatrix = nullptr;

    const LLColor4 line_color(mSnapshotGuideState.color, alpha);
    gGL.color4fv(line_color.mV);

    const F32 thickness = llmax(mSnapshotGuideState.thickness, 0.f);
    const F32 half_thickness = thickness * 0.5f;
    auto draw_filled_rect = [&](F32 l, F32 b, F32 r, F32 t)
    {
        const S32 left_i = ll_round(l);
        const S32 right_i = ll_round(r);
        const S32 top_i = ll_round(t);
        const S32 bottom_i = ll_round(b);
        gl_rect_2d(left_i, top_i, right_i, bottom_i, line_color, true);
    };

    auto draw_vertical_norm = [&](F32 norm)
    {
        const F32 x = left_px + frame_width * norm;
        draw_filled_rect(x - half_thickness, bottom_px, x + half_thickness, top_px);
    };

    auto draw_horizontal_norm = [&](F32 norm)
    {
        const F32 y = bottom_px + frame_height * norm;
        draw_filled_rect(left_px, y - half_thickness, right_px, y + half_thickness);
    };

    switch (mSnapshotGuideState.style)
    {
        case SnapshotGuideState::Style::RuleOfThirds:
        {
            constexpr std::array<F32, 2> offsets = { 1.f / 3.f, 2.f / 3.f };
            for (F32 offset : offsets)
            {
                draw_vertical_norm(offset);
                draw_horizontal_norm(offset);
            }
            break;
        }
        case SnapshotGuideState::Style::GoldenRatio:
        {
            constexpr F32                               phi         = 1.61803398875f;
            const SnapshotGuideState::GoldenOrientation orientation = mSnapshotGuideState.golden_orientation;

            const F32 scale = llmin(frame_width / phi, frame_height);
            if (scale <= 0.f)
            {
                break;
            }

            const F32 golden_width  = phi * scale;
            const F32 golden_height = scale;
            const F32 pad_x         = frame_width - golden_width;
            const F32 pad_y         = frame_height - golden_height;

            F32 anchor_x = left_px;
            F32 anchor_y = bottom_px;
            switch (orientation)
            {
                case SnapshotGuideState::GoldenOrientation::TopLeft:
                    anchor_y += pad_y;
                    break;
                case SnapshotGuideState::GoldenOrientation::TopRight:
                    anchor_x += pad_x;
                    anchor_y += pad_y;
                    break;
                case SnapshotGuideState::GoldenOrientation::BottomRight:
                    anchor_x += pad_x;
                    break;
                case SnapshotGuideState::GoldenOrientation::BottomLeft:
                default:
                    break;
            }

            auto map_point = [&](F32 local_x, F32 local_y) -> LLVector2
            {
                F32 x = local_x;
                F32 y = local_y;

                if (orientation == SnapshotGuideState::GoldenOrientation::TopLeft ||
                    orientation == SnapshotGuideState::GoldenOrientation::BottomLeft)
                {
                    x = golden_width - local_x;
                }

                if (orientation == SnapshotGuideState::GoldenOrientation::BottomLeft ||
                    orientation == SnapshotGuideState::GoldenOrientation::BottomRight)
                {
                    y = golden_height - local_y;
                }

                return LLVector2(anchor_x + x, anchor_y + y);
            };

            std::vector<std::pair<LLVector2, LLVector2>> line_segments;
            line_segments.reserve(24);

            auto add_line = [&](F32 x0, F32 y0, F32 x1, F32 y1)
            {
                line_segments.emplace_back(map_point(x0, y0), map_point(x1, y1));
            };

            // Outline of the fitted golden rectangle.
            add_line(0.f, 0.f, golden_width, 0.f);
            add_line(0.f, golden_height, golden_width, golden_height);
            add_line(0.f, 0.f, 0.f, golden_height);
            add_line(golden_width, 0.f, golden_width, golden_height);

            // Generate subdivision lines while we walk the squares.
            F32 x0 = 0.f;
            F32 y0 = 0.f;
            F32 x1 = golden_width;
            F32 y1 = golden_height;

            for (U32 step = 0; step < 12; ++step)
            {
                const F32 width  = x1 - x0;
                const F32 height = y1 - y0;
                if (width <= 1.f || height <= 1.f)
                {
                    break;
                }

                switch (step % 4)
                {
                    case 0:
                        x0 += height;
                        add_line(x0, y0, x0, y1);
                        break;
                    case 1:
                        y0 += width;
                        add_line(x0, y0, x1, y0);
                        break;
                    case 2:
                        x1 -= height;
                        add_line(x1, y0, x1, y1);
                        break;
                    default:
                        y1 -= width;
                        add_line(x0, y1, x1, y1);
                        break;
                }
            }

            auto draw_golden_spiral = [&](U32 max_depth)
            {
                gGL.begin(LLRender::LINE_STRIP);

                F32 spiral_x0 = 0.f;
                F32 spiral_y0 = 0.f;
                F32 spiral_x1 = golden_width;
                F32 spiral_y1 = golden_height;

                for (U32 step = 0; step < max_depth; ++step)
                {
                    const F32 width  = spiral_x1 - spiral_x0;
                    const F32 height = spiral_y1 - spiral_y0;
                    if (width <= 1.f || height <= 1.f)
                    {
                        break;
                    }

                    F32 size        = 0.f;
                    F32 cx          = 0.f;
                    F32 cy          = 0.f;
                    F32 start_angle = 0.f;
                    F32 end_angle   = 0.f;

                    switch (step % 4)
                    {
                        case 0: // left square
                            size        = height;
                            cx          = spiral_x0 + size;
                            cy          = spiral_y0 + size;
                            start_angle = F_PI;
                            end_angle   = 1.5f * F_PI;
                            spiral_x0 += size;
                            break;
                        case 1: // bottom square
                            size        = width;
                            cx          = spiral_x0;
                            cy          = spiral_y0 + size;
                            start_angle = 1.5f * F_PI;
                            end_angle   = 2.f * F_PI;
                            spiral_y0 += size;
                            break;
                        case 2: // right square
                            size        = height;
                            cx          = spiral_x1 - size;
                            cy          = spiral_y0;
                            start_angle = 0.f;
                            end_angle   = F_PI_BY_TWO;
                            spiral_x1 -= size;
                            break;
                        case 3: // top square
                        default:
                            size        = width;
                            cx          = spiral_x0 + size;
                            cy          = spiral_y1 - size;
                            start_angle = F_PI_BY_TWO;
                            end_angle   = F_PI;
                            spiral_y1 -= size;
                            break;
                    }

                    if (size <= 0.f)
                    {
                        break;
                    }

                    const S32 segments = llclamp((S32)(size / 4.f), 12, 64);
                    for (S32 i = 0; i <= segments; ++i)
                    {
                        const F32 t       = start_angle + (end_angle - start_angle) * (F32)i / (F32)segments;
                        const F32 local_x = cx + cosf(t) * size;
                        const F32 local_y = cy + sinf(t) * size;
                        LLVector2 mapped  = map_point(local_x, local_y);
                        gGL.vertex2f(mapped.mV[0], mapped.mV[1]);
                    }
                }

                gGL.end();
            };

            gGL.flush();
            const F32 line_width = llmax(thickness, 1.f);
            gGL.setLineWidth(line_width);
            draw_golden_spiral(12);
            gGL.setLineWidth(1.f);

            if (!line_segments.empty())
            {
                gGL.flush();
                gGL.setLineWidth(line_width);
                gGL.begin(LLRender::LINES);
                for (const auto& segment : line_segments)
                {
                    gGL.vertex2f(segment.first.mV[VX], segment.first.mV[VY]);
                    gGL.vertex2f(segment.second.mV[VX], segment.second.mV[VY]);
                }
                gGL.end();
                gGL.setLineWidth(1.f);
            }
            break;
        }
        case SnapshotGuideState::Style::Diagonal:
        {
            const F32 line_width = llmax(thickness, 1.f);
            gGL.flush();
            gGL.setLineWidth(line_width);
            gGL.begin(LLRender::LINES);
            gGL.vertex2f(left_px, bottom_px);
            gGL.vertex2f(right_px, top_px);
            gGL.vertex2f(left_px, top_px);
            gGL.vertex2f(right_px, bottom_px);
            gGL.end();
            gGL.setLineWidth(1.f);
            break;
        }
    }

    gGL.matrixMode(LLRender::MM_MODELVIEW);
    gGL.popMatrix();
    gGL.matrixMode(LLRender::MM_PROJECTION);
    gGL.popMatrix();
    gGLLastMatrix = nullptr;

    ui_shader->unbind();

    mSnapshotGuideState.active = false;
}
// </FS:Beq>

// <FS:Beq> FIRE-32023 Focus Point Rendering
void LLPipeline::renderFocusPoint()
{
    static LLCachedControl<bool> render_focus_point_crosshair(gSavedSettings, "FSFocusPointRender", false);
    if (sDoFEnabled && render_focus_point_crosshair && gPipeline.hasRenderDebugFeatureMask(LLPipeline::RENDER_DEBUG_FEATURE_UI))
    {
        gDebugProgram.bind();
        LLVector3 focus_point = sLastFocusPoint;
        F32 size = 0.02f;
        LLGLDepthTest gls_depth(GL_FALSE);
        gGL.pushMatrix();
        gGL.translatef(focus_point.mV[VX], focus_point.mV[VY], focus_point.mV[VZ]);
           
        gGL.begin(LLRender::LINES);
        if (LLPipeline::FSFocusPointLocked)
        {
            gGL.color4f(1.0f, 0.0f, 0.0f, 0.5f);
        }
        else
        {
            gGL.color4f(1.0f, 1.0f, 0.0f, 0.5f);
        }
        gGL.vertex3f(-size, 0.0f, 0.0f);
        gGL.vertex3f(size, 0.0f, 0.0f);

        // Y-axis (Green)
        gGL.vertex3f(0.0f, -size, 0.0f);
        gGL.vertex3f(0.0f, size, 0.0f);

        // Z-axis (Blue)
        gGL.vertex3f(0.0f, 0.0f, -size);
        gGL.vertex3f(0.0f, 0.0f, size);
    
        gGL.end();

        gGL.popMatrix();
        gGL.flush();
        gDebugProgram.unbind();
    }

    // renderDoF() sets this again on frames where DoF runs, so the crosshair isn't left behind when DoF is skipped
    sDoFEnabled = false;
}
// </FS:Beq>

void LLPipeline::renderPhysicsDisplay()
{
    if (!hasRenderDebugMask(LLPipeline::RENDER_DEBUG_PHYSICS_SHAPES))
    {
        return;
    }

    gGL.flush();
    gDebugProgram.bind();

    LLGLEnable polygon_offset_line(GL_POLYGON_OFFSET_LINE);
    // <FS:Trish> FSRenderReverseZ: toward the camera under either depth convention
    //glPolygonOffset(3.f, 3.f);
    FSReverseZ::polygonOffset(3.f, 3.f);
    // </FS:Trish>
    gGL.setLineWidth(3.f);
    LLGLEnable blend(GL_BLEND);
    gGL.setSceneBlendType(LLRender::BT_ALPHA);

    for (int pass = 0; pass < 3; ++pass)
    {
        // pass 0 - depth write enabled, color write disabled, fill
        // pass 1 - depth write disabled, color write enabled, fill
        // pass 2 - depth write disabled, color write enabled, wireframe
        gGL.setColorMask(pass >= 1, false);
        LLGLDepthTest depth(GL_TRUE, pass == 0);

        bool wireframe = (pass == 2);

        if (wireframe)
        {
            glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
        }

        for (LLWorld::region_list_t::const_iterator iter = LLWorld::getInstance()->getRegionList().begin();
            iter != LLWorld::getInstance()->getRegionList().end(); ++iter)
        {
            LLViewerRegion* region = *iter;
            for (U32 i = 0; i < LLViewerRegion::NUM_PARTITIONS; i++)
            {
                LLSpatialPartition* part = region->getSpatialPartition(i);
                if (part)
                {
                    if (hasRenderType(part->mDrawableType))
                    {
                        part->renderPhysicsShapes(wireframe);
                    }
                }
            }
        }
        gGL.flush();

        if (wireframe)
        {
            glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
        }
    }
    gGL.setLineWidth(1.f);
    gDebugProgram.unbind();

}

extern std::set<LLSpatialGroup*> visible_selected_groups;

void LLPipeline::renderDebug()
{
    LL_PROFILE_ZONE_SCOPED_CATEGORY_PIPELINE;

    assertInitialized();

    if (gCubeSnapshot || sReflectionRender)
    {
        return;
    }

    bool hud_only = hasRenderType(LLPipeline::RENDER_TYPE_HUD);

    if (!hud_only )
    {
        //Render any navmesh geometry
        LLPathingLib *llPathingLibInstance = LLPathingLib::getInstance();
        if ( llPathingLibInstance != NULL )
        {
            //character floater renderables

            LLHandle<LLFloaterPathfindingCharacters> pathfindingCharacterHandle = LLFloaterPathfindingCharacters::getInstanceHandle();
            if ( !pathfindingCharacterHandle.isDead() )
            {
                LLFloaterPathfindingCharacters *pathfindingCharacter = pathfindingCharacterHandle.get();

                // <FS:Trish> Mouselook hides floaters, keep rendering only if this one was visible before that
                //if ( pathfindingCharacter->getVisible() || gAgentCamera.cameraMouselook() )
                if ( pathfindingCharacter->getVisible() || (gAgentCamera.cameraMouselook() && pathfindingCharacter->getLastVisible()) )
                // </FS:Trish>
                {
                    gPathfindingProgram.bind();
                    gPathfindingProgram.uniform1f(sTint, 1.f);
                    gPathfindingProgram.uniform1f(sAmbiance, 1.f);
                    gPathfindingProgram.uniform1f(sAlphaScale, 1.f);

                    //Requried character physics capsule render parameters
                    LLUUID id;
                    LLVector3 pos;
                    LLQuaternion rot;

                    if ( pathfindingCharacter->isPhysicsCapsuleEnabled( id, pos, rot ) )
                    {
                        //remove blending artifacts
                        gGL.setColorMask(false, false);
                        llPathingLibInstance->renderSimpleShapeCapsuleID( gGL, id, pos, rot );
                        gGL.setColorMask(true, false);
                        LLGLEnable blend(GL_BLEND);
                        gPathfindingProgram.uniform1f(sAlphaScale, 0.90f);
                        llPathingLibInstance->renderSimpleShapeCapsuleID( gGL, id, pos, rot );
                        gPathfindingProgram.bind();
                    }
                }
            }


            //pathing console renderables
            LLHandle<LLFloaterPathfindingConsole> pathfindingConsoleHandle = LLFloaterPathfindingConsole::getInstanceHandle();
            if (!pathfindingConsoleHandle.isDead())
            {
                LLFloaterPathfindingConsole *pathfindingConsole = pathfindingConsoleHandle.get();

                // <FS:Trish> Mouselook hides floaters, keep rendering only if this one was visible before that
                //if ( pathfindingConsole->getVisible() || gAgentCamera.cameraMouselook() )
                if ( pathfindingConsole->getVisible() || (gAgentCamera.cameraMouselook() && pathfindingConsole->getLastVisible()) )
                // </FS:Trish>
                {
                    F32 ambiance = gSavedSettings.getF32("PathfindingAmbiance");

                    gPathfindingProgram.bind();

                    gPathfindingProgram.uniform1f(sTint, 1.f);
                    gPathfindingProgram.uniform1f(sAmbiance, ambiance);
                    gPathfindingProgram.uniform1f(sAlphaScale, 1.f);

                    if ( !pathfindingConsole->isRenderWorld() )
                    {
                        const LLColor4 clearColor = gSavedSettings.getColor4("PathfindingNavMeshClear");
                        gGL.setColorMask(true, true);
                        glClearColor(clearColor.mV[0],clearColor.mV[1],clearColor.mV[2],0);
                        glClear(GL_DEPTH_BUFFER_BIT | GL_COLOR_BUFFER_BIT); // no stencil -- deprecated | GL_STENCIL_BUFFER_BIT);
                        gGL.setColorMask(true, false);
                        glPolygonMode( GL_FRONT_AND_BACK, GL_FILL );
                    }

                    //NavMesh
                    if ( pathfindingConsole->isRenderNavMesh() )
                    {
                        gGL.setLineWidth(2.0f);
                        LLGLEnable cull(GL_CULL_FACE);
                        LLGLDisable blend(GL_BLEND);

                        if ( pathfindingConsole->isRenderWorld() )
                        {
                            LLGLEnable blend(GL_BLEND);
                            gPathfindingProgram.uniform1f(sAlphaScale, 0.66f);
                            llPathingLibInstance->renderNavMesh();
                        }
                        else
                        {
                            llPathingLibInstance->renderNavMesh();
                        }

                        //render edges
                        gPathfindingNoNormalsProgram.bind();
                        gPathfindingNoNormalsProgram.uniform1f(sTint, 1.f);
                        gPathfindingNoNormalsProgram.uniform1f(sAlphaScale, 1.f);
                        llPathingLibInstance->renderNavMeshEdges();
                        gPathfindingProgram.bind();

                        gGL.flush();
                        glPolygonMode( GL_FRONT_AND_BACK, GL_FILL );
                        gGL.setLineWidth(1.0f);
                        gGL.flush();
                    }
                    //User designated path
                    if ( LLPathfindingPathTool::getInstance()->isRenderPath() )
                    {
                        //The path
                        gUIProgram.bind();
                        gGL.getTexUnit(0)->bind(LLViewerFetchedTexture::sWhiteImagep);
                        llPathingLibInstance->renderPath();
                        gPathfindingProgram.bind();

                        //The bookends
                        //remove blending artifacts
                        gGL.setColorMask(false, false);
                        llPathingLibInstance->renderPathBookend( gGL, LLPathingLib::LLPL_START );
                        llPathingLibInstance->renderPathBookend( gGL, LLPathingLib::LLPL_END );

                        gGL.setColorMask(true, false);
                        //render the bookends
                        LLGLEnable blend(GL_BLEND);
                        gPathfindingProgram.uniform1f(sAlphaScale, 0.90f);
                        llPathingLibInstance->renderPathBookend( gGL, LLPathingLib::LLPL_START );
                        llPathingLibInstance->renderPathBookend( gGL, LLPathingLib::LLPL_END );
                        gPathfindingProgram.bind();
                    }

                    if ( pathfindingConsole->isRenderWaterPlane() )
                    {
                        LLGLEnable blend(GL_BLEND);
                        gPathfindingProgram.uniform1f(sAlphaScale, 0.90f);
                        llPathingLibInstance->renderSimpleShapes( gGL, gAgent.getRegion()->getWaterHeight() );
                    }
                //physics/exclusion shapes
                if ( pathfindingConsole->isRenderAnyShapes() )
                {
                        U32 render_order[] = {
                            1 << LLPathingLib::LLST_ObstacleObjects,
                            1 << LLPathingLib::LLST_WalkableObjects,
                            1 << LLPathingLib::LLST_ExclusionPhantoms,
                            1 << LLPathingLib::LLST_MaterialPhantoms,
                        };

                        U32 flags = pathfindingConsole->getRenderShapeFlags();

                        for (U32 i = 0; i < 4; i++)
                        {
                            if (!(flags & render_order[i]))
                            {
                                continue;
                            }

                            //turn off backface culling for volumes so they are visible when camera is inside volume
                            LLGLDisable cull(i >= 2 ? GL_CULL_FACE : 0);

                            gGL.flush();
                            glPolygonMode( GL_FRONT_AND_BACK, GL_FILL );

                            //get rid of some z-fighting
                            LLGLEnable polyOffset(GL_POLYGON_OFFSET_FILL);
                            // <FS:Trish> FSRenderReverseZ: toward the camera under either depth convention
                            //glPolygonOffset(1.0f, 1.0f);
                            FSReverseZ::polygonOffset(1.0f, 1.0f);
                            // </FS:Trish>

                            //render to depth first to avoid blending artifacts
                            gGL.setColorMask(false, false);
                            llPathingLibInstance->renderNavMeshShapesVBO( render_order[i] );
                            gGL.setColorMask(true, false);

                            //get rid of some z-fighting
                            // <FS:Trish> FSRenderReverseZ: toward the camera under either depth convention
                            //glPolygonOffset(0.f, 0.f);
                            FSReverseZ::polygonOffset(0.f, 0.f);
                            // </FS:Trish>

                            LLGLEnable blend(GL_BLEND);

                            {
                                gPathfindingProgram.uniform1f(sAmbiance, ambiance);

                                { //draw solid overlay
                                    LLGLDepthTest depth(GL_TRUE, GL_FALSE, GL_LEQUAL);
                                    llPathingLibInstance->renderNavMeshShapesVBO( render_order[i] );
                                    gGL.flush();
                                }

                                LLGLEnable lineOffset(GL_POLYGON_OFFSET_LINE);
                                glPolygonMode( GL_FRONT_AND_BACK, GL_LINE );

                                F32 offset = gSavedSettings.getF32("PathfindingLineOffset");

                                if (pathfindingConsole->isRenderXRay())
                                {
                                    gPathfindingProgram.uniform1f(sTint, gSavedSettings.getF32("PathfindingXRayTint"));
                                    gPathfindingProgram.uniform1f(sAlphaScale, gSavedSettings.getF32("PathfindingXRayOpacity"));
                                    LLGLEnable blend(GL_BLEND);
                                    LLGLDepthTest depth(GL_TRUE, GL_FALSE, GL_GREATER);

                                    // <FS:Trish> FSRenderReverseZ: toward the camera under either depth convention
                                    //glPolygonOffset(offset, -offset);
                                    FSReverseZ::polygonOffset(offset, -offset);
                                    // </FS:Trish>

                                    if (gSavedSettings.getBOOL("PathfindingXRayWireframe"))
                                    { //draw hidden wireframe as darker and less opaque
                                        gPathfindingProgram.uniform1f(sAmbiance, 1.f);
                                        llPathingLibInstance->renderNavMeshShapesVBO( render_order[i] );
                                    }
                                    else
                                    {
                                        glPolygonMode( GL_FRONT_AND_BACK, GL_FILL );
                                        gPathfindingProgram.uniform1f(sAmbiance, ambiance);
                                        llPathingLibInstance->renderNavMeshShapesVBO( render_order[i] );
                                        glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
                                    }
                                }

                                { //draw visible wireframe as brighter, thicker and more opaque
                                    // <FS:Trish> FSRenderReverseZ: toward the camera under either depth convention
                                    //glPolygonOffset(offset, offset);
                                    FSReverseZ::polygonOffset(offset, offset);
                                    // </FS:Trish>
                                    gPathfindingProgram.uniform1f(sAmbiance, 1.f);
                                    gPathfindingProgram.uniform1f(sTint, 1.f);
                                    gPathfindingProgram.uniform1f(sAlphaScale, 1.f);

                                    gGL.setLineWidth(gSavedSettings.getF32("PathfindingLineWidth"));
                                    LLGLDisable blendOut(GL_BLEND);
                                    llPathingLibInstance->renderNavMeshShapesVBO( render_order[i] );
                                    gGL.flush();
                                    gGL.setLineWidth(1.f);
                                }

                                glPolygonMode( GL_FRONT_AND_BACK, GL_FILL );
                            }
                        }
                    }

                    // <FS:Trish> FSRenderReverseZ: toward the camera under either depth convention
                    //glPolygonOffset(0.f, 0.f);
                    FSReverseZ::polygonOffset(0.f, 0.f);
                    // </FS:Trish>

                    if ( pathfindingConsole->isRenderNavMesh() && pathfindingConsole->isRenderXRay() )
                    {   //render navmesh xray
                        F32 ambiance = gSavedSettings.getF32("PathfindingAmbiance");

                        LLGLEnable lineOffset(GL_POLYGON_OFFSET_LINE);
                        LLGLEnable polyOffset(GL_POLYGON_OFFSET_FILL);

                        F32 offset = gSavedSettings.getF32("PathfindingLineOffset");
                        // <FS:Trish> FSRenderReverseZ: toward the camera under either depth convention
                        //glPolygonOffset(offset, -offset);
                        FSReverseZ::polygonOffset(offset, -offset);
                        // </FS:Trish>

                        LLGLEnable blend(GL_BLEND);
                        LLGLDepthTest depth(GL_TRUE, GL_FALSE, GL_GREATER);
                        gGL.flush();
                        gGL.setLineWidth(2.0f);
                        LLGLEnable cull(GL_CULL_FACE);

                        gPathfindingProgram.uniform1f(sTint, gSavedSettings.getF32("PathfindingXRayTint"));
                        gPathfindingProgram.uniform1f(sAlphaScale, gSavedSettings.getF32("PathfindingXRayOpacity"));

                        if (gSavedSettings.getBOOL("PathfindingXRayWireframe"))
                        { //draw hidden wireframe as darker and less opaque
                            glPolygonMode( GL_FRONT_AND_BACK, GL_LINE );
                            gPathfindingProgram.uniform1f(sAmbiance, 1.f);
                            llPathingLibInstance->renderNavMesh();
                            glPolygonMode( GL_FRONT_AND_BACK, GL_FILL );
                        }
                        else
                        {
                            gPathfindingProgram.uniform1f(sAmbiance, ambiance);
                            llPathingLibInstance->renderNavMesh();
                        }

                        //render edges
                        gPathfindingNoNormalsProgram.bind();
                        gPathfindingNoNormalsProgram.uniform1f(sTint, gSavedSettings.getF32("PathfindingXRayTint"));
                        gPathfindingNoNormalsProgram.uniform1f(sAlphaScale, gSavedSettings.getF32("PathfindingXRayOpacity"));
                        llPathingLibInstance->renderNavMeshEdges();
                        gPathfindingProgram.bind();

                        gGL.flush();
                        gGL.setLineWidth(1.0f);
                    }

                    // <FS:Trish> FSRenderReverseZ: toward the camera under either depth convention
                    //glPolygonOffset(0.f, 0.f);
                    FSReverseZ::polygonOffset(0.f, 0.f);
                    // </FS:Trish>

                    gGL.flush();
                    gPathfindingProgram.unbind();
                }
            }
        }
    }

    gGLLastMatrix = NULL;
    gGL.loadMatrix(gGLModelView);
    gGL.setColorMask(true, false);


    if (!hud_only && !mDebugBlips.empty())
    { //render debug blips
        gUIProgram.bind();
        gGL.color4f(1, 1, 1, 1);

        gGL.getTexUnit(0)->bind(LLViewerFetchedTexture::sWhiteImagep, true);

        glPointSize(8.f);
        LLGLDepthTest depth(GL_TRUE, GL_TRUE, GL_ALWAYS);

        gGL.begin(LLRender::POINTS);
        for (std::list<DebugBlip>::iterator iter = mDebugBlips.begin(); iter != mDebugBlips.end(); )
        {
            DebugBlip& blip = *iter;

            blip.mAge += gFrameIntervalSeconds.value();
            if (blip.mAge > 2.f)
            {
                mDebugBlips.erase(iter++);
            }
            else
            {
                iter++;
            }

            blip.mPosition.mV[2] += gFrameIntervalSeconds.value()*2.f;

            gGL.color4fv(blip.mColor.mV);
            gGL.vertex3fv(blip.mPosition.mV);
        }
        gGL.end();
        gGL.flush();
        glPointSize(1.f);
    }

    // Debug stuff.
    if (gPipeline.hasRenderDebugMask(LLPipeline::RENDER_DEBUG_OCTREE |
        LLPipeline::RENDER_DEBUG_OCCLUSION |
        LLPipeline::RENDER_DEBUG_LIGHTS |
        LLPipeline::RENDER_DEBUG_BATCH_SIZE |
        LLPipeline::RENDER_DEBUG_UPDATE_TYPE |
        LLPipeline::RENDER_DEBUG_BBOXES |
        LLPipeline::RENDER_DEBUG_NORMALS |
        LLPipeline::RENDER_DEBUG_POINTS |
        LLPipeline::RENDER_DEBUG_TEXTURE_AREA |
        LLPipeline::RENDER_DEBUG_TEXTURE_ANIM |
        LLPipeline::RENDER_DEBUG_RAYCAST |
        LLPipeline::RENDER_DEBUG_AVATAR_VOLUME |
        LLPipeline::RENDER_DEBUG_AVATAR_JOINTS |
        LLPipeline::RENDER_DEBUG_AGENT_TARGET |
        LLPipeline::RENDER_DEBUG_SHADOW_FRUSTA |
        LLPipeline::RENDER_DEBUG_TEXEL_DENSITY))
    {
        LL_PROFILE_ZONE_NAMED_CATEGORY_DISPLAY("render debug bridges");

        for (LLViewerRegion* region : LLWorld::getInstance()->getRegionList())
        {
            for (U32 i = 0; i < LLViewerRegion::NUM_PARTITIONS; i++)
            {
                LLSpatialPartition* part = region->getSpatialPartition(i);
                if (part)
                {
                    if ((hud_only && (part->mDrawableType == RENDER_TYPE_HUD || part->mDrawableType == RENDER_TYPE_HUD_PARTICLES)) ||
                        (!hud_only && hasRenderType(part->mDrawableType)))
                    {
                        part->renderDebug();
                    }
                }
            }
        }

        for (LLCullResult::bridge_iterator i = sCull->beginVisibleBridge(); i != sCull->endVisibleBridge(); ++i)
        {
            LLSpatialBridge* bridge = *i;
            if (!bridge->isDead() && hasRenderType(bridge->mDrawableType))
            {
                gGL.pushMatrix();
                gGL.multMatrix((F32*)bridge->mDrawable->getRenderMatrix().mMatrix);
                bridge->renderDebug();
                gGL.popMatrix();
            }
        }
    }

    LL::GLTFSceneManager::instance().renderDebug();

    if (gPipeline.hasRenderDebugMask(LLPipeline::RENDER_DEBUG_OCCLUSION))
    { //render visible selected group occlusion geometry
        gDebugProgram.bind();
        LLGLDepthTest depth(GL_TRUE, GL_FALSE);
        gGL.diffuseColor3f(1,0,1);
        for (std::set<LLSpatialGroup*>::iterator iter = visible_selected_groups.begin(); iter != visible_selected_groups.end(); ++iter)
        {
            LLSpatialGroup* group = *iter;

            LLVector4a fudge;
            fudge.splat(0.25f); //SG_OCCLUSION_FUDGE

            LLVector4a size;
            const LLVector4a* bounds = group->getBounds();
            size.setAdd(fudge, bounds[1]);

            drawBox(bounds[0], size);
        }
    }

    visible_selected_groups.clear();

    //draw reflection probes and links between them
    if (gPipeline.hasRenderDebugMask(LLPipeline::RENDER_DEBUG_REFLECTION_PROBES) && !hud_only)
    {
        mReflectionMapManager.renderDebug();
    }

    static LLCachedControl<bool> render_ref_probe_volumes(gSavedSettings, "RenderReflectionProbeVolumes");
    if (render_ref_probe_volumes && !hud_only)
    {
        LL_PROFILE_ZONE_NAMED_CATEGORY_PIPELINE("probe debug display");

        bindDeferredShader(gReflectionProbeDisplayProgram, NULL);
        mScreenTriangleVB->setBuffer();

        LLGLEnable blend(GL_BLEND);
        LLGLDepthTest depth(GL_FALSE);

        mScreenTriangleVB->drawArrays(LLRender::TRIANGLES, 0, 3);

        unbindDeferredShader(gReflectionProbeDisplayProgram);
    }

    gUIProgram.bind();

    if (hasRenderDebugMask(LLPipeline::RENDER_DEBUG_RAYCAST) && !hud_only)
    { //draw crosshairs on particle intersection
        if (gDebugRaycastParticle)
        {
            gDebugProgram.bind();

            gGL.getTexUnit(0)->unbind(LLTexUnit::TT_TEXTURE);

            LLVector3 center(gDebugRaycastParticleIntersection.getF32ptr());
            LLVector3 size(0.1f, 0.1f, 0.1f);

            LLVector3 p[6];

            p[0] = center + size.scaledVec(LLVector3(1,0,0));
            p[1] = center + size.scaledVec(LLVector3(-1,0,0));
            p[2] = center + size.scaledVec(LLVector3(0,1,0));
            p[3] = center + size.scaledVec(LLVector3(0,-1,0));
            p[4] = center + size.scaledVec(LLVector3(0,0,1));
            p[5] = center + size.scaledVec(LLVector3(0,0,-1));

            gGL.begin(LLRender::LINES);
            gGL.diffuseColor3f(1.f, 1.f, 0.f);
            for (U32 i = 0; i < 6; i++)
            {
                gGL.vertex3fv(p[i].mV);
            }
            gGL.end();
            gGL.flush();

            gDebugProgram.unbind();
        }
    }

    if (hasRenderDebugMask(LLPipeline::RENDER_DEBUG_SHADOW_FRUSTA) && !hud_only)
    {
        LLVertexBuffer::unbind();

        LLGLEnable blend(GL_BLEND);
        LLGLDepthTest depth(true, false);
        LLGLDisable cull(GL_CULL_FACE);

        gGL.color4f(1,1,1,1);
        gGL.getTexUnit(0)->unbind(LLTexUnit::TT_TEXTURE);

        F32 a = 0.1f;

        F32 col[] =
        {
            1,0,0,a,
            0,1,0,a,
            0,0,1,a,
            1,0,1,a,

            1,1,0,a,
            0,1,1,a,
            1,1,1,a,
            1,0,1,a,
        };

        for (U32 i = 0; i < 8; i++)
        {
            LLVector3* frust = mShadowCamera[i].mAgentFrustum;

            if (i > 3)
            { //render shadow frusta as volumes
                if (mShadowFrustPoints[i-4].empty())
                {
                    continue;
                }

                gGL.color4fv(col+(i-4)*4);

                gGL.begin(LLRender::TRIANGLE_STRIP);
                gGL.vertex3fv(frust[0].mV); gGL.vertex3fv(frust[4].mV);
                gGL.vertex3fv(frust[1].mV); gGL.vertex3fv(frust[5].mV);
                gGL.vertex3fv(frust[2].mV); gGL.vertex3fv(frust[6].mV);
                gGL.vertex3fv(frust[3].mV); gGL.vertex3fv(frust[7].mV);
                gGL.vertex3fv(frust[0].mV); gGL.vertex3fv(frust[4].mV);
                gGL.end();


                gGL.begin(LLRender::TRIANGLE_STRIP);
                gGL.vertex3fv(frust[0].mV);
                gGL.vertex3fv(frust[1].mV);
                gGL.vertex3fv(frust[3].mV);
                gGL.vertex3fv(frust[2].mV);
                gGL.end();

                gGL.begin(LLRender::TRIANGLE_STRIP);
                gGL.vertex3fv(frust[4].mV);
                gGL.vertex3fv(frust[5].mV);
                gGL.vertex3fv(frust[7].mV);
                gGL.vertex3fv(frust[6].mV);
                gGL.end();
            }


            if (i < 4)
            {

                //if (i == 0 || !mShadowFrustPoints[i].empty())
                {
                    //render visible point cloud
                    gGL.flush();
                    glPointSize(8.f);
                    gGL.begin(LLRender::POINTS);

                    F32* c = col+i*4;
                    gGL.color3fv(c);

                    for (U32 j = 0; j < mShadowFrustPoints[i].size(); ++j)
                        {
                            gGL.vertex3fv(mShadowFrustPoints[i][j].mV);

                        }
                    gGL.end();

                    gGL.flush();
                    glPointSize(1.f);

                    LLVector3* ext = mShadowExtents[i];
                    LLVector3 pos = (ext[0]+ext[1])*0.5f;
                    LLVector3 size = (ext[1]-ext[0])*0.5f;
                    drawBoxOutline(pos, size);

                    //render camera frustum splits as outlines
                    gGL.begin(LLRender::LINES);
                    gGL.vertex3fv(frust[0].mV); gGL.vertex3fv(frust[1].mV);
                    gGL.vertex3fv(frust[1].mV); gGL.vertex3fv(frust[2].mV);
                    gGL.vertex3fv(frust[2].mV); gGL.vertex3fv(frust[3].mV);
                    gGL.vertex3fv(frust[3].mV); gGL.vertex3fv(frust[0].mV);
                    gGL.vertex3fv(frust[4].mV); gGL.vertex3fv(frust[5].mV);
                    gGL.vertex3fv(frust[5].mV); gGL.vertex3fv(frust[6].mV);
                    gGL.vertex3fv(frust[6].mV); gGL.vertex3fv(frust[7].mV);
                    gGL.vertex3fv(frust[7].mV); gGL.vertex3fv(frust[4].mV);
                    gGL.vertex3fv(frust[0].mV); gGL.vertex3fv(frust[4].mV);
                    gGL.vertex3fv(frust[1].mV); gGL.vertex3fv(frust[5].mV);
                    gGL.vertex3fv(frust[2].mV); gGL.vertex3fv(frust[6].mV);
                    gGL.vertex3fv(frust[3].mV); gGL.vertex3fv(frust[7].mV);
                    gGL.end();
                }
            }

            /*gGL.flush();
             gGL.setLineWidth(16-i*2);
            for (LLWorld::region_list_t::const_iterator iter = LLWorld::getInstance()->getRegionList().begin();
                    iter != LLWorld::getInstance()->getRegionList().end(); ++iter)
            {
                LLViewerRegion* region = *iter;
                for (U32 j = 0; j < LLViewerRegion::NUM_PARTITIONS; j++)
                {
                    LLSpatialPartition* part = region->getSpatialPartition(j);
                    if (part)
                    {
                        if (hasRenderType(part->mDrawableType))
                        {
                            part->renderIntersectingBBoxes(&mShadowCamera[i]);
                        }
                    }
                }
            }
            gGL.flush();
             gGL.setLineWidth(1.f);*/
        }
    }

    if (mRenderDebugMask & RENDER_DEBUG_WIND_VECTORS)
    {
        gAgent.getRegion()->mWind.renderVectors();
    }

    if (mRenderDebugMask & RENDER_DEBUG_COMPOSITION)
    {
        // Debug composition layers
        F32 x, y;

        gGL.getTexUnit(0)->unbind(LLTexUnit::TT_TEXTURE);

        if (gAgent.getRegion())
        {
            gGL.begin(LLRender::POINTS);
            // Draw the composition layer for the region that I'm in.
            for (x = 0; x <= 260; x++)
            {
                for (y = 0; y <= 260; y++)
                {
                    if ((x > 255) || (y > 255))
                    {
                        gGL.color4f(1.f, 0.f, 0.f, 1.f);
                    }
                    else
                    {
                        gGL.color4f(0.f, 0.f, 1.f, 1.f);
                    }
                    F32 z = gAgent.getRegion()->getCompositionXY((S32)x, (S32)y);
                    z *= 5.f;
                    z += 50.f;
                    gGL.vertex3f(x, y, z);
                }
            }
            gGL.end();
        }
    }

    gGL.flush();
    gUIProgram.unbind();
}
