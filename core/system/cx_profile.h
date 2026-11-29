// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#ifndef CX_PROFILE_H
#define CX_PROFILE_H

#include "../common/cx_types.h"

struct CxWaitLoop
{
    u32 pc;
    u32 words[4];
    u32 flag;
    u32 bytes;
    u32 idle;
    u32 spinMax, spinStep;
};

struct CxGameProfile
{
    const char *id;
    int fprf;
    int noFastmem;
    int yieldIdle;
    int bbox;
    int vbRing;
    const CxWaitLoop *wait;
    int wiiExt;
    int searchNone;
    int drawSkip;
    int polyIC;
    int ramXfb;
    int vmFastmem;
    const u32 *fps30;
    int wiiMplus;
    int peSync;
    int slowCpu;
    int gpuLatency;
    int gpuSnap;
    int texFullKb;
};

const CxGameProfile *cx_game_profile(const char *gameId);

#endif
