/**
 * @file fslampfitting.cpp
 * @brief How far a lamp's own fitting reaches around its light (FSRenderLightFittingDistance)
 *
 * $LicenseInfo:firstyear=2026&license=fsviewerlgpl$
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

#include "fsrender/shadows/fslampfitting.h"

#include "lldrawable.h"
#include "llspatialpartition.h"
#include "lltextureentry.h"
#include "llviewercontrol.h"
#include "llviewerobject.h"
#include "llviewerregion.h"
#include "llvolume.h"
#include "llvovolume.h"
#include "llworld.h"

#include "boost/functional/hash.hpp"

#include <algorithm>
#include <map>
#include <vector>

extern bool gCubeSnapshot;

namespace
{
    // How often a light's surroundings are looked at. The triangles are only read when something there changed.
    constexpr F32 CHECK_SECONDS = 1.f;
    // Lights not asked about for this long are forgotten
    constexpr F32 FORGET_SECONDS = 30.f;
    // Kept between the end of the clear space and what limits it, which must stay in the map
    constexpr F32 MARGIN = 0.02f;
    // Steps of the result: a small change of detail nearby must not draw the maps again
    constexpr F32 STEP = 0.02f;
    // The widest a part of a lamp is, by its second largest side (a post or a chain may be long):
    // a piece of the light's linkset, one with the light inside it, and an object not linked to the light
    constexpr F32 PART_WIDTH = 0.5f;
    constexpr F32 HOUSING_WIDTH = 1.5f;
    constexpr F32 UNLINKED_HOUSING_WIDTH = 0.8f;
    // Past this many triangles near one light the search gives up and nothing is left out
    constexpr U32 MAX_TRIANGLES = 200000;
    // Fainter faces don't count as something the light must not pass
    constexpr F32 MIN_ALPHA = 0.1f;

    struct Entry
    {
        LLVector3 mOrigin;
        size_t mSignature = 0;
        F32 mClear = 0.f;
        F32 mChecked = -1000.f;
        F32 mUsed = 0.f;
    };
    std::map<LLUUID, Entry> sEntries;

    // Half the side of the smallest cube around the origin, along the axes, that touches triangle abc: the
    // largest gap over the separating axes of a box and a triangle, each over how far a unit cube reaches on it
    F32 cube_to_triangle(const LLVector3& a, const LLVector3& b, const LLVector3& c, F32 enough)
    {
        F32 best = 0.f;
        auto axis = [&](const LLVector3& n)
        {
            const F32 reach = fabsf(n.mV[VX]) + fabsf(n.mV[VY]) + fabsf(n.mV[VZ]);
            if (reach < 1e-9f)
            {
                return;
            }
            const F32 pa = a * n;
            const F32 pb = b * n;
            const F32 pc = c * n;
            const F32 gap = llmax(llmin(pa, pb, pc), -llmax(pa, pb, pc));
            best = llmax(best, gap / reach);
        };
        for (U32 i = 0; i < 3; ++i)
        {
            const F32 lo = llmin(a.mV[i], b.mV[i], c.mV[i]);
            const F32 hi = llmax(a.mV[i], b.mV[i], c.mV[i]);
            best = llmax(best, lo, -hi);
        }
        if (best >= enough)
        {
            return best;
        }
        const LLVector3 edges[3] = { b - a, c - b, a - c };
        axis(edges[0] % edges[1]);
        for (const LLVector3& e : edges)
        {
            axis(LLVector3(0.f, -e.mV[VZ], e.mV[VY]));
            axis(LLVector3(e.mV[VZ], 0.f, -e.mV[VX]));
            axis(LLVector3(-e.mV[VY], e.mV[VX], 0.f));
        }
        return best;
    }

    // Distance from the origin to the object's own box, 0 inside it
    F32 box_distance(const LLVOVolume* volume, const LLVector3& origin)
    {
        const LLVector3 local = (origin - volume->getRenderPosition()) * ~volume->getRenderRotation();
        const LLVector3 scale = volume->getScale();
        LLVector3 out;
        for (U32 i = 0; i < 3; ++i)
        {
            out.mV[i] = llmax(fabsf(local.mV[i]) - 0.5f * scale.mV[i], 0.f);
        }
        return out.length();
    }

    F32 second_largest_side(const LLVOVolume* volume)
    {
        const LLVector3 s = volume->getScale();
        return llmax(llmin(s.mV[VX], s.mV[VY]), llmin(llmax(s.mV[VX], s.mV[VY]), s.mV[VZ]));
    }

    // Static objects and moving linksets with a box near the origin
    class Gather : public OctreeTraveler
    {
    public:
        Gather(std::vector<LLDrawable*>& out, const LLVector3& origin, F32 reach)
            : mOut(out), mMin(origin - LLVector3(reach, reach, reach)), mMax(origin + LLVector3(reach, reach, reach))
        {
        }

        void traverse(const OctreeNode* node) override
        {
            if (!node || node->getListenerCount() == 0)
            {
                return;
            }
            LLSpatialGroup* group = (LLSpatialGroup*)node->getListener(0);
            if (!group || group->isDead() || !reaches(group->getExtents()))
            {
                return;
            }
            OctreeTraveler::traverse(node);
        }

        void visit(const OctreeNode* branch) override
        {
            LLSpatialGroup* group = (LLSpatialGroup*)branch->getListener(0);
            for (LLSpatialGroup::element_iter i = group->getDataBegin(); i != group->getDataEnd(); ++i)
            {
                LLDrawable* drawable = (LLDrawable*)(*i)->getDrawable();
                if (drawable && !drawable->isDead() && reaches(drawable->getSpatialExtents()))
                {
                    mOut.push_back(drawable);
                }
            }
        }

        bool reaches(const LLVector4a* ext) const
        {
            return ext[0][0] <= mMax.mV[VX] && ext[1][0] >= mMin.mV[VX] && ext[0][1] <= mMax.mV[VY] &&
                   ext[1][1] >= mMin.mV[VY] && ext[0][2] <= mMax.mV[VZ] && ext[1][2] >= mMin.mV[VZ];
        }

    private:
        std::vector<LLDrawable*>& mOut;
        LLVector3 mMin;
        LLVector3 mMax;
    };

    // Lowers free to the nearest triangle of volume. facing: null, or the way a projector looks: triangles wholly
    // behind its face can't be in its beam (the ceiling a downlight sits in).
    void limit_by_triangles(LLVOVolume* object, const LLVector3& origin, const LLVector3* facing, F32& free, U32& budget)
    {
        const LLVolume* volume = object->getVolume();
        const S32 face_count = volume ? volume->getNumVolumeFaces() : 0;
        // the way from the volume's space to the light's: a corner and three sides
        const LLVector3 zero = object->volumePositionToAgent(LLVector3::zero);
        const LLVector3 side_x = object->volumePositionToAgent(LLVector3::x_axis) - zero;
        const LLVector3 side_y = object->volumePositionToAgent(LLVector3::y_axis) - zero;
        const LLVector3 side_z = object->volumePositionToAgent(LLVector3::z_axis) - zero;
        const LLVector3 base = zero - origin;
        auto place = [&](const LLVector4a& p) { return base + side_x * p[0] + side_y * p[1] + side_z * p[2]; };

        bool any = false;
        for (S32 f = 0; f < face_count && free > 0.f; ++f)
        {
            const LLVolumeFace& face = volume->getVolumeFace(f);
            if (face.mNumVertices <= 0 || face.mNumIndices < 3 || !face.mPositions || !face.mIndices)
            {
                continue;
            }
            any = true;
            const LLTextureEntry* te = object->getTE((U8)f);
            if (te && te->getColor().mV[VALPHA] < MIN_ALPHA)
            {
                continue;
            }
            if (face.mExtents)
            {
                LLVector3 lo(F32_MAX, F32_MAX, F32_MAX);
                LLVector3 hi(-F32_MAX, -F32_MAX, -F32_MAX);
                for (U32 c = 0; c < 8; ++c)
                {
                    LLVector4a corner;
                    corner.set(face.mExtents[c & 1][0], face.mExtents[(c >> 1) & 1][1], face.mExtents[(c >> 2) & 1][2]);
                    update_min_max(lo, hi, place(corner));
                }
                if (llmax(lo.mV[VX], -hi.mV[VX], lo.mV[VY], -hi.mV[VY]) >= free || llmax(lo.mV[VZ], -hi.mV[VZ]) >= free)
                {
                    continue;
                }
            }
            const U32 triangles = (U32)face.mNumIndices / 3;
            if (triangles > budget)
            {
                free = 0.f;
                return;
            }
            budget -= triangles;
            for (U32 t = 0; t < triangles; ++t)
            {
                const U16* idx = face.mIndices + t * 3;
                const LLVector3 a = place(face.mPositions[idx[0]]);
                const LLVector3 b = place(face.mPositions[idx[1]]);
                const LLVector3 c = place(face.mPositions[idx[2]]);
                if (facing && llmax(a * *facing, b * *facing, c * *facing) < 0.01f)
                {
                    continue;
                }
                free = llmin(free, cube_to_triangle(a, b, c, free));
            }
        }
        if (!any)
        {
            // a mesh still loading: it may be anywhere in its box
            free = llmin(free, box_distance(object, origin) / F_SQRT3);
        }
    }

    size_t signature(const std::vector<std::pair<LLVOVolume*, bool>>& objects, const LLVector3& origin, F32 limit)
    {
        size_t hash = 0;
        auto add = [&hash](F32 v) { boost::hash_combine(hash, v); };
        for (U32 i = 0; i < 3; ++i)
        {
            add(origin.mV[i]);
        }
        add(limit);
        for (const auto& [object, part] : objects)
        {
            const LLVector3 pos = object->getRenderPosition();
            const LLQuaternion rot = object->getRenderRotation();
            const LLVector3 scale = object->getScale();
            boost::hash_combine(hash, (const void*)object);
            boost::hash_combine(hash, (const void*)object->getVolume());
            boost::hash_combine(hash, object->getVolume() ? object->getVolume()->getNumVolumeFaces() : 0);
            boost::hash_combine(hash, part);
            for (U32 i = 0; i < 3; ++i)
            {
                add(pos.mV[i]);
                add(scale.mV[i]);
            }
            for (U32 i = 0; i < 4; ++i)
            {
                add(rot.mQ[i]);
            }
        }
        return hash;
    }

    void look(Entry& entry, const LLDrawable* light, const LLVector3& origin, const LLVector3* facing, F32 limit)
    {
        LLVOVolume* lamp = light->getVOVolume();
        LLViewerRegion* region = lamp ? lamp->getRegion() : nullptr;
        LLSpatialPartition* partition = region ? region->getSpatialPartition(LLViewerRegion::PARTITION_VOLUME) : nullptr;
        LLViewerObject* root = lamp ? lamp->getRootEdit() : nullptr;
        if (!partition || !partition->mOctree || !root)
        {
            entry.mClear = 0.f;
            entry.mSignature = 0;
            return;
        }

        F32 free = limit + MARGIN;
        const F32 reach = free * F_SQRT3; // to the cube's corners
        std::vector<std::pair<LLVOVolume*, bool>> objects; // near the light, and whether each is part of the lamp
        bool fitting = false;

        auto consider = [&](LLViewerObject* object, bool linked)
        {
            if (!object || object->isDead() || object->isAvatar() || object->getPCode() != LL_PCODE_VOLUME)
            {
                return;
            }
            LLVOVolume* volume = (LLVOVolume*)object;
            if (volume->isRiggedMesh())
            {
                return;
            }
            const F32 distance = box_distance(volume, origin);
            if (distance > reach)
            {
                return;
            }
            const bool inside = object == lamp || distance <= 0.f;
            const F32 widest = linked ? (inside ? HOUSING_WIDTH : PART_WIDTH) : (inside ? UNLINKED_HOUSING_WIDTH : 0.f);
            const bool part = second_largest_side(volume) <= widest;
            fitting = fitting || part;
            objects.emplace_back(volume, part);
        };

        // the light's own linkset, which may be a moving object's
        consider(root, true);
        for (const auto& child : root->getChildren())
        {
            consider(child.get(), true);
        }

        std::vector<LLDrawable*> near_by;
        Gather gather(near_by, origin, free);
        gather.traverse(partition->mOctree);
        for (LLDrawable* drawable : near_by)
        {
            if (drawable->isSpatialBridge())
            {
                // something that moves: by its box, unless it is worn or the lamp itself
                const LLDrawable* moving = ((LLSpatialBridge*)drawable)->mDrawable;
                const LLViewerObject* object = moving ? moving->getVObj() : nullptr;
                if (object && !object->isDead() && !object->isAttachment() && !object->isAvatar() &&
                    object->getRootEdit() != root && !object->isAnimatedObject())
                {
                    const LLVector4a* ext = drawable->getSpatialExtents();
                    F32 gap = 0.f;
                    for (U32 i = 0; i < 3; ++i)
                    {
                        gap = llmax(gap, ext[0][i] - origin.mV[i], origin.mV[i] - ext[1][i]);
                    }
                    free = llmin(free, gap);
                }
                continue;
            }
            LLViewerObject* object = drawable->getVObj().get();
            if (object && object->getRootEdit() != root)
            {
                consider(object, false);
            }
        }

        // the ground, on a small grid
        for (S32 y = -2; y <= 2; ++y)
        {
            for (S32 x = -2; x <= 2; ++x)
            {
                const F32 step = limit * 0.5f;
                const LLVector3 at = origin + LLVector3(x * step, y * step, 0.f);
                const F32 above = origin.mV[VZ] - LLWorld::getInstance()->resolveLandHeightAgent(at);
                if (above > -limit) // not under the land, in a cellar
                {
                    free = llmin(free, llmax(step * (F32)llmax(abs(x), abs(y)), above));
                }
            }
        }

        size_t hash = signature(objects, origin, free);
        if (hash == entry.mSignature)
        {
            return; // nothing near it changed
        }
        entry.mSignature = hash;
        entry.mClear = 0.f;
        if (!fitting)
        {
            return;
        }
        U32 budget = MAX_TRIANGLES;
        for (const auto& [object, part] : objects)
        {
            if (free <= MARGIN)
            {
                return;
            }
            if (!part)
            {
                limit_by_triangles(object, origin, facing, free, budget);
            }
        }
        entry.mClear = llmax(floorf((free - MARGIN) / STEP + 0.01f) * STEP, 0.f);
    }

    F32 clear_around(const LLDrawable* light, const LLVector3& origin, const LLVector3* facing)
    {
        static LLCachedControl<F32> distance(gSavedSettings, "FSRenderLightFittingDistance", 0.6f);
        const F32 limit = llclamp((F32)distance, 0.f, 1.5f);
        if (limit <= 0.f || !light || light->isDead() || !light->getVObj() || !light->getVOVolume())
        {
            return 0.f;
        }

        const F32 now = gFrameTimeSeconds;
        Entry& entry = sEntries[light->getVObj()->getID()];
        entry.mUsed = now;
        // a reflection probe's pass takes what the main view's maps were drawn with
        if (!gCubeSnapshot && (now - entry.mChecked >= CHECK_SECONDS || now < entry.mChecked))
        {
            entry.mChecked = now;
            look(entry, light, origin, facing, limit);
            for (auto it = sEntries.begin(); it != sEntries.end();)
            {
                it = now - it->second.mUsed > FORGET_SECONDS ? sEntries.erase(it) : std::next(it);
            }
        }
        return llmin(entry.mClear, limit);
    }
}

F32 FSLampFitting::clearCube(const LLDrawable* light, const LLVector3& origin)
{
    return clear_around(light, origin, nullptr);
}

F32 FSLampFitting::clearDepth(const LLDrawable* light, const LLVector3& face, const LLVector3& axis, F32 width, F32 height, F32 fovy)
{
    const F32 clear = clear_around(light, face, &axis);
    if (clear <= 0.f || height <= 0.f)
    {
        return 0.f;
    }
    // The depth d at which the corner of the beam leaves the ball inside the cube: d^2 + (h + t d)^2 = clear^2,
    // h half the face's diagonal, t how much of it the beam gains per metre
    const F32 aspect = width / height;
    const F32 h = 0.5f * sqrtf(width * width + height * height);
    const F32 t = tanf(llclamp(fovy, 0.f, 3.f) * 0.5f) * sqrtf(1.f + aspect * aspect);
    const F32 a = 1.f + t * t;
    const F32 b = h * t;
    const F32 c = h * h - clear * clear;
    return c < 0.f ? (sqrtf(b * b - a * c) - b) / a : 0.f;
}
