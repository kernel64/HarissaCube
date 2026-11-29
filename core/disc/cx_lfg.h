// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#ifndef CX_LFG_H
#define CX_LFG_H

#include "../common/cx_types.h"

struct CxLfg
{
    enum { K = 521, J = 32, SEED_WORDS = 17 };
    u32 buf[K];
    u32 pos;

    void SetSeed(const u8 *seed);
    void Skip(u32 bytes);
    void Get(u8 *out, u32 bytes);
    void Forward();
};

#endif
