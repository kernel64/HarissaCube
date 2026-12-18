// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_gekko.h"
#include "../common/cx_endian.h"
#include "../mem/cx_bus.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int g_cxJobTrace;

enum { JT_MAXPC = 8, JT_RAM = 0x01800000, JT_WORDS = JT_RAM / 4, JT_LINES = JT_RAM / 32, JT_HASH = 8192, JT_EXC = 16 };
enum { F_JR = 1, F_JW = 2, F_OR = 4, F_OW = 8 };

struct JtExc { u32 srr0, r1, thread; };
struct JtCall { u32 pc, from; u64 n; };

static u32 s_pcs[JT_MAXPC], s_npc;
static u64 s_jobs[JT_MAXPC];
static int s_in, s_cur;
static u32 s_ret, s_sp, s_thread, s_job;
static JtExc s_exc[JT_EXC];
static int s_excN, s_excLost;
static u8 *s_flags;
static u32 *s_jobPc, *s_othPc;
static JtCall s_calls[JT_HASH];
static JtCall s_io[JT_HASH];
static u64 s_insJob, s_insOther;
static u32 s_prevPc, s_prevInst;
static int s_excThisStep;
static const char *s_out;

enum { E_DR = 1, E_DW = 2, E_UR = 4, E_UW = 8, E_XR = 16, E_XW = 32 };
enum { C_S1 = 1, C_S2 = 2, C_S3 = 4, C_DR = 8, C_DW = 16, C_OW = 32, C_STACK = 64 };
enum { PH_PAGES = JT_RAM / 4096 };
static int s_phase, s_phState;
static u32 s_phStart, s_phEnd, s_phJoin, s_phThread, s_phSp, s_phCls;
static u8 *s_ep, *s_cum;
static u32 *s_dPc, *s_uPc;
static u64 s_phFrames, s_phIns[4];
static u64 s_phTot[12];
static JtCall s_phIo[JT_HASH];

static int phase_init(const char *spec);

static u32 cur_thread(CxGekko *c) { return cx_load_be32(c->bus->ram + 0xE4); }

void cx_jobtrace_init(const char *pcs, const char *out)
{
    const char *p = pcs;
    s_out = out;
    if (pcs && !strncmp(pcs, "phase:", 6))
    {
        g_cxJobTrace = phase_init(pcs + 6);
        return;
    }
    while (p && *p && s_npc < JT_MAXPC)
    {
        s_pcs[s_npc++] = (u32)strtoul(p, NULL, 16);
        p = strchr(p, ',');
        if (p) p++;
    }
    s_flags = (u8 *)calloc(JT_WORDS, 1);
    s_jobPc = (u32 *)calloc(JT_LINES, 4);
    s_othPc = (u32 *)calloc(JT_LINES, 4);
    s_out = out;
    g_cxJobTrace = s_flags && s_jobPc && s_othPc && s_npc;
}

void cx_jobtrace_clear(void)
{
    if (!g_cxJobTrace) return;
    if (s_phase)
    {
        memset(s_ep, 0, JT_WORDS);
        memset(s_cum, 0, JT_WORDS);
        memset(s_dPc, 0, JT_LINES * 4);
        memset(s_uPc, 0, JT_LINES * 4);
        memset(s_phIo, 0, sizeof(s_phIo));
        memset(s_phTot, 0, sizeof(s_phTot));
        memset(s_phIns, 0, sizeof(s_phIns));
        s_phFrames = 0;
        s_phState = 0;
        s_excN = 0;
        return;
    }
    memset(s_flags, 0, JT_WORDS);
    memset(s_jobPc, 0, JT_LINES * 4);
    memset(s_othPc, 0, JT_LINES * 4);
    memset(s_calls, 0, sizeof(s_calls));
    memset(s_io, 0, sizeof(s_io));
    memset(s_jobs, 0, sizeof(s_jobs));
    s_insJob = s_insOther = 0;
    s_in = 0;
    s_excN = 0;
}

static void count(JtCall *t, u32 pc, u32 from)
{
    u32 h = ((pc * 2654435761u) ^ from) & (JT_HASH - 1), k;
    for (k = 0; k < JT_HASH; k++, h = (h + 1) & (JT_HASH - 1))
    {
        if (t[h].n && (t[h].pc != pc || t[h].from != from)) continue;
        t[h].pc = pc;
        t[h].from = from;
        t[h].n++;
        return;
    }
}

static void phase_close(void)
{
    static u8 pg[PH_PAGES];
    u32 w, k;
    u32 lo = (s_phSp - 0x80000000u - 0x20000u) >> 2, hi = (s_phSp - 0x80000000u + 0x400u) >> 2;
    memset(pg, 0, sizeof(pg));
    for (w = 0; w < JT_WORDS; w++)
    {
        u8 e = s_ep[w], c = 0;
        if (!e) continue;
        if (e & E_DR) c |= C_DR;
        if (e & E_DW) c |= C_DW;
        if (e & (E_UW | E_XW)) c |= C_OW;
        if ((e & E_DR) && (e & (E_UW | E_XW))) c |= C_S1;
        if ((e & E_DW) && (e & (E_UR | E_XR))) c |= C_S2;
        else if ((e & E_DW) && (e & (E_UW | E_XW))) c |= C_S3;
        if (w >= lo && w < hi && (c & (C_S1 | C_S2 | C_S3)))
        {
            s_phTot[10]++;
            c = (u8)((c & ~(C_S1 | C_S2 | C_S3)) | C_STACK);
        }
        s_phTot[0] += (c & C_DR) != 0;
        s_phTot[1] += (c & C_DW) != 0;
        s_phTot[2] += (c & C_OW) != 0;
        s_phTot[3] += (c & C_S1) != 0;
        s_phTot[4] += (c & C_S2) != 0;
        s_phTot[5] += (c & C_S3) != 0;
        pg[w >> 10] |= c;
        s_cum[w] |= c;
    }
    for (k = 0; k < PH_PAGES; k++)
    {
        s_phTot[6] += (pg[k] & C_DR) != 0;
        s_phTot[7] += (pg[k] & C_S1) != 0;
        s_phTot[8] += (pg[k] & C_DW) != 0;
        s_phTot[9] += (pg[k] & C_OW) != 0;
        s_phTot[11] += (pg[k] & C_S2) != 0;
    }
    memset(s_ep, 0, JT_WORDS);
    s_phFrames++;
}

static void phase_before(CxGekko *c, u32 inst)
{
    u32 th = cur_thread(c);
    int own, k, handler = 0;
    for (k = s_excN - 1; k >= 0; k--)
        if (c->pc == s_exc[k].srr0 && c->gpr[1] == s_exc[k].r1 && th == s_exc[k].thread)
        {
            memmove(&s_exc[k], &s_exc[k + 1], (size_t)(s_excN - 1 - k) * sizeof(JtExc));
            s_excN--;
        }
    for (k = 0; k < s_excN; k++)
        if (s_exc[k].thread == th) handler = 1;
    own = !handler && (s_phState == 0 || th == s_phThread);
    if (own)
    {
        if (c->pc == s_phStart && s_phState == 0)
        {
            s_phState = 1;
            s_phThread = th;
            s_phSp = c->gpr[1];
        }
        else if (c->pc == s_phEnd && s_phState == 1) s_phState = 2;
        else if (c->pc == s_phJoin && s_phState == 2)
        {
            phase_close();
            s_phState = 0;
        }
    }
    s_phCls = s_phState == 0 ? 0 : own ? (u32)s_phState : 3;
    s_phIns[s_phCls]++;
    s_prevPc = c->pc;
    s_prevInst = inst;
}

static void phase_access(u32 phys, int size, int write)
{
    if (!s_phCls) return;
    if (phys < JT_RAM)
    {
        u32 w = phys >> 2, last = (phys + (u32)size - 1) >> 2, line = phys >> 5;
        for (; w <= last && w < JT_WORDS; w++)
        {
            u8 e = s_ep[w];
            if (s_phCls == 1)
            {
                if (write) e |= E_DW;
                else if (!(e & E_DW)) e |= E_DR;
                if (!s_dPc[line] || write) s_dPc[line] = s_prevPc;
            }
            else
            {
                u8 r = (u8)(s_phCls == 2 ? E_UR : E_XR), wr = (u8)(s_phCls == 2 ? E_UW : E_XW);
                if (write) e |= wr;
                else if (!(e & wr)) e |= r;
                if (write ? (e & (E_DR | E_DW)) : ((e & E_DW) && !(e & wr))) s_uPc[line] = s_prevPc;
            }
            s_ep[w] = e;
        }
    }
    else if (phys >= 0x0C000000u && phys < 0x0D000000u)
        count(s_phIo, s_prevPc, (phys & 0x00FFFFFFu) | (write ? 0x80000000u : 0) | (s_phCls << 28));
}

static void phase_report(FILE *f)
{
    u32 k, w;
    double n = (double)(s_phFrames ? s_phFrames : 1);
    fprintf(f, "phase %08X-%08X join %08X: %llu frames; insns outside %llu D %llu U %llu X %llu; exceptions lost %d\n", s_phStart, s_phEnd,
            s_phJoin, (unsigned long long)s_phFrames, (unsigned long long)s_phIns[0], (unsigned long long)s_phIns[1],
            (unsigned long long)s_phIns[2], (unsigned long long)s_phIns[3], s_excLost);
    fprintf(f, "per frame: words D reads %.0f, D writes %.0f, U/X write %.0f; S1 %.0f, S2 %.0f, S3 %.0f; stack words in conflict %.0f\n",
            s_phTot[0] / n, s_phTot[1] / n, s_phTot[2] / n, s_phTot[3] / n, s_phTot[4] / n, s_phTot[5] / n, s_phTot[10] / n);
    fprintf(f, "per frame: 4 KB pages D reads %.0f, with S1 %.0f, D writes %.0f, U/X write %.0f, with S2 %.0f\n", s_phTot[6] / n,
            s_phTot[7] / n, s_phTot[8] / n, s_phTot[9] / n, s_phTot[11] / n);
    for (k = 0; k < JT_HASH; k++)
        if (s_phIo[k].n)
            fprintf(f, "io %c pc %08X %s CC%06X n %llu\n", "?DUX"[(s_phIo[k].from >> 28) & 3], s_phIo[k].pc,
                    (s_phIo[k].from >> 31) ? "w" : "r", s_phIo[k].from & 0x00FFFFFFu, (unsigned long long)s_phIo[k].n);
    for (w = 0; w < JT_WORDS;)
    {
        u8 fl = s_cum[w];
        u32 e;
        if (!(fl & (C_S1 | C_S2 | C_S3 | C_STACK))) { w++; continue; }
        for (e = w + 1; e < JT_WORDS && s_cum[e] == fl && (e >> 3) == (w >> 3); e++) {}
        fprintf(f, "%s%s%s%s %08X-%08X dpc %08X upc %08X\n", (fl & C_S1) ? "S1" : "", (fl & C_S2) ? "S2" : "", (fl & C_S3) ? "S3" : "",
                (fl & C_STACK) ? "K" : "", 0x80000000u + 4 * w, 0x80000000u + 4 * e - 1, s_dPc[w >> 3], s_uPc[w >> 3]);
        w = e;
    }
}

static int phase_init(const char *spec)
{
    char *q;
    s_phStart = (u32)strtoul(spec, &q, 16);
    s_phEnd = *q == ',' ? (u32)strtoul(q + 1, &q, 16) : 0;
    s_phJoin = *q == ',' ? (u32)strtoul(q + 1, &q, 16) : 0;
    s_ep = (u8 *)calloc(JT_WORDS, 1);
    s_cum = (u8 *)calloc(JT_WORDS, 1);
    s_dPc = (u32 *)calloc(JT_LINES, 4);
    s_uPc = (u32 *)calloc(JT_LINES, 4);
    s_phase = s_ep && s_cum && s_dPc && s_uPc && s_phStart && s_phEnd && s_phJoin;
    return s_phase;
}

void cx_jobtrace_exception(CxGekko *c, u32 srr0)
{
    if (s_excN < JT_EXC)
    {
        s_exc[s_excN].srr0 = srr0;
        s_exc[s_excN].r1 = c->gpr[1];
        s_exc[s_excN].thread = cur_thread(c);
        s_excN++;
    }
    else
        s_excLost++;
    s_excThisStep = 1;
}

void cx_jobtrace_before(CxGekko *c, u32 inst)
{
    u32 k, th;
    if (s_phase) { phase_before(c, inst); return; }
    th = cur_thread(c);
    while (s_excN && c->pc == s_exc[s_excN - 1].srr0 && c->gpr[1] == s_exc[s_excN - 1].r1 && th == s_exc[s_excN - 1].thread) s_excN--;
    if (s_in && !s_excN && th == s_thread && c->pc == s_ret && c->gpr[1] == s_sp) s_in = 0;
    if (!s_in)
        for (k = 0; k < s_npc; k++)
            if (c->pc == s_pcs[k])
            {
                s_in = 1;
                s_ret = c->lr;
                s_sp = c->gpr[1];
                s_thread = th;
                s_job = k;
                s_jobs[k]++;
                s_excN = 0;
                break;
            }
    s_cur = s_in && !s_excN && th == s_thread;
    if (s_cur) s_insJob++;
    else s_insOther++;
    s_prevPc = c->pc;
    s_prevInst = inst;
    s_excThisStep = 0;
}

void cx_jobtrace_after(CxGekko *c)
{
    u32 op = s_prevInst >> 26, xo = (s_prevInst >> 1) & 1023;
    int lk;
    if (s_phase) return;
    lk = (s_prevInst & 1) && (op == 18 || op == 16 || (op == 19 && (xo == 16 || xo == 528)));
    if (s_cur && lk && !s_excThisStep && c->pc != s_prevPc + 4) count(s_calls, c->pc, s_job);
}

void cx_jobtrace_access(CxGekko *c, u32 phys, int size, int write)
{
    (void)c;
    if (s_phase) { phase_access(phys, size, write); return; }
    if (phys < JT_RAM)
    {
        u32 w = phys >> 2, last = (phys + (u32)size - 1) >> 2, line = phys >> 5;
        u8 f = (u8)(s_cur ? (write ? F_JW : F_JR) : (write ? F_OW : F_OR));
        for (; w <= last && w < JT_WORDS; w++) s_flags[w] |= f;
        if (s_cur && (!s_jobPc[line] || write)) s_jobPc[line] = s_prevPc;
        if (!s_cur && (!s_othPc[line] || write)) s_othPc[line] = s_prevPc;
    }
    else if (s_cur && phys >= 0x0C000000u && phys < 0x0D000000u)
        count(s_io, s_prevPc, (phys & 0x00FFFFFFu) | (write ? 0x80000000u : 0));
}

void cx_jobtrace_report(void)
{
    FILE *f = fopen(s_out ? s_out : "jobtrace.txt", "w");
    u32 k, w;
    if (!f) { printf("jobtrace: cannot write %s\n", s_out ? s_out : "jobtrace.txt"); return; }
    if (s_phase)
    {
        phase_report(f);
        fclose(f);
        return;
    }
    fprintf(f, "insns job %llu other %llu (%.2f%%), exceptions lost %d\n", (unsigned long long)s_insJob,
            (unsigned long long)s_insOther, 100.0 * (double)s_insJob / (double)(s_insJob + s_insOther + 1), s_excLost);
    for (k = 0; k < s_npc; k++) fprintf(f, "job %08X: %llu\n", s_pcs[k], (unsigned long long)s_jobs[k]);
    for (k = 0; k < JT_HASH; k++)
        if (s_calls[k].n) fprintf(f, "call %08X job %u n %llu\n", s_calls[k].pc, s_calls[k].from, (unsigned long long)s_calls[k].n);
    for (k = 0; k < JT_HASH; k++)
        if (s_io[k].n)
            fprintf(f, "io pc %08X %s CC%06X n %llu\n", s_io[k].pc, (s_io[k].from >> 31) ? "w" : "r", s_io[k].from & 0x00FFFFFFu,
                    (unsigned long long)s_io[k].n);
    for (w = 0; w < JT_WORDS;)
    {
        u8 fl = s_flags[w];
        u32 e;
        int shared = (fl & (F_JR | F_JW)) && (fl & (F_OR | F_OW)) && (fl & (F_JW | F_OW));
        if (!shared) { w++; continue; }
        for (e = w + 1; e < JT_WORDS && s_flags[e] == fl; e++) {}
        fprintf(f, "shared %08X-%08X %s%s%s%s jobpc %08X otherpc %08X\n", 0x80000000u + 4 * w, 0x80000000u + 4 * e - 1,
                (fl & F_JR) ? "Jr" : "", (fl & F_JW) ? "Jw" : "", (fl & F_OR) ? "Or" : "", (fl & F_OW) ? "Ow" : "",
                s_jobPc[w >> 3], s_othPc[w >> 3]);
        w = e;
    }
    fclose(f);
    printf("jobtrace: %llu job insns (%.2f%%) to %s\n", (unsigned long long)s_insJob,
           100.0 * (double)s_insJob / (double)(s_insJob + s_insOther + 1), s_out ? s_out : "jobtrace.txt");
}
