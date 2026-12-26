// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#ifndef CX_JIT_H
#define CX_JIT_H

#include "../common/cx_types.h"

#if defined(_XBOX)
#define CX_JIT_ABI_XBOX 1
#define CX_JIT_CAN_RUN 1
#elif defined(__powerpc64__) && defined(__BIG_ENDIAN__) && (!defined(_CALL_ELF) || _CALL_ELF == 1)
#define CX_JIT_ABI_ELFV1 1
#define CX_JIT_CAN_RUN 1
#else
#define CX_JIT_CAN_RUN 0
#endif

#define CX_JIT_MAX_INSNS 64
#define CX_JIT_MAX_SEG 8
#define CX_JIT_CKSITES 32
#define CX_JIT_GATHER_MAX 4096
#define CX_JIT_HASH_SIZE 65536
#define CX_JIT_MAX_MEM (32u * 1024u * 1024u)
#define CX_JIT_DENSE_FMSTUB 1u
#define CX_JIT_DENSE_EXITSTUB 2u
#define CX_JIT_DENSE_STWU 8u
#define CX_JIT_DENSE_SPRMOVE 16u
#define CX_JIT_DENSE_LISCLR 32u
#define CX_JIT_DENSE_ICXOR 64u
#define CX_JIT_DENSE_CARRYIN 256u
#define CX_JIT_DENSE_GUARDREC 512u
#define CX_JIT_DENSE_MCRXR 1024u
#define CX_JIT_DENSE_DEFAULT (CX_JIT_DENSE_FMSTUB | CX_JIT_DENSE_EXITSTUB | CX_JIT_DENSE_STWU | CX_JIT_DENSE_SPRMOVE | \
                              CX_JIT_DENSE_LISCLR | CX_JIT_DENSE_ICXOR | CX_JIT_DENSE_CARRYIN | CX_JIT_DENSE_MCRXR)
#define CX_JIT_RET_SIZE 16384
#define CX_JIT_EDGE_SIZE (1u << 20)

struct CxJitRet
{
    u32 pc, gen;
    u64 host;
};

struct CxSystem;
struct CxJitBlock;

struct CxJitCodeDiag
{
    u64 calls[8], drops[8], bytes[8], ticks[8];
    u64 again[4], sameBy[8];
    u64 vmFlush[2], vmTicks;
    u64 pageWalk;
    int logLeft;
    u32 runSrc, runPage, runCalls, runDrops, runPc, runLr, runLen;
    u32 mask;
    u32 *tab;
};
int cx_jit_code_diag(struct CxJit *j, int logLines);
int cx_jit_revive_setup(struct CxJit *j);

struct CxJitStats
{
    u64 blocksRun  , blocksCompiled, interpSteps, invalidations, flushes;
    u64 nativeInsns, helperInsns;
    u64 helperCalls;
    u64 ioStores;
    u64 gatherBursts;
    u64 links, unlinks;
    u64 linkKind[4];
    u64 storeFwd;
    u64 followed;
    u64 polyAdds;
    u64 loopCopies, loopsClosed;
    u64 hleCalls;
    u64 retPoints;
    u64 traceFollows[3];
    u64 stepSkips;
    u64 codeStores, codeStoreInvals, ticksCodeStores;
    u64 ticksIoStores;
    u64 ioLoads;
#define CX_JIT_IOHIST 96
    u32 ioHistAddr[CX_JIT_IOHIST];
    u64 ioHistN[CX_JIT_IOHIST], ioHistTicks[CX_JIT_IOHIST];
    u64 guardFails;
    u64 revived, revivedMoved, reviveMiss, ticksRevive;
    u64 codeBytes;
    u64 ticksPass0, ticksPass1, ticksIcache, ticksAdd, compiles, ticksReset;
    u64 cpTicks[2][6];
    u64 coldBlocks, coldStubs, coldWords, coldWordsL1, coldWordsCur, coldWordsDesc, coldWordsLink;
    u64 fmFaults;
    u64 idleSkips, idleCycles;
    u64 pollSkips, pollCycles;
    u64 pollCharged, pollChargeCycles;
    u64 yieldIdleSeen;
    u64 leafJoins;
    u64 joinKnowLabels, joinKnowRetries;
    u64 flushLoops;
    u64 sqrtCalls;
    u64 div64Calls;
    u64 mutexCalls;
    u64 nativeLoopRefused;
    u64 nativeLoops, nativeLoopIters;
    u64 fifoSpecs;
    u64 drawPreps;
    u64 drawFills;
    u64 drawSkips;
    u64 drawSteps;
    u64 ndJudgeSkips;
    u64 ndJudgeCalls, ndJudgeNodes;
    u64 memcpyCalls, memcpyBytes, memcpyGuest, memcpyCode, memcpyVm;
    u64 spinHist[6];
    u64 waitLeaves;
    u64 waitSkips, waitCycles;
    u64 yieldSkips, yieldCycles;
    u64 exitIdle, exitEvent, exitOther;
    u64 idleNoSkip[3];
    u64 idleWake[16];
    u64 idleChained;
    u64 idleCallLoops;
    u64 idleCallSkips;
    u64 joins;
    u64 joinResumes;
    u64 deadWbExits;
    u64 fpCtxSteps;
    u64 chainFail[9];
    u64 diagExit[5];
    u64 chainFail2[9];
    u64 chainFailFp[2];
    u64 toChain[8];
    u64 linkPend[5];
    u64 icArmed;
    u64 ticksCompile, ticksRun, ticksHelper, ticksEvents, ticksInterp;
    u64 fmRedo;
};

extern u64 g_cxJitMovieRows;
extern int g_cxScDrain;
extern u32 g_cxTazCheck;
extern u32 g_cxVp6Check;

struct CxJit
{
    struct CxSystem *sys;
    u64 blockEnd;
    u64 tbDiv;
    int curInvalidated;
    u32 *fastPage;
    u32 *fastReal, *fastVirt;
    u32 virtGen;
    u32 fullGen;
    struct CxJitRet *retTab;
    int helperUsed;
    u64 stepUntil;
    int profBlocks;
    u64 profLast;
    u64 *profPrev;
    u64 profC;
    u32 profPc;
    u64 profInsn[CX_JIT_MAX_INSNS];
    struct CxJitBlock *cur;
    s8 entryHint[12];
    int entryHintSet;
    u32 *linkSite;
    u32 *polySite;
    u64 linkRun[4];
    u64 hleRuns;
    u64 retRun[2];
    u64 chainRun[2];
    u64 icMiss;
    u64 l1StubRuns, vmStubRuns;
    int diag;
    u32 *diagSlot;
    void *volatile profBlock;
    int profStamp;
    u64 fpScratch[2];
    s32 estTab[128];
    int estNative;
    u64 callerFpr[18];
    u64 frameCopy[54];
    u32 entrySp;
    int frameCheck;
    u32 frameBad, frameChecks;
    u64 fpConst[8];
    u64 fpStoreScale[64];
    u32 slowGpr[12];
    u64 slowFpr[18];
    u32 slowEa, slowHi, slowLo;
    int gatherFull;
    CX_ALIGN(8) u32 gatherLen;
    u32 gatherPad;
    u32 gatherLimit;
    u8 *gatherPtr;
    int gatherWin;
    int niFlush;
    int cardOn;
    int noHpStores;
    int r1h, r1hOn;
    int downCount;
    int fastMem;
    u32 *fmTab, fmCount, fmCap;
    u32 dense;
    u32 exitStubAt;
    u32 *fmLearn, fmLearnCap, fmLearnCount, fmLearnNew;
    int stdMap;
    u32 stdMapGen;
    u8 gatherBuf[CX_JIT_GATHER_MAX + 8];
    const void *slowDesc;
    struct CxJitSlowMap *slowMaps;
    u32 *slowMapHash;
    u32 slowMapCount, slowMapCap;

    u8 *mem;
    u32 memSize, memUsed;
    u32 coldBase, coldUsed;
    u32 hotWant;
    u32 fmRedo[32], fmRedoCount;
    u32 coldCapKb;
    int adaptSplit;
    void (*flushIcache)(void *addr, u32 len);

    u16 *codeMap;
    CxJitBlock *blocks;
    u32 blockCount, blockCap;
    CxJitBlock **pageHead;

    void (*enter)(struct CxJit *j, u32 *body);
    void (*g4qKernel)(float *rec, u32 count);
    u64 g4qDesc[3];
    void (*mhKernel)(float *rec, u32 count, u8 *ram);
    u64 mhDesc[3];
    void (*ggsKernel)(float *rec, u32 count);
    u64 ggsDesc[3];
    u32 *rtExit;
    u32 *rtExitR3;
    u32 *rtExitSlow;
    u32 *rtExitSlowR3;
    u32 *rtExitData;
    u32 *rtPolyReq;
    u32 *rtLinkReq;
    u32 *rtSlow;
    struct CxJitLink *links;
    u32 linkCount, linkCap;
    u32 *segHead;
    struct CxJitSegRef *segRefs;
    u32 segRefCount, segRefCap;
    u32 curIndex;

    CxJitStats stats;
    int noNative;
    int checkStores;
    u32 staleSeen;
    u32 ckSite[CX_JIT_CKSITES];
    u32 ckSiteN;
    u32 storePc;
    u32 ckLogged;
    int noChain;
    u32 leafMax;
    int noFollow;
    struct CxJitProf *prof;
    u32 tracePct, traceMin;
    int traceFollow;
    u32 coldTailPct;
    int fastMul;
    u32 padNops;
    int padFp;
    u32 gapWords;
    int followTaken;
    int linkProf;
    u32 dataPrefetch;
    u32 codePrefetch;
    int rcBelady;
    int flushReq;
    int storeFwd;
    int fifoKeep;
    int retStack;
    int hle;
    u32 hleMask;
    u32 stepSkipped;
    u32 spanNext;
    u32 drawnRow;
    u32 prepNext;
    u32 prepAt[5], drawAsk;
    u32 drawFnAt;
    u32 drawHold;
    u32 drawSkipCount;
    u64 spinLast, spinNext;
    u32 spinPc, spinIdle;
    u32 ndHead[8], ndCount[8], ndUses[8], ndNext;
    int pollSkip;
    u32 pollPc;
    int pollCharge;
    u32 pollTabPc[16], pollTabVal[16], pollTabVal2[16], pollTabN[16], pollTabSig[16];
    u64 pollTabLast[16];
    u32 pollTold, pollToldPc[4];
    int yieldAuto;
    int yieldGap;
    u32 yieldAutoN;
    u64 yieldAutoFrom, yieldLast, yieldLastCharge;
    int ioLog;
    u32 ioLogSeq;
    struct CxJitCodeDiag *codeDiag;
    u32 diagSrc;
    int fpEnNative;
    int dmalNative;
    int strNative;
    int resvNative;
    int brxNative;
    int qScale;
    int hleRet;
    int fifoSpec;
    int bclrCont;
    int leafJoins;
    int vmNoChain, vmKeepHp, vmIdleOld;
    struct CxJitBlock **vmChained;
    int vmClassOn;
    struct CxJitBlock *vmClass[64];
    u32 vmChainedCount, vmChainedOver;
    int vmInline;
    int vmMode;
    u32 *vmTab;
    s32 yieldBitsOff, yieldLockOff;
    u32 yieldQueues;
    u32 yieldThread[8];
    u64 yieldNext[8];
    int rfiNative;
    int lateEvents;
    int estMemory;
    int fpccAlways;
    int loopCopy;
    int cacheLoops;
    int revive;
    u8 *srcWords;
    u32 srcUsed, srcCap;
    u32 segFree;
    u32 linkFree, linkFreeCount;
    int dropNoRevive;
    int polyIC;
    int linkSuffix;
    int replay;
    u64 replayT1, replayT3, replayInsns, replayInsns3, replayEntries, replaySkipped, replayCal;
    int idleChain;
    int idleCalls;
    int exactRet;
    int staticRegs;
    u32 maxInsns;
    int shortStores;
    int fpCtx;
    int deadWb;
    int fifoKeepSlow;
    int rtSlowReload;
    int pureC;
    int hintSlow;
    int noStopAtBlock;
    int joins;
    int joinResume;
    int joinKnow;
    int fpscrNative;
    const u32 *bcHint;
    u32 bcHintCount;
    u64 *insnCount;
    u32 insnCountCap, insnCountNext;
    int fcmpC;
    int fwdSkip;
    int entryCheck;
    int tailExits;
    int followJumps;
    u32 fpscrAssumed, fpscrFlushes;
    int fpscrGuards;
    u32 lsqeAssumed, lsqeFlushes;
    int lsqeGuards;
    int hostCr0;
    s8 pin[12];
    u32 pinMask;
    s8 fpin[18];
    u32 fpinMask;
    u32 slowCr;
    int fcLru;
    int trace;
    void *dumpFile;
    u32 *helperHist;
    u32 *entryHist;
    u32 *edgeTab;
    u32 edgePrev;
    u32 *helperPcHist;
    u64 (*clock)(void);
    int eeHook;
    int secondary;
    int noIdle;
    CxJitBlock *hash[CX_JIT_HASH_SIZE];
    struct CxJitRet retArr[CX_JIT_RET_SIZE];
};

int cx_jit_prof_load(CxJit *j, const void *data, u32 n);

void cx_jit_dead_regs(int (*word)(void *ctx, u32 pc, u32 *op), void *ctx, u32 pc, u32 *gdead, u32 *f0dead, u32 *f1dead);
int cx_jit_init(struct CxSystem *sys, void *execMem, u32 size, void (*flushIcache)(void *addr, u32 len));
int cx_jit_init_secondary(struct CxSystem *sys, void *execMem, u32 size, void (*flushIcache)(void *addr, u32 len));
extern void (*g_cxJitLock)(CxJit *j, int on);
u32 cx_jit_fm_export(CxJit *j, u32 *out, u32 max);
void cx_jit_fm_import(CxJit *j, const u32 *pcs, u32 n);
void cx_jit_free(struct CxSystem *sys);
void cx_jit_reset(CxJit *j);
u32 cx_jit_verify(CxJit *j);
void cx_jit_set_pins(CxJit *j, u32 n);
void cx_jit_copy_config(CxJit *dst, const CxJit *src);
void cx_jit_ck_sites(CxJit *j, const u32 *pcs);
void cx_jit_set_pins_lr(CxJit *j, u32 n, int lr);
void cx_jit_set_fpins(CxJit *j, u32 n);
void cx_jit_run(struct CxSystem *sys, u64 cycles);
void cx_jit_run_one(struct CxSystem *sys);
const u32 *cx_jit_hle_concat_words(void);
void cx_jit_replay_begin(CxJit *j);
void cx_jit_replay_end(CxJit *j);

#endif
