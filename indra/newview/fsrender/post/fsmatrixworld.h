// SPDX-License-Identifier: LGPL-2.1-only
// Copyright (C) 2026, Trish
#pragma once

class LLVOAvatar;
class LLUUID;

namespace FSMatrixWorld
{
    void loadShader(S32 level);
    bool enabled();
    void beginTeleport(U64 destination);
    void endTeleport();
    bool worldLive(); // the old region goes on as usual until it confirms the teleport
    bool holdScreen();
    bool drawTunnel(S32 width, S32 height, F32 alpha);
    void drawStatus(S32 width, S32 height, const std::string& status, F32 percent, F32 alpha);
    void release();
    void remember(LLVOAvatar& avatar);
    void depart(LLVOAvatar& avatar);
    void radarLeave(const LLUUID& id);
    bool prepareAvatars();
    void drawAvatars();
}
