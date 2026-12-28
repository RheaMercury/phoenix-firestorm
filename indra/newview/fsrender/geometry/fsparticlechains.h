/**
 * @file fsparticlechains.h
 * @brief Particle leashes and chains drawn as solid links or a twisted rope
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

#ifndef FS_PARTICLECHAINS_H
#define FS_PARTICLECHAINS_H

#include "fschainmath.h"
#include "fsparticlelooks.h"
#include "fsrender/core/fsgpu.h"
#include "llglslshader.h"
#include "llpointer.h"
#include "llviewerpartsource.h"
#include "llquaternion.h"
#include "llsingleton.h"
#include "v3math.h"
#include "v4math.h"

#include <map>
#include <optional>
#include <vector>

class LLCamera;

// A scripted particle stream with a target, whose texture is on the list (FSParticleLooks), is drawn as solid geometry
// along the way its particles fly (fschain::tracePath). The particles go on: they are simulated and can be clicked, but
// their rectangles are not drawn (LLViewerPartSource::mFSReplaced, LLVOPartGroup::updateGeometry). Links and pieces of
// rope are instances in one buffer, sorted by look, level of detail and chain, so many chains take few draws
// (fsChainV.glsl, fsChainF.glsl). The programs are built when the first chain comes up; without them nothing is replaced.
class FSParticleChains : public LLSingleton<FSParticleChains>
{
    LLSINGLETON_EMPTY_CTOR(FSParticleChains);

public:
    // Which streams are replaced: at the end of LLViewerPartSim::updateSimulation, before particle geometry is rebuilt
    void decide();
    // This frame's ends, curves and instances: once a frame, after the objects have moved and before the shadow maps
    void update();
    // Into the bound G-buffer, at the end of LLPipeline::renderGeomDeferred
    void renderGBuffer(LLCamera& camera);
    // Into the bound shadow map, with the light's matrices in gGLModelView and on the projection stack
    void renderShadow(LLCamera& shadow_cam);
    // Whether that would draw anything: a kept map with a chain in it is not of static casters alone
    bool casts(LLCamera& shadow_cam) const;
    // For FSShadowCasterCulling: fn(min, max) for every chain, agent space
    template <typename F> void forEachBounds(F&& fn) const
    {
        for (const Shown& shown : mShown)
        {
            fn(shown.min, shown.max);
        }
    }
    // The chains that moved this frame, for fsmotionobjects.cpp: whether there are any of this look, and their draws. The
    // caller has bound the program and set its uniforms.
    bool moved(FSParticleLook look) const;
    void drawMoved(FSParticleLook look) { draw(look, nullptr, WORN | PLACED | MOVED); }
    // Read on the disk thread the first time it is asked for. `now`: a choice adds to the list, so it has to be there.
    FSParticleLooks& looks(bool now = false);
    // The texture of the stream an object sends to a target, for the menus. Null: it has no such stream
    LLUUID streamTexture(const LLUUID& object_id) const;
    // The source of the nearest chain drawn on the line from start to end, null if none: its particles cannot be clicked
    const LLViewerPartSource* pick(const LLVector4a& start, const LLVector4a& end) const;
    void unloadPrograms();
    // The GL objects, and a line in the log
    void release();

private:
    struct Chain
    {
        FSParticleLook look = FSParticleLook::NORMAL;
        F32 width = 0.f;                        // metres
        fschain::Stream stream;                 // what `path` was traced with
        bool traced = false;                    // the path is good
        std::vector<LLVector3> path;            // agent space
        F32 length = 0.f;
        F32 distance = 0.f;                     // from the camera to the nearest point
        U32 switches = 0;                       // times it was replaced or let go
        bool seen = false;                      // still a candidate this frame

        // Of the last update()
        U32 frame = 0;                          // FSFrameData's, 0 for never
        FSParticleLook placed_look = FSParticleLook::NORMAL;
        F32 placed_width = 0.f;
        fschain::Stream placed_stream;
        LLVector3 reference;                    // see fschain::carryFrames
        std::vector<fschain::Point> points;     // the links' centres, or the ends of the pieces of rope
        std::vector<LLQuaternion> rot;
        std::vector<fschain::Point> prev_points; // the frame before, empty when that is of no use
        std::vector<LLQuaternion> prev_rot;
        LLVector3 box[2];                       // min and max, as the kept shadow maps may have it
        bool boxed = false;
    };
    typedef std::map<LLPointer<LLViewerPartSourceScript>, Chain> chains_t;

    // Vertex attributes 2 to 10 of fsChainV.glsl. A link uses only its own point, a piece of rope both.
    struct Instance
    {
        LLVector4 pos;                          // w: the width
        LLQuaternion rot;
        LLVector4 next_pos;                     // w: metres from the source at the start
        LLQuaternion next_rot;
        LLVector4 prev_pos;
        LLQuaternion prev_rot;
        LLVector4 prev_next_pos;
        LLQuaternion prev_next_rot;
        LLVector4 color;                        // linear; w: a link's random number, or metres from the source at the end
    };
    static_assert(sizeof(Instance) == 9 * 4 * sizeof(F32));

    struct Shown                                // a chain in the instance buffer
    {
        LLVector4a min;
        LLVector4a max;
        bool worn;                              // from an attachment
        bool held;                              // its target is an avatar or worn
        bool moved;
    };
    enum Which : U32 { WORN = 1, PLACED = 2, MOVED = 4 }; // worn chains, the others; of those only what moved
    struct Run                                  // its instances of one level of detail
    {
        FSParticleLook look;
        U32 detail;
        U32 shown;                              // index into mShown
        U32 first;
        U32 count;
    };
    // Every run of the look that is in the camera's view (null: all of them)
    void draw(FSParticleLook look, LLCamera* camera, U32 which);
    static bool visible(const Shown& shown, LLCamera* camera, U32 which);
    static U32 shadowCasters();
    void noteGone(Chain& chain);
    void place(LLViewerPartSourceScript& source, Chain& chain);
    bool buildPrograms();

    // Traces the stream again when anything it depends on has changed
    static void trace(LLViewerPartSourceScript& source, Chain& chain);
    void letGo(LLViewerPartSourceScript& source, Chain& chain);
    // What the stream's texture shows it is made of, linear; steel or hemp until that is known
    LLColor3 material(LLViewerPartSourceScript& source, FSParticleLook look);

    chains_t mChains;                           // every stream that could be one, shown or too small
    std::map<LLUUID, std::optional<LLColor3>> mTextureColors; // fschain::midColor; empty: the picture has none
    FSParticleLooks mLooks;
    bool mLooksLoaded = false;
    bool mLooksAsked = false;
    bool mWasOn = false;
    bool mWanted = false;                       // a stream could be a chain: the programs are needed
    bool mProgramsTried = false;
    bool mProgramsReady = false;
    LLGLSLShader mPrograms[2][2];               // links, rope; in the scene, in shadow maps
    std::vector<Shown> mShown;
    std::vector<Run> mRuns;
    std::vector<Instance> mInstances;
    std::vector<Instance> mUploaded;            // what mInstanceBuffer holds
    FSGPUBuffer mInstanceBuffer;
    FSGPUBuffer mMeshVertices;
    FSGPUBuffer mMeshIndices;
    U32 mMeshFirst[3][3] {};                    // index ranges of the shapes by look and detail
    U32 mMeshCount[3][3] {};
    U32 mVAO = 0;
    U32 mReplaced = 0;                          // for the log: streams replaced, and the most switches of one
    U32 mMostSwitches = 0;
};

#endif // FS_PARTICLECHAINS_H
