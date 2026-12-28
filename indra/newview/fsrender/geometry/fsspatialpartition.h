/**
 * @file fsspatialpartition.h
 * @brief The fork's spatial group code (fsspatialpartition.cpp), called from llspatialpartition.cpp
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

#ifndef FS_SPATIALPARTITION_H
#define FS_SPATIALPARTITION_H

#include "llvector4a.h"
#include "fsrender/shadows/fsshadowcacheoffenders.h"

class LLCamera;
class LLCullResult;
class LLDrawable;
class LLSpatialGroup;

// FSPerfShadowStaticCache: report static geometry changes (agent space extents) to the far sun cascade cache and the
// projector shadow cache
void fs_note_static_shadow_change(LLSpatialGroup* group, const LLVector4a* extents, bool no_depth_change = false,
                                  bool lod_only = false, const LLDrawable* who = nullptr,
                                  FSShadowCacheOffenders::EKind kind = FSShadowCacheOffenders::KIND_UNKNOWN);
// LLSpatialPartition::move, around its remove and put: while one lives, the notes of drawables leaving and joining
// static groups are re-filings (KIND_REFILED), not objects added or removed. They wait while the camera moves,
// like a detail change (FSRenderMovingShadowCache): most come from detail switches, whose new bounds no longer fit
// the octree node.
struct FSRefileScope
{
    FSRefileScope();
    ~FSRefileScope();
};

// LLVOVolume::updateGeometry, for the rest of the update: whether it is a detail change and nothing else. And
// LLPipeline::processPartitionQ, whose moves are all size changes: the bin radius changed after a detail switch (queued
// by LLVOVolume::updateLOD a frame later, where most of the moves came from) or a shrink wrap.
struct FSLODMoveScope
{
    explicit FSLODMoveScope(bool lod_only);
    ~FSLODMoveScope();
    bool mSaved;
};
// LLSpatialPartition::move, once the drawable no longer fits its group the stock way: a detail change keeps its group
// while its centre is still inside the group's node and its size is at most 4 times the node's (smaller is fine). A
// detail level's bounding box differs from the last one, often enough to move the object to another group:
// both groups were rebuilt and the far shadows told an object left and joined. The group's bounds grow or shrink to
// what its objects cover, so culling stays right. True when it was kept (the group is marked as the stock keep does).
bool fs_keep_in_group_for_lod(LLSpatialGroup* group, LLDrawable* drawablep);

const LLDrawable* fs_group_culprit(LLSpatialGroup* group, FSShadowCacheOffenders::EKind& kind);
bool fs_group_lod_only(LLSpatialGroup* group);
// LLSurfacePatch::updateVisibility: a terrain patch whose detail (render stride) changed while the camera moved, it and
// the neighbours it stitches to. Patches change detail only while in view, so orbiting brought patches with an old
// detail into view and each rebuilt at once, positions and all, redrawing the far shadows. Their rebuilds now count as
// detail changes for FSRenderMovingShadowCache (fs_group_lod_only).
void fs_note_terrain_stride(const LLDrawable* drawablep);

// FSPerfNearestFirst, LLPipeline::postSort for the main view, before the render map is built: puts the visible groups in
// nearest first order, so the opaque passes draw what is in front first and the depth test drops what it hides
// before it is shaded
void fs_nearest_first(LLCullResult& result, const LLCamera& camera);
// LLSurfacePatch::updateVisibility, FSRenderMovingLODKeepDetail: whether a patch keeps its finer detail (render stride)
// instead of getting coarser while the camera moves. Orbiting swept every patch's distance and switched its detail back
// and forth, each switch rebuilding it and its neighbours and redrawing the far shadows.
bool fs_terrain_keep_detail(U32 old_stride, U32 new_stride);
// fs_update_camera_motion, once a frame: once still, patches held above make terrain visibility update again, as the
// update is skipped while the camera and the terrain are unchanged
void fs_terrain_catch_up();
bool fs_extents_close(const LLVector4a* before, const LLVector4a* after);
bool fs_group_moves_vertices(LLSpatialGroup* group);

// LLSpatialGroup::rebuildGeom: what the group was before the rebuild (constructed before it), noted after it
struct FSGroupRebuildNote
{
    explicit FSGroupRebuildNote(LLSpatialGroup* group);
    void after();

    LLSpatialGroup* mGroup;
    bool fs_geom_dirty = false;
    LLVector4a fs_before[2];
    bool fs_moves = true; // FSPerfShadowStaticCacheStable
    bool fs_lod_only = false; // FSRenderMovingShadowCache
    const LLDrawable* fs_who = nullptr; // FSPerfShadowBatchStats, FSPerfShadowStaticCacheFilter
    FSShadowCacheOffenders::EKind fs_kind = FSShadowCacheOffenders::KIND_UNKNOWN;
};

// LLSpatialGroup::rebuildMesh, before the rebuild
void fs_note_mesh_rebuild(LLSpatialGroup* group);

// FSPerfAlphaResortOnly: whether a distance re-sort of the group's blended alpha faces would keep their draw order
bool fs_alpha_sort_order_unchanged(LLSpatialGroup* group, const LLCamera& camera);

#endif // FS_SPATIALPARTITION_H
