// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_hw.h"

#include <string.h>

#include "../common/cx_log.h"

int g_cxSiLog;

enum
{
    COMCSR_TSTART = 1u << 0, COMCSR_RDSTINTMSK = 1u << 27, COMCSR_RDSTINT = 1u << 28, COMCSR_COMERR = 1u << 29,
    COMCSR_TCINTMSK = 1u << 30, COMCSR_TCINT = 1u << 31,
    SR_WR = 1u << 31
};

static u32 rdst_bit(int ch) { return 0x20000000u >> (ch * 8); }
static u32 norep_bit(int ch) { return 0x08000000u >> (ch * 8); }

static void update_interrupts(CxSystem *s)
{
    CxSI *si = &s->si;
    if (si->status & (rdst_bit(0) | rdst_bit(1) | rdst_bit(2) | rdst_bit(3))) si->comcsr |= COMCSR_RDSTINT;
    else si->comcsr &= ~COMCSR_RDSTINT;
    cx_pi_set_interrupt(s, CX_INT_SI,
                        ((si->comcsr & COMCSR_RDSTINT) && (si->comcsr & COMCSR_RDSTINTMSK)) ||
                            ((si->comcsr & COMCSR_TCINT) && (si->comcsr & COMCSR_TCINTMSK)));
}

void cx_si_reset(CxSystem *s)
{
    memset(&s->si, 0, sizeof(s->si));
    s->si.poll = 492u << 16;
}

u32 cx_si_poll_lines(const CxSystem *s)
{
    u32 x = (s->si.poll >> 16) & 0x3FF;
    return x ? x : 1;
}

static void pad_data(CxSystem *s, int ch, u32 *hi, u32 *lo)
{
    const CxPadState *p = &s->pads[ch];
    u32 mode = s->si.mode[ch];
    *hi = p->stickY | ((u32)p->stickX << 8) | ((u32)(p->buttons | 0x0080) << 16);
    switch (mode)
    {
    case 1:
        *lo = (p->analogB >> 4) | ((p->analogA >> 4) << 4) | ((u32)p->trigR << 8) | ((u32)p->trigL << 16) |
              ((u32)(p->cY >> 4) << 24) | ((u32)(p->cX >> 4) << 28);
        break;
    case 2:
        *lo = p->analogB | ((u32)p->analogA << 8) | ((u32)(p->trigR >> 4) << 16) | ((u32)(p->trigL >> 4) << 20) |
              ((u32)(p->cY >> 4) << 24) | ((u32)(p->cX >> 4) << 28);
        break;
    case 3:
        *lo = p->trigR | ((u32)p->trigL << 8) | ((u32)p->cY << 16) | ((u32)p->cX << 24);
        break;
    case 4:
        *lo = p->analogB | ((u32)p->analogA << 8) | ((u32)p->cY << 16) | ((u32)p->cX << 24);
        break;
    default:
        *lo = (p->analogB >> 4) | ((p->analogA >> 4) << 4) | ((u32)(p->trigR >> 4) << 8) |
              ((u32)(p->trigL >> 4) << 12) | ((u32)p->cY << 16) | ((u32)p->cX << 24);
        break;
    }
}

void cx_si_poll(CxSystem *s)
{
    CxSI *si = &s->si;
    int ch;
    for (ch = 0; ch < 4; ch++)
    {
        u32 errlatch = si->inHi[ch] & 0x40000000u;
        if (s->pads[ch].connected)
        {
            u32 hi, lo;
            pad_data(s, ch, &hi, &lo);
            si->inHi[ch] = (hi & 0x3FFFFFFF) | errlatch;
            si->inLo[ch] = lo;
            si->status |= rdst_bit(ch);
        }
        else
        {
            si->status |= norep_bit(ch);
            si->inHi[ch] = 0x80000000u | 0x40000000u;
        }
    }
    update_interrupts(s);
}

static void run_buffer(CxSystem *s)
{
    CxSI *si = &s->si;
    int ch = (si->comcsr >> 1) & 3, response = -1;
    u8 *b = si->buf, cmd = si->buf[0];
    if (s->pads[ch].connected)
    {
        switch (b[0])
        {
        case 0x00:
        case 0xFF:
            b[0] = 0x09;
            b[1] = 0x00;
            b[2] = 0x00;
            response = 3;
            break;
        case 0x40:
        {
            u32 hi, lo;
            pad_data(s, ch, &hi, &lo);
            cx_store_be32(b, hi);
            cx_store_be32(b + 4, lo);
            response = 8;
            break;
        }
        case 0x41:
        case 0x42:
            memset(b, 0, 10);
            b[2] = b[3] = b[4] = b[5] = 0x80;
            response = 10;
            break;
        case 0x1D:
            response = 0;
            break;
        default:
            CX_WARN("[si] unknown command %02X on channel %d", b[0], ch);
            response = 0;
            break;
        }
    }
    si->comcsr &= ~COMCSR_TSTART;
    if (g_cxSiLog > 0)
    {
        g_cxSiLog--;
        CX_INFO("[si] frame %llu channel %d command %02X -> %d bytes, poll %08X", (unsigned long long)s->frames, ch, cmd,
                response, si->poll);
    }
    if (response < 0)
    {
        si->comcsr |= COMCSR_COMERR;
        si->status |= norep_bit(ch);
    }
    else
        si->comcsr &= ~COMCSR_COMERR;
    si->comcsr |= COMCSR_TCINT;
    update_interrupts(s);
}

void cx_si_event(CxSystem *s)
{
    if (s->si.comcsr & COMCSR_TSTART) run_buffer(s);
}

static u32 si_read(CxSystem *s, u32 off)
{
    CxSI *si = &s->si;
    if (off >= 0x80) return cx_load_be32(si->buf + (off - 0x80));
    if (off < 0x30)
    {
        int ch = off / 12;
        switch (off % 12)
        {
        case 0: return si->out[ch];
        case 4:
            si->status &= ~rdst_bit(ch);
            update_interrupts(s);
            return si->inHi[ch];
        default:
            si->status &= ~rdst_bit(ch);
            update_interrupts(s);
            return si->inLo[ch];
        }
    }
    switch (off)
    {
    case 0x30: return si->poll;
    case 0x34: return si->comcsr;
    case 0x38: return si->status;
    case 0x3C: return si->exiClock;
    }
    return 0;
}

static void si_write(CxSystem *s, u32 off, u32 v)
{
    CxSI *si = &s->si;
    if (off >= 0x80)
    {
        cx_store_be32(si->buf + (off - 0x80), v);
        return;
    }
    if (off < 0x30)
    {
        int ch = off / 12;
        switch (off % 12)
        {
        case 0: si->out[ch] = v; break;
        case 4: si->inHi[ch] = v; break;
        default: si->inLo[ch] = v; break;
        }
        return;
    }
    switch (off)
    {
    case 0x30:
        if (g_cxSiLog && ((v ^ si->poll) & 0xF0))
            CX_INFO("[si] frame %llu polling %X (channels 1-4 = bits 8,4,2,1)", (unsigned long long)s->frames, (v >> 4) & 0xF);
        si->poll = v;
        break;
    case 0x34:
    {
        u32 keep = 0x06 | (0x7F << 8) | (0x7F << 16) | COMCSR_RDSTINTMSK | COMCSR_TCINTMSK;
        si->comcsr = (si->comcsr & ~keep) | (v & keep);
        if (v & COMCSR_RDSTINT) si->comcsr &= ~COMCSR_RDSTINT;
        if (v & COMCSR_TCINT) si->comcsr &= ~COMCSR_TCINT;
        if (v & COMCSR_TSTART)
        {
            si->comcsr |= COMCSR_TSTART;
            cx_sched_set(&s->cpu.sched, CX_EV_SI, s->cpu.cycles + 30000);
        }
        update_interrupts(s);
        break;
    }
    case 0x38:
    {
        u32 errs = 0x0F0F0F0Fu & v;
        si->status &= ~errs;
        if (v & SR_WR)
        {
            int ch;
            for (ch = 0; ch < 4; ch++)
            {
                u32 cmd = si->out[ch];
                if (((cmd >> 16) & 0xFF) == 0x40)
                {
                    si->rumble[ch] = (u8)((cmd & 0xFF) == 1);
                    if (!(si->poll & (0x80u >> ch))) si->mode[ch] = (u8)((cmd >> 8) & 7);
                }
            }
            si->status &= ~(SR_WR | 0x10101010u);
        }
        break;
    }
    case 0x3C: si->exiClock = v; break;
    }
}

static u32 si_mmio_read(void *ctx, u32 addr, int size)
{
    return cx_mmio32_read((CxSystem *)ctx, addr, size, si_read);
}

static void si_mmio_write(void *ctx, u32 addr, u32 value, int size)
{
    cx_mmio32_write((CxSystem *)ctx, addr, value, size, si_read, si_write);
}

void cx_si_map(CxSystem *s)
{
    cx_bus_map_mmio(&s->bus, 0x0C006400, 0x400, si_mmio_read, si_mmio_write, s);
}
