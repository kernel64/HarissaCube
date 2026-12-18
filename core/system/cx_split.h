// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#ifndef CX_SPLIT_H
#define CX_SPLIT_H

#include "../common/cx_types.h"

struct CxSystem;
struct CxGekko;
struct CxJit;

enum { CX_SPLIT_MAXABORT = 8, CX_SPLIT_MAXSYNC = 4, CX_SPLIT_MAXMEM = 16 };

struct CxSplitConfig
{
    u32 forkPc, endPc;
    u32 joinPc;
    u32 sendMsgPc;
    u32 wakePc;
    u32 abortPc[CX_SPLIT_MAXABORT];
    u32 abortCount;
    u32 syncPc[CX_SPLIT_MAXSYNC];
    u32 syncCount;
    u32 memPc[CX_SPLIT_MAXMEM];
    u32 memCount;
    u32 stepPtr, stepOff;
    u32 trampPc;
    u32 threadPtr;
};

extern int g_cxSplitOn;

struct CxSplitPlatform
{
    void (*yield)(void *user);
    void (*idle)(void *user);
    void (*wake)(void *user);
    void *user;
    void *execMem;
    u32 execSize;
    void (*flushIcache)(void *addr, u32 len);
    u64 (*clock)(void);
    u32 pumpCycles;
    u32 passes;
    int verify;
    u32 hleMaskB;
    int fastMem;
    int noStage;
    int syncSleep;
    int passStat;
    u32 logMerge;
    u32 streamKb;
    u32 freshEvery;
    int noLate;
    int noMem;
    int stepForks;
};

int cx_split_begin(struct CxSystem *s, const CxSplitConfig *cfg, const CxSplitPlatform *plat);
void cx_split_end(void);
void cx_split_worker(void);
void cx_split_worker_lost(void);
int cx_split_config_for(const char *gameId, CxSplitConfig *cfg);
int cx_split_code_ok(struct CxSystem *s);
void cx_split_pause(int on);
int cx_split_idle(void);

int cx_split_pc(struct CxGekko *c);
int cx_split_hook_kind(struct CxJit *j, u32 pc);
int cx_split_hook(struct CxGekko *c, u32 pc);
int cx_split_exception(struct CxGekko *c, u32 vector, u32 srr0);
void cx_split_bulk(struct CxSystem *s, u32 phys, u32 len);
u64 cx_split_stop_at(struct CxGekko *c, u64 end);

struct CxSplitStats
{
    u64 forks, joins, refusedGpu, refusedCpu, refusedBusy, aborts;
    u64 waitJoin, waitSync, forkTicks, joinTicks, bTicks, diffTicks, passTicks;
    u64 statLines, statHalfK, statOneK, statWords;
    u64 pumpTicks;
    u64 mergePart[4];
    u64 mergeTicks;
    u64 stagePages, stageLines, prepTicks;
    u64 updTicks, endTicks, lateTicks;
    u64 bCycles;
    u64 residPages, passPages, bPages, wholePages, lostPages;
    u64 diffBytes, merged, conflicts, predApplied, predWrong, predFull;
    u64 msgs, wakes, streamBytes, heldBytes, verifyPages;
    u64 stepRule;
    u64 memJoins, memAlone, memRelearns;
    u64 bulkPieces, bulkWords, bulkPreds;
};
extern CxSplitStats g_cxSplitStats;
void cx_split_log(void);

#endif
