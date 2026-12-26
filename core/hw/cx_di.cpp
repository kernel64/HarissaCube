// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_hw.h"

#include <string.h>

#include "../common/cx_log.h"
#include "../jit/cx_jit.h"
#include "../disc/cx_disc.h"
#include "cx_dvd_model.h"

enum
{
    SR_BREAK = 1u << 0, SR_DEINTMASK = 1u << 1, SR_DEINT = 1u << 2, SR_TCINTMASK = 1u << 3, SR_TCINT = 1u << 4,
    SR_BRKINTMASK = 1u << 5, SR_BRKINT = 1u << 6,
    CVR_CVR = 1u << 0, CVR_INTMASK = 1u << 1, CVR_INT = 1u << 2,
    CR_TSTART = 1u << 0
};

enum { DRIVE_READY = 0, DRIVE_READY_NO_READS = 1, DRIVE_COVER_OPENED = 2, DRIVE_DISC_CHANGED = 3, DRIVE_MOTOR_STOPPED = 5,
       DRIVE_ID_NOT_READ = 6 };

#define US ((u32)(cx_hz() / 1000000))

static void update_interrupts(CxSystem *s)
{
    CxDI *d = &s->di;
    int on = ((d->sr & SR_DEINT) && (d->sr & SR_DEINTMASK)) || ((d->sr & SR_TCINT) && (d->sr & SR_TCINTMASK)) ||
             ((d->sr & SR_BRKINT) && (d->sr & SR_BRKINTMASK)) || ((d->cvr & CVR_INT) && (d->cvr & CVR_INTMASK));
    cx_pi_set_interrupt(s, CX_INT_DI, on);
}

CxDiscStat g_cxDiscStat;
int g_cxDiSmallReads = 1;
static u64 s_readEnd;
static int s_readInFlight;

void cx_di_reset(CxSystem *s)
{
    CxDI *d = &s->di;
    memset(d, 0, sizeof(*d));
    s_readInFlight = 0;
    s_readEnd = 0;
    memset(&g_cxDiscStat, 0, sizeof(g_cxDiscStat));
    g_cxDiscHostTicks = g_cxDiscHostBytes = g_cxDiscHostCalls = 0;
    d->cvr = 0;
    d->cfg = 1;
    d->driveState = DRIVE_ID_NOT_READ;
    cx_dvd_model_reset();
}

int g_cxDiLog;

static int read_ok(CxSystem *s)
{
    CxDI *d = &s->di;
    if (!s->disc) { d->error = 0x023A00; return 0; }
    if (d->driveState == DRIVE_DISC_CHANGED) { d->error = 0x062800; return 0; }
    if (d->driveState == DRIVE_MOTOR_STOPPED) { d->error = 0x020400; return 0; }
    if (d->driveState == DRIVE_ID_NOT_READ) { d->error = 0x020401; return 0; }
    return 1;
}

int g_cxDiscAuto = 1;
static char s_discPath[CX_DISC_MAX][160];
static CxDisc *s_discOpen[CX_DISC_MAX];
static int s_discCount, s_discIndex;
static int s_stage;
static int s_stageTarget;
static u64 s_stageAt;

static void cover_event(CxSystem *s, int open)
{
    CxDI *d = &s->di;
    d->cvr = (d->cvr & ~CVR_CVR) | (open ? CVR_CVR : 0) | CVR_INT;
    update_interrupts(s);
}

static void reset_drive(CxSystem *s, int spinup)
{
    CxDI *d = &s->di;
    d->stream = 0;
    d->stopAtTrackEnd = 0;
    d->audioPos = d->curStart = d->nextStart = 0;
    d->curLength = d->nextLength = 0;
    d->dtkEnabled = 0;
    d->driveState = !s->disc ? DRIVE_COVER_OPENED : spinup ? DRIVE_ID_NOT_READ : DRIVE_DISC_CHANGED;
    d->error = 0;
}

static CxDisc *disc_at(int index)
{
    char err[128];
    if (index < 0 || index >= s_discCount) return NULL;
    if (!s_discOpen[index])
    {
        s_discOpen[index] = cx_disc_open(s_discPath[index], err, sizeof(err));
        if (!s_discOpen[index]) CX_ERROR("[di] disc %d: %s: %s", index + 1, s_discPath[index], err);
    }
    return s_discOpen[index];
}

void cx_di_discs_free(CxSystem *s)
{
    int k;
    for (k = 0; k < CX_DISC_MAX; k++)
    {
        if (s_discOpen[k] && s_discOpen[k] != s->disc) cx_disc_close(s_discOpen[k]);
        s_discOpen[k] = NULL;
    }
    s_discCount = s_discIndex = s_stage = 0;
}

void cx_di_set_discs(CxSystem *s, const char *const *paths, int count, int current, CxDisc *booted)
{
    int k;
    cx_di_discs_free(s);
    if (count <= 1 || count > CX_DISC_MAX || current < 0 || current >= count) return;
    for (k = 0; k < count; k++)
    {
        strncpy(s_discPath[k], paths[k], sizeof(s_discPath[k]) - 1);
        s_discPath[k][sizeof(s_discPath[k]) - 1] = 0;
    }
    s_discCount = count;
    s_discIndex = current;
    s_discOpen[current] = booted;
    CX_INFO("[di] a game on %d discs: disc %d in the drive%s", count, current + 1, g_cxDiscAuto ? ", changed by itself when the game asks" : "");
}

int cx_di_disc_count(void) { return s_discCount; }
int cx_di_disc_index(void) { return s_stage == 1 ? s_stageTarget : s_discIndex; }

int cx_di_change_disc(CxSystem *s, int index)
{
    if (s_discCount < 2 || s_stage == 1) return -1;
    if (index < 0) index = (s_discIndex + 1) % s_discCount;
    if (index >= s_discCount || !disc_at(index)) return -1;
    CX_INFO("[di] disc change: disc %d out, disc %d in one second", s_discIndex + 1, index + 1);
    s->disc = NULL;
    reset_drive(s, 0);
    cover_event(s, 1);
    s_stage = 1;
    s_stageTarget = index;
    s_stageAt = s->cpu.cycles + cx_hz();
    return 0;
}

int cx_di_put_disc(CxSystem *s, int index)
{
    CxDisc *d = disc_at(index);
    if (!d) return -1;
    s->disc = d;
    s_discIndex = index;
    s_stage = 0;
    if (s->di.cvr & CVR_CVR)
    {
        reset_drive(s, 0);
        cover_event(s, 0);
    }
    return 0;
}

void cx_di_tick(CxSystem *s)
{
    if (!s_stage || s->cpu.cycles < s_stageAt) return;
    if (s_stage == 3)
    {
        s_stage = 0;
        cx_di_change_disc(s, -1);
        return;
    }
    s_stage = 0;
    s->disc = s_discOpen[s_stageTarget];
    s_discIndex = s_stageTarget;
    reset_drive(s, 0);
    cover_event(s, 0);
    CX_INFO("[di] disc %d in the drive", s_discIndex + 1);
}

void cx_di_pi_reset(CxSystem *s)
{
    if (s_discCount > 1) reset_drive(s, 1);
}

static u64 skipped_cycles(CxSystem *s)
{
    const CxJit *j = s->jit;
    if (!j) return 0;
    return j->stats.idleCycles + j->stats.pollCycles + j->stats.waitCycles + j->stats.yieldCycles;
}

void cx_discstat_begin(CxSystem *s, u32 bytes)
{
    CxDiscStat *st = &g_cxDiscStat;
    st->reads++;
    st->bytes += bytes;
    if (st->active++ == 0)
    {
        st->start = s->cpu.cycles;
        st->snap = skipped_cycles(s);
    }
}

void cx_discstat_end(CxSystem *s)
{
    CxDiscStat *st = &g_cxDiscStat;
    u64 sk;
    if (st->active <= 0 || --st->active) return;
    sk = skipped_cycles(s);
    if (s->cpu.cycles >= st->start) st->flight += s->cpu.cycles - st->start;
    if (sk >= st->snap) st->idle += sk - st->snap;
}

static void finish_in(CxSystem *s, u32 interruptBit, u64 cycles)
{
    s->di.pendingInt = interruptBit;
    cx_sched_set(&s->cpu.sched, CX_EV_DI, s->cpu.cycles + cycles);
}

static void execute(CxSystem *s)
{
    CxDI *d = &s->di;
    u32 op = d->cmd[0] >> 24, interrupt = SR_TCINT;
    u64 delay = 300 * US;
    if (g_cxDiLog > 0)
    {
        g_cxDiLog--;
        CX_INFO("[di] command %08X %08X %08X -> %08X, %u bytes (pc %08X, lr %08X)", d->cmd[0], d->cmd[1], d->cmd[2],
                d->mar, d->length, s->cpu.pc, s->cpu.lr);
    }
    else
        CX_DEBUG("[di] command %08X %08X %08X -> %08X, %u bytes (pc %08X)", d->cmd[0], d->cmd[1], d->cmd[2], d->mar,
                 d->length, s->cpu.pc);
    if (op != 0xE0) d->error = 0;
    switch (op)
    {
    case 0x12:
        cx_store_be32(cx_ram(s, d->mar), 0x00000002);
        cx_store_be32(cx_ram(s, d->mar + 4), 0x20060526);
        cx_store_be32(cx_ram(s, d->mar + 8), 0x41000000);
        break;
    case 0xA8:
    {
        u32 sub = d->cmd[0] & 0xFF;
        u64 off = sub == 0x40 ? 0 : (u64)d->cmd[1] << 2;
        u32 len = sub == 0x40 ? 0x20 : d->cmd[2];
        if (sub != 0x00 && sub != 0x40)
        {
            CX_WARN("[di] unknown read subcommand %08X", d->cmd[0]);
            break;
        }
        if (sub == 0x40 && d->driveState == DRIVE_ID_NOT_READ) d->driveState = DRIVE_READY_NO_READS;
        else if (d->driveState == DRIVE_READY_NO_READS) d->driveState = DRIVE_READY;
        if (!read_ok(s))
        {
            interrupt = SR_DEINT;
            break;
        }
        if (len > d->length) len = d->length;
        if (off + len > cx_disc_size(s->disc) || cx_di_read_to_ram(s, off, d->mar & 0x03FFFFE0, len))
        {
            d->error = 0x052100;
            interrupt = SR_DEINT;
            break;
        }
        d->reads++;
        if (g_cxDiscSpeed) delay = cx_dvd_model_read(s->cpu.cycles, cx_hz(), off, len, 0, 0);
        else
        {
            u32 rate = g_cxDiSmallReads && len <= 8192 && off == s_readEnd ? 32 : 3;
            delay = 600 * US + (u64)len * cx_hz() / (rate * 1024 * 1024);
        }
        s_readEnd = off + len;
        if (!s_readInFlight)
        {
            s_readInFlight = 1;
            cx_discstat_begin(s, len);
        }
        break;
    }
    case 0xAB:
        break;
    case 0xE0:
    {
        u32 state = d->driveState == DRIVE_READY ? 0 : (u32)d->driveState - 1;
        d->imm = (state << 24) | d->error;
        d->error = 0;
        break;
    }
    case 0xE1:
        if (!read_ok(s))
        {
            interrupt = SR_DEINT;
            break;
        }
        if (((d->cmd[0] >> 16) & 0xFF) == 0)
        {
            u64 offset = (u64)d->cmd[1] << 2;
            u32 length = d->cmd[2];
            CX_INFO("[di] audio stream at %llX, %u bytes", (unsigned long long)offset, length);
            if (!offset && !length)
                d->stopAtTrackEnd = 1;
            else if (!d->stopAtTrackEnd)
            {
                d->nextStart = offset;
                d->nextLength = length;
                if (!d->stream)
                {
                    d->curStart = offset;
                    d->curLength = length;
                    d->audioPos = offset;
                    memset(d->hist, 0, sizeof(d->hist));
                    d->pcmPos = 28;
                    d->stream = 1;
                }
            }
        }
        else if (((d->cmd[0] >> 16) & 0xFF) == 1)
        {
            d->stopAtTrackEnd = 0;
            d->stream = 0;
        }
        break;
    case 0xE2:
        if (!read_ok(s))
        {
            interrupt = SR_DEINT;
            break;
        }
        switch ((d->cmd[0] >> 16) & 0xFF)
        {
        case 0: d->imm = d->stream ? 1 : 0; break;
        case 1: d->imm = (u32)((d->audioPos & ~0x7FFFull) >> 2); break;
        case 2: d->imm = (u32)(d->curStart >> 2); break;
        case 3: d->imm = d->curLength; break;
        default: d->imm = 0; break;
        }
        break;
    case 0xE3:
        if (d->driveState == DRIVE_READY || d->driveState == DRIVE_READY_NO_READS || d->driveState == DRIVE_ID_NOT_READ)
            d->driveState = DRIVE_MOTOR_STOPPED;
        if (g_cxDiscAuto && s_discCount > 1 && !s_stage)
        {
            CX_INFO("[di] the drive's motor stopped: changing discs by itself");
            s_stage = 3;
            s_stageAt = s->cpu.cycles + cx_hz() / 2;
        }
        break;
    case 0xE4:
        if (!read_ok(s)) interrupt = SR_DEINT;
        else
        {
            d->dtkEnabled = (d->cmd[0] >> 16) & 1;
            CX_INFO("[di] audio streaming %s", d->dtkEnabled ? "enabled" : "disabled");
        }
        break;
    default:
        CX_WARN("[di] unknown command %08X %08X %08X", d->cmd[0], d->cmd[1], d->cmd[2]);
        d->error = 0x052000;
        interrupt = SR_DEINT;
        break;
    }
    finish_in(s, interrupt, delay);
}

void cx_di_event(CxSystem *s)
{
    CxDI *d = &s->di;
    if (s_readInFlight)
    {
        s_readInFlight = 0;
        cx_discstat_end(s);
    }
    if (!d->pendingInt) return;
    if (d->pendingInt == SR_TCINT)
    {
        d->mar += d->length;
        d->length = 0;
    }
    if (d->cr & CR_TSTART)
    {
        d->cr &= ~CR_TSTART;
        d->sr |= d->pendingInt;
        update_interrupts(s);
    }
    d->pendingInt = 0;
}

static u32 di_read(CxSystem *s, u32 off)
{
    CxDI *d = &s->di;
    switch (off)
    {
    case 0x00: return d->sr;
    case 0x04: return d->cvr;
    case 0x08: return d->cmd[0];
    case 0x0C: return d->cmd[1];
    case 0x10: return d->cmd[2];
    case 0x14: return d->mar;
    case 0x18: return d->length;
    case 0x1C: return d->cr;
    case 0x20: return d->imm;
    case 0x24: return d->cfg;
    }
    return 0;
}

static void di_write(CxSystem *s, u32 off, u32 v)
{
    CxDI *d = &s->di;
    switch (off)
    {
    case 0x00:
        d->sr = (d->sr & ~(SR_DEINTMASK | SR_TCINTMASK | SR_BRKINTMASK | SR_BREAK)) |
                (v & (SR_DEINTMASK | SR_TCINTMASK | SR_BRKINTMASK | SR_BREAK));
        if (v & SR_DEINT) d->sr &= ~SR_DEINT;
        if (v & SR_TCINT) d->sr &= ~SR_TCINT;
        if (v & SR_BRKINT) d->sr &= ~SR_BRKINT;
        update_interrupts(s);
        break;
    case 0x04:
        d->cvr = (d->cvr & ~CVR_INTMASK) | (v & CVR_INTMASK);
        if (v & CVR_INT) d->cvr &= ~CVR_INT;
        update_interrupts(s);
        break;
    case 0x08: d->cmd[0] = v; break;
    case 0x0C: d->cmd[1] = v; break;
    case 0x10: d->cmd[2] = v; break;
    case 0x14: d->mar = v & 0x03FFFFE0; break;
    case 0x18: d->length = v & ~0x1Fu; break;
    case 0x1C:
        d->cr = v & 7;
        if (v & CR_TSTART) execute(s);
        break;
    case 0x20: d->imm = v; break;
    }
}

static u32 di_mmio_read(void *ctx, u32 addr, int size)
{
    return cx_mmio32_read((CxSystem *)ctx, addr, size, di_read);
}

static void di_mmio_write(void *ctx, u32 addr, u32 value, int size)
{
    cx_mmio32_write((CxSystem *)ctx, addr, value, size, di_read, di_write);
}

void cx_di_map(CxSystem *s)
{
    cx_bus_map_mmio(&s->bus, 0x0C006000, 0x400, di_mmio_read, di_mmio_write, s);
}

static s16 adp_sample(s32 bits, s32 q, s32 *h1, s32 *h2)
{
    s32 hist = 0, cur;
    switch (q >> 4)
    {
    case 1: hist = *h1 * 0x3C; break;
    case 2: hist = *h1 * 0x73 - *h2 * 0x34; break;
    case 3: hist = *h1 * 0x62 - *h2 * 0x37; break;
    }
    hist = (hist + 0x20) >> 6;
    if (hist < -0x200000) hist = -0x200000;
    if (hist > 0x1FFFFF) hist = 0x1FFFFF;
    cur = (((s16)(bits << 12) >> (q & 0xF)) << 6) + hist;
    *h2 = *h1;
    *h1 = cur;
    cur >>= 6;
    return (s16)(cur < -0x8000 ? -0x8000 : cur > 0x7FFF ? 0x7FFF : cur);
}

static int next_block(CxSystem *s)
{
    CxDI *d = &s->di;
    u8 b[32];
    int i;
    if (!d->stream || !(s->ai.control & 1) || !s->disc) return 0;
    if (d->audioPos >= d->curStart + d->curLength)
    {
        d->audioPos = d->nextStart;
        d->curStart = d->nextStart;
        d->curLength = d->nextLength;
        if (d->stopAtTrackEnd)
        {
            d->stopAtTrackEnd = 0;
            d->stream = 0;
            return 0;
        }
        memset(d->hist, 0, sizeof(d->hist));
    }
    if (cx_disc_read(s->disc, d->audioPos, b, 32)) memset(b, 0, 32);
    d->audioPos += 32;
    for (i = 0; i < 28; i++)
    {
        d->pcm[2 * i] = adp_sample(b[4 + i] & 0xF, b[0], &d->hist[0], &d->hist[1]);
        d->pcm[2 * i + 1] = adp_sample(b[4 + i] >> 4, b[1], &d->hist[2], &d->hist[3]);
    }
    d->pcmPos = 0;
    return 1;
}

void cx_di_stream_mix(CxSystem *s, s32 *lr, u32 n, u32 outRate)
{
    CxDI *d = &s->di;
    u32 rate = (s->ai.control & 2) ? 48000 : 32000, step = (u32)(((u64)rate << 16) / outRate), i;
    s32 vl = s->ai.volume & 0xFF, vr = (s->ai.volume >> 8) & 0xFF;
    if (!d->stream) return;
    for (i = 0; i < n; i++)
    {
        if (d->pcmPos >= 28 && !next_block(s)) return;
        lr[2 * i] += d->pcm[2 * d->pcmPos] * vl / 255;
        lr[2 * i + 1] += d->pcm[2 * d->pcmPos + 1] * vr / 255;
        d->frac += step;
        d->pcmPos += d->frac >> 16;
        d->frac &= 0xFFFF;
    }
}
