// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include <xtl.h>
#include <ppcintrinsics.h>
#include <string.h>

#include "../../core/common/cx_types.h"
#include "../../core/common/cx_log.h"

namespace {

enum { LOADS = 1 << 20 };

static void build(u8 *base, u32 n, int spread, u32 *offs)
{
    u32 k;
    for (k = 0; k < n; k++)
        offs[k] = spread ? (k << 16) + (((k * 7) & 511) << 7) : k << 7;
    for (k = n - 1; k > 0; k--)
    {
        u32 j = (k * 2654435761u >> 7) % (k + 1), t = offs[k];
        offs[k] = offs[j];
        offs[j] = t;
    }
    for (k = 0; k < n; k++) *(u32 *)(base + offs[k]) = offs[(k + 1) % n];
    for (k = 0; k < n; k++) __dcbst(0, base + offs[k]);
    __sync();
}

static double chase(const u8 *base, u32 start)
{
    u32 p = start, k;
    u64 t0, t1;
    for (k = 0; k < 4096; k++) p = *(const u32 *)(base + p);
    t0 = __mftb();
    for (k = 0; k < LOADS; k++) p = *(const u32 *)(base + p);
    t1 = __mftb();
    if (p == 0xFFFFFFFFu) CX_INFO("x");
    return (double)(t1 - t0) * 64.0 / LOADS;
}

static double stores(u8 *base, const u32 *offs, u32 n)
{
    u32 k, r;
    u64 t0, t1;
    const u32 rounds = LOADS / n;
    t0 = __mftb();
    for (r = 0; r < rounds; r++)
        for (k = 0; k < n; k++) *(u32 *)(base + offs[k] + 4) = r;
    t1 = __mftb();
    return (double)(t1 - t0) * 64.0 / (rounds * n);
}

static void run(const char *name, u8 *base, u32 pages)
{
    static u32 offs[512];
    static const u32 ns[7] = { 8, 16, 32, 64, 128, 256, 384 };
    u32 i;
    for (i = 0; i < 7; i++)
    {
        u32 n = ns[i];
        double sl, pl, ss, ps;
        if (n > pages) break;
        build(base, n, 0, offs);
        pl = chase(base, offs[0]);
        ps = stores(base, offs, n);
        build(base, n, 1, offs);
        sl = chase(base, offs[0]);
        ss = stores(base, offs, n);
        CX_INFO("[memprobe] %s, %3u lines: load packed %.1f spread %.1f cycles (+%.1f); store packed %.1f spread %.1f",
                name, n, pl, sl, sl - pl, ps, ss);
    }
}

}

void XbMemProbe(void)
{
    const u32 bytes = 32u << 20;
    u8 *a = (u8 *)VirtualAlloc(NULL, bytes, MEM_RESERVE | MEM_COMMIT | MEM_LARGE_PAGES, PAGE_READWRITE);
    u8 *b = (u8 *)XPhysicalAlloc(bytes, MAXULONG_PTR, 16u << 20, PAGE_READWRITE | MEM_16MB_PAGES);
    u8 *c = (u8 *)VirtualAlloc(NULL, bytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    HANDLE th = GetCurrentThread();
    int prio = GetThreadPriority(th);
    SetThreadPriority(th, THREAD_PRIORITY_TIME_CRITICAL);
    CX_INFO("[memprobe] 64 KB pages %p, 16 MB pages %p, 4 KB pages %p", a, b, c);
    if (a) run("64 KB pages", a, bytes >> 16);
    if (b) run("16 MB pages", b, bytes >> 16);
    if (c) run(" 4 KB pages", c, bytes >> 16);
    SetThreadPriority(th, prio);
    if (a) VirtualFree(a, 0, MEM_RELEASE);
    if (b) XPhysicalFree(b);
    if (c) VirtualFree(c, 0, MEM_RELEASE);
}
