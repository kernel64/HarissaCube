// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "../system/cx_hle_thp.h"
#include "cx_hw.h"
#include "../jit/cx_jit.h"
#include "../gx/cx_gx_dff.h"
#include "../gx/cx_gx.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#include "../common/cx_mem.h"

#include "../common/cx_atomic.h"
#include "../common/cx_endian.h"
#include "../common/cx_log.h"

enum
{
    CTRL_READ_ENABLE = 1u << 0, CTRL_BP_ENABLE = 1u << 1, CTRL_OVF_INT = 1u << 2, CTRL_UNF_INT = 1u << 3,
    CTRL_LINK = 1u << 4, CTRL_BP_INT = 1u << 5,
    STAT_OVF = 1u << 0, STAT_UNF = 1u << 1, STAT_READ_IDLE = 1u << 2, STAT_CMD_IDLE = 1u << 3, STAT_BP = 1u << 4,
    PE_TOKEN_EN = 1u << 0, PE_FINISH_EN = 1u << 1, PE_TOKEN = 1u << 2, PE_FINISH = 1u << 3
};

static const u32 s_compSize[8] = { 1, 1, 2, 2, 4, 0, 0, 0 };

static u32 attr_size(u32 type, u32 direct)
{
    if (type == 1) return direct;
    if (type == 2) return 1;
    if (type == 3) return 2;
    return 0;
}

static u32 vertex_size(const CxGPU *g, u32 vat)
{
    u32 lo = g->vcdLo, hi = g->vcdHi, a = g->vat[vat][0], b = g->vat[vat][1], c = g->vat[vat][2], size = 0, i;
    u32 bits = lo & 0x1FF;
    static const u32 colorSize[8] = { 2, 3, 4, 2, 3, 4, 4, 4 };
    while (bits)
    {
        size += bits & 1;
        bits >>= 1;
    }
    size += attr_size((lo >> 9) & 3, ((a & 1) ? 3 : 2) * s_compSize[(a >> 1) & 7]);
    {
        u32 type = (lo >> 11) & 3, nbt = (a >> 9) & 1, idx3 = (a >> 31) & 1;
        u32 direct = (nbt ? 9 : 3) * s_compSize[(a >> 10) & 7];
        if (type == 2 || type == 3) size += (type == 2 ? 1 : 2) * ((nbt && idx3) ? 3 : 1);
        else size += attr_size(type, direct);
    }
    size += attr_size((lo >> 13) & 3, colorSize[(a >> 14) & 7]);
    size += attr_size((lo >> 15) & 3, colorSize[(a >> 18) & 7]);
    for (i = 0; i < 8; i++)
    {
        u32 type = (hi >> (2 * i)) & 3, elems, fmt;
        switch (i)
        {
        case 0: elems = (a >> 21) & 1; fmt = (a >> 22) & 7; break;
        case 1: elems = b & 1; fmt = (b >> 1) & 7; break;
        case 2: elems = (b >> 9) & 1; fmt = (b >> 10) & 7; break;
        case 3: elems = (b >> 18) & 1; fmt = (b >> 19) & 7; break;
        case 4: elems = (b >> 27) & 1; fmt = (b >> 28) & 7; break;
        case 5: elems = (c >> 5) & 1; fmt = (c >> 6) & 7; break;
        case 6: elems = (c >> 14) & 1; fmt = (c >> 15) & 7; break;
        default: elems = (c >> 23) & 1; fmt = (c >> 24) & 7; break;
        }
        size += attr_size(type, (elems ? 2 : 1) * s_compSize[fmt]);
    }
    return size;
}

int g_cxPeTokLog;
u32 g_cxGpuLate;
u64 g_cxGpuLateN, g_cxGpuLateEvents, g_cxGpuLateIdle, g_cxGpuLateMax;
u32 g_cxPeTokSkip[8], g_cxPeTokSkipN;
int g_cxPeSync, g_cxPeSyncForce = -1;
int g_cxXfSnap;
u64 g_cxXfSnaps;

static void pe_update_interrupts(CxSystem *s)
{
    CxGPU *g = &s->gpu;
    cx_pi_set_interrupt(s, CX_INT_PE_TOKEN, g->peSignalToken && (g->peCtrl & PE_TOKEN_EN));
    cx_pi_set_interrupt(s, CX_INT_PE_FINISH, g->peSignalFinish && (g->peCtrl & PE_FINISH_EN));
}

u64 g_cxPeSyncs, g_cxPeSyncParse, g_cxPeSyncDrain, g_cxPeSyncBytes, g_cxPeMarks, g_cxPeDrawnWaits, g_cxPeDrawnTicks;
u32 g_cxGpuLatencyGame;
int g_cxGpuLatencyForce;
u32 g_cxGpuLatencyBig;
int g_cxPeMark = 1;

static void pe_raise(CxSystem *s)
{
    if (s->gpu.peEventRaised) return;
    s->gpu.peEventRaised = 1;
    cx_sched_set(&s->cpu.sched, CX_EV_PE, s->cpu.cycles + 500);
}

static void parser_deliver(CxSystem *s, int all);
static void parser_sync(CxSystem *s);
static void parser_schedule(CxSystem *s);

enum { TOKQ = 1024 };
static u32 s_tokQ[TOKQ];
static volatile u32 s_tokWr, s_tokRd;
static int s_tokOn;
struct HeldPe
{
    u32 token, mark;
    u8 hasToken, tokenInt, finishes, hasMark;
};
enum { HELD_MAX = 256 };
static HeldPe s_held[HELD_MAX];
static u32 s_heldRd, s_heldWr;
static u8 s_qSplit[CX_GPU_PARSER_QUEUE];
static u32 s_chunkArg;
static volatile u32 s_splitSent, s_splitDone;
static u8 *s_splitRam;
static int s_splitOpen;
static volatile u32 s_splitEndSent, s_splitDrawn;
static u8 *s_ringHomeRam;

static int s_heldGate;

int g_cxSplitTrace;
u32 g_cxSplitTraceFrom;
#define STRACE(s, ...)                                                        \
    do                                                                        \
    {                                                                         \
        if (g_cxSplitTrace > 0 && (s)->frames >= g_cxSplitTraceFrom)          \
        {                                                                     \
            g_cxSplitTrace--;                                                 \
            CX_INFO("[strace] f%u c%llu " __VA_ARGS__);                       \
        }                                                                     \
    } while (0)
#define STR_HEAD(s) (unsigned)(s)->frames, (unsigned long long)(s)->cpu.cycles

static void held_push(const CxGpuParserResult *r)
{
    u32 k;
    cx_lwsync();
    for (k = 0; k < r->tokens && s_tokRd != s_tokWr; k++)
    {
        u32 t = s_tokQ[s_tokRd % TOKQ];
        s_tokRd = s_tokRd + 1;
        if (s_heldWr - s_heldRd < HELD_MAX)
        {
            HeldPe *e = &s_held[s_heldWr++ % HELD_MAX];
            e->token = t & 0xFFFF;
            e->hasToken = 1;
            e->tokenInt = (u8)(t >> 16);
            e->finishes = 0;
            e->hasMark = 0;
        }
    }
    if (r->finishes && s_heldWr - s_heldRd < HELD_MAX)
    {
        HeldPe *e = &s_held[s_heldWr++ % HELD_MAX];
        e->token = 0;
        e->hasToken = e->tokenInt = 0;
        e->finishes = (u8)r->finishes;
        e->hasMark = 0;
    }
}

static int held_own(u32 token, int hasToken, int tokenInt, u32 finishes, u32 mark, int hasMark)
{
    HeldPe *e;
    if (!s_heldGate || s_heldRd == s_heldWr || s_heldWr - s_heldRd >= HELD_MAX) return 0;
    e = &s_held[s_heldWr++ % HELD_MAX];
    e->token = token & 0xFFFF;
    e->hasToken = (u8)(hasToken != 0);
    e->tokenInt = (u8)(tokenInt != 0);
    e->finishes = (u8)finishes;
    e->mark = mark;
    e->hasMark = (u8)(hasMark != 0);
    return 1;
}

u32 cx_gpu_split_held(void) { return s_heldWr - s_heldRd; }

void cx_gpu_split_gate(CxSystem *s, int open)
{
    STRACE(s, "gate %d (held %u; fifo wp %08X rp %08X bp %08X ctrl %02X status %02X)", STR_HEAD(s), open, s_heldWr - s_heldRd, s->gpu.fifoWp,
           s->gpu.fifoRp, s->gpu.fifoBp, s->gpu.cpCtrl, s->gpu.cpStatus);
    s_heldGate = open;
    if (open && s_heldRd != s_heldWr && s->cpu.sched.when[CX_EV_PE] > s->cpu.cycles + 3000)
        cx_sched_set(&s->cpu.sched, CX_EV_PE, s->cpu.cycles + 3000);
}

void cx_gpu_split_drop(void)
{
    s_heldRd = s_heldWr;
    s_tokRd = s_tokWr;
}

void cx_gpu_wait_drawn(CxSystem *s)
{
    CxGpuRing *r = s->gpu.ring;
    u32 m;
    if (!r || !r->markWait) return;
    m = r->markWait;
    if ((s32)(r->markDone - m) >= 0) return;
    {
        u64 t0 = s->gpu.clock ? s->gpu.clock() : 0;
        g_cxPeDrawnWaits++;
        while ((s32)(r->markDone - m) < 0)
        {
            if (r->sleeping) r->kick(r->user);
            r->yield(r->user);
        }
        if (s->gpu.clock) g_cxPeDrawnTicks += s->gpu.clock() - t0;
    }
    cx_lwsync();
}

static int token_skipped(u32 token)
{
    u32 i;
    for (i = 0; i < g_cxPeTokSkipN; i++)
        if ((token & (g_cxPeTokSkip[i] >> 16)) == (g_cxPeTokSkip[i] & 0xFFFF)) return 1;
    return 0;
}

void cx_gpu_event(CxSystem *s)
{
    CxGPU *g = &s->gpu;
    if (g->mode == CX_GPU_HANDOFF) parser_deliver(s, 0);
    if (s_heldGate && s_heldRd != s_heldWr && !g->peSignalToken && !g->peTokenIntPending)
    {
        const HeldPe *e = &s_held[s_heldRd++ % HELD_MAX];
        STRACE(s, "held event to the game: token %d %04X int %d, finishes %d (left %u)", STR_HEAD(s), e->hasToken, e->token, e->tokenInt,
               e->finishes, s_heldWr - s_heldRd);
        if (e->hasToken)
        {
            g->peTokenPending = (u16)e->token;
            if (e->tokenInt) g->peTokenIntPending = 1;
        }
        if (e->finishes)
        {
            g->peFinishIntPending = 1;
            g->drawDones += e->finishes;
        }
        if (e->hasMark && g->ring) g->ring->markWait = e->mark;
    }
    if (g_cxPeSync && g->ring && (((g_cxPeSync & 1) && g->peFinishIntPending) ||
                                  ((g_cxPeSync & 2) && (g->peTokenIntPending || g->peTokenPending != g->peToken) && !token_skipped(g->peTokenPending))))
    {
        u32 logBehind = g->ring->markWait - g->ring->markDone;
        u64 t0 = g->clock ? g->clock() : 0, t1 = t0;
        CxGpuRing *r = g->ring;
        if (r->markWait)
        {
            u32 m = r->markWait;
            while ((s32)(r->markDone - m) < 0)
            {
                if (r->sleeping) r->kick(r->user);
                r->yield(r->user);
            }
            cx_lwsync();
            g_cxPeMarks++;
        }
        else
        {
            if (g->mode == CX_GPU_HANDOFF) parser_sync(s);
            t1 = g->clock ? g->clock() : 0;
            {
                u32 w = r->wrLocal, r0 = r->rd;
                g_cxPeSyncBytes += w >= r0 ? w - r0 : r->size - r0 + w;
            }
            cx_gpu_ring_sync(s);
        }
        g_cxPeSyncs++;
        if (g->clock)
        {
            g_cxPeSyncParse += t1 - t0;
            g_cxPeSyncDrain += g->clock() - t1;
        }
        if (g_cxPeTokLog > 0)
        {
            static u64 last;
            g_cxPeTokLog--;
            CX_INFO("[petok] frame %llu +%llu: token %04X (was %04X) int %d finish %d, waited %llu ticks, %d markers behind, pc %08X lr %08X msr %04X",
                    (unsigned long long)s->frames, (unsigned long long)(s->cpu.cycles - last), g->peTokenPending, g->peToken,
                    g->peTokenIntPending, g->peFinishIntPending, (unsigned long long)(g->clock ? g->clock() - t0 : 0), (int)logBehind,
                    s->cpu.pc, s->cpu.lr, s->cpu.msr & 0xFFFF);
            last = s->cpu.cycles;
        }
    }
    g->peEventRaised = 0;
    g->peToken = g->peTokenPending;
    if (g->peTokenIntPending)
    {
        g->peTokenIntPending = 0;
        g->peSignalToken = 1;
    }
    if (g->peFinishIntPending)
    {
        g->peFinishIntPending = 0;
        g->peSignalFinish = 1;
    }
    pe_update_interrupts(s);
    if (g->mode == CX_GPU_HANDOFF) parser_schedule(s);
    if (s_heldGate && s_heldRd != s_heldWr && s->cpu.sched.when[CX_EV_PE] > s->cpu.cycles + 3000)
        cx_sched_set(&s->cpu.sched, CX_EV_PE, s->cpu.cycles + 3000);
}

#define FEEDS(g) ((g)->mode == CX_GPU_FEED || (g)->mode == CX_GPU_SKIM)

void (*g_cxGpuTrace)(const u8 *p, u32 n);
int g_cxGpuNoDraw;

static CxGpuParserResult *s_peOut;
extern u64 g_cxGatherTicks[4];

static void on_bp(CxSystem *s, u32 reg, u32 value)
{
    CxGPU *g = &s->gpu;
    u32 mask, v;
    if (reg == 0xFE)
    {
        g->bpMask = value & 0xFFFFFF;
        return;
    }
    mask = g->bpMask;
    v = (g->bpRegs[reg] & ~mask) | (value & mask);
    if (!FEEDS(g) && v != g->bpRegs[reg]) g->bpGen++;
    g->bpRegs[reg] = v;
    if (mask != 0xFFFFFF) g->bpMask = 0xFFFFFF;
    if (reg == 0x52 && ((g->bpRegs[0x52] >> 14) & 1)) g->xfbCopies++;
    if (!FEEDS(g)) cx_gx_bp(s, reg);
    if (g->mode == CX_GPU_RENDER) return;
    switch (reg)
    {
    case 0x45:
        if ((value & 0xFF) == 0x02)
        {
            if (s_peOut)
            {
                s_peOut->finishes++;
                break;
            }
            if (held_own(0, 0, 0, 1, 0, 0)) break;
            g->peFinishIntPending = 1;
            g->drawDones++;
            pe_raise(s);
        }
        break;
    case 0x47:
    case 0x48:
        if (s_peOut)
        {
            s_peOut->tokens++;
            s_peOut->token = value & 0xFFFF;
            if (reg == 0x48) s_peOut->tokenInt = 1;
            if (s_tokOn)
            {
                s_tokQ[s_tokWr % TOKQ] = (value & 0xFFFF) | (reg == 0x48 ? 0x10000u : 0);
                cx_lwsync();
                s_tokWr = s_tokWr + 1;
            }
            break;
        }
        if (held_own(value, 1, reg == 0x48, 0, 0, 0)) break;
        g->peTokenPending = (u16)value;
        if (reg == 0x48) g->peTokenIntPending = 1;
        pe_raise(s);
        break;
    case 0x52:
        g->efbCopies++;
        break;
    }
}

static void on_cp(CxGPU *g, u32 reg, u32 value)
{
    if (!FEEDS(g)) g->cpGen++;
    g->cpRegs[reg & 0xFF] = value;
    if (reg == 0x50 || reg == 0x60)
    {
        if (g_cxGxSameState && value == (reg == 0x50 ? g->vcdLo : g->vcdHi)) return;
        if (reg == 0x50) g->vcdLo = value;
        else g->vcdHi = value;
        memset(g->vtxSize, 0, sizeof(g->vtxSize));
    }
    else if (reg >= 0x70 && reg < 0x98 && (reg & 0xF) < 8)
    {
        if (g_cxGxSameState && value == g->vat[reg & 7][(reg >> 4) - 7]) return;
        g->vat[reg & 7][(reg >> 4) - 7] = value;
        g->vtxSize[reg & 7] = 0;
    }
}

static u8 *ring_reserve(CxSystem *s, u32 n)
{
    CxGpuRing *r = s->gpu.ring;
    if (n + 16 > r->size)
    {
        static u32 reported;
        r->dropped++;
        if (reported++ < 8) CX_WARN("[gpu] command of %u bytes too big for the ring (dropped)", n);
        return NULL;
    }
    {
        u32 rd = r->rdSeen, wr = r->wrLocal;
        if (wr >= rd ? wr + n + 8 <= r->size : wr + n < rd) return r->buf + wr;
    }
    for (;;)
    {
        u32 rd = r->rd, wr = r->wrLocal;
        cx_lwsync();
        r->rdSeen = rd;
        if (wr >= rd)
        {
            if (wr + n + 8 <= r->size) return r->buf + wr;
            if (rd > 0)
            {
                u8 *m = r->buf + wr;
                memset(m, 0, 8);
                m[0] = 0xFF;
                r->wrLocal = 0;
                continue;
            }
        }
        else if (wr + n < rd)
            return r->buf + wr;
        r->producerWaits++;
        cx_gpu_ring_publish(s);
        r->yield(r->user);
    }
}

static void feed(CxSystem *s, const u8 *p, u32 n)
{
    u64 t0 = s->gpu.clock ? s->gpu.clock() : 0;
    u8 *d = ring_reserve(s, n);
    if (d)
    {
        if (n >= 256) cx_copy(d, p, n);
        else memcpy(d, p, n);
        s->gpu.ring->wrLocal += n;
        if (g_cxGpuTrace) g_cxGpuTrace(p, n);
    }
    if (s->gpu.clock) s->gpu.ring->ticksFeed += s->gpu.clock() - t0;
}

void cx_gpu_ring_publish(CxSystem *s)
{
    CxGpuRing *r = s->gpu.ring;
    cx_lwsync();
    r->wr = r->wrLocal;
    r->wrPublished = r->wrLocal;
    r->cvLast = NULL;
    cx_sync();
    if (r->sleeping) r->kick(r->user);
}

static void parser_put(CxGpuParser *p, u32 kind, u32 seq, u32 arg, const u8 *data, u32 n);
static void parser_publish(CxGpuParser *p);
static void parser_sync(CxSystem *s);

void cx_gpu_ring_special(CxSystem *s, u32 kind, u32 arg)
{
    u8 *m;
    if (s->gpu.mode == CX_GPU_HANDOFF)
    {
        CxGpuParser *p = s->gpu.ring->parser;
        parser_put(p, 2  , kind, arg, NULL, 0);
        parser_publish(p);
        return;
    }
    m = ring_reserve(s, 8);
    if (!m) return;
    m[0] = 0xFF;
    m[1] = (u8)kind;
    m[2] = m[3] = 0;
    cx_store_be32(m + 4, arg);
    s->gpu.ring->wrLocal += 8;
    cx_gpu_ring_publish(s);
}

void cx_gpu_ring_sync(CxSystem *s)
{
    CxGpuRing *r = s->gpu.ring;
    if (!r) return;
    if (s->gpu.mode == CX_GPU_HANDOFF) parser_sync(s);
    cx_gpu_ring_publish(s);
    while (r->rd != r->wrLocal)
    {
        if (r->sleeping) r->kick(r->user);
        r->yield(r->user);
    }
    cx_lwsync();
}

static CX_NOINLINE u32 command(CxSystem *s, const u8 *p, u32 avail, int inDisplayList);

int g_cxDlSkip;
u64 g_cxDlDraws, g_cxDlSkipped, g_cxDlCalls, g_cxDlKnown, g_cxDlAllDraws;
static int s_dlSkipNow;
enum { DL_SLOTS = 1u << 16 };
static u32 *s_dlSeen;
static int dl_known(u32 addr, u32 size)
{
    u32 key = (addr ^ (size << 7)) | 1, h = (addr >> 5) * 2654435761u >> 16, k;
    if (!s_dlSeen && !(s_dlSeen = (u32 *)calloc(DL_SLOTS * 2, sizeof(u32)))) return 0;
    for (k = 0; k < 8; k++)
    {
        u32 *e = &s_dlSeen[2 * ((h + k) & (DL_SLOTS - 1))];
        if (e[0] == key && e[1] == size) return 1;
        if (!e[0]) { e[0] = key; e[1] = size; return 0; }
    }
    return 0;
}

enum
{
    SEP_XFI_POS = 1, SEP_XFI_NRM = 2, SEP_XFI_TEX = 4, SEP_XFI_LIGHT = 8, SEP_XF_MTX = 16, SEP_XF_OTHER = 32,
    SEP_CP_FMT = 64, SEP_CP_ARRAY = 128, SEP_CP_MATIDX = 256, SEP_BP_TEV = 512, SEP_BP_TEX = 1024, SEP_BP_OTHER = 2048,
    SEP_MATRIX = SEP_XFI_POS | SEP_XFI_NRM | SEP_XFI_TEX | SEP_XF_MTX | SEP_CP_MATIDX
};
static struct
{
    u64 calls, draws, segments, sepKinds[12], drawsAfterSep, mtxLoads, segOver[3], maxSegLoads, listChanged, arraysChanged,
        known, bytes;
} s_dp, s_dpPrev;
static u32 s_dpSep, s_dpDraws, s_dpSegLoads, s_dpSegs;
static u64 s_dpArrHash;
static u32 *s_dpTab;
enum { DP_SLOTS = 1u << 15 };

int g_cxDlcHashFnv;
#if defined(_XBOX)
#include <ppcintrinsics.h>
#define DP_W64(q) (*(const u64 *)(q))
#define DP_PREFETCH(q) __dcbt(0, (void *)(q))
#else
#define DP_W64(q) (((u64)cx_load_be32(q) << 32) | cx_load_be32((q) + 4))
#define DP_PREFETCH(q) ((void)(q))
#endif
#define DP_ROTL(x, r) (((x) << (r)) | ((x) >> (64 - (r))))
#define DP_STEP(acc, w) { acc = DP_ROTL(acc ^ (w), 31); acc += acc << 3; }

static u64 dp_hash(const u8 *p, u32 n, u64 h)
{
    u64 a, b, c, d;
    u32 k = 0;
    if (g_cxDlcHashFnv)
    {
        for (k = 0; k + 4 <= n; k += 4) h = (h ^ cx_load_be32(p + k)) * 1099511628211ull;
        for (; k < n; k++) h = (h ^ p[k]) * 1099511628211ull;
        return h;
    }
    a = h;
    b = DP_ROTL(h, 13) ^ 0x9E3779B97F4A7C15ull;
    c = DP_ROTL(h, 29) ^ 0xC2B2AE3D27D4EB4Full;
    d = DP_ROTL(h, 47) ^ 0x165667B19E3779F9ull;
    for (; k + 128 <= n; k += 128)
    {
        const u8 *q = p + k;
        DP_PREFETCH(q + 384);
        DP_STEP(a, DP_W64(q));       DP_STEP(b, DP_W64(q + 8));   DP_STEP(c, DP_W64(q + 16));  DP_STEP(d, DP_W64(q + 24));
        DP_STEP(a, DP_W64(q + 32));  DP_STEP(b, DP_W64(q + 40));  DP_STEP(c, DP_W64(q + 48));  DP_STEP(d, DP_W64(q + 56));
        DP_STEP(a, DP_W64(q + 64));  DP_STEP(b, DP_W64(q + 72));  DP_STEP(c, DP_W64(q + 80));  DP_STEP(d, DP_W64(q + 88));
        DP_STEP(a, DP_W64(q + 96));  DP_STEP(b, DP_W64(q + 104)); DP_STEP(c, DP_W64(q + 112)); DP_STEP(d, DP_W64(q + 120));
    }
    for (; k + 32 <= n; k += 32)
    {
        const u8 *q = p + k;
        DP_STEP(a, DP_W64(q)); DP_STEP(b, DP_W64(q + 8)); DP_STEP(c, DP_W64(q + 16)); DP_STEP(d, DP_W64(q + 24));
    }
    for (; k + 8 <= n; k += 8) DP_STEP(a, DP_W64(p + k));
    for (; k < n; k++) DP_STEP(b, (u64)p[k] + 0x100);
    h = a ^ DP_ROTL(b, 17) ^ DP_ROTL(c, 33) ^ DP_ROTL(d, 49) ^ n;
    h = DP_ROTL(h, 31); h += h << 3;
    h ^= h >> 29;       h += h << 21;
    h ^= h >> 32;       h += h << 7;
    h ^= h >> 27;
    return h;
}

static void dp_cmd(const u8 *p)
{
    u32 op = p[0], bit = 0;
    if (op == 0x61)
    {
        u32 r = p[1];
        if (r == 0xFE) return;
        if (r >= 0xC0 || (r >= 0x10 && r <= 0x2F)) bit = SEP_BP_TEV;
        else if ((r >= 0x80 && r <= 0xBB) || (r >= 0x30 && r <= 0x3F) || r == 0x64 || r == 0x65) bit = SEP_BP_TEX;
        else bit = SEP_BP_OTHER;
    }
    else if (op == 0x08)
    {
        u32 r = p[1];
        bit = (r >= 0xA0 && r <= 0xBF) ? SEP_CP_ARRAY : (r == 0x30 || r == 0x40) ? SEP_CP_MATIDX : SEP_CP_FMT;
    }
    else if (op == 0x10)
    {
        u32 a = ((u32)p[3] << 8) | p[4];
        bit = a < 0x500 ? SEP_XF_MTX : SEP_XF_OTHER;
    }
    else if (op == 0x20) { bit = SEP_XFI_POS; s_dpSegLoads++; s_dp.mtxLoads++; }
    else if (op == 0x28) { bit = SEP_XFI_NRM; s_dpSegLoads++; s_dp.mtxLoads++; }
    else if (op == 0x30) { bit = SEP_XFI_TEX; s_dpSegLoads++; s_dp.mtxLoads++; }
    else if (op == 0x38) bit = SEP_XFI_LIGHT;
    s_dpSep |= bit;
}

static void draw_ranges(CxSystem *s, u32 op, const u8 *v, u32 count, u32 *mn, u32 *mx, u32 *dsize)
{
    CxGPU *g = &s->gpu;
    u32 vat = op & 7, lo = g->vcdLo, hi = g->vcdHi, a = g->vat[vat][0], b = g->vat[vat][1], c = g->vat[vat][2];
    static const u32 colorSize[8] = { 2, 3, 4, 2, 3, 4, 4, 4 };
    u32 type[12], i, k, vs = vertex_size(g, vat), pre = 0;
    for (i = 0; i < 9; i++) pre += (lo >> i) & 1;
    type[0] = (lo >> 9) & 3;  dsize[0] = ((a & 1) ? 3 : 2) * s_compSize[(a >> 1) & 7];
    type[1] = (lo >> 11) & 3; dsize[1] = (((a >> 9) & 1) ? 9 : 3) * s_compSize[(a >> 10) & 7];
    type[2] = (lo >> 13) & 3; dsize[2] = colorSize[(a >> 14) & 7];
    type[3] = (lo >> 15) & 3; dsize[3] = colorSize[(a >> 18) & 7];
    for (i = 0; i < 8; i++)
    {
        u32 elems, fmt;
        switch (i)
        {
        case 0: elems = (a >> 21) & 1; fmt = (a >> 22) & 7; break;
        case 1: elems = b & 1; fmt = (b >> 1) & 7; break;
        case 2: elems = (b >> 9) & 1; fmt = (b >> 10) & 7; break;
        case 3: elems = (b >> 18) & 1; fmt = (b >> 19) & 7; break;
        case 4: elems = (b >> 27) & 1; fmt = (b >> 28) & 7; break;
        case 5: elems = (c >> 5) & 1; fmt = (c >> 6) & 7; break;
        case 6: elems = (c >> 14) & 1; fmt = (c >> 15) & 7; break;
        default: elems = (c >> 23) & 1; fmt = (c >> 24) & 7; break;
        }
        type[4 + i] = (hi >> (2 * i)) & 3;
        dsize[4 + i] = (elems ? 2 : 1) * s_compSize[fmt];
    }
    for (i = 0; i < 12; i++) { mn[i] = 0xFFFFFFFFu; mx[i] = 0; }
    for (k = 0; k < count; k++)
    {
        const u8 *q = v + k * vs + pre;
        for (i = 0; i < 12; i++)
        {
            u32 t = type[i], n = (i == 1 && t >= 2 && ((a >> 9) & 1) && ((a >> 31) & 1)) ? 3 : 1, j;
            if (t == 1) { q += dsize[i]; continue; }
            for (j = 0; j < n && t >= 2; j++)
            {
                u32 idx = t == 2 ? q[0] : ((u32)q[0] << 8 | q[1]);
                q += t == 2 ? 1 : 2;
                if ((t == 2 && idx == 0xFF) || (t == 3 && idx == 0xFFFF)) continue;
                if (idx < mn[i]) mn[i] = idx;
                if (idx > mx[i]) mx[i] = idx;
            }
        }
    }
}

void cx_gpu_draw_ranges(CxSystem *s, u32 op, const u8 *v, u32 count, u32 *mn, u32 *mx, u32 *dsize)
{
    draw_ranges(s, op, v, count, mn, mx, dsize);
}

static void dp_draw(CxSystem *s, u32 op, const u8 *v, u32 count)
{
    CxGPU *g = &s->gpu;
    u32 vat = op & 7, lo = g->vcdLo, hi = g->vcdHi, a = g->vat[vat][0], b = g->vat[vat][1], c = g->vat[vat][2];
    static const u32 colorSize[8] = { 2, 3, 4, 2, 3, 4, 4, 4 };
    u32 type[12], dsize[12], mn[12], mx[12], i, k, vs = vertex_size(g, vat), pre = 0;
    if (s_dpDraws)
    {
        u32 kbit;
        for (kbit = 0; kbit < 12; kbit++)
            if ((s_dpSep >> kbit) & 1) s_dp.sepKinds[kbit]++;
        if (s_dpSep) s_dp.drawsAfterSep++;
        if (s_dpSep & ~SEP_MATRIX)
        {
            s_dpSegs++;
            if (s_dpSegLoads > s_dp.maxSegLoads) s_dp.maxSegLoads = s_dpSegLoads;
            if (s_dpSegLoads > 16) s_dp.segOver[0]++;
            if (s_dpSegLoads > 32) s_dp.segOver[1]++;
            if (s_dpSegLoads > 64) s_dp.segOver[2]++;
            s_dpSegLoads = 0;
        }
    }
    else
        s_dpSegs = 1;
    s_dpSep = 0;
    s_dpDraws++;
    for (i = 0; i < 9; i++) pre += (lo >> i) & 1;
    type[0] = (lo >> 9) & 3;  dsize[0] = ((a & 1) ? 3 : 2) * s_compSize[(a >> 1) & 7];
    type[1] = (lo >> 11) & 3; dsize[1] = (((a >> 9) & 1) ? 9 : 3) * s_compSize[(a >> 10) & 7];
    type[2] = (lo >> 13) & 3; dsize[2] = colorSize[(a >> 14) & 7];
    type[3] = (lo >> 15) & 3; dsize[3] = colorSize[(a >> 18) & 7];
    for (i = 0; i < 8; i++)
    {
        u32 elems, fmt;
        switch (i)
        {
        case 0: elems = (a >> 21) & 1; fmt = (a >> 22) & 7; break;
        case 1: elems = b & 1; fmt = (b >> 1) & 7; break;
        case 2: elems = (b >> 9) & 1; fmt = (b >> 10) & 7; break;
        case 3: elems = (b >> 18) & 1; fmt = (b >> 19) & 7; break;
        case 4: elems = (b >> 27) & 1; fmt = (b >> 28) & 7; break;
        case 5: elems = (c >> 5) & 1; fmt = (c >> 6) & 7; break;
        case 6: elems = (c >> 14) & 1; fmt = (c >> 15) & 7; break;
        default: elems = (c >> 23) & 1; fmt = (c >> 24) & 7; break;
        }
        type[4 + i] = (hi >> (2 * i)) & 3;
        dsize[4 + i] = (elems ? 2 : 1) * s_compSize[fmt];
    }
    for (i = 0; i < 12; i++) { mn[i] = 0xFFFFFFFFu; mx[i] = 0; }
    for (k = 0; k < count; k++)
    {
        const u8 *q = v + k * vs + pre;
        for (i = 0; i < 12; i++)
        {
            u32 t = type[i], n = (i == 1 && t >= 2 && ((a >> 9) & 1) && ((a >> 31) & 1)) ? 3 : 1, j;
            if (t == 1) { q += dsize[i]; continue; }
            for (j = 0; j < n && t >= 2; j++)
            {
                u32 idx = t == 2 ? q[0] : ((u32)q[0] << 8 | q[1]);
                q += t == 2 ? 1 : 2;
                if ((t == 2 && idx == 0xFF) || (t == 3 && idx == 0xFFFF)) continue;
                if (idx < mn[i]) mn[i] = idx;
                if (idx > mx[i]) mx[i] = idx;
            }
        }
    }
    for (i = 0; i < 12; i++)
        if (mn[i] != 0xFFFFFFFFu)
        {
            u32 base = g->cpRegs[0xA0 + i] & g_cxRamMask, stride = g->cpRegs[0xB0 + i] & 0xFF, from, len;
            from = base + mn[i] * stride;
            len = (mx[i] - mn[i]) * stride + dsize[i];
            if (len > 262144) len = 262144;
            if (from + len <= g_cxRamAlloc) s_dpArrHash = dp_hash(s->bus.ram + from, len, s_dpArrHash ^ (i + 1));
        }
}

static void dp_begin(void)
{
    s_dpSep = 0;
    s_dpDraws = 0;
    s_dpSegLoads = 0;
    s_dpSegs = 0;
    s_dpArrHash = 1469598103934665603ull;
}

static void dp_end(u32 addr, u32 size, const u8 *bytes, int known)
{
    u64 bh = dp_hash(bytes, size, 1469598103934665603ull);
    u32 h = (addr >> 5) * 2654435761u >> 17, *e = NULL, k;
    s_dp.calls++;
    s_dp.draws += s_dpDraws;
    s_dp.segments += s_dpDraws ? s_dpSegs : 0;
    s_dp.bytes += size;
    if (s_dpDraws && s_dpSegLoads > s_dp.maxSegLoads) s_dp.maxSegLoads = s_dpSegLoads;
    if (!s_dpTab && !(s_dpTab = (u32 *)calloc(DP_SLOTS * 6, sizeof(u32)))) return;
    for (k = 0; k < 8; k++)
    {
        u32 *t = &s_dpTab[6 * ((h + k) & (DP_SLOTS - 1))];
        if ((t[0] == (addr | 1) && t[1] == size) || !t[0]) { e = t; break; }
    }
    if (!e) return;
    if (e[0] && known)
    {
        s_dp.known++;
        if (e[2] != (u32)bh || e[3] != (u32)(bh >> 32)) s_dp.listChanged++;
        else if (e[4] != (u32)s_dpArrHash || e[5] != (u32)(s_dpArrHash >> 32)) s_dp.arraysChanged++;
    }
    e[0] = addr | 1;
    e[1] = size;
    e[2] = (u32)bh;
    e[3] = (u32)(bh >> 32);
    e[4] = (u32)s_dpArrHash;
    e[5] = (u32)(s_dpArrHash >> 32);
}

void cx_gpu_dlprof_line(char *out, u32 cap)
{
    u64 c = s_dp.calls - s_dpPrev.calls, d = s_dp.draws - s_dpPrev.draws, sg = s_dp.segments - s_dpPrev.segments,
        das = s_dp.drawsAfterSep - s_dpPrev.drawsAfterSep, ml = s_dp.mtxLoads - s_dpPrev.mtxLoads, kn = s_dp.known - s_dpPrev.known;
    u64 sk[12];
    u32 i;
    for (i = 0; i < 12; i++) sk[i] = s_dp.sepKinds[i] - s_dpPrev.sepKinds[i];
#if defined(_MSC_VER)
    _snprintf(out, cap,
#else
    snprintf(out, cap,
#endif
              "calls %llu (%.1f KB avg), draws %llu (%.1f a call), segments %llu (%.2f a call), indexed matrix loads %.1f a segment"
              " (max %llu; segments over 16/32/64 loads %llu/%llu/%llu); of the calls seen before: list bytes changed %llu, arrays "
              "changed %llu of %llu; between draws (%llu): XFidx pos %llu nrm %llu tex %llu light %llu, XF mtx %llu other %llu, CP fmt "
              "%llu array %llu matidx %llu, BP tev %llu tex %llu other %llu",
              (unsigned long long)c, c ? (double)(s_dp.bytes - s_dpPrev.bytes) / (double)c / 1024.0 : 0.0, (unsigned long long)d,
              c ? (double)d / (double)c : 0.0, (unsigned long long)sg, c ? (double)sg / (double)c : 0.0,
              sg ? (double)ml / (double)sg : 0.0, (unsigned long long)s_dp.maxSegLoads,
              (unsigned long long)(s_dp.segOver[0] - s_dpPrev.segOver[0]), (unsigned long long)(s_dp.segOver[1] - s_dpPrev.segOver[1]),
              (unsigned long long)(s_dp.segOver[2] - s_dpPrev.segOver[2]), (unsigned long long)(s_dp.listChanged - s_dpPrev.listChanged),
              (unsigned long long)(s_dp.arraysChanged - s_dpPrev.arraysChanged), (unsigned long long)kn, (unsigned long long)das,
              (unsigned long long)sk[0], (unsigned long long)sk[1], (unsigned long long)sk[2], (unsigned long long)sk[3],
              (unsigned long long)sk[4], (unsigned long long)sk[5], (unsigned long long)sk[6], (unsigned long long)sk[7],
              (unsigned long long)sk[8], (unsigned long long)sk[9], (unsigned long long)sk[10], (unsigned long long)sk[11]);
    s_dpPrev = s_dp;
    s_dp.maxSegLoads = 0;
}

static u32 parse(CxSystem *s, const u8 *p, u32 avail, int inDisplayList);

int g_cxDlCache;
int g_cxDlCheck = 8;
int g_cxDlcMinIndices = 64;
int g_cxDlcDump;

static void dlc_dump(CxSystem *s, const u8 *p, u32 addr, u32 size)
{
    char line[1400];
    u32 o = 0, n = 0, len = 0;
    len += sprintf(line + len, "[dlc] %08X %u:", addr, size);
    while (o < size && len < sizeof(line) - 40)
    {
        u32 op = p[o];
        if (!op) { o++; continue; }
        if (op >= 0x80 && op <= 0xBF)
        {
            u32 c = ((u32)p[o + 1] << 8) | p[o + 2];
            len += sprintf(line + len, " P%02X/%u", op, c);
            o += 3 + c * vertex_size(&s->gpu, op & 7);
        }
        else if (op == 0x08) { len += sprintf(line + len, " CP%02X=%08X", p[o + 1], cx_load_be32(p + o + 2)); o += 6; }
        else if (op == 0x10)
        {
            u32 w = cx_load_be32(p + o + 1);
            len += sprintf(line + len, " XF%04X/%u", w & 0xFFFF, ((w >> 16) & 15) + 1);
            o += 5 + 4 * (((w >> 16) & 15) + 1);
        }
        else if (op >= 0x20 && op <= 0x38) { len += sprintf(line + len, " XFi%02X:%08X", op, cx_load_be32(p + o + 1)); o += 5; }
        else if (op == 0x61) { len += sprintf(line + len, " BP%02X", p[o + 1]); o += 5; }
        else if (op == 0x44 || op == 0x48) { len += sprintf(line + len, " %02X", op); o++; }
        else { len += sprintf(line + len, " ?%02X", op); break; }
        n++;
    }
    CX_INFO("%s", line);
}
int g_cxDlcSlotState = 1;
int g_cxDlcHashAll;
int g_cxDlcPrefix = 1;
int g_cxDlcSuffix = 1;
volatile u32 g_cxDlcEpoch;
static u32 s_dlcEpoch;
u64 g_cxDlcStat[16];
struct DlcEntry
{
    u32 addr, size, state, flags, hits, gen, fails, firstOff, lastOff, geoEnd;
    u64 lhash, ahash;
    u32 rFrom[12], rLen[12];
    CxGxDlCached c;
};
enum { DLC_SEEN = 1, DLC_CACHED = 2, DLC_NEVER = 4, DLC_SLOTS = 1u << 14, DLC_PROBATION = 32 };
u64 g_cxDlcWhy[8];
enum { DLC_WHY_SHIFT = 8 };
static DlcEntry *s_dlc;
static int s_dlcCap;
static u32 s_dlcMn[12], s_dlcMx[12], s_dlcDs[12];

int g_cxDlcKeyOld;
static u32 dlc_state_fnv(const CxGPU *g);

static u32 dlc_state(const CxGPU *g)
{
    u64 a, b;
    u32 k;
    if (g_cxDlcHashFnv || g_cxDlcKeyOld) return dlc_state_fnv(g);
    a = 0x9E3779B97F4A7C15ull ^ (((u64)g->vcdLo << 32) | g->vcdHi);
    b = 0xC2B2AE3D27D4EB4Full ^ (((u64)(g->bpRegs[0x00] & 0xC000) << 32) | g->bpRegs[0x22]);
    for (k = 0; k < 8; k += 2)
    {
        DP_STEP(a, ((u64)g->vat[k][0] << 32) | g->vat[k][1]);
        DP_STEP(b, ((u64)g->vat[k][2] << 32) | g->vat[k + 1][0]);
        DP_STEP(a, ((u64)g->vat[k + 1][1] << 32) | g->vat[k + 1][2]);
    }
    for (k = 0; k < 12; k++)
    {
        u32 kind = k < 4 ? (g->vcdLo >> (9 + 2 * k)) & 3 : (g->vcdHi >> (2 * (k - 4))) & 3;
        if (kind < 2) continue;
        DP_STEP(b, ((u64)g->cpRegs[0xA0 + k] << 32) | (g->cpRegs[0xB0 + k] + (k << 8)));
    }
    if (g->vcdLo & 0x1FE) DP_STEP(a, ((u64)g->cpRegs[0x30] << 32) | g->cpRegs[0x40]);
    a ^= DP_ROTL(b, 23);
    DP_STEP(a, b);
    a ^= a >> 29;
    a += a << 11;
    a ^= a >> 33;
    return (u32)(a ^ (a >> 32));
}

static u32 dlc_state_fnv(const CxGPU *g)
{
    u64 h = 1469598103934665603ull;
    u32 k;
    h = (h ^ g->vcdLo) * 1099511628211ull;
    h = (h ^ g->vcdHi) * 1099511628211ull;
    for (k = 0; k < 8; k++)
        h = (((h ^ g->vat[k][0]) * 1099511628211ull ^ g->vat[k][1]) * 1099511628211ull ^ g->vat[k][2]) * 1099511628211ull;
    if (g_cxDlcKeyOld)
    {
        for (k = 0xA0; k < 0xC0; k++) h = (h ^ g->cpRegs[k]) * 1099511628211ull;
        h = (h ^ g->cpRegs[0x30]) * 1099511628211ull;
        h = (h ^ g->cpRegs[0x40]) * 1099511628211ull;
    }
    else
    {
        for (k = 0; k < 12; k++)
        {
            u32 kind = k < 4 ? (g->vcdLo >> (9 + 2 * k)) & 3 : (g->vcdHi >> (2 * (k - 4))) & 3;
            if (kind < 2) continue;
            h = (h ^ g->cpRegs[0xA0 + k]) * 1099511628211ull;
            h = (h ^ (g->cpRegs[0xB0 + k] + (k << 8))) * 1099511628211ull;
        }
        if (g->vcdLo & 0x1FE)
        {
            h = (h ^ g->cpRegs[0x30]) * 1099511628211ull;
            h = (h ^ g->cpRegs[0x40]) * 1099511628211ull;
        }
    }
    h = (h ^ (g->bpRegs[0x00] & 0xC000)) * 1099511628211ull;
    h = (h ^ g->bpRegs[0x22]) * 1099511628211ull;
    return (u32)(h ^ (h >> 32));
}

static void dlc_draw(CxSystem *s, u32 op, const u8 *v, u32 count)
{
    u32 mn[12], mx[12], ds[12], k;
    draw_ranges(s, op, v, count, mn, mx, ds);
    for (k = 0; k < 12; k++)
    {
        if (mn[k] == 0xFFFFFFFFu) continue;
        if (mn[k] < s_dlcMn[k]) s_dlcMn[k] = mn[k];
        if (mx[k] > s_dlcMx[k] || s_dlcMx[k] == 0xFFFFFFFFu) s_dlcMx[k] = mx[k];
        s_dlcDs[k] = ds[k];
    }
}

u64 g_cxDlcHashStat[4];
extern int g_cxGxDrawTiming;

static u64 dlc_arrays(CxSystem *s, const DlcEntry *e)
{
    u64 h = 1469598103934665603ull, t0 = g_cxGxDrawTiming && s->gpu.clock ? s->gpu.clock() : 0;
    u32 k, n = 0;
    for (k = 0; k < 12; k++)
        if (e->rLen[k])
        {
            h = dp_hash(s->bus.ram + e->rFrom[k], e->rLen[k], h ^ (k + 1));
            n += e->rLen[k];
        }
    g_cxDlcHashStat[1] += n;
    if (t0) g_cxDlcHashStat[3] += s->gpu.clock() - t0;
    return h;
}

static u32 dlc_prefix(const u8 *p, u32 size)
{
    u32 off = 0;
    while (off < size)
    {
        u32 op = p[off];
        if (op >= 0x80 && op <= 0xBF) return off;
        if (op == 0x00 || op == 0x44 || op == 0x48) off += 1;
        else if (op == 0x08) off += 6;
        else if (op == 0x61 || op == 0x20 || op == 0x28 || op == 0x30 || op == 0x38) off += 5;
        else if (op == 0x10)
        {
            if (off + 5 > size) return size;
            off += 5 + 4 * ((p[off + 2] & 15u) + 1);
        }
        else return size;
    }
    return size;
}

static int dlc_geo(CxSystem *s, const u8 *p, u32 addr, u32 size, u32 pre);

int g_cxDlcMemo = 1;
enum { DLC_MEMO = 1024 };
static u32 s_dlcMemo[DLC_MEMO][2], s_dlcMemoCalls;
static CX_INLINE u32 dlc_memo_slot(u32 addr, u32 size) { return (((addr >> 5) ^ (size << 7)) * 2654435761u) >> 22; }
static void dlc_memo_set(u32 addr, u32 size, u32 why)
{
    u32 *m = s_dlcMemo[dlc_memo_slot(addr, size)];
    if (!g_cxDlcMemo) return;
    m[0] = addr | 1 | (why << 1);
    m[1] = size;
}

static int dlc_call(CxSystem *s, const u8 *p, u32 addr, u32 size)
{
    u32 pre;
    if (g_cxBboxActive) return 0;
    if (g_cxRtSkipNow) return 0;
    if (!s_dlc && !(s_dlc = (DlcEntry *)calloc(DLC_SLOTS, sizeof(DlcEntry)))) return 0;
    if (s_dlcEpoch != g_cxDlcEpoch)
    {
        memset(s_dlc, 0, DLC_SLOTS * sizeof(DlcEntry));
        memset(s_dlcMemo, 0, sizeof(s_dlcMemo));
        s_dlcEpoch = g_cxDlcEpoch;
    }
    if (g_cxDlcMemo)
    {
        const u32 *m = s_dlcMemo[dlc_memo_slot(addr, size)];
        if (!(++s_dlcMemoCalls & 0xFFFFF)) memset(s_dlcMemo, 0, sizeof(s_dlcMemo));
        else if ((m[0] & ~14u) == (addr | 1) && m[1] == size)
        {
            g_cxDlcStat[6]++;
            g_cxDlcStat[12]++;
            g_cxDlcWhy[(m[0] >> 1) & 7]++;
            return 0;
        }
    }
    pre = dlc_prefix(p, size);
    if (!g_cxDlcPrefix && pre < size)
    {
        u32 o = 0;
        while (o < size && !p[o]) o++;
        pre = o == pre ? 0 : size;
    }
    if (pre >= size)
    {
        g_cxDlcStat[6]++;
        g_cxDlcStat[10]++;
        return 0;
    }
    if (!pre) return dlc_geo(s, p, addr, size, 0);
    parse(s, p, pre, 1);
    if (!dlc_geo(s, p, addr, size, pre)) parse(s, p + pre, size - pre, 1);
    return 1;
}

int g_cxDlcLog;
struct DlcLogEntry { u32 addr, size, state, vcdLo, vcdHi, mA, mB, bp0, bp22, base[12], stride[12], vat[8][3], calls, changes; };
static DlcLogEntry s_dlcLog[1024];
static void dlc_log(CxSystem *s, u32 addr, u32 size, u32 state)
{
    CxGPU *g = &s->gpu;
    DlcLogEntry *t = &s_dlcLog[((addr >> 5) * 2654435761u) >> 22];
    char line[400];
    int n = 0;
    u32 k;
    static u32 calls, fresh;
    if (!(++calls & 0xFFFF))
    {
        u32 used = 0, changed = 0;
        for (k = 0; k < 1024; k++) { if (s_dlcLog[k].addr) used++; if (s_dlcLog[k].changes) changed++; }
        CX_INFO("[dllog] %u calls: %u list slots in use, %u with state changes, %u slot replacements", calls, used, changed, fresh);
    }
    if (t->addr == addr && t->size == size)
    {
        t->calls++;
        if (t->state != state)
        {
            t->changes++;
            if (g->vcdLo != t->vcdLo || g->vcdHi != t->vcdHi) n += sprintf(line + n, " vcd %08X/%08X>%08X/%08X", t->vcdLo, t->vcdHi, g->vcdLo, g->vcdHi);
            if (g->cpRegs[0x30] != t->mA || g->cpRegs[0x40] != t->mB) n += sprintf(line + n, " matidx %08X/%08X>%08X/%08X", t->mA, t->mB, g->cpRegs[0x30], g->cpRegs[0x40]);
            if ((g->bpRegs[0x00] & 0xC000) != t->bp0 || g->bpRegs[0x22] != t->bp22) n += sprintf(line + n, " bp %X/%X>%X/%X", t->bp0, t->bp22, g->bpRegs[0x00] & 0xC000, g->bpRegs[0x22]);
            for (k = 0; k < 12 && n < 300; k++)
                if (g->cpRegs[0xA0 + k] != t->base[k] || g->cpRegs[0xB0 + k] != t->stride[k])
                    n += sprintf(line + n, " arr%u %08X/%u>%08X/%u", k, t->base[k], t->stride[k], g->cpRegs[0xA0 + k], g->cpRegs[0xB0 + k]);
            for (k = 0; k < 8 && n < 300; k++)
                if (g->vat[k][0] != t->vat[k][0] || g->vat[k][1] != t->vat[k][1] || g->vat[k][2] != t->vat[k][2])
                    n += sprintf(line + n, " vat%u", k);
            line[n] = 0;
            if (g_cxDlcLog > 0)
            {
                g_cxDlcLog--;
                CX_INFO("[dllog] list %08X+%u call %u change %u:%s", addr, size, t->calls, t->changes, n ? line : " (nothing logged differs)");
            }
        }
    }
    else
    {
        if (t->addr) fresh++;
        memset(t, 0, sizeof(*t));
        t->addr = addr;
        t->size = size;
    }
    t->state = state;
    t->vcdLo = g->vcdLo; t->vcdHi = g->vcdHi;
    t->mA = g->cpRegs[0x30]; t->mB = g->cpRegs[0x40];
    t->bp0 = g->bpRegs[0x00] & 0xC000; t->bp22 = g->bpRegs[0x22];
    for (k = 0; k < 12; k++) { t->base[k] = g->cpRegs[0xA0 + k]; t->stride[k] = g->cpRegs[0xB0 + k]; }
    memcpy(t->vat, g->vat, sizeof(t->vat));
}

static int dlc_geo(CxSystem *s, const u8 *p, u32 addr, u32 size, u32 pre)
{
    CxGPU *g = &s->gpu;
    CxGxBackend *be = s->gxBackend;
    u32 h, k, state;
    DlcEntry *e = NULL;
    u64 lh;
    state = dlc_state(g);
    if (g_cxDlcLog > 0) dlc_log(s, addr, size, state);
    h = g_cxDlcSlotState ? (((addr >> 5) ^ (state * 0x9E3779B1u)) * 2654435761u) >> 18 : (addr >> 5) * 2654435761u >> 18;
    for (k = 0; k < 8; k++)
    {
        DlcEntry *t = &s_dlc[(h + k) & (DLC_SLOTS - 1)];
        if ((t->addr == addr && t->size == size && t->state == state && t->flags) || !t->flags) { e = t; break; }
    }
    if (!e) e = &s_dlc[(h + (state & 7)) & (DLC_SLOTS - 1)];
    if (e->flags & DLC_NEVER)
    {
        g_cxDlcStat[6]++;
        g_cxDlcStat[12]++;
        g_cxDlcWhy[(e->flags >> DLC_WHY_SHIFT) & 7]++;
        return 0;
    }
    if (!(e->flags & DLC_CACHED) && be->dlPaused && be->dlPaused(be->user))
    {
        g_cxDlcStat[15]++;
        return 0;
    }
    {
        u64 t0 = g_cxGxDrawTiming && g->clock ? g->clock() : 0;
        lh = g_cxDlcHashAll ? dp_hash(p, size, 1469598103934665603ull) : dp_hash(p + pre, size - pre, 1469598103934665603ull);
        g_cxDlcHashStat[0] += size - pre;
        if (t0) g_cxDlcHashStat[2] += g->clock() - t0;
    }
    if (!e->flags || e->addr != addr || e->size != size || e->lhash != lh || e->state != state)
    {
        if (e->flags)
        {
            g_cxDlcStat[3]++;
            g_cxDlcStat[e->addr == addr && e->size == size && e->state == state ? 8 : 9]++;
        }
        memset(e, 0, sizeof(*e));
        e->addr = addr;
        e->size = size;
        e->lhash = lh;
        e->state = state;
        e->flags = DLC_SEEN;
        return 0;
    }
    if ((e->flags & DLC_CACHED) && e->gen != be->dlGen(be->user))
    {
        e->flags &= ~DLC_CACHED;
        g_cxDlcStat[5]++;
    }
    if (!(e->flags & DLC_CACHED))
    {
        const float *v;
        const u16 *ix;
        u32 nv, stride, inputs, ni, off = pre;
        while (off < size && !p[off]) off++;
        if (off >= size || p[off] < 0x80 || p[off] > 0xBF)
        {
            e->flags |= DLC_NEVER | (1u << DLC_WHY_SHIFT);
            dlc_memo_set(addr, size, 1);
            g_cxDlcStat[2]++;
            g_cxDlcStat[14]++;
            return 0;
        }
        {
            u32 o = off;
            e->geoEnd = size;
            if (g_cxDlcSuffix)
                while (o + 3 <= size)
                {
                    if (!p[o]) { o++; continue; }
                    if (p[o] < 0x80 || p[o] > 0xBF) { e->geoEnd = o; break; }
                    o += 3 + (((u32)p[o + 1] << 8) | p[o + 2]) * vertex_size(g, p[o] & 7);
                }
            if (e->geoEnd > size) e->geoEnd = size;
        }
        for (k = 0; k < 12; k++) { s_dlcMn[k] = 0xFFFFFFFFu; s_dlcMx[k] = 0xFFFFFFFFu; s_dlcDs[k] = 0; }
        cx_gx_dl_capture_begin();
        s_dlcCap = 1;
        parse(s, p + pre, e->geoEnd - pre, 1);
        s_dlcCap = 0;
        int captured = cx_gx_dl_capture_end(&v, &nv, &stride, &inputs, &ix, &ni);
        if (e->geoEnd < size) parse(s, p + e->geoEnd, size - e->geoEnd, 1);
        if (!captured)
        {
            if (g_cxDlcDump > 0) { g_cxDlcDump--; dlc_dump(s, p, addr, size); }
            g_cxDlcStat[2]++;
            g_cxDlcStat[13]++;
            if (++e->fails >= 2) e->flags |= DLC_NEVER | (2u << DLC_WHY_SHIFT);
            return 1;
        }
        if (ni < (u32)g_cxDlcMinIndices)
        {
            e->flags |= DLC_NEVER;
            dlc_memo_set(addr, size, 0);
            g_cxDlcStat[6]++;
            g_cxDlcStat[11]++;
            return 1;
        }
        if (!be->dlStore(be->user, v, nv, stride, ix, ni, e->c.handle))
        {
            g_cxDlcStat[2]++;
            if (++e->fails >= 2) e->flags |= DLC_NEVER | (3u << DLC_WHY_SHIFT);
            return 1;
        }
        for (k = 0; k < 12; k++)
        {
            e->rFrom[k] = e->rLen[k] = 0;
            if (s_dlcMn[k] == 0xFFFFFFFFu) continue;
            {
                u32 base = g->cpRegs[0xA0 + k] & g_cxRamMask, st = g->cpRegs[0xB0 + k] & 0xFF;
                u32 from = base + s_dlcMn[k] * st, len = (s_dlcMx[k] - s_dlcMn[k]) * st + s_dlcDs[k];
                if (from + len <= g_cxRamAlloc) { e->rFrom[k] = from; e->rLen[k] = len; }
            }
        }
        e->ahash = dlc_arrays(s, e);
        e->c.inputs = inputs;
        e->c.stride = stride;
        cx_gx_dl_capture_chunks(&e->c);
        e->c.nv = nv;
        e->c.ni = ni;
        e->firstOff = off;
        {
            u32 o = off;
            e->lastOff = off;
            while (o + 3 <= e->geoEnd)
            {
                if (!p[o]) { o++; continue; }
                if (p[o] < 0x80 || p[o] > 0xBF) break;
                e->lastOff = o;
                o += 3 + (((u32)p[o + 1] << 8) | p[o + 2]) * vertex_size(g, p[o] & 7);
            }
        }
        e->gen = be->dlGen(be->user);
        e->hits = 0;
        if (g_cxDlcLog < 0)
        {
            char line[400];
            int n = 0;
            g_cxDlcLog++;
            for (k = 0; k < 12; k++)
                if (e->rLen[k]) n += sprintf(line + n, " a%u %08X+%u", k, e->rFrom[k], e->rLen[k]);
            line[n] = 0;
            CX_INFO("[dlcap] %08X+%u state %08X: %u vertices %u indices, failures %u, gen %u:%s", addr, size, state, nv, ni, e->fails, e->gen, line);
        }
        e->flags |= DLC_CACHED;
        g_cxDlcStat[1]++;
        return 1;
    }
    if (g_cxDlCheck && (++e->hits <= DLC_PROBATION || e->hits % (u32)g_cxDlCheck == 0) && dlc_arrays(s, e) != e->ahash)
    {
        g_cxDlcStat[4]++;
        if (g_cxDlcDump > 0)
        {
            char line[400];
            int n = 0;
            g_cxDlcDump--;
            for (k = 0; k < 12; k++)
                if (e->rLen[k]) n += sprintf(line + n, " a%u %08X+%u", k, e->rFrom[k], e->rLen[k]);
            line[n] = 0;
            CX_INFO("[dlc] arrays changed under list %08X+%u at replay %u (failure %u):%s", addr, size, e->hits, e->fails + 1, line);
            dlc_dump(s, p, addr, size);
        }
        e->flags &= ~DLC_CACHED;
        if (++e->fails >= 2) e->flags |= DLC_NEVER | (4u << DLC_WHY_SHIFT);
        return 0;
    }
    {
        const u8 *q = p + e->firstOff;
        if (!cx_gx_dl_replay(s, q[0], q + 3, ((u32)q[1] << 8) | q[2], &e->c))
        {
            g_cxDlcStat[7]++;
            return 0;
        }
        q = p + e->lastOff;
        cx_gx_zfreeze_track(s, q[0], q + 3, ((u32)q[1] << 8) | q[2]);
        if (e->geoEnd < size) parse(s, p + e->geoEnd, size - e->geoEnd, 1);
    }
    g_cxDlcStat[0]++;
    return 1;
}
static CX_INLINE u32 fast_command(CxSystem *s, const u8 *p, u32 avail, int inDisplayList);

u64 g_cxRtcTicks[CX_RTC_COUNT], g_cxRtcCount[CX_RTC_COUNT], g_cxRtlTicks[CX_RTC_COUNT], g_cxRtlCount[CX_RTC_COUNT];

static CX_INLINE int rtc_class(const u8 *p)
{
    u8 op = p[0];
    if (op >= 0x80 && op <= 0xBF) return CX_RTC_DRAW;
    if (op == 0x61)
    {
        u8 reg = p[1];
        if (reg == 0x52) return CX_RTC_BPCOPY;
        if ((reg >= 0x60 && reg <= 0x65) || (reg >= 0x94 && reg <= 0x97) || (reg >= 0xB4 && reg <= 0xB7)) return CX_RTC_BPTEX;
        return CX_RTC_BP;
    }
    if (op == 0x08) return CX_RTC_CP;
    if (op == 0x10) return CX_RTC_XF;
    if (op >= 0x20 && op <= 0x3F) return CX_RTC_XFIDX;
    if (op == 0x40) return CX_RTC_CALL;
    return CX_RTC_OTHER;
}

u32 cx_gpu_ring_consume(CxGpuRing *r)
{
    CxSystem *rs = r->rs;
    u32 rd = r->rd, wr = r->wr, total = 0, k = 0;
    u64 t0;
    if (rd == wr) return 0;
    cx_lwsync();
    t0 = rs->gpu.clock ? rs->gpu.clock() : 0;
    while (rd != wr)
    {
        const u8 *p = r->buf + rd;
        u32 n;
        if (p[0] == 0xFF)
        {
            u32 kind = p[1], arg = cx_load_be32(p + 4);
            if (!kind)
            {
                total += r->size - rd;
                rd = 0;
                continue;
            }
            rd += 8;
            total += 8;
            if (kind == CX_RING_DROPXFB)
            {
                g_cxGxDropXfb |= arg ? (int)arg : 1;
                continue;
            }
            if (kind == CX_RING_MARK)
            {
                cx_lwsync();
                r->markDone = arg;
                continue;
            }
            if (kind == CX_RING_THP)
            {
                cx_thp_commit(arg);
                continue;
            }
            if (kind == CX_RING_SPLITRAM)
            {
                if (!arg)
                {
                    if (s_splitRam && !s_ringHomeRam)
                    {
                        s_ringHomeRam = rs->bus.ram;
                        rs->bus.ram = s_splitRam;
                    }
                }
                else
                {
                    if (s_ringHomeRam) rs->bus.ram = s_ringHomeRam;
                    s_ringHomeRam = NULL;
                    cx_lwsync();
                    s_splitDrawn = arg;
                }
                continue;
            }
            cx_lwsync();
            r->rd = rd;
            if (g_cxGxDrawTiming && rs->gpu.clock)
            {
                u64 c0 = rs->gpu.clock();
                int cl = kind == 1 || kind == 4 ? CX_RTC_PRESENT : CX_RTC_SPECIAL;
                r->special(r->user, kind, arg);
                g_cxRtcTicks[cl] += rs->gpu.clock() - c0;
                g_cxRtcCount[cl]++;
            }
            else r->special(r->user, kind, arg);
            continue;
        }
        if (g_cxGxDrawTiming && rs->gpu.clock)
        {
            u64 c0 = rs->gpu.clock();
            int cl = rtc_class(p);
            n = fast_command(rs, p, (wr > rd ? wr : r->size) - rd, 0);
            g_cxRtcTicks[cl] += rs->gpu.clock() - c0;
            g_cxRtcCount[cl]++;
        }
        else n = fast_command(rs, p, (wr > rd ? wr : r->size) - rd, 0);
        if (!n)
        {
            CX_ERROR("[gpu] render thread: incomplete command %02X in the ring", p[0]);
            rd = wr;
            break;
        }
        if (g_cxDffRecOn) cx_dff_rec_command(rs, p, n);
        rd += n;
        total += n;
        rs->gpu.commands++;
        if (!(++k & 255))
        {
            cx_lwsync();
            r->rd = rd;
        }
    }
    cx_lwsync();
    r->rd = rd;
    if (rs->gpu.clock) rs->gpu.ticksParse += rs->gpu.clock() - t0;
    return total;
}

int cx_gpu_split_begin(CxSystem *s, CxGpuRing *r, u32 size)
{
    CxSystem *rs = (CxSystem *)malloc(sizeof(CxSystem));
    r->buf = (u8 *)cx_big_alloc(size);
    if (!rs || !r->buf)
    {
        free(rs);
        cx_big_free(r->buf);
        r->buf = NULL;
        return -1;
    }
    r->size = size;
    r->wr = r->rd = r->wrLocal = r->rdSeen = r->wrPublished = 0;
    r->markDone = r->markSeq = r->markWait = 0;
    r->sleeping = 0;
    r->producerWaits = r->dropped = 0;
    memcpy(rs, s, sizeof(CxSystem));
    rs->gpu.pending = NULL;
    rs->gpu.pendingLen = rs->gpu.pendingCap = 0;
    rs->gpu.mode = CX_GPU_RENDER;
    rs->gpu.ring = r;
    r->rs = rs;
    s->gpu.mode = CX_GPU_FEED;
    s->gpu.ring = r;
    return 0;
}

void cx_gpu_split_end(CxSystem *s)
{
    CxGpuRing *r = s->gpu.ring;
    if (!r) return;
    if (r->parser) cx_gpu_parser_end(s);
    s->gpu.mode = CX_GPU_DIRECT;
    s->gpu.ring = NULL;
    free(r->rs);
    cx_big_free(r->buf);
    r->rs = NULL;
    r->buf = NULL;
}

void cx_gpu_split_resync(CxSystem *s)
{
    CxGpuRing *r = s->gpu.ring;
    CxGPU g;
    if (!r) return;
    cx_gpu_ring_sync(s);
    g = r->rs->gpu;
    r->rs->gpu = s->gpu;
    r->rs->gpu.bpGen = g.bpGen + 0x10000;
    r->rs->gpu.cpGen = g.cpGen + 0x10000;
    r->rs->gpu.pending = g.pending;
    r->rs->gpu.pendingLen = g.pendingLen;
    r->rs->gpu.pendingCap = g.pendingCap;
    r->rs->gpu.mode = CX_GPU_RENDER;
    r->rs->gpu.clock = g.clock;
    if (r->parser)
    {
        CxGPU *pg = &r->parser->ps->gpu;
        u8 *pending = pg->pending;
        u32 cap = pg->pendingCap;
        u64 (*clock)(void) = pg->clock;
        *pg = s->gpu;
        pg->pending = pending;
        pg->pendingCap = cap;
        pg->pendingLen = 0;
        pg->clock = clock;
        pg->mode = CX_GPU_FEED;
        r->cvMatA = s->gx ? s->gx->xf[0x1018] : 0;
        r->cvMatB = s->gx ? s->gx->xf[0x1019] : 0;
        r->cvDecSent = 0;
        r->cvBbox = g_cxBboxActive;
    }
}

static u32 parse(CxSystem *s, const u8 *p, u32 avail, int inDisplayList);

enum { PREC_WRAP = 0, PREC_CHUNK = 1, PREC_SPECIAL = 2 };

static u32 prec_size(u32 n) { return (16 + n + 15) & ~15u; }

static u8 *parser_reserve(CxGpuParser *p, u32 n)
{
    u32 need = prec_size(n);
    if (p->winOpen && p->winClose) p->winClose(p->winUser);
    {
        u32 rd = p->rdSeen, wr = p->wrLocal;
        if (wr >= rd ? wr + need + 16 <= p->size : wr + need < rd) return p->buf + wr;
    }
    for (;;)
    {
        u32 rd = p->rd, wr = p->wrLocal;
        cx_lwsync();
        p->rdSeen = rd;
        if (wr >= rd)
        {
            if (wr + need + 16 <= p->size) return p->buf + wr;
            if (rd > 0)
            {
                u32 *h = (u32 *)(p->buf + wr);
                h[0] = PREC_WRAP;
                h[1] = 0;
                p->wrLocal = 0;
                continue;
            }
        }
        else if (wr + need < rd)
            return p->buf + wr;
        cx_lwsync();
        p->wr = p->wrLocal;
        cx_sync();
        if (p->sleeping) p->kick(p->user);
        p->yield(p->user);
    }
}

static void parser_publish(CxGpuParser *p)
{
    cx_lwsync();
    p->wr = p->wrLocal;
    cx_sync();
    if (p->sleeping)
    {
        p->kicks++;
        p->kick(p->user);
    }
}

static void parser_put2(CxGpuParser *p, u32 kind, u32 seq, u32 arg, const u8 *a, u32 na, const u8 *b, u32 nb)
{
    u32 n = na + nb;
    u8 *d = parser_reserve(p, n);
    u32 *h = (u32 *)d;
    {
        uintptr_t a = ((uintptr_t)d + 127) & ~(uintptr_t)127, e = ((uintptr_t)d + prec_size(n)) & ~(uintptr_t)127;
        for (; a < e; a += 128) cx_zero_line128(a);
    }
    h[0] = kind;
    h[1] = n;
    h[2] = seq;
    h[3] = arg;
    if (na) memcpy(d + 16, a, na);
    if (nb) memcpy(d + 16 + na, b, nb);
    p->wrLocal += prec_size(n);
}

static void parser_put(CxGpuParser *p, u32 kind, u32 seq, u32 arg, const u8 *data, u32 n)
{
    parser_put2(p, kind, seq, arg, data, n, NULL, 0);
}

static void parser_wait(CxGpuParser *p, u32 seq)
{
    if ((s32)(p->done - seq) >= 0)
    {
        cx_lwsync();
        return;
    }
    p->cpuWaits++;
    parser_publish(p);
    while ((s32)(p->done - seq) < 0)
    {
        if (p->sleeping) p->kick(p->user);
        p->yield(p->user);
    }
    cx_lwsync();
}

enum { LATE_STEP = 262144 };
static u32 s_lateSeq;
static u64 s_lateSkipped, s_lateUntil;

static u64 cpu_skipped(const CxSystem *s)
{
    const CxJit *j = s->jit;
    return j ? j->stats.idleCycles + j->stats.pollCycles + j->stats.waitCycles + j->stats.yieldCycles : 0;
}

static int parser_late(CxSystem *s, CxGpuParser *p, u32 seq)
{
    CxGpuRing *ring = s->gpu.ring;
    u64 sk;
    if ((s32)(p->done - seq) >= 0)
    {
        const CxGpuParserResult *r = &p->res[seq % CX_GPU_PARSER_QUEUE];
        cx_lwsync();
        if (!r->tokenMark || (s32)(ring->markDone - r->tokenMark) >= 0) return 0;
        if (ring->sleeping) ring->kick(ring->user);
    }
    else
    {
        parser_publish(p);
        if (p->sleeping) p->kick(p->user);
    }
    sk = cpu_skipped(s);
    if (s_lateSeq != seq)
    {
        s_lateSeq = seq;
        g_cxGpuLateEvents++;
    }
    else if (sk - s_lateSkipped > LATE_STEP / 2)
    {
        g_cxGpuLateIdle++;
        return 0;
    }
    if (s->cpu.cycles >= p->qWhen[p->qHead] + g_cxGpuLate || p->qCount > CX_GPU_PARSER_QUEUE - 16)
    {
        g_cxGpuLateMax++;
        return 0;
    }
    s_lateSkipped = sk;
    s_lateUntil = s->cpu.cycles + LATE_STEP;
    g_cxGpuLateN++;
    return 1;
}

static void parser_deliver(CxSystem *s, int all)
{
    CxGPU *g = &s->gpu;
    CxGpuParser *p = g->ring->parser;
    while (p->qCount && (all || p->qWhen[p->qHead] <= s->cpu.cycles))
    {
        u32 seq = p->qSeq[p->qHead];
        const CxGpuParserResult *r = &p->res[seq % CX_GPU_PARSER_QUEUE];
        if (g_cxGpuLate && !all && !s_heldGate && parser_late(s, p, seq)) break;
        parser_wait(p, seq);
        if (s_qSplit[p->qHead])
        {
            s_qSplit[p->qHead] = 0;
            held_push(r);
            STRACE(s, "B chunk %u: tokens %u finishes %u -> held %u", STR_HEAD(s), seq, r->tokens, r->finishes, s_heldWr - s_heldRd);
            p->qHead = (p->qHead + 1) % CX_GPU_PARSER_QUEUE;
            p->qCount--;
            continue;
        }
        if ((r->finishes || r->tokens) &&
            held_own(r->token, r->tokens != 0, r->tokenInt, r->finishes, r->tokenMark, r->tokens || (g_cxPeSync & 5)))
        {
            STRACE(s, "A chunk %u: tokens %u (%04X) finishes %u -> behind the held ones (%u)", STR_HEAD(s), seq, r->tokens, r->token,
                   r->finishes, s_heldWr - s_heldRd);
            p->qHead = (p->qHead + 1) % CX_GPU_PARSER_QUEUE;
            p->qCount--;
            continue;
        }
        if (r->finishes || r->tokens)
            STRACE(s, "A chunk %u: tokens %u (%04X int %d) finishes %u -> the game (gate %d held %u)", STR_HEAD(s), seq, r->tokens, r->token,
                   r->tokenInt, r->finishes, s_heldGate, s_heldWr - s_heldRd);
        if (r->finishes)
        {
            g->peFinishIntPending = 1;
            g->drawDones += r->finishes;
            if (g_cxPeSync & 5) g->ring->markWait = r->tokenMark;
        }
        if (r->tokens)
        {
            g->peTokenPending = (u16)r->token;
            if (r->tokenInt) g->peTokenIntPending = 1;
            g->ring->markWait = r->tokenMark;
        }
        p->qHead = (p->qHead + 1) % CX_GPU_PARSER_QUEUE;
        p->qCount--;
    }
}

static void parser_schedule(CxSystem *s)
{
    CxGpuParser *p = s->gpu.ring->parser;
    if (!p->qCount) return;
    if (g_cxGpuLate && s_lateUntil > s->cpu.cycles && s_lateUntil - s->cpu.cycles <= LATE_STEP && s_lateSeq == p->qSeq[p->qHead])
        cx_sched_set(&s->cpu.sched, CX_EV_PE, s_lateUntil);
    else
        cx_sched_set(&s->cpu.sched, CX_EV_PE, p->qWhen[p->qHead]);
}

static void parser_hand_off2(CxSystem *s, const u8 *data, u32 n, const u8 *data2, u32 n2);
#define PARSER_IN_PLACE ((const u8 *)1)

static void parser_hand_off(CxSystem *s, const u8 *data, u32 n) { parser_hand_off2(s, data, n, NULL, 0); }

int g_cxGpuRunDirect = 1;
void (*g_cxHandOffTap)(const u8 *data, u32 n, const u8 *data2, u32 n2);

static void parser_hand_off2(CxSystem *s, const u8 *data, u32 n, const u8 *data2, u32 n2)
{
    CxGpuParser *p = s->gpu.ring->parser;
    if (g_cxHandOffTap) g_cxHandOffTap(data, n, data2, n2);
    u32 lat = g_cxGpuLatencyBig && n + n2 >= 32768u ? g_cxGpuLatencyBig :
              g_cxGpuLatencyGame && (g_cxGpuLatencyGame < 1000000u || n + n2 >= 32768u) ? g_cxGpuLatencyGame : p->latency;
    u32 win = p->window;
    u64 when;
    if (g_cxGpuLatencyGame)
        while (win > lat && win > 1024u) win >>= 1;
    when = ((s->cpu.cycles + lat) | (win - 1)) + 1;
    u32 q;
    if (p->qCount)
    {
        u64 last = p->qWhen[(p->qHead + p->qCount - 1) % CX_GPU_PARSER_QUEUE];
        if (when < last) when = last;
    }
    if (p->qCount == CX_GPU_PARSER_QUEUE)
    {
        u32 head = p->qHead;
        p->qWhen[head] = 0;
        parser_deliver(s, 0);
        cx_sched_set(&s->cpu.sched, CX_EV_PE, s->cpu.cycles);
    }
    p->seq++;
    if (data2 != PARSER_IN_PLACE)
        parser_put2(p, PREC_CHUNK, p->seq, s_chunkArg, data, n, data2, n2);
    else
    {
        u32 *h = (u32 *)(p->buf + p->wrLocal);
        h[0] = PREC_CHUNK;
        h[1] = n;
        h[2] = p->seq;
        h[3] = 0;
        p->wrLocal += prec_size(n);
        n2 = 0;
    }
    q = (p->qHead + p->qCount) % CX_GPU_PARSER_QUEUE;
    s_qSplit[q] = (u8)(s_chunkArg >> 1 & 1);
    p->qSeq[q] = p->seq;
    p->qWhen[q] = when;
    p->qCount++;
    if (s->cpu.sched.when[CX_EV_PE] > when) cx_sched_set(&s->cpu.sched, CX_EV_PE, when);
    p->chunks++;
    p->bytes += n + n2;
    parser_publish(p);
}

static void parse_state_copy(CxGPU *d, const CxGPU *f)
{
    d->vcdLo = f->vcdLo;
    d->vcdHi = f->vcdHi;
    memcpy(d->vat, f->vat, sizeof(d->vat));
    memcpy(d->vtxSize, f->vtxSize, sizeof(d->vtxSize));
    memcpy(d->cpRegs, f->cpRegs, sizeof(d->cpRegs));
    memcpy(d->bpRegs, f->bpRegs, sizeof(d->bpRegs));
    d->bpMask = f->bpMask;
    d->commands = f->commands;
    d->primitives = f->primitives;
    d->vertices = f->vertices;
    d->displayLists = f->displayLists;
    d->efbCopies = f->efbCopies;
    d->listBytes = f->listBytes;
    d->retries = f->retries;
    d->xfbCopies = f->xfbCopies;
}

static void parser_sync(CxSystem *s)
{
    CxGPU *g = &s->gpu;
    CxGpuParser *p = g->ring->parser;
    CxGPU *pg = &p->ps->gpu;
    if (p->winOpen && p->winClose) p->winClose(p->winUser);
    parser_publish(p);
    while (p->rd != p->wrLocal || (s32)(p->done - p->seq) < 0)
    {
        if (p->sleeping) p->kick(p->user);
        p->yield(p->user);
    }
    cx_lwsync();
    if (p->qCount)
    {
        parser_deliver(s, 1);
        pe_raise(s);
    }
    parse_state_copy(g, pg);
    if (pg->pendingLen)
    {
        if (g->pendingLen + pg->pendingLen > g->pendingCap)
        {
            u32 cap = g->pendingLen + pg->pendingLen + 65536;
            u8 *b = (u8 *)realloc(g->pending, cap);
            if (b)
            {
                g->pending = b;
                g->pendingCap = cap;
            }
        }
        if (g->pendingLen + pg->pendingLen <= g->pendingCap)
        {
            memmove(g->pending + pg->pendingLen, g->pending, g->pendingLen);
            memcpy(g->pending, pg->pending, pg->pendingLen);
            g->pendingLen += pg->pendingLen;
        }
        pg->pendingLen = 0;
    }
}

u32 cx_gpu_parser_run(CxGpuParser *p)
{
    CxSystem *ps = p->ps;
    CxGPU *g = &ps->gpu;
    u32 n = 0, rd = p->rd;
    while (rd != p->wr)
    {
        const u32 *h;
        cx_lwsync();
        h = (const u32 *)(p->buf + rd);
        if (h[0] == PREC_WRAP)
        {
            rd = 0;
            continue;
        }
        if (h[0] == PREC_SPECIAL)
            cx_gpu_ring_special(ps, h[2], h[3]);
        else
        {
            u32 len = h[1], used;
            CxGpuParserResult *r = &p->res[h[2] % CX_GPU_PARSER_QUEUE];
            u64 t0 = g->clock ? g->clock() : 0;
            r->finishes = r->tokens = r->token = r->tokenInt = 0;
            if (g->pendingLen + len > g->pendingCap)
            {
                u32 cap = g->pendingCap ? g->pendingCap : 65536;
                u8 *b;
                while (cap < g->pendingLen + len) cap *= 2;
                b = (u8 *)realloc(g->pending, cap);
                if (b)
                {
                    g->pending = b;
                    g->pendingCap = cap;
                }
            }
            if (g->pendingLen + len <= g->pendingCap)
            {
                memcpy(g->pending + g->pendingLen, h + 4, len);
                g->pendingLen += len;
            }
            {
                u8 *ram = ps->bus.ram;
                if ((h[3] & 1) && s_splitRam)
                {
                    ps->bus.ram = s_splitRam;
                    g_cxBusMirrorOf = &ps->bus;
                    g_cxBusMirror = ram;
                }
                s_tokOn = (h[3] & 2) != 0;
                s_peOut = r;
                used = parse(ps, g->pending, g->pendingLen, 0);
                s_peOut = NULL;
                s_tokOn = 0;
                ps->bus.ram = ram;
                g_cxBusMirror = NULL;
                if (h[3] & 2)
                {
                    cx_lwsync();
                    s_splitDone = h[2];
                }
            }
            r->tokenMark = 0;
            if (((r->tokens && (g_cxPeSync & 2)) || (r->finishes && (g_cxPeSync & 5))) && g_cxPeMark)
            {
                r->tokenMark = ++g->ring->markSeq ? g->ring->markSeq : ++g->ring->markSeq;
                cx_gpu_ring_special(ps, CX_RING_MARK, r->tokenMark);
            }
            if (used)
            {
                memmove(g->pending, g->pending + used, g->pendingLen - used);
                g->pendingLen -= used;
            }
            if (h[3] & 4) g->pendingLen = 0;
            {
                CxGpuRing *rr = g->ring;
                if ((rr->wrLocal - rr->wrPublished) % rr->size >= 16384) cx_gpu_ring_publish(ps);
            }
            if (g->clock) g->ticksParse += g->clock() - t0;
            cx_lwsync();
            p->done = h[2];
        }
        rd += prec_size(h[1]);
        cx_lwsync();
        p->rd = rd;
        n++;
    }
    if (n) cx_gpu_ring_publish(ps);
    return n;
}

int cx_gpu_parser_begin(CxSystem *s, CxGpuParser *p, u32 size, u32 latency)
{
    CxSystem *ps;
    if (s->gpu.mode != CX_GPU_FEED || !s->gpu.ring) return -1;
    ps = (CxSystem *)malloc(sizeof(CxSystem));
    p->buf = (u8 *)cx_big_alloc(size);
    if (!ps || !p->buf)
    {
        free(ps);
        cx_big_free(p->buf);
        p->buf = NULL;
        return -1;
    }
    memcpy(ps, s, sizeof(CxSystem));
    ps->gpu.pending = NULL;
    ps->gpu.pendingLen = ps->gpu.pendingCap = 0;
    ps->gpu.mode = CX_GPU_FEED;
    p->size = size;
    p->wr = p->rd = p->wrLocal = p->rdSeen = 0;
    p->done = p->seq = 0;
    p->sleeping = 0;
    p->latency = latency ? latency : 20000;
    if (!p->window || (p->window & (p->window - 1))) p->window = 131072;
    p->qHead = p->qCount = 0;
    p->cpuWaits = p->chunks = p->bytes = 0;
    p->ps = ps;
    s->gpu.ring->cvMatA = s->gx ? s->gx->xf[0x1018] : 0;
    s->gpu.ring->cvMatB = s->gx ? s->gx->xf[0x1019] : 0;
    s->gpu.ring->cvDecSent = 0;
    s->gpu.ring->cvBbox = g_cxBboxActive;
    if (!s->gxBackend || s->softGpu) s->gpu.ring->convert = 0;
    s->gpu.ring->parser = p;
    s->gpu.mode = CX_GPU_HANDOFF;
    return 0;
}

void cx_gpu_parser_end(CxSystem *s)
{
    CxGpuParser *p = s->gpu.ring ? s->gpu.ring->parser : NULL;
    if (!p) return;
    parser_sync(s);
    s->gpu.mode = CX_GPU_FEED;
    s->gpu.ring->parser = NULL;
    free(p->ps->gpu.pending);
    free(p->ps);
    cx_big_free(p->buf);
    p->ps = NULL;
    p->buf = NULL;
}

u64 cx_gpu_xfb_copies(CxSystem *s)
{
    if (s->gpu.mode == CX_GPU_HANDOFF) return s->gpu.ring->parser->ps->gpu.xfbCopies;
    return s->gpu.xfbCopies;
}

u64 cx_gpu_primitives(CxSystem *s)
{
    return s->gpu.mode == CX_GPU_HANDOFF ? s->gpu.ring->parser->ps->gpu.primitives : s->gpu.primitives;
}

u32 cx_gpu_copy_dest(CxSystem *s)
{
    const CxGPU *g = s->gpu.mode == CX_GPU_HANDOFF ? &s->gpu.ring->parser->ps->gpu : &s->gpu;
    return (g->bpRegs[0x4B] & 0xFFFFFF) << 5;
}

static CX_NOINLINE u32 command(CxSystem *s, const u8 *p, u32 avail, int inDisplayList)
{
    CxGPU *g = &s->gpu;
    u8 op = p[0];
    u32 n = 0;
    if (op >= 0x80 && op <= 0xBF)
    {
        u32 count, vsize;
        if (avail < 3) return 0;
        count = cx_load_be16(p + 1);
        vsize = g->vtxSize[op & 7];
        if (!vsize)
        {
            vsize = vertex_size(g, op & 7);
            g->vtxSize[op & 7] = vsize;
        }
        n = 3 + count * vsize;
        if (avail < n) return 0;
        if (!FEEDS(g))
        {
            g->primitives++;
            g->vertices += count;
            if (s->softGpu) cx_gx_draw(s, op, p + 3, count);
            else if (s->gxBackend && !g_cxGpuNoDraw)
            {
                if (g_cxDlSkip && g->mode == CX_GPU_RENDER)
                {
                    g_cxDlAllDraws++;
                    if (s_dlSkipNow) g_cxDlDraws++;
                    if (s_dlSkipNow == 2) { g_cxDlSkipped++; return n; }
                    if (s_dlSkipNow && g_cxDlSkip == 3) dp_draw(s, op, p + 3, count);
                }
                if (g_cxBboxActive) cx_gx_bbox_track(s, op, p + 3, count);
                if (g_cxRtSkipNow && !s_dlcCap) return n;
                if (s_dlcCap) dlc_draw(s, op, p + 3, count);
                cx_gx_hw_draw(s, op, p + 3, count);
            }
        }
    }
    else if (op == 0x00)
        return 1;
    else if (op == 0x08)
    {
        if (avail < 6) return 0;
        on_cp(g, p[1], cx_load_be32(p + 2));
        n = 6;
    }
    else if (op == 0x10)
    {
        u32 k;
        if (avail < 5) return 0;
        k = ((cx_load_be32(p + 1) >> 16) & 0xF) + 1;
        n = 5 + k * 4;
        if (avail < n) return 0;
        if (!FEEDS(g) && (s->softGpu || s->gxBackend)) cx_gx_xf_load(s, cx_load_be32(p + 1) & 0xFFFF, k, p + 5);
    }
    else if (op == 0x20 || op == 0x28 || op == 0x30 || op == 0x38)
    {
        if (avail < 5) return 0;
        if (!FEEDS(g) && (s->softGpu || s->gxBackend)) cx_gx_xf_indexed(s, (op - 0x20) >> 3, cx_load_be32(p + 1));
        n = 5;
    }
    else if (op == 0x40)
    {
        u32 addr, size;
        if (avail < 9) return 0;
        addr = cx_load_be32(p + 1) & (g_cxWii ? 0x1FFFFFE0u : 0x01FFFFE0u);
        size = cx_load_be32(p + 5) & ~31u;
        if (g->mode == CX_GPU_RENDER || g->mode == CX_GPU_SKIM)
        {
            int was = s_dlSkipNow;
            if (avail < 9 + size) return 0;
            if (g_cxDlCache && g->mode == CX_GPU_RENDER && s->gxBackend && s->gxBackend->dlStore && !s->softGpu && !g_cxDlSkip &&
                !s_dlcCap)
            {
                if (dlc_call(s, p + 9, addr, size)) return 9 + size;
                parse(s, p + 9, size, 1);
                return 9 + size;
            }
            if (g_cxDlSkip && g->mode == CX_GPU_RENDER)
            {
                int known = dl_known(addr, size);
                g_cxDlCalls++;
                if (known) g_cxDlKnown++;
                s_dlSkipNow = 1 + (g_cxDlSkip == 2 && known);
                if (g_cxDlSkip == 3) dp_begin();
                parse(s, p + 9, size, 1);
                if (g_cxDlSkip == 3) dp_end(addr, size, p + 9, known);
            }
            else
                parse(s, p + 9, size, 1);
            s_dlSkipNow = was;
            return 9 + size;
        }
        g->displayLists++;
        if (inDisplayList)
            CX_WARN("[gpu] display list called from a display list (ignored)");
        else if (addr + size <= g_cxRamAlloc)
        {
            g->listBytes += size;
#ifndef _XBOX
            {
                static int s_dlLog = -1;
                if (s_dlLog < 0) { const char *e = getenv("CX_DL_LOG"); s_dlLog = e ? atoi(e) : 0; }
                if (s_dlLog && s->frames >= (u64)s_dlLog)
                    fprintf(stderr, "[dllog] frame %llu list %08X size %u hash %016llX state %08X\n", (unsigned long long)s->frames, addr, size,
                            (unsigned long long)dp_hash(s->bus.ram + addr, size, 1469598103934665603ull), dlc_state(g));

            }
#endif
            if (g->mode == CX_GPU_FEED)
            {
                u64 t1 = g->clock ? g->clock() : 0, t0;
                u8 *d = ring_reserve(s, 9 + size);
                if (d)
                {
                    memcpy(d, p, 9);
                    cx_store_be32(d + 5, size);
                    cx_copy(d + 9, s->bus.ram + addr, size);
                    if (g_cxGpuTrace) g_cxGpuTrace(d, 9 + size);
                }
                t0 = g->clock ? g->clock() : 0;
                if (t1) g->ring->ticksFeed += t0 - t1;
                parse(s, d ? d + 9 : s->bus.ram + addr, size, 1);
                if (d) g->ring->wrLocal += 9 + size;
                if (t0) g->ring->ticksLists += g->clock() - t0;
            }
            else
                parse(s, s->bus.ram + addr, size, 1);
        }
        return 9;
    }
    else if (op == 0x44 || op == 0x48)
        return 1;
    else if (op == 0x61)
    {
        if (avail < 5) return 0;
        on_bp(s, p[1], ((u32)p[2] << 16) | ((u32)p[3] << 8) | p[4]);
        n = 5;
    }
    else
    {
        static u32 reported;
        if (reported++ < 16)
            CX_WARN("[gpu] unknown command %02X (after %llu commands, %llu FIFO bytes; %02X %02X %02X %02X %02X %02X %02X)", op,
                    (unsigned long long)s->gpu.commands, (unsigned long long)s->gpu.fifoBytes, avail > 1 ? p[1] : 0, avail > 2 ? p[2] : 0,
                    avail > 3 ? p[3] : 0, avail > 4 ? p[4] : 0, avail > 5 ? p[5] : 0, avail > 6 ? p[6] : 0, avail > 7 ? p[7] : 0);
        return 1;
    }
    return n;
}

static u32 idle_commands(const CxGPU *g, const u32 *xf, const u8 *p, u32 avail, u32 *n)
{
    u32 off = 0, k = 0;
    while (off < avail)
    {
        const u8 *q = p + off;
        u32 left = avail - off, op = q[0];
        if (op == 0x08)
        {
            if (left < 6 || g->cpRegs[q[1]] != cx_load_be32(q + 2)) break;
            off += 6;
        }
        else if (op == 0x00)
        {
            off++;
            while (off + 4 <= avail && ((uintptr_t)(p + off) & 3) && !p[off]) off++;
            while (off + 4 <= avail && !((uintptr_t)(p + off) & 3) && !*(const u32 *)(p + off)) off += 4;
        }
        else if (op == 0x61)
        {
            u32 r;
            if (left < 5 || g->bpMask != 0xFFFFFF) break;
            r = q[1];
            if (!(r < 0x40 || (r >= 0x80 && r < 0xE0) || (r >= 0xE8 && r < 0xFE))) break;
            if (g->bpRegs[r] != (((u32)q[2] << 16) | ((u32)q[3] << 8) | q[4])) break;
            off += 5;
        }
        else if (op == 0x10 && xf)
        {
            u32 a, c, i;
            if (left < 5) break;
            c = (q[2] & 0xF) + 1;
            a = ((u32)q[3] << 8) | q[4];
            if (left < 5 + c * 4 || a < 0x1000 || a + c > CX_XF_SIZE) break;
            for (i = 0; i < c; i++)
                if (xf[a + i] != cx_load_be32(q + 5 + 4 * i)) break;
            if (i < c) break;
            off += 5 + c * 4;
        }
        else break;
        k++;
    }
    *n = k;
    return off;
}

static void gap_count(const u8 *p, u32 avail)
{
    if (avail < 2) return;
    g_cxGxGapNext[p[0]]++;
    if (p[0] == 0x61) g_cxGxGapReg[0][p[1]]++;
    else if (p[0] == 0x08) g_cxGxGapReg[1][p[1]]++;
}

static CX_INLINE u32 fast_command(CxSystem *s, const u8 *p, u32 avail, int inDisplayList)
{
    CxGPU *g = &s->gpu;
    u32 op = p[0];
    if (g_cxDlSkip == 3 && s_dlSkipNow && avail >= 5 && op < 0x80) dp_cmd(p);
    if (s_dlcCap && op && op < 0x80)
    {
        g_cxGxSeen[5] = op;
        g_cxGxSeen[6] = avail > 1 ? p[1] : 0;
        cx_gx_dl_capture_fail();
    }
    if (op == 0x61 && g->mode == CX_GPU_RENDER)
    {
        u32 reg, value, mask, v;
        if (avail < 5) return 0;
        reg = p[1];
        value = ((u32)p[2] << 16) | ((u32)p[3] << 8) | p[4];
        if (reg == 0xFE)
        {
            g->bpMask = value;
            return 5;
        }
        mask = g->bpMask;
        v = (g->bpRegs[reg] & ~mask) | (value & mask);
        if (v != g->bpRegs[reg]) g->bpGen++;
        g->bpRegs[reg] = v;
        if (mask != 0xFFFFFF) g->bpMask = 0xFFFFFF;
        if (reg == 0x52 && ((v >> 14) & 1)) g->xfbCopies++;
        cx_gx_bp(s, reg);
        return 5;
    }
    if (op == 0x08)
    {
        if (avail < 6) return 0;
        on_cp(g, p[1], cx_load_be32(p + 2));
        return 6;
    }
    if (op == 0x00)
    {
        u32 n = 1;
        while (n < avail && !p[n]) n++;
        return n;
    }
    if (op - 0x80 < 0x40 && g->mode == CX_GPU_RENDER && s->gxBackend && !s->softGpu && !g_cxGpuNoDraw)
    {
        u32 count, vsize, n;
        if (avail < 3) return 0;
        count = ((u32)p[1] << 8) | p[2];
        vsize = g->vtxSize[op & 7];
        if (!vsize) return command(s, p, avail, inDisplayList);
        n = 3 + count * vsize;
        if (avail < n) return 0;
        g->primitives++;
        g->vertices += count;
        if (g_cxDlSkip)
        {
            g_cxDlAllDraws++;
            if (s_dlSkipNow) g_cxDlDraws++;
            if (s_dlSkipNow == 2) { g_cxDlSkipped++; return n; }
            if (s_dlSkipNow && g_cxDlSkip == 3) dp_draw(s, op, p + 3, count);
        }
        if (g_cxBboxActive) cx_gx_bbox_track(s, op, p + 3, count);
        if (g_cxRtSkipNow && !s_dlcCap) return n;
        if (s_dlcCap) dlc_draw(s, op, p + 3, count);
        if (g_cxGxRun && op < 0xA8 && !s_dlcCap && !g_cxBboxActive && !g_cxDlSkip && n + 3 <= avail && (p[n] == op || g_cxGxRun >= 2))
        {
            enum { RUN_PRIMS = 64, RUN_VERTICES = 2048, RUN_WRITES = 256 };
            CxGxRunWrite rw[RUN_WRITES];
            u32 nw = 0, wu;
            const u8 *rd[RUN_PRIMS];
            u32 rn[RUN_PRIMS], k = 0, off = n, tot = count, idle = 0, joined = 0;
            while (k < RUN_PRIMS && off + 3 <= avail)
            {
                u32 c2, n2, at = off, ni = 0;
                if (p[at] != op)
                {
                    if (g_cxGxRun < 2 || p[at] >= 0x80) break;
                    for (;;)
                    {
                        u32 reg, one;
                        at += idle_commands(g, s->gx->xf, p + at, avail - at, &one);
                        ni += one;
                        if (at + 6 > avail || p[at] != 0x08 || nw >= RUN_WRITES) break;
                        reg = p[at + 1];
                        if ((reg & 0xE0) != 0xA0 || (reg & 0xF) >= 12) break;
                        rw[nw].at = k;
                        rw[nw].reg = reg;
                        rw[nw].old = g->cpRegs[reg];
                        rw[nw].value = g->cpRegs[reg] = cx_load_be32(p + at + 2);
                        nw++;
                        ni++;
                        at += 6;
                    }
                    if (at + 3 > avail) break;
                    if (p[at] != op)
                    {
                        if (g_cxGxDrawTiming) gap_count(p + at, avail - at);
                        break;
                    }
                }
                c2 = ((u32)p[at + 1] << 8) | p[at + 2];
                n2 = 3 + c2 * vsize;
                if (at + n2 > avail || tot + c2 > RUN_VERTICES) break;
                idle += ni;
                if (ni) joined++;
                off = at;
                rd[k] = p + off + 3;
                rn[k] = c2;
                k++;
                tot += c2;
                off += n2;
            }
            for (wu = nw; wu--; ) g->cpRegs[rw[wu].reg] = rw[wu].old;
            while (nw && rw[nw - 1].at >= k) nw--;
            if (k)
            {
                cx_gx_run_offer(rd, rn, k, rw, nw);
                cx_gx_hw_draw(s, op, p + 3, count);
                if (cx_gx_run_taken())
                {
                    g->primitives += k;
                    g_cxGxGapStat[0] += idle;
                    g_cxGxGapStat[1] += joined;
                    g->vertices += tot - count;
                    if (nw) g->cpGen++;
                    return off;
                }
                return n;
            }
        }
        cx_gx_hw_draw(s, op, p + 3, count);
        return n;
    }
    if (op == 0xFE && g->mode == CX_GPU_RENDER)
    {
        u32 off = p[2], count = ((u32)p[4] << 8) | p[5], stride = ((u32)p[6] << 8) | p[7], n = off + count * stride * 4;
        if (avail < n) return 0;
        g->primitives++;
        g->vertices += count;
        if (s->gxBackend && !s->softGpu && !g_cxGpuNoDraw && !g_cxRtSkipNow) cx_gx_hw_draw_pre(s, p[1], (const u32 *)(p + off), count, stride, p[3]);
        return n;
    }
    if (op == 0xFD && g->mode == CX_GPU_RENDER)
    {
        u32 off = p[2];
        if (avail < off + 14 * 2 * 4 * 4) return 0;
        if (s->gx) cx_gx_vtx_decode(s, (const float *)(p + off));
        return off + 14 * 2 * 4 * 4;
    }
    if (op == 0x10 && g->mode == CX_GPU_RENDER && (s->softGpu || s->gxBackend))
    {
        u32 k, n;
        if (avail < 5) return 0;
        k = (p[2] & 0xF) + 1;
        n = 5 + k * 4;
        if (avail < n) return 0;
        cx_gx_xf_load(s, ((u32)p[3] << 8) | p[4], k, p + 5);
        return n;
    }
    return command(s, p, avail, inDisplayList);
}

static u32 skim(CxSystem *s, const u8 *p, u32 avail, int inDisplayList, int stopAtList)
{
    CxGPU *g = &s->gpu;
    u32 done = 0, count = 0, prims = 0;
    while (done < avail)
    {
        const u8 *q = p + done;
        u32 op = q[0], left = avail - done, n;
        if (op - 0x80 < 0x40)
        {
            u32 vs;
            if (stopAtList == 2 && op < 0xA8 && !g->ring->cvBbox) break;
            if (left < 3) break;
            vs = g->vtxSize[op & 7];
            if (!vs)
            {
                vs = vertex_size(g, op & 7);
                g->vtxSize[op & 7] = vs;
            }
            n = 3 + (((u32)q[1] << 8) | q[2]) * vs;
            if (left < n) break;
            prims++;
        }
        else if (op == 0x00)
        {
            n = 1;
            while (n < left && !q[n]) n++;
            count += n - 1;
        }
        else if (op == 0x61)
        {
            u32 reg, v, m;
            if (left < 5) break;
            reg = q[1];
            v = ((u32)q[2] << 16) | ((u32)q[3] << 8) | q[4];
            if (reg == 0xFE || reg == 0x45 || reg == 0x47 || reg == 0x48 || reg == 0x52)
                on_bp(s, reg, v);
            else if ((reg == 0x55 || reg == 0x56) && g_cxBboxEnable && g->ring)
            {
                m = g->bpMask;
                g->bpRegs[reg] = (g->bpRegs[reg] & ~m) | (v & m);
                if (m != 0xFFFFFF) g->bpMask = 0xFFFFFF;
                g->ring->cvBbox = 1;
            }
            else
            {
                m = g->bpMask;
                g->bpRegs[reg] = (g->bpRegs[reg] & ~m) | (v & m);
                if (m != 0xFFFFFF) g->bpMask = 0xFFFFFF;
            }
            n = 5;
        }
        else if (op == 0x08)
        {
            if (left < 6) break;
            on_cp(g, q[1], ((u32)q[2] << 24) | ((u32)q[3] << 16) | ((u32)q[4] << 8) | q[5]);
            n = 6;
        }
        else if (op == 0x10)
        {
            if (left < 5) break;
            n = 5 + ((q[2] & 0xF) + 1) * 4;
            if (left < n) break;
            if (stopAtList == 2)
            {
                u32 a = ((u32)q[3] << 8) | q[4], k = (q[2] & 0xF) + 1;
                if (a <= 0x1019 && a + k > 0x1018)
                {
                    if (a <= 0x1018) g->ring->cvMatA = cx_load_be32(q + 5 + (0x1018 - a) * 4);
                    if (a + k > 0x1019) g->ring->cvMatB = cx_load_be32(q + 5 + (0x1019 - a) * 4);
                }
            }
        }
        else
        {
            if (op == 0x40 && stopAtList && !inDisplayList) break;
            if (stopAtList == 2 && g_cxXfSnap && (op == 0x20 || op == 0x28 || op == 0x30 || op == 0x38)) break;
            n = command(s, q, left, inDisplayList);
            if (!n) break;
        }
        done += n;
        count++;
    }
    g->commands += count;
    g->primitives += prims;
    return done;
}

static u32 convert_draw(CxSystem *s, const u8 *p, u32 avail)
{
    CxGPU *g = &s->gpu;
    CxGpuRing *r = g->ring;
    u32 op = p[0], vat = op & 7, count, vs, n, stride, need, off;
    const float *dec;
    u8 *d;
    if (avail < 3) return 0;
    count = ((u32)p[1] << 8) | p[2];
    vs = g->vtxSize[vat];
    if (!vs)
    {
        vs = vertex_size(g, vat);
        g->vtxSize[vat] = vs;
    }
    n = 3 + count * vs;
    if (avail < n) return 0;
    g->primitives++;
    if (g_cxGpuTrace) g_cxGpuTrace(p, n);
    if (!count || !vs) return n;
    stride = cx_gx_vtx_prepare(s, vat, r->cvMatA, r->cvMatB, &dec);
    if (!r->cvDecSent || !cx_same_words(r->cvDec, dec, sizeof(r->cvDec)))
    {
        d = ring_reserve(s, 8 + 15 + sizeof(r->cvDec));
        if (d)
        {
            off = 8 + ((16 - (((u32)(uintptr_t)d + 8) & 15)) & 15);
            d[0] = 0xFD;
            d[1] = 0;
            d[2] = (u8)off;
            d[3] = 0;
            memcpy(d + off, dec, sizeof(r->cvDec));
            r->wrLocal += off + sizeof(r->cvDec);
            memcpy(r->cvDec, dec, sizeof(r->cvDec));
            r->cvDecSent = 1;
        }
    }
    need = count * stride * 4;
    if (g_cxGxRun >= 2 && r->cvLast && r->cvEnd == r->wrLocal && r->cvLast[1] == op && count < 256 &&
        (op < 0x88 || (op >= 0x90 && op < 0x98) || (op >= 0x98 && count >= 4 && !(count & 1))) &&
        (((u32)r->cvLast[6] << 8) | r->cvLast[7]) == stride)
    {
        u32 had = ((u32)r->cvLast[4] << 8) | r->cvLast[5];
        if (had + count <= 1024 && (op >= 0x98 ? (r->cvLast[3] ? r->cvLast[3] : had) == count : had % (op < 0x88 ? 4 : 3) == 0))
        {
            d = ring_reserve(s, need);
            if (d && r->cvLast && d == r->buf + r->cvEnd && !((u32)(uintptr_t)d & 15))
            {
                cx_gx_vtx_convert(s, p + 3, count, (u32 *)d);
                if (op >= 0x98) r->cvLast[3] = (u8)count;
                had += count;
                r->cvLast[4] = (u8)(had >> 8);
                r->cvLast[5] = (u8)had;
                r->wrLocal += need;
                r->cvEnd = r->wrLocal;
                r->converted++;
                r->convertedBytes += need;
                g_cxGxGapStat[3]++;
                return n;
            }
        }
    }
    d = ring_reserve(s, 8 + 15 + need);
    if (!d) return n;
    off = 8 + ((16 - (((u32)(uintptr_t)d + 8) & 15)) & 15);
    d[0] = 0xFE;
    d[1] = (u8)op;
    d[2] = (u8)off;
    d[3] = 0;
    d[4] = (u8)(count >> 8);
    d[5] = (u8)count;
    d[6] = (u8)(stride >> 8);
    d[7] = (u8)stride;
    cx_gx_vtx_convert(s, p + 3, count, (u32 *)(d + off));
    r->wrLocal += off + need;
    r->cvLast = d;
    r->cvEnd = r->wrLocal;
    r->converted++;
    r->convertedBytes += need;
    return n;
}

static u32 feed_convert(CxSystem *s, const u8 *p, u32 avail, int inList)
{
    CxGPU *g = &s->gpu;
    u32 done = 0, seg = 0, n;
    for (;;)
    {
        if (g_cxGxRun >= 2 && done == seg && g->ring->cvLast && g->ring->cvEnd == g->ring->wrLocal)
        {
            u32 ni;
            done += idle_commands(g, NULL, p + done, avail - done, &ni);
            seg = done;
            g->commands += ni;
            g_cxGxGapStat[2] += ni;
            if (g_cxGxDrawTiming && done < avail) gap_count(p + done, avail - done);
        }
        done += skim(s, p + done, avail - done, inList, 2);
        if (done >= avail) break;
        if (p[done] - 0x80u < 0x28)
        {
            if (done > seg) feed(s, p + seg, done - seg);
            seg = done;
            n = convert_draw(s, p + done, avail - done);
            if (!n) break;
            done += n;
            seg = done;
            g->commands++;
            continue;
        }
        if (g_cxXfSnap && (p[done] == 0x20 || p[done] == 0x28 || p[done] == 0x30 || p[done] == 0x38))
        {
            u8 x[5 + 16 * 4];
            u32 arg, which, index, count, addr, base, stride, src, i;
            if (avail - done < 5) break;
            if (done > seg) feed(s, p + seg, done - seg);
            arg = cx_load_be32(p + done + 1);
            which = (p[done] - 0x20) >> 3;
            index = arg >> 16;
            count = ((arg >> 12) & 0xF) + 1;
            addr = arg & 0xFFF;
            base = g->cpRegs[0xA0 + 12 + which];
            stride = g->cpRegs[0xB0 + 12 + which];
            src = (base + index * stride) & g_cxRamMask;
            x[0] = 0x10;
            cx_store_be32(x + 1, (count - 1) << 16 | addr);
            for (i = 0; i < count; i++)
                cx_store_be32(x + 5 + 4 * i, src + 4 * i + 4 <= g_cxRamAlloc ? cx_load_be32(s->bus.ram + src + 4 * i) : 0);
            feed(s, x, 5 + 4 * count);
            done += 5;
            seg = done;
            g->commands++;
            g_cxXfSnaps++;
            continue;
        }
        if (p[done] == 0x40 && !inList)
        {
            static u8 *buf;
            static u32 cap;
            u32 addr, size;
            if (avail - done < 9) break;
            if (done > seg) feed(s, p + seg, done - seg);
            addr = cx_load_be32(p + done + 1) & (g_cxWii ? 0x1FFFFFE0u : 0x01FFFFE0u);
            size = cx_load_be32(p + done + 5) & ~31u;
            done += 9;
            seg = done;
            g->commands++;
            g->displayLists++;
            if (addr + size > g_cxRamAlloc) continue;
            g->listBytes += size;
            if (cap < size)
            {
                u8 *b = (u8 *)realloc(buf, size + 65536);
                if (!b) continue;
                buf = b;
                cap = size + 65536;
            }
            cx_copy(buf, s->bus.ram + addr, size);
            feed_convert(s, buf, size, 1);
            continue;
        }
        break;
    }
    if (done > seg) feed(s, p + seg, done - seg);
    if (done < avail && !inList) g->retries++;
    return done;
}

static u32 parse_body(CxSystem *s, const u8 *p, u32 avail, int inDisplayList);

static u32 parse(CxSystem *s, const u8 *p, u32 avail, int inDisplayList)
{
    u32 r;
    if (!inDisplayList) return parse_body(s, p, avail, 0);
    g_cxGxInList++;
    r = parse_body(s, p, avail, inDisplayList);
    g_cxGxInList--;
    return r;
}

static u32 parse_body(CxSystem *s, const u8 *p, u32 avail, int inDisplayList)
{
    u32 done = 0, count = 0;
    if (s->gpu.mode == CX_GPU_FEED && !inDisplayList && s->gpu.ring->convert && s->gpu.ring->parser)
        return feed_convert(s, p, avail, 0);
    if (s->gpu.mode == CX_GPU_FEED && !inDisplayList)
    {
        u32 seg = 0;
        for (;;)
        {
            done += skim(s, p + done, avail - done, 0, 1);
            if (done < avail && p[done] == 0x40 && avail - done >= 9)
            {
                if (done > seg) feed(s, p + seg, done - seg);
                done += command(s, p + done, avail - done, 0);
                s->gpu.commands++;
                seg = done;
                continue;
            }
            if (done < avail) s->gpu.retries++;
            break;
        }
        if (done > seg) feed(s, p + seg, done - seg);
        return done;
    }
    if (FEEDS(&s->gpu))
    {
        done = skim(s, p, avail, inDisplayList, 0);
        if (done < avail) s->gpu.retries++;
        return done;
    }
    if (inDisplayList && g_cxGxDrawTiming && s->gpu.clock && s->gpu.mode == CX_GPU_RENDER)
    {
        while (done < avail)
        {
            u64 c0 = s->gpu.clock();
            int cl = rtc_class(p + done);
            u32 n = fast_command(s, p + done, avail - done, inDisplayList);
            g_cxRtlTicks[cl] += s->gpu.clock() - c0;
            g_cxRtlCount[cl]++;
            if (!n)
            {
                s->gpu.retries++;
                break;
            }
            count++;
            done += n;
        }
        s->gpu.commands += count;
        return done;
    }
    while (done < avail)
    {
        u32 n = fast_command(s, p + done, avail - done, inDisplayList);
        if (!n)
        {
            s->gpu.retries++;
            break;
        }
        if (g_cxDffRecOn) cx_dff_rec_command(s, p + done, n);
        count++;
        done += n;
    }
    s->gpu.commands += count;
    return done;
}

u32 cx_gpu_skim(CxSystem *s, const u8 *p, u32 n)
{
    int mode = s->gpu.mode;
    u64 cmds = s->gpu.commands;
    s->gpu.mode = CX_GPU_SKIM;
    parse(s, p, n, 0);
    s->gpu.mode = mode;
    return (u32)(s->gpu.commands - cmds);
}

static void cp_update(CxSystem *s)
{
    CxGPU *g = &s->gpu;
    int ovf = g->fifoDistance > g->fifoHi, unf = g->fifoDistance < g->fifoLo, irq;
    g->cpStatus = (u16)((g->cpStatus & ~(STAT_OVF | STAT_UNF)) | (ovf ? STAT_OVF : 0) | (unf ? STAT_UNF : 0));
    irq = (g->cpCtrl & CTRL_READ_ENABLE) &&
          (((g->cpStatus & STAT_BP) && (g->cpCtrl & CTRL_BP_INT)) || (ovf && (g->cpCtrl & CTRL_OVF_INT)) ||
           (unf && (g->cpCtrl & CTRL_UNF_INT)));
    if (irq != g->cpInterrupt)
    {
        g->cpInterrupt = irq;
        cx_pi_set_interrupt(s, CX_INT_CP, irq);
    }
}

static void run_gpu(CxSystem *s)
{
    CxGPU *g = &s->gpu;
    u64 t0 = g->clock ? g->clock() : 0;
    while ((g->cpCtrl & CTRL_READ_ENABLE) && g->fifoDistance >= 32 && !(g->cpStatus & STAT_BP))
    {
        u32 took = 0, used;
        if (g_cxGpuRunDirect && g->mode == CX_GPU_HANDOFF && !g->pendingLen && !(g->fifoRp & 31) && g->fifoBase <= g->fifoRp &&
            g->fifoRp <= g->fifoEnd)
        {
            u32 rp = g->fifoRp, size = g->fifoEnd + 32 - g->fifoBase, total = g->fifoDistance & ~31u, n1, n2;
            int ok = total <= size;
            if (g->cpCtrl & CTRL_BP_ENABLE)
            {
                u32 bp = g->fifoBp;
                if (!(bp & 31) && bp >= g->fifoBase && bp <= g->fifoEnd)
                {
                    u32 toBp = bp >= rp ? bp - rp : bp + size - rp;
                    if (toBp < total) total = toBp;
                }
            }
            n1 = g->fifoEnd + 32 - rp;
            if (n1 > total) n1 = total;
            n2 = total - n1;
            if (ok && total && (rp & g_cxRamMask) + n1 <= g_cxRamAlloc && (g->fifoBase & g_cxRamMask) + n2 <= g_cxRamAlloc)
            {
                u64 th = g->clock ? g->clock() : 0;
                parser_hand_off2(s, cx_ram(s, rp), n1, n2 ? cx_ram(s, g->fifoBase) : NULL, n2);
                if (th) g_cxGatherTicks[2] += g->clock() - th;
                g->fifoBytes += total;
                g->fifoDistance -= total;
                g->fifoRp = n2 ? g->fifoBase + n2 : rp + n1 > g->fifoEnd ? g->fifoBase : rp + n1;
                continue;
            }
        }
        while (g->fifoDistance >= 32)
        {
            u32 rp = g->fifoRp;
            if ((g->cpCtrl & CTRL_BP_ENABLE) && rp == g->fifoBp)
            {
                g->cpStatus |= STAT_BP;
                STRACE(s, "GPU stops at the breakpoint %08X (wp %08X)", STR_HEAD(s), g->fifoBp, g->fifoWp);
                break;
            }
            if (g->pendingLen + 32 > g->pendingCap)
            {
                u32 cap = g->pendingCap > 65536 ? g->pendingCap : 65536;
                u8 *p;
                while (cap < g->pendingLen + 32) cap *= 2;
                p = (u8 *)realloc(g->pending, cap);
                if (!p)
                {
                    CX_ERROR("[gpu] out of memory for the command FIFO");
                    break;
                }
                g->pending = p;
                g->pendingCap = cap;
            }
            memcpy(g->pending + g->pendingLen, cx_ram(s, rp), 32);
            g->pendingLen += 32;
            g->fifoBytes += 32;
            g->fifoRp = rp == g->fifoEnd ? g->fifoBase : rp + 32;
            g->fifoDistance -= 32;
            took++;
        }
        if (!took) break;
        if (g->mode == CX_GPU_HANDOFF)
        {
            u64 th = g->clock ? g->clock() : 0;
            parser_hand_off(s, g->pending, g->pendingLen);
            if (th) g_cxGatherTicks[2] += g->clock() - th;
            g->pendingLen = 0;
            continue;
        }
        used = parse(s, g->pending, g->pendingLen, 0);
        if (used)
        {
            memmove(g->pending, g->pending + used, g->pendingLen - used);
            g->pendingLen -= used;
        }
    }
    if ((g->cpCtrl & CTRL_BP_ENABLE) && g->fifoRp == g->fifoBp) g->cpStatus |= STAT_BP;
    cp_update(s);
    if (g->mode == CX_GPU_FEED)
    {
        CxGpuRing *r = g->ring;
        if ((r->wrLocal - r->wrPublished) % r->size >= 16384) cx_gpu_ring_publish(s);
    }
    if (g->clock) g->ticksParse += g->clock() - t0;
}

static void gather_write(CxSystem *s, u32 value, int size)
{
    CxGPU *g = &s->gpu;
    int i;
    for (i = size - 1; i >= 0; i--) g->gatherPipe[g->gatherCount++] = (u8)(value >> (8 * i));
    if (g_cxSpanProf) g_cxSpanGx += (u32)size;
    cx_gpu_gather_flush(s);
}

static int gather_burst(CxSystem *s, const u8 *p)
{
    CxGPU *g = &s->gpu;
    CxPI *pi = &s->pi;
    if (!(pi->fifoWp & 127) && (g->cpCtrl & CTRL_LINK) && pi->fifoWp == g->fifoWp && pi->fifoWp + 128 <= pi->fifoEnd + 32 &&
        g->fifoDistance + 128 <= pi->fifoEnd + 32 - pi->fifoBase && pi->fifoWp + 128 <= g_cxRamAlloc)
    {
        cx_zero_line128(cx_ram(s, pi->fifoWp));
    }
    memcpy(cx_ram(s, pi->fifoWp), p, 32);
    cx_bus_mark(&s->bus, pi->fifoWp, 32);
    pi->fifoWp = pi->fifoWp == pi->fifoEnd ? pi->fifoBase : pi->fifoWp + 32;
    if (!(g->cpCtrl & CTRL_LINK)) return 0;
    g->fifoWp = g->fifoWp == g->fifoEnd ? g->fifoBase : g->fifoWp + 32;
    g->fifoDistance += 32;
    return 1;
}

u64 g_cxGatherTicks[4];
int g_cxGatherRam = 0;
int g_cxGatherDirectOn = 1;
int g_cxGatherBulk = 1;
u64 g_cxGatherDirect;
u64 g_cxGatherInPlace;

void (*g_cxGatherTap)(CxSystem *s, const u8 *p, u32 n);

int (*g_cxGatherRedirect)(CxSystem *s, const u8 *p, u32 n);

void cx_gpu_gather_bytes(CxSystem *s, const u8 *p, u32 n)
{
    CxGPU *g = &s->gpu;
    if (g_cxGatherRedirect && g_cxGatherRedirect(s, p, n)) return;
    if (g_cxGatherTap) g_cxGatherTap(s, p, n);
    CxPI *pi = &s->pi;
    int linked = 0;
    u64 t0 = g->clock ? g->clock() : 0, t1;
    if (g_cxGatherDirectOn && g->mode == CX_GPU_HANDOFF && g->gatherCount + n >= 32 && !g->pendingLen && !g->fifoDistance &&
        (g->cpCtrl & (CTRL_LINK | CTRL_READ_ENABLE | CTRL_BP_ENABLE)) == (CTRL_LINK | CTRL_READ_ENABLE) &&
        !(g->cpStatus & STAT_BP) && pi->fifoWp == g->fifoWp && g->fifoRp == g->fifoWp)
    {
        u32 head = 0, body, k;
        if (g->gatherCount)
        {
            head = 32 - g->gatherCount;
            memcpy(g->gatherPipe + g->gatherCount, p, head);
        }
        body = (n - head) & ~31u;
        for (k = 0; k < (head ? 32 : 0) + body; k += 32)
        {
            if (g_cxGatherRam) memcpy(cx_ram(s, pi->fifoWp), k < 32 && head ? g->gatherPipe : p + head + k - (head ? 32 : 0), 32);
            pi->fifoWp = pi->fifoWp == pi->fifoEnd ? pi->fifoBase : pi->fifoWp + 32;
        }
        g->fifoWp = g->fifoRp = pi->fifoWp;
        g->fifoBytes += (head ? 32 : 0) + body;
        parser_hand_off2(s, head ? g->gatherPipe : NULL, head ? 32 : 0, p + head, body);
        g->gatherCount = n - head - body;
        if (g->gatherCount) memcpy(g->gatherPipe, p + head + body, g->gatherCount);
        cp_update(s);
        g_cxGatherDirect++;
        if (g->clock)
        {
            g_cxGatherTicks[1] += g->clock() - t0;
            g_cxGatherTicks[3]++;
        }
        return;
    }
    if (g_cxGatherBulk && n >= 96 && !(pi->fifoWp & 31) && pi->fifoWp <= pi->fifoEnd &&
        (!(g->cpCtrl & CTRL_LINK) || (pi->fifoWp == g->fifoWp && pi->fifoBase == g->fifoBase && pi->fifoEnd == g->fifoEnd)))
    {
        int link = (g->cpCtrl & CTRL_LINK) != 0;
        u32 body;
        if (g->gatherCount)
        {
            u32 head = 32 - g->gatherCount;
            memcpy(g->gatherPipe + g->gatherCount, p, head);
            linked |= gather_burst(s, g->gatherPipe);
            g->gatherCount = 0;
            p += head;
            n -= head;
        }
        body = n & ~31u;
        while (body)
        {
            u32 a = pi->fifoWp & g_cxRamMask, room = pi->fifoEnd + 32 - pi->fifoWp, k = body < room ? body : room, o;
            u8 *dst;
            if (a + k > g_cxRamAlloc) break;
            dst = s->bus.ram + a;
            for (o = (0u - a) & 127u; o + 128 <= k; o += 128) cx_zero_line128(dst + o);
            memcpy(dst, p, k);
            cx_bus_mark(&s->bus, pi->fifoWp, k);
            pi->fifoWp = pi->fifoWp + k > pi->fifoEnd ? pi->fifoBase : pi->fifoWp + k;
            if (link)
            {
                g->fifoWp = pi->fifoWp;
                g->fifoDistance += k;
                linked = 1;
            }
            p += k;
            n -= k;
            body -= k;
        }
    }
    while (n)
    {
        u32 k;
        if (!g->gatherCount && n >= 32)
        {
            linked |= gather_burst(s, p);
            p += 32;
            n -= 32;
            continue;
        }
        k = 32 - g->gatherCount;
        if (k > n) k = n;
        memcpy(g->gatherPipe + g->gatherCount, p, k);
        g->gatherCount += k;
        p += k;
        n -= k;
        if (g->gatherCount == 32)
        {
            linked |= gather_burst(s, g->gatherPipe);
            g->gatherCount = 0;
        }
    }
    t1 = g->clock ? g->clock() : 0;
    if (linked) run_gpu(s);
    if (g->clock)
    {
        g_cxGatherTicks[0] += t1 - t0;
        g_cxGatherTicks[1] += g->clock() - t1;
        g_cxGatherTicks[3]++;
    }
}

void cx_gpu_gather_flush(CxSystem *s)
{
    CxGPU *g = &s->gpu;
    u32 off = 0;
    int linked = 0;
    if (g_cxGatherRedirect && g->gatherCount && g_cxGatherRedirect(s, g->gatherPipe, g->gatherCount))
    {
        g->gatherCount = 0;
        return;
    }
    while (g->gatherCount - off >= 32)
    {
        linked |= gather_burst(s, g->gatherPipe + off);
        off += 32;
    }
    if (off)
    {
        memmove(g->gatherPipe, g->gatherPipe + off, g->gatherCount - off);
        g->gatherCount -= off;
    }
    if (linked) run_gpu(s);
}

void cx_gpu_gather_reset(CxSystem *s)
{
    if (s->gpu.gatherCount >= 32) cx_gpu_gather_flush(s);
    s->gpu.gatherCount = 0;
}

static u16 cp_read(CxSystem *s, u32 off);

int cx_gpu_split_ready(CxSystem *s)
{
    CxGPU *g = &s->gpu;
    CxPI *pi = &s->pi;
    return !g->fifoDistance && (g->cpCtrl & (CTRL_LINK | CTRL_READ_ENABLE | CTRL_BP_ENABLE)) == (CTRL_LINK | CTRL_READ_ENABLE) &&
           !(g->cpStatus & STAT_BP) && pi->fifoWp == g->fifoWp && g->fifoRp == g->fifoWp && s_heldRd == s_heldWr;
}

u32 cx_gpu_split_wp(CxSystem *s, u32 bursts)
{
    CxPI *pi = &s->pi;
    u32 size = pi->fifoEnd - pi->fifoBase + 32;
    if (!size || pi->fifoWp < pi->fifoBase) return pi->fifoWp;
    return pi->fifoBase + (u32)(((u64)(pi->fifoWp - pi->fifoBase) + (u64)bursts * 32) % size);
}

void cx_gpu_split_account(CxSystem *s, u32 bursts)
{
    CxGPU *g = &s->gpu;
    s->pi.fifoWp = cx_gpu_split_wp(s, bursts);
    g->fifoWp = g->fifoRp = s->pi.fifoWp;
    g->fifoBytes += (u64)bursts * 32;
    cp_update(s);
}

void cx_gpu_split_ram(u8 *ram) { s_splitRam = ram; }

int cx_gpu_split_parsed(void)
{
    cx_lwsync();
    return s_splitDone == s_splitSent && s_splitDrawn == s_splitEndSent;
}

void cx_gpu_split_finish(CxSystem *s)
{
    u32 seq;
    if (!s_splitOpen) return;
    s_splitOpen = 0;
    if (!s->gpu.ring) return;
    seq = s_splitEndSent + 1;
    if (!seq) seq = 1;
    s_splitEndSent = seq;
    cx_sync();
    cx_gpu_ring_special(s, CX_RING_SPLITRAM, seq);
}

void cx_gpu_split_cut(CxSystem *s)
{
    CxGPU *g = &s->gpu;
    if (g->mode == CX_GPU_HANDOFF)
    {
        static const u8 none[1] = { 0 };
        s_chunkArg = 2 | 4;
        parser_hand_off(s, none, 0);
        s_chunkArg = 0;
        s_splitSent = g->ring->parser->seq;
        return;
    }
    g->pendingLen = 0;
}

void cx_gpu_split_feed(CxSystem *s, const u8 *data, u32 n, u8 *ram)
{
    CxGPU *g = &s->gpu;
    if (!n) return;
    if (ram && g->ring && !s_splitOpen)
    {
        s_splitOpen = 1;
        s_splitRam = ram;
        cx_sync();
        cx_gpu_ring_special(s, CX_RING_SPLITRAM, 0);
    }
    if (g->mode == CX_GPU_HANDOFF)
    {
        s_chunkArg = 2 | (ram ? 1 : 0);
        s_splitRam = ram ? ram : s_splitRam;
        parser_hand_off(s, data, n);
        s_chunkArg = 0;
        s_splitSent = g->ring->parser->seq;
        return;
    }
    {
        CxGpuParserResult r;
        u8 *keep = s->bus.ram;
        u32 used;
        memset(&r, 0, sizeof(r));
        if (g->pendingLen + n > g->pendingCap)
        {
            u32 cap = g->pendingCap > 65536 ? g->pendingCap : 65536;
            u8 *b;
            while (cap < g->pendingLen + n) cap *= 2;
            b = (u8 *)realloc(g->pending, cap);
            if (!b) return;
            g->pending = b;
            g->pendingCap = cap;
        }
        memcpy(g->pending + g->pendingLen, data, n);
        g->pendingLen += n;
        if (ram)
        {
            s->bus.ram = ram;
            g_cxBusMirrorOf = &s->bus;
            g_cxBusMirror = keep;
        }
        s_tokOn = 1;
        s_peOut = &r;
        used = parse(s, g->pending, g->pendingLen, 0);
        s_peOut = NULL;
        s_tokOn = 0;
        s->bus.ram = keep;
        g_cxBusMirror = NULL;
        if (used)
        {
            memmove(g->pending, g->pending + used, g->pendingLen - used);
            g->pendingLen -= used;
        }
        if (g->mode == CX_GPU_FEED)
        {
            CxGpuRing *rr = g->ring;
            if ((rr->wrLocal - rr->wrPublished) % rr->size >= 16384) cx_gpu_ring_publish(s);
        }
        held_push(&r);
        if (s_heldRd != s_heldWr) pe_raise(s);
    }
}

u32 cx_gpu_split_cp_read(CxSystem *s, u32 off, u32 wp)
{
    CxGPU *g = &s->gpu;
    g->fifoWp = g->fifoRp = wp;
    g->fifoDistance = 0;
    g->cpStatus &= ~STAT_BP;
    return cp_read(s, off & 0xFE);
}

static u32 gp_mmio_read(void *ctx, u32 addr, int size)
{
    (void)ctx;
    (void)addr;
    (void)size;
    return 0;
}

static void gp_mmio_write(void *ctx, u32 addr, u32 value, int size)
{
    (void)addr;
    gather_write((CxSystem *)ctx, value, size);
}

static u32 *cp_reg32(CxGPU *g, u32 off)
{
    switch (off & ~2u)
    {
    case 0x20: return &g->fifoBase;
    case 0x24: return &g->fifoEnd;
    case 0x28: return &g->fifoHi;
    case 0x2C: return &g->fifoLo;
    case 0x30: return &g->fifoDistance;
    case 0x34: return &g->fifoWp;
    case 0x38: return &g->fifoRp;
    case 0x3C: return &g->fifoBp;
    }
    return NULL;
}

static u16 cp_read(CxSystem *s, u32 off)
{
    CxGPU *g = &s->gpu;
    u32 *r;
    switch (off)
    {
    case 0x00:
    {
        u16 st = (u16)(g->cpStatus & (STAT_OVF | STAT_UNF | STAT_BP));
        if (!g->fifoDistance || g->fifoRp == g->fifoWp) st |= STAT_READ_IDLE;
        if (!g->fifoDistance || (g->cpStatus & STAT_BP) || !(g->cpCtrl & CTRL_READ_ENABLE)) st |= STAT_CMD_IDLE;
        return st;
    }
    case 0x02: return g->cpCtrl;
    case 0x04: return 0;
    case 0x06: return g->cpPerf;
    case 0x0A: return g->cpUnk0A;
    case 0x64: return 4;
    }
    r = cp_reg32(g, off);
    if (r) return (u16)((off & 2) ? (*r >> 16) : *r);
    return 0;
}

static void cp_write(CxSystem *s, u32 off, u16 v)
{
    CxGPU *g = &s->gpu;
    u32 *r;
    switch (off)
    {
    case 0x02:
        if ((g->cpCtrl ^ v) & CTRL_BP_ENABLE)
            STRACE(s, "CP control %02X -> %02X (bp %08X, fifo wp %08X rp %08X, pc %08X)", STR_HEAD(s), g->cpCtrl, v & 0x3F, g->fifoBp, g->fifoWp,
                   g->fifoRp, s->cpu.pc);
        g->cpCtrl = (u16)(v & 0x3F);
        if (!(g->cpCtrl & CTRL_BP_ENABLE)) g->cpStatus &= ~STAT_BP;
        run_gpu(s);
        return;
    case 0x04:
        if (v & 1) g->cpStatus &= ~STAT_OVF;
        if (v & 2) g->cpStatus &= ~STAT_UNF;
        run_gpu(s);
        return;
    case 0x06: g->cpPerf = (u16)(v & 7); return;
    case 0x0A: g->cpUnk0A = (u16)(v & 0xFF); return;
    }
    r = cp_reg32(g, off);
    if (r)
    {
        if (off & 2) *r = (*r & 0xFFFF) | ((u32)(v & (g_cxWii ? 0x1FFF : 0x03FF)) << 16);
        else *r = (*r & 0xFFFF0000u) | (v & 0xFFE0);
        if (r == &g->fifoBp) g->cpStatus &= ~STAT_BP;
        if (r == &g->fifoDistance && (off & 2)) run_gpu(s);
    }
}

static u32 cp_mmio_read(void *ctx, u32 addr, int size)
{
    return cx_mmio16_read((CxSystem *)ctx, addr, size, cp_read);
}

static void cp_mmio_write(void *ctx, u32 addr, u32 value, int size)
{
    cx_mmio16_write((CxSystem *)ctx, addr, value, size, cp_read, cp_write);
}

static u16 pe_read(CxSystem *s, u32 off)
{
    CxGPU *g = &s->gpu;
    switch (off)
    {
    case 0x00: return g->peZConf;
    case 0x02: return g->peAlphaConf;
    case 0x04: return g->peDstAlpha;
    case 0x06: return g->peAlphaMode;
    case 0x08: return g->peAlphaRead;
    case 0x0A: return g->peCtrl;
    case 0x0E: return g->peToken;
    case 0x10: case 0x12: case 0x14: case 0x16:
        if (!s->gx) return 0;
        cx_gpu_ring_sync(s);
        g_cxBboxActive = 0;
        if (g->ring) g->ring->cvBbox = 0;
        return (u16)g_cxBbox[(off - 0x10) >> 1];
    }
    return 0;
}

static void pe_write(CxSystem *s, u32 off, u16 v)
{
    CxGPU *g = &s->gpu;
    switch (off)
    {
    case 0x00: g->peZConf = v; break;
    case 0x02: g->peAlphaConf = v; break;
    case 0x04: g->peDstAlpha = v; break;
    case 0x06: g->peAlphaMode = v; break;
    case 0x08: g->peAlphaRead = v; break;
    case 0x0A:
        if (v & PE_TOKEN) g->peSignalToken = 0;
        if (v & PE_FINISH) g->peSignalFinish = 0;
        g->peCtrl = (u16)(v & (PE_TOKEN_EN | PE_FINISH_EN));
        pe_update_interrupts(s);
        break;
    }
}

static u32 pe_mmio_read(void *ctx, u32 addr, int size)
{
    return cx_mmio16_read((CxSystem *)ctx, addr, size, pe_read);
}

static void pe_mmio_write(void *ctx, u32 addr, u32 value, int size)
{
    cx_mmio16_write((CxSystem *)ctx, addr, value, size, pe_read, pe_write);
}

void cx_gpu_reset(CxSystem *s)
{
    g_cxDlcEpoch++;
    u8 *pending = s->gpu.pending;
    u32 cap = s->gpu.pendingCap;
    memset(&s->gpu, 0, sizeof(s->gpu));
    s->gpu.pending = pending;
    s->gpu.pendingCap = cap;
    s->gpu.bpMask = 0xFFFFFF;
}

void cx_gpu_free(CxSystem *s)
{
    free(s->gpu.pending);
    s->gpu.pending = NULL;
    s->gpu.pendingCap = 0;
}

void cx_gpu_map(CxSystem *s)
{
    cx_bus_map_mmio(&s->bus, 0x0C000000, 0x1000, cp_mmio_read, cp_mmio_write, s);
    cx_bus_map_mmio(&s->bus, 0x0C001000, 0x1000, pe_mmio_read, pe_mmio_write, s);
    cx_bus_map_mmio(&s->bus, 0x0C008000, 0x400, gp_mmio_read, gp_mmio_write, s);
}

enum { WIN_PREFIX = 32 };

u8 *cx_gpu_gather_open(CxSystem *s, u32 room, void (*close)(void *user), void *user)
{
    CxGPU *g = &s->gpu;
    CxGpuParser *p;
    u8 *d;
    u32 g0 = g->gatherCount;
    if (g_cxGatherRedirect) return NULL;
    if (g->mode != CX_GPU_HANDOFF || !g->ring || !(p = g->ring->parser) || p->winOpen || !g_cxGatherDirectOn) return NULL;
    d = parser_reserve(p, room + WIN_PREFIX);
    {
        uintptr_t a = ((uintptr_t)d + 127) & ~(uintptr_t)127, e = ((uintptr_t)d + prec_size(room + WIN_PREFIX)) & ~(uintptr_t)127;
        for (; a < e; a += 128) cx_zero_line128(a);
    }
    if (g0) memcpy(d + 16, g->gatherPipe, g0);
    p->winOpen = 1;
    p->winBase = d;
    p->winPrefix = g0;
    p->winClose = close;
    p->winUser = user;
    return d + 16 + g0;
}

void cx_gpu_gather_commit(CxSystem *s, u32 n)
{
    CxGPU *g = &s->gpu;
    CxPI *pi = &s->pi;
    CxGpuParser *p = g->ring->parser;
    u8 *d = p->winBase;
    u32 g0 = p->winPrefix, total = g0 + n, body, k;
    u64 t0 = g->clock ? g->clock() : 0;
    p->winOpen = 0;
    if (!n) return;
    if (g->gatherCount != g0 || total < 32 || g->pendingLen || g->fifoDistance ||
        (g->cpCtrl & (CTRL_LINK | CTRL_READ_ENABLE | CTRL_BP_ENABLE)) != (CTRL_LINK | CTRL_READ_ENABLE) ||
        (g->cpStatus & STAT_BP) || pi->fifoWp != g->fifoWp || g->fifoRp != g->fifoWp || d != p->buf + p->wrLocal ||
        (g0 && memcmp(d + 16, g->gatherPipe, g0)))
    {
        static u8 tmp[16384];
        if (n > sizeof(tmp)) n = sizeof(tmp);
        memcpy(tmp, d + 16 + g0, n);
        cx_gpu_gather_bytes(s, tmp, n);
        return;
    }
    body = total & ~31u;
    for (k = 0; k < body; k += 32)
    {
        if (g_cxGatherRam) memcpy(cx_ram(s, pi->fifoWp), d + 16 + k, 32);
        pi->fifoWp = pi->fifoWp == pi->fifoEnd ? pi->fifoBase : pi->fifoWp + 32;
    }
    g->fifoWp = g->fifoRp = pi->fifoWp;
    g->fifoBytes += body;
    g->gatherCount = total - body;
    if (g->gatherCount) memcpy(g->gatherPipe, d + 16 + body, g->gatherCount);
    parser_hand_off2(s, NULL, body, PARSER_IN_PLACE, 0);
    cp_update(s);
    g_cxGatherDirect++;
    g_cxGatherInPlace++;
    if (g->clock)
    {
        g_cxGatherTicks[1] += g->clock() - t0;
        g_cxGatherTicks[3]++;
    }
}

u32 cx_gpu_vertex_size(const CxGPU *g, u32 vat) { return vertex_size(g, vat & 7); }
