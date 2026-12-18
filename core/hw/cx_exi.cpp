// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_hw.h"
#include "../system/cx_split.h"

#include <string.h>

#include "../common/cx_log.h"

enum
{
    ST_EXIINTMASK = 1u << 0, ST_EXIINT = 1u << 1, ST_TCINTMASK = 1u << 2, ST_TCINT = 1u << 3,
    ST_CS_SHIFT = 7, ST_CS_MASK = 7u << 7, ST_EXTINTMASK = 1u << 10, ST_EXTINT = 1u << 11, ST_EXT = 1u << 12,
    ST_ROMDIS = 1u << 13,
    CR_TSTART = 1u << 0, CR_DMA = 1u << 1
};

static const char s_iplNtsc[] = "(C) 1999-2001 Nintendo.  All rights reserved.(C) 1999 ArtX Inc.  All rights reserved.";
static const char s_iplPal[] =
    "(C) 1999-2001 Nintendo.  All rights reserved.(C) 1999 ArtX Inc.  All rights reserved.PAL  Revision 1.0  ";

static void sram_checksums(u8 *sram)
{
    u16 sum = 0, inv = 0;
    int i;
    for (i = 0x10; i < 0x18; i += 2)
    {
        u16 v = cx_load_be16(sram + i);
        sum = (u16)(sum + v);
        inv = (u16)(inv + (u16)~v);
    }
    cx_store_be16(sram + 4, sum);
    cx_store_be16(sram + 6, inv);
}

void cx_exi_reset(CxSystem *s)
{
    CxEXI *e = &s->exi;
    u8 *rom = e->rom;
    CxMemcard cards[2];
    memcpy(cards, e->card, sizeof(cards));
    memset(e, 0, sizeof(*e));
    e->rom = rom;
    memcpy(e->card, cards, sizeof(cards));
    e->ch[0].status = ST_EXTINT;
    e->ch[1].status = ST_EXTINT | (1u << ST_CS_SHIFT);
    if (rom)
    {
        memset(rom, 0, 0x100);
        if (s->ntsc) memcpy(rom, s_iplNtsc, sizeof(s_iplNtsc));
        else memcpy(rom, s_iplPal, sizeof(s_iplPal));
    }
    e->sram[0x17] = 0x20 | 0x08 | 0x04;
    memcpy(e->sram + 0x18, "DOLPHINSLOTA", 12);
    memcpy(e->sram + 0x24, "DOLPHINSLOTB", 12);
    e->sram[0x3E] = 0x6E;
    e->sram[0x3F] = 0x6D;
    sram_checksums(e->sram);
}

static void update_interrupts(CxSystem *s)
{
    int i, on = 0;
    for (i = 0; i < 3; i++)
    {
        u32 st;
        if (i < 2 && s->exi.card[i].data && s->exi.card[i].interruptSwitch && s->exi.card[i].interruptSet)
            s->exi.ch[i].status |= ST_EXIINT;
        st = s->exi.ch[i].status;
        if (((st & ST_EXIINT) && (st & ST_EXIINTMASK)) || ((st & ST_TCINT) && (st & ST_TCINTMASK)) ||
            ((st & ST_EXTINT) && (st & ST_EXTINTMASK)))
            on = 1;
    }
    cx_pi_set_interrupt(s, CX_INT_EXI, on);
}

void cx_exi_update_interrupts(CxSystem *s) { update_interrupts(s); }

static u32 rtc_seconds(CxSystem *s)
{
    return s->rtcBase + (u32)(s->cpu.cycles / cx_hz());
}

static u8 ipl_byte(CxSystem *s, u8 in)
{
    CxEXI *e = &s->exi;
    if (e->iplCommandBytes < 4)
    {
        e->iplCommand = (e->iplCommand << 8) | in;
        if (++e->iplCommandBytes == 4)
        {
            cx_store_be32(e->sram, rtc_seconds(s));
            if (g_cxCardLog > 0)
            {
                g_cxCardLog--;
                CX_INFO("[ipl] cmd %08X pc %08X frame %llu", e->iplCommand, s->cpu.pc, (unsigned long long)s->frames);
            }
        }
        return 0xFF;
    }
    {
        int write = (e->iplCommand >> 31) & 1;
        u32 addr = (e->iplCommand >> 6) & 0x1FFFFFF;
        if (addr < 0x200000)
        {
            if (!write)
            {
                u32 a = (addr + e->iplCursor++) % 0x200000;
                return e->rom ? e->rom[a] : 0;
            }
        }
        else if (addr >= 0x800000 && addr < 0x800044)
        {
            u32 a = (addr - 0x800000 + e->iplCursor++) % 0x44;
            if (write) e->sram[a] = in;
            else return e->sram[a];
        }
        else if (addr >= 0x800400 && addr < 0x800450)
        {
            if (addr == 0x800400)
            {
                if (!write) return 0;
                if (in == '\r' || in == '\n' || e->uartLen >= sizeof(e->uart) - 1)
                {
                    if (e->uartLen)
                    {
                        e->uart[e->uartLen] = 0;
                        CX_INFO("[os] %s", e->uart);
                        e->uartLen = 0;
                    }
                }
                else if (in)
                    e->uart[e->uartLen++] = (char)in;
            }
        }
    }
    return 0;
}

static int device_present(int ch, u32 cs)
{
    return ch == 0 && cs == 2;
}

u64 g_cxExiXfers[3][8][2];

static void transfer(CxSystem *s, int ch)
{
    CxEXIChannel *c = &s->exi.ch[ch];
    u32 cs = (c->status & ST_CS_MASK) >> ST_CS_SHIFT;
    u32 rw = (c->control >> 2) & 3;
    int ipl = device_present(ch, cs);
    g_cxExiXfers[ch][cs & 7][(c->control & CR_DMA) ? 1 : 0]++;
    if (ch < 2 && cs == 1 && s->exi.card[ch].data)
    {
        if (!(c->control & CR_DMA))
        {
            u32 n = ((c->control >> 4) & 3) + 1, i, out = 0;
            for (i = 0; i < n; i++)
            {
                u8 b = rw == 0 ? 0 : (u8)(c->imm >> (24 - 8 * i));
                u8 r = cx_memcard_byte(s, ch, b);
                if (rw != 1) out |= (u32)r << (24 - 8 * i);
            }
            if (rw != 1) c->imm = out;
        }
        else if (rw == 0 || rw == 1)
            cx_memcard_dma(s, ch, c->dmaAddr & (g_cxWii ? 0x1FFFFFE0u : 0x01FFFFE0u), c->dmaLen & ~31u, rw == 1);
        c->control &= ~CR_TSTART;
        return;
    }
    if (!(c->control & CR_DMA))
    {
        u32 n = ((c->control >> 4) & 3) + 1, i, out = 0;
        for (i = 0; i < n; i++)
        {
            u8 b = rw == 0 ? 0 : (u8)(c->imm >> (24 - 8 * i));
            u8 r = ipl ? ipl_byte(s, b) : 0;
            if (rw != 1) out |= (u32)r << (24 - 8 * i);
        }
        if (rw != 1) c->imm = out;
    }
    else
    {
        u32 i, addr = c->dmaAddr & (g_cxWii ? 0x1FFFFFE0u : 0x01FFFFE0u), len = c->dmaLen & ~31u;
        if (rw == 0)
        {
            g_cxCodeSrc = CX_CODE_SRC_EXI;
            cx_bus_code_written(&s->bus, addr, len);
            g_cxCodeSrc = 0;
        }
        for (i = 0; i < len; i++)
        {
            u8 *p = cx_ram(s, addr + i);
            if (rw == 0) *p = ipl ? ipl_byte(s, 0) : 0;
            else if (ipl) ipl_byte(s, *p);
        }
        if (rw == 0) cx_bus_mark(&s->bus, addr, len);
        if (rw == 0 && g_cxSplitOn) cx_split_bulk(s, addr, len);
    }
    c->control &= ~CR_TSTART;
    c->status |= ST_TCINT;
    update_interrupts(s);
}

static u32 exi_read(CxSystem *s, u32 off)
{
    int ch = off / 0x14;
    CxEXIChannel *c;
    if (ch > 2) return 0;
    c = &s->exi.ch[ch];
    switch (off % 0x14)
    {
    case 0x00:
        if (ch < 2 && s->exi.card[ch].data) return c->status | ST_EXT;
        return c->status & ~ST_EXT;
    case 0x04: return c->dmaAddr;
    case 0x08: return c->dmaLen;
    case 0x0C: return c->control;
    default: return c->imm;
    }
}

static void exi_write(CxSystem *s, u32 off, u32 v)
{
    int ch = off / 0x14;
    CxEXIChannel *c;
    if (ch > 2) return;
    c = &s->exi.ch[ch];
    switch (off % 0x14)
    {
    case 0x00:
    {
        u32 keep = ST_EXIINTMASK | ST_TCINTMASK | (7u << 4) | ST_CS_MASK;
        u32 oldCs = c->status & ST_CS_MASK;
        if (ch != 2) keep |= ST_EXTINTMASK;
        if (ch == 0) keep |= ST_ROMDIS;
        c->status = (c->status & ~keep) | (v & keep);
        if (v & ST_EXIINT) c->status &= ~ST_EXIINT;
        if (v & ST_TCINT) c->status &= ~ST_TCINT;
        if ((v & ST_EXTINT) && ch != 2) c->status &= ~ST_EXTINT;
        if (ch < 2 && ((oldCs >> ST_CS_SHIFT) & 1) != (((v & ST_CS_MASK) >> ST_CS_SHIFT) & 1))
            cx_memcard_select(s, ch, ((v & ST_CS_MASK) >> ST_CS_SHIFT) & 1);
        if (ch == 0 && ((v & ST_CS_MASK) >> ST_CS_SHIFT) == 2 && (oldCs >> ST_CS_SHIFT) != 2)
        {
            s->exi.iplCommand = 0;
            s->exi.iplCommandBytes = 0;
            s->exi.iplCursor = 0;
        }
        update_interrupts(s);
        break;
    }
    case 0x04: c->dmaAddr = v; break;
    case 0x08: c->dmaLen = v; break;
    case 0x0C:
        c->control = v;
        if (v & CR_TSTART) transfer(s, ch);
        break;
    default: c->imm = v; break;
    }
}

static u32 exi_mmio_read(void *ctx, u32 addr, int size)
{
    return cx_mmio32_read((CxSystem *)ctx, addr, size, exi_read);
}

static void exi_mmio_write(void *ctx, u32 addr, u32 value, int size)
{
    cx_mmio32_write((CxSystem *)ctx, addr, value, size, exi_read, exi_write);
}

void cx_exi_map(CxSystem *s)
{
    cx_bus_map_mmio(&s->bus, 0x0C006800, 0x400, exi_mmio_read, exi_mmio_write, s);
}
