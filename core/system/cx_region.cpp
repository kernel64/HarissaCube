// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_region.h"

#include <stdio.h>
#include <string.h>

#include "../common/cx_endian.h"
#include "../common/cx_log.h"
#include "../hw/cx_hw.h"
#include "cx_profile.h"

enum { REFS = 40, SIGS = 128, BUCKETS = 1024 };

static struct
{
    u32 n;
    u32 ref[REFS], addr[REFS];
} s_r;

const u32 *g_cxCodeSites;
const u32 *g_cxFps30;

static int sig_at(const u8 *ram, u32 size, const CxRegionSig *g, u32 at)
{
    u32 k;
    if ((at & 3) || at > size || size - at < 4 * g->n) return 0;
    for (k = 0; k < g->n; k++)
    {
        u32 w = cx_load_be32(ram + at + 4 * k);
        if ((w >> 26) == 18) w &= 0xFC000003u;
        else if ((g->loose[k >> 5] >> (k & 31)) & 1) w &= 0xFFFF0000u;
        if (w != g->words[k]) return 0;
    }
    return 1;
}

static u32 small_data_base(const u8 *ram, u32 size, u32 reg)
{
    u32 at, lis = 0x3C00u | reg << 5, end = size < 0x800000u ? size : 0x800000u;
    for (at = 0x3000; at + 8 <= end; at += 4)
    {
        u32 w = cx_load_be32(ram + at), v = cx_load_be32(ram + at + 4);
        if (w >> 16 != lis) continue;
        if (v >> 16 == (0x6000u | reg << 5 | reg)) return (w << 16) | (v & 0xFFFF);
        if (v >> 16 == (0x3800u | reg << 5 | reg)) return (w << 16) + (u32)(s32)(s16)v;
    }
    return 0;
}

static u32 sig_addr(const u8 *ram, u32 size, const CxRegionSig *g, u32 at)
{
    u32 lo = cx_load_be32(ram + at + 4 * g->lo), base;
    if (!g->kind) return 0x80000000u + at + 4 * g->hi;
    if (g->kind == 1) base = small_data_base(ram, size, (lo >> 16) & 31);
    else base = cx_load_be32(ram + at + 4 * g->hi) << 16;
    if (!base) return 0;
    base += (u32)(s32)(s16)lo + g->add;
    return base - 0x80000000u < size ? base : 0;
}

u32 cx_region_find(const u8 *ram, u32 size, const char *gameId)
{
    static u32 s_hits[SIGS], s_at[SIGS], s_next[SIGS], s_head[BUCKETS];
    u32 k, r, at, search = 0, missing = 0, count = g_cxRegionSigCount < SIGS ? g_cxRegionSigCount : (u32)SIGS;
    memset(&s_r, 0, sizeof(s_r));
    memset(s_hits, 0, sizeof(s_hits));
    memset(s_head, 0, sizeof(s_head));
    if (!gameId || strlen(gameId) < 6) return 0;
    for (k = 0; k < count; k++)
    {
        const CxRegionSig *g = &g_cxRegionSigs[k];
        if (strncmp(g->disc, cx_game_letters(gameId), 3)) continue;
        for (r = 0; r < s_r.n && s_r.ref[r] != g->ref; r++) {}
        if (r == s_r.n)
        {
            if (r == REFS) continue;
            s_r.ref[s_r.n++] = g->ref;
        }
        if (sig_at(ram, size, g, g->site & 0x1FFFFFFu)) s_hits[k] = 1, s_at[k] = g->site & 0x1FFFFFFu;
    }
    for (k = 0; k < count; k++)
    {
        const CxRegionSig *g = &g_cxRegionSigs[k];
        u32 h, w = g->words[g->pivot], i;
        if (strncmp(g->disc, cx_game_letters(gameId), 3) || s_hits[k]) continue;
        for (i = 0; i < count && !(g_cxRegionSigs[i].ref == g->ref && s_hits[i] && !strcmp(g_cxRegionSigs[i].disc, g->disc)); i++) {}
        if (i < count) continue;
        h = (w ^ (w >> 13)) & (BUCKETS - 1);
        s_next[k] = s_head[h];
        s_head[h] = k + 1;
        search++;
    }
    if (search)
        for (at = 0x3000; at + 4 <= size; at += 4)
        {
            u32 w = cx_load_be32(ram + at);
            for (k = s_head[(w ^ (w >> 13)) & (BUCKETS - 1)]; k; k = s_next[k - 1])
            {
                const CxRegionSig *g = &g_cxRegionSigs[k - 1];
                if (g->words[g->pivot] != w || at < 4 * g->pivot || !sig_at(ram, size, g, at - 4 * g->pivot)) continue;
                s_hits[k - 1]++;
                s_at[k - 1] = at - 4 * g->pivot;
            }
        }
    for (r = 0; r < s_r.n; r++)
    {
        u32 found = 0, bad = 0;
        for (k = 0; k < count; k++)
        {
            const CxRegionSig *g = &g_cxRegionSigs[k];
            u32 a;
            if (g->ref != s_r.ref[r] || s_hits[k] != 1 || strncmp(g->disc, cx_game_letters(gameId), 3)) continue;
            a = sig_addr(ram, size, g, s_at[k]);
            if (!a || (found && a != found)) bad = 1;
            found = a;
        }
        s_r.addr[r] = bad ? 0 : found;
        if (!s_r.addr[r]) missing++;
    }
    return missing;
}

static u32 insn_kind(u32 w)
{
    u32 op = w >> 26;
    if (op == 59 || op == 63) return (op << 26) | (w & 0x3E);
    if (op == 31 || op == 19) return (op << 26) | (w & 0x7FE);
    if (op == 16) return w & 0xFFFF0003u;
    return op << 26;
}

u32 cx_region_by_value(const u8 *ram, u32 size, const char *gameId, u32 ref, u32 value)
{
    enum { SHAPE = 3 };
    const CxRegionSig *g = NULL;
    u32 k, at, found = 0, end = size < 0x800000u ? size : 0x800000u, base[2];
    for (k = 0; k < g_cxRegionSigCount && !g; k++)
        if (g_cxRegionSigs[k].ref == ref && g_cxRegionSigs[k].kind == 1 && !g_cxRegionSigs[k].add && !strncmp(g_cxRegionSigs[k].disc, cx_game_letters(gameId), 3) &&
            g_cxRegionSigs[k].lo + SHAPE <= g_cxRegionSigs[k].n)
            g = &g_cxRegionSigs[k];
    if (!g) return 0;
    base[0] = small_data_base(ram, size, 2);
    base[1] = small_data_base(ram, size, 13);
    for (at = 0x3000; at + 4 * SHAPE <= end; at += 4)
    {
        u32 w = cx_load_be32(ram + at), r = (w >> 16) & 31, a;
        if ((w >> 26) != (g->words[g->lo] >> 26) || (r != 2 && r != 13) || !base[r == 13]) continue;
        a = base[r == 13] + (u32)(s32)(s16)w - 0x80000000u;
        if (a > size - 4 || (a & 3) || cx_load_be32(ram + a) != value) continue;
        for (k = 1; k < SHAPE && insn_kind(cx_load_be32(ram + at + 4 * k)) == insn_kind(g->words[g->lo + k]); k++) {}
        if (k < SHAPE) continue;
        if (found && found != a + 0x80000000u) return 0;
        found = a + 0x80000000u;
    }
    return found;
}

u32 cx_region_addr(u32 ref)
{
    u32 r;
    for (r = 0; r < s_r.n; r++)
        if (s_r.ref[r] == ref) return s_r.addr[r];
    return ref;
}

void cx_region_boot(CxSystem *s)
{
    static CxWaitLoop s_wait[8];
    static u32 s_patches[3 * 48 + 1], s_sites[9], s_fps30[2 * 4 + 1];
    const CxGameProfile *p = cx_game_profile(s->gameId);
    const u8 *ram = s->bus.ram;
    const u32 *q;
    u32 k, n, moved = 0, missing = cx_region_find(ram, CX_RAM_SIZE, s->gameId);
    for (k = 0; k < g_cxRegionSigCount && strncmp(g_cxRegionSigs[k].disc, s->gameId, 6); k++) {}
    if (missing && k < g_cxRegionSigCount && missing == s_r.n)
    {
        for (k = 0; k < s_r.n; k++)
        {
            for (n = 0; n < g_cxRegionSigCount && (g_cxRegionSigs[n].ref != s_r.ref[k] || strncmp(g_cxRegionSigs[n].disc, s->gameId, 6)); n++) {}
            if (n < g_cxRegionSigCount) s_r.addr[k] = g_cxRegionSigs[n].addr, missing--;
        }
        CX_INFO("[region] %.6s: the game's code is not in memory yet, addresses as read on this disc", s->gameId);
    }
    for (k = 0; k < s_r.n; k++)
    {
        if (s_r.addr[k] && s_r.addr[k] != s_r.ref[k]) moved++;
        if (!s_r.addr[k]) CX_WARN("[region] %.6s: %08X of the reference disc not found by its code, what uses it stays off", s->gameId, s_r.ref[k]);
    }
    if (s_r.n) CX_INFO("[region] %.6s: %u of %u profile addresses found, %u at another place than on the reference disc", s->gameId,
                       s_r.n - missing, s_r.n, moved);

    if (g_cxWaitLoops)
    {
        const CxWaitLoop *w;
        for (w = g_cxWaitLoops, n = 0; w->pc && n + 1 < sizeof(s_wait) / sizeof(s_wait[0]); w++)
        {
            CxWaitLoop t = *w;
            t.pc = cx_region_addr(w->pc);
            if (w->bytes) t.flag = cx_region_addr(w->flag);
            if (!t.pc || (w->bytes && !t.flag)) continue;
            if (t.pc != w->pc)
                for (k = 0; k < 4; k++) t.words[k] = cx_load_be32(ram + (t.pc & 0x1FFFFFFu) + 4 * k);
            s_wait[n++] = t;
        }
        memset(&s_wait[n], 0, sizeof(s_wait[n]));
        g_cxWaitLoops = n ? s_wait : NULL;
    }
    if (g_cxPatches)
    {
        for (q = g_cxPatches, n = 0; q[0] && n + 3 < sizeof(s_patches) / sizeof(s_patches[0]); q += 3)
        {
            u32 a = cx_region_addr(q[0]);
            if (!a && (a = cx_region_by_value(ram, CX_RAM_SIZE, s->gameId, q[0], q[1])) != 0)
                CX_INFO("[region] %.6s: %08X found by its value %08X at %08X", s->gameId, q[0], q[1], a);
            if (!a) continue;
            s_patches[n] = a;
            s_patches[n + 1] = q[1];
            s_patches[n + 2] = q[2];
            n += 3;
        }
        if (q[0]) CX_WARN("[region] more patches than the table holds: the rest is left out");
        s_patches[n] = 0;
        g_cxPatches = n ? s_patches : NULL;
    }
    g_cxDrawSpan[0] = g_cxDrawSpan[1] = g_cxDrawSpan[3] = g_cxDrawSpan[4] = 0;
    g_cxDrawSpan[2] = p->drawSpan ? p->drawSpan[2] : 0;
    if (p->drawSpan && cx_region_addr(p->drawSpan[0]) && cx_region_addr(p->drawSpan[1]) - cx_region_addr(p->drawSpan[0]) == p->drawSpan[1] - p->drawSpan[0])
    {
        const u32 *d = p->drawSpan;
        u32 a = d[3] ? cx_region_addr(d[3]) : 0, b = d[3] ? cx_region_addr(d[4]) : 0;
        if (!d[3] || (a && b - a == d[4] - d[3]))
        {
            for (k = 0; k < 2; k++) g_cxDrawSpan[k] = cx_region_addr(d[k]);
            g_cxDrawSpan[3] = a;
            g_cxDrawSpan[4] = b;
        }
    }
    g_cxCodeSites = NULL;
    if (p->codeSites)
    {
        for (q = p->codeSites, n = 0; *q && n + 1 < sizeof(s_sites) / sizeof(s_sites[0]); q++)
            if (cx_region_addr(*q)) s_sites[n++] = cx_region_addr(*q);
        s_sites[n] = 0;
        if (n) g_cxCodeSites = s_sites;
    }
    g_cxFps30 = NULL;
    if (p->fps30)
    {
        for (q = p->fps30, n = 0; q[0] && n + 2 < sizeof(s_fps30) / sizeof(s_fps30[0]); q += 2)
        {
            u32 a = cx_region_addr(0x80000000u | (q[0] & 0x1FFFFFFu));
            if (!a) continue;
            s_fps30[n] = (q[0] & 0xFE000000u) | (a & 0x1FFFFFFu);
            s_fps30[n + 1] = q[1];
            n += 2;
        }
        s_fps30[n] = 0;
        if (n) g_cxFps30 = s_fps30;
    }
}
