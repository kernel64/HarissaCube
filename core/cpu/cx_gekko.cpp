// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_gekko.h"
#include "../system/cx_core2.h"
#include "../system/cx_split.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../common/cx_fenv.h"
#include "../common/cx_log.h"
#include "../hw/cx_hw.h"
#include "../system/cx_hle_thp.h"
#include "../jit/cx_recomp.h"

void cx_interp_execute(CxGekko *c, u32 inst);

enum { BAT_ENTRIES = 1u << (32 - CX_BAT_SHIFT) };

int cx_gekko_init(CxGekko *c, CxBus *bus)
{
    memset(c, 0, sizeof(*c));
    c->bus = bus;
    c->ibat = (u32 *)malloc(BAT_ENTRIES * sizeof(u32));
    c->dbat = (u32 *)malloc(BAT_ENTRIES * sizeof(u32));
    if (!c->ibat || !c->dbat)
    {
        cx_gekko_free(c);
        return -1;
    }
    cx_gekko_reset(c);
    return 0;
}

void cx_gekko_free(CxGekko *c)
{
    free(c->ibat);
    free(c->dbat);
    c->ibat = c->dbat = NULL;
}

static void schedule_dec(CxGekko *c);

int g_cxIcKeepOff;
static u32 s_icLine[64], s_icWord[64][8], s_icAny, s_icTold;

void cx_gekko_reset(CxGekko *c)
{
    s_icAny = s_icTold = 0;
    memset(s_icLine, 0xFF, sizeof(s_icLine));
    CxBus *bus = c->bus;
    u32 *ibat = c->ibat, *dbat = c->dbat;
    CxEventFn onEvent = c->onEvent;
    void *ctx = c->eventCtx;
    memset(c, 0, sizeof(*c));
    c->bus = bus;
    c->ibat = ibat;
    c->dbat = dbat;
    c->onEvent = onEvent;
    c->eventCtx = ctx;
    c->spr[CX_SPR_PVR] = 0x00083214;
    c->pc = c->npc = 0xFFF00100;
    c->msr = CX_MSR_IP;
    c->decBase = 0xFFFFFFFF;
    cx_sched_init(&c->sched);
    cx_gekko_update_bats(c);
    cx_fenv_set_round(0);
}

u32 g_cxClockPct = 100;
u32 g_cxCpuHz = CX_GEKKO_HZ;

u64 cx_gekko_tb(const CxGekko *c)
{
    return c->tbBase + cx_cycles_to_tb(c->cycles - c->tbCycle);
}

void cx_gekko_set_tb(CxGekko *c, u64 tb)
{
    c->tbBase = tb;
    c->tbCycle = c->cycles;
}

u32 cx_gekko_dec(const CxGekko *c)
{
    return c->decBase - (u32)cx_cycles_to_tb(c->cycles - c->decCycle);
}

static void schedule_dec(CxGekko *c)
{
    if (c->decBase & 0x80000000u)
        cx_sched_cancel(&c->sched, CX_EV_DEC);
    else
        cx_sched_set(&c->sched, CX_EV_DEC, c->decCycle + cx_tb_to_cycles((u64)c->decBase + 1));
}

void cx_gekko_set_dec(CxGekko *c, u32 dec)
{
    u32 old = cx_gekko_dec(c);
    if (!(old & 0x80000000u) && (dec & 0x80000000u)) c->exceptions |= CX_EXC_DECREMENTER;
    c->decBase = dec;
    c->decCycle = c->cycles;
    schedule_dec(c);
}

static void dec_event(CxGekko *c)
{
    u64 due = c->decCycle + cx_tb_to_cycles((u64)c->decBase + 1);
    c->exceptions |= CX_EXC_DECREMENTER;
    c->decBase = 0xFFFFFFFFu;
    c->decCycle = due;
}

void cx_gekko_set_clock(CxGekko *c, u32 pct)
{
    u64 tb = cx_gekko_tb(c);
    u32 dec = cx_gekko_dec(c);
    g_cxClockPct = pct;
    c->tbBase = tb;
    c->tbCycle = c->cycles;
    c->decBase = dec;
    c->decCycle = c->cycles;
    schedule_dec(c);
}

void cx_gekko_set_external(CxGekko *c, int asserted)
{
    if (asserted) c->exceptions |= CX_EXC_EXTERNAL;
    else c->exceptions &= ~CX_EXC_EXTERNAL;
}

static void build_bat_pairs(CxGekko *c, u32 *table, u32 firstSpr)
{
    int i;
    for (i = 0; i < 4; i++)
    {
        u32 upper = c->spr[firstSpr + i * 2], lower = c->spr[firstSpr + i * 2 + 1];
        u32 bepi = upper >> CX_BAT_SHIFT, bl = (upper >> 2) & 0x7FF, brpn = lower >> CX_BAT_SHIFT, j;
        if (!(upper & 3)) continue;
        for (j = 0; j <= bl; j++)
        {
            u32 entry;
            if ((j & bl) != j) continue;
            entry = ((brpn | j) << CX_BAT_SHIFT) | CX_BAT_VALID;
            if (lower & 0x60) entry |= CX_BAT_WI;
            table[bepi | j] = entry;
        }
    }
}

static void build_bats(CxGekko *c, u32 *table, u32 firstSpr, u32 extraSpr)
{
    memset(table, 0, BAT_ENTRIES * sizeof(u32));
    build_bat_pairs(c, table, firstSpr);
    if (g_cxWii && (c->spr[CX_SPR_HID4] & CX_HID4_SBE)) build_bat_pairs(c, table, extraSpr);
}

void cx_gekko_update_bats(CxGekko *c)
{
    c->batGen++;
    build_bats(c, c->ibat, CX_SPR_IBAT0U, CX_SPR_IBAT4U);
    build_bats(c, c->dbat, CX_SPR_DBAT0U, CX_SPR_DBAT4U);
}

static int page_table(CxGekko *c, u32 ea, int write, u32 *phys, u32 *pte1)
{
    u32 sr = c->sr[ea >> 28], vsid, pageIndex, api, hash, sdr1, htabOrg, htabMask, pass;
    if (sr & 0x80000000u) return -1;
    vsid = sr & 0x00FFFFFF;
    pageIndex = (ea >> 12) & 0xFFFF;
    api = pageIndex >> 10;
    sdr1 = c->spr[CX_SPR_SDR1];
    htabOrg = sdr1 & 0xFFFF0000u;
    htabMask = sdr1 & 0x1FF;
    hash = (vsid & 0x7FFFF) ^ pageIndex;
    for (pass = 0; pass < 2; pass++)
    {
        u32 h = pass ? ~hash : hash;
        u32 pteg = (htabOrg & 0xFE000000u) | ((((htabOrg >> 16) & 0x1FF) | ((h >> 10) & htabMask)) << 16) |
                   ((h & 0x3FF) << 6);
        u32 want = 0x80000000u | (vsid << 7) | (pass << 6) | api, i;
        for (i = 0; i < 8; i++)
        {
            u32 addr = pteg + i * 8;
            if (cx_bus_read(c->bus, addr, 4) == want)
            {
                u32 w1 = cx_bus_read(c->bus, addr + 4, 4), nw1 = w1 | 0x100 | (write ? 0x80 : 0);
                if (nw1 != w1) cx_bus_write(c->bus, addr + 4, nw1, 4);
                *phys = (w1 & 0xFFFFF000u) | (ea & 0xFFF);
                *pte1 = w1;
                g_cxMmuUsed = 1;
                if (!g_cxFmAlias && g_cxFmAliasEnd && cx_fm_aliases(ea)) g_cxFmAlias = ea | 1;
                return 0;
            }
        }
    }
    return -1;
}

enum { VM_LIST = 16384 };
static u32 s_vmList[VM_LIST], s_vmCount;

int cx_gekko_translate(CxGekko *c, u32 ea, int data, int write, u32 *phys)
{
    u32 e;
    if (!(c->msr & (data ? CX_MSR_DR : CX_MSR_IR)))
    {
        *phys = ea;
        return 0;
    }
    e = (data ? c->dbat : c->ibat)[ea >> CX_BAT_SHIFT];
    if (e & CX_BAT_VALID)
    {
        *phys = (e & ~((1u << CX_BAT_SHIFT) - 1)) | (ea & ((1u << CX_BAT_SHIFT) - 1));
        return 0;
    }
    {
        u32 pte1;
        if (page_table(c, ea, write, phys, &pte1)) return -1;
        if (data && c == g_cxVmOwner && g_cxVmTab && cx_bus_is_ram(*phys) && (write || (pte1 & 0x80) || g_cxVmReadOnly))
        {
            u32 k = ea >> 12;
            if (!g_cxVmTab[k])
            {
                if (s_vmCount < VM_LIST) s_vmList[s_vmCount] = k;
                s_vmCount++;
            }
            if (write || (pte1 & 0x80)) g_cxVmTab[k] = (*phys & 0xFFFFF000u) | 1;
            else if (!(g_cxVmTab[k] & 1)) g_cxVmTab[k] = (*phys & 0xFFFFF000u) | g_cxVmReadOnly;
        }
        return 0;
    }
}

u32 *g_cxVmTab;
u32 g_cxVmReadOnly = 2;
CxGekko *g_cxVmOwner;

void (*g_cxVmFlushHook)(int all, u32 ea);
static int s_vmBats;

void cx_gekko_vm_fill_bats(int on)
{
    u32 x;
    s_vmBats = on;
    if (!g_cxVmTab) return;
    for (x = 0; x < CX_RAM_SIZE; x += 0x1000)
    {
        g_cxVmTab[(0x80000000u + x) >> 12] = on ? x | 1 : 0;
        g_cxVmTab[(0xC0000000u + x) >> 12] = on ? x | 1 : 0;
    }
}

void cx_gekko_vm_flush(CxGekko *c, int all, u32 ea)
{
    u32 k;
    if (c != g_cxVmOwner) return;
    if (g_cxVmFlushHook) g_cxVmFlushHook(all, ea);
    if (!g_cxVmTab || !s_vmCount) return;
    if (!all)
    {
        u32 cls = (ea >> 12) & 63, n = 0;
        if (s_vmCount > VM_LIST)
        {
            memset(g_cxVmTab, 0, CX_VM_ENTRIES * sizeof(u32));
            s_vmCount = 0;
            if (s_vmBats) cx_gekko_vm_fill_bats(1);
            return;
        }
        for (k = 0; k < s_vmCount; k++)
        {
            u32 x = s_vmList[k];
            if ((x & 63) == cls) g_cxVmTab[x] = 0;
            else s_vmList[n++] = x;
        }
        s_vmCount = n;
        return;
    }
    if (s_vmCount > VM_LIST)
    {
        memset(g_cxVmTab, 0, CX_VM_ENTRIES * sizeof(u32));
        if (s_vmBats) cx_gekko_vm_fill_bats(1);
    }
    else
        for (k = 0; k < s_vmCount; k++) g_cxVmTab[s_vmList[k]] = 0;
    s_vmCount = 0;
}

u32 g_cxMmuUsed;
u32 g_cxFmMb = 2, g_cxFmAliasEnd, g_cxFmAlias, g_cxFmFold;

void cx_gekko_dsi(CxGekko *c, u32 ea, int write)
{
    static u32 reported;
    g_cxMmuUsed = 1;
    if (!g_cxFmAlias && g_cxFmAliasEnd && cx_fm_aliases(ea)) g_cxFmAlias = ea | 1;
    if (reported++ < 8)
        CX_WARN("[gekko] DSI: %s %08X at pc %08X (msr %04X; r3 %08X r4 %08X r5 %08X r6 %08X lr %08X)", write ? "write" : "read", ea, c->pc,
                c->msr & 0xFFFF, c->gpr[3], c->gpr[4], c->gpr[5], c->gpr[6], c->lr);
    c->spr[CX_SPR_DSISR] = 0x40000000u | (write ? 0x02000000u : 0);
    c->spr[CX_SPR_DAR] = ea;
    c->exceptions |= CX_EXC_DSI;
}

void cx_gekko_alignment(CxGekko *c, u32 ea)
{
    c->spr[CX_SPR_DAR] = ea;
    c->exceptions |= CX_EXC_ALIGNMENT;
}

void cx_gekko_program_exception(CxGekko *c, u32 cause)
{
    c->spr[CX_SPR_SRR1] = cause;
    c->exceptions |= CX_EXC_PROGRAM;
}

struct CxMemProf *g_cxMemProf;

static int cache_access(u32 *tag, u64 *use, u32 sets, u32 ways, u32 line, u64 tick)
{
    u32 s = line % sets, k, lru = 0;
    u32 *t = tag + s * ways;
    u64 *u = use + s * ways;
    for (k = 0; k < ways; k++)
        if (t[k] == line + 1)
        {
            u[k] = tick;
            return 0;
        }
    for (k = 1; k < ways; k++)
        if (u[k] < u[lru]) lru = k;
    t[lru] = line + 1;
    u[lru] = tick;
    return 1;
}

static void memprof(CxGekko *c, u32 phys, int write)
{
    CxMemProf *p = g_cxMemProf;
    u32 line = phys >> 7, k;
    if (c->pc >= p->idleLo && c->pc < p->idleHi) return;
    p->tick++;
    if (cache_access(&p->l1Tag[0][0], &p->l1Use[0][0], 64, 4, line, p->tick))
    {
        int m2 = cache_access(&p->l2Tag[0][0], &p->l2Use[0][0], 512, 8, line, p->tick);
        if (write)
        {
            p->storeL1Miss++;
            p->storeL2Miss += (u64)m2;
        }
        else
        {
            p->l1Miss++;
            p->l2Miss += (u64)m2;
        }
    }
    else cache_access(&p->l2Tag[0][0], &p->l2Use[0][0], 512, 8, line, p->tick);
    if (write)
    {
        p->stores++;
        p->ringAddr[p->ringPos & 15] = phys;
        p->ringAt[p->ringPos & 15] = c->cycles;
        p->ringPc[p->ringPos & 15] = c->pc;
        p->ringPos++;
        return;
    }
    p->loads++;
    for (k = 0; k < 16; k++)
    {
        u64 d = c->cycles - p->ringAt[k];
        u32 a = p->ringAddr[k];
        int b = d <= 2 ? 0 : d <= 5 ? 1 : d <= 10 ? 2 : d <= 20 ? 3 : -1;
        if (b < 0 || !p->ringAt[k]) continue;
        if ((a >> 3) == (phys >> 3))
        {
            p->lhs[b]++;
            if (b <= 1)
            {
                u32 h = ((p->ringPc[k] >> 2) * 31u + (c->pc >> 2)) & 4095, n;
                for (n = 0; n < 4096; n++, h = (h + 1) & 4095)
                    if (!p->pairCount[h] || (p->pairStore[h] == p->ringPc[k] && p->pairLoad[h] == c->pc)) break;
                if (n < 4096)
                {
                    p->pairStore[h] = p->ringPc[k];
                    p->pairLoad[h] = c->pc;
                    p->pairCount[h]++;
                }
            }
            break;
        }
        if (((a ^ phys) & 0xFF8) == 0)
        {
            p->alias[b]++;
            break;
        }
    }
}

u32 cx_gekko_read(CxGekko *c, u32 ea, int size)
{
    u32 phys;
    if ((c->msr & CX_MSR_DR) && (ea & 0xFFF) + size > 0x1000)
    {
        u32 v = 0;
        int i;
        for (i = 0; i < size; i++)
        {
            v = (v << 8) | cx_gekko_read(c, ea + i, 1);
            if (c->exceptions & CX_EXC_DSI) return 0;
        }
        return v;
    }
    if (cx_gekko_translate(c, ea, 1, 0, &phys))
    {
        cx_gekko_dsi(c, ea, 0);
        return 0;
    }
    if (g_cxMemProf) memprof(c, phys, 0);
    if (g_cxStackProf) cx_stackprof_access(ea, phys, size, 0);
    if (g_cxJobTrace) cx_jobtrace_access(c, phys, size, 0);
    if (g_cxRedProf)
    {
        u32 v = cx_bus_read(c->bus, phys, size);
        cx_redprof_load(ea, v, !cx_bus_is_ram(phys));
        return v;
    }
    return cx_bus_read(c->bus, phys, size);
}

u64 cx_gekko_read64(CxGekko *c, u32 ea)
{
    u32 hi = cx_gekko_read(c, ea, 4), lo;
    if (c->exceptions & CX_EXC_DSI) return 0;
    lo = cx_gekko_read(c, ea + 4, 4);
    return ((u64)hi << 32) | lo;
}

void cx_gekko_write(CxGekko *c, u32 ea, u32 value, int size)
{
    u32 phys;
    if ((c->msr & CX_MSR_DR) && (ea & 0xFFF) + size > 0x1000)
    {
        int i;
        for (i = 0; i < size; i++)
        {
            cx_gekko_write(c, ea + i, value >> (8 * (size - 1 - i)), 1);
            if (c->exceptions & CX_EXC_DSI) return;
        }
        return;
    }
    if (cx_gekko_translate(c, ea, 1, 1, &phys))
    {
        cx_gekko_dsi(c, ea, 1);
        return;
    }
    if (g_cxMemProf) memprof(c, phys, 1);
    if (g_cxStackProf) cx_stackprof_access(ea, phys, size, 1);
    if (g_cxJobTrace) cx_jobtrace_access(c, phys, size, 1);
    if (g_cxRedProf) cx_redprof_store();
    cx_bus_write(c->bus, phys, value, size);
}

void cx_gekko_write64(CxGekko *c, u32 ea, u64 value)
{
    cx_gekko_write(c, ea, (u32)(value >> 32), 4);
    if (c->exceptions & CX_EXC_DSI) return;
    cx_gekko_write(c, ea + 4, (u32)value, 4);
}

u32 g_cxExcCount[32];
u32 g_cxExcPc[32];
u32 g_cxExcStorm;
u32 g_cxGameDead;

static void enter(CxGekko *c, u32 srr0, u32 vector)
{
    u32 oldMsr = c->msr;
    g_cxExcCount[(vector >> 8) & 31]++;
    g_cxExcPc[(vector >> 8) & 31] = srr0;
    if (vector == 0x700)
    {
        static u32 s_pc, s_n;
        static u64 s_from;
        if (srr0 != s_pc || c->cycles - s_from > cx_hz() || c->cycles < s_from)
        {
            s_pc = srr0;
            s_n = 0;
            s_from = c->cycles;
        }
        if (++s_n == 20000) g_cxExcStorm = srr0;
    }
    if (g_cxCore2On && cx_core2_exception(c, vector, srr0)) return;
    if (g_cxSplitOn && cx_split_exception(c, vector, srr0)) return;
    if (g_cxJobTrace) cx_jobtrace_exception(c, srr0);
    if (g_cxSpanProf) cx_spanprof_exception(c, srr0);
#if !defined(_XBOX)
    {
        static int s_left = -2;
        if (s_left == -2) s_left = getenv("CX_EXC_LOG") ? atoi(getenv("CX_EXC_LOG")) : 0;
        if (s_left > 0)
        {
            s_left--;
            CX_INFO("[gekko] exception %03X at %08X (msr %04X, lr %08X)", vector, srr0, c->msr & 0xFFFF, c->spr[CX_SPR_LR]);
        }
    }
#endif
    if (vector == 0x200 || vector == 0x400 || vector == 0x600 || vector == 0x700 || vector == 0x1300)
    {
        static u32 s_logged;
        if (s_logged < 16)
        {
            s_logged++;
            CX_WARN("[gekko] exception %03X at %08X (msr %04X, srr1 bits %08X, lr %08X)", vector, srr0, c->msr & 0xFFFF,
                    c->spr[CX_SPR_SRR1] & 0x783F0000u, c->lr);
        }
    }
    c->spr[CX_SPR_SRR0] = srr0;
    c->spr[CX_SPR_SRR1] = (c->spr[CX_SPR_SRR1] & ~0x87C0FFFFu) | (c->msr & 0x87C0FFFFu);
    c->msr = (c->msr & ~CX_MSR_LE) | ((c->msr & CX_MSR_ILE) ? CX_MSR_LE : 0);
    c->msr &= ~0x04EF36u;
    c->pc = c->npc = vector;
    if (g_cxCore2On && ((oldMsr ^ c->msr) & CX_MSR_EE)) cx_core2_ee(c, oldMsr);
}

void cx_gekko_check_exceptions(CxGekko *c)
{
    u32 e = c->exceptions;
    if (e & CX_EXC_ISI)
    {
        c->spr[CX_SPR_SRR1] = 1u << 30;
        enter(c, c->npc, 0x400);
        c->exceptions &= ~CX_EXC_ISI;
    }
    else if (e & CX_EXC_PROGRAM)
    {
        enter(c, c->pc, 0x700);
        c->exceptions &= ~CX_EXC_PROGRAM;
    }
    else if (e & CX_EXC_SYSCALL)
    {
        c->spr[CX_SPR_SRR1] = 0;
        enter(c, c->npc, 0xC00);
        c->exceptions &= ~CX_EXC_SYSCALL;
    }
    else if (e & CX_EXC_FPU_UNAVAILABLE)
    {
        c->spr[CX_SPR_SRR1] = 0;
        enter(c, c->pc, 0x800);
        c->exceptions &= ~CX_EXC_FPU_UNAVAILABLE;
    }
    else if (e & CX_EXC_DSI)
    {
        c->spr[CX_SPR_SRR1] = 0;
        enter(c, c->pc, 0x300);
        c->exceptions &= ~CX_EXC_DSI;
    }
    else if (e & CX_EXC_ALIGNMENT)
    {
        c->spr[CX_SPR_SRR1] = 0;
        enter(c, c->pc, 0x600);
        c->exceptions &= ~CX_EXC_ALIGNMENT;
    }
    else if ((e & (CX_EXC_EXTERNAL | CX_EXC_PERFMON | CX_EXC_DECREMENTER)) && (c->msr & CX_MSR_EE) && (!g_cxCore2On || cx_core2_irq_ok(c)))
    {
        u32 vector;
        if (e & CX_EXC_EXTERNAL)
        {
            vector = 0x500;
            c->exceptions &= ~CX_EXC_EXTERNAL;
        }
        else if (e & CX_EXC_PERFMON)
        {
            vector = 0xF00;
            c->exceptions &= ~CX_EXC_PERFMON;
        }
        else
        {
            vector = 0x900;
            c->exceptions &= ~CX_EXC_DECREMENTER;
        }
        c->spr[CX_SPR_SRR1] = 0;
        enter(c, c->npc, vector);
    }
}

void cx_gekko_fpscr_changed(CxGekko *c)
{
    static int s_hostNi = -1;
    u32 rn = c->fpscr & 3;
    if (rn != c->lastFpRound)
    {
        cx_fenv_set_round((int)rn);
        c->lastFpRound = rn;
    }
    if (g_cxHostNi)
    {
        int ni = (int)((c->fpscr >> 2) & 1);
        if (ni != s_hostNi)
        {
            cx_fenv_set_ni(ni);
            s_hostNi = ni;
        }
    }
}

void cx_gekko_ic_keep(CxGekko *c, u32 pc)
{
    u32 phys, k, any = 0, w[8], line = pc & ~31u, slot = (line >> 5) & 63;
    if (g_cxIcKeepOff > 0 || cx_gekko_translate(c, line, 0, 0, &phys) || !cx_bus_ram_range(phys, 32)) return;
    for (k = 0; k < 8; k++) any |= w[k] = cx_bus_read(c->bus, phys + 4 * k, 4);
    if (!any) return;
    if (!s_icAny) memset(s_icLine, 0xFF, sizeof(s_icLine));
    s_icLine[slot] = line;
    for (k = 0; k < 8; k++) s_icWord[slot][k] = w[k];
    s_icAny = 1;
}

u32 cx_gekko_step(CxGekko *c)
{
    u32 phys, inst;
    if (cx_gekko_translate(c, c->pc, 0, 0, &phys))
    {
        c->npc = c->pc;
        c->exceptions |= CX_EXC_ISI;
        cx_gekko_check_exceptions(c);
        c->cycles++;
        return 1;
    }
    inst = cx_bus_read(c->bus, phys, 4);
    if (inst == 0 && s_icAny && g_cxIcKeepOff <= 0 && s_icLine[(c->pc >> 5) & 63] == (c->pc & ~31u))
    {
        inst = s_icWord[(c->pc >> 5) & 63][(c->pc >> 2) & 7];
        if (inst && !s_icTold && !g_cxIcKeepOff)
        {
            s_icTold = 1;
            CX_INFO("[gekko] code at %08X zeroed itself with dcbz: it runs on from the instruction cache", c->pc);
        }
    }
    if (g_cxMemProf)
    {
        g_cxMemProf->insns++;
        if ((g_cxMemProf->prevOp >> 26) == 16 && !(g_cxMemProf->prevOp & 1) &&
            !(c->pc >= g_cxMemProf->idleLo && c->pc < g_cxMemProf->idleHi))
        {
            u32 o = g_cxMemProf->prevOp;
            int back = (o & 0x8000) != 0, taken = c->pc != g_cxMemProf->prevPc + 4;
            if (back) g_cxMemProf->bcBack[taken]++;
            else g_cxMemProf->bcFwd[taken]++;
        }
        g_cxMemProf->prevPc = c->pc;
        g_cxMemProf->prevOp = inst;
        if (c->pc >= g_cxMemProf->idleLo && c->pc < g_cxMemProf->idleHi) g_cxMemProf->idleInsns++;
    }
    c->npc = c->pc + 4;
    if (g_cxRedProf) cx_redprof_before(c, inst);
    if (g_cxStackProf) cx_stackprof_before(c, inst);
    if (g_cxCallProf) cx_callprof_before(c, inst);
    if (g_cxJobTrace) cx_jobtrace_before(c, inst);
    if (g_cxSpanProf) cx_spanprof_before(c, inst);
    cx_interp_execute(c, inst);
    if (c->exceptions) cx_gekko_check_exceptions(c);
    c->pc = c->npc;
    c->cycles++;
    if (g_cxRedProf) cx_redprof_after(c);
    if (g_cxStackProf) cx_stackprof_after(c);
    if (g_cxCallProf) cx_callprof_after(c);
    if (g_cxJobTrace) cx_jobtrace_after(c);
    if (g_cxSpanProf) cx_spanprof_after(c);
    return 1;
}

extern const u8 *g_cxMemWatch;
static void memwatch_check(CxGekko *c, u32 pc, const char *what);

void cx_gekko_events(CxGekko *c)
{
    int ev;
    if (g_cxCore2On) cx_core2_service(c);
    if (g_cxMemWatch) memwatch_check(c, c->pc, "CPU before pc");
    for (;;)
    {
        u64 when = c->sched.next, now = c->cycles;
        if ((ev = cx_sched_pop_due(&c->sched, now)) < 0) break;
        if (when < now) c->cycles = when;
        if (ev == CX_EV_DEC) dec_event(c);
        else if (c->onEvent) c->onEvent(c->eventCtx, c, ev);
        if (g_cxMemWatch) memwatch_check(c, (u32)ev, "event");
        if (when < now) c->cycles = now + (c->cycles - when);
        if (c->exceptions) cx_gekko_check_exceptions(c);
    }
}

const u8 *g_cxMemWatch;
u32 g_cxMemWatchAddr;
static u32 s_mwVal, s_mwLogged, s_mwInit;

static void memwatch_check(CxGekko *c, u32 pc, const char *what)
{
    u32 v = cx_load_be32(g_cxMemWatch);
    if (!s_mwInit) { s_mwInit = 1; s_mwVal = v; return; }
    if (v == s_mwVal) return;
    if (s_mwLogged++ < 4000)
    {
        const u8 *ram = g_cxMemWatch - (g_cxMemWatchAddr & 0x1FFFFFFCu);
        u32 sp = c->gpr[1], k, n = 0;
        char st[120];
        st[0] = 0;
        for (k = 0; k < 8; k++)
        {
            u32 back, o = sp & 0x1FFFFFFCu;
            if ((sp >> 28) < 8 || !cx_bus_ram_range(o, 8)) break;
            back = cx_load_be32(ram + o);
            if ((back >> 28) < 8 || !cx_bus_ram_range(back & 0x1FFFFFFCu, 8)) break;
            n += (u32)sprintf(st + n, " %08X", cx_load_be32(ram + (back & 0x1FFFFFFCu) + 4));
            sp = back;
            if (n > sizeof(st) - 12) break;
        }
        CX_INFO("[memwatch] %08X: %08X -> %08X by %s %08X (cycle %llu, lr %08X, stack%s)", g_cxMemWatchAddr, s_mwVal, v, what, pc,
                (unsigned long long)c->cycles, c->lr, st);
    }
    s_mwVal = v;
}

void cx_gekko_run(CxGekko *c, u64 cycles)
{
    u64 end = c->cycles + cycles;
    cx_fenv_set_round((int)(c->fpscr & 3));
    c->lastFpRound = c->fpscr & 3;
    c->stop = 0;
    while (c->cycles < end && !c->stop)
    {
        cx_gekko_events(c);
        if (g_cxMemWatch) memwatch_check(c, c->pc, "events before");
        while (c->cycles < end && c->cycles < c->sched.next && !c->stop)
        {
            if ((c->pc == g_cxThpPc || c->pc == g_cxThpOldPc || c->pc == g_cxThpCheckRet) && c->pc && g_cxThpSys &&
                &g_cxThpSys->cpu == c)
            {
                if (c->pc == g_cxThpCheckRet) cx_thp_check_return(g_cxThpSys);
                else if (c->pc == g_cxThpPc ? cx_thp_call(g_cxThpSys) : cx_thp_old_call(g_cxThpSys)) continue;
            }
            if (g_cxRecomp && cx_rc_interp_call(c)) continue;
            if (g_cxCore2On && cx_core2_pc(c)) continue;
            if (g_cxSplitOn && cx_split_pc(c)) continue;
            if (g_cxMemWatch)
            {
                u32 at = c->pc;
                memwatch_check(c, at, "events/HLE before");
                cx_gekko_step(c);
                memwatch_check(c, at, "insn");
                continue;
            }
            cx_gekko_step(c);
        }
    }
    cx_fenv_set_round(0);
    c->lastFpRound = 0;
}
