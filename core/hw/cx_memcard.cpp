// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_hw.h"
#include "../system/cx_split.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../common/cx_endian.h"
#include "../common/cx_log.h"

enum
{
    ST_BUSY = 0x80, ST_UNLOCKED = 0x40, ST_ERASE_ERROR = 0x10, ST_PROGRAM_ERROR = 0x08, ST_READY = 0x01,
    CMD_NINTENDO_ID = 0x00, CMD_READ_ARRAY = 0x52, CMD_SET_INTERRUPT = 0x81, CMD_READ_STATUS = 0x83,
    CMD_READ_ID = 0x85, CMD_CLEAR_STATUS = 0x89, CMD_SECTOR_ERASE = 0xF1, CMD_PAGE_PROGRAM = 0xF2,
    CMD_CHIP_ERASE = 0xF4,
    BLOCK = 0x2000,
    CARD_ID = 0xC221,
    MBIT_BYTES = 128 * 1024,
    CARD_MBITS = 16
};

static const u32 READ_RATE = 512 * 1024;
static const u32 WRITE_RATE = 98432;

static void schedule(CxSystem *s, int slot)
{
    CxMemcard *m = &s->exi.card[slot];
    u64 when = m->cmdDoneAt < m->xferDoneAt ? m->cmdDoneAt : m->xferDoneAt;
    if (when == CX_NEVER) cx_sched_cancel(&s->cpu.sched, CX_EV_CARD_A + slot);
    else cx_sched_set(&s->cpu.sched, CX_EV_CARD_A + slot, when);
}

static void changed(CxSystem *s, CxMemcard *m)
{
    m->dirty = 1;
    m->lastChange = s->cpu.cycles;
}

static void checksums(const u8 *p, u32 size, u8 *out)
{
    u16 sum = 0, inv = 0;
    u32 i;
    for (i = 0; i < size; i += 2)
    {
        u16 d = cx_load_be16(p + i);
        sum = (u16)(sum + d);
        inv = (u16)(inv + (u16)(d ^ 0xFFFF));
    }
    if (sum == 0xFFFF) sum = 0;
    if (inv == 0xFFFF) inv = 0;
    cx_store_be16(out, sum);
    cx_store_be16(out + 2, inv);
}

static u64 next_rand(u64 r) { return ((r * 0x41C64E6Dull) + 0x3039ull) >> 16; }

static void format(CxSystem *s, u8 *card, u32 mbits)
{
    const u8 *sram = s->exi.sram;
    u8 *h = card, *bat;
    u64 r, t = (u64)s->rtcBase * 40500000ull;
    int i, b;
    memset(card, 0xFF, (size_t)mbits * MBIT_BYTES);
    r = t;
    for (i = 0; i < 12; i++)
    {
        r = next_rand(r);
        h[i] = (u8)(sram[0x18 + i] + (u32)r);
        r = next_rand(r) & 0x7FFF;
    }
    cx_store_be32(h + 0x0C, (u32)(t >> 32));
    cx_store_be32(h + 0x10, (u32)t);
    memcpy(h + 0x14, sram + 0x0C, 4);
    cx_store_be32(h + 0x18, sram[0x12]);
    cx_store_be32(h + 0x1C, 0);
    cx_store_be16(h + 0x20, 0);
    cx_store_be16(h + 0x22, (u16)mbits);
    cx_store_be16(h + 0x24, 0);
    checksums(h, 0x1FC, h + 0x1FC);
    for (b = 1; b <= 2; b++)
    {
        u8 *d = card + b * BLOCK;
        cx_store_be16(d + 0x1FFA, 0);
        checksums(d, 0x1FFC, d + 0x1FFC);
    }
    for (b = 3; b <= 4; b++)
    {
        bat = card + b * BLOCK;
        memset(bat, 0, BLOCK);
        cx_store_be16(bat + 0x06, (u16)(mbits * 16 - 5));
        cx_store_be16(bat + 0x08, 4);
        checksums(bat + 4, BLOCK - 4, bat);
    }
}

static void set_flash_id(CxSystem *s, int slot)
{
    const u8 *h = s->exi.card[slot].data;
    u8 *sram = s->exi.sram, sum = 0;
    u64 r = ((u64)cx_load_be32(h + 12) << 32) | cx_load_be32(h + 16);
    int i;
    for (i = 0; i < 12; i++)
    {
        r = next_rand(r);
        sram[0x18 + 12 * slot + i] = (u8)(h[i] - (u8)r);
        sum = (u8)(sum + sram[0x18 + 12 * slot + i]);
        r = next_rand(r) & 0x7FFF;
    }
    sram[0x3E + slot] = (u8)(sum ^ 0xFF);
}

int cx_memcard_insert(CxSystem *s, int slot, const char *path)
{
    CxMemcard *m = &s->exi.card[slot];
    u32 size = CARD_MBITS * MBIT_BYTES;
    FILE *f;
    cx_memcard_eject(s, slot);
    m->data = (u8 *)malloc(size);
    if (!m->data) return -1;
    m->size = size;
    m->mbits = CARD_MBITS;
    strncpy(m->path, path, sizeof(m->path) - 1);
    m->path[sizeof(m->path) - 1] = 0;
    f = fopen(path, "rb");
    if (f)
    {
        long len;
        fseek(f, 0, SEEK_END);
        len = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (len >= MBIT_BYTES && len <= 16 * 1024 * 1024 && !(len % MBIT_BYTES))
        {
            if ((u32)len != size)
            {
                u8 *d = (u8 *)realloc(m->data, (size_t)len);
                if (d) m->data = d, m->size = size = (u32)len, m->mbits = size / MBIT_BYTES;
            }
            if (fread(m->data, 1, size, f) != size) format(s, m->data, m->mbits);
        }
        else
            format(s, m->data, m->mbits);
        fclose(f);
        CX_INFO("[card] slot %c: %s (%u blocks)", 'A' + slot, path, m->mbits * 16 - 5);
    }
    else
    {
        format(s, m->data, m->mbits);
        changed(s, m);
        CX_INFO("[card] slot %c: new formatted card %s (%u blocks)", 'A' + slot, path, m->mbits * 16 - 5);
    }
    m->status = ST_BUSY | ST_UNLOCKED | ST_READY;
    m->command = CMD_NINTENDO_ID;
    m->position = 0;
    m->interruptSwitch = m->interruptSet = 0;
    m->cmdDoneAt = m->xferDoneAt = CX_NEVER;
    set_flash_id(s, slot);
    s->exi.ch[slot].status |= 1u << 11;
    return 0;
}

int cx_memcard_flush(CxSystem *s, int slot)
{
    CxMemcard *m = &s->exi.card[slot];
    FILE *f;
    if (!m->data || !m->dirty) return 0;
    f = fopen(m->path, "wb");
    if (!f)
    {
        CX_WARN("[card] cannot write %s", m->path);
        return -1;
    }
    if (fwrite(m->data, 1, m->size, f) != m->size)
    {
        fclose(f);
        CX_WARN("[card] cannot write %s", m->path);
        return -1;
    }
    fclose(f);
    m->dirty = 0;
    CX_INFO("[card] slot %c written to %s", 'A' + slot, m->path);
    return 0;
}

void cx_memcard_eject(CxSystem *s, int slot)
{
    CxMemcard *m = &s->exi.card[slot];
    if (m->data && m->dirty) cx_memcard_flush(s, slot);
    free(m->data);
    m->data = NULL;
    m->size = 0;
}

void cx_memcard_select(CxSystem *s, int slot, int selected)
{
    CxMemcard *m = &s->exi.card[slot];
    if (!m->data) return;
    if (selected)
    {
        m->position = 0;
        return;
    }
    switch (m->command)
    {
    case CMD_SECTOR_ERASE:
        if (m->position > 2)
        {
            u32 a = m->address & (m->size - 1) & ~(BLOCK - 1);
            memset(m->data + a, 0xFF, BLOCK);
            changed(s, m);
            m->status |= ST_BUSY;
            m->status &= ~ST_READY;
            m->cmdDoneAt = s->cpu.cycles + 5000;
            schedule(s, slot);
        }
        break;
    case CMD_CHIP_ERASE:
        if (m->position > 2)
        {
            memset(m->data, 0xFF, m->size);
            changed(s, m);
            m->status &= ~ST_BUSY;
        }
        break;
    case CMD_PAGE_PROGRAM:
        if (m->position >= 5)
        {
            u32 count = m->position - 5, i = 0;
            m->status &= ~ST_BUSY;
            while (count--)
            {
                m->data[m->address & (m->size - 1)] = m->program[i++];
                i &= 127;
                m->address = (m->address & ~0x1FFu) | ((m->address + 1) & 0x1FF);
            }
            changed(s, m);
            m->cmdDoneAt = s->cpu.cycles + 5000;
            schedule(s, slot);
        }
        break;
    }
}

int g_cxCardLog;

int cx_memcard_busy(const CxSystem *s, int slot)
{
    const CxMemcard *m = &s->exi.card[slot];
    return m->data && (m->cmdDoneAt != CX_NEVER || m->xferDoneAt != CX_NEVER);
}

u8 cx_memcard_byte(CxSystem *s, int slot, u8 in)
{
    CxMemcard *m = &s->exi.card[slot];
    u8 out = 0xFF;
    if (!m->data) return 0xFF;
    if (m->position == 0)
    {
        if (g_cxCardLog > 0)
        {
            g_cxCardLog--;
            CX_INFO("[card] %c cmd %02X status %02X addr %08X frame %llu cycle %llu", 'A' + slot, in, m->status, m->address,
                    (unsigned long long)s->frames, (unsigned long long)s->cpu.cycles);
        }
        m->command = in;
        if (in == CMD_CLEAR_STATUS)
        {
            m->status &= ~(ST_PROGRAM_ERROR | ST_ERASE_ERROR);
            m->status |= ST_READY;
            m->interruptSet = 0;
            m->position = 0;
        }
    }
    else
    {
        switch (m->command)
        {
        case CMD_NINTENDO_ID:
            out = m->position == 1 ? 0x80 : (u8)(m->mbits >> (24 - (((m->position - 2) & 3) * 8)));
            break;
        case CMD_READ_ARRAY:
            switch (m->position)
            {
            case 1: m->address = (u32)in << 17; break;
            case 2: m->address |= (u32)in << 9; break;
            case 3: m->address |= (u32)(in & 3) << 7; break;
            case 4: m->address |= in & 0x7F; break;
            }
            if (m->position > 1)
            {
                out = m->data[m->address & (m->size - 1)];
                if (m->position >= 9) m->address = (m->address & ~0x1FFu) | ((m->address + 1) & 0x1FF);
            }
            break;
        case CMD_READ_STATUS:
            out = (u8)m->status;
            break;
        case CMD_READ_ID:
            if (m->position == 1) out = (u8)(CARD_ID >> 8);
            else out = (u8)((m->position & 1) ? CARD_ID : (CARD_ID >> 8));
            break;
        case CMD_SECTOR_ERASE:
            if (m->position == 1) m->address = (u32)in << 17;
            else if (m->position == 2) m->address |= (u32)in << 9;
            break;
        case CMD_SET_INTERRUPT:
            if (m->position == 1) m->interruptSwitch = in;
            break;
        case CMD_CHIP_ERASE:
            break;
        case CMD_PAGE_PROGRAM:
            switch (m->position)
            {
            case 1: m->address = (u32)in << 17; break;
            case 2: m->address |= (u32)in << 9; break;
            case 3: m->address |= (u32)(in & 3) << 7; break;
            case 4: m->address |= in & 0x7F; break;
            }
            if (m->position >= 5) m->program[(m->position - 5) & 0x7F] = in;
            break;
        default:
        {
            static u32 reported;
            if (reported++ < 8) CX_WARN("[card] unknown command %02X", m->command);
            break;
        }
        }
    }
    m->position++;
    return out;
}

void cx_memcard_dma(CxSystem *s, int slot, u32 addr, u32 len, int write)
{
    CxMemcard *m = &s->exi.card[slot];
    u32 i;
    if (!m->data) return;
    for (i = 0; i < len; i++)
    {
        u8 *p = cx_ram(s, addr + i);
        u32 a = (m->address + i) & (m->size - 1);
        if (write) m->data[a] = *p;
        else *p = m->data[a];
    }
    if (write) changed(s, m);
    else
    {
        g_cxCodeSrc = CX_CODE_SRC_EXI;
        cx_bus_code_written(&s->bus, addr, len);
        g_cxCodeSrc = 0;
        if (g_cxSplitOn) cx_split_bulk(s, addr & 0x01FFFFFF, len);
    }
    m->xferDoneAt = s->cpu.cycles + (u64)len * (cx_hz() / (write ? WRITE_RATE : READ_RATE));
    schedule(s, slot);
}

void cx_memcard_event(CxSystem *s, int slot)
{
    CxMemcard *m = &s->exi.card[slot];
    u64 now = s->cpu.cycles;
    if (m->cmdDoneAt <= now)
    {
        m->cmdDoneAt = CX_NEVER;
        m->status |= ST_READY;
        m->status &= ~ST_BUSY;
        m->interruptSet = 1;
    }
    if (m->xferDoneAt <= now)
    {
        m->xferDoneAt = CX_NEVER;
        s->exi.ch[slot].status |= 1u << 3;
    }
    schedule(s, slot);
    cx_exi_update_interrupts(s);
}
