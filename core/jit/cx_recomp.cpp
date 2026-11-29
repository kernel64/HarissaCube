// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_recomp_rt.h"
#include "cx_jit_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include "../common/cx_crc32.h"
#include "../common/cx_log.h"
#include "../hw/cx_hw.h"
#include <stddef.h>

int g_cxRecomp;
int g_cxRcTrace;
int g_cxRcTime;
u64 g_cxRcMisaligned;
int g_cxRcCheck;

#if !defined(CX_RC_GEN)
const CxRcGame *const g_cxRcGames[] = { 0 };
#endif

static u64 s_runs, s_slow, s_checks, s_bad, s_unchecked;
static void drain(CxRcCtx *x);

void cx_rc_stats(u64 *runs, u64 *slow, u64 *checks, u64 *bad)
{
    *runs = s_runs;
    *slow = s_slow;
    *checks = s_checks;
    *bad = s_bad;
}

static int root_allowed(u32 pc)
{
#if defined(_XBOX)
    (void)pc;
    return 1;
#else
    const char *only = getenv("CX_RECOMP_ONLY"), *skip = getenv("CX_RECOMP_SKIP"), *p;
    char buf[16];
    sprintf(buf, "%08X", pc);
    if (only)
    {
        for (p = only; *p; p++)
            if (!strncmp(p, buf, 8)) return 1;
        return 0;
    }
    if (skip)
        for (p = skip; *p; p++)
            if (!strncmp(p, buf, 8)) return 0;
    return 1;
#endif
}

static const CxRcGame *find_game(const char *id)
{
    u32 k;
    for (k = 0; g_cxRcGames[k]; k++)
        if (!strncmp(g_cxRcGames[k]->id, id, 6)) return g_cxRcGames[k];
    return NULL;
}

int cx_rc_game_roots(const char *gameId)
{
    const CxRcGame *g = find_game(gameId);
    return g ? (int)g->nRoots : 0;
}

const void *cx_rc_match(CxJit *j, const u8 *ram, u32 phys, u32 pc)
{
    const CxRcGame *g;
    u32 k, r;
    (void)phys;
    if (!g_cxRecomp) return NULL;
    g = find_game(j->sys->gameId);
    if (!g) return NULL;
    for (k = 0; k < g->nRoots; k++)
    {
        const CxRcRoot *rt = &g->roots[k];
        if (rt->pc != pc || !root_allowed(pc)) continue;
        for (r = 0; r < rt->nRanges; r++)
        {
            const CxRcRange *rg = &rt->ranges[r];
            u32 o = rg->pc & 0x01FFFFFFu;
            if (o + 4 * rg->words > CX_RAM_SIZE || cx_crc32(0, ram + o, 4 * rg->words) != rg->crc) return NULL;
        }
        return (const void *)rt->fn;
    }
    return NULL;
}

enum { CHK_GP = 1 << 20 };
static u8 *s_chkRam, *s_chkRamC, *s_chkGp;
static CxGekko s_chkCpu, s_chkCpuC;
static u32 s_chkLen, s_chkN, s_chkReports, s_chkWp, s_chkGc;

static void check_start(CxRcCtx *x)
{
    CxGekko *c = x->c;
    if (!s_chkRam)
    {
        s_chkRam = (u8 *)malloc(CX_RAM_SIZE);
        s_chkRamC = (u8 *)malloc(CX_RAM_SIZE);
        s_chkGp = (u8 *)malloc(CHK_GP + 64);
        if (!s_chkRam || !s_chkRamC || !s_chkGp) return;
    }
    if (c->exceptions) return;
    drain(x);
    memcpy(s_chkRam, x->ram, CX_RAM_SIZE);
    s_chkCpu = *c;
    s_chkLen = 0;
    s_chkWp = x->sys->pi.fifoWp;
    s_chkGc = x->sys->gpu.gatherCount;
    x->glen = &s_chkLen;
    x->gbuf = s_chkGp;
    x->glim = CHK_GP;
    x->check = 1;
}

static void report(const char *what, u32 pc, u32 idx, u64 c, u64 i)
{
    if (s_chkReports >= 400) return;
    s_chkReports++;
    CX_WARN("[recomp] check %08X: %s %u: C %08X%08X, interpreter %08X%08X", pc, what, idx, (u32)(c >> 32), (u32)c,
            (u32)(i >> 32), (u32)i);
}

static void check_end(CxRcCtx *x, u32 gprMask, u32 fprMask)
{
    CxGekko *c = x->c;
    u32 lr = s_chkCpu.lr & ~3u, r1 = s_chkCpu.gpr[1], k, n = 0, bad = 0;
    u32 stackLo = (r1 - 0x10000u) & 0x01FFFFFFu, stackHi = (r1 + 8u) & 0x01FFFFFFu;
    u64 cyc0 = s_chkCpu.cycles;
    if (x->io)
    {
        s_unchecked++;
        c->cycles += x->cyc;
        return;
    }
    s_chkCpuC = *c;
    memcpy(s_chkRamC, x->ram, CX_RAM_SIZE);
    memcpy(x->ram, s_chkRam, CX_RAM_SIZE);
    *c = s_chkCpu;
    while (n < 50000000u)
    {
        cx_gekko_step(c);
        n++;
        if (c->pc == lr && c->gpr[1] == r1) break;
        if (c->exceptions) break;
    }
    s_checks++;
    {
        const CxSystem *sy = x->sys;
        u32 base = sy->pi.fifoBase & 0x01FFFFE0u, end = sy->pi.fifoEnd & 0x01FFFFE0u;
        u32 wp0 = s_chkWp & 0x01FFFFE0u, wp1 = sy->pi.fifoWp & 0x01FFFFE0u, m = 0, skip = s_chkGc;
        static u8 seq[CHK_GP + 256];
        while (wp0 != wp1 && m < CHK_GP)
        {
            seq[m++] = x->ram[wp0++];
            if (wp0 >= end + 32 || wp0 >= CX_RAM_SIZE) wp0 = base;
        }
        memcpy(seq + m, sy->gpu.gatherPipe, sy->gpu.gatherCount);
        m += sy->gpu.gatherCount;
        if (m - skip != s_chkLen || memcmp(seq + skip, s_chkGp, s_chkLen))
        {
            report("gather pipe bytes", x->pc, s_chkLen, m - skip, s_chkLen);
            bad++;
        }
    }
    if (c->pc != lr || c->gpr[1] != r1)
    {
        report("interpreter did not return, pc", x->pc, n, c->pc, lr);
        s_bad++;
        return;
    }
    for (k = 0; k < 32; k++)
    {
        int keep = k == 1 || k == 2 || k >= 13 || ((gprMask >> k) & 1);
        if (keep && s_chkCpuC.gpr[k] != c->gpr[k]) { report("gpr", x->pc, k, s_chkCpuC.gpr[k], c->gpr[k]); bad++; }
    }
    for (k = 0; k < 32; k++)
    {
        int keep = k >= 14 || ((fprMask >> k) & 1);
        if (keep && s_chkCpuC.ps0[k] != c->ps0[k]) { report("ps0", x->pc, k, s_chkCpuC.ps0[k], c->ps0[k]); bad++; }
        if (keep && s_chkCpuC.ps1[k] != c->ps1[k]) { report("ps1", x->pc, k, s_chkCpuC.ps1[k], c->ps1[k]); bad++; }
    }
    if ((s_chkCpuC.cr & 0x00FFF000u) != (c->cr & 0x00FFF000u)) { report("cr2-4", x->pc, 0, s_chkCpuC.cr, c->cr); bad++; }
    if (cyc0 + x->cyc != c->cycles) { report("cycles", x->pc, 0, x->cyc, c->cycles - cyc0); bad++; }
    for (k = 0; k < CX_RAM_SIZE; k += 4)
    {
        if (!(k & 0xFFFF) && !memcmp(s_chkRamC + k, x->ram + k, 0x10000))
        {
            k += 0x10000 - 4;
            continue;
        }
        if (*(const u32 *)(s_chkRamC + k) == *(const u32 *)(x->ram + k)) continue;
        if (stackLo < stackHi && k >= stackLo && k < stackHi) continue;
        if (k >= (x->sys->pi.fifoBase & 0x01FFFFFFu) && k < (x->sys->pi.fifoEnd & 0x01FFFFFFu) + 32) continue;
        report("ram", x->pc, 0x80000000u + k, cx_load_be32(s_chkRamC + k), cx_load_be32(x->ram + k));
        bad++;
    }
#if !defined(_XBOX)
    if (getenv("CX_RECOMP_KEEPC"))
    {
        u32 fb = x->sys->pi.fifoBase & 0x01FFFFE0u, fe = (x->sys->pi.fifoEnd & 0x01FFFFE0u) + 32;
        *c = s_chkCpuC;
        c->pc = c->npc = lr;
        c->cycles += x->cyc;
        if (fb < fe && fe <= CX_RAM_SIZE) memcpy(s_chkRamC + fb, x->ram + fb, fe - fb);
        memcpy(x->ram, s_chkRamC, CX_RAM_SIZE);
    }
#endif
    if (bad) s_bad++;
}

#if defined(_XBOX)
#include <ppcintrinsics.h>
static u64 rc_ticks(void) { return __mftb(); }
#else
static u64 rc_ticks(void) { return 0; }
#endif
static u32 s_tPc[64];
static u64 s_tTicks[64], s_tRuns[64], s_tInsns[64];
static void time_add(u32 pc, u64 dt, u32 insns)
{
    u32 k;
    for (k = 0; k < 63 && s_tPc[k] && s_tPc[k] != pc; k++) {}
    s_tPc[k] = pc;
    s_tTicks[k] += dt;
    s_tRuns[k]++;
    s_tInsns[k] += insns;
}

void cx_rc_time_report(void)
{
    u32 k;
    for (k = 0; k < 64 && s_tPc[k]; k++)
        CX_INFO("[recomp] time %08X: %llu runs, %llu ticks, %.1f cycles/run, %.1f guest insns/run", s_tPc[k],
                (unsigned long long)s_tRuns[k], (unsigned long long)s_tTicks[k],
                s_tRuns[k] ? 64.0 * (double)s_tTicks[k] / (double)s_tRuns[k] : 0.0,
                s_tRuns[k] ? (double)s_tInsns[k] / (double)s_tRuns[k] : 0.0);
}

static CxSystem *s_isys;
static u8 s_igp[256 + 16];
static u32 s_igpLen;

static void drain(CxRcCtx *x)
{
    if (x->j) cx_jit_gather_drain(x->j);
    else if (s_igpLen)
    {
        cx_gpu_gather_bytes(x->sys, s_igp, s_igpLen);
        s_igpLen = 0;
    }
}

int cx_rc_begin(CxRcCtx *x, CxJit *j, u32 pc, u32 index, int needGqr0)
{
    CxSystem *sys = j ? j->sys : s_isys;
    CxGekko *c = &sys->cpu;
    if (j) j->curIndex = index;
    if (c->xer & 0x80000000u) return 0;
    if (needGqr0 && c->spr[CX_SPR_GQR0]) return 0;
    if (!(c->msr & CX_MSR_FP) || g_cxFprf) return 0;
    c->pc = c->npc = pc;
    x->c = c;
    x->j = j;
    x->sys = sys;
    x->ram = sys->bus.ram;
    x->cyc = 0;
    if (j)
    {
        x->glen = &j->gatherLen;
        x->gbuf = j->gatherPtr;
        x->glim = j->gatherLimit;
    }
    else
    {
        x->glen = &s_igpLen;
        x->gbuf = s_igp;
        x->glim = 32;
    }
    x->pc = pc;
    x->lr0 = c->lr;
    x->io = 0;
    x->check = 0;
    s_runs++;
    x->trace = 0;
    x->t0 = g_cxRcTime ? rc_ticks() : 0;
    if (g_cxRcTrace)
    {
        static u32 tpc[128], tn[128];
        u32 k;
        for (k = 0; k < 127 && tpc[k] && tpc[k] != pc; k++) {}
        tpc[k] = pc;
        if (tn[k] < 2)
        {
            tn[k]++;
            x->trace = 1;
            CX_WARN("[recomp] enter %08X lr %08X r3 %08X r4 %08X r5 %08X fpscr %08X msr %08X", pc, c->lr, c->gpr[3], c->gpr[4],
                    c->gpr[5], c->fpscr, c->msr);
        }
    }
    if (g_cxRcCheck && ++s_chkN >= (u32)g_cxRcCheck)
    {
        s_chkN = 0;
        check_start(x);
    }
    return 1;
}

int cx_rc_end(CxRcCtx *x, u32 gprMask, u32 fprMask)
{
    CxGekko *c = x->c;
    if (x->check)
        check_end(x, gprMask, fprMask);
    else
        c->cycles += x->cyc;
    if (!x->j) drain(x);
    if (x->trace) CX_WARN("[recomp] leave %08X, %u insns", x->pc, x->cyc);
    if (g_cxRcTime) time_add(x->pc, rc_ticks() - x->t0, x->cyc);
    c->lr = x->lr0;
    c->pc = c->npc = x->lr0 & ~3u;
    return 1;
}

int cx_rc_interp_call(CxGekko *c)
{
    static CxSystem *sys;
    static const CxRcGame *game;
    static u8 tried[4096], bits[8192];
    const CxRcRoot *rt = NULL;
    u32 k, h = (c->pc >> 2) & 0xFFFF;
    if (!g_cxRecomp) return 0;
    if (!sys)
    {
        sys = (CxSystem *)((u8 *)c - offsetof(CxSystem, cpu));
        game = find_game(sys->gameId);
        if (game)
            for (k = 0; k < game->nRoots; k++)
                if (root_allowed(game->roots[k].pc)) bits[((game->roots[k].pc >> 2) & 0xFFFF) >> 3] |= (u8)(1 << (((game->roots[k].pc >> 2) & 0xFFFF) & 7));
    }
    if (!game || !(bits[h >> 3] & (1 << (h & 7))) || &sys->cpu != c) return 0;
    for (k = 0; k < game->nRoots; k++)
        if (game->roots[k].pc == c->pc) { rt = &game->roots[k]; break; }
    if (!rt) return 0;
    if (!tried[k & 4095])
    {
        u32 r;
        tried[k & 4095] = 1;
        for (r = 0; r < rt->nRanges; r++)
        {
            const CxRcRange *rg = &rt->ranges[r];
            u32 o = rg->pc & 0x01FFFFFFu;
            if (o + 4 * rg->words > CX_RAM_SIZE || cx_crc32(0, sys->bus.ram + o, 4 * rg->words) != rg->crc)
            {
                CX_WARN("[recomp] %08X: code differs from the translated one", rt->pc);
                tried[k & 4095] = 2;
            }
        }
    }
    if (tried[k & 4095] != 1) return 0;
    s_isys = sys;
#if !defined(_XBOX)
    if (getenv("CX_RECOMP_TRACE"))
    {
        static int n;
        if (n < 60 && c->lr == strtoul(getenv("CX_RECOMP_TRACE"), NULL, 16))
        {
            n++;
            CX_INFO("[recomp] trace %08X lr %08X r3 %08X r4 %08X cycles %llu srr0 %08X", c->pc, c->lr, c->gpr[3], c->gpr[4],
                    (unsigned long long)c->cycles, c->spr[26]);
        }
    }
#endif
    return rt->fn(NULL, c->pc, 0);
}

static int ram_phys(CxRcCtx *x, u32 ea, u32 size, int write, u32 *phys)
{
    if (cx_gekko_translate(x->c, ea, 1, write, phys))
    {
        CX_WARN("[recomp] %08X: no translation for %08X (called from %08X, r3 %08X)", x->pc, ea, x->lr0, x->c->gpr[3]);
        return 0;
    }
    (void)size;
    return 1;
}

static u32 s_spPc[64], s_spAddr[64];
static u64 s_spN[64];
static void slow_hist(u32 pc, u32 ea)
{
    u32 k;
    for (k = 0; k < 63 && s_spN[k] && s_spPc[k] != pc; k++) {}
    s_spPc[k] = pc;
    s_spAddr[k] = ea;
    s_spN[k]++;
}

void cx_rc_slow_report(void)
{
    u32 k;
    CX_INFO("[recomp] misaligned FP accesses (host builds): %llu", (unsigned long long)g_cxRcMisaligned);
    for (k = 0; k < 64 && s_spN[k]; k++)
        CX_INFO("[recomp] slow path at %08X: %llu (last address %08X)", s_spPc[k], (unsigned long long)s_spN[k], s_spAddr[k]);
}

u32 cx_rc_load(CxRcCtx *x, u32 ea, u32 size, u32 pc)
{
    u32 phys;
    s_slow++;
    slow_hist(pc, ea);
    if (!ram_phys(x, ea, size, 0, &phys)) return 0;
    if (!cx_bus_is_ram(phys)) drain(x);
    return cx_bus_read(&x->sys->bus, phys, (int)size);
}

static void gp_append(CxRcCtx *x, u32 v, u32 size)
{
    u32 n = x->glen[0];
    if (size == 4) cx_store_be32(x->gbuf + n, v);
    else if (size == 2) cx_store_be16(x->gbuf + n, (u16)v);
    else x->gbuf[n] = (u8)v;
    x->glen[0] = n + size;
    if (n + size >= x->glim) cx_rc_gp_full(x);
}

void cx_rc_store(CxRcCtx *x, u32 ea, u32 v, u32 size, u32 pc)
{
    u32 phys;
    s_slow++;
    slow_hist(pc, ea);
    if (!ram_phys(x, ea, size, 1, &phys)) return;
    if (phys >= 0x0C008000u && phys < 0x0C009000u)
    {
        gp_append(x, v, size);
        return;
    }
    if (!cx_bus_is_ram(phys))
    {
        x->io = 1;
        drain(x);
        cx_bus_write(&x->sys->bus, phys, v, (int)size);
        return;
    }
    cx_bus_write(&x->sys->bus, phys, v, (int)size);
}

float cx_rc_loadf(CxRcCtx *x, u32 ea, u32 pc)
{
    u32 v = cx_rc_load(x, ea, 4, pc);
    float f;
    memcpy(&f, &v, 4);
    return f;
}

double cx_rc_loadd(CxRcCtx *x, u32 ea, u32 pc)
{
    u64 v = ((u64)cx_rc_load(x, ea, 4, pc) << 32) | cx_rc_load(x, ea + 4, 4, pc);
    double d;
    memcpy(&d, &v, 8);
    return d;
}

void cx_rc_storef(CxRcCtx *x, u32 ea, float f, u32 pc)
{
    u32 v;
    memcpy(&v, &f, 4);
    cx_rc_store(x, ea, v, 4, pc);
}

void cx_rc_stored(CxRcCtx *x, u32 ea, double d, u32 pc)
{
    u64 v;
    memcpy(&v, &d, 8);
    cx_rc_store(x, ea, (u32)(v >> 32), 4, pc);
    cx_rc_store(x, ea + 4, (u32)v, 4, pc);
}

static float lscale(u32 s) { return (float)ldexp(1.0, s < 32 ? -(int)s : 64 - (int)s); }
static float sscale(u32 s) { return (float)ldexp(1.0, s < 32 ? (int)s : (int)s - 64); }

static float dequant(u32 type, u32 raw, u32 scale)
{
    float v;
    switch (type)
    {
    case 4: v = (float)(u8)raw; break;
    case 5: v = (float)(u16)raw; break;
    case 6: v = (float)(s8)raw; break;
    case 7: v = (float)(s16)raw; break;
    default: return 0.0f;
    }
    return v * lscale(scale);
}

static u32 quant(u32 type, float f, u32 scale)
{
    float v = f * sscale(scale), lo, hi;
    switch (type)
    {
    case 4: lo = 0.0f; hi = 255.0f; break;
    case 5: lo = 0.0f; hi = 65535.0f; break;
    case 6: lo = -128.0f; hi = 127.0f; break;
    default: lo = -32768.0f; hi = 32767.0f; break;
    }
    if (v < lo) v = lo;
    if (v > hi) v = hi;
    if (v != v) return 0;
    if (type == 4 || type == 5) return (u32)v;
    return (u32)(s32)v;
}

void cx_rc_psq_l(CxRcCtx *x, u32 ea, u32 w, u32 q, u32 pc)
{
    u32 gqr = x->c->spr[CX_SPR_GQR0 + q], type = (gqr >> 16) & 7, scale = (gqr >> 24) & 0x3F;
    s_slow++;
    slow_hist(pc | 1, ea);
    if (type == 0)
    {
        x->f0 = cx_rc_loadf(x, ea, pc);
        x->f1 = w ? 1.0f : cx_rc_loadf(x, ea + 4, pc);
    }
    else if (type >= 4)
    {
        u32 size = (type == 4 || type == 6) ? 1 : 2;
        if (w)
        {
            x->f0 = dequant(type, cx_rc_load(x, ea, size, pc), scale);
            x->f1 = 1.0f;
        }
        else
        {
            u32 v = cx_rc_load(x, ea, size * 2, pc);
            x->f0 = dequant(type, size == 1 ? v >> 8 : v >> 16, scale);
            x->f1 = dequant(type, size == 1 ? v & 0xFF : v & 0xFFFF, scale);
        }
    }
    else
        x->f0 = x->f1 = 0.0f;
}

void cx_rc_psq_st(CxRcCtx *x, u32 ea, float a, float b, u32 w, u32 q, u32 pc)
{
    u32 gqr = x->c->spr[CX_SPR_GQR0 + q], type = gqr & 7, scale = (gqr >> 8) & 0x3F;
    s_slow++;
    slow_hist(pc | 2, ea);
    if (type == 0)
    {
        cx_rc_storef(x, ea, a, pc);
        if (!w) cx_rc_storef(x, ea + 4, b, pc);
    }
    else if (type >= 4)
    {
        u32 size = (type == 4 || type == 6) ? 1 : 2, m = size == 1 ? 0xFFu : 0xFFFFu;
        u32 va = quant(type, a, scale) & m;
        if (w) cx_rc_store(x, ea, va, size, pc);
        else cx_rc_store(x, ea, (va << (8 * size)) | (quant(type, b, scale) & m), size * 2, pc);
    }
}

void cx_rc_dcbz(CxRcCtx *x, u32 ea, u32 pc)
{
    u32 k;
    for (k = 0; k < 32; k += 4) cx_rc_store(x, (ea & ~31u) + k, 0, 4, pc);
}

void cx_rc_gp_full(CxRcCtx *x)
{
    if (x->check)
    {
        if (x->glen[0] + 64 >= CHK_GP) x->glen[0] = 0;
        return;
    }
    if (x->j) x->j->stats.gatherBursts++;
    drain(x);
}
