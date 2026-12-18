// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#ifndef CX_DIV64_H
#define CX_DIV64_H

#include "../common/cx_types.h"
#include "../common/cx_endian.h"
#include "cx_gekko.h"

int cx_div64_match(const u8 *code, u32 room);
int cx_div64_run(CxGekko *c, int kind);
const u32 *cx_div64_words(int kind, u32 *count);

#endif
