// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#ifndef CX_COMPAT_INTRIN_H
#define CX_COMPAT_INTRIN_H

#include <stdlib.h>
#include <ppcintrinsics.h>

static __forceinline unsigned char _BitScanReverse(unsigned long *index, unsigned long v)
{
    if (!v) return 0;
    *index = 31 - _CountLeadingZeros(v);
    return 1;
}

static __forceinline unsigned char _BitScanForward(unsigned long *index, unsigned long v)
{
    if (!v) return 0;
    *index = 31 - _CountLeadingZeros(v & (0 - v));
    return 1;
}

#endif
