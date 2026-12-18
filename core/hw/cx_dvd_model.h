// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#ifndef CX_DVD_MODEL_H
#define CX_DVD_MODEL_H

#include "../common/cx_types.h"

extern int g_cxDiscSpeed;

void cx_dvd_model_reset(void);
u64 cx_dvd_model_read(u64 now, u64 hz, u64 off, u32 len, int wii, u64 wiiData);

struct CxDvdModelStat
{
    u64 seeks, discBlocks, bufferBytes;
    double seekSecs, discSecs, bufferSecs;
};
extern CxDvdModelStat g_cxDvdModelStat;

#endif
