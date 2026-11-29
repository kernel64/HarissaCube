// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_gekko.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int g_cxStackProf;
int g_cxStackActive;
u32 g_cxStackSkipLo, g_cxStackSkipHi;

namespace
{
enum { WORDS = (32u << 20) / 4, BINS = 6 };

struct Shadow
{
    u32 insn, taken, calls;
    u8 r1, read, valid, pad;
};

Shadow *s_sh;
u64 s_insns, s_taken, s_calls;
u32 s_ra;
u32 s_prevPc;
int s_isCall, s_isRet, s_skip;

u64 s_hits[2][3][BINS];
u64 s_loads[2], s_loadsStored[2], s_stores[2], s_dead[2], s_insnsCounted;

int bin(u32 d)
{
    return d < 8 ? 0 : d < 32 ? 1 : d < 128 ? 2 : d < 1024 ? 3 : d < 16384 ? 4 : 5;
}

u32 base_reg(u32 w)
{
    u32 op = w >> 26;
    if ((op >= 32 && op <= 55) || op == 56 || op == 57 || op == 60 || op == 61) return (w >> 16) & 31;
    if (op == 31 || op == 4) return (w >> 16) & 31;
    return 32;
}
}

void cx_stackprof_before(CxGekko *c, u32 w)
{
    u32 op = w >> 26;
    (void)c;
    s_skip = c->pc >= g_cxStackSkipLo && c->pc < g_cxStackSkipHi;
    s_ra = base_reg(w);
    s_isCall = (op == 18 || op == 16 || (op == 19 && (((w >> 1) & 1023) == 16 || ((w >> 1) & 1023) == 528))) && (w & 1);
    s_isRet = op == 19 && ((w >> 1) & 1023) == 16 && !(w & 1);
    s_prevPc = c->pc;
}

void cx_stackprof_after(CxGekko *c)
{
    if (!g_cxStackActive || s_skip) return;
    s_insns++;
    s_insnsCounted++;
    if (c->pc != s_prevPc + 4)
    {
        s_taken++;
        if (s_isCall || s_isRet) s_calls++;
    }
}

void cx_stackprof_access(u32 ea, u32 phys, int size, int store)
{
    u32 k, n, r1;
    if (!g_cxStackActive || s_skip || phys >= (24u << 20)) return;
    if (!s_sh)
    {
        s_sh = (Shadow *)calloc(WORDS, sizeof(Shadow));
        if (!s_sh) { g_cxStackProf = g_cxStackActive = 0; return; }
    }
    (void)ea;
    r1 = s_ra == 1;
    n = size >= 4 ? (u32)size / 4 : 1;
    if (store) s_stores[r1]++;
    else s_loads[r1]++;
    for (k = 0; k < n; k++)
    {
        Shadow *s = &s_sh[(phys >> 2) + k];
        if (store)
        {
            if (s->valid && !s->read) s_dead[s->r1]++;
            s->insn = (u32)s_insns;
            s->taken = (u32)s_taken;
            s->calls = (u32)s_calls;
            s->r1 = (u8)r1;
            s->read = 0;
            s->valid = 1;
        }
        else if (s->valid)
        {
            u32 d = (u32)s_insns - s->insn;
            int kind = (u32)s_calls != s->calls ? 2 : (u32)s_taken != s->taken ? 1 : 0;
            if (k == 0) s_loadsStored[r1]++;
            if (k == 0) s_hits[r1][kind][bin(d)]++;
            s->read = 1;
        }
    }
}

void cx_stackprof_report(void)
{
    static const char *const kinds[3] = { "same block", "branches", "calls/returns" };
    static const char *const bins[BINS] = { "<8", "8-31", "32-127", "128-1023", "1K-16K", ">=16K" };
    int r, k, b;
    printf("STACKPROF: %llu guest instructions measured\n", (unsigned long long)s_insnsCounted);
    for (r = 1; r >= 0; r--)
    {
        printf("  %s: %llu loads (%.3f per insn), %llu of a word stored in the window; %llu stores (%.3f per insn), %llu overwritten unread\n",
               r ? "base r1 (stack)" : "other bases", (unsigned long long)s_loads[r],
               (double)s_loads[r] / (double)(s_insnsCounted ? s_insnsCounted : 1), (unsigned long long)s_loadsStored[r],
               (unsigned long long)s_stores[r], (double)s_stores[r] / (double)(s_insnsCounted ? s_insnsCounted : 1),
               (unsigned long long)s_dead[r]);
        printf("    store->load distance (guest insns):");
        for (b = 0; b < BINS; b++) printf(" %10s", bins[b]);
        printf("\n");
        for (k = 0; k < 3; k++)
        {
            printf("    %-34s", kinds[k]);
            for (b = 0; b < BINS; b++) printf(" %10llu", (unsigned long long)s_hits[r][k][b]);
            printf("\n");
        }
    }
}
