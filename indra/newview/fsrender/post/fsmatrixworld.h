// SPDX-License-Identifier: LGPL-2.1-only
#pragma once

class LLVOAvatar;
class LLUUID;

namespace FSMatrixWorld
{
    void loadShader(S32 level);
    bool enabled();
    void beginTeleport(U64 destination);
    void endTeleport();
    bool holdScreen();
    bool drawTunnel(S32 width, S32 height, F32 alpha);
    void release();
    void remember(LLVOAvatar& avatar);
    void depart(LLVOAvatar& avatar);
    void radarLeave(const LLUUID& id);
    bool prepareAvatars();
    void drawAvatars();
}
