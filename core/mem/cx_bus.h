// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#ifndef CX_BUS_H
#define CX_BUS_H

#include "../common/cx_types.h"
#include "../common/cx_endian.h"

enum
{
    CX_RAM_SIZE = 24 * 1024 * 1024,
    CX_RAM_ALLOC = 32 * 1024 * 1024,
    CX_RAM_MASK = CX_RAM_ALLOC - 1,
    CX_L1_SIZE = 16 * 1024,
    CX_L1_HOST = CX_RAM_ALLOC,
    CX_L1_WINDOW = 128 * 1024,
    CX_CARD_OFF = CX_RAM_ALLOC + 0x10000,
    CX_CARD_PAGES = CX_RAM_ALLOC >> 12,
    CX_CARD_CLEAN = 0xFFFF,
    CX_MMIO_BLOCKS = 64,
    CX_WIN_L1 = 0x20000000,
    CX_WIN_SIZE = 0x20010000,
    CX_WIN_FULL = 0x40000000
};

enum { CX_MEM2_BASE = 0x10000000, CX_MEM2_SIZE = 64 * 1024 * 1024, CX_WII_RAM_ALLOC = CX_MEM2_BASE + CX_MEM2_SIZE };
extern int g_cxWii;
extern u32 g_cxRamMask, g_cxRamAlloc;

extern u8 *g_cxWindow;
extern u8 *g_cxWindow2;
extern u32 g_cxWindowPageKb;
extern u32 g_cxWindowSize;
void cx_bus_use_window(int on);

typedef u32 (*CxMmioReadFn)(void *ctx, u32 addr, int size);
typedef void (*CxMmioWriteFn)(void *ctx, u32 addr, u32 value, int size);

struct CxMmioBlock
{
    CxMmioReadFn read;
    CxMmioWriteFn write;
    void *ctx;
};

struct CxBus
{
    u8 *ram;
    u8 *l1;
    CxMmioBlock mmio[CX_MMIO_BLOCKS];
    CxMmioBlock efb;
    u32 unmapped;
    u32 cardsOn;
    u16 *codeMap;
    void (*onCodeWrite)(void *ctx, u32 phys, u32 len);
    void *codeCtx;
};

static CX_INLINE void cx_bus_mark(CxBus *b, u32 phys, u32 len)
{
    if (b->cardsOn && len)
    {
        u32 p = (phys & CX_RAM_MASK) >> 12, last = ((phys & CX_RAM_MASK) + len - 1) >> 12;
        if (last >= CX_CARD_PAGES) last = CX_CARD_PAGES - 1;
        for (; p <= last; p++) *(volatile u16 *)(b->ram + CX_CARD_OFF + 2 * p) = 0;
    }
}

extern CxMmioBlock g_cxWiiRegs;

int cx_bus_init(CxBus *b);
void cx_bus_free(CxBus *b);
void cx_bus_map_mmio(CxBus *b, u32 base, u32 size, CxMmioReadFn read, CxMmioWriteFn write, void *ctx);
void cx_bus_map_efb(CxBus *b, CxMmioReadFn read, CxMmioWriteFn write, void *ctx);

u32 cx_bus_read_io(CxBus *b, u32 addr, int size);
void cx_bus_write_io(CxBus *b, u32 addr, u32 value, int size);

static CX_INLINE int cx_bus_ram_range(u32 addr, u32 n)
{
    if (addr < CX_RAM_SIZE) return n <= CX_RAM_SIZE - addr;
    return g_cxWii && addr >= CX_MEM2_BASE && addr - CX_MEM2_BASE < CX_MEM2_SIZE && n <= CX_MEM2_SIZE - (addr - CX_MEM2_BASE);
}

static CX_INLINE int cx_bus_is_ram(u32 addr)
{
    return (addr & 0xF8000000u) == 0 || (g_cxWii && (addr & 0xFC000000u) == CX_MEM2_BASE);
}

static CX_INLINE u32 cx_bus_read(CxBus *b, u32 addr, int size)
{
    if (cx_bus_is_ram(addr))
    {
        const u8 *p = b->ram + (addr & g_cxRamMask);
        return size == 4 ? cx_load_be32(p) : size == 2 ? cx_load_be16(p) : p[0];
    }
    return cx_bus_read_io(b, addr, size);
}

enum { CX_CODE_SRC_OTHER, CX_CODE_SRC_ARAM, CX_CODE_SRC_DISC, CX_CODE_SRC_ICBI, CX_CODE_SRC_LCDMA, CX_CODE_SRC_ICFI,
       CX_CODE_SRC_EXI, CX_CODE_SRC_STORE, CX_CODE_SRC_N };
extern u32 g_cxCodeSrc;
void cx_bus_code_written(CxBus *b, u32 phys, u32 len);
extern int g_cxGpuFlush;
extern u8 *g_cxBusMirror;
extern u8 *g_cxBusMirrorBase;
extern struct CxBus *g_cxBusMirrorOf;
extern u64 g_cxGpuFlushLines;
void cx_bus_host_flush(CxBus *b, u32 phys, u32 len);

static CX_INLINE void cx_bus_write(CxBus *b, u32 addr, u32 value, int size)
{
    if (cx_bus_is_ram(addr))
    {
        u8 *p = b->ram + (addr & g_cxRamMask);
        if (b->codeMap && (b->codeMap[(addr & g_cxRamMask) >> 5] || b->codeMap[((addr + size - 1) & g_cxRamMask) >> 5]))
            b->onCodeWrite(b->codeCtx, addr & g_cxRamMask, (u32)size);
        if (size == 4) cx_store_be32(p, value);
        else if (size == 2) cx_store_be16(p, (u16)value);
        else p[0] = (u8)value;
        if (b->cardsOn) *(volatile u16 *)(b->ram + CX_CARD_OFF + 2 * ((addr & CX_RAM_MASK) >> 12)) = 0;
        return;
    }
    cx_bus_write_io(b, addr, value, size);
}

#endif
