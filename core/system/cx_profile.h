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
    u32 leave;
};

enum { CX_SLOWCPU_MOVIE = 1000 };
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
    int codeCheck;
    const u32 *patches;
    int dspBeside;
    int decMerge;
    u32 copyRam;
    int vtxParse;
    int wiiWide;
    u32 texFullFmt;
    const u32 *codeSites;
    int dlCheck;
    u32 gpuLate;
    const u32 *drawFn;
    int keepPipe;
    int drawStep;
    const u32 *drawSpan;
    const u32 *drawHold;
    const u32 *const *drawFill;
    const u32 *const *drawPrep;
};

extern const u32 *g_cxPatches;
extern int g_cxPatchesOff;
extern int g_cxPatchSeen;

enum
{
    CX_DOLPHIN_FPRF = 1,
    CX_DOLPHIN_BBOX = 2,
    CX_DOLPHIN_XFB_RAM = 4,
    CX_DOLPHIN_EFB_RAM = 8,
    CX_DOLPHIN_MMU = 16,
    CX_DOLPHIN_DSP_LLE = 32,
    CX_DOLPHIN_SINGLE_CORE = 64,
    CX_DOLPHIN_FP_EXACT = 128
};
u32 cx_dolphin_db(const char *gameId, u32 rev, const u32 **lists, u32 maxLists, u32 *count);
extern int g_cxDolphinDbOff;
extern u32 g_cxDolphinFlags;
extern const u32 *g_cxDbPatches[4];
extern u32 g_cxDbPatchCount;

const CxGameProfile *cx_game_profile(const char *gameId);
const char *cx_game_letters(const char *gameId);
void cx_game_profile_lines(const char *gameId, char *out, u32 size);

#endif
