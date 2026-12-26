// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_bus.h"

#include <stdlib.h>
#include <string.h>

#include "../common/cx_log.h"
#include "../common/cx_mem.h"
#include "../cpu/cx_gekko.h"
#if defined(_XBOX)
#include <ppcintrinsics.h>
#endif

int g_cxWii;
u32 g_cxRamMask = CX_RAM_MASK, g_cxRamAlloc = CX_RAM_ALLOC;
static u8 *s_wiiRam;

u8 *g_cxWindow;
u8 *g_cxWindow2;
u32 g_cxWindowPageKb;
u32 g_cxWindowSize;
static int s_windowWanted;

void cx_bus_use_window(int on) { s_windowWanted = on; }

int cx_bus_init(CxBus *b)
{
    memset(b, 0, sizeof(*b));
    g_cxRamMask = g_cxWii ? 0x1FFFFFFFu : (u32)CX_RAM_MASK;
    g_cxRamAlloc = g_cxWii ? (u32)CX_WII_RAM_ALLOC : (u32)CX_RAM_ALLOC;
    if (g_cxWii)
    {
        u32 kb, size = s_windowWanted && !g_cxWindow ? CX_WIN_FULL : CX_WII_RAM_ALLOC;
        u8 *w = cx_window_reserve(size, &kb);
        if (!w && size == CX_WIN_FULL) w = cx_window_reserve(size = CX_WIN_SIZE, &kb);
        if (!w || cx_window_commit(w, CX_RAM_ALLOC + CX_L1_WINDOW) || cx_window_commit(w + CX_MEM2_BASE, CX_MEM2_SIZE) ||
            (size != CX_WII_RAM_ALLOC && cx_window_commit(w + CX_WIN_L1, 0x10000)))
        {
            if (w) cx_window_free(w, size);
            return -1;
        }
        b->ram = w;
        if (size != CX_WII_RAM_ALLOC)
        {
            g_cxWindow = w;
            g_cxWindowPageKb = kb;
            g_cxWindowSize = size;
            b->l1 = w + CX_WIN_L1;
        }
        else
        {
            s_wiiRam = w;
            b->l1 = w + CX_L1_HOST;
        }
        return 0;
    }
    if (s_windowWanted && !g_cxWindow)
    {
        u32 kb, size = CX_WIN_FULL;
        u8 *w = cx_window_reserve(size, &kb);
        if (!w) w = cx_window_reserve(size = CX_WIN_SIZE, &kb);
        u32 l1 = g_cxFmFold ? (u32)CX_WIN_L1_FOLD : (u32)CX_WIN_L1;
        if (w && !cx_window_commit(w, CX_RAM_ALLOC + 0x20000) && !cx_window_commit(w + l1, 0x10000))
        {
            g_cxWindow = w;
            g_cxWindowPageKb = kb;
            g_cxWindowSize = size;
            b->ram = w;
            b->l1 = w + l1;
            return 0;
        }
        if (w) cx_window_free(w, size);
    }
    b->ram = (u8 *)cx_big_alloc(CX_RAM_ALLOC + CX_L1_WINDOW + 16);
    if (!b->ram) return -1;
    memset(b->ram, 0, CX_RAM_ALLOC + CX_L1_WINDOW + 16);
    b->l1 = b->ram + CX_L1_HOST;
    return 0;
}

void cx_bus_free(CxBus *b)
{
    if (b->ram && b->ram == g_cxWindow)
    {
        cx_window_free(g_cxWindow, g_cxWindowSize);
        g_cxWindow = NULL;
    }
    else if (b->ram && b->ram == s_wiiRam)
    {
        cx_window_free(s_wiiRam, CX_WII_RAM_ALLOC);
        s_wiiRam = NULL;
    }
    else if (b->ram) cx_big_free(b->ram);
    b->ram = NULL;
    b->l1 = NULL;
}

void cx_bus_map_mmio(CxBus *b, u32 base, u32 size, CxMmioReadFn read, CxMmioWriteFn write, void *ctx)
{
    u32 first = (base & 0xFFFF) >> 10, last = ((base & 0xFFFF) + size - 1) >> 10, i;
    for (i = first; i <= last && i < CX_MMIO_BLOCKS; i++)
    {
        b->mmio[i].read = read;
        b->mmio[i].write = write;
        b->mmio[i].ctx = ctx;
    }
}

void cx_bus_map_efb(CxBus *b, CxMmioReadFn read, CxMmioWriteFn write, void *ctx)
{
    b->efb.read = read;
    b->efb.write = write;
    b->efb.ctx = ctx;
}

static void unmapped(CxBus *b, const char *what, u32 addr, u32 value, int size)
{
    if (b->unmapped++ < 32)
        CX_WARN("[bus] %s of %d bytes at 0x%08X (0x%08X): nothing there", what, size, addr, value);
}

CxMmioBlock g_cxWiiRegs;
static u32 s_efbLogged;
u32 g_cxEfbPeekZ;

u32 cx_bus_read_io(CxBus *b, u32 addr, int size)
{
    if ((addr & 0xFFFF0000u) == 0x0C000000u)
    {
        const CxMmioBlock *m = &b->mmio[(addr & 0xFFFF) >> 10];
        if (m->read) return m->read(m->ctx, addr, size);
    }
    else if (g_cxWii && (addr & 0xFF7F0000u) == 0x0D000000u)
    {
        if ((addr & 0xF000) == 0x6000)
        {
            const CxMmioBlock *m = &b->mmio[(addr & 0xFFFF) >> 10];
            if (m->read) return m->read(m->ctx, 0x0C000000u | (addr & 0xFFFF), size);
        }
        else if (g_cxWiiRegs.read)
            return g_cxWiiRegs.read(g_cxWiiRegs.ctx, addr, size);
    }
    else if ((addr & 0xFC000000u) == 0x08000000u)
    {
        if (b->efb.read) return b->efb.read(b->efb.ctx, addr, size);
        if (s_efbLogged++ < 16)
            CX_INFO("[bus] EFB peek of %d bytes at 0x%08X (%s, x %u y %u): not emulated, 0", size, addr,
                    (addr & 0x00400000u) ? "depth" : "colour", (addr >> 2) & 0x3FF, (addr >> 12) & 0x3FF);
        return (addr & 0x00400000u) ? g_cxEfbPeekZ : 0;
    }
    else if ((addr & 0xFFFFC000u) == 0xE0000000u)
    {
        const u8 *p = b->l1 + (addr & (CX_L1_SIZE - 1));
        if ((addr & (CX_L1_SIZE - 1)) + size <= CX_L1_SIZE)
            return size == 4 ? cx_load_be32(p) : size == 2 ? cx_load_be16(p) : p[0];
    }
    unmapped(b, "read", addr, 0, size);
    return 0;
}

void cx_bus_write_io(CxBus *b, u32 addr, u32 value, int size)
{
    if ((addr & 0xFFFF0000u) == 0x0C000000u)
    {
        const CxMmioBlock *m = &b->mmio[(addr & 0xFFFF) >> 10];
        if (m->write)
        {
            m->write(m->ctx, addr, value, size);
            return;
        }
    }
    else if (g_cxWii && (addr & 0xFF7F0000u) == 0x0D000000u)
    {
        if ((addr & 0xF000) == 0x6000)
        {
            const CxMmioBlock *m = &b->mmio[(addr & 0xFFFF) >> 10];
            if (m->write)
            {
                m->write(m->ctx, 0x0C000000u | (addr & 0xFFFF), value, size);
                return;
            }
        }
        else if (g_cxWiiRegs.write)
        {
            g_cxWiiRegs.write(g_cxWiiRegs.ctx, addr, value, size);
            return;
        }
    }
    else if ((addr & 0xFC000000u) == 0x08000000u)
    {
        if (b->efb.write) b->efb.write(b->efb.ctx, addr, value, size);
        else if (s_efbLogged++ < 16)
            CX_INFO("[bus] EFB poke of %d bytes at 0x%08X = %08X: not emulated", size, addr, value);
        return;
    }
    else if ((addr & 0xFFFFC000u) == 0xE0000000u)
    {
        u8 *p = b->l1 + (addr & (CX_L1_SIZE - 1));
        if ((addr & (CX_L1_SIZE - 1)) + size <= CX_L1_SIZE)
        {
            if (size == 4) cx_store_be32(p, value);
            else if (size == 2) cx_store_be16(p, (u16)value);
            else p[0] = (u8)value;
            return;
        }
    }
    unmapped(b, "write", addr, value, size);
}

int g_cxGpuFlush;
u64 g_cxGpuFlushLines;

void cx_bus_host_flush(CxBus *b, u32 phys, u32 len)
{
    u32 a, end;
    if (!g_cxGpuFlush || !len || !cx_bus_is_ram(phys)) return;
    phys &= g_cxRamMask;
    if (len > g_cxRamAlloc - phys) len = g_cxRamAlloc - phys;
    end = phys + len;
    for (a = phys & ~127u; a < end; a += 128)
    {
#if defined(_XBOX)
        __dcbst(0, b->ram + a);
#endif
        g_cxGpuFlushLines++;
    }
#if defined(_XBOX)
    __sync();
#endif
}

u8 *g_cxBusMirror;
u8 *g_cxBusMirrorBase;
CxBus *g_cxBusMirrorOf;

u32 g_cxCodeSrc;

void cx_bus_code_written(CxBus *b, u32 phys, u32 len)
{
    u32 line, last;
    if (g_cxGpuFlush) cx_bus_host_flush(b, phys, len);
    if (g_cxBusMirror && b == g_cxBusMirrorOf && b->ram != g_cxBusMirror)
    {
        u32 a = phys & CX_RAM_MASK;
        if (len && a + len <= CX_RAM_ALLOC)
        {
            u32 p = a >> 12, lastP = (a + len - 1) >> 12;
            memcpy(g_cxBusMirror + a, b->ram + a, len);
            if (g_cxBusMirrorBase) memcpy(g_cxBusMirrorBase + a, b->ram + a, len);
            if (lastP >= CX_CARD_PAGES) lastP = CX_CARD_PAGES - 1;
            for (; p <= lastP; p++) *(volatile u16 *)(g_cxBusMirror + CX_CARD_OFF + 2 * p) = 0;
        }
    }
    else cx_bus_mark(b, phys, len);
    if (!b->codeMap || !len) return;
    phys &= g_cxRamMask;
    if (len > g_cxRamAlloc - phys) len = g_cxRamAlloc - phys;
    last = (phys + len - 1) >> 5;
    for (line = phys >> 5; line <= last; line++)
        if (b->codeMap[line])
        {
            b->onCodeWrite(b->codeCtx, phys, len);
            return;
        }
}
