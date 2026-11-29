// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#ifndef CX_PADSCRIPT_H
#define CX_PADSCRIPT_H

#include "../common/cx_types.h"

struct CxPadState;

enum { CX_PADSCRIPT_MAX = 256 };

struct CxPadEvent
{
    u32 frame;
    u16 buttons;
    u8 stickX, stickY, cX, cY;
};

struct CxPadScript
{
    u32 count;
    CxPadEvent ev[CX_PADSCRIPT_MAX];
};

int cx_padscript_parse(CxPadScript *s, const char *text, char *err, u32 errSize);
void cx_padscript_apply(const CxPadScript *s, u64 frame, struct CxPadState *pad);

#endif
