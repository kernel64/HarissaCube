// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#ifndef CX_RECOMP_H
#define CX_RECOMP_H

#include "../common/cx_types.h"

struct CxJit;

extern int g_cxRecomp;
extern int g_cxRcCheck;
extern int g_cxRcTrace;
extern int g_cxRcTime;
void cx_rc_time_report(void);

const void *cx_rc_match(CxJit *j, const u8 *ram, u32 phys, u32 pc);
void cx_rc_stats(u64 *runs, u64 *slow, u64 *checks, u64 *bad);
struct CxGekko;
int cx_rc_interp_call(CxGekko *c);
void cx_rc_slow_report(void);
int cx_rc_game_roots(const char *gameId);

#endif
