// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#ifndef CX_DIAG_H
#define CX_DIAG_H

#include "../common/cx_types.h"

struct CxSystem;

void cx_diag_halt(struct CxSystem *s, const char *why);

#endif
