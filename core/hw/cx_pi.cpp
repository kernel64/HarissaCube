// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_hw.h"

#include <string.h>

#include "../common/cx_log.h"

static void update_external(CxSystem *s)
{
    cx_gekko_set_external(&s->cpu, (s->pi.cause & s->pi.mask) != 0);
}

void cx_pi_set_interrupt(CxSystem *s, u32 cause, int set)
{
    if (set) s->pi.cause |= cause;
    else s->pi.cause &= ~cause;
    update_external(s);
}

void cx_pi_reset(CxSystem *s)
{
    memset(&s->pi, 0, sizeof(s->pi));
    s->pi.cause = CX_INT_RST_BUTTON | CX_INT_VI;
    s->pi.unknown = 0x1FF;
    s->pi.busStrength = 0x02492492;
    update_external(s);
}

static u32 pi_read(CxSystem *s, u32 off)
{
    switch (off)
    {
    case 0x00: return s->pi.cause;
    case 0x04: return s->pi.mask;
    case 0x0C: return s->pi.fifoBase;
    case 0x10: return s->pi.fifoEnd;
    case 0x14: return s->pi.fifoWp;
    case 0x1C: return s->pi.errorCause;
    case 0x24: return s->pi.resetCode;
    case 0x28: return s->pi.unknown;
    case 0x2C: return 0x246500B1;
    case 0x30: return s->pi.busStrength;
    }
    return 0;
}

static void pi_write(CxSystem *s, u32 off, u32 v)
{
    switch (off)
    {
    case 0x00:
        s->pi.cause &= ~v;
        update_external(s);
        break;
    case 0x04:
        s->pi.mask = v;
        update_external(s);
        break;
    case 0x0C: s->pi.fifoBase = v & (g_cxWii ? 0x1FFFFFE0u : 0x03FFFFE0u); break;
    case 0x10: s->pi.fifoEnd = v & (g_cxWii ? 0x1FFFFFE0u : 0x03FFFFE0u); break;
    case 0x14: s->pi.fifoWp = v & (g_cxWii ? 0x1FFFFFE0u : 0x03FFFFE0u); break;
    case 0x18:
        if (v & 1) cx_gpu_gather_reset(s);
        break;
    case 0x1C: s->pi.errorCause = v & 7; break;
    case 0x24:
        s->pi.resetCode = v;
        CX_INFO("[pi] reset code %08X", v);
        if (!g_cxWii && !(v & 4)) cx_di_pi_reset(s);
        break;
    case 0x28: s->pi.unknown = v & 0x3FF; break;
    case 0x30: s->pi.busStrength = v & 0x07FFFFFF; break;
    }
}

static u32 pi_mmio_read(void *ctx, u32 addr, int size)
{
    return cx_mmio32_read((CxSystem *)ctx, addr, size, pi_read);
}

static void pi_mmio_write(void *ctx, u32 addr, u32 value, int size)
{
    cx_mmio32_write((CxSystem *)ctx, addr, value, size, pi_read, pi_write);
}

void cx_pi_map(CxSystem *s)
{
    cx_bus_map_mmio(&s->bus, 0x0C003000, 0x1000, pi_mmio_read, pi_mmio_write, s);
}

void cx_mi_reset(CxSystem *s)
{
    memset(&s->mi, 0, sizeof(s->mi));
}

static u16 mi_read(CxSystem *s, u32 off) { return s->mi.regs[(off & 0x7E) >> 1]; }
static void mi_write(CxSystem *s, u32 off, u16 v) { s->mi.regs[(off & 0x7E) >> 1] = v; }

static u32 mi_mmio_read(void *ctx, u32 addr, int size)
{
    return cx_mmio16_read((CxSystem *)ctx, addr, size, mi_read);
}

static void mi_mmio_write(void *ctx, u32 addr, u32 value, int size)
{
    cx_mmio16_write((CxSystem *)ctx, addr, value, size, mi_read, mi_write);
}

void cx_mi_map(CxSystem *s)
{
    cx_bus_map_mmio(&s->bus, 0x0C004000, 0x1000, mi_mmio_read, mi_mmio_write, s);
}
