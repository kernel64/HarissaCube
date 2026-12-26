// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#ifndef CX_AXFX_H
#define CX_AXFX_H

#include "../common/cx_types.h"
#include "cx_gekko.h"

int cx_axfx_reverb_match(const u8 *code, u32 room);
int cx_axfx_reverb_run(CxGekko *c, const u8 *code);
const u32 *cx_axfx_reverb_words(u32 *count);

#endif
