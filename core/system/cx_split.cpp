// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_split.h"
#include "cx_region.h"

#include <stdlib.h>
#include <string.h>

#include "../common/cx_atomic.h"
#include "../common/cx_endian.h"
#include "../common/cx_fenv.h"
#include "../common/cx_log.h"
#include "../common/cx_mem.h"
#include "../cpu/cx_gekko.h"
#include "../hw/cx_hw.h"
#include "../jit/cx_jit.h"

void cx_jit_gather_drain(CxJit *j);

int g_cxSplitOn;
CxSplitStats g_cxSplitStats;

enum { S_IDLE, S_RUN, S_DONE, S_SYNC };
enum
{
    PAGE = 4096,
    COPY = PAGE + 8,
    STREAM_CAP = 16 << 20,
    DIFF_MAX = 1 << 19,
    DL_MAX = 1 << 15,
    DL_ADDR = 0x01FFFFFC,
    DL_AGE_SHIFT = 25,
    DL_AGE_MAX = 7,
    CAND_MAX = 1 << 14,
    LATE_MAX = 1024,
    LATE_SAME = 3,
    MSG_MAX = 64,
    PRED_MAX = 6000,
    PH_BITS = 14,
    PH_SIZE = 1 << PH_BITS,
    PW_BITS = 1 << 16,
    MERGE_AHEAD = 128,
    HS_BITS = 10,
    HS_SIZE = 1 << HS_BITS,
    PRED_AGE = 300,
    STK_WIN = 0x1000,
    STK_PRED_MAX = STK_WIN,
    STK_LIVE_MAX = 0x10000,
    SLICE = 20000,
    RUNAWAY = 100000000,
    ABORT_MAX = 8,
    ABORT_FAR_MCYCLES = 30000,
    OFF_MCYCLES = 5000,
    GAP_CYCLES = 130000000,
    THR_MAX = 48,
    BULK_MAX = 32,
    FEED_PIECE = 16384
};

struct Diff
{
    u32 addr;
    u8 base, val;
};
struct DLast
{
    u32 key;
    u32 val;
};
struct Cand
{
    u32 wa, val, k;
};
struct Pred
{
    u32 addr;
    u8 val, applied, seen, dead;
    u16 age : 15;
    u16 late : 1;
    u8 hit;
    u8 old;
};
static_assert(sizeof(Pred) == 12, "Pred: 12 bytes (the merge walks thousands of them a picture)");
struct StkPred
{
    u32 addr;
    u8 val;
};
#ifdef _XBOX
#include <ppcintrinsics.h>
#define SP_PREFETCH(p) __dcbt(0, (void *)(p))
#else
#define SP_PREFETCH(p) ((void)(p))
#endif

struct Msg
{
    u32 pc;
    u32 r3, r4, r5;
};

struct Split
{
    CxSystem *sys;
    CxSystem *sysB;
    CxSplitConfig cfg;
    CxSplitPlatform plat;
    u8 *ramB;
    u16 *cardsB;
    u32 *ibat, *dbat;
    u32 batGen;
    u64 jitGenA;
    volatile u32 state, quit, running;
    int jobOut;
    int paused, off, dropHeld;
    u32 forkPipe;
    u32 strmCap;
    u64 lateFork;
    int step;
    int stepLeft;
    u64 prevFork;
    int learn;
    u64 nFork;
    int tramp;
    u32 trampI, trampN, trampRet;
    u32 saveGpr[13], saveLr, saveCtr, saveCr, saveXer;
    u32 forkSp, stkEnd, stkBase, stkLen;
    u32 forkNv[18];
    u32 thrLo[THR_MAX], thrHi[THR_MAX], nThr;
    int thrAll;
    u8 *hold;
    u32 holdLen, holdCap;
    u32 fed;
    u32 aborts;
    u64 lastAbort;
    u64 offAt;
    u32 offCount;
    u8 *strm;
    volatile u32 strmLen;
    volatile u32 bDone, bAbort;
    u32 abortWhy, abortPc;
    u8 *winB;
    u64 tForkEnd, tJoinEnd;
    Msg msgs[MSG_MAX];
    u32 nMsg;
    Diff *diff;
    u32 nDiff;
    u16 diffPages[CX_CARD_PAGES];
    u8 forkStack[STK_WIN];
    StkPred stkPred[STK_PRED_MAX];
    u32 nStkPred, stkPredSp;
    u64 bStartCycles;
    u8 *base;
    DLast *dlast;
    u32 dlCur, nDl;
    Cand *cand;
    u32 late[LATE_MAX];
    u32 nLate;
    u8 dlPages[CX_CARD_PAGES / 8];
    u64 lateBytes;
    u64 lateDropped;
    u64 lateLooked;
    int noLate;
    u32 memLo, memSpan;
    int memEvent;
    int memPending;
    volatile u32 memB;
    u32 bulkLo[BULK_MAX], bulkHi[BULK_MAX], nBulk;
    u8 *stg;
    u32 *stgOff;
    u32 nStg;
    Pred preds[PRED_MAX];
    u32 nPred;
    u16 phash[PH_SIZE];
    u32 phkey[PH_SIZE];
    u32 hitSet[HS_SIZE];
    u16 hitSlot[HS_SIZE / 2];
    u32 nHit;
    u8 pwBits[PW_BITS / 8];
    int predDead;
};
static Split s_s;

static u64 ticks(void) { return s_s.plat.clock ? s_s.plat.clock() : 0; }
static void pause_once(void) { if (s_s.plat.yield) s_s.plat.yield(s_s.plat.user); }
static void wake_b(void) { if (s_s.plat.wake) s_s.plat.wake(s_s.plat.user); }
static CxGekko *cpu_a(void) { return &s_s.sys->cpu; }
static CxGekko *cpu_b(void) { return &s_s.sysB->cpu; }
static u16 *cards_a(void) { return (u16 *)(s_s.sys->bus.ram + CX_CARD_OFF); }

static void set_state(u32 st)
{
    cx_lwsync();
    s_s.state = st;
    cx_sync();
}

static void wait_state(u32 st, u64 *stat)
{
    u64 t0;
    cx_lwsync();
    if (s_s.state == st) return;
    t0 = ticks();
    while (s_s.state != st && !s_s.quit) pause_once();
    cx_lwsync();
    *stat += ticks() - t0;
}

static void compile_lock(CxJit *j, int on);

static u32 ph_slot(u32 addr) { return (addr * 2654435761u) >> (32 - PH_BITS); }

static Pred *pred_find(u32 addr)
{
    u32 h = ph_slot(addr);
    for (;;)
    {
        u32 key = s_s.phkey[h];
        if (!key) return NULL;
        if (key == addr + 1) return &s_s.preds[s_s.phash[h] - 1];
        h = (h + 1) & (PH_SIZE - 1);
    }
}

static u32 pw_slot(u32 wa) { return ((wa >> 2) ^ (wa >> 16)) & (PW_BITS - 1); }
static int word_pred(u32 wa)
{
    u32 b = pw_slot(wa);
    return s_s.pwBits[b >> 3] >> (b & 7) & 1;
}

static void ph_insert(u32 index)
{
    u32 h = ph_slot(s_s.preds[index].addr);
    u32 b = pw_slot(s_s.preds[index].addr & ~3u);
    while (s_s.phkey[h]) h = (h + 1) & (PH_SIZE - 1);
    s_s.phkey[h] = s_s.preds[index].addr + 1;
    s_s.phash[h] = (u16)(index + 1);
    s_s.pwBits[b >> 3] |= (u8)(1u << (b & 7));
}

static void pred_add(u32 addr, u8 val)
{
    Pred *e;
    if (s_s.nPred == PRED_MAX)
    {
        g_cxSplitStats.predFull++;
        return;
    }
    e = &s_s.preds[s_s.nPred];
    e->addr = addr;
    e->val = e->applied = val;
    e->seen = 1;
    e->dead = 0;
    e->hit = 0;
    e->age = 0;
    e->late = 0;
    ph_insert(s_s.nPred++);
}

static u32 hs_slot(u32 wa) { return ((wa >> 2) * 2654435761u) >> (32 - HS_BITS); }

static int hs_add(u32 wa)
{
    u32 h = hs_slot(wa);
    while (s_s.hitSet[h])
    {
        if (s_s.hitSet[h] == wa + 1) return 1;
        h = (h + 1) & (HS_SIZE - 1);
    }
    if (s_s.nHit == HS_SIZE / 2) return 0;
    s_s.hitSet[h] = wa + 1;
    s_s.hitSlot[s_s.nHit++] = (u16)h;
    return 1;
}

static int hs_has(u32 wa)
{
    u32 h = hs_slot(wa);
    while (s_s.hitSet[h])
    {
        if (s_s.hitSet[h] == wa + 1) return 1;
        h = (h + 1) & (HS_SIZE - 1);
    }
    return 0;
}

static int word_hit(u32 addr)
{
    u32 wa = addr & ~3u, j;
    for (j = 0; j < 4; j++)
        if (wa + j != addr)
        {
            const Pred *e = pred_find(wa + j);
            if (e && e->hit) return 1;
        }
    return 0;
}

static void pred_compact(void)
{
    u32 k, n = 0;
    for (k = 0; k < s_s.nPred; k++)
        if (!s_s.preds[k].dead) s_s.preds[n++] = s_s.preds[k];
    s_s.nPred = n;
    memset(s_s.phash, 0, sizeof(s_s.phash));
    memset(s_s.phkey, 0, sizeof(s_s.phkey));
    memset(s_s.pwBits, 0, sizeof(s_s.pwBits));
    for (k = 0; k < n; k++) ph_insert(k);
    s_s.predDead = 0;
}

static int in_bulk(u32 off)
{
    u32 k;
    for (k = 0; k < s_s.nBulk; k++)
        if (off >= s_s.bulkLo[k] && off < s_s.bulkHi[k]) return 1;
    return 0;
}

static void bulk_drop_preds(void)
{
    u32 k, n = 0;
    if (!s_s.nBulk) return;
    for (k = 0; k < s_s.nPred; k++)
        if (!s_s.preds[k].dead && in_bulk(s_s.preds[k].addr))
        {
            s_s.preds[k].dead = 1;
            n++;
        }
    if (n)
    {
        g_cxSplitStats.bulkPreds += n;
        s_s.predDead = 1;
    }
    if (s_s.predDead) pred_compact();
}

static void bulk_drop_dlast(void)
{
    u32 k, p, any = 0, n = 0;
    DLast *l;
    if (!s_s.nBulk || !s_s.dlast) return;
    for (k = 0; k < s_s.nBulk && !any; k++)
        for (p = s_s.bulkLo[k] >> 12; p <= (s_s.bulkHi[k] - 1) >> 12 && p < CX_CARD_PAGES; p++)
            if (s_s.dlPages[p >> 3] >> (p & 7) & 1)
            {
                any = 1;
                break;
            }
    if (!any) return;
    memset(s_s.dlPages, 0, sizeof(s_s.dlPages));
    l = s_s.dlast + (size_t)s_s.dlCur * DL_MAX;
    for (k = 0; k < s_s.nDl; k++)
    {
        if (in_bulk(l[k].key & DL_ADDR)) continue;
        p = (l[k].key & DL_ADDR) >> 12;
        s_s.dlPages[p >> 3] |= (u8)(1u << (p & 7));
        l[n++] = l[k];
    }
    s_s.nDl = n;
}

static void dl_reset(u32 wa)
{
    DLast *l = s_s.dlast + (size_t)s_s.dlCur * DL_MAX;
    u32 lo = 0, hi = s_s.nDl;
    while (lo < hi)
    {
        u32 mid = (lo + hi) >> 1;
        if ((l[mid].key & DL_ADDR) < wa) lo = mid + 1;
        else hi = mid;
    }
    if (lo < s_s.nDl && (l[lo].key & DL_ADDR) == wa) l[lo].key &= ~3u;
}

void cx_split_bulk(CxSystem *s, u32 phys, u32 len)
{
    u32 lo, hi, k;
    if (!g_cxSplitOn || s != s_s.sys || !len || s_s.plat.noMem) return;
    lo = phys & CX_RAM_MASK & ~3u;
    hi = (phys & CX_RAM_MASK) + len;
    if (hi > CX_RAM_ALLOC) hi = CX_RAM_ALLOC;
    hi = (hi + 3) & ~3u;
    if (lo >= hi) return;
    g_cxSplitStats.bulkPieces++;
    {
        static int s_shown;
        if (s_shown < 8)
        {
            s_shown++;
            CX_INFO("[split] a load for the first CPU: %08X, %u bytes (frame %llu)", 0x80000000u | lo, hi - lo, (unsigned long long)s->frames);
        }
    }
    for (k = 0; k < s_s.nBulk; k++)
        if (lo <= s_s.bulkHi[k] && hi >= s_s.bulkLo[k])
        {
            if (lo < s_s.bulkLo[k]) s_s.bulkLo[k] = lo;
            if (hi > s_s.bulkHi[k]) s_s.bulkHi[k] = hi;
            return;
        }
    if (s_s.nBulk == BULK_MAX)
    {
        k = BULK_MAX - 1;
        if (lo < s_s.bulkLo[k]) s_s.bulkLo[k] = lo;
        if (hi > s_s.bulkHi[k]) s_s.bulkHi[k] = hi;
        return;
    }
    s_s.bulkLo[s_s.nBulk] = lo;
    s_s.bulkHi[s_s.nBulk] = hi;
    s_s.nBulk++;
}

static void relearn(int fresh, int forks)
{
    int n = s_s.plat.stepForks ? s_s.plat.stepForks : 4;
    if (n < 0) return;
    if (forks < n) n = forks;
    if (fresh)
    {
        s_s.nPred = 0;
        s_s.predDead = 0;
        memset(s_s.phash, 0, sizeof(s_s.phash));
        memset(s_s.phkey, 0, sizeof(s_s.phkey));
        memset(s_s.pwBits, 0, sizeof(s_s.pwBits));
        s_s.nStkPred = 0;
        s_s.stkPredSp = 0;
        s_s.learn = 0;
        s_s.nDl = 0;
        memset(s_s.dlPages, 0, sizeof(s_s.dlPages));
    }
    if (s_s.stepLeft < n) s_s.stepLeft = n;
}

static CX_INLINE u32 base_len(u32 page) { return page + 1 < CX_CARD_PAGES ? (u32)COPY : (u32)PAGE; }

static u32 sync_pass(void)
{
    u16 *cards = cards_a();
    const u8 *ra = s_s.sys->bus.ram;
    u8 *rb = s_s.ramB;
    u32 p, n = 0;
    for (p = 0; p < CX_CARD_PAGES; p += 4)
    {
        u32 k;
        if (cards[p] == CX_CARD_CLEAN && cards[p + 1] == CX_CARD_CLEAN && cards[p + 2] == CX_CARD_CLEAN && cards[p + 3] == CX_CARD_CLEAN)
            continue;
        for (k = p; k < p + 4; k++)
        {
            if (cards[k] == CX_CARD_CLEAN) continue;
            *(volatile u16 *)&cards[k] = CX_CARD_CLEAN;
            cx_sync();
            if (s_s.plat.passStat)
            {
                const u32 *x = (const u32 *)(ra + (size_t)k * PAGE), *y = (const u32 *)(rb + (size_t)k * PAGE);
                u32 l, lines = 0, half = 0, onek = 0, words = 0;
                for (l = 0; l < 32; l++)
                {
                    u32 i, c = 0;
                    for (i = 0; i < 32; i++) c += x[l * 32 + i] != y[l * 32 + i];
                    words += c;
                    if (c)
                    {
                        lines |= 1u << l;
                        half |= 1u << (l >> 2);
                        onek |= 1u << (l >> 3);
                    }
                }
                for (l = 0; l < 32; l++)
                {
                    g_cxSplitStats.statLines += lines >> l & 1;
                    g_cxSplitStats.statHalfK += half >> l & 1;
                    g_cxSplitStats.statOneK += onek >> l & 1;
                }
                g_cxSplitStats.statWords += words;
            }
            memcpy(rb + (size_t)k * PAGE, ra + (size_t)k * PAGE, COPY);
            memcpy(s_s.base + (size_t)k * PAGE, ra + (size_t)k * PAGE, base_len(k));
            n++;
        }
    }
    return n;
}

enum { LINE = 128, STG_LINES = 12288, DIFF_AHEAD = 8 };

static int line_same(const u8 *a, const u8 *b)
{
    const u64 *x = (const u64 *)a, *y = (const u64 *)b;
    u64 d = 0;
    u32 i;
    for (i = 0; i < LINE / 8; i++) d |= x[i] ^ y[i];
    return d == 0;
}

static u32 pass_prepare(void)
{
    u16 *cards = cards_a();
    const u8 *ra = s_s.sys->bus.ram;
    const u8 *rb = s_s.ramB;
    u32 p, n = 0;
    for (p = 0; p < CX_CARD_PAGES; p += 4)
    {
        u32 k;
        if (cards[p] == CX_CARD_CLEAN && cards[p + 1] == CX_CARD_CLEAN && cards[p + 2] == CX_CARD_CLEAN && cards[p + 3] == CX_CARD_CLEAN)
            continue;
        for (k = p; k < p + 4; k++)
        {
            const u8 *x, *y, *xn = NULL, *yn = NULL;
            u32 l, lines, kn;
            if (cards[k] == CX_CARD_CLEAN) continue;
            if (s_s.nStg + 33 > STG_LINES) return n;
            *(volatile u16 *)&cards[k] = CX_CARD_CLEAN;
            cx_sync();
            x = ra + (size_t)k * PAGE;
            y = rb + (size_t)k * PAGE;
            for (kn = k + 1; kn < CX_CARD_PAGES && cards[kn] == CX_CARD_CLEAN; kn++) {}
            if (kn < CX_CARD_PAGES)
            {
                xn = ra + (size_t)kn * PAGE;
                yn = rb + (size_t)kn * PAGE;
            }
            lines = k + 1 < CX_CARD_PAGES ? 33 : 32;
            for (l = 0; l < lines; l++)
            {
                const u8 *xa = x + l * LINE, *ya = y + l * LINE;
                if (l + DIFF_AHEAD < 33)
                {
                    SP_PREFETCH(xa + DIFF_AHEAD * LINE);
                    SP_PREFETCH(ya + DIFF_AHEAD * LINE);
                }
                else if (xn)
                {
                    u32 o = (l + DIFF_AHEAD - 33) * LINE;
                    SP_PREFETCH(xn + o);
                    SP_PREFETCH(yn + o);
                }
                if (l < 32 ? line_same(xa, ya) : *(const u64 *)xa == *(const u64 *)ya) continue;
                memcpy(s_s.stg + (size_t)s_s.nStg * LINE, xa, LINE);
                s_s.stgOff[s_s.nStg++] = k * PAGE + l * LINE;
            }
            n++;
        }
    }
    return n;
}

static void pass_apply(void)
{
    u8 *rb = s_s.ramB;
    u32 i;
    for (i = 0; i < s_s.nStg; i++)
    {
        u32 off = s_s.stgOff[i];
        const u8 *src = s_s.stg + (size_t)i * LINE;
        memcpy(rb + off, src, LINE);
        if (off + LINE <= CX_RAM_ALLOC) memcpy(s_s.base + off, src, LINE);
    }
    g_cxSplitStats.stageLines += s_s.nStg;
    s_s.nStg = 0;
}

static void full_copy(void)
{
    u16 *cards = cards_a();
    u32 p;
    for (p = 0; p < CX_CARD_PAGES; p++) *(volatile u16 *)&cards[p] = CX_CARD_CLEAN;
    cx_sync();
    memcpy(s_s.ramB, s_s.sys->bus.ram, CX_RAM_ALLOC);
    memcpy(s_s.base, s_s.ramB, CX_RAM_ALLOC);
    for (p = 0; p < CX_CARD_PAGES; p++) s_s.cardsB[p] = CX_CARD_CLEAN;
}

static void free_ram_b(void)
{
    if (s_s.winB)
    {
        cx_window_free(s_s.winB, CX_WIN_SIZE);
        if (g_cxWindow2 == s_s.winB) g_cxWindow2 = NULL;
        s_s.winB = NULL;
    }
    else if (s_s.ramB) cx_big_free(s_s.ramB);
    s_s.ramB = NULL;
}

static void b_abort(u32 why, u32 pc)
{
    if (!s_s.bAbort)
    {
        s_s.abortWhy = why;
        s_s.abortPc = pc;
    }
    s_s.bAbort = 1;
    cpu_b()->stop = 1;
}

static void b_append(const u8 *p, u32 n)
{
    u32 len = s_s.strmLen;
    if (len + n > s_s.strmCap)
    {
        b_abort(1, cpu_b()->pc);
        return;
    }
    memcpy(s_s.strm + len, p, n);
    cx_lwsync();
    s_s.strmLen = len + n;
}

static u32 b_wp(void) { return cx_gpu_split_wp(s_s.sys, s_s.strmLen / 32); }

static u32 b_read(void *ctx, u32 addr, int size)
{
    u32 off = addr & 0xFFFF;
    (void)ctx;
    if (s_s.sysB->jit) cx_jit_gather_drain(s_s.sysB->jit);
    if (off < 0x80 && size == 2) return cx_gpu_split_cp_read(s_s.sysB, off, b_wp());
    if (size == 4 && off == 0x300C) return s_s.sysB->pi.fifoBase;
    if (size == 4 && off == 0x3010) return s_s.sysB->pi.fifoEnd;
    if (size == 4 && off == 0x3014) return b_wp();
    b_abort(0x100 | (u32)size, addr);
    return 0;
}

static void b_write(void *ctx, u32 addr, u32 value, int size)
{
    u32 off = addr & 0xFFFF;
    u8 b[4];
    (void)ctx;
    if (off < 0x8000 || off >= 0x8020 || size > 4)
    {
        b_abort(0x200 | (u32)size, addr);
        return;
    }
    if (size == 4) cx_store_be32(b, value);
    else if (size == 2)
    {
        b[0] = (u8)(value >> 8);
        b[1] = (u8)value;
    }
    else b[0] = (u8)value;
    b_append(b, (u32)size);
}

static int gather_redirect(CxSystem *s, const u8 *p, u32 n)
{
    if (s == s_s.sysB)
    {
        b_append(p, n);
        return 1;
    }
    if (s != s_s.sys || !s_s.jobOut) return 0;
    if (s_s.holdLen + n > s_s.holdCap)
    {
        u32 cap = s_s.holdCap ? s_s.holdCap : 65536;
        u8 *h;
        while (cap < s_s.holdLen + n) cap *= 2;
        h = (u8 *)realloc(s_s.hold, cap);
        if (!h) return 0;
        s_s.hold = h;
        s_s.holdCap = cap;
    }
    memcpy(s_s.hold + s_s.holdLen, p, n);
    s_s.holdLen += n;
    g_cxSplitStats.heldBytes += n;
    return 1;
}

extern int g_cxSplitTrace;
extern u32 g_cxSplitTraceFrom;
#define STRACE(...)                                                                         \
    do                                                                                      \
    {                                                                                       \
        if (g_cxSplitTrace > 0 && s_s.sys->frames >= g_cxSplitTraceFrom)                    \
        {                                                                                   \
            g_cxSplitTrace--;                                                               \
            CX_INFO("[strace] f%u c%llu " __VA_ARGS__);                                     \
        }                                                                                   \
    } while (0)
#define STR_HEAD (unsigned)s_s.sys->frames, (unsigned long long)s_s.sys->cpu.cycles

static int is_abort_pc(u32 pc)
{
    u32 k;
    for (k = 0; k < s_s.cfg.abortCount; k++)
        if (pc == s_s.cfg.abortPc[k]) return 1;
    return 0;
}

static int is_sync_pc(u32 pc)
{
    u32 k;
    for (k = 0; k < s_s.cfg.syncCount; k++)
        if (pc == s_s.cfg.syncPc[k]) return 1;
    return 0;
}

static int is_mem_pc(u32 pc)
{
    u32 k;
    if (pc - s_s.memLo > s_s.memSpan) return 0;
    for (k = 0; k < s_s.cfg.memCount; k++)
        if (pc == s_s.cfg.memPc[k]) return 1;
    return 0;
}

static int b_hook(CxGekko *b, u32 pc)
{
    if (pc == s_s.cfg.endPc)
    {
        b->pc = b->npc = pc;
        s_s.bDone = 1;
        b->stop = 1;
        return 1;
    }
    if (pc == s_s.cfg.sendMsgPc)
    {
        Msg *m;
        if (s_s.nMsg == MSG_MAX)
        {
            b->pc = b->npc = pc;
            b_abort(2, pc);
            return 1;
        }
        m = &s_s.msgs[s_s.nMsg++];
        m->pc = pc;
        m->r3 = b->gpr[3];
        m->r4 = b->gpr[4];
        m->r5 = b->gpr[5];
        if (g_cxSplitTrace > 0 && s_s.sys->frames >= g_cxSplitTraceFrom)
            CX_INFO("[strace] B: OSSendMessage(%08X, %08X, %u) from %08X", m->r3, m->r4, m->r5, b->lr);
        b->gpr[3] = 1;
        b->pc = b->npc = b->lr & ~3u;
        return 1;
    }
    if (pc == s_s.cfg.wakePc)
    {
        u32 q = b->gpr[3], k;
        b->pc = b->npc = pc;
        if ((q & 0x3FFFFFFFu) >= CX_RAM_SIZE - 8) return 0;
        if (cx_load_be32(s_s.ramB + (q & CX_RAM_MASK)))
        {
            for (k = 0; k < s_s.nMsg; k++)
                if (s_s.msgs[k].pc == pc && s_s.msgs[k].r3 == q) break;
            if (k == s_s.nMsg)
            {
                Msg *m;
                if (s_s.nMsg == MSG_MAX)
                {
                    b_abort(2, pc);
                    return 1;
                }
                m = &s_s.msgs[s_s.nMsg++];
                m->pc = pc;
                m->r3 = q;
                m->r4 = m->r5 = 0;
                g_cxSplitStats.wakes++;
            }
        }
        b->pc = b->npc = b->lr & ~3u;
        return 1;
    }
    if (is_abort_pc(pc))
    {
        b->pc = b->npc = pc;
        b_abort(3, pc);
        return 1;
    }
    if (is_mem_pc(pc))
    {
        b->pc = b->npc = pc;
        s_s.memB = 1;
        return 0;
    }
    return 0;
}

static void b_diff(void)
{
    u16 *cb = s_s.cardsB;
    u8 *rb = s_s.ramB;
    u32 p, n = 0, np = 0, q, nLate = 0, nCand = 0;
    for (p = 0; p < CX_CARD_PAGES; p++)
    {
        if (cb[p] == CX_CARD_CLEAN) continue;
        cb[p] = CX_CARD_CLEAN;
        s_s.diffPages[np++] = (u16)p;
    }
    g_cxSplitStats.bPages += np;
    for (q = 0; q < np; q++)
    {
        const u8 *w, *wn = NULL;
        u8 *bw, *bn = NULL;
        u32 l;
        p = s_s.diffPages[q];
        w = rb + (size_t)p * PAGE;
        bw = s_s.base + (size_t)p * PAGE;
        if (q + 1 < np)
        {
            wn = rb + (size_t)s_s.diffPages[q + 1] * PAGE;
            bn = s_s.base + (size_t)s_s.diffPages[q + 1] * PAGE;
        }
        if (!q)
            for (l = 0; l < DIFF_AHEAD; l++)
            {
                SP_PREFETCH(w + l * LINE);
                SP_PREFETCH(bw + l * LINE);
            }
        for (l = 0; l < (p + 1 < CX_CARD_PAGES ? 33u : 32u); l++)
        {
            const u32 *x = (const u32 *)(w + l * LINE);
            u32 *y = (u32 *)(bw + l * LINE);
            u32 i, words = l < 32 ? LINE / 4 : (COPY - PAGE) / 4;
            if (l + DIFF_AHEAD < 33)
            {
                SP_PREFETCH(w + (l + DIFF_AHEAD) * LINE);
                SP_PREFETCH(bw + (l + DIFF_AHEAD) * LINE);
            }
            else if (wn)
            {
                SP_PREFETCH(wn + (l + DIFF_AHEAD - 33) * LINE);
                SP_PREFETCH(bn + (l + DIFF_AHEAD - 33) * LINE);
            }
            if (l < 32 && line_same((const u8 *)x, (const u8 *)y)) continue;
            for (i = 0; i < words; i++)
            {
                const u8 *wb, *bb;
                u32 j, at = p * PAGE + l * LINE + i * 4, n0 = n, any = 0;
                if (x[i] == y[i]) continue;
                wb = (const u8 *)&x[i];
                bb = (const u8 *)&y[i];
                for (j = 0; j < 4; j++)
                    if (wb[j] != bb[j] && n < DIFF_MAX && at + j < CX_RAM_ALLOC)
                    {
                        Diff *d = &s_s.diff[n++];
                        d->addr = at + j;
                        d->base = bb[j];
                        d->val = wb[j];
                        any |= wb[j];
                    }
                if (n > n0 && (n - n0 <= 2 || !any) && nCand < CAND_MAX && at + 4 <= CX_RAM_ALLOC)
                {
                    Cand *c = &s_s.cand[nCand++];
                    c->wa = at;
                    c->val = x[i];
                    c->k = n0;
                }
                y[i] = x[i];
            }
        }
    }
    s_s.nDiff = n;
    if (n < DIFF_MAX)
    {
        const DLast *o = s_s.dlast + (size_t)s_s.dlCur * DL_MAX, *oe = o + s_s.nDl;
        DLast *w0 = s_s.dlast + (size_t)(s_s.dlCur ^ 1) * DL_MAX, *w = w0, *we = w0 + DL_MAX;
        u32 c;
        for (c = 0; c <= nCand; c++)
        {
            u32 wa = c < nCand ? s_s.cand[c].wa : 0xFFFFFFFFu, cnt = 1;
            SP_PREFETCH((const u8 *)o + 4 * LINE);
            SP_PREFETCH((const u8 *)w + 4 * LINE);
            while (o < oe && (o->key & DL_ADDR) < wa)
            {
                if ((o->key >> DL_AGE_SHIFT) < DL_AGE_MAX && w < we)
                {
                    w->key = o->key + (1u << DL_AGE_SHIFT);
                    w->val = o->val;
                    w++;
                }
                o++;
                if (!((size_t)o & (LINE - 1)))
                {
                    SP_PREFETCH((const u8 *)o + 4 * LINE);
                    SP_PREFETCH((const u8 *)w + 4 * LINE);
                }
            }
            if (c == nCand) break;
            if (o < oe && (o->key & DL_ADDR) == wa)
            {
                if ((o->key & 3) && o->val == s_s.cand[c].val)
                {
                    cnt = (o->key & 3) + 1;
                    if (cnt > 3) cnt = 3;
                    if (cnt >= LATE_SAME && nLate < LATE_MAX) s_s.late[nLate++] = s_s.cand[c].k;
                }
                o++;
            }
            else s_s.dlPages[wa >> 15] |= (u8)(1u << (wa >> 12 & 7));
            if (w < we)
            {
                w->key = wa | cnt;
                w->val = s_s.cand[c].val;
                w++;
            }
        }
        s_s.dlCur ^= 1;
        s_s.nDl = (u32)(w - w0);
        s_s.lateLooked += nCand;
    }
    s_s.nLate = nLate;
    if (n == DIFF_MAX) b_abort(4, 0);
    {
        const u8 *sb = rb + (s_s.forkSp & CX_RAM_MASK);
        u32 k, m = 0;
        for (k = 0; k < s_s.stkLen; k++)
            if (sb[k] != s_s.forkStack[k] && m < STK_PRED_MAX)
            {
                s_s.stkPred[m].addr = (s_s.forkSp & CX_RAM_MASK) + k;
                s_s.stkPred[m].val = sb[k];
                m++;
            }
        s_s.nStkPred = m;
        s_s.stkPredSp = s_s.forkSp;
    }
    g_cxSplitStats.diffBytes += n;
}

static void b_run(void)
{
    CxGekko *b = cpu_b();
    u64 t0 = ticks(), t1;
    if (s_s.tForkEnd) g_cxSplitStats.lateTicks += t0 - s_s.tForkEnd;
    cx_fenv_set_ni((int)((b->fpscr >> 2) & 1));
    while (!s_s.bDone && !s_s.bAbort && !s_s.quit)
    {
        cx_system_run(s_s.sysB, SLICE);
        if (b->cycles - s_s.bStartCycles > RUNAWAY) b_abort(5, b->pc);
    }
    if (s_s.sysB->jit) cx_jit_gather_drain(s_s.sysB->jit);
    g_cxSplitStats.bCycles += b->cycles - s_s.bStartCycles;
    t1 = ticks();
    g_cxSplitStats.bTicks += t1 - t0;
    if (!s_s.bAbort) b_diff();
    g_cxSplitStats.diffTicks += ticks() - t1;
}

static void b_sync(void)
{
    u64 t0 = ticks();
    u32 k, passes = s_s.plat.passes ? s_s.plat.passes : 2;
    if (s_s.bAbort)
    {
        u16 *ca = cards_a();
        u32 p;
        for (p = 0; p < CX_CARD_PAGES; p++)
            if (s_s.cardsB[p] != CX_CARD_CLEAN)
            {
                s_s.cardsB[p] = CX_CARD_CLEAN;
                memcpy(s_s.base + (size_t)p * PAGE, s_s.ramB + (size_t)p * PAGE, base_len(p));
                *(volatile u16 *)&ca[p] = 0;
            }
        cx_sync();
    }
    if (s_s.plat.noStage != 1 && s_s.stg && !s_s.quit) g_cxSplitStats.stagePages += pass_prepare();
    g_cxSplitStats.prepTicks += ticks() - t0;
    while (!cx_gpu_split_parsed() && !s_s.quit)
    {
        if (s_s.plat.syncSleep && s_s.plat.idle) s_s.plat.idle(s_s.plat.user);
        else pause_once();
    }
    t0 = ticks();
    pass_apply();
    for (k = 0; k < passes && !s_s.quit; k++) g_cxSplitStats.passPages += sync_pass();
    g_cxSplitStats.passTicks += ticks() - t0;
}

void cx_split_worker(void)
{
    s_s.running = 1;
    cx_sync();
    while (!s_s.quit)
    {
        u32 st;
        cx_lwsync();
        st = s_s.state;
        if (st == S_RUN)
        {
            b_run();
            set_state(S_DONE);
        }
        else if (st == S_SYNC)
        {
            b_sync();
            set_state(S_IDLE);
        }
        else if (s_s.plat.idle) s_s.plat.idle(s_s.plat.user);
        else pause_once();
    }
    cx_lwsync();
    s_s.running = 0;
}

void cx_split_worker_lost(void)
{
    u32 st;
    s_s.bAbort = 1;
    s_s.abortWhy = 6;
    s_s.off = 1;
    cx_sync();
    st = s_s.state;
    if (st == S_RUN) set_state(S_DONE);
    else if (st == S_SYNC) set_state(S_IDLE);
    s_s.running = 0;
    cx_sync();
}

static void copy_bats(const CxGekko *a)
{
    u32 n = 1u << (32 - CX_BAT_SHIFT);
    memcpy(s_s.ibat, a->ibat, n * sizeof(u32));
    memcpy(s_s.dbat, a->dbat, n * sizeof(u32));
    s_s.batGen = a->batGen + 1;
}

static int in_stack(u32 a, u32 len);

static void verify(u32 sp)
{
    const u8 *ra = s_s.sys->bus.ram;
    u8 *rb = s_s.ramB;
    u32 p, shown = 0, lo = s_s.stkEnd & CX_RAM_MASK, hi = sp & CX_RAM_MASK;
    for (p = 0; p < CX_RAM_SIZE / PAGE; p++)
    {
        u32 a = p * PAGE, k;
        if (!memcmp(ra + a, rb + a, PAGE)) continue;
        if (cards_a()[p] != CX_CARD_CLEAN) continue;
        for (k = 0; k < PAGE; k++)
            if (ra[a + k] != rb[a + k] && !(a + k >= lo && a + k < hi) && !in_stack(a + k, 1)) break;
        if (k == PAGE) continue;
        g_cxSplitStats.verifyPages++;
        if (shown++ < 6)
            CX_WARN("[split] verify: RAM differs at %08X (A %02X%02X%02X%02X, B %02X%02X%02X%02X), card %04X", 0x80000000u + ((a + k) & ~3u),
                    ra[(a + k) & ~3u], ra[((a + k) & ~3u) + 1], ra[((a + k) & ~3u) + 2], ra[((a + k) & ~3u) + 3], rb[(a + k) & ~3u],
                    rb[((a + k) & ~3u) + 1], rb[((a + k) & ~3u) + 2], rb[((a + k) & ~3u) + 3], cards_a()[p]);
        memcpy(rb + a, ra + a, PAGE);
    }
    for (p = 0; p < CX_RAM_SIZE / PAGE; p++)
    {
        const u8 *sl = s_s.base + (size_t)p * PAGE;
        u32 a = p * PAGE, k;
        if (!memcmp(sl, rb + a, PAGE)) continue;
        for (k = 0; k < PAGE && sl[k] == rb[a + k]; k++) {}
        g_cxSplitStats.verifyPages++;
        if (shown++ < 6)
            CX_WARN("[split] verify: baseline differs at %08X (baseline %02X, B %02X; A %02X), card %04X", 0x80000000u + a + k, sl[k], rb[a + k],
                    ra[a + k], cards_a()[p]);
        memcpy(s_s.base + (size_t)p * PAGE, rb + a, PAGE);
    }
}

static int a_join(CxGekko *a, u32 ret);
static void merge_log(const char *what, u32 addr, u32 a, u32 b, u32 c);

static void collect_stacks(const u8 *ra)
{
    u32 t = cx_load_be32(ra + ((s_s.cfg.threadPtr - 8) & CX_RAM_MASK)), n = 0, guard = 0;
    s_s.thrAll = 0;
    while (t)
    {
        u32 o = t & CX_RAM_MASK, base, end;
        if ((t & 0xFE000003u) != 0x80000000u || o + 0x310 > CX_RAM_SIZE || n == THR_MAX || ++guard > 256)
        {
            s_s.thrAll = 1;
            break;
        }
        base = cx_load_be32(ra + o + 0x304);
        end = cx_load_be32(ra + o + 0x308);
        if ((base & 0xFE000000u) == 0x80000000u && (end & 0xFE000000u) == 0x80000000u && end < base)
        {
            s_s.thrLo[n] = end & CX_RAM_MASK;
            s_s.thrHi[n] = base & CX_RAM_MASK;
            n++;
        }
        else s_s.thrAll = 1;
        t = cx_load_be32(ra + o + 0x2FC);
    }
    s_s.nThr = n;
    if (s_s.plat.logMerge)
    {
        static int s_shown;
        if (!s_shown++)
        {
            u32 k;
            CX_INFO("[split] %u thread stacks%s (list head %08X)", n, s_s.thrAll ? ", list not understood: any page may hold one" : "",
                    cx_load_be32(ra + ((s_s.cfg.threadPtr - 8) & CX_RAM_MASK)));
            for (k = 0; k < n; k++) CX_INFO("[split]   stack %08X-%08X", 0x80000000u + s_s.thrLo[k], 0x80000000u + s_s.thrHi[k]);
        }
    }
}

static int in_stack(u32 a, u32 len)
{
    u32 k;
    if (s_s.thrAll) return 1;
    for (k = 0; k < s_s.nThr; k++)
        if (a + len > s_s.thrLo[k] && a < s_s.thrHi[k]) return 1;
    return 0;
}

static int a_fork(CxGekko *a)
{
    CxSystem *s = s_s.sys, *sb = s_s.sysB;
    CxGekko *b = cpu_b();
    u8 *ra = s->bus.ram;
    u32 th, sp, base, end, k;
    u64 t0;
    if (s_s.tramp)
    {
        g_cxSplitStats.refusedBusy++;
        return 0;
    }
    if (s_s.jobOut && a_join(a, s_s.cfg.forkPc)) return 1;
    if (s_s.dropHeld || s_s.off)
    {
        cx_gpu_split_drop();
        s_s.dropHeld = 0;
    }
    if (s_s.off && s_s.offAt)
    {
        u32 sh = s_s.offCount > 5 ? 4 : s_s.offCount - 1;
        if (a->cycles - s_s.offAt > ((u64)OFF_MCYCLES * 1000000u << sh))
        {
            CX_INFO("[split] on again %u s after a series of stops (series %u)", (unsigned)((a->cycles - s_s.offAt) / 486000000u), s_s.offCount);
            s_s.off = 0;
            s_s.offAt = 0;
            s_s.aborts = 0;
        }
    }
    if (s_s.paused || s_s.off)
    {
        g_cxSplitStats.refusedBusy++;
        return 0;
    }
    if (s_s.memEvent || s_s.memB)
    {
        STRACE("no fork: allocator calls since the last one (%s)", STR_HEAD, s_s.memEvent ? s_s.memB ? "both CPUs" : "A" : "B");
        s_s.memEvent = 0;
        s_s.memB = 0;
        s_s.memPending = 1;
        g_cxSplitStats.memAlone++;
        return 0;
    }
    if ((a->msr & (CX_MSR_FP | CX_MSR_DR | CX_MSR_IR)) != (CX_MSR_FP | CX_MSR_DR | CX_MSR_IR))
    {
        g_cxSplitStats.refusedCpu++;
        return 0;
    }
    sp = a->gpr[1];
    th = cx_load_be32(ra + (s_s.cfg.threadPtr & CX_RAM_MASK));
    if ((th & 0xFE000003u) != 0x80000000u || (th & CX_RAM_MASK) + 0x310 > CX_RAM_SIZE)
    {
        g_cxSplitStats.refusedCpu++;
        return 0;
    }
    base = cx_load_be32(ra + (th & CX_RAM_MASK) + 0x304);
    end = cx_load_be32(ra + (th & CX_RAM_MASK) + 0x308);
    if ((base & 0xFE000000u) != 0x80000000u || sp >= base || sp <= end || base - sp > STK_LIVE_MAX || (sp & 3))
    {
        g_cxSplitStats.refusedCpu++;
        return 0;
    }
    if (s_s.tJoinEnd) g_cxSplitStats.endTicks += ticks() - s_s.tJoinEnd;
    s_s.tJoinEnd = 0;
    collect_stacks(ra);
    if (s->jit) cx_jit_gather_drain(s->jit);
    if (!cx_gpu_split_ready(s))
    {
        STRACE("fork refused: GPU not ready (held %u)", STR_HEAD, cx_gpu_split_held());
        g_cxSplitStats.refusedGpu++;
        return 0;
    }
    wait_state(S_IDLE, &g_cxSplitStats.waitSync);
    if (s_s.quit) return 0;
    STRACE("fork %llu (sp %08X)", STR_HEAD, (unsigned long long)g_cxSplitStats.forks + 1, sp);
    t0 = ticks();
    if (s_s.prevFork && a->cycles - s_s.prevFork > GAP_CYCLES)
    {
        static int s_shown;
        if (s_shown++ < 8)
            CX_INFO("[split] fork %llu: none for %u Mcycles (another scene): %u predictions dropped, the next forks in step",
                    (unsigned long long)g_cxSplitStats.forks + 1, (unsigned)((a->cycles - s_s.prevFork) / 1000000u), s_s.nPred);
        relearn(1, 0x7FFFFFFF);
    }
    else if (s_s.plat.freshEvery && s_s.nFork && !(s_s.nFork % s_s.plat.freshEvery)) relearn(1, 0x7FFFFFFF);
    if (s_s.memPending)
    {
        static int s_shown;
        if (s_shown++ < 4)
            CX_INFO("[split] fork %llu: the first one after allocator calls: %u predictions dropped, the next forks in step",
                    (unsigned long long)g_cxSplitStats.forks + 1, s_s.nPred);
        STRACE("fork %llu after allocator calls: %u predictions dropped, in step", STR_HEAD, (unsigned long long)g_cxSplitStats.forks + 1, s_s.nPred);
        g_cxSplitStats.memRelearns++;
        s_s.memPending = 0;
        relearn(1, 0x7FFFFFFF);
    }
    if (s_s.nBulk)
    {
        bulk_drop_preds();
        bulk_drop_dlast();
    }
    s_s.prevFork = a->cycles;
    g_cxSplitStats.residPages += sync_pass();
    s_s.forkSp = sp;
    s_s.stkEnd = end;
    s_s.stkBase = base;
    s_s.stkLen = base - sp < STK_WIN ? base - sp : (u32)STK_WIN;
    memcpy(s_s.ramB + (sp & CX_RAM_MASK), ra + (sp & CX_RAM_MASK), base - sp);
    memcpy(s_s.base + (sp & CX_RAM_MASK), ra + (sp & CX_RAM_MASK), base - sp);
    if (s_s.plat.verify) verify(sp);
    memcpy(s_s.forkStack, ra + (sp & CX_RAM_MASK), s_s.stkLen);
    memcpy(s_s.sysB->bus.l1, s->bus.l1, CX_L1_SIZE);
    if (s_s.learn)
    {
        u32 lo = s_s.stkEnd & CX_RAM_MASK, hi = s_s.stkBase & CX_RAM_MASK;
        for (k = 0; k < s_s.nDiff;)
        {
            u32 wa = s_s.diff[k].addr & ~3u, n = 1, j, changed = 0;
            while (k + n < s_s.nDiff && (s_s.diff[k + n].addr & ~3u) == wa) n++;
            if (!(wa >= lo && wa < hi) && !(s_s.nBulk && in_bulk(wa)))
            {
                for (j = 0; j < n; j++) changed |= ra[s_s.diff[k + j].addr] != s_s.diff[k + j].val;
                for (j = 0; j < n && changed; j++)
                {
                    const Diff *d = &s_s.diff[k + j];
                    if (pred_find(d->addr)) continue;
                    merge_log("written by both (in step), predicted from now on (base, A, B)", d->addr, d->base, ra[d->addr], d->val);
                    pred_add(d->addr, d->val);
                }
            }
            k += n;
        }
        s_s.learn = 0;
    }
    s_s.nBulk = 0;
    if (s_s.stkPredSp == sp)
        for (k = 0; k < s_s.nStkPred; k++) ra[s_s.stkPred[k].addr] = s_s.stkPred[k].val;
    for (k = 0; k < s_s.nPred; k++)
    {
        Pred *e = &s_s.preds[k];
        e->applied = e->val;
        e->old = ra[e->addr];
        if (ra[e->addr] != e->val)
        {
            ra[e->addr] = e->val;
            g_cxSplitStats.predApplied++;
        }
    }
    s_s.strmLen = 0;
    s_s.forkPipe = s->gpu.gatherCount;
    if (s->gpu.gatherCount)
    {
        memcpy(s_s.strm, s->gpu.gatherPipe, s->gpu.gatherCount);
        s_s.strmLen = s->gpu.gatherCount;
        s->gpu.gatherCount = 0;
    }
    s_s.fed = 0;
    s_s.nMsg = 0;
    s_s.holdLen = 0;
    sb->pi = s->pi;
    sb->gpu.fifoBase = s->gpu.fifoBase;
    sb->gpu.fifoEnd = s->gpu.fifoEnd;
    sb->gpu.fifoHi = s->gpu.fifoHi;
    sb->gpu.fifoLo = s->gpu.fifoLo;
    sb->gpu.fifoBp = s->gpu.fifoBp;
    sb->gpu.cpCtrl = s->gpu.cpCtrl;
    sb->gpu.cpStatus = s->gpu.cpStatus;
    {
        CxBus *bus = b->bus;
        if (s_s.batGen != a->batGen + 1) copy_bats(a);
        *b = *a;
        b->bus = bus;
        b->ibat = s_s.ibat;
        b->dbat = s_s.dbat;
        cx_sched_init(&b->sched);
        b->onEvent = NULL;
        b->eventCtx = NULL;
        b->exceptions = 0;
        b->stop = 0;
        b->reserve = 0;
        b->pc = b->npc = s_s.cfg.forkPc;
    }
    for (k = 0; k < 18; k++) s_s.forkNv[k] = a->gpr[14 + k];
    if (sb->jit && s->jit)
    {
        u64 gen = s->jit->stats.invalidations + s->jit->stats.flushes;
        if (gen != s_s.jitGenA)
        {
            s_s.jitGenA = gen;
            cx_jit_reset(sb->jit);
        }
    }
    s_s.bStartCycles = a->cycles;
    s_s.bDone = s_s.bAbort = 0;
    s_s.jobOut = 1;
    cx_gpu_split_gate(s, 0);
    g_cxSplitStats.forks++;
    s_s.tForkEnd = ticks();
    g_cxSplitStats.forkTicks += s_s.tForkEnd - t0;
    s_s.nFork++;
    s_s.step = s_s.stepLeft > 0;
    if (s_s.step && s_s.stepLeft != 0x7FFFFFFF) s_s.stepLeft--;
    if (!s_s.step && s_s.cfg.stepPtr)
    {
        u32 p = cx_load_be32(s->bus.ram + (s_s.cfg.stepPtr & CX_RAM_MASK)) + s_s.cfg.stepOff;
        if ((p & 0x3FFFFFFFu) < CX_RAM_SIZE - 2 && cx_load_be16(s->bus.ram + (p & CX_RAM_MASK)))
        {
            s_s.step = 1;
            g_cxSplitStats.stepRule++;
        }
    }
    set_state(S_RUN);
    wake_b();
    a->pc = a->npc = s_s.cfg.endPc;
    if (s_s.step)
    {
        a_join(a, s_s.cfg.endPc);
        if (s_s.bAbort)
        {
            u32 so = sp & CX_RAM_MASK;
            for (k = s_s.nPred; k-- > 0;) ra[s_s.preds[k].addr] = s_s.preds[k].old;
            if (s_s.stkPredSp == sp)
                for (k = 0; k < s_s.nStkPred; k++) ra[s_s.stkPred[k].addr] = s_s.forkStack[s_s.stkPred[k].addr - so];
            cx_gpu_split_drop();
            s_s.dropHeld = 0;
            cx_gpu_split_gate(s, 1);
            s_s.learn = 0;
            a->pc = a->npc = s_s.cfg.forkPc;
            return 0;
        }
        s_s.learn = 1;
        for (k = 0; k < s_s.nStkPred; k++) ra[s_s.stkPred[k].addr] = s_s.stkPred[k].val;
    }
    return 1;
}

static void pump(int final)
{
    u32 avail, whole;
    cx_lwsync();
    avail = s_s.strmLen;
    whole = avail & ~31u;
    if (whole <= s_s.fed || (!final && whole - s_s.fed < FEED_PIECE)) return;
    {
        u64 t0 = ticks();
        while (s_s.fed < whole)
        {
            u32 n = whole - s_s.fed;
            if (n > FEED_PIECE) n = FEED_PIECE;
            cx_gpu_split_feed(s_s.sys, s_s.strm + s_s.fed, n, s_s.ramB);
            s_s.fed += n;
        }
        g_cxSplitStats.pumpTicks += ticks() - t0;
    }
}

u64 cx_split_stop_at(CxGekko *c, u64 end)
{
    if (c != cpu_a() || !s_s.jobOut) return end;
    if (c->cycles - s_s.bStartCycles > 50000000u && s_s.lateFork != g_cxSplitStats.forks)
    {
        static int s_shown;
        s_s.lateFork = g_cxSplitStats.forks;
        if (s_shown++ < 3)
            CX_WARN("[split] fork %llu: no join after %u Mcycles (pc %08X lr %08X): does the game wait for the GPU before the join?",
                    (unsigned long long)g_cxSplitStats.forks, (unsigned)((c->cycles - s_s.bStartCycles) / 1000000u), c->pc, c->lr);
    }
    if (!s_s.plat.pumpCycles) return end;
    if (!s_s.bAbort) pump(0);
    return end < c->cycles + s_s.plat.pumpCycles ? end : c->cycles + s_s.plat.pumpCycles;
}

static void merge_log(const char *what, u32 addr, u32 a, u32 b, u32 c)
{
    if (!s_s.plat.logMerge) return;
    s_s.plat.logMerge--;
    CX_INFO("[split] fork %llu: %s at %08X (%02X %02X %02X)", (unsigned long long)g_cxSplitStats.forks, what, 0x80000000u + addr, a, b, c);
}

static void merge(void)
{
    u8 *ra = s_s.sys->bus.ram;
    const u8 *rb = s_s.ramB;
    u16 *ca = cards_a();
    u32 lo = s_s.stkEnd & CX_RAM_MASK, hi = s_s.stkBase & CX_RAM_MASK, k, merged = 0, wrong = 0, hsFull = 0;
    u64 tp = ticks(), tq;
    bulk_drop_preds();
    for (k = 0; k < s_s.nPred; k++)
    {
        if (k + 12 < s_s.nPred)
        {
            SP_PREFETCH(ra + s_s.preds[k + 12].addr);
            SP_PREFETCH(rb + s_s.preds[k + 12].addr);
        }
        s_s.preds[k].hit = ra[s_s.preds[k].addr] != s_s.preds[k].applied;
        if (s_s.preds[k].hit && !hs_add(s_s.preds[k].addr & ~3u)) hsFull = 1;
    }
    tq = ticks(); g_cxSplitStats.mergePart[0] += tq - tp; tp = tq;
    for (k = 0; k < s_s.nPred; k++)
    {
        Pred *e = &s_s.preds[k];
        u8 vb = rb[e->addr];
        if (e->hit) ca[e->addr >> 12] = 0;
        else if (e->applied != vb)
        {
            if (hsFull ? word_hit(e->addr) : hs_has(e->addr & ~3u)) ca[e->addr >> 12] = 0;
            else
            {
                merge_log("prediction wrong, B's taken (predicted, B)", e->addr, e->applied, vb, 0);
                ra[e->addr] = vb;
                wrong++;
                if (e->late)
                {
                    dl_reset(e->addr & ~3u);
                    e->dead = 1;
                    s_s.predDead = 1;
                    s_s.lateDropped++;
                }
            }
        }
        e->seen = 0;
    }
    g_cxSplitStats.predWrong += wrong;
    for (k = 0; k < s_s.nHit; k++) s_s.hitSet[s_s.hitSlot[k]] = 0;
    s_s.nHit = 0;
    tq = ticks(); g_cxSplitStats.mergePart[1] += tq - tp; tp = tq;
    for (k = 0; k < s_s.nDiff;)
    {
        u32 wa = s_s.diff[k].addr & ~3u, n = 1, j, aWrote = 0;
        u8 base[4];
        int wp;
        if (k + MERGE_AHEAD < s_s.nDiff)
        {
            SP_PREFETCH(ra + s_s.diff[k + MERGE_AHEAD].addr);
            SP_PREFETCH(rb + s_s.diff[k + MERGE_AHEAD].addr);
            SP_PREFETCH(&s_s.diff[k + MERGE_AHEAD] + 16);
        }
        while (k + n < s_s.nDiff && (s_s.diff[k + n].addr & ~3u) == wa) n++;
        if (wa >= lo && wa < hi)
        {
            k += n;
            continue;
        }
        if (s_s.nBulk && in_bulk(wa))
        {
            g_cxSplitStats.bulkWords++;
            k += n;
            continue;
        }
        wp = word_pred(wa);
        if (!wp)
        {
            u32 av = cx_load_be32(ra + wa), basev = cx_load_be32(rb + wa);
            for (j = 0; j < n; j++)
            {
                u32 sh = 24 - 8 * (s_s.diff[k + j].addr & 3);
                basev = (basev & ~(0xFFu << sh)) | ((u32)s_s.diff[k + j].base << sh);
            }
            if (av == basev)
            {
                for (j = 0; j < n; j++) ra[s_s.diff[k + j].addr] = s_s.diff[k + j].val;
                merged += n;
                k += n;
                continue;
            }
        }
        for (j = 0; j < 4; j++) base[j] = rb[wa + j];
        for (j = 0; j < n; j++) base[s_s.diff[k + j].addr & 3] = s_s.diff[k + j].base;
        for (j = 0; j < 4 && !aWrote; j++)
            if (ra[wa + j] != base[j])
            {
                const Pred *e = wp ? pred_find(wa + j) : NULL;
                aWrote = e ? e->hit : 1;
            }
        for (j = 0; j < n; j++)
        {
            const Diff *d = &s_s.diff[k + j];
            Pred *e = wp ? pred_find(d->addr) : NULL;
            if (e && e->dead && e->late)
            {
                if (aWrote)
                {
                    e->late = 0;
                    e->dead = 0;
                    e->val = d->val;
                    e->seen = 1;
                    ca[d->addr >> 12] = 0;
                }
            }
            else if (e)
            {
                e->val = d->val;
                e->seen = 1;
                e->dead = 0;
            }
            else if (!aWrote)
            {
                ra[d->addr] = d->val;
                merged++;
            }
            else
            {
                if (ra[d->addr] != d->val)
                {
                    merge_log("both wrote, A's kept, predicted from now on (base, A, B)", d->addr, d->base, ra[d->addr], d->val);
                    g_cxSplitStats.conflicts++;
                }
                pred_add(d->addr, d->val);
                ca[d->addr >> 12] = 0;
            }
        }
        k += n;
    }
    g_cxSplitStats.merged += merged;
    for (k = 0; k < s_s.nLate && !s_s.noLate; k++)
    {
        u32 i0 = s_s.late[k], wa, j;
        if (i0 >= s_s.nDiff) continue;
        wa = s_s.diff[i0].addr & ~3u;
        if ((wa >= lo && wa < hi) || (s_s.nBulk && in_bulk(wa))) continue;
        for (j = i0; j < s_s.nDiff && (s_s.diff[j].addr & ~3u) == wa; j++)
        {
            const Diff *d = &s_s.diff[j];
            if (pred_find(d->addr)) continue;
            merge_log("written by both on different pictures, predicted from now on (base, A, B)", d->addr, d->base, ra[d->addr], d->val);
            {
                u32 at = s_s.nPred;
                pred_add(d->addr, d->val);
                if (s_s.nPred > at) s_s.preds[at].late = 1;
            }
            s_s.lateBytes++;
        }
    }
    tq = ticks(); g_cxSplitStats.mergePart[2] += tq - tp; tp = tq;
    for (k = 0; k < s_s.nPred; k++)
    {
        Pred *e = &s_s.preds[k];
        if (e->seen) e->age = 0;
        else if (++e->age > PRED_AGE && !e->dead)
        {
            e->dead = 1;
            s_s.predDead = 1;
        }
    }
    if (s_s.predDead) pred_compact();
    g_cxSplitStats.mergePart[3] += ticks() - tp;
}

static int tramp_next(CxGekko *a)
{
    u32 k;
    if (s_s.trampI < s_s.trampN)
    {
        const Msg *m = &s_s.msgs[s_s.trampI++];
        STRACE("deferred call %u/%u: pc %08X r3 %08X r4 %08X r5 %08X", STR_HEAD, s_s.trampI, s_s.trampN, m->pc, m->r3, m->r4, m->r5);
        a->gpr[3] = m->r3;
        a->gpr[4] = m->r4;
        a->gpr[5] = m->r5;
        a->lr = s_s.cfg.trampPc;
        a->pc = a->npc = m->pc;
        g_cxSplitStats.msgs++;
        return 1;
    }
    for (k = 0; k < 13; k++) a->gpr[k] = s_s.saveGpr[k];
    a->lr = s_s.saveLr;
    a->ctr = s_s.saveCtr;
    a->cr = s_s.saveCr;
    a->xer = s_s.saveXer;
    s_s.tramp = 0;
    cx_gpu_split_gate(s_s.sys, 1);
    a->pc = a->npc = s_s.trampRet;
    return 1;
}

static int a_join(CxGekko *a, u32 ret)
{
    CxSystem *s = s_s.sys;
    u64 t0;
    u32 whole, tail, k;
    int aborted;
    if (!s_s.jobOut) return 0;
    if (s_s.tForkEnd) g_cxSplitStats.updTicks += ticks() - s_s.tForkEnd;
    wait_state(S_DONE, &g_cxSplitStats.waitJoin);
    if (s_s.quit) return 0;
    t0 = ticks();
    aborted = s_s.bAbort != 0;
    if (s->jit) cx_jit_gather_drain(s->jit);
    if (!aborted) pump(1);
    else if (s_s.fed) cx_gpu_split_cut(s);
    cx_gpu_split_finish(s);
    whole = s_s.fed;
    tail = aborted ? 0 : s_s.strmLen - whole;
    cx_gpu_split_account(s, whole / 32);
    g_cxSplitStats.streamBytes += whole;
    s_s.jobOut = 0;
    if (tail)
    {
        memcpy(s->gpu.gatherPipe, s_s.strm + whole, tail);
        s->gpu.gatherCount = tail;
    }
    else if (aborted && !whole && s_s.forkPipe)
    {
        memcpy(s->gpu.gatherPipe, s_s.strm, s_s.forkPipe);
        s->gpu.gatherCount = s_s.forkPipe;
    }
    if (s_s.holdLen)
    {
        cx_gpu_gather_bytes(s, s_s.hold, s_s.holdLen);
        s_s.holdLen = 0;
    }
    if (aborted)
    {
        if (s_s.aborts && a->cycles - s_s.lastAbort > (u64)ABORT_FAR_MCYCLES * 1000000u) s_s.aborts = 0;
        s_s.lastAbort = a->cycles;
        s_s.aborts++;
        g_cxSplitStats.aborts++;
        s_s.dropHeld = 1;
        s_s.nMsg = 0;
        CX_WARN("[split] B stopped (reason %X at %08X, lr %08X): %s%s", s_s.abortWhy, s_s.abortPc, cpu_b()->lr,
                s_s.step ? "the first CPU draws this picture" : "this picture's draw is dropped", s_s.aborts >= ABORT_MAX || whole ? "; split off for a while" : "");
        if (s_s.aborts >= ABORT_MAX || whole)
        {
            s_s.off = 1;
            s_s.offAt = s_s.abortWhy == 6 ? 0 : a->cycles ? a->cycles : 1;
            s_s.offCount++;
        }
        relearn(0, 0x7FFFFFFF);
        {
            u32 sp = cpu_b()->gpr[1], ch[8], n = 0;
            while (n < 8 && (sp & 0x3FFFFFFFu) < CX_RAM_SIZE - 8 && sp)
            {
                u32 up = cx_load_be32(s_s.ramB + (sp & CX_RAM_MASK));
                if ((up & 0x3FFFFFFFu) >= CX_RAM_SIZE - 8 || up <= sp) break;
                ch[n++] = cx_load_be32(s_s.ramB + (up & CX_RAM_MASK) + 4);
                sp = up;
            }
            while (n < 8) ch[n++] = 0;
            CX_WARN("[split]   called from %08X %08X %08X %08X %08X %08X %08X %08X (r3 %08X r4 %08X)", ch[0], ch[1], ch[2], ch[3], ch[4],
                    ch[5], ch[6], ch[7], cpu_b()->gpr[3], cpu_b()->gpr[4]);
            for (n = 26; n < 32; n++)
            {
                u32 v = cpu_b()->gpr[n], o = v & CX_RAM_MASK;
                const u8 *pa = s_s.sys->bus.ram + o, *pb = s_s.ramB + o;
                if ((v & 0xFE000000u) != 0x80000000u || o + 16 > CX_RAM_SIZE)
                {
                    CX_WARN("[split]   r%u %08X", n, v);
                    continue;
                }
                CX_WARN("[split]   r%u %08X: B %08X %08X %08X %08X, A %08X %08X %08X %08X, page %s, A's mark %04X%s", n, v, cx_load_be32(pb),
                        cx_load_be32(pb + 4), cx_load_be32(pb + 8), cx_load_be32(pb + 12), cx_load_be32(pa), cx_load_be32(pa + 4),
                        cx_load_be32(pa + 8), cx_load_be32(pa + 12), memcmp(s_s.sys->bus.ram + (o & ~4095u), s_s.ramB + (o & ~4095u), PAGE) ? "differs" : "same",
                        cards_a()[o >> 12], in_stack(o, 1) ? ", a stack" : "");
            }
        }
    }
    else
    {
        const CxGekko *b = cpu_b();
        u64 tm = ticks();
        merge();
        g_cxSplitStats.mergeTicks += ticks() - tm;
        for (k = 0; k < 18; k++)
            if (b->gpr[14 + k] != s_s.forkNv[k] && k != 10)
            {
                static int s_shown;
                if (s_shown++ < 4) CX_WARN("[split] r%u changed in D: %08X -> %08X", 14 + k, s_s.forkNv[k], b->gpr[14 + k]);
            }
    }
    STRACE("join %llu at %08X: %s, %u calls for A, stream %u B (tail %u), held %u", STR_HEAD, (unsigned long long)g_cxSplitStats.forks, ret,
           aborted ? "ABORTED" : "ok", s_s.nMsg, whole, tail, cx_gpu_split_held());
    g_cxSplitStats.joins++;
    s_s.tJoinEnd = ticks();
    g_cxSplitStats.joinTicks += s_s.tJoinEnd - t0;
    set_state(S_SYNC);
    wake_b();
    if (!aborted && s_s.nMsg)
    {
        for (k = 0; k < 13; k++) s_s.saveGpr[k] = a->gpr[k];
        s_s.saveLr = a->lr;
        s_s.saveCtr = a->ctr;
        s_s.saveCr = a->cr;
        s_s.saveXer = a->xer;
        s_s.tramp = 1;
        s_s.trampRet = ret;
        s_s.trampI = 0;
        s_s.trampN = s_s.nMsg;
        return tramp_next(a);
    }
    if (!aborted) cx_gpu_split_gate(s, 1);
    return 0;
}

static int a_sync(CxGekko *a, u32 pc)
{
    static int s_shown;
    if (!s_s.jobOut) return 0;
    if (s_shown < 4)
    {
        s_shown++;
        CX_INFO("[split] fork %llu: the game waits for the GPU at %08X (from %08X) before the join: joined there",
                (unsigned long long)g_cxSplitStats.forks, pc, a->lr);
    }
    return a_join(a, pc);
}

static int a_mem(CxGekko *a, u32 pc)
{
    static int s_shown;
    if (s_s.plat.noMem) return 0;
    s_s.memEvent = 1;
    if (!s_s.jobOut || s_s.tramp) return 0;
    g_cxSplitStats.memJoins++;
    if (s_shown < 4)
    {
        s_shown++;
        CX_INFO("[split] fork %llu: the game's allocator at %08X (from %08X) before the join: joined there",
                (unsigned long long)g_cxSplitStats.forks, pc, a->lr);
    }
    STRACE("allocator at %08X (from %08X): join", STR_HEAD, pc, a->lr);
    return a_join(a, pc);
}

int cx_split_pc(CxGekko *c)
{
    u32 pc = c->pc;
    if (c == cpu_a())
    {
        if (pc == s_s.cfg.forkPc) return a_fork(c);
        if (pc == s_s.cfg.joinPc) return a_join(c, pc);
        if (pc == s_s.cfg.trampPc && s_s.tramp) return tramp_next(c);
        if (s_s.jobOut && is_sync_pc(pc)) return a_sync(c, pc);
        if (is_mem_pc(pc)) return a_mem(c, pc);
        if (pc == s_s.cfg.sendMsgPc && c->gpr[5]) STRACE("A: OSSendMessage(%08X, %08X, %u) from %08X", STR_HEAD, c->gpr[3], c->gpr[4], c->gpr[5], c->lr);
        return 0;
    }
    if (c == cpu_b() && (pc == s_s.cfg.endPc || pc == s_s.cfg.sendMsgPc || (pc == s_s.cfg.wakePc && pc) || is_abort_pc(pc) || is_mem_pc(pc)))
        return b_hook(c, pc);
    return 0;
}

int cx_split_hook_kind(CxJit *j, u32 pc)
{
    if (j == s_s.sys->jit)
        return pc == s_s.cfg.forkPc || pc == s_s.cfg.joinPc || pc == s_s.cfg.trampPc || is_sync_pc(pc) || is_mem_pc(pc) ||
               (g_cxSplitTrace && pc == s_s.cfg.sendMsgPc);
    if (s_s.sysB && j == s_s.sysB->jit)
        return pc == s_s.cfg.endPc || pc == s_s.cfg.sendMsgPc || (pc == s_s.cfg.wakePc && pc) || is_abort_pc(pc) || is_mem_pc(pc);
    return 0;
}

int cx_split_hook(CxGekko *c, u32 pc)
{
    if (c == cpu_a())
    {
        c->pc = c->npc = pc;
        if (pc == s_s.cfg.forkPc) return a_fork(c);
        if (pc == s_s.cfg.joinPc) return a_join(c, pc);
        if (pc == s_s.cfg.trampPc && s_s.tramp) return tramp_next(c);
        if (s_s.jobOut && is_sync_pc(pc)) return a_sync(c, pc);
        if (is_mem_pc(pc)) return a_mem(c, pc);
        if (pc == s_s.cfg.sendMsgPc && c->gpr[5]) STRACE("A: OSSendMessage(%08X, %08X, %u) from %08X", STR_HEAD, c->gpr[3], c->gpr[4], c->gpr[5], c->lr);
        return 0;
    }
    if (c == cpu_b()) return b_hook(c, pc);
    return 0;
}

int cx_split_exception(CxGekko *c, u32 vector, u32 srr0)
{
    if (!s_s.sysB || c != cpu_b()) return 0;
    if (vector == 0xC00)
    {
        c->pc = c->npc = srr0;
        return 1;
    }
    b_abort(0x1000 | vector, srr0);
    return 1;
}

void cx_split_pause(int on) { s_s.paused = on; }

int cx_split_idle(void)
{
    if (!g_cxSplitOn) return 1;
    cx_lwsync();
    return !s_s.jobOut && !s_s.tramp && s_s.state == S_IDLE && !cx_gpu_split_held();
}

static volatile u32 s_lockFlag[2], s_lockTurn;
static void compile_lock(CxJit *j, int on)
{
    int me = s_s.sysB && j == s_s.sysB->jit, other = 1 - me;
    if (!on)
    {
        cx_lwsync();
        s_lockFlag[me] = 0;
        return;
    }
    s_lockFlag[me] = 1;
    s_lockTurn = (u32)other;
    cx_sync();
    while (s_lockFlag[other] && s_lockTurn == (u32)other && !s_s.quit)
    {
        pause_once();
        cx_sync();
    }
    cx_lwsync();
}

int cx_split_begin(CxSystem *s, const CxSplitConfig *cfg, const CxSplitPlatform *plat)
{
    CxBus *bus;
    u32 k, nb = 1u << (32 - CX_BAT_SHIFT);
    if (g_cxSplitOn || g_cxWii) return -1;
    memset(&s_s, 0, sizeof(s_s));
    memset(&g_cxSplitStats, 0, sizeof(g_cxSplitStats));
    s_s.sys = s;
    s_s.cfg = *cfg;
    s_s.plat = *plat;
    if (plat->fastMem && s->jit && s->jit->fastMem && !g_cxWindow2)
    {
        u32 kb = 0;
        u8 *w = cx_window_reserve(CX_WIN_SIZE, &kb);
        if (w && (cx_window_commit(w, CX_RAM_ALLOC + 0x20000) || cx_window_commit(w + CX_WIN_L1, 0x10000)))
        {
            cx_window_free(w, CX_WIN_SIZE);
            w = NULL;
        }
        if (w)
        {
            g_cxWindow2 = s_s.winB = w;
            CX_INFO("[split] the second CPU's RAM in a fastmem window at %08X (%u KB pages)", (u32)(uintptr_t)w, kb);
        }
        else CX_WARN("[split] no fastmem window for the second CPU (its loads and stores test for RAM)");
    }
    s_s.ramB = s_s.winB ? s_s.winB : (u8 *)cx_big_alloc(CX_RAM_ALLOC + CX_L1_WINDOW + 16);
    s_s.sysB = (CxSystem *)malloc(sizeof(CxSystem));
    s_s.ibat = (u32 *)malloc(nb * sizeof(u32));
    s_s.dbat = (u32 *)malloc(nb * sizeof(u32));
    {
        int n = plat->stepForks ? plat->stepForks : 4;
        s_s.stepLeft = n > 0 ? n : 0;
    }
    s_s.strmCap = plat->streamKb && plat->streamKb * 1024u < (u32)STREAM_CAP ? plat->streamKb * 1024u : (u32)STREAM_CAP;
    s_s.strm = (u8 *)malloc(STREAM_CAP);
    s_s.diff = (Diff *)malloc((size_t)DIFF_MAX * sizeof(Diff));
    s_s.base = (u8 *)cx_big_alloc(CX_RAM_ALLOC);
    s_s.dlast = (DLast *)calloc((size_t)2 * DL_MAX * sizeof(DLast) + (size_t)CAND_MAX * sizeof(Cand), 1);
    s_s.cand = s_s.dlast ? (Cand *)(s_s.dlast + (size_t)2 * DL_MAX) : NULL;
    s_s.dlCur = 0;
    s_s.nDl = 0;
    s_s.noLate = plat->noLate;
    if (plat->noMem) s_s.cfg.memCount = 0;
    s_s.memLo = 1;
    s_s.memSpan = 0;
    if (s_s.cfg.memCount)
    {
        u32 lo = s_s.cfg.memPc[0], hi = lo;
        for (k = 1; k < s_s.cfg.memCount; k++)
        {
            if (s_s.cfg.memPc[k] < lo) lo = s_s.cfg.memPc[k];
            if (s_s.cfg.memPc[k] > hi) hi = s_s.cfg.memPc[k];
        }
        s_s.memLo = lo;
        s_s.memSpan = hi - lo;
    }
    s_s.stg = (u8 *)malloc((size_t)STG_LINES * LINE);
    s_s.stgOff = (u32 *)malloc((size_t)STG_LINES * sizeof(u32));
    s_s.nStg = 0;
    if (!s_s.stg || !s_s.stgOff)
    {
        free(s_s.stg);
        free(s_s.stgOff);
        s_s.stg = NULL;
        s_s.stgOff = NULL;
    }
    if (!s_s.ramB || !s_s.sysB || !s_s.ibat || !s_s.dbat || !s_s.strm || !s_s.diff || !s_s.base || !s_s.dlast)
    {
        CX_WARN("[split] out of memory: off");
        if (s_s.ramB) free_ram_b();
        free(s_s.sysB);
        free(s_s.ibat);
        free(s_s.dbat);
        free(s_s.strm);
        free(s_s.diff);
        if (s_s.base) cx_big_free(s_s.base);
        free(s_s.dlast);
        free(s_s.stg);
        free(s_s.stgOff);
        memset(&s_s, 0, sizeof(s_s));
        return -1;
    }
    s_s.cardsB = (u16 *)(s_s.ramB + CX_CARD_OFF);
    cx_store_be32(s->bus.ram + (cfg->trampPc & CX_RAM_MASK), 0x48000000u);
    s->bus.cardsOn = 1;
    memcpy(s_s.sysB, s, sizeof(CxSystem));
    s_s.sysB->jit = NULL;
    bus = &s_s.sysB->bus;
    bus->ram = s_s.ramB;
    bus->l1 = s_s.winB ? s_s.winB + CX_WIN_L1 : s_s.ramB + CX_L1_HOST;
    bus->cardsOn = 1;
    bus->codeMap = NULL;
    bus->onCodeWrite = NULL;
    bus->codeCtx = NULL;
    for (k = 0; k < CX_MMIO_BLOCKS; k++)
    {
        bus->mmio[k].read = b_read;
        bus->mmio[k].write = b_write;
        bus->mmio[k].ctx = NULL;
    }
    bus->efb.read = b_read;
    bus->efb.write = b_write;
    bus->efb.ctx = NULL;
    s_s.sysB->cpu.bus = bus;
    cx_sched_init(&s_s.sysB->cpu.sched);
    s_s.sysB->cpu.onEvent = NULL;
    s_s.sysB->cpu.eventCtx = NULL;
    copy_bats(&s->cpu);
    s_s.sysB->cpu.ibat = s_s.ibat;
    s_s.sysB->cpu.dbat = s_s.dbat;
    full_copy();
    g_cxBusMirrorBase = s_s.base;
    memcpy(bus->l1, s->bus.l1, CX_L1_SIZE);
    if (s->jit && plat->execMem)
    {
        CxJit *a = s->jit, *b;
        if (cx_jit_init_secondary(s_s.sysB, plat->execMem, plat->execSize, plat->flushIcache))
        {
            CX_WARN("[split] no recompiler for B: off");
            g_cxBusMirrorBase = NULL;
            s->bus.cardsOn = 0;
            free_ram_b();
            free(s_s.sysB);
            free(s_s.ibat);
            free(s_s.dbat);
            free(s_s.strm);
            free(s_s.diff);
            if (s_s.base) cx_big_free(s_s.base);
        free(s_s.dlast);
            free(s_s.stg);
            free(s_s.stgOff);
            memset(&s_s, 0, sizeof(s_s));
            return -1;
        }
        b = s_s.sysB->jit;
        cx_jit_copy_config(b, a);
        b->hle = plat->hleMaskB ? a->hle : 0;
        b->hleMask = plat->hleMaskB & ~(8u | 512u | 1024u | 2048u | 4096u | 8192u | 16384u);
        b->checkStores = 0;
        b->pollSkip = 0;
        b->rfiNative = 0;
        b->fastMem = s_s.winB != NULL;
        b->noIdle = 1;
        b->idleCalls = 0;
        b->cardOn = 1;
        b->clock = NULL;
        cx_jit_reset(b);
        s_s.jitGenA = a->stats.invalidations + a->stats.flushes;
        g_cxJitLock = compile_lock;
    }
    g_cxGatherRedirect = gather_redirect;
    cx_gpu_split_drop();
    cx_gpu_split_gate(s, 1);
    cx_lwsync();
    g_cxSplitOn = 1;
    if (s->jit)
    {
        s->jit->cardOn = 1;
        cx_jit_reset(s->jit);
        s_s.jitGenA = s->jit->stats.invalidations + s->jit->stats.flushes;
    }
    CX_INFO("[split] on: D %08X-%08X, join %08X, B %s%s", cfg->forkPc, cfg->endPc, cfg->joinPc, s_s.sysB->jit ? "recompiled" : "interpreted",
            plat->verify ? ", verify" : "");
    return 0;
}

void cx_split_end(void)
{
    CxSystem *s = s_s.sys;
    if (!g_cxSplitOn) return;
    cx_split_log();
    s_s.quit = 1;
    cx_sync();
    wake_b();
    while (s_s.running) pause_once();
    g_cxSplitOn = 0;
    g_cxGatherRedirect = NULL;
    g_cxJitLock = NULL;
    cx_gpu_split_finish(s);
    cx_gpu_ring_sync(s);
    cx_gpu_split_drop();
    cx_gpu_split_gate(s, 1);
    cx_gpu_split_ram(NULL);
    g_cxBusMirrorBase = NULL;
    if (s_s.tramp)
    {
        CX_WARN("[split] stopped while sending B's messages: the game thread is lost unless a state is loaded");
    }
    if (s_s.holdLen)
    {
        s_s.jobOut = 0;
        cx_gpu_gather_bytes(s, s_s.hold, s_s.holdLen);
    }
    if (s_s.sysB->jit) cx_jit_free(s_s.sysB);
    s->bus.cardsOn = 0;
    if (s->jit)
    {
        s->jit->cardOn = 0;
        cx_jit_reset(s->jit);
    }
    free_ram_b();
    free(s_s.sysB);
    free(s_s.ibat);
    free(s_s.dbat);
    free(s_s.strm);
    free(s_s.diff);
    if (s_s.base) cx_big_free(s_s.base);
        free(s_s.dlast);
    free(s_s.stg);
    free(s_s.stgOff);
    free(s_s.hold);
    memset(&s_s, 0, sizeof(s_s));
    CX_INFO("[split] off");
}

void cx_split_log(void)
{
    static CxSplitStats s_last;
    CxSplitStats d = g_cxSplitStats;
    u64 n;
    if (!g_cxSplitOn) return;
#define SPL_D(f) d.f -= s_last.f
    SPL_D(forks); SPL_D(joins); SPL_D(refusedGpu); SPL_D(refusedCpu); SPL_D(refusedBusy); SPL_D(aborts);
    SPL_D(waitJoin); SPL_D(waitSync); SPL_D(forkTicks); SPL_D(joinTicks); SPL_D(bTicks); SPL_D(diffTicks); SPL_D(passTicks);
    SPL_D(updTicks); SPL_D(endTicks); SPL_D(lateTicks);
    SPL_D(statLines); SPL_D(statHalfK); SPL_D(statOneK); SPL_D(statWords);
    SPL_D(stagePages); SPL_D(stageLines); SPL_D(prepTicks); SPL_D(mergeTicks); SPL_D(pumpTicks);
    SPL_D(mergePart[0]); SPL_D(mergePart[1]); SPL_D(mergePart[2]); SPL_D(mergePart[3]);
    SPL_D(bCycles); SPL_D(residPages); SPL_D(passPages); SPL_D(bPages); SPL_D(wholePages); SPL_D(lostPages);
    SPL_D(diffBytes); SPL_D(merged); SPL_D(conflicts); SPL_D(predApplied); SPL_D(predWrong); SPL_D(predFull);
    SPL_D(msgs); SPL_D(wakes); SPL_D(streamBytes); SPL_D(heldBytes); SPL_D(verifyPages);
#undef SPL_D
    s_last = g_cxSplitStats;
    n = d.forks ? d.forks : 1;
    if (d.stagePages)
        CX_INFO("[split] early look, per fork: %llu pages compared, %llu lines of 128 bytes set aside, prepare %llu ticks; merge %llu ticks (%llu + %llu + %llu + %llu), pump %llu ticks",
                (unsigned long long)(d.stagePages / n), (unsigned long long)(d.stageLines / n), (unsigned long long)(d.prepTicks / n),
                (unsigned long long)(d.mergeTicks / n), (unsigned long long)(d.mergePart[0] / n), (unsigned long long)(d.mergePart[1] / n),
                (unsigned long long)(d.mergePart[2] / n), (unsigned long long)(d.mergePart[3] / n), (unsigned long long)(d.pumpTicks / n));
    if (s_s.plat.passStat)
        CX_INFO("[split] of the pages copied, per fork: %llu words changed, in %llu lines of 128 bytes, %llu pieces of 512 bytes, %llu of 1 KB",
                (unsigned long long)(d.statWords / n), (unsigned long long)(d.statLines / n), (unsigned long long)(d.statHalfK / n),
                (unsigned long long)(d.statOneK / n));
    CX_INFO("[split] %llu forks (refused: gpu %llu cpu %llu busy %llu; aborts %llu), per fork: ticks fork %llu join %llu wait-join %llu wait-sync %llu, A-update %llu A-end %llu B-late %llu, "
            "B run %llu diff %llu pass %llu, B %llu Kcycles; pages A-resid %llu A-pass %llu B %llu whole %llu lost %llu; bytes diff %llu merged %llu "
            "conflict %llu, pred %u live applied %llu wrong %llu full %llu; msgs %llu (wake-ups left to A: %llu in all), stream %llu B, held %llu B, verify %llu, late %llu (%llu dropped, %llu words looked up); allocator: %llu joins, %llu pictures on one CPU, %llu forks learned again; loads: %llu pieces, %llu words A's, %llu predictions dropped; goop rule: %llu forks in step",
            (unsigned long long)d.forks, (unsigned long long)d.refusedGpu, (unsigned long long)d.refusedCpu, (unsigned long long)d.refusedBusy,
            (unsigned long long)d.aborts, (unsigned long long)(d.forkTicks / n), (unsigned long long)(d.joinTicks / n),
            (unsigned long long)(d.waitJoin / n), (unsigned long long)(d.waitSync / n), (unsigned long long)(d.updTicks / n),
            (unsigned long long)(d.endTicks / n), (unsigned long long)(d.lateTicks / n), (unsigned long long)(d.bTicks / n),
            (unsigned long long)(d.diffTicks / n), (unsigned long long)(d.passTicks / n), (unsigned long long)(d.bCycles / n / 1000),
            (unsigned long long)(d.residPages / n), (unsigned long long)(d.passPages / n), (unsigned long long)(d.bPages / n),
            (unsigned long long)(d.wholePages / n), (unsigned long long)(d.lostPages / n), (unsigned long long)(d.diffBytes / n),
            (unsigned long long)(d.merged / n), (unsigned long long)(d.conflicts / n), s_s.nPred, (unsigned long long)(d.predApplied / n),
            (unsigned long long)(d.predWrong / n), (unsigned long long)d.predFull, (unsigned long long)(d.msgs / n), (unsigned long long)d.wakes,
            (unsigned long long)(d.streamBytes / n), (unsigned long long)(d.heldBytes / n), (unsigned long long)d.verifyPages,
            (unsigned long long)s_s.lateBytes, (unsigned long long)s_s.lateDropped, (unsigned long long)s_s.lateLooked, (unsigned long long)d.memJoins,
            (unsigned long long)d.memAlone, (unsigned long long)d.memRelearns, (unsigned long long)d.bulkPieces, (unsigned long long)d.bulkWords, (unsigned long long)d.bulkPreds,
            (unsigned long long)d.stepRule);
}

int cx_split_config_for(const char *gameId, CxSplitConfig *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    if (!gameId || strncmp(gameId, "GMS", 3)) return 0;
    cfg->forkPc = 0x80299C28u;
    cfg->endPc = 0x80299D08u;
    cfg->joinPc = 0x802A62E0u;
    cfg->sendMsgPc = 0x80346190u;
    cfg->wakePc = 0x803493CCu;
    cfg->abortPc[0] = 0x803492E0u;
    cfg->abortPc[1] = 0x80343FE4u;
    cfg->abortCount = 2;
    cfg->syncPc[0] = 0x8035DAE8u;
    cfg->syncPc[1] = 0x8035DA04u;
    cfg->syncPc[2] = 0x8035DCCCu;
    cfg->syncPc[3] = 0x8035DCF0u;
    cfg->syncCount = 4;
    cfg->stepPtr = 0x8040DED0u;
    cfg->stepOff = 0x70 + 0x28;
    cfg->memPc[0] = 0x802C138Cu;
    cfg->memPc[1] = 0x802C1B14u;
    cfg->memPc[2] = 0x802C1B88u;
    cfg->memPc[3] = 0x802C1C94u;
    cfg->memPc[4] = 0x802C4814u;
    cfg->memPc[5] = 0x802C4AA8u;
    cfg->memPc[6] = 0x802C4FCCu;
    cfg->memPc[7] = 0x802C507Cu;
    cfg->memPc[8] = 0x802C50C4u;
    cfg->memCount = 9;
    cfg->trampPc = 0x80001810u;
    cfg->threadPtr = 0x800000E4u;
    {
        u32 *a[] = { &cfg->forkPc, &cfg->endPc, &cfg->joinPc, &cfg->sendMsgPc, &cfg->wakePc, &cfg->stepPtr }, k, ok = 1;
        for (k = 0; k < sizeof(a) / sizeof(a[0]); k++) ok &= (*a[k] = cx_region_addr(*a[k])) != 0;
        for (k = 0; k < cfg->abortCount; k++) ok &= (cfg->abortPc[k] = cx_region_addr(cfg->abortPc[k])) != 0;
        for (k = 0; k < cfg->syncCount; k++) ok &= (cfg->syncPc[k] = cx_region_addr(cfg->syncPc[k])) != 0;
        for (k = 0; k < cfg->memCount; k++) ok &= (cfg->memPc[k] = cx_region_addr(cfg->memPc[k])) != 0;
        return (int)ok;
    }
}

int cx_split_code_ok(CxSystem *s)
{
    const u8 *ram = s->bus.ram;
    CxSplitConfig c;
    u32 k;
    if (!cx_split_config_for(s->gameId, &c)) return 0;
#define AT(a) cx_load_be32(ram + ((a) & 0x01FFFFFFu))
    if (AT(c.forkPc - 0x3F0) != 0x7C0802A6u || AT(c.forkPc) != 0x3B000000u || AT(c.forkPc + 4) != 0xB3010058u ||
        AT(c.sendMsgPc) != 0x7C0802A6u || AT(c.wakePc) != 0x7C0802A6u || AT(c.wakePc + 0x14) != 0x7C7E1B78u)
        return 0;
    for (k = 0; k < c.syncCount; k++)
        if (AT(c.syncPc[k]) != (k < 2 ? 0x7C0802A6u : 0x546013BAu)) return 0;
    for (k = 0; k < c.memCount; k++)
        if (AT(c.memPc[k]) != 0x7C0802A6u) return 0;
    return AT(c.trampPc) == 0 || AT(c.trampPc) == 0x48000000u;
#undef AT
}
