// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_gekko.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <map>

int g_cxCallProf;
int g_cxCallActive;
u32 g_cxCallSkipLo, g_cxCallSkipHi;
const char *g_cxCallFile;

namespace
{
enum { MAX_DEPTH = 512 };

struct Frame
{
    u32 func, ret, r1;
};

struct Site
{
    u32 target;
    u64 count;
    int indirect;
};

struct Func
{
    u32 size;
    u64 insns, calls, entries;
};

Frame s_st[MAX_DEPTH];
int s_depth;
u32 *s_pcFunc;
std::map<u32, Site> s_sites;
std::map<u32, Func> s_funcs;
u32 s_word, s_pc;
u64 s_insns;

u32 cur_func(void) { return s_depth ? s_st[s_depth - 1].func : 0; }
}

void cx_callprof_before(CxGekko *c, u32 w)
{
    s_word = w;
    s_pc = c->pc;
}

void cx_callprof_after(CxGekko *c)
{
    u32 w = s_word, op = w >> 26, xo = (w >> 1) & 1023, f;
    int lk = (int)(w & 1), branch = op == 18 || op == 16 || (op == 19 && (xo == 16 || xo == 528));
    if (!g_cxCallActive || (s_pc >= g_cxCallSkipLo && s_pc < g_cxCallSkipHi)) return;
    if (!s_pcFunc)
    {
        s_pcFunc = (u32 *)calloc((32u << 20) / 4, sizeof(u32));
        if (!s_pcFunc) { g_cxCallProf = g_cxCallActive = 0; return; }
    }
    s_insns++;
    f = cur_func();
    {
        Func &fn = s_funcs[f];
        u32 k = (s_pc & 0x01FFFFFFu) >> 2;
        fn.insns++;
        if (k < (32u << 20) / 4 && !s_pcFunc[k])
        {
            s_pcFunc[k] = f + 1;
            fn.size++;
        }
    }
    if (!branch) return;
    if (lk && c->pc != s_pc + 4)
    {
        Site &s = s_sites[s_pc];
        s.target = c->pc;
        s.count++;
        s.indirect = op == 19;
        s_funcs[f].calls++;
        s_funcs[c->pc].entries++;
        if (s_depth < MAX_DEPTH)
        {
            s_st[s_depth].func = c->pc;
            s_st[s_depth].ret = s_pc + 4;
            s_st[s_depth].r1 = c->gpr[1];
            s_depth++;
        }
        return;
    }
    if (op == 19 && xo == 16 && !lk)
    {
        int d;
        for (d = s_depth - 1; d >= 0 && d >= s_depth - 8; d--)
            if (s_st[d].ret == c->pc && s_st[d].r1 == c->gpr[1])
            {
                s_depth = d;
                break;
            }
    }
}

void cx_callprof_report(void)
{
    FILE *fp = g_cxCallFile ? fopen(g_cxCallFile, "w") : NULL;
    std::map<u32, Site>::const_iterator s;
    std::map<u32, Func>::const_iterator fn;
    u64 calls = 0;
    if (!fp) { printf("CALLPROF: cannot write %s\n", g_cxCallFile ? g_cxCallFile : "(none)"); return; }
    fprintf(fp, "insns %llu\n", (unsigned long long)s_insns);
    for (s = s_sites.begin(); s != s_sites.end(); ++s)
    {
        fprintf(fp, "site %08X %08X %llu %d\n", s->first, s->second.target, (unsigned long long)s->second.count, s->second.indirect);
        calls += s->second.count;
    }
    for (fn = s_funcs.begin(); fn != s_funcs.end(); ++fn)
        fprintf(fp, "func %08X %u %llu %llu %llu\n", fn->first, fn->second.size, (unsigned long long)fn->second.insns,
                (unsigned long long)fn->second.calls, (unsigned long long)fn->second.entries);
    fclose(fp);
    printf("CALLPROF: %llu guest instructions, %llu calls, %u sites, %u functions -> %s\n", (unsigned long long)s_insns,
           (unsigned long long)calls, (u32)s_sites.size(), (u32)s_funcs.size(), g_cxCallFile);
}
