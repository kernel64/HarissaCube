// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_gekko.h"
#include "../common/cx_log.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <map>
#include <set>
#include <vector>
#include <algorithm>

int g_cxRedProf;
int g_cxRedActive;

namespace
{
enum { MAX_DEPTH = 256, RING = 1u << 24 };

struct Frame
{
    u32 func, ret, r1;
    u64 insns0;
    u64 log0;
    u64 writes0;
    u64 args;
    u64 redChild;
    int hw;
};

struct FuncStat
{
    u64 calls, insns, repCalls, repInsns, loads, writes, hwCalls;
};

Frame s_st[MAX_DEPTH];
int s_depth;
u64 s_insns, s_logPos, s_writes;
u32 *s_logAddr, *s_logVal;
std::map<u32, FuncStat> s_stat;
std::map<u32, std::set<u64> > s_seen;
u64 s_totalInsns, s_repInsns;
u32 s_pcBefore, s_wordBefore;
int s_lkBranch;

u64 mix(u64 h, u64 v) { return (h ^ v) * 1099511628211ull; }

void push(CxGekko *c)
{
    Frame *f;
    u32 k;
    if (s_depth == MAX_DEPTH)
    {
        int k;
        for (k = 0; k < MAX_DEPTH / 2; k++) s_repInsns += s_st[k].redChild;
        memmove(s_st, s_st + MAX_DEPTH / 2, (MAX_DEPTH / 2) * sizeof(Frame));
        s_depth = MAX_DEPTH / 2;
    }
    f = &s_st[s_depth++];
    f->func = c->pc;
    f->ret = c->lr;
    f->r1 = c->gpr[1];
    f->insns0 = s_insns;
    f->log0 = s_logPos;
    f->writes0 = s_writes;
    f->redChild = 0;
    f->hw = 0;
    f->args = 1469598103934665603ull;
    for (k = 3; k <= 10; k++) f->args = mix(f->args, c->gpr[k]);
    for (k = 1; k <= 8; k++) f->args = mix(mix(f->args, c->ps0[k]), c->ps1[k]);
}

void pop(void)
{
    Frame *f = &s_st[--s_depth];
    u64 insns = s_insns - f->insns0, h = f->args, n = s_logPos - f->log0, k, ext = 0, credit;
    int rep = 0;
    FuncStat &st = s_stat[f->func];
    if (n <= RING && !f->hw)
    {
        for (k = f->log0; k < s_logPos; k++)
        {
            u32 a = s_logAddr[k & (RING - 1)];
            if (a < f->r1 && a >= f->r1 - 0x10000) continue;
            h = mix(mix(h, a), s_logVal[k & (RING - 1)]);
            ext++;
        }
        std::set<u64> &seen = s_seen[f->func];
        if (seen.count(h)) rep = 1;
        else if (seen.size() < 4096) seen.insert(h);
    }
    if (!g_cxRedActive) return;
    st.calls++;
    st.insns += insns;
    st.loads += ext;
    st.writes += s_writes - f->writes0;
    if (f->hw) st.hwCalls++;
    if (rep)
    {
        st.repCalls++;
        st.repInsns += insns;
    }
    credit = rep ? insns : f->redChild;
    if (s_depth) s_st[s_depth - 1].redChild += credit;
    else s_repInsns += credit;
}
}

void cx_redprof_before(CxGekko *c, u32 word)
{
    u32 op = word >> 26, xo = (word >> 1) & 1023;
    s_pcBefore = c->pc;
    s_wordBefore = word;
    s_lkBranch = (word & 1) && (op == 18 || op == 16 || (op == 19 && (xo == 16 || xo == 528)));
    s_insns++;
    if (g_cxRedActive) s_totalInsns++;
    if (!s_logAddr)
    {
        s_logAddr = (u32 *)malloc(RING * sizeof(u32));
        s_logVal = (u32 *)malloc(RING * sizeof(u32));
    }
}

void cx_redprof_after(CxGekko *c)
{
    u32 op = s_wordBefore >> 26, xo = (s_wordBefore >> 1) & 1023;
    if (s_lkBranch && c->pc != s_pcBefore + 4 && c->lr == s_pcBefore + 4)
    {
        push(c);
        return;
    }
    if (op == 19 && xo == 16 && !(s_wordBefore & 1))
    {
        int d;
        for (d = s_depth - 1; d >= 0 && d >= s_depth - 64; d--)
            if (c->pc == s_st[d].ret && c->gpr[1] == s_st[d].r1) break;
        if (d >= 0 && d >= s_depth - 64)
        {
            if (d == s_depth - 1) pop();
            else
            {
                Frame keep = s_st[d];
                int k;
                for (k = d + 1; k < s_depth; k++) keep.redChild += s_st[k].redChild;
                s_depth = d;
                s_st[s_depth++] = keep;
                pop();
            }
        }
    }
}

void cx_redprof_load(u32 ea, u32 value, int hw)
{
    if (!s_depth || !s_logAddr) return;
    if (hw)
    {
        int k;
        for (k = 0; k < s_depth; k++) s_st[k].hw = 1;
    }
    s_logAddr[s_logPos & (RING - 1)] = ea;
    s_logVal[s_logPos & (RING - 1)] = value;
    s_logPos++;
}

void cx_redprof_store(void) { s_writes++; }

static bool by_insns(const std::pair<u32, FuncStat> &a, const std::pair<u32, FuncStat> &b) { return a.second.insns > b.second.insns; }
static bool by_rep(const std::pair<u32, FuncStat> &a, const std::pair<u32, FuncStat> &b) { return a.second.repInsns > b.second.repInsns; }

void cx_redprof_report(void)
{
    std::vector<std::pair<u32, FuncStat> > v(s_stat.begin(), s_stat.end());
    size_t k;
    int d;
    for (d = 0; d < s_depth; d++) s_repInsns += s_st[d].redChild;
    s_depth = 0;
    printf("redprof: %llu guest instructions measured, %llu in outermost repeatable calls (%.1f%%)\n",
           (unsigned long long)s_totalInsns, (unsigned long long)s_repInsns,
           s_totalInsns ? 100.0 * (double)s_repInsns / (double)s_totalInsns : 0.0);
    std::sort(v.begin(), v.end(), by_rep);
    printf("redprof: top repeatable functions (inclusive instructions; external loads and stores per call: the check and replay cost)\n");
    for (k = 0; k < v.size() && k < 30; k++)
    {
        const FuncStat &s = v[k].second;
        if (!s.repInsns) break;
        printf("  %08X calls %8llu repeated %8llu  insns %5.2f%% repeated %5.2f%%  %7.0f insns/call  %6.1f loads/call  %6.1f stores/call  hw %llu\n",
               v[k].first, (unsigned long long)s.calls, (unsigned long long)s.repCalls, 100.0 * (double)s.insns / (double)s_totalInsns,
               100.0 * (double)s.repInsns / (double)s_totalInsns, (double)s.insns / (double)s.calls, (double)s.loads / (double)s.calls,
               (double)s.writes / (double)s.calls, (unsigned long long)s.hwCalls);
    }
    std::sort(v.begin(), v.end(), by_insns);
    printf("redprof: top functions by inclusive instructions\n");
    for (k = 0; k < v.size() && k < 25; k++)
    {
        const FuncStat &s = v[k].second;
        printf("  %08X calls %8llu repeated %8llu  insns %5.2f%% repeated %5.2f%%  %7.0f insns/call\n", v[k].first,
               (unsigned long long)s.calls, (unsigned long long)s.repCalls, 100.0 * (double)s.insns / (double)s_totalInsns,
               100.0 * (double)s.repInsns / (double)s_totalInsns, (double)s.insns / (double)s.calls);
    }
}
