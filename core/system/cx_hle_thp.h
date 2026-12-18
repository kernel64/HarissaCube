// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#ifndef CX_HLE_THP_H
#define CX_HLE_THP_H

#include "../common/cx_types.h"

struct CxSystem;
struct CxGekko;

int cx_thp_match(const u8 *code, u32 n);

int cx_thp_decode(struct CxSystem *s, u32 file, u32 tileY, u32 tileU, u32 tileV);

int cx_thp_call(struct CxSystem *s);
int cx_thp_old_match(const u8 *code, u32 n);
int cx_thp_old_call(struct CxSystem *s);
extern u32 g_cxThpOldPc;

extern int g_cxThpCheck;
struct CxThpStats
{
    u64 calls, decoded, fallbacks;
    u64 blocked, late;
    u64 syncs, decodeTicks, decodedPixels;
    u64 checked, pixels, exact, off1, worst;
};
extern CxThpStats g_cxThpStats;
void cx_thp_check_return(struct CxSystem *s);
extern u32 g_cxThpCheckRet;

extern u32 g_cxThpPc;
extern struct CxSystem *g_cxThpSys;
extern int g_cxThpOn;
void cx_thp_find(struct CxSystem *s);
extern int g_cxThpStaged;
extern int g_cxThpSplitNoSync;
void cx_thp_commit(u32 slot);
void cx_thp_worker_begin(void (*kick)(void *user), void (*yield)(void *user), void *user, u32 workers);
void cx_thp_worker_end(void);
int cx_thp_worker_run(u32 worker);
extern volatile u32 g_cxThpPending;
void cx_thp_need(const u8 *tex, u32 bytes);
void cx_thp_flush(void);

#endif
