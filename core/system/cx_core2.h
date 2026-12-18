// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#ifndef CX_CORE2_H
#define CX_CORE2_H

#include "../common/cx_types.h"

struct CxSystem;
struct CxGekko;
struct CxJit;

enum { CX_CORE2_MAXJOB = 4, CX_CORE2_MAXUNSAFE = 32 };

#define CX_CORE2_MAXSYNC 16
#define CX_CORE2_MAXRANGE 4
struct CxCore2Config
{
    u32 jobPc[CX_CORE2_MAXJOB];
    u32 jobLr[CX_CORE2_MAXJOB];
    u32 jobCount;
    u32 waitPc;
    u32 unsafePc[CX_CORE2_MAXUNSAFE];
    u32 unsafeCount;
    u32 rescheduleAddr;
    u32 syncPc[CX_CORE2_MAXSYNC];
    u32 syncCount;
    u32 syncLo[CX_CORE2_MAXRANGE], syncHi[CX_CORE2_MAXRANGE];
    u32 rangeCount;
    u32 ownLo, ownHi;
};

extern int g_cxCore2On;

struct CxCore2Platform
{
    void (*yield)(void *user);
    void (*idle)(void *user);
    void (*wake)(void *user);
    void *user;
    void *execMem;
    u32 execSize;
    void (*flushIcache)(void *addr, u32 len);
    u32 pollCycles;
    int noFastMemB;
    u32 testB;
};
int cx_core2_begin(struct CxSystem *s, const CxCore2Config *cfg, const CxCore2Platform *plat);
void cx_core2_end(void);
void cx_core2_worker(void);
int cx_core2_config_for(const char *gameId, CxCore2Config *cfg);
int cx_core2_code_ok(struct CxSystem *s);

int cx_core2_pc(struct CxGekko *c);
int cx_core2_hook_kind(struct CxJit *j, u32 pc);
int cx_core2_hook(struct CxGekko *c, u32 pc);
u64 cx_core2_stop_at(struct CxGekko *c, u64 end);
void cx_core2_ee(struct CxGekko *c, u32 oldMsr);
int cx_core2_irq_ok(struct CxGekko *c);
int cx_core2_exception(struct CxGekko *c, u32 vector, u32 srr0);
void cx_core2_service(struct CxGekko *c);

struct CxCore2Stats
{
    u64 jobs, waits, waitSpins, syncWaits, syncOff, ioWrites, ioReads, calls, lockSpinsA, lockSpinsB, irqHeld, aheadSpins, errors;
};
extern CxCore2Stats g_cxCore2Stats;

#endif
