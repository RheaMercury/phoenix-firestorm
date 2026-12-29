/**
 * @file fsopenseafront.h
 * @brief Weather: open sea front (FSWeatherOpenSeaFront), a fog bank over open sea where a sim has no neighbour
 *
 * $LicenseInfo:firstyear=2026&license=viewerlgpl$
 * Phoenix Firestorm Viewer Source Code
 * Copyright (C) 2026, The Phoenix Firestorm Project, Inc.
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

#ifndef FS_OPENSEAFRONT_H
#define FS_OPENSEAFRONT_H

#include "fsweathermath.h"

#include "llrendertarget.h"
#include "llsingleton.h"

class LLGLSLShader;

// A sim with no neighbour ends in flat, empty sea up to the horizon. This lays a bank of fog over that sea, clear
// of every sim, and lets it grow into a dark front in heavy rain. It keeps a map of the distance to the nearest
// sim around the camera, from the connected regions and the world map's list of sims.
class FSOpenSeaFront : public LLSingleton<FSOpenSeaFront>
{
    LLSINGLETON_EMPTY_CTOR(FSOpenSeaFront);

public:
    // Once a frame, after FSWeather::update; the sims are looked up once a second
    void update(F32 dt);

    // The bank over the opaque scene, into the bound HDR screen, right after the sky haze and before the rain's
    // (LLPipeline::renderGeomPostDeferred), so rain falls in front of it. Main view only. Leaves the colour mask at
    // (true, alpha_writes_after) and the blend type at alpha, as the sky haze leaves them.
    void render(bool alpha_writes_after);
    // The textures and the render target (context loss, LLPipeline::releaseGLBuffers); made again when next drawn
    static void release();

private:
    void ensureTextures();
    void clear();
    void lookUpSims(const LLVector3d& camera, bool arrived);

    std::vector<fsweather::SimRect> mSims;
    std::vector<F32> mTarget;     // metres to the nearest sim
    std::vector<F32> mShown;      // eased toward mTarget; empty: nothing to show
    F64 mCornerX = 0.0, mCornerY = 0.0; // the map's south-west corner, global metres
    bool mDirty = false;          // mShown changed since it was last uploaded
    U32 mTexture = 0;             // mShown on the GPU
    U32 mNoiseTexture = 0;        // fsweather::seaFrontNoise
    U32 mVolumeTexture = 0;       // fsweather::seaFrontVolume
    LLRenderTarget mHalf;         // RGBA16F, half size: the march through the fog; none while the bank is off
    bool mAnswered = false;       // the world map knows the agent's sim: the sign that the grid answers, though its neighbours may come later
    F32 mSinceLookUp = 0.f;
    F32 mSinceRequest = 0.f;
    LLVector3d mLastCamera;
    fsweather::FrontArrival mArrival;
    F32 mStorm = 0.f;
    LLVector2 mDrift;             // how far the wind has carried the bank's noise, metres
};

#endif // FS_OPENSEAFRONT_H
