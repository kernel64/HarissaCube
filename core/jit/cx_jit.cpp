// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "../system/cx_diag.h"
#include "cx_jit_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include "../common/cx_fenv.h"
#include "../cpu/cx_fpu.h"
#include "../cpu/cx_axfx.h"
#include "../cpu/cx_div64.h"
#include "../system/cx_hle_thp.h"
#include "../system/cx_core2.h"
#include "../system/cx_split.h"
#include "../system/cx_profile.h"
#include "../common/cx_log.h"
#include "../common/cx_mem.h"
#include "../hw/cx_hw.h"
#include "../gx/cx_gx.h"

enum { FAST_PAGES = 1u << 15 };
static u32 s_pages = CX_RAM_ALLOC >> 12, s_lines = CX_RAM_ALLOC >> 5;
int g_cxJitMem2 = 1;

static u32 hash_of(u32 pc) { return ((pc >> 2) ^ (pc >> 18)) & (CX_JIT_HASH_SIZE - 1); }

static const char *s_flushWhy;
static u32 s_flushLogged;

void cx_jit_reset(CxJit *j)
{
    if (s_flushWhy && s_flushLogged < 200)
    {
        s_flushLogged++;
        CX_INFO("[jit] code flushed: %s (%u blocks, %u KB hot, %u KB cold)", s_flushWhy, j->blockCount, j->memUsed >> 10,
                (j->coldUsed - j->coldBase) >> 10);
    }
    s_flushWhy = NULL;
    cx_jit_names_forget();
    j->prepNext = 0;
    j->drawAsk = 0;
    j->drawHold = g_cxDrawFill != NULL;
    memset(j->hash, 0, sizeof(j->hash));
    memset(j->pageHead, 0, s_pages * sizeof(CxJitBlock *));
    memset(j->codeMap, 0, s_lines * sizeof(u16));
    memset(j->segHead, 0, s_pages * sizeof(u32));
    j->segRefCount = 0;
    j->segFree = 0;
    j->srcUsed = 0;
    memset(j->retArr, 0, sizeof(j->retArr));
    j->retTab = j->retArr;
    j->blockCount = 0;
    if (j->slowMapHash) memset(j->slowMapHash, 0, (size_t)j->slowMapCap * 2 * sizeof(u32));
    j->slowMapCount = 0;
    j->vmChainedCount = 0;
    memset(j->vmClass, 0, sizeof(j->vmClass));
    j->vmChainedOver = 0;
    j->linkCount = 0;
    j->linkFree = 0;
    j->linkFreeCount = 0;
    j->linkSite = NULL;
    j->polySite = NULL;
    j->memUsed = 0;
    j->fmCount = 0;
    j->exitStubAt = 0xFFFFFFFFu;
    j->coldBase = (j->hotWant ? j->hotWant : j->memSize / 8 * 3) & ~65535u;
    j->coldUsed = j->coldBase;
    cx_jit_emit_runtime(j);
    j->curInvalidated = 1;
    j->stats.flushes++;
}

static void on_code_write(void *ctx, u32 phys, u32 len);
static int link_room(const CxJit *j) { return j->linkFree || j->linkCount < j->linkCap; }
static void link_record(CxJit *j, CxJitBlock *b, u32 *site)
{
    u32 k = j->linkFree;
    CxJitLink *l;
    if (k)
    {
        j->linkFree = j->links[k - 1].next;
        j->linkFreeCount--;
    }
    else k = ++j->linkCount;
    l = &j->links[k - 1];
    l->site = site;
    l->next = b->linkHead;
    b->linkHead = k;
}

void cx_jit_set_fpins(CxJit *j, u32 n)
{
    u32 k;
    if (n > 4) n = 4;
    for (k = 0; k < 18; k++) j->fpin[k] = -1;
    j->fpinMask = 0;
    for (k = 0; k < 2 * n; k++)
    {
        j->fpin[k] = (s8)k;
        j->fpinMask |= 1u << k;
    }
    cx_jit_reset(j);
}

void cx_jit_set_pins_lr(CxJit *j, u32 n, int lr)
{
    static const s8 orderLr[6] = { 3, 1, 4, 0, 31, 34 };
    u32 k;
    cx_jit_set_pins(j, n);
    if (!lr) return;
    for (k = 0; k < n && k < 6; k++) j->pin[k] = orderLr[k];
    cx_jit_reset(j);
}

void cx_jit_copy_config(CxJit *dst, const CxJit *src)
{
    dst->checkStores = src->checkStores;
    memcpy(dst->ckSite, src->ckSite, sizeof(dst->ckSite));
    dst->ckSiteN = src->ckSiteN;
    dst->niFlush = src->niFlush;
    dst->noHpStores = src->noHpStores;
    dst->noFollow = src->noFollow;
    dst->fastMul = src->fastMul;
    dst->joinKnow = src->joinKnow;
    dst->fcLru = src->fcLru;
    dst->followTaken = src->followTaken;
    dst->hostCr0 = src->hostCr0;
    dst->tailExits = src->tailExits;
    dst->fcmpC = src->fcmpC;
    dst->idleChain = src->idleChain;
    dst->idleCalls = src->idleCalls;
    dst->exactRet = src->exactRet;
    dst->maxInsns = src->maxInsns;
    dst->frameCheck = src->frameCheck;
    dst->shortStores = src->shortStores;
    dst->fpCtx = src->fpCtx;
    dst->deadWb = src->deadWb;
    dst->fifoKeepSlow = src->fifoKeepSlow;
    dst->pureC = src->pureC;
    dst->hintSlow = src->hintSlow;
    dst->noStopAtBlock = src->noStopAtBlock;
    dst->adaptSplit = src->adaptSplit;
    dst->joins = src->joins;
    dst->joinResume = src->joinResume;
    dst->fpscrNative = src->fpscrNative;
    dst->leafMax = src->leafMax;
    dst->fwdSkip = src->fwdSkip;
    dst->entryCheck = src->entryCheck;
    dst->linkSuffix = src->linkSuffix;
    dst->rcBelady = src->rcBelady;
    dst->storeFwd = src->storeFwd;
    dst->fifoKeep = src->fifoKeep;
    dst->strNative = src->strNative;
    dst->brxNative = src->brxNative;
    dst->resvNative = src->resvNative;
    dst->dmalNative = src->dmalNative;
    dst->qScale = src->qScale;
    dst->hleRet = src->hleRet;
    dst->fifoSpec = src->fifoSpec;
    dst->bclrCont = src->bclrCont;
    dst->leafJoins = src->leafJoins;
    dst->estNative = src->estNative;
    dst->estMemory = src->estMemory;
    dst->fpccAlways = src->fpccAlways;
    dst->cacheLoops = src->cacheLoops;
    dst->followJumps = src->followJumps;
    dst->dense = src->dense;
    dst->gatherLimit = src->gatherLimit;
    dst->downCount = src->downCount;
    memcpy(dst->pin, src->pin, sizeof(dst->pin));
    dst->pinMask = src->pinMask;
    cx_jit_reset(dst);
}

void cx_jit_set_pins(CxJit *j, u32 n)
{
    static const s8 order[6] = { 3, 1, 4, 0, 31, 5 };
    u32 k;
    if (n > 6) n = 6;
    for (k = 0; k < 12; k++) j->pin[k] = -1;
    j->pinMask = 0;
    for (k = 0; k < n; k++)
    {
        j->pin[k] = order[k];
        j->pinMask |= 1u << k;
    }
    cx_jit_reset(j);
}

static CxJit *s_fmJit, *s_fmJit2;

static u32 fm_hash(u32 pc) { return (pc >> 2) * 0x9E3779B1u; }

int cx_jit_fm_learned(const CxJit *j, u32 pc)
{
    u32 m, k;
    if (!j->fmLearnCount || !pc) return 0;
    m = j->fmLearnCap - 1;
    for (k = fm_hash(pc) & m;; k = (k + 1) & m)
    {
        if (j->fmLearn[k] == pc) return 1;
        if (!j->fmLearn[k]) return 0;
    }
}

int cx_jit_ck_site(const CxJit *j, u32 pc)
{
    u32 k;
    for (k = 0; k < j->ckSiteN; k++)
        if (j->ckSite[k] == pc) return 1;
    return 0;
}

void cx_jit_ck_sites(CxJit *j, const u32 *pcs)
{
    j->ckSiteN = 0;
    while (pcs && *pcs && j->ckSiteN < CX_JIT_CKSITES) j->ckSite[j->ckSiteN++] = *pcs++;
}

static void ck_note(CxJit *j, u32 pc)
{
    int known = cx_jit_ck_site(j, pc);
    if (!known && j->ckLogged < 16)
    {
        j->ckLogged++;
        CX_INFO("[jit] store at %08X (lr %08X) wrote over recompiled code", pc, j->sys->cpu.lr);
    }
    if (known) return;
    if (j->ckSiteN < CX_JIT_CKSITES) j->ckSite[j->ckSiteN++] = pc;
    else j->checkStores = 1;
    if (j->checkStores != 2) return;
    s_flushWhy = "a new store site wrote over code";
    j->flushReq = 1;
}

static void fm_learn(CxJit *j, u32 pc)
{
    u32 m, k;
    if (!pc || !j->fmLearn || j->fmLearnCount * 2 >= j->fmLearnCap) return;
    m = j->fmLearnCap - 1;
    for (k = fm_hash(pc) & m;; k = (k + 1) & m)
    {
        if (j->fmLearn[k] == pc) return;
        if (!j->fmLearn[k]) break;
    }
    j->fmLearn[k] = pc;
    j->fmLearnCount++;
    j->fmLearnNew++;
}

u32 cx_jit_fm_export(CxJit *j, u32 *out, u32 max)
{
    u32 k, n = 0;
    for (k = 0; k < j->fmLearnCap && n < max; k++)
        if (j->fmLearn[k]) out[n++] = j->fmLearn[k];
    j->fmLearnNew = 0;
    return n;
}

void cx_jit_fm_import(CxJit *j, const u32 *pcs, u32 n)
{
    u32 k, keep = j->fmLearnNew;
    for (k = 0; k < n; k++) fm_learn(j, pcs[k]);
    j->fmLearnNew = keep;
}

static int is_mem_access(u32 op)
{
    u32 pri = op >> 26, xo = (op >> 1) & 0x3FF;
    if (pri >= 32 && pri <= 55) return 1;
    if (pri == 56 || pri == 57 || pri == 60 || pri == 61) return 1;
    if (pri == 58 || pri == 62) return 1;
    if (pri == 31)
        switch (xo)
        {
        case 23: case 55: case 87: case 119: case 279: case 311: case 343: case 375: case 151: case 183: case 215:
        case 247: case 407: case 439: case 535: case 567: case 599: case 631: case 663: case 695: case 727: case 759:
        case 983: case 21: case 149:
            return 1;
        }
    return 0;
}

int cx_jit_fault(uintptr_t pc, uintptr_t *resume)
{
    CxJit *j = s_fmJit;
    u32 off, lo = 0, hi, *at;
    if (s_fmJit2 && pc >= (uintptr_t)s_fmJit2->mem && pc < (uintptr_t)s_fmJit2->mem + s_fmJit2->memSize) j = s_fmJit2;
    if (!j || !j->fmCount || pc < (uintptr_t)j->mem || pc >= (uintptr_t)j->mem + j->memSize || (pc & 3)) return 0;
    off = (u32)((pc - (uintptr_t)j->mem) / 4);
    if (!is_mem_access(((const u32 *)j->mem)[off])) return 0;
    hi = j->fmCount;
    while (lo < hi)
    {
        u32 mid = (lo + hi) / 2;
        if (j->fmTab[4 * mid] <= off) lo = mid + 1;
        else hi = mid;
    }
    if (!lo) return 0;
    lo--;
    if (off >= j->fmTab[4 * lo + 1]) return 0;
    at = (u32 *)j->mem + j->fmTab[4 * lo];
    *at = 0x48000000u | ((u32)((j->fmTab[4 * lo + 2] - j->fmTab[4 * lo]) * 4) & 0x03FFFFFCu);
    fm_learn(j, j->fmTab[4 * lo + 3]);
    if (j->fmRedoCount < sizeof(j->fmRedo) / sizeof(j->fmRedo[0])) j->fmRedo[j->fmRedoCount++] = j->fmTab[4 * lo + 3];
    if (j->flushIcache) j->flushIcache(at, 4);
    j->stats.fmFaults++;
    *resume = (uintptr_t)at;
    return 1;
}

#if defined(_XBOX)
#include <xtl.h>
static int fm_filter(EXCEPTION_POINTERS *ep)
{
    uintptr_t to;
    if (ep->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION) return EXCEPTION_CONTINUE_SEARCH;
    if (!cx_jit_fault((uintptr_t)ep->ContextRecord->Iar, &to)) return EXCEPTION_CONTINUE_SEARCH;
    ep->ContextRecord->Iar = (DWORD)to;
    return EXCEPTION_CONTINUE_EXECUTION;
}
#elif defined(__linux__) && defined(__powerpc64__)
#include <signal.h>
#include <ucontext.h>
static struct sigaction s_oldSegv;
static void fm_sigsegv(int sig, siginfo_t *si, void *ctx)
{
    ucontext_t *uc = (ucontext_t *)ctx;
    uintptr_t to;
    if (cx_jit_fault((uintptr_t)uc->uc_mcontext.gp_regs[32], &to))
    {
        uc->uc_mcontext.gp_regs[32] = to;
        return;
    }
    sigaction(SIGSEGV, &s_oldSegv, NULL);
    if ((s_oldSegv.sa_flags & SA_SIGINFO) && s_oldSegv.sa_sigaction) s_oldSegv.sa_sigaction(sig, si, ctx);
    else raise(sig);
}
#endif

static void fm_install(CxJit *j)
{
    if (j->secondary) s_fmJit2 = j;
    else s_fmJit = j;
#if defined(__linux__) && defined(__powerpc64__)
    {
        static int installed;
        struct sigaction sa;
        if (installed) return;
        installed = 1;
        memset(&sa, 0, sizeof(sa));
        sa.sa_sigaction = fm_sigsegv;
        sa.sa_flags = SA_SIGINFO | SA_NODEFER;
        sigemptyset(&sa.sa_mask);
        sigaction(SIGSEGV, &sa, &s_oldSegv);
    }
#endif
}

static void enter_code(CxJit *j, u32 *body)
{
#if defined(_XBOX)
    u64 faults = j->stats.fmFaults;
    __try
    {
        j->enter(j, body);
    }
    __except (fm_filter(GetExceptionInformation()))
    {
    }
    if (j->frameCheck && j->stats.fmFaults != faults && j->entrySp)
    {
        const u64 *slot = (const u64 *)(uintptr_t)j->entrySp;
        u32 k, n = 0, first = 0, last = 0;
        for (k = 2; k < 54; k++)
            if (slot[k] != j->frameCopy[k])
            {
                if (!n) first = k;
                last = k;
                n++;
            }
        j->frameChecks++;
        if (n && j->frameBad++ < 8)
            CX_WARN("[fastmem] after a fault %u doublewords of the entry frame changed, offsets %u-%u (%016llX -> %016llX)", n, first * 8,
                    last * 8, (unsigned long long)j->frameCopy[first], (unsigned long long)slot[first]);
    }
#else
    j->enter(j, body);
#endif
}

static void *big_zalloc(size_t n)
{
    void *p = cx_big_alloc(n);
    if (p) memset(p, 0, n);
    return p;
}
static void build_fast_pages(CxJit *j, u32 *table, int dr);

static void drop_links(CxJit *j, CxJitBlock *b);
static CxJit *s_vmJit;
static void vm_flush_hook(int all, u32 ea)
{
    CxJit *j = s_vmJit;
    u32 k, n = 0;
    if (!j) return;
    if (j->codeDiag) j->codeDiag->vmFlush[all ? 1 : 0]++;
    if (j->vmClassOn)
    {
        u32 first = all ? 0 : (ea >> 12) & 63, last = all ? 63 : first;
        for (k = first; k <= last; k++)
        {
            CxJitBlock *b = j->vmClass[k], *next;
            j->vmClass[k] = NULL;
            for (; b; b = next)
            {
                next = b->vmNext;
                b->vmNext = NULL;
                b->vmListed = 0;
                if (!b->valid || b->gen == 0xFFFFFFFFu) continue;
                b->gen = 0xFFFFFFFFu;
                drop_links(j, b);
            }
        }
        return;
    }
    if (j->vmChainedOver)
    {
        for (k = 0; k < j->blockCount; k++)
        {
            CxJitBlock *b = &j->blocks[k];
            b->vmListed = 0;
            if (!b->valid || !b->vmPc || b->gen == 0xFFFFFFFFu) continue;
            b->gen = 0xFFFFFFFFu;
            drop_links(j, b);
        }
        j->vmChainedCount = 0;
        j->vmChainedOver = 0;
        return;
    }
    for (k = 0; k < j->vmChainedCount; k++)
    {
        CxJitBlock *b = j->vmChained[k];
        if (b->valid && !all && ((b->pc >> 12) & 63) != ((ea >> 12) & 63))
        {
            j->vmChained[n++] = b;
            continue;
        }
        b->vmListed = 0;
        if (!b->valid || b->gen == 0xFFFFFFFFu) continue;
        b->gen = 0xFFFFFFFFu;
        drop_links(j, b);
    }
    j->vmChainedCount = n;
}

static int jit_init(CxSystem *sys, void *execMem, u32 size, void (*flushIcache)(void *addr, u32 len), int secondary);

int cx_jit_init(CxSystem *sys, void *execMem, u32 size, void (*flushIcache)(void *addr, u32 len))
{
    return jit_init(sys, execMem, size, flushIcache, 0);
}

int cx_jit_init_secondary(CxSystem *sys, void *execMem, u32 size, void (*flushIcache)(void *addr, u32 len))
{
    return jit_init(sys, execMem, size, flushIcache, 1);
}

static int jit_init(CxSystem *sys, void *execMem, u32 size, void (*flushIcache)(void *addr, u32 len), int secondary)
{
    CxJit *j;
    if (!CX_JIT_CAN_RUN || !execMem || size < 65536) return -1;
    if (!secondary) g_cxMmuUsed = 0;
    if (!g_cxVmTab) g_cxVmTab = (u32 *)big_zalloc(CX_VM_ENTRIES * sizeof(u32));
    if (size > CX_JIT_MAX_MEM) size = CX_JIT_MAX_MEM;
    j = (CxJit *)big_zalloc(sizeof(CxJit));
    if (!j) return -1;
    j->sys = sys;
    j->secondary = secondary;
    j->vmTab = g_cxVmTab;
    j->vmChained = (CxJitBlock **)calloc(8192, sizeof(CxJitBlock *));
    if (!j->vmChained) j->vmNoChain = 1;
    j->fpEnNative = 1;
    j->vmInline = 0;
    j->leafJoins = 1;
    j->fifoSpec = 1;
    j->hleRet = 1;
    j->qScale = 1;
    j->strNative = 1;
    j->brxNative = 1;
    j->resvNative = 1;
    j->dmalNative = 1;
    j->hleMask = 0xFFFF6FFu;
    if (!secondary)
    {
        g_cxVmOwner = &sys->cpu;
        s_vmJit = j;
        g_cxVmFlushHook = vm_flush_hook;
        cx_gekko_vm_fill_bats(0);
        cx_gekko_vm_flush(&sys->cpu, 1, 0);
    }
    j->mem = (u8 *)execMem;
    j->memSize = size;
    j->flushIcache = flushIcache;
    j->blockCap = 65536;
    j->linkCap = 1u << 18;
    j->fpConst[0] = 0x3810000000000000ull;
    j->fpConst[1] = 0x0010000000000000ull;
    j->fpConst[2] = 0;
    j->fpConst[3] = 0x41B0000001000000ull;
    j->fpConst[4] = 0x03F0000000000000ull;
    j->fpConst[5] = 0x7E70000000000000ull;
    j->fpConst[6] = 0x3FF0000000000000ull;
    j->fpConst[7] = 0x380FFFFFFFFFFFFFull;
    {
        u32 k;
        for (k = 0; k < 64; k++)
            j->fpStoreScale[k] = (u64)(1023 + (k < 32 ? (s32)k : (s32)k - 64)) << 52;
    }
    j->checkStores = 1;
    j->blocks = (CxJitBlock *)big_zalloc((size_t)j->blockCap * sizeof(CxJitBlock));
    j->links = (CxJitLink *)big_zalloc((size_t)j->linkCap * sizeof(CxJitLink));
    j->segRefCap = j->blockCap * (CX_JIT_MAX_SEG - 1);
    j->segRefs = (CxJitSegRef *)big_zalloc((size_t)j->segRefCap * sizeof(CxJitSegRef));
    s_pages = g_cxRamAlloc >> 12;
    s_lines = g_cxRamAlloc >> 5;
    j->segHead = (u32 *)calloc(s_pages, sizeof(u32));
    j->pageHead = (CxJitBlock **)calloc(s_pages, sizeof(CxJitBlock *));
    j->codeMap = (u16 *)big_zalloc((s_lines + CX_L1_WINDOW / 32 + 8) * sizeof(u16));
    j->gatherLimit = 32;
    j->gatherPtr = j->gatherBuf;
    j->niFlush = 1;
    j->tailExits = 0;
    j->entryCheck = 1;
    j->linkSuffix = 1;
    j->dense = CX_JIT_DENSE_DEFAULT;
    j->polyIC = 0;
    j->cacheLoops = 1;
    j->vmClassOn = 1;
    j->revive = 1;
    j->rfiNative = 0;
    j->loopCopy = 0;
    cx_fpu_est_tables(j->estTab);
    j->estNative = 1;
    j->leafMax = 32;
    j->fcmpC = 1;
    j->idleChain = 0;
    j->idleCalls = 1;
    j->exactRet = 1;
    j->tbDiv = (u64)CX_TB_DIVIDER * g_cxClockPct;
    j->shortStores = 1;
    j->deadWb = 1;
    j->fifoKeepSlow = 1;
    j->hintSlow = 1;
    j->joins = 1;
    j->joinKnow = 1;
    j->adaptSplit = 1;
    j->fpscrNative = 1;
    j->followJumps = 1;
    j->hostCr0 = 1;
    j->fifoKeep = 1;
    j->storeFwd = 0;
    j->rcBelady = 1;
    j->tracePct = 90;
    j->traceFollow = 1;
    j->traceMin = 200;
    memset(j->pin, -1, sizeof(j->pin));
    memset(j->fpin, -1, sizeof(j->fpin));
    j->fmCap = 1u << 18;
    j->fmTab = (u32 *)calloc((size_t)j->fmCap * 4, sizeof(u32));
    if (!j->fmTab) j->fmCap = 0;
    j->fmLearnCap = 1u << 15;
    j->fmLearn = (u32 *)calloc(j->fmLearnCap, sizeof(u32));
    if (!j->fmLearn) j->fmLearnCap = 0;
    j->fastReal = (u32 *)calloc(FAST_PAGES, sizeof(u32));
    j->fastVirt = (u32 *)calloc(FAST_PAGES, sizeof(u32));
    j->slowMapCap = 1u << 17;
    j->slowMaps =(CxJitSlowMap *)calloc(j->slowMapCap, sizeof(CxJitSlowMap));
    j->slowMapHash = (u32 *)calloc((size_t)j->slowMapCap * 2, sizeof(u32));
    if (!j->blocks || !j->slowMaps || !j->slowMapHash || !j->links || !j->pageHead || !j->codeMap || !j->fastReal || !j->fastVirt || !j->segRefs ||
        !j->segHead)
    {
        cx_big_free(j->segRefs);
        free(j->segHead);
        cx_big_free(j->blocks);
        cx_big_free(j->links);
        free(j->pageHead);
        cx_big_free(j->codeMap);
        free(j->fastReal);
        free(j->fastVirt);
        free(j->fmTab);
        free(j->fmLearn);
        free(j->vmChained);
        free(j->slowMaps);
        free(j->slowMapHash);
        cx_big_free(j);
        return -1;
    }
    build_fast_pages(j, j->fastReal, 0);
    j->virtGen = 0xFFFFFFFFu;
    j->fastPage = j->fastReal;
    sys->jit = j;
    fm_install(j);
    sys->bus.codeMap = j->codeMap;
    sys->bus.onCodeWrite = on_code_write;
    sys->bus.codeCtx = j;
    cx_jit_reset(j);
    j->stats.flushes = 0;
    return 0;
}

struct CxJitProf
{
    u32 nodeCap, edgeCap;
    u32 *node;
    u32 *edge;
};

static u32 prof_hash(u32 a, u32 b) { return (a >> 2) * 0x9E3779B1u ^ (b >> 2) * 0x85EBCA77u; }

static u32 *prof_node(const CxJitProf *p, u32 pc, int add)
{
    u32 h = prof_hash(pc, 0) & (p->nodeCap - 1);
    for (;;)
    {
        u32 *e = p->node + 4 * h;
        if (e[0] == pc) return e;
        if (!e[0])
        {
            if (!add) return NULL;
            e[0] = pc;
            return e;
        }
        h = (h + 1) & (p->nodeCap - 1);
    }
}

static u32 *prof_edge(const CxJitProf *p, u32 from, u32 to, int add)
{
    u32 h = prof_hash(from, to) & (p->edgeCap - 1);
    for (;;)
    {
        u32 *e = p->edge + 4 * h;
        if (e[0] == from && e[1] == to && e[2]) return e;
        if (!e[2])
        {
            if (!add) return NULL;
            e[0] = from;
            e[1] = to;
            return e;
        }
        h = (h + 1) & (p->edgeCap - 1);
    }
}

int cx_jit_prof_load(CxJit *j, const void *data, u32 n)
{
    CxJitProf *p;
    const u8 *d = (const u8 *)data;
    u32 k, cap = 1024;
    while (cap < n * 2) cap <<= 1;
    p = (CxJitProf *)calloc(1, sizeof(CxJitProf));
    if (!p) return -1;
    p->nodeCap = p->edgeCap = cap;
    p->node = (u32 *)calloc((size_t)cap * 4, sizeof(u32));
    p->edge = (u32 *)calloc((size_t)cap * 4, sizeof(u32));
    if (!p->node || !p->edge)
    {
        free(p->node);
        free(p->edge);
        free(p);
        return -1;
    }
    for (k = 0; k < n; k++)
    {
        u32 from = cx_load_be32(d + 16 * k), to = cx_load_be32(d + 16 * k + 4), cnt = cx_load_be32(d + 16 * k + 8);
        u32 *e, *nd;
        if (!from || !to || !cnt) continue;
        e = prof_edge(p, from, to, 1);
        e[2] += cnt;
        nd = prof_node(p, from, 1);
        nd[1] += cnt;
        if (e[2] > nd[3])
        {
            nd[2] = to;
            nd[3] = e[2];
        }
    }
    j->prof = p;
    return 0;
}

u32 cx_jit_prof_total(const CxJit *j, u32 from)
{
    const u32 *e = j->prof ? prof_node(j->prof, from, 0) : NULL;
    return e ? e[1] : 0;
}

u32 cx_jit_prof_count(const CxJit *j, u32 from, u32 to)
{
    const u32 *e = j->prof ? prof_edge(j->prof, from, to, 0) : NULL;
    return e ? e[2] : 0;
}

u32 cx_jit_prof_best(const CxJit *j, u32 from, u32 *count)
{
    const u32 *e = j->prof ? prof_node(j->prof, from, 0) : NULL;
    *count = e ? e[3] : 0;
    return e ? e[2] : 0;
}

void cx_jit_free(CxSystem *sys)
{
    CxJit *j = sys->jit;
    if (!j) return;
    sys->bus.codeMap = NULL;
    sys->bus.onCodeWrite = NULL;
    if (g_cxVmOwner == &sys->cpu)
    {
        g_cxVmFlushHook = NULL;
        s_vmJit = NULL;
        cx_gekko_vm_flush(&sys->cpu, 1, 0);
        g_cxVmOwner = NULL;
    }
    if (s_fmJit2 == j) s_fmJit2 = NULL;
    if (s_fmJit == j) s_fmJit = NULL;
    free(j->vmChained);
    cx_big_free(j->srcWords);
    if (j->codeDiag)
    {
        cx_big_free(j->codeDiag->tab);
        free(j->codeDiag);
    }
    cx_big_free(j->blocks);
    cx_big_free(j->links);
    free(j->pageHead);
    cx_big_free(j->codeMap);
    free(j->fastReal);
    free(j->fastVirt);
    free(j->fmTab);
    free(j->fmLearn);
    free(j->diagSlot);
    free(j->slowMaps);
    free(j->slowMapHash);
    cx_big_free(j->segRefs);
    free(j->segHead);
    if (j->prof)
    {
        free(j->prof->node);
        free(j->prof->edge);
        free(j->prof);
    }
    cx_big_free(j);
    sys->jit = NULL;
}

static void range_map(CxJit *j, u32 phys, u32 insns, int delta)
{
    u32 a = phys >> 5, e = (phys + insns * 4 - 1) >> 5;
    if (!insns) return;
    for (; a <= e; a++) j->codeMap[a] = (u16)(j->codeMap[a] + delta);
}

static void code_map(CxJit *j, const CxJitBlock *b, int delta)
{
    u32 k;
    range_map(j, b->phys, b->firstInsns, delta);
    for (k = 0; k < b->nSeg; k++) range_map(j, b->segPhys[k], b->segInsns[k], delta);
}

static int block_overlaps(const CxJitBlock *b, u32 phys, u32 len)
{
    u32 k;
    if (b->phys < phys + len && phys < b->phys + b->firstInsns * 4) return 1;
    for (k = 0; k < b->nSeg; k++)
        if (b->segPhys[k] < phys + len && phys < b->segPhys[k] + b->segInsns[k] * 4) return 1;
    return 0;
}

static void drop_links(CxJit *j, CxJitBlock *b)
{
    u32 k = b->linkHead;
    while (k)
    {
        CxJitLink *l = &j->links[k - 1];
        u32 next = l->next;
        cx_jit_unlink(j, l->site);
        j->stats.unlinks++;
        l->site = NULL;
        l->next = j->linkFree;
        j->linkFree = k;
        j->linkFreeCount++;
        k = next;
    }
    b->linkHead = 0;
}

static u64 now(const CxJit *j);

int cx_jit_code_diag(CxJit *j, int logLines)
{
    CxJitCodeDiag *d = (CxJitCodeDiag *)calloc(1, sizeof(CxJitCodeDiag));
    if (!d) return -1;
    d->mask = (1u << 19) - 1;
    d->tab = (u32 *)cx_big_alloc(((size_t)d->mask + 1) * 16);
    if (!d->tab)
    {
        free(d);
        return -1;
    }
    memset(d->tab, 0, ((size_t)d->mask + 1) * 16);
    d->logLeft = logLines;
    d->runPage = 0xFFFFFFFFu;
    j->codeDiag = d;
    return 0;
}

static void diag_drop(CxJit *j, const CxJitBlock *b, u32 src)
{
    CxJitCodeDiag *d = j->codeDiag;
    u32 *e = d->tab + (((b->pc >> 2) ^ (b->pc >> 23)) & d->mask) * 4;
    e[0] = b->pc | 1;
    e[1] = b->phys;
    e[2] = b->codeSum;
    e[3] = src;
    d->drops[src]++;
}

static void diag_log_flush(CxJit *j)
{
    static const char *const names[8] = { "other", "ARAM DMA", "disc", "icbi", "cache DMA", "ICFI", "EXI", "store" };
    CxJitCodeDiag *d = j->codeDiag;
    if (d->runPage != 0xFFFFFFFFu && d->logLeft > 0)
    {
        d->logLeft--;
        CX_INFO("[codew] %s page %08X: %u calls (%u bytes the last), %u blocks dropped; pc %08X lr %08X", names[d->runSrc & 7],
                d->runPage << 12, d->runCalls, d->runLen, d->runDrops, d->runPc, d->runLr);
    }
    d->runPage = 0xFFFFFFFFu;
}

static void diag_add(CxJit *j, const CxJitBlock *b)
{
    CxJitCodeDiag *d = j->codeDiag;
    u32 *e = d->tab + (((b->pc >> 2) ^ (b->pc >> 23)) & d->mask) * 4;
    if (e[0] != (b->pc | 1))
    {
        d->again[0]++;
        return;
    }
    e[0] = 0;
    if (0) ;
    else if (e[2] != b->codeSum) d->again[3]++;
    else
    {
        d->again[e[1] == b->phys ? 1 : 2]++;
        d->sameBy[e[3] & 7]++;
    }
}

static void code_write_body(CxJit *j, u32 phys, u32 len);

static void on_code_write(void *ctx, u32 phys, u32 len)
{
    CxJit *j = (CxJit *)ctx;
    CxJitCodeDiag *d = j->codeDiag;
    if (d)
    {
        u32 src = g_cxCodeSrc ? g_cxCodeSrc & 7 : len <= 8 ? (u32)CX_CODE_SRC_STORE : 0u;
        u64 t0 = now(j), drops0 = d->drops[src];
        j->diagSrc = src;
        code_write_body(j, phys, len);
        d->calls[src]++;
        d->bytes[src] += len;
        d->ticks[src] += now(j) - t0;
        if (d->logLeft > 0)
        {
            if (d->runPage != (phys >> 12) || d->runSrc != src)
            {
                diag_log_flush(j);
                d->runPage = phys >> 12;
                d->runSrc = src;
                d->runCalls = 0;
                d->runDrops = 0;
                d->runPc = j->sys->cpu.pc;
                d->runLr = j->sys->cpu.lr;
            }
            d->runCalls++;
            d->runLen = len;
            d->runDrops += (u32)(d->drops[src] - drops0);
        }
        return;
    }
    if (j->checkStores && len <= 8 && !g_cxCodeSrc)
    {
        u64 inv = j->stats.invalidations;
        code_write_body(j, phys, len);
        if (j->stats.invalidations != inv) ck_note(j, j->storePc ? j->storePc : j->sys->cpu.pc);
        return;
    }
    code_write_body(j, phys, len);
}

static int seg_in_page(const CxJitBlock *b, u32 p)
{
    u32 k;
    for (k = 0; k < b->nSeg; k++)
        if ((b->segPhys[k] >> 12) == p) return 1;
    return 0;
}

static void code_write_body(CxJit *j, u32 phys, u32 len)
{
    u32 p, last = (phys + len - 1) >> 12;
    for (p = phys >> 12; p <= last && p < s_pages; p++)
    {
        CxJitBlock **link = &j->pageHead[p], *b;
        u32 r;
        while ((b = *link) != NULL)
        {
            if (j->codeDiag) j->codeDiag->pageWalk++;
            if (!b->valid)
                *link = b->pageNext;
            else if (block_overlaps(b, phys, len))
            {
                if (j->codeDiag) diag_drop(j, b, j->diagSrc);
                b->valid = 0;
                if (j->dropNoRevive) b->noRevive = 1;
                code_map(j, b, -1);
                drop_links(j, b);
                *link = b->pageNext;
                j->stats.invalidations++;
                j->curInvalidated = 1;
            }
            else
                link = &b->pageNext;
        }
        if (j->srcWords)
        {
            u32 *rl = &j->segHead[p];
            while ((r = *rl) != 0)
            {
                CxJitSegRef *ref = &j->segRefs[r - 1];
                int gone = 0;
                b = ref->block;
                if (j->codeDiag) j->codeDiag->pageWalk++;
                if (!b->valid || !seg_in_page(b, p)) gone = 1;
                else if (block_overlaps(b, phys, len))
                {
                    CxJitBlock **pl;
                    if (j->codeDiag) diag_drop(j, b, j->diagSrc);
                    b->valid = 0;
                    if (j->dropNoRevive) b->noRevive = 1;
                    code_map(j, b, -1);
                    drop_links(j, b);
                    for (pl = &j->pageHead[b->phys >> 12]; *pl; pl = &(*pl)->pageNext)
                        if (*pl == b)
                        {
                            *pl = b->pageNext;
                            break;
                        }
                    j->stats.invalidations++;
                    j->curInvalidated = 1;
                    gone = 1;
                }
                if (gone)
                {
                    *rl = ref->next;
                    ref->next = j->segFree;
                    ref->block = NULL;
                    j->segFree = r;
                }
                else rl = &ref->next;
            }
            continue;
        }
        for (r = j->segHead[p]; r; r = j->segRefs[r - 1].next)
        {
            b = j->segRefs[r - 1].block;
            if (j->codeDiag) j->codeDiag->pageWalk++;
            if (b->valid && block_overlaps(b, phys, len))
            {
                if (j->codeDiag) diag_drop(j, b, j->diagSrc);
                b->valid = 0;
                code_map(j, b, -1);
                drop_links(j, b);
                j->stats.invalidations++;
                j->curInvalidated = 1;
            }
        }
    }
    if (j->ioLog > 0 && j->codeMap[phys >> 5])
    {
        j->ioLog--;
        CX_INFO("[jit] code-line store %08X len %u (line count %u) pc %08X", phys, len, j->codeMap[phys >> 5],
                j->sys->cpu.pc);
    }
}

int cx_jit_guard_fail(CxJit *j, u32 pc)
{
    CxJitBlock *b = j->cur, **link;
    j->stats.guardFails++;
    if (b && b->valid)
    {
        b->valid = 0;
        b->noRevive = 1;
        code_map(j, b, -1);
        drop_links(j, b);
        for (link = &j->pageHead[b->phys >> 12]; *link; link = &(*link)->pageNext)
            if (*link == b)
            {
                *link = b->pageNext;
                break;
            }
    }
    cx_jit_helper(j, pc, j->curIndex);
    return 1;
}

CxJitBlock *cx_jit_new_block(CxJit *j, u32 pc, u32 phys)
{
    CxJitBlock *b;
    if (j->blockCount == j->blockCap) return NULL;
    b = &j->blocks[j->blockCount++];
    memset(b, 0, sizeof(*b));
    b->pc = pc;
    b->phys = phys;
    return b;
}

static u32 block_sum(const CxJit *j, const CxJitBlock *b)
{
    const u8 *ram = j->sys->bus.ram;
    u32 sum = 0, seg, k;
    for (seg = 0; seg <= b->nSeg; seg++)
    {
        u32 phys = seg ? b->segPhys[seg - 1] : b->phys, n = seg ? b->segInsns[seg - 1] : b->firstInsns;
        for (k = 0; k < n; k++) sum = sum * 31 + cx_load_be32(ram + phys + 4 * k);
    }
    return sum;
}

static int block_stale(CxJit *j, const CxJitBlock *b)
{
    CxGekko *c = &j->sys->cpu;
    u32 k;
    if (block_sum(j, b) == b->codeSum) return 0;
    for (k = 0; k < b->nSeg; k++)
    {
        u32 ph;
        if (cx_gekko_translate(c, b->segPc[k], 0, 0, &ph) || ph != b->segPhys[k]) return 2;
    }
    return 1;
}

static void drop_moved(CxJit *j, CxJitBlock *b)
{
    static u32 logged;
    CxJitBlock **pl;
    if (logged < 16)
    {
        logged++;
        CX_INFO("[jit] block %08X (phys %08X, %u further ranges): a range's page is in another frame now, the block is dropped alone",
                b->pc, b->phys, b->nSeg);
    }
    b->valid = 0;
    code_map(j, b, -1);
    drop_links(j, b);
    for (pl = &j->pageHead[b->phys >> 12]; *pl; pl = &(*pl)->pageNext)
        if (*pl == b)
        {
            *pl = b->pageNext;
            break;
        }
    j->stats.invalidations++;
}

u32 cx_jit_verify(CxJit *j)
{
    static u32 logged;
    u32 k, bad = 0;
    for (k = 0; k < j->blockCount; k++)
    {
        CxJitBlock *b = &j->blocks[k];
        if (!b->valid || block_sum(j, b) == b->codeSum) continue;
        bad++;
        if (logged < 64)
        {
            logged++;
            CX_WARN("[jit] stale block: pc %08X phys %08X, %u insns (%u first, %u more ranges), code lines %u %u; now %08X %08X %08X %08X",
                    b->pc, b->phys, b->insns, b->firstInsns, b->nSeg, j->codeMap[b->phys >> 5],
                    j->codeMap[(b->phys + b->firstInsns * 4 - 1) >> 5], cx_load_be32(j->sys->bus.ram + b->phys),
                    cx_load_be32(j->sys->bus.ram + b->phys + 4), cx_load_be32(j->sys->bus.ram + b->phys + 8),
                    cx_load_be32(j->sys->bus.ram + b->phys + 12));
        }
        b->codeSum = block_sum(j, b);
    }
    return bad;
}

static void seg_refs_add(CxJit *j, CxJitBlock *b)
{
    u32 k;
    for (k = 0; k < b->nSeg; k++)
    {
        u32 p = b->segPhys[k] >> 12, r;
        CxJitSegRef *ref;
        if (j->srcWords)
        {
            for (r = j->segHead[p]; r; r = j->segRefs[r - 1].next)
                if (j->segRefs[r - 1].block == b) break;
            if (r) continue;
        }
        if (j->segFree)
        {
            r = j->segFree;
            j->segFree = j->segRefs[r - 1].next;
        }
        else if (j->segRefCount < j->segRefCap) r = ++j->segRefCount;
        else continue;
        ref = &j->segRefs[r - 1];
        ref->block = b;
        ref->next = j->segHead[p];
        j->segHead[p] = r;
    }
}

void cx_jit_add_block(CxJit *j, CxJitBlock *b)
{
    u32 h = hash_of(b->pc), page = b->phys >> 12;
    b->valid = 1;
    b->codeSum = block_sum(j, b);
    if (j->codeDiag) diag_add(j, b);
    b->hashNext = j->hash[h];
    j->hash[h] = b;
    b->pageNext = j->pageHead[page];
    j->pageHead[page] = b;
    b->wordsAt = 0xFFFFFFFFu;
    if (j->srcWords && !b->special && !b->idle)
    {
        u32 n = b->firstInsns, k;
        for (k = 0; k < b->nSeg; k++) n += b->segInsns[k];
        if (j->srcUsed + n <= j->srcCap)
        {
            const u8 *ram = j->sys->bus.ram;
            u8 *w = j->srcWords + 4 * (size_t)j->srcUsed;
            b->wordsAt = j->srcUsed;
            memcpy(w, ram + b->phys, 4 * b->firstInsns);
            w += 4 * b->firstInsns;
            for (k = 0; k < b->nSeg; k++)
            {
                memcpy(w, ram + b->segPhys[k], 4 * b->segInsns[k]);
                w += 4 * b->segInsns[k];
            }
            j->srcUsed += n;
        }
    }
    seg_refs_add(j, b);
    code_map(j, b, +1);
}

int cx_jit_revive_setup(CxJit *j)
{
    if (!j->revive || j->srcWords) return 0;
    j->srcCap = 3u << 19;
    j->srcWords = (u8 *)cx_big_alloc(4 * (size_t)j->srcCap);
    j->srcUsed = 0;
    if (!j->srcWords)
    {
        j->srcCap = 0;
        return -1;
    }
    return 0;
}

static CxJitBlock *block_revive(CxJit *j, CxGekko *c, u32 pc, u32 phys, u32 fpVar)
{
    CxJitBlock **head = &j->hash[hash_of(pc)], **link, *b;
    const u8 *ram = j->sys->bus.ram;
    u32 tries = 0;
    for (link = head; (b = *link) != NULL; link = &b->hashNext)
    {
        u32 segPhys[CX_JIT_MAX_SEG - 1], k, at;
        int moved;
        if (b->valid || b->pc != pc || b->fpAssumed != fpVar || b->noRevive || b->wordsAt == 0xFFFFFFFFu) continue;
        if (++tries > 8) break;
        at = b->wordsAt;
        if (memcmp(ram + phys, j->srcWords + 4 * (size_t)at, 4 * b->firstInsns))
        {
            j->stats.reviveMiss++;
            continue;
        }
        at += b->firstInsns;
        moved = b->phys != phys;
        for (k = 0; k < b->nSeg; k++)
        {
            u32 ph;
            if (cx_gekko_translate(c, b->segPc[k], 0, 0, &ph) || !cx_jit_code_ram(ph)) break;
            if (memcmp(ram + ph, j->srcWords + 4 * (size_t)at, 4 * b->segInsns[k])) break;
            if (ph != b->segPhys[k]) moved = 1;
            segPhys[k] = ph;
            at += b->segInsns[k];
        }
        if (k < b->nSeg)
        {
            j->stats.reviveMiss++;
            continue;
        }
        b->phys = phys;
        for (k = 0; k < b->nSeg; k++) b->segPhys[k] = segPhys[k];
        b->valid = 1;
        b->gen = 0xFFFFFFFFu;
        b->pageNext = j->pageHead[phys >> 12];
        j->pageHead[phys >> 12] = b;
        seg_refs_add(j, b);
        code_map(j, b, +1);
        if (link != head)
        {
            *link = b->hashNext;
            b->hashNext = *head;
            *head = b;
        }
        j->stats.revived++;
        if (moved) j->stats.revivedMoved++;
        return b;
    }
    return NULL;
}

int cx_jit_block_at(CxJit *j, u32 pc, u32 phys)
{
    const CxJitBlock *b;
    if (j->codeMap && phys < g_cxRamAlloc && !j->codeMap[phys >> 5]) return 0;
    for (b = j->hash[hash_of(pc)]; b; b = b->hashNext)
        if (b->valid && b->pc == pc && b->phys == phys)
        {
            if (j->checkStores != 1)
            {
                int stale = block_stale(j, b);
                if (stale == 1) j->staleSeen = pc | 1;
                if (stale) return 0;
            }
            return 1;
        }
    return 0;
}

static CxJitBlock *lookup(CxJit *j, u32 pc, u32 phys, u32 fpVar)
{
    CxJitBlock **head = &j->hash[hash_of(pc)], **link, *b;
    for (link = head; (b = *link) != NULL; link = &b->hashNext)
        if (b->valid && b->pc == pc && b->phys == phys && b->fpAssumed == fpVar)
        {
            if (link != head)
            {
                *link = b->hashNext;
                b->hashNext = *head;
                *head = b;
            }
            return b;
        }
    return NULL;
}

static void build_fast_pages(CxJit *j, u32 *table, int dr)
{
    CxGekko *c = &j->sys->cpu;
    u32 i;
    for (i = 0; i < FAST_PAGES; i++)
    {
        u32 phys, e = 0;
        if (dr)
        {
            u32 bat = c->dbat[i];
            phys = (bat & CX_BAT_VALID) ? bat & ~((1u << CX_BAT_SHIFT) - 1) : 0xFFFFFFFFu;
        }
        else
            phys = i << CX_BAT_SHIFT;
        if (phys < CX_RAM_ALLOC) e = phys | 1;
        else if (g_cxWii && phys >= CX_MEM2_BASE && phys - CX_MEM2_BASE < CX_MEM2_SIZE) e = phys | 1;
        else if (phys == 0xE0000000u) e = (u32)(j->sys->bus.l1 - j->sys->bus.ram) | 1;
        table[i] = e;
    }
}

int cx_jit_r1_pinned(const CxJit *j)
{
    u32 k;
    for (k = 0; k < sizeof(j->pin) / sizeof(j->pin[0]); k++)
        if (((j->pinMask >> k) & 1) && j->pin[k] == 1) return 1;
    return 0;
}

int cx_jit_std_map(CxJit *j)
{
    CxGekko *c = &j->sys->cpu;
    u32 i;
    if (j->stdMapGen == c->batGen + 1) return j->stdMap;
    j->stdMap = 1;
    for (i = 0; i < (CX_RAM_SIZE >> CX_BAT_SHIFT) && j->stdMap; i++)
    {
        u32 e8 = c->dbat[(0x80000000u >> CX_BAT_SHIFT) + i], ec = c->dbat[(0xC0000000u >> CX_BAT_SHIFT) + i];
        u32 phys = i << CX_BAT_SHIFT, mask = ~((1u << CX_BAT_SHIFT) - 1);
        if (!(e8 & CX_BAT_VALID) || (e8 & mask) != phys || !(ec & CX_BAT_VALID) || (ec & mask) != phys) j->stdMap = 0;
    }
    j->stdMapGen = c->batGen + 1;
    return j->stdMap;
}

static u64 now(const CxJit *j) { return j->clock ? j->clock() : 0; }

static u64 block_end(const CxJit *j, u32 done)
{
    const CxJitBlock *b = j->cur;
    u32 at = j->curIndex + done;
    if (!b) return 0;
    return j->sys->cpu.cycles + (at < b->insns ? b->insns - at : 0);
}

static int helper_body(CxJit *j, u32 pc);

int cx_jit_hle_thp(CxJit *j, u32 pc, u32 index)
{
    (void)pc;
    j->curIndex = index;
    j->sys->cpu.pc = pc;
    return cx_thp_call(j->sys);
}

int cx_jit_hle_thp_old(CxJit *j, u32 pc, u32 index)
{
    j->curIndex = index;
    j->sys->cpu.pc = pc;
    return cx_thp_old_call(j->sys);
}

int cx_jit_hle_yield(CxJit *j, u32 pc, u32 index)
{
    CxGekko *c = &j->sys->cpu;
    const u8 *ram = j->sys->bus.ram;
    u32 r13 = c->gpr[13], cur, prio, bits, hi, a;
    (void)pc;
    j->curIndex = index;
    if (!g_cxYieldIdle && !j->yieldAuto) return 0;
    cur = cx_load_be32(ram + 0xE4);
    if ((cur & 0xFE000000u) != 0x80000000u || (cur & 0x01FFFFFFu) + 0x2D4 > CX_RAM_SIZE) return 0;
    cur &= 0x01FFFFFFu;
    if (cx_load_be16(ram + cur + 0x2C8) != 2) return 0;
    prio = cx_load_be32(ram + cur + 0x2D0);
    a = r13 + (u32)j->yieldLockOff;
    if ((a & 0xFE000000u) != 0x80000000u || (a & 0x01FFFFFFu) + 4 > CX_RAM_SIZE) return 0;
    if ((s32)cx_load_be32(ram + (a & 0x01FFFFFFu)) > 0) return 0;
    a = r13 + (u32)j->yieldBitsOff;
    if ((a & 0xFE000000u) != 0x80000000u || (a & 0x01FFFFFFu) + 4 > CX_RAM_SIZE) return 0;
    bits = cx_load_be32(ram + (a & 0x01FFFFFFu));
    for (hi = 0; hi < 32 && !(bits & (0x80000000u >> hi)); hi++) {}
    {
        u32 k, slot = 0, p, t, n, waiting = 1;
        u64 now = c->sched.next;
        for (k = 0; k < 8; k++)
        {
            if (j->yieldThread[k] == cur || j->yieldNext[k] != now) { slot = k; break; }
            slot = (k + 1) & 7;
        }
        j->yieldThread[slot] = cur;
        j->yieldNext[slot] = now;
        for (p = hi; p <= prio && p < 32 && waiting; p++)
        {
            if (!(bits & (0x80000000u >> p))) continue;
            a = j->yieldQueues + 8 * p;
            if ((a & 0xFE000000u) != 0x80000000u || (a & 0x01FFFFFFu) + 8 > CX_RAM_SIZE) return 0;
            t = cx_load_be32(ram + (a & 0x01FFFFFFu));
            for (n = 0; t && n < 8; n++)
            {
                if ((t & 0xFE000000u) != 0x80000000u || (t & 0x01FFFFFFu) + 0x2E8 > CX_RAM_SIZE) return 0;
                for (k = 0; k < 8 && !(j->yieldThread[k] == (t & 0x01FFFFFFu) && j->yieldNext[k] == now); k++) {}
                if (k == 8) { waiting = 0; break; }
                t = cx_load_be32(ram + (t & 0x01FFFFFFu) + 0x2E0);
            }
            if (t) waiting = 0;
        }
        if (!waiting) return 0;
    }
    if (g_cxYieldIdle != 1)
    {
        int spin = c->cycles - j->yieldLast < (u64)j->yieldGap + (j->stats.pollChargeCycles - j->yieldLastCharge);
        j->yieldLast = c->cycles;
        j->yieldLastCharge = j->stats.pollChargeCycles;
        if (!spin) return 0;
        if (!g_cxYieldIdle)
        {
            j->stats.yieldIdleSeen++;
            if (c->cycles - j->yieldAutoFrom > cx_hz() / 4 || c->cycles < j->yieldAutoFrom)
            {
                j->yieldAutoFrom = c->cycles;
                j->yieldAutoN = 0;
            }
            if (++j->yieldAutoN < 20000) return 0;
            g_cxYieldIdle = 2;
            CX_WARN("[doctor] thread yields with nobody else ready: %u in a quarter of a second (OSYieldThread at %08X): they "
                    "wait for the next event from now on (yieldauto=0 turns this off)", j->yieldAutoN, pc);
        }
    }
    c->pc = c->npc = c->lr;
    c->cycles += 40;
    if (c->sched.next > c->cycles)
    {
        j->stats.yieldSkips++;
        j->stats.yieldCycles += c->sched.next - c->cycles;
        c->cycles = c->sched.next;
    }
    j->yieldLast = c->cycles;
    j->yieldLastCharge = j->stats.pollChargeCycles;
    return 1;
}

u32 g_cxWatchPc;

int cx_jit_watch(CxJit *j, u32 pc, u32 index)
{
    static u32 s_n;
    CxGekko *c = &j->sys->cpu;
    j->curIndex = index;
    if (s_n < 16)
    {
        u32 ctx = c->gpr[4], o = ctx & 0x1FFFFFFFu, s0 = 0, s1 = 0;
        s_n++;
        if ((ctx >> 28) >= 8 && cx_bus_ram_range(o, 0x1A0))
        {
            s0 = cx_load_be32(j->sys->bus.ram + o + 0x198);
            s1 = cx_load_be32(j->sys->bus.ram + o + 0x19C);
        }
        CX_WARN("[watch] %08X: r3 %08X r4 %08X r5 %08X r6 %08X lr %08X srr0 %08X srr1 %08X (r4+0x198: %08X %08X)", pc, c->gpr[3],
                c->gpr[4], c->gpr[5], c->gpr[6], c->lr, c->spr[CX_SPR_SRR0], c->spr[CX_SPR_SRR1], s0, s1);
        {
            u32 r;
            for (r = 3; r <= 5; r++)
            {
                u32 a2 = c->gpr[r] & 0x1FFFFFFFu, k;
                char str[100];
                if ((c->gpr[r] >> 28) < 8 || !cx_bus_ram_range(a2, sizeof(str))) continue;
                for (k = 0; k < sizeof(str) - 1; k++)
                {
                    u8 ch = j->sys->bus.ram[a2 + k];
                    if (!ch) break;
                    str[k] = (ch >= 32 && ch < 127) ? (char)ch : '.';
                }
                str[k] = 0;
                if (k >= 4) CX_WARN("[watch]   r%u -> \"%s\"", r, str);
            }
        }
    }
    return 0;
}

int cx_jit_hle_wait(CxJit *j, u32 pc, u32 index)
{
    CxGekko *c = &j->sys->cpu;
    const CxWaitLoop *w;
    j->curIndex = index;
    for (w = g_cxWaitLoops; w && w->pc; w++)
    {
        u32 o, v;
        if (w->pc != pc) continue;
        if (!w->bytes)
        {
            u64 took = c->cycles - j->spinLast;
            int idle = j->spinPc == pc && took < w->spinMax && j->spinNext == c->sched.next;
            j->spinIdle = idle ? j->spinIdle + 1 : 0;
            j->spinPc = pc;
            if (took < 2000) j->stats.spinHist[0]++;
            else if (took < 4000) j->stats.spinHist[1]++;
            else if (took < 8000) j->stats.spinHist[2]++;
            else if (took < 16000) j->stats.spinHist[3]++;
            else if (took < 64000) j->stats.spinHist[4]++;
            else j->stats.spinHist[5]++;
            if (j->spinIdle >= 2 && c->sched.next > c->cycles)
            {
                u64 to = c->sched.next;
                if (w->spinStep && to - c->cycles > w->spinStep) to = c->cycles + w->spinStep;
                j->stats.waitSkips++;
                j->stats.waitCycles += to - c->cycles;
                c->cycles = to;
            }
            j->spinLast = c->cycles;
            j->spinNext = c->sched.next;
            return 0;
        }
        o = w->flag & 0x01FFFFFFu;
        if ((w->flag & 0xFE000000u) != 0x80000000u || o + w->bytes > CX_RAM_SIZE) return 0;
        v = w->bytes == 1 ? j->sys->bus.ram[o] : w->bytes == 2 ? cx_load_be16(j->sys->bus.ram + o) : cx_load_be32(j->sys->bus.ram + o);
        if (v != w->idle) return 0;
        if (c->sched.next > c->cycles)
        {
            j->stats.waitSkips++;
            j->stats.waitCycles += c->sched.next - c->cycles;
            c->cycles = c->sched.next;
            if (w->leave && g_cxWaitLoopForce != 2)
            {
                j->stats.waitLeaves++;
                c->pc = c->npc = pc;
                return 1;
            }
        }
        return 0;
    }
    return 0;
}

static u8 *memcpy_host(CxSystem *s, u32 ea, u32 n, s32 *ramOff)
{
    u32 o = ea & 0x3FFFFFFFu;
    if ((ea >> 30) < 2) return NULL;
    if ((ea >> 29) == 7)
    {
        o = ea - 0xE0000000u;
        if (o >= CX_L1_SIZE || n > CX_L1_SIZE - o) return NULL;
        *ramOff = -1;
        return s->bus.l1 + o;
    }
    if (o >= CX_RAM_SIZE || n > CX_RAM_SIZE - o) return NULL;
    *ramOff = (s32)o;
    return s->bus.ram + o;
}

int g_cxMemcpyLog;

static u8 *memcpy_page(CxJit *j, u32 ea, u32 len, int write)
{
    u32 phys, k, e;
    e = g_cxVmTab && &j->sys->cpu == g_cxVmOwner ? g_cxVmTab[ea >> 12] : 0;
    if (e && (!write || (e & 1))) phys = (e & ~0xFFFu) | (ea & 0xFFF);
    else if (cx_gekko_translate(&j->sys->cpu, ea, 1, write, &phys)) return NULL;
    if (phys >= CX_RAM_SIZE || len > CX_RAM_SIZE - phys) return NULL;
    if (write && j->codeMap)
        for (k = phys >> 5; k <= (phys + len - 1) >> 5; k++)
            if (j->codeMap[k]) return NULL;
    return j->sys->bus.ram + phys;
}

static int memcpy_vm(CxJit *j, u32 dst, u32 src, u32 n, int forward, u32 *last)
{
    u32 pass, done;
    if (!(j->sys->cpu.msr & CX_MSR_DR) || (dst - src < n) || (src - dst < n)) return 0;
    for (pass = 0; pass < 2; pass++)
        for (done = 0; done < n;)
        {
            u32 d = dst + done, s = src + done, len = n - done;
            u8 *hd, *hs;
            if (len > 0x1000 - (d & 0xFFF)) len = 0x1000 - (d & 0xFFF);
            if (len > 0x1000 - (s & 0xFFF)) len = 0x1000 - (s & 0xFFF);
            hd = memcpy_page(j, d, len, 1);
            hs = memcpy_page(j, s, len, 0);
            if (!hd || !hs) return 0;
            if (pass)
            {
                memcpy(hd, hs, len);
                if (forward && done + len == n) *last = hd[len - 1];
                if (!forward && !done) *last = hd[0];
            }
            done += len;
        }
    return 1;
}

int cx_jit_hle_memcpy(CxJit *j, u32 pc, u32 index)
{
    CxGekko *c = &j->sys->cpu;
    u32 dst = c->gpr[3], src = c->gpr[4], n = c->gpr[5], k, last = 0;
    s32 dOff = 0, sOff = 0;
    u8 *d, *sp;
    (void)pc;
    j->curIndex = index;
    if (!n)
    {
        j->stats.memcpyGuest++;
        return 0;
    }
    if ((d = memcpy_host(j->sys, dst, n, &dOff)) != NULL && (sp = memcpy_host(j->sys, src, n, &sOff)) != NULL)
    {
        if (j->codeMap && dOff >= 0)
            for (k = (u32)dOff >> 5; k <= ((u32)dOff + n - 1) >> 5; k++)
                if (j->codeMap[k])
                {
                    j->stats.memcpyCode++;
                    return 0;
                }
        memmove(d, sp, n);
        if (dOff >= 0) cx_bus_mark(&j->sys->bus, (u32)dOff, n);
        last = src >= dst ? d[n - 1] : d[0];
    }
    else if (!memcpy_vm(j, dst, src, n, src >= dst, &last))
    {
        if (g_cxMemcpyLog > 0)
        {
            g_cxMemcpyLog--;
            CX_INFO("[memcpy] left to the guest: dst %08X src %08X n %u", dst, src, n);
        }
        j->stats.memcpyGuest++;
        return 0;
    }
    else j->stats.memcpyVm++;
    if (src >= dst)
    {
        c->gpr[4] = src + n - 1;
        c->gpr[6] = dst + n - 1;
    }
    else
    {
        c->gpr[4] = src;
        c->gpr[6] = dst;
    }
    c->gpr[0] = last;
    c->gpr[5] = 0;
    c->xer |= 0x20000000u;
    c->cr = (c->cr & 0x0FFFFFFFu) | 0x20000000u | ((c->xer >> 3) & 0x10000000u);
    c->pc = c->npc = c->lr;
    c->cycles += 8 + 4 * (u64)n;
    j->stats.memcpyCalls++;
    j->stats.memcpyBytes += n;
    return 1;
}

int cx_jit_hle_sqrt(CxJit *j, u32 pc, u32 index)
{
    CxGekko *c = &j->sys->cpu;
    u64 b = c->ps0[1];
    double x, r;
    (void)pc;
    j->curIndex = index;
    if ((c->fpscr & 3) || (b >> 63) || !(b << 1) || ((b >> 52) & 0x7FF) == 0x7FF) return 0;
    memcpy(&x, &b, 8);
    r = sqrt(x);
    memcpy(&c->ps0[1], &r, 8);
    c->pc = c->npc = c->lr;
    c->cycles += 400;
    j->stats.sqrtCalls++;
    return 1;
}

static int hle_div64(CxJit *j, u32 index, int kind)
{
    j->curIndex = index;
    if (!cx_div64_run(&j->sys->cpu, kind)) return 0;
    j->stats.div64Calls++;
    return 1;
}
int cx_jit_hle_div2u(CxJit *j, u32 pc, u32 index) { (void)pc; return hle_div64(j, index, 1); }
int cx_jit_hle_div2i(CxJit *j, u32 pc, u32 index) { (void)pc; return hle_div64(j, index, 2); }
int cx_jit_hle_mod2u(CxJit *j, u32 pc, u32 index) { (void)pc; return hle_div64(j, index, 3); }
int cx_jit_hle_mod2i(CxJit *j, u32 pc, u32 index) { (void)pc; return hle_div64(j, index, 4); }

int cx_jit_hle_axfx(CxJit *j, u32 pc, u32 index)
{
    j->curIndex = index;
    if (pc - 0x80000000u > (u32)CX_RAM_SIZE - 4 * 329 || !cx_axfx_reverb_run(&j->sys->cpu, j->sys->bus.ram + (pc - 0x80000000u)))
    {
        j->stats.nativeLoopRefused++;
        return 0;
    }
    j->stats.nativeLoops++;
    j->stats.nativeLoopIters += 96;
    return 1;
}

static const u32 s_tgJudgeFilter[13] = {
    0x9421FFF0u, 0x7C0802A6u, 0x90010014u, 0x7C852378u, 0x8063000Cu, 0x80840004u, 0x81850000u, 0x7D8903A6u,
    0x4E800421u, 0x80010014u, 0x7C0803A6u, 0x38210010u, 0x4E800020u,
};
static const u32 s_judgeById[6] = { 0x80A30004u, 0x80040000u, 0x7C050040u, 0x4D820020u, 0x38600000u, 0x4E800020u };
static const u32 s_judgeByName[6] = { 0xA8A30008u, 0xA8040000u, 0x7C050000u, 0x4D820020u, 0x38600000u, 0x4E800020u };

#define ND_OK(a, n) (!((a) & 3) && (a) >= 0x80000000u && (a) - 0x80000000u <= (u32)CX_RAM_SIZE - (n))

static int nd_code(const u8 *ram, u32 a, const u32 *w, u32 n)
{
    u32 k;
    if (!ND_OK(a, n * 4)) return 0;
    for (k = 0; k < n; k++)
        if (cx_load_be32(ram + (a - 0x80000000u) + 4 * k) != w[k]) return 0;
    return 1;
}

u32 g_cxSkipFn[4], g_cxSkipEvery = 1;
void (*g_cxJitLock)(CxJit *j, int on);

int cx_jit_hle_core2(CxJit *j, u32 pc, u32 index)
{
    j->curIndex = index;
    return cx_core2_hook(&j->sys->cpu, pc);
}

int cx_jit_hle_split(CxJit *j, u32 pc, u32 index)
{
    j->curIndex = index;
    return cx_split_hook(&j->sys->cpu, pc);
}

int cx_jit_hle_skipfn(CxJit *j, u32 pc, u32 index)
{
    CxGekko *c = &j->sys->cpu;
    static u32 n;
    (void)pc;
    j->curIndex = index;
    if (g_cxSkipEvery > 1 && !(++n % g_cxSkipEvery)) return 0;
    c->pc = c->npc = c->lr;
    c->cycles += 4;
    return 1;
}

#if defined(_XBOX)
#include <ppcintrinsics.h>
static u64 pm_ticks(void) { return __mftb(); }
#else
static u64 pm_ticks(void) { return 0; }
#endif
u32 g_cxPhasePc[CX_PHASE_MAX], g_cxPhaseN;
u8 g_cxPhaseKind[CX_PHASE_MAX];
u64 g_cxPhaseStat[CX_PHASE_MAX][3];
static u64 s_pmT, s_pmC, s_pmSpanT, s_pmSpanC, s_pmOutT, s_pmOutC;
static int s_pmCur = -1, s_pmSpan = -1;

void cx_jit_phasemark_set(const char *list)
{
    const char *q = list;
    g_cxPhaseN = 0;
    s_pmCur = s_pmSpan = -1;
    memset(g_cxPhaseStat, 0, sizeof(g_cxPhaseStat));
    while (q && *q && g_cxPhaseN < CX_PHASE_MAX)
    {
        u8 kind = 0;
        if (*q == '+') { kind = 1; q++; }
        else if (*q == '-') { kind = 2; q++; }
        g_cxPhasePc[g_cxPhaseN] = (u32)strtoul(q, NULL, 16);
        g_cxPhaseKind[g_cxPhaseN] = kind;
        if (g_cxPhasePc[g_cxPhaseN]) g_cxPhaseN++;
        q = strchr(q, ',');
        if (q) q++;
    }
}

int cx_jit_phasemark_pc(u32 pc)
{
    u32 k;
    for (k = 0; k < g_cxPhaseN; k++)
        if (g_cxPhasePc[k] == pc) return 1;
    return 0;
}

int cx_jit_hle_phasemark(CxJit *j, u32 pc, u32 index)
{
    CxGekko *c = &j->sys->cpu;
    u64 t = pm_ticks(), cy = c->cycles;
    u32 k;
    j->curIndex = index;
    for (k = 0; k < g_cxPhaseN && g_cxPhasePc[k] != pc; k++) {}
    if (k == g_cxPhaseN) return 0;
    if (g_cxPhaseKind[k] == 1)
    {
        s_pmSpan = (int)k;
        s_pmSpanT = t;
        s_pmSpanC = cy;
        return 0;
    }
    if (g_cxPhaseKind[k] == 2)
    {
        g_cxPhaseStat[k][0]++;
        if (s_pmSpan >= 0)
        {
            g_cxPhaseStat[s_pmSpan][0]++;
            g_cxPhaseStat[s_pmSpan][1] += t - s_pmSpanT;
            g_cxPhaseStat[s_pmSpan][2] += cy - s_pmSpanC;
            s_pmOutT += t - s_pmSpanT;
            s_pmOutC += cy - s_pmSpanC;
            s_pmSpan = -1;
        }
        return 0;
    }
    if (s_pmCur >= 0)
    {
        g_cxPhaseStat[s_pmCur][0]++;
        g_cxPhaseStat[s_pmCur][1] += t - s_pmT - s_pmOutT;
        g_cxPhaseStat[s_pmCur][2] += cy - s_pmC - s_pmOutC;
    }
    s_pmCur = (int)k;
    s_pmT = t;
    s_pmC = cy;
    s_pmOutT = s_pmOutC = 0;
    return 0;
}

static void draw_filled(CxJit *j, u32 pc)
{
    u32 i, at, a = j->sys->cpu.gpr[3] - 0x80000000u;
    for (i = 0; i < 4 && g_cxDrawFill[i]; i++)
        if (pc == g_cxDrawFillPc[i])
        {
            at = g_cxDrawFill[i][0] >> 16;
            if (!at) j->drawHold = 1;
            else if (a < CX_RAM_SIZE - 0x10000) j->drawAsk = a + at;
        }
}

static void draw_asked(CxJit *j)
{
    if (j->drawAsk && j->sys->bus.ram[j->drawAsk]) j->drawHold = 1;
    j->drawAsk = 0;
}

static int draw_left_out(CxJit *j)
{
    if (g_cxFrameSkip <= 0 && g_cxSkipMax > 0)
    {
        j->stats.drawSteps++;
        if (!g_cxSkipLate || j->drawSkipCount >= (u32)g_cxSkipMax || j->drawnRow < (u32)g_cxSkipGap)
        {
            j->drawSkipCount = 0;
            j->drawnRow++;
            return 0;
        }
        j->drawSkipCount++;
        j->drawnRow = 0;
        return 1;
    }
    return g_cxFrameSkip > 0 && ++j->drawSkipCount % (u32)(g_cxFrameSkip + 1) != 0;
}

int cx_jit_hle_drawskip(CxJit *j, u32 pc, u32 index)
{
    CxGekko *c = &j->sys->cpu;
    u32 said;
    j->curIndex = index;
    if (g_cxDrawSpan[3] && pc == g_cxDrawSpan[3])
    {
        if (!j->spanNext) return 0;
        j->spanNext = 0;
        if (g_cxDrawSpan[2])
        {
            c->pc = c->npc = g_cxDrawSpan[4];
            c->cycles += 20;
            return 1;
        }
        if (j->sys->gpu.ring) cx_gpu_ring_special(j->sys, CX_RING_DROPXFB, 1u << g_cxDrawSpan[2]);
        else g_cxGxDropXfb |= (int)(1u << g_cxDrawSpan[2]);
        c->pc = c->npc = g_cxDrawSpan[4];
        c->cycles += 20;
        return 1;
    }
    said = j->prepNext;
    j->prepNext = 0;
    draw_asked(j);
    if (j->drawHold)
    {
        j->drawHold = 0;
        j->drawSkipCount = 0;
        return 0;
    }
    j->spanNext = 0;
    if (g_cxDrawSpan[2] && g_cxDrawSpan[3])
    {
        u32 w = g_cxDrawSpan[4] + 4 - 0x80000000u, a;
        if (w < CX_RAM_SIZE - 4 && (cx_load_be32(j->sys->bus.ram + w) >> 16) == 0xA80Du)
        {
            a = c->gpr[13] + (u32)(s32)(s16)cx_load_be32(j->sys->bus.ram + w) - 0x80000000u;
            if (a < CX_RAM_SIZE - 2 && j->sys->bus.ram[a] == 0 && j->sys->bus.ram[a + 1] == 1) return 0;
        }
    }
    if (said ? said == 1 : !draw_left_out(j)) return 0;
    if (g_cxDrawSpan[3]) j->spanNext = 1;
    if (!g_cxDrawSpan[3] || g_cxDrawSpan[2])
    {
        u32 which = g_cxDrawSpan[0] && pc == g_cxDrawSpan[0] ? 1u << g_cxDrawSpan[2] : 1;
        if (j->sys->gpu.ring) cx_gpu_ring_special(j->sys, CX_RING_DROPXFB, which);
        else g_cxGxDropXfb |= (int)which;
    }
    if (g_cxDrawSpan[0] && pc == g_cxDrawSpan[0]) c->pc = c->npc = g_cxDrawSpan[1];
    else
    {
        c->gpr[3] = 1;
        c->pc = c->npc = c->lr;
    }
    c->cycles += 20;
    j->stats.drawSkips++;
    return 1;
}

int cx_jit_hle_drawhold(CxJit *j, u32 pc, u32 index)
{
    u32 a = j->sys->cpu.gpr[3] - 0x80000000u;
    const u8 *o = j->sys->bus.ram + a;
    (void)pc;
    j->curIndex = index;
    if (a < CX_RAM_SIZE - 0x40 && cx_load_be32(o + 0x30) && cx_load_be32(o + 0x20) < cx_load_be32(o + 0x2C)) j->drawHold = 1;
    return 0;
}

int cx_jit_hle_drawprep(CxJit *j, u32 pc, u32 index)
{
    CxGekko *c = &j->sys->cpu;
    u8 *ram = j->sys->bus.ram;
    const u32 *at = g_cxDrawPrep[5];
    u32 k, n, m, a, x;
    j->curIndex = index;
    if (pc == j->prepAt[0])
    {
        draw_asked(j);
        if (j->drawHold || (g_cxFrameSkip <= 0 && g_cxSkipMax <= 0)) j->prepNext = 0;
        else j->prepNext = draw_left_out(j) ? 2 : 1;
        return 0;
    }
    if (j->prepNext != 2 || j->drawHold) return 0;
    if (pc == j->prepAt[2])
    {
        m = c->gpr[3] - 0x80000000u;
        a = c->gpr[31] - 0x80000000u;
        if (m >= CX_RAM_SIZE - 0x40 || a >= CX_RAM_SIZE - 0x100 || ((m | a) & 3)) return 0;
        if (cx_load_be32(ram + a + at[0]) != c->gpr[3] || cx_load_be32(ram + a + at[1])) return 0;
        x = cx_load_be32(ram + a + at[2]);
        if (x)
        {
            x -= 0x80000000u;
            if (x >= CX_RAM_SIZE - 0x10) return 0;
            n = cx_load_be32(ram + x);
            x = cx_load_be32(ram + x + 8) - 0x80000000u;
            if (n > 64 || (n && x >= CX_RAM_SIZE - 64 * 4)) return 0;
            for (k = 0; k < n; k++)
            {
                u32 s = cx_load_be32(ram + x + 4 * k) - 0x80000000u;
                if (s >= CX_RAM_SIZE - 0x24 || cx_load_be32(ram + s + at[3]) || cx_load_be32(ram + s + 0x1C) || ram[s + 0x20]) return 0;
            }
        }
        x = at[4] ? cx_load_be32(ram + m + 0x18) - 0x80000000u : CX_RAM_SIZE;
        if (x < CX_RAM_SIZE - 0x90) ram[x + 0x88] = ram[x + 0x89] = 0;
        for (k = 0; at[4] && k <= 0x10; k += 4)
        {
            x = cx_load_be32(ram + m + k) - 0x80000000u;
            if (x < CX_RAM_SIZE - 0x24) ram[x + 0x20] = 0;
        }
    }
    c->pc = c->npc = c->lr;
    c->cycles += 20;
    j->stats.drawPreps++;
    return 1;
}

int cx_jit_hle_drawfill(CxJit *j, u32 pc, u32 index)
{
    j->curIndex = index;
    draw_filled(j, pc);
    j->stats.drawFills++;
    return 0;
}

static u8 *step_state(CxJit *j, u32 fn)
{
    const u8 *w = j->sys->bus.ram + (fn - 0x80000000u);
    u32 a = (cx_load_be32(w + 28) << 16) + (u32)(s32)(s16)cx_load_be32(w + 32);
    return a >= 0x80003000u && a < 0x80000000u + CX_RAM_SIZE - 0x100 ? j->sys->bus.ram + (a - 0x80000000u) : NULL;
}

int cx_jit_hle_stepskip(CxJit *j, u32 pc, u32 index)
{
    u8 *st = step_state(j, pc - g_cxDrawStep);
    int skip = 0;
    j->curIndex = index;
    j->stepSkipped = 0;
    if (st && !st[0x58])
    {
        if (g_cxFrameSkip > 0) skip = ++j->drawSkipCount % (u32)(g_cxFrameSkip + 1) != 0;
        else if (g_cxStepSkip > 0)
        {
            j->drawSkipCount = (j->drawSkipCount & 7) + (u32)g_cxStepSkip;
            skip = j->drawSkipCount >= 8;
        }
    }
    if (skip)
    {
        st[0x58] = 1;
        j->stepSkipped = 1;
        j->stats.drawSkips++;
    }
    return 0;
}

int cx_jit_hle_stepwait(CxJit *j, u32 pc, u32 index)
{
    u8 *st = step_state(j, pc);
    j->curIndex = index;
    if (j->stepSkipped && st && st[0x58] == 1)
    {
        st[0x58] = 0;
        cx_store_be32(st + 0x40, cx_load_be32(st + 0x40) ^ 1);
    }
    j->stepSkipped = 0;
    return 0;
}

int cx_jit_hle_ndjudge(CxJit *j, u32 pc, u32 index)
{
    CxGekko *c = &j->sys->cpu;
    const u8 *ram = j->sys->bus.ram;
    u32 node = c->gpr[3], fn = c->gpr[4], filter = c->gpr[5], judge, data, want = 0, n = 0, found = 0, id = 0;
    int byName, skipped = 0;
    u32 slot = 8;
    (void)pc;
    j->curIndex = index;
    if (!nd_code(ram, fn, s_tgJudgeFilter, 13) || !ND_OK(filter, 8)) return 0;
    judge = cx_load_be32(ram + (filter - 0x80000000u));
    data = cx_load_be32(ram + (filter - 0x80000000u) + 4);
    if (!ND_OK(data, 4)) return 0;
    if (nd_code(ram, judge, s_judgeById, 6)) byName = 0, want = cx_load_be32(ram + (data - 0x80000000u));
    else if (nd_code(ram, judge, s_judgeByName, 6)) byName = 1, want = (u32)(s32)(s16)cx_load_be16(ram + (data - 0x80000000u));
    else return 0;
    if (g_cxSearchNone && !byName && want == 0xFFFFFFFFu && node)
    {
        for (slot = 0; slot < 8 && j->ndHead[slot] != node; slot++) {}
        if (slot < 8 && (++j->ndUses[slot] & 255))
        {
            n = j->ndCount[slot];
            id = 0;
            node = 0;
            skipped = 1;
            j->stats.ndJudgeSkips++;
        }
    }
    while (node)
    {
        u32 next, proc;
        if (!ND_OK(node, 16) || n > 65535) return 0;
        next = cx_load_be32(ram + (node - 0x80000000u) + 8);
        proc = cx_load_be32(ram + (node - 0x80000000u) + 12);
        if (!ND_OK(proc, 12)) return 0;
        n++;
        id = byName ? (u32)(s32)(s16)cx_load_be16(ram + (proc - 0x80000000u) + 8) : cx_load_be32(ram + (proc - 0x80000000u) + 4);
        if (id == want)
        {
            found = proc;
            break;
        }
        node = next;
    }
    if (!skipped)
    {
        if (!found && !byName && want == 0xFFFFFFFFu && n)
        {
            if (slot >= 8) slot = j->ndNext++ & 7;
            j->ndHead[slot] = c->gpr[3];
            j->ndCount[slot] = n;
        }
        j->stats.ndJudgeNodes += n;
    }
    if (n)
    {
        c->gpr[4] = data;
        c->gpr[5] = id;
        c->gpr[12] = judge;
        c->ctr = judge;
    }
    c->gpr[0] = c->lr;
    c->gpr[11] = c->gpr[1];
    c->gpr[3] = found;
    c->cr = (c->cr & 0x0FFFFFFFu) | (found ? 0x40000000u : 0x20000000u) | ((c->xer >> 3) & 0x10000000u);
    c->pc = c->npc = c->lr;
    c->cycles += 12 + 30 * (u64)n;
    j->stats.ndJudgeCalls++;
    return 1;
}

int cx_jit_hle_flushloop(CxJit *j, u32 pc, u32 index)
{
    CxGekko *c = &j->sys->cpu;
    u32 phys, w0, w1, rb, n = c->ctr, ea, left;
    s32 step;
    j->curIndex = index;
    if (!n || n > (1u << 20) || c->cycles + 3 * (u64)n > c->sched.next) return 0;
    if (cx_gekko_translate(c, pc, 0, 0, &phys) || !cx_bus_is_ram(phys)) return 0;
    w0 = cx_load_be32(cx_ram(j->sys, phys));
    w1 = cx_load_be32(cx_ram(j->sys, phys + 4));
    rb = (w0 >> 11) & 31;
    step = (s32)(s16)(w1 & 0xFFFF);
    if (step <= 0) return 0;
    ea = c->gpr[rb];
    left = n * (u32)step;
    while (left)
    {
        u32 chunk = 0x1000 - (ea & 0xFFF), p;
        if (chunk > left) chunk = left;
        if (!cx_gekko_translate(c, ea, 1, 0, &p)) cx_bus_host_flush(&j->sys->bus, p, chunk);
        ea += chunk;
        left -= chunk;
    }
    c->gpr[rb] += n * (u32)step;
    c->ctr = 0;
    c->cycles += 3 * (u64)n;
    c->pc = c->npc = pc + 12;
    j->stats.flushLoops++;
    return 1;
}

static CX_INLINE u8 *mk_p(u8 *ram, u32 a) { return ram + (a & CX_RAM_MASK); }
static CX_INLINE float mk_lf(u8 *ram, u32 a) { u32 v = cx_load_be32(mk_p(ram, a)); float f; memcpy(&f, &v, 4); return f; }
static CX_INLINE void mk_sf(u8 *ram, u32 a, float f) { u32 v; memcpy(&v, &f, 4); cx_store_be32(mk_p(ram, a), v); }

int cx_jit_hle_mk5b564(CxJit *j, u32 pc, u32 index)
{
    CxGekko *c = &j->sys->cpu;
    u8 *ram = j->sys->bus.ram;
    u32 r3 = c->gpr[3], r5 = c->gpr[5], r6 = c->gpr[6], r7 = c->gpr[7], r2 = c->gpr[2];
    u32 a10, cnt1, cnt2, dstBase, table, list, v, k;
    float zero, sgn[2];
    u64 work = 0;
    (void)pc;
    j->curIndex = index;
    if ((r3 >> 30) != 2 || (r5 >> 30) != 2 || (c->gpr[4] >> 30) != 2) return 0;
    a10 = cx_load_be32(mk_p(ram, r3));
    cnt1 = cx_load_be16(mk_p(ram, r5 + 0x12));
    cnt2 = cx_load_be16(mk_p(ram, r5 + 0x10));
    dstBase = cx_load_be32(mk_p(ram, c->gpr[4] + 4));
    table = cx_load_be32(mk_p(ram, a10 + 0x18));
    list = cx_load_be32(mk_p(ram, r5 + 0x18));
    zero = mk_lf(ram, r2 - 0x79CC);
    sgn[0] = mk_lf(ram, r2 - 0x79D4);
    sgn[1] = mk_lf(ram, r2 - 0x79D0);
    for (v = 0; v < cnt1; v++)
    {
        u32 d = dstBase + cx_load_be16(mk_p(ram, list + 2 * v)) * 12;
        mk_sf(ram, d, zero);
        mk_sf(ram, d + 4, zero);
        mk_sf(ram, d + 8, zero);
    }
    for (v = 0; v < cnt1; v++)
    {
        u32 d = dstBase + cx_load_be16(mk_p(ram, list + 2 * v)) * 12;
        float x = mk_lf(ram, d), y = mk_lf(ram, d + 4), z = mk_lf(ram, d + 8);
        for (k = 0; k < cnt2; k++)
        {
            float w = mk_lf(ram, r7 + 4 * k);
            u32 packed = cx_load_be16(mk_p(ram, cx_load_be32(mk_p(ram, r6 + 12 * k + 4)) + 2 * v));
            u32 e = table + (packed & 0x1FFF) * 12;
            float px = (float)(mk_lf(ram, e) * sgn[(packed >> 15) & 1]);
            float py = (float)(mk_lf(ram, e + 4) * sgn[(packed >> 14) & 1]);
            float pz = (float)(mk_lf(ram, e + 8) * sgn[(packed >> 13) & 1]);
            x = (float)((double)px * w + x);
            y = (float)((double)py * w + y);
            z = (float)((double)pz * w + z);
        }
        mk_sf(ram, d, x);
        mk_sf(ram, d + 4, y);
        mk_sf(ram, d + 8, z);
        work += 16 + 43 * (u64)cnt2;
    }
    c->cycles += 30 + 9 * (u64)cnt1 + work;
    c->pc = c->npc = c->lr;
    return 1;
}

int cx_jit_helper(CxJit *j, u32 pc, u32 index)
{
    u64 t0;
    int r;
    j->curIndex = index;
    if (!j->clock) return helper_body(j, pc);
    t0 = j->clock();
    r = helper_body(j, pc);
    j->stats.ticksHelper += j->clock() - t0;
    return r;
}

static int helper_body(CxJit *j, u32 pc)
{
    CxGekko *c = &j->sys->cpu;
    u32 gen = c->batGen, dr = c->msr & CX_MSR_DR, fp = c->msr & CX_MSR_FP;
    cx_jit_gather_drain(j);
    j->stats.helperCalls++;
    j->helperUsed = 1;
    if (j->helperHist)
    {
        u32 phys, op;
        if (!cx_gekko_translate(c, pc, 0, 0, &phys))
        {
            op = cx_load_be32(cx_ram(j->sys, phys));
            j->helperHist[((op >> 26) << 10) | ((op >> 1) & 1023)]++;
            if ((op >> 26) == 31 && (((op >> 1) & 1023) == 467 || ((op >> 1) & 1023) == 339))
                j->helperHist[((((op >> 1) & 1023) == 339) << 10) | ((op >> 16) & 31) | (((op >> 11) & 31) << 5)]++;
            if (j->entryHist) j->helperPcHist[(pc >> 2) & 0xFFFF]++;
            {
                static u32 seen[8], nSeen;
                u32 q, o6 = op >> 26;
                if ((o6 == 33 || o6 == 35 || o6 == 41 || o6 == 43) && nSeen < 8)
                {
                    for (q = 0; q < nSeen && seen[q] != pc; q++) {}
                    if (q == nSeen)
                    {
                        seen[nSeen++] = pc;
                        CX_INFO("[jit] update load through the interpreter: pc %08X op %08X base %08X msr %04X fast entry %08X", pc, op,
                                c->gpr[(op >> 16) & 31], c->msr & 0xFFFF, j->fastPage[(c->gpr[(op >> 16) & 31] + (u32)(s32)(s16)op) >> 17]);
                    }
                }
            }
        }
    }
#if !defined(_XBOX)
    if (getenv("CX_HELPER_OPS"))
    {
        u32 phys2;
        if (!cx_gekko_translate(c, pc, 0, 0, &phys2)) fprintf(stderr, "HOP %08X %08X msr %08X\n", pc, cx_load_be32(cx_ram(j->sys, phys2)), c->msr);
    }
#endif
    c->pc = pc;
    cx_gekko_step(c);
    if (c->pc != pc + 4 || j->curInvalidated || c->sched.next < block_end(j, 1) || c->stop) return 1;
    if ((c->exceptions & (CX_EXC_EXTERNAL | CX_EXC_DECREMENTER | CX_EXC_PERFMON)) && (c->msr & CX_MSR_EE)) return 1;
    if (c->batGen != gen || (c->msr & CX_MSR_DR) != dr) return 1;
    if (j->fpCtx && (c->msr & CX_MSR_FP) != fp) return 1;
    if (!j->fpscrGuards && (c->fpscr & 0xFC) != j->fpscrAssumed) return 1;
    if (!j->lsqeGuards && (c->spr[CX_SPR_HID2] & 0x80000000u) != j->lsqeAssumed) return 1;
    if (j->hostCr0 && (c->xer & 0x80000000u)) return 1;
    return 0;
}

static const u32 s_ppcSyncHandler[7] = { 0x7D30FAA6u, 0x612A0008u, 0x7D50FBA6u, 0x4C00012Cu, 0x7C0004ACu,
                                          0x7D30FBA6u, 0x4C000064u };

int cx_jit_syscall_hle_ok(CxJit *j)
{
    u32 k;
    for (k = 0; k < 7; k++)
        if (cx_load_be32(j->sys->bus.ram + 0xC00 + 4 * k) != s_ppcSyncHandler[k]) return 0;
    return 1;
}

int g_cxScDrain = 1;
int cx_jit_syscall(CxJit *j, u32 pc, u32 index)
{
    CxGekko *c = &j->sys->cpu;
    const u32 m = 0x87C0FFFFu;
    u32 msr0 = c->msr, msr1, hid0 = c->spr[CX_SPR_HID0];
    if ((msr0 & CX_MSR_IP) || c->sched.next < c->cycles + 8 || !cx_jit_syscall_hle_ok(j)) return cx_jit_helper(j, pc, index);
    if (g_cxScDrain) cx_jit_gather_drain(j);
    j->stats.helperCalls++;
    j->helperUsed = 1;
    c->spr[CX_SPR_SRR0] = pc + 4;
    c->spr[CX_SPR_SRR1] = msr0 & m;
    msr1 = (msr0 & ~CX_MSR_LE) | ((msr0 & CX_MSR_ILE) ? CX_MSR_LE : 0);
    msr1 &= ~0x04EF36u;
    c->gpr[9] = hid0;
    c->gpr[10] = hid0 | 8;
    c->msr = ((msr1 & ~m) | (c->spr[CX_SPR_SRR1] & m)) & 0xFFFBFFFFu;
    c->cycles += 8;
    c->pc = c->npc = pc + 4;
    if (c->exceptions) cx_gekko_check_exceptions(c);
    return 1;
}

static int after_io_store(CxJit *j, u32 pc)
{
    CxGekko *c = &j->sys->cpu;
    if (c->exceptions)
    {
        c->pc = c->npc = pc + 4;
        cx_gekko_check_exceptions(c);
        if (c->pc != pc + 4) return 1;
    }
    if (j->curInvalidated || c->sched.next < block_end(j, 0) || c->stop)
    {
        c->pc = pc + 4;
        return 1;
    }
    return 0;
}

static void io_hist(CxJit *j, u32 addr, u64 dt);

u32 cx_jit_ctx(const CxJit *j, const CxGekko *c)
{
    (void)j;
    return (c->batGen << 3) | ((c->msr >> 11) & 4) | ((c->msr >> 4) & 3);
}

void cx_jit_gather_drain(CxJit *j)
{
    if (j->gatherPtr != j->gatherBuf)
    {
        u32 n = j->gatherLen;
        j->gatherPtr = j->gatherBuf;
        j->gatherLen = 0;
        cx_gpu_gather_commit(j->sys, n);
        return;
    }
    if (!j->gatherLen) return;
    cx_gpu_gather_bytes(j->sys, j->gatherBuf, j->gatherLen);
    j->gatherLen = 0;
}

static void gather_close(void *user) { cx_jit_gather_drain((CxJit *)user); }

static void gather_open(CxJit *j)
{
    u8 *w;
    if (!j->gatherWin || j->gatherLen || j->gatherPtr != j->gatherBuf) return;
    w = cx_gpu_gather_open(j->sys, CX_JIT_GATHER_MAX + 8, gather_close, j);
    if (w) j->gatherPtr = w;
}

int cx_jit_gather_flush(CxJit *j, u32 pc)
{
    u64 t0 = now(j);
    j->stats.gatherBursts++;
    cx_jit_gather_drain(j);
    gather_open(j);
    if (j->clock)
    {
        u64 dt = j->clock() - t0;
        j->stats.ticksHelper += dt;
        j->stats.ticksIoStores += dt;
        io_hist(j, 0x0C008000u, dt);
    }
    return after_io_store(j, pc);
}

static u32 *slow_gpr(CxGekko *c, s32 g)
{
    return g == 32 ? &c->cr : g == 33 ? &c->xer : g == 34 ? &c->lr : g == 35 ? &c->ctr : &c->gpr[g];
}
static u64 *slow_fpr(CxGekko *c, s32 id)
{
    if (id >= 64) return (u64 *)&c->ps0[id - 64];
    return (u64 *)((id & 1) ? &c->ps1[id >> 1] : &c->ps0[id >> 1]);
}

static int slow_work(CxJit *j, const CxJitSlowDesc *d, u32 kind, int leave);

u32 cx_jit_slow_map(CxJit *j, const CxJitSlowMap *m)
{
    const u32 *w = (const u32 *)m;
    u32 h = 2166136261u, k, i, mask = j->slowMapCap * 2 - 1;
    for (k = 0; k < sizeof(*m) / 4; k++) h = (h ^ w[k]) * 16777619u;
    h ^= h >> 15;
    for (k = h & mask;; k = (k + 1) & mask)
    {
        u32 e = j->slowMapHash[k];
        const u32 *o;
        if (!e) break;
        o = (const u32 *)&j->slowMaps[e - 1];
        for (i = 0; i < sizeof(*m) / 4 && o[i] == w[i]; i++)
            ;
        if (i == sizeof(*m) / 4) return e - 1;
    }
    if (j->slowMapCount >= j->slowMapCap) return 0xFFFFFFFFu;
    j->slowMaps[j->slowMapCount] = *m;
    j->slowMapHash[k] = ++j->slowMapCount;
    return j->slowMapCount - 1;
}

int cx_jit_slow(CxJit *j)
{
    const CxJitSlowDesc *s = (const CxJitSlowDesc *)j->slowDesc;
    const CxJitSlowMap *d = &j->slowMaps[s->mapKind & 0xFFFFF];
    CxGekko *c = &j->sys->cpu;
    u32 k, m, kind = (s->mapKind >> 20) & 0xFF;
    int leave = ((s->mapKind >> 20) & CX_SLOW_LEAVE) != 0;
    int r;
    j->cur = &j->blocks[s->blk];
    j->curIndex = s->index;
    c->cycles += s->pending;
    for (k = 0, m = d->bDirty; m; k++, m >>= 1)
        if (m & 1) *slow_gpr(c, d->bGuest[k]) = j->slowGpr[k];
    for (k = 0, m = d->bFdirty; m; k++, m >>= 1)
        if (m & 1)
        {
            *slow_fpr(c, d->bFguest[k]) = j->slowFpr[k];
            if (d->bFguest[k] >= 64) c->ps1[d->bFguest[k] - 64] = j->slowFpr[k];
        }
    if (j->hostCr0) c->cr = (c->cr & 0x0FFFFFFFu) | ((j->slowCr << 4) & 0xF0000000u);
    r = slow_work(j, s, kind, leave);
    for (k = 0, m = j->pinMask; k < 12; k++, m >>= 1)
        if (!r && d->rGuest[k] >= 0) j->slowGpr[k] = *slow_gpr(c, d->rGuest[k]);
        else if (m & 1) j->slowGpr[k] = *slow_gpr(c, j->pin[k]);
    for (k = 0, m = j->fpinMask; k < 18; k++, m >>= 1)
        if (!r && d->rFguest[k] >= 0) j->slowFpr[k] = *slow_fpr(c, d->rFguest[k]);
        else if (m & 1) j->slowFpr[k] = *slow_fpr(c, j->fpin[k]);
    return r;
}

static int slow_work(CxJit *j, const CxJitSlowDesc *d, u32 kind, int leave)
{
    CxGekko *c = &j->sys->cpu;
    int r = 2;
    if (j->gatherFull)
    {
        j->gatherFull = 0;
        r = cx_jit_gather_flush(j, d->pc);
    }
    else if (j->gatherLen)
    {
        cx_jit_gather_drain(j);
        if (kind == CX_SLOW_EXIT)
        {
            cx_jit_helper(j, d->pc, d->index);
            return 1;
        }
    }
    else if (kind == CX_SLOW_EXIT)
    {
        cx_jit_helper(j, d->pc, d->index);
        return 1;
    }
    else if (kind == CX_SLOW_LOAD)
        r = cx_jit_load_io(j, d->pc, j->slowEa, d->io & 0xE0FFu, (d->io >> 8) & 0x1F);
    else if (kind == CX_SLOW_STORE)
        r = cx_jit_store_io(j, d->pc, j->slowEa, j->slowHi, j->slowLo, d->io);
    if (r == 2)
    {
        if (cx_jit_helper(j, d->pc, d->index) || leave) return 1;
        c->cycles -= 1;
    }
    else if (r || leave)
    {
        if (!r) c->pc = d->pc + 4;
        c->cycles += 1;
        return 1;
    }
    c->cycles -= d->pending;
    return 0;
}

static void io_hist(CxJit *j, u32 addr, u64 dt)
{
    u32 k;
    if (addr == 0x0C008000u) k = 0;
    else for (k = 1; k < CX_JIT_IOHIST - 1 && j->stats.ioHistN[k] && j->stats.ioHistAddr[k] != addr; k++) {}
    j->stats.ioHistAddr[k] = k < CX_JIT_IOHIST - 1 ? addr : 0xFFFFFFFFu;
    j->stats.ioHistN[k]++;
    j->stats.ioHistTicks[k] += dt;
}

int cx_jit_store_io(CxJit *j, u32 pc, u32 ea, u32 hi, u32 lo, u32 size)
{
    CxGekko *c = &j->sys->cpu;
    CxBus *bus = &j->sys->bus;
    u32 phys;
    u64 t0 = now(j);
    if (((c->msr & CX_MSR_DR) && (ea & 0xFFF) + size > 0x1000) || cx_gekko_translate(c, ea, 1, 1, &phys)) return 2;
    {
        int ram = cx_bus_is_ram(phys);
        u64 inv = j->stats.invalidations;
        if (ram) j->stats.codeStores++;
        else j->stats.ioStores++;
        if (!ram || cx_fm_off(ea) != phys) fm_learn(j, pc);
        j->storePc = pc;
        if (size == 8)
        {
            cx_bus_write(bus, phys, hi, 4);
            cx_bus_write(bus, phys + 4, lo, 4);
        }
        else
            cx_bus_write(bus, phys, hi, (int)size);
        j->storePc = 0;
        if (ram && j->stats.invalidations != inv) j->stats.codeStoreInvals++;
        if (j->clock)
        {
            u64 dt = j->clock() - t0;
            j->stats.ticksHelper += dt;
            if (ram) j->stats.ticksCodeStores += dt;
            else
            {
                j->stats.ticksIoStores += dt;
                io_hist(j, phys & ~3u, dt);
            }
        }
    }
    return after_io_store(j, pc);
}

int cx_jit_load_io(CxJit *j, u32 pc, u32 ea, u32 kind, u32 rd)
{
    CxGekko *c = &j->sys->cpu;
    u32 phys, size = kind & 15, v;
    u64 t0 = now(j);
    if (((c->msr & CX_MSR_DR) && (ea & 0xFFF) + size > 0x1000) || cx_gekko_translate(c, ea, 1, 0, &phys)) return 2;
    v = cx_bus_read(&j->sys->bus, phys, (int)size);
    if ((kind & 16) && size == 2) v = (u32)(s32)(s16)v;
    c->gpr[rd] = v;
    if (kind & 32) c->gpr[((kind >> 13) & 7) | (((kind >> 6) & 3) << 3)] = ea;
    j->stats.ioLoads++;
    if (!cx_bus_is_ram(phys) || cx_fm_off(ea) != phys) fm_learn(j, pc);
    if (!cx_bus_is_ram(phys) || (j->vmIdleOld && cx_fm_off(ea) != phys)) j->helperUsed = 1;
    if (j->ioLog > 0 && !(++j->ioLogSeq & 1023))
    {
        j->ioLog--;
        CX_INFO("[jit] load_io pc %08X ea %08X phys %08X size %u msr %04X", pc, ea, phys, size, c->msr & 0xFFFF);
    }
    if (j->pollSkip && ((((phys & ~3u) == 0x0C005008u && cx_dsp_aram_busy(j->sys))) ||
                        ((j->pollSkip & 2) && (phys & ~3u) == 0x0C005004u && cx_dsp_no_mail(j->sys)) ||
                        ((j->pollSkip & 4) && (phys & ~3u) == 0x0C00100Cu) ||
                        (phys >= 0x0C006800u && phys < 0x0C006828u && cx_memcard_busy(j->sys, (int)((phys - 0x0C006800u) / 0x14)))))
    {
        if (j->pollPc == pc && c->sched.next > c->cycles)
        {
            j->stats.pollSkips++;
            j->stats.pollCycles += c->sched.next - c->cycles;
            c->cycles = c->sched.next;
        }
        j->pollPc = pc;
    }
    else
    {
        if (!(phys >= 0x0C006000u && phys < 0x0C006040u)) j->pollPc = 0;
        if (j->pollCharge && phys != 0x0C006C08u && ((phys & 0xFFFF0000u) == 0x0C000000u || (g_cxWii && (phys & 0xFF7F0000u) == 0x0D000000u && phys != 0x0D006C08u && phys != 0x0D806C08u)))
        {
            u32 k = ((pc >> 2) ^ (pc >> 7)) & 15, k2 = (k + 5) & 15;
            u32 sig = (u32)j->sys->gpu.fifoBytes + j->sys->gpu.gatherCount + j->gatherLen;
            if (j->pollTabPc[k] != pc && (j->pollTabPc[k2] == pc || j->pollTabLast[k2] < j->pollTabLast[k])) k = k2;
            if (j->pollTabPc[k] != pc)
            {
                j->pollTabPc[k] = pc;
                j->pollTabVal[k] = j->pollTabVal2[k] = v;
                j->pollTabN[k] = 0;
                j->pollTabSig[k] = sig;
            }
            else
            {
                u64 gap = c->cycles - j->pollTabLast[k];
                if (v == j->pollTabVal2[k])
                {
                    j->pollTabVal2[k] = j->pollTabVal[k];
                    j->pollTabVal[k] = v;
                }
                if (v != j->pollTabVal[k])
                {
                    j->pollTabVal2[k] = j->pollTabVal[k];
                    j->pollTabVal[k] = v;
                    j->pollTabN[k] = 0;
                }
                else if (gap >= 65536 || sig != j->pollTabSig[k])
                {
                    j->pollTabN[k] = 0;
                    j->pollTabSig[k] = sig;
                }
                else if (gap < 4096)
                {
                    u32 n = j->pollTabN[k];
                    if (n < 256 + 512) j->pollTabN[k] = n + 1;
                    if (n >= 256 && c->sched.next > c->cycles)
                    {
                        u64 room = c->sched.next - c->cycles,
                            add = (u64)(u32)j->pollCharge << (n >= 256 + 512 ? 2 : n >= 256 + 256 ? 1 : 0);
                        if (add > room) add = room;
                        c->cycles += add;
                        j->stats.pollCharged++;
                        j->stats.pollChargeCycles += add;
                        if (j->pollTold < 4 && n == 256 + 512 && j->pollToldPc[0] != pc && j->pollToldPc[1] != pc &&
                            j->pollToldPc[2] != pc && j->pollToldPc[3] != pc)
                        {
                            j->pollToldPc[j->pollTold++] = pc;
                            CX_WARN("[doctor] hardware register %08X read again and again at %08X with the same answer (%08X): "
                                    "each read costs up to %d cycles more (pollcharge=0 turns this off)", phys, pc, v,
                                    j->pollCharge * 4);
                        }
                    }
                }
            }
            j->pollTabLast[k] = c->cycles;
        }
    }
    if (j->clock)
    {
        u64 dt = j->clock() - t0;
        j->stats.ticksHelper += dt;
        io_hist(j, (phys & ~3u) | 1, dt);
    }
    if (c->exceptions)
    {
        c->pc = c->npc = pc + 4;
        cx_gekko_check_exceptions(c);
        if (c->pc != pc + 4) return 1;
    }
    if (j->curInvalidated || c->sched.next < block_end(j, 0) || c->stop)
    {
        c->pc = pc + 4;
        return 1;
    }
    return 0;
}

static void interp_step(CxJit *j, CxGekko *c)
{
    u64 t0 = now(j);
    cx_jit_gather_drain(j);
    if (g_cxSplitOn && cx_split_hook_kind(j, c->pc) && cx_split_hook(c, c->pc)) return;
    if (j->prepNext == 2 && c->pc == j->drawFnAt && cx_jit_hle_drawskip(j, c->pc, j->curIndex)) return;
    if (g_cxDrawFill && c->pc) draw_filled(j, c->pc);
    cx_gekko_step(c);
    j->stats.interpSteps++;
    if (j->clock) j->stats.ticksInterp += j->clock() - t0;
}

struct ReplayCpu
{
    u32 gpr[32], cr, xer, lr, ctr, pc, fpscr;
    u64 ps0[32], ps1[32], cycles;
};

static void replay_save(const CxGekko *c, ReplayCpu *r)
{
    memcpy(r->gpr, c->gpr, sizeof(r->gpr));
    memcpy(r->ps0, c->ps0, sizeof(r->ps0));
    memcpy(r->ps1, c->ps1, sizeof(r->ps1));
    r->cr = c->cr;
    r->xer = c->xer;
    r->lr = c->lr;
    r->ctr = c->ctr;
    r->pc = c->pc;
    r->fpscr = c->fpscr;
    r->cycles = c->cycles;
}

static void replay_load(CxGekko *c, const ReplayCpu *r)
{
    memcpy(c->gpr, r->gpr, sizeof(r->gpr));
    memcpy(c->ps0, r->ps0, sizeof(r->ps0));
    memcpy(c->ps1, r->ps1, sizeof(r->ps1));
    c->cr = r->cr;
    c->xer = r->xer;
    c->lr = r->lr;
    c->ctr = r->ctr;
    c->pc = r->pc;
    c->fpscr = r->fpscr;
    c->cycles = r->cycles;
}

static int block_stores(CxJit *j, const CxJitBlock *b)
{
    const u8 *ram = j->sys->bus.ram;
    u32 seg, k;
    int r = 0;
    for (seg = 0; seg <= b->nSeg; seg++)
    {
        u32 phys = seg ? b->segPhys[seg - 1] : b->phys, n = seg ? b->segInsns[seg - 1] : b->firstInsns;
        for (k = 0; k < n; k++)
        {
            u32 op = cx_load_be32(ram + phys + 4 * k), pri = op >> 26, xo = (op >> 1) & 0x3FF;
            if ((pri >= 36 && pri <= 39) || pri == 44 || pri == 45 || pri == 47 || (pri >= 52 && pri <= 55) || pri == 60 ||
                pri == 61 || (pri == 4 && ((xo & 0x3F) == 7 || (xo & 0x3F) == 39 || xo == 1014)) ||
                (pri == 31 && (xo == 150 || xo == 151 || xo == 183 || xo == 215 || xo == 247 || xo == 407 || xo == 439 ||
                               xo == 662 || xo == 918 || xo == 663 || xo == 695 || xo == 727 || xo == 759 || xo == 983 ||
                               xo == 1014 || xo == 661 || xo == 725 || xo == 470)))
            {
                if (pri == 31 || pri == 4 || ((op >> 16) & 31) != 1) return 2;
                r = 1;
            }
        }
    }
    return r;
}

static void replay_drain(CxJit *j)
{
    u64 t = j->clock();
    while (j->clock() - t < 8) {}
}

static void replay_block(CxJit *j, CxJitBlock *b)
{
    CxGekko *c = &j->sys->cpu;
    static ReplayCpu before, after;
    u64 io = j->stats.ioStores + j->stats.ioLoads + j->stats.helperCalls + j->stats.gatherBursts, t0, t1, t2;
    u32 gl = j->gatherLen, exc = c->exceptions;
    if (!b->replayPure) b->replayPure = block_stores(j, b) + 1;
    replay_save(c, &before);
    replay_drain(j);
    t0 = j->clock();
    enter_code(j, b->body);
    t1 = j->clock();
    j->replayEntries++;
    j->replayT1 += t1 - t0;
    j->replayInsns += c->cycles - before.cycles;
    b->replayT1 += t1 - t0;
    b->replayI1 += c->cycles - before.cycles;
    b->replayN1++;
    if (b->replayPure == 3 || io != j->stats.ioStores + j->stats.ioLoads + j->stats.helperCalls + j->stats.gatherBursts ||
        gl != j->gatherLen || j->curInvalidated || c->exceptions != exc)
    {
        j->replaySkipped++;
        return;
    }
    replay_save(c, &after);
    replay_load(c, &before);
    j->cur = b;
    enter_code(j, b->body);
    if (b->replayPure == 2)
    {
        static ReplayCpu again;
        replay_save(c, &again);
        if (memcmp(&again, &after, sizeof(again)))
        {
            b->replayPure = 3;
            replay_load(c, &after);
            j->replaySkipped++;
            return;
        }
    }
    replay_load(c, &before);
    j->cur = b;
    replay_drain(j);
    t1 = j->clock();
    enter_code(j, b->body);
    t2 = j->clock();
    j->replayT3 += t2 - t1;
    j->replayInsns3 += c->cycles - before.cycles;
    b->replayT3 += t2 - t1;
    b->replayI3 += c->cycles - before.cycles;
    b->replayN3++;
    replay_load(c, &after);
}

void cx_jit_replay_begin(CxJit *j)
{
    u32 k;
    CxGekko *c = &j->sys->cpu;
    if (!j->clock) return;
    for (k = 0; k < j->blockCount; k++)
        if (j->blocks[k].valid) drop_links(j, &j->blocks[k]);
    j->replayT1 = j->replayT3 = j->replayInsns = j->replayInsns3 = j->replayEntries = j->replaySkipped = 0;
    {
        u32 pc = c->pc, i;
        u64 t0 = j->clock();
        for (i = 0; i < 1000; i++) enter_code(j, j->rtExitR3);
        j->replayCal = j->clock() - t0;
        c->pc = pc;
    }
    j->replay = 1;
}

void cx_jit_replay_end(CxJit *j)
{
    u32 k, i;
    j->replay = 0;
    for (i = 0; i < 400; i++)
    {
        CxJitBlock *b = NULL;
        for (k = 0; k < j->blockCount; k++)
            if (j->blocks[k].replayN3 && (!b || j->blocks[k].replayI3 > b->replayI3)) b = &j->blocks[k];
        if (!b) break;
        CX_INFO("[replay] blk %08X insns %u st %d runs %u %u insns %llu %llu ticks %llu %llu", b->pc, b->insns, b->replayPure - 1,
                b->replayN1, b->replayN3,
                (unsigned long long)b->replayI1, (unsigned long long)b->replayI3, (unsigned long long)b->replayT1,
                (unsigned long long)b->replayT3);
        b->replayN3 = 0;
    }
}

void cx_jit_run_one(CxSystem *sys)
{
    CxJit *j = sys->jit;
    CxGekko *c = &sys->cpu;
    CxJitBlock *b, *from;
    u32 phys, full, pc0 = c->pc, *site;
    if (!j->fpscrGuards && (c->fpscr & 0xFC) != j->fpscrAssumed)
    {
        j->fpscrAssumed = c->fpscr & 0xFC;
        if (++j->fpscrFlushes > 32) j->fpscrGuards = 1;
        s_flushWhy = "FPSCR mode";
        cx_jit_reset(j);
    }
    if (!j->lsqeGuards && (c->spr[CX_SPR_HID2] & 0x80000000u) != j->lsqeAssumed)
    {
        j->lsqeAssumed = c->spr[CX_SPR_HID2] & 0x80000000u;
        if (++j->lsqeFlushes > 32) j->lsqeGuards = 1;
        s_flushWhy = "HID2.LSQE";
        cx_jit_reset(j);
    }
    if (j->hostCr0 && (c->xer & 0x80000000u))
    {
        j->hostCr0 = 0;
        s_flushWhy = "XER.SO";
        cx_jit_reset(j);
    }
    if (j->fmRedoCount)
    {
        u32 k, ph;
        for (k = 0; k < j->fmRedoCount; k++)
            if (j->fmRedo[k] && !cx_gekko_translate(c, j->fmRedo[k], 0, 0, &ph))
            {
                j->dropNoRevive = 1;
                on_code_write(j, ph, 4);
                j->dropNoRevive = 0;
            }
        j->stats.fmRedo += j->fmRedoCount;
        j->fmRedoCount = 0;
    }
    if (j->flushReq)
    {
        j->flushReq = 0;
        if (!s_flushWhy) s_flushWhy = "request";
        cx_jit_reset(j);
    }
    if (j->r1h)
    {
        int on = j->fastMem && !j->vmMode && cx_jit_r1_pinned(j);
        if (on != j->r1hOn)
        {
            j->r1hOn = on;
            cx_jit_reset(j);
        }
    }
    from = j->cur;
    site = j->linkSite;
    u32 *poly = j->polySite;
    u64 t0 = now(j), flushes = j->stats.flushes;
    j->linkSite = NULL;
    j->polySite = NULL;
    if (poly) cx_jit_poly_add(j, poly, NULL);
    cx_jit_gather_drain(j);
    c->npc = c->pc;
    cx_gekko_events(c);
    if (j->clock) j->stats.ticksEvents += j->clock() - t0;
    if (c->stop) return;
    if (c->msr & CX_MSR_DR)
    {
        if (c->batGen != j->virtGen)
        {
            build_fast_pages(j, j->fastVirt, 1);
            j->virtGen = c->batGen;
        }
        j->fastPage = j->fastVirt;
    }
    else
        j->fastPage = j->fastReal;
    full = cx_jit_ctx(j, c);
    j->fullGen = j->noChain || j->replay ? 0xFFFFFFFFu : full;
    if ((c->pc & 3) || cx_gekko_translate(c, c->pc, 0, 0, &phys) || !cx_jit_code_ram(phys))
    {
        interp_step(j, c);
        return;
    }
    b = lookup(j, c->pc, phys, j->fpCtx && (c->msr & CX_MSR_FP) ? 1u : 0u);
    if (b && (site || poly) && j->checkStores != 1)
    {
        int stale = block_stale(j, b);
        if (stale == 1) j->staleSeen = b->pc | 1;
        else if (stale == 2)
        {
            drop_moved(j, b);
            b = NULL;
        }
    }
    if (j->staleSeen && j->checkStores != 1)
    {
        CX_WARN("[jit] code at %08X was overwritten without a cache flush: stores checked from now on", j->staleSeen & ~1u);
        j->checkStores = 1;
        s_flushWhy = "code overwritten without a flush";
        cx_jit_reset(j);
        b = NULL;
        site = NULL;
    }
    j->staleSeen = 0;
    if (j->stepUntil && c->cycles >= j->stepUntil) j->stepUntil = 0;
    if (!b && j->stepUntil)
    {
        j->stats.stepSkips++;
        interp_step(j, c);
        return;
    }
    if (!b && j->srcWords)
    {
        t0 = now(j);
        b = block_revive(j, c, c->pc, phys, j->fpCtx && (c->msr & CX_MSR_FP) ? 1u : 0u);
        if (j->clock)
        {
            u64 dt = j->clock() - t0;
            j->stats.ticksRevive += dt;
            j->stats.ticksCompile += dt;
        }
    }
    if (!b)
    {
        t0 = now(j);
        if (site && from && c->pc == pc0)
        {
            const u32 *data = cx_jit_link_data(j, site);
            u32 i;
            for (i = 0; i < 12; i++)
            {
                u32 v = (data[i / 4] >> (24 - 8 * (i & 3))) & 0xFF;
                j->entryHint[i] = v >= 0xFE ? (s8)-1 : (s8)v;
            }
            j->entryHintSet = 1;
        }
        b = cx_jit_compile(j, c->pc, phys);
        j->entryHintSet = 0;
        if (!b && j->memUsed)
        {
            if (j->adaptSplit && j->blockCount < j->blockCap && j->slowMapCount + 1024 <= j->slowMapCap)
            {
                u32 want = j->memUsed + j->memUsed / 2, lo = j->memSize / 8, hi = j->memSize / 8 * 5;
                j->hotWant = want < lo ? lo : want > hi ? hi : want;
            }
            s_flushWhy = j->blockCount >= j->blockCap ? "block table full"
                         : j->slowMapCount + 1024 > j->slowMapCap ? "slow-path maps full"
                         : j->memUsed + 32768 > j->coldBase ? "hot code full" : "cold code full";
            cx_jit_reset(j);
            b = cx_jit_compile(j, c->pc, phys);
        }
        if (j->clock) j->stats.ticksCompile += j->clock() - t0;
        if (!b)
        {
            interp_step(j, c);
            return;
        }
    }
    if (b->fpAssumed && !(c->msr & CX_MSR_FP))
    {
        j->stats.fpCtxSteps++;
        interp_step(j, c);
        return;
    }
    b->vmPc = (c->msr & CX_MSR_IR) && !(c->ibat[c->pc >> CX_BAT_SHIFT] & CX_BAT_VALID);
    b->gen = (b->vmPc && j->vmNoChain) ? 0xFFFFFFFFu : full;
    if (b->vmPc && !b->vmListed && b->gen != 0xFFFFFFFFu)
    {
        if (j->vmClassOn)
        {
            b->vmNext = j->vmClass[(b->pc >> 12) & 63];
            j->vmClass[(b->pc >> 12) & 63] = b;
        }
        else if (j->vmChainedCount < 8192) j->vmChained[j->vmChainedCount++] = b;
        else j->vmChainedOver = 1;
        b->vmListed = 1;
    }
    if (c->sched.next < c->cycles + b->insns && !j->lateEvents)
    {
        j->stepUntil = c->sched.next;
        interp_step(j, c);
        return;
    }
    if (site && j->diag)
    {
        if (from && flushes != j->stats.flushes) j->stats.linkPend[0]++;
        else if (from && c->pc != pc0) j->stats.linkPend[1]++;
        else if (!from || !from->valid) j->stats.linkPend[2]++;
        else if (from->idle) j->stats.linkPend[3]++;
        else if (j->replay) j->stats.linkPend[4]++;
    }
    if (site && from && flushes == j->stats.flushes && c->pc == pc0 && from->valid && !from->idle && !j->replay &&
        (cx_jit_link_data(j, site)[3] == CX_JIT_LINK_PC_R3 || cx_jit_link_data(j, site)[3] == c->pc))
    {
        if (b->gen != 0xFFFFFFFFu && b->gen == from->gen && (from->fpAssumed || !b->fpAssumed) && link_room(j) && !cx_jit_link(j, site, b, from->pc))
        {
            link_record(j, b, site);
            j->stats.links++;
            if (cx_jit_link_data(j, site)[3] == CX_JIT_LINK_PC_R3 && site[-2] == CX_JIT_IC_UNSET)
            {
                if ((site[-3] & 0xFFFF0000u) == CX_JIT_IC_XORIS)
                {
                    site[-3] = CX_JIT_IC_XORIS | (c->pc >> 16);
                    site[-2] = CX_JIT_IC_CMPLWI | (c->pc & 0xFFFF);
                    if (j->flushIcache) j->flushIcache(site - 3, 8);
                }
                else
                {
                    site[-4] = 0x3C000000u | (c->pc >> 16);
                    site[-3] = 0x60000000u | (c->pc & 0xFFFF);
                    site[-2] = CX_JIT_IC_SET;
                    if (j->flushIcache) j->flushIcache(site - 4, 12);
                }
                j->stats.icArmed++;
            }
        }
        else
        {
            if (j->diag)
            {
                u32 d = b->gen ^ from->gen;
                int why = b->gen == 0xFFFFFFFFu || from->gen == 0xFFFFFFFFu ? 0 : d == 4 ? 1 : (d & 3) ? 2 : (d >> 3) ? 3
                          : !(from->fpAssumed || !b->fpAssumed) ? 4 : !link_room(j) ? 5
                          : j->memUsed + 256 > j->coldBase ? 6 : 7;
                j->stats.toChain[why]++;
            }
            cx_jit_site_to_chain(j, site);
        }
    }
    if (poly && from && flushes == j->stats.flushes && c->pc == pc0 && from->valid && !from->idle)
    {
        u32 *s = NULL;
        if (b->gen != 0xFFFFFFFFu && b->gen == from->gen && (from->fpAssumed || !b->fpAssumed) && link_room(j)) s = cx_jit_poly_add(j, poly, b);
        else cx_jit_poly_add(j, poly, NULL);
        if (s)
        {
            link_record(j, b, s);
            j->stats.links++;
            j->stats.polyAdds++;
        }
    }
    j->blockEnd = c->cycles + b->insns;
    j->curInvalidated = 0;
    j->stats.blocksRun++;
    if (j->trace) CX_INFO("[jit] block %08X (%u insns) at cycle %llu", b->pc, b->insns, (unsigned long long)c->cycles);
    j->helperUsed = 0;
    if (j->edgeTab)
    {
        u32 h = ((j->edgePrev >> 2) * 0x9E3779B1u ^ (b->pc >> 2) * 0x85EBCA77u) & (CX_JIT_EDGE_SIZE - 1), *e;
        for (;;)
        {
            e = j->edgeTab + 4 * h;
            if (!e[2] || (e[0] == j->edgePrev && e[1] == b->pc)) break;
            h = (h + 1) & (CX_JIT_EDGE_SIZE - 1);
        }
        e[0] = j->edgePrev;
        e[1] = b->pc;
        e[2]++;
        e[3] = b->insns;
        j->edgePrev = b->pc;
    }
    j->cur = b;
    gather_open(j);
    t0 = now(j);
    if (j->replay && j->clock) replay_block(j, b);
    else enter_code(j, b->body);
    if (j->clock) j->stats.ticksRun += j->clock() - t0;
    if (j->profBlocks && j->clock)
    {
        u64 now = j->clock();
        if (j->profPrev) *j->profPrev += now - j->profLast;
        j->profLast = now;
        j->profPrev = &j->profC;
    }
    b = j->cur;
    if (j->diag)
    {
        if (b && b->idle) j->stats.diagExit[2]++;
        else if (j->linkSite) j->stats.diagExit[0]++;
        else if (j->polySite) j->stats.diagExit[1]++;
        else if (b) j->stats.diagExit[4]++;
        else
        {
            CxJitBlock *h = j->hash[hash_of(c->pc)];
            u32 ctx = cx_jit_ctx(j, c);
            int why = c->cycles >= c->sched.next ? 0 : c->stop || j->curInvalidated ? 1 : ctx != j->fullGen ? 2 : !h ? 3
                      : h->pc != c->pc ? 4 : h->gen != ctx ? 5 : !h->valid ? 6
                      : !j->lateEvents && c->cycles + h->insns > c->sched.next ? 7 : 8;
            j->stats.diagExit[3]++;
            j->stats.chainFail2[why]++;
            if (why == 2 && (ctx ^ j->fullGen) == 4) j->stats.chainFailFp[0]++;
            if (why == 5 && (ctx ^ h->gen) == 4) j->stats.chainFailFp[1]++;
            if (why == 4 && j->diagSlot)
            {
                u32 s = hash_of(c->pc);
                j->diagSlot[3 * s]++;
                j->diagSlot[3 * s + 1] = c->pc;
                j->diagSlot[3 * s + 2] = h->pc;
            }
        }
    }
    if (!b)
    {
        j->stats.exitOther++;
        return;
    }
    if (b->idle) j->stats.exitIdle++;
    else if (c->cycles >= c->sched.next) j->stats.exitEvent++;
    else j->stats.exitOther++;
    if (j->entryHist)
    {
        CxJitBlock *h = j->hash[hash_of(c->pc)];
        u32 ctx = cx_jit_ctx(j, c);
        int why = c->cycles >= c->sched.next ? 0 : c->stop || j->curInvalidated ? 1 : ctx != j->fullGen ? 2 : !h ? 3
                  : h->pc != c->pc ? 4 : h->gen != ctx ? 5 : !h->valid ? 6 : c->cycles + h->insns > c->sched.next ? 7 : 8;
        j->entryHist[(c->pc >> 2) & 0xFFFF]++;
        j->stats.chainFail[why]++;
    }
    if (b->idle)
    {
        if (c->pc != b->pc) j->stats.idleNoSkip[0]++;
        else if (j->helperUsed) j->stats.idleNoSkip[1]++;
        else if (c->sched.next <= c->cycles) j->stats.idleNoSkip[2]++;
    }
    if (b->idle && c->pc == b->pc && b->insns == 1 && !(c->msr & CX_MSR_EE))
    {
        static u32 s_deadPc;
        if (s_deadPc != c->pc)
        {
            s_deadPc = c->pc;
            cx_diag_halt(j->sys, "dead loop (branch to itself, interrupts off)");
        }
    }
    if (b->idle && c->pc == b->pc && !j->helperUsed && c->sched.next > c->cycles)
    {
        u64 n = (c->sched.next - c->cycles) / b->insns;
        c->cycles += n * b->insns;
        j->stats.idleSkips++;
        if (b->idleCall) j->stats.idleCallSkips++;
        j->stats.idleCycles += n * b->insns;
        for (;;)
        {
            int ev, first = -1, ok = 1;
            for (ev = 0; ev < CX_EV_COUNT; ev++)
                if (c->sched.when[ev] == c->sched.next)
                {
                    if (first < 0) first = ev;
                    if (ev != CX_EV_VI && ev != CX_EV_AI && ev != CX_EV_AUDIO_DMA && ev != CX_EV_PE) ok = 0;
                }
            if (first >= 0 && first < 16) j->stats.idleWake[first]++;
            if (!j->idleChain || !ok || first < 0) break;
            c->cycles += b->insns;
            j->stats.idleCycles += b->insns;
            c->npc = c->pc;
            {
                u64 t0 = now(j);
                cx_gekko_events(c);
                if (j->clock) j->stats.ticksEvents += j->clock() - t0;
            }
            j->stats.idleChained++;
            if (c->stop || c->pc != b->pc || c->sched.next <= c->cycles) break;
            n = (c->sched.next - c->cycles) / b->insns;
            c->cycles += n * b->insns;
            j->stats.idleSkips++;
            j->stats.idleCycles += n * b->insns;
        }
    }
}

void cx_jit_run(CxSystem *sys, u64 cycles)
{
    CxGekko *c = &sys->cpu;
    u64 end = c->cycles + cycles;
    if (sys->jit) sys->jit->tbDiv = (u64)CX_TB_DIVIDER * g_cxClockPct;
    c->lastFpRound = 0xFFFFFFFFu;
    cx_gekko_fpscr_changed(c);
    c->stop = 0;
    while (c->cycles < end && !c->stop)
    {
        u64 stopAt = g_cxCore2On ? cx_core2_stop_at(c, end) : g_cxSplitOn ? cx_split_stop_at(c, end) : end;
        if (c->sched.when[CX_EV_STOP] != stopAt) cx_sched_set(&c->sched, CX_EV_STOP, stopAt);
        if (g_cxFmMb == 3 && sys->jit->fastMem && g_cxWindowSize < CX_WIN_FULL &&
            (g_cxFmAlias || (!g_cxFmFold && (sys->cpu.spr[CX_SPR_HID2] & CX_HID2_LCE))))
        {
            if (g_cxFmAlias) CX_WARN("[jit] page-table address %08X would reach RAM through fastmem: fastmem off", g_cxFmAlias & ~1u);
            else CX_WARN("[jit] the locked cache is on: fastmem with the page table off");
            sys->jit->fastMem = 0;
            g_cxFmMb = 2;
            g_cxFmFold = 0;
            g_cxFmAliasEnd = 0;
            s_flushWhy = "fastmem off";
            cx_jit_reset(sys->jit);
        }
        if (g_cxMmuUsed && !sys->jit->vmMode)
        {
            sys->jit->vmMode = 1;
            if (cx_jit_std_map(sys->jit)) cx_gekko_vm_fill_bats(1);
            if (sys->jit->fastMem && g_cxWindowSize < CX_WIN_FULL && g_cxFmMb == 3 && !g_cxFmAlias &&
                (g_cxFmFold || !(sys->cpu.spr[CX_SPR_HID2] & CX_HID2_LCE)))
                CX_INFO("[jit] the game uses the page table: fastmem kept (addresses %s)", g_cxFmFold ? "folded, locked cache apart" : "& 0x1FFFFFFF");
            else if (sys->jit->fastMem && g_cxWindowSize < CX_WIN_FULL)
            {
                CX_WARN("[jit] the game uses the page table: fastmem off (window of %u MB)", g_cxWindowSize >> 20);
                sys->jit->fastMem = 0;
            }
            else CX_INFO("[jit] the game uses the page table");
            cx_jit_reset(sys->jit);
        }
        cx_jit_run_one(sys);
    }
    cx_jit_gather_drain(sys->jit);
    cx_sched_cancel(&c->sched, CX_EV_STOP);
    cx_fenv_set_round(0);
    c->lastFpRound = 0;
}
