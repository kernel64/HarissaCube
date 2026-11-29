// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#ifndef CX_FENV_H
#define CX_FENV_H

#include "cx_types.h"

enum { CX_RM_NEAREST = 0, CX_RM_ZERO = 1, CX_RM_UP = 2, CX_RM_DOWN = 3 };

#define CX_FE_INEXACT   0x01u
#define CX_FE_UNDERFLOW 0x02u
#define CX_FE_OVERFLOW  0x04u
#define CX_FE_DIVZERO   0x08u
#define CX_FE_INVALID   0x10u

void cx_fenv_init(void);
void cx_fenv_set_round(int mipsRm);
void cx_fenv_set_ni(int on);
#if defined(_XBOX)
int cx_fenv_get_round(void);
#endif
extern int g_cxHostNi;
void cx_fenv_clear(void);
void cx_fenv_begin(int mipsRm);
u32 cx_fenv_flags(void);
int cx_fenv_reliable(void);
void cx_fenv_disable_host_flags(void);

#endif
