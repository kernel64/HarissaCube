// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#ifndef CX_JIT_BENCH_H
#define CX_JIT_BENCH_H

#include "../common/cx_types.h"

struct CxSystem;

int cx_jit_bench(struct CxSystem *s, u64 (*clock)(void), double cyclesPerTick, u64 guestCycles, const char *only);

#endif
