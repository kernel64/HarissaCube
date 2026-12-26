// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#ifndef CX_REGION_H
#define CX_REGION_H

#include "../common/cx_types.h"

struct CxRegionSig
{
    const char *disc;
    u32 ref;
    u32 addr;
    u32 site;
    u32 n;
    u32 pivot;
    u32 kind;
    u32 hi, lo;
    u32 add;
    u32 loose[2];
    const u32 *words;
};
extern const CxRegionSig g_cxRegionSigs[];
extern const u32 g_cxRegionSigCount;

u32 cx_region_find(const u8 *ram, u32 size, const char *gameId);

u32 cx_region_addr(u32 ref);

u32 cx_region_by_value(const u8 *ram, u32 size, const char *gameId, u32 ref, u32 value);

struct CxSystem;
void cx_region_boot(CxSystem *s);

extern const u32 *g_cxCodeSites;
extern const u32 *g_cxFps30;

#endif
