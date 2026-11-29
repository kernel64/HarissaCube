// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_hw.h"

#include <string.h>

enum
{
    AICR_PSTAT = 1u << 0, AICR_AISFR = 1u << 1, AICR_AIINTMSK = 1u << 2, AICR_AIINT = 1u << 3,
    AICR_AIINTVLD = 1u << 4, AICR_SCRESET = 1u << 5, AICR_AIDFR = 1u << 6
};

static void update_interrupts(CxSystem *s)
{
    cx_pi_set_interrupt(s, CX_INT_AI, (s->ai.control & AICR_AIINT) && (s->ai.control & AICR_AIINTMSK));
}

static void set_stream_rate(CxSystem *s)
{
    s->ai.cyclesPerSample = (u32)(cx_hz() / ((s->ai.control & AICR_AISFR) ? 48000 : 32000));
}

void cx_ai_retime(CxSystem *s) { set_stream_rate(s); }

static void catch_up(CxSystem *s)
{
    CxAI *a = &s->ai;
    u64 diff;
    u32 n;
    if (!(a->control & AICR_PSTAT)) return;
    diff = s->cpu.cycles - a->lastCycle;
    n = (u32)(diff / a->cyclesPerSample);
    if (!n) return;
    {
        u32 old = a->sampleCounter + 1;
        a->lastCycle += (u64)n * a->cyclesPerSample;
        a->sampleCounter += n;
        if (a->interruptTiming - old <= a->sampleCounter - old)
        {
            a->control |= AICR_AIINT;
            update_interrupts(s);
        }
    }
}

static void schedule(CxSystem *s)
{
    CxAI *a = &s->ai;
    u64 period;
    if (!(a->control & AICR_PSTAT))
    {
        cx_sched_cancel(&s->cpu.sched, CX_EV_AI);
        return;
    }
    period = (u64)a->cyclesPerSample * (u32)(a->interruptTiming - a->sampleCounter);
    if (period == 0 || period > (u64)a->cyclesPerSample * 4800) period = (u64)a->cyclesPerSample * 4800;
    cx_sched_set(&s->cpu.sched, CX_EV_AI, s->cpu.cycles + period);
}

void cx_ai_reset(CxSystem *s)
{
    memset(&s->ai, 0, sizeof(s->ai));
    s->ai.control = AICR_AISFR;
    set_stream_rate(s);
}

void cx_ai_event(CxSystem *s)
{
    catch_up(s);
    schedule(s);
}

static u32 ai_read(CxSystem *s, u32 off)
{
    CxAI *a = &s->ai;
    switch (off)
    {
    case 0x00: return a->control;
    case 0x04: return a->volume;
    case 0x08:
        if (a->control & AICR_PSTAT) return a->sampleCounter + (u32)((s->cpu.cycles - a->lastCycle) / a->cyclesPerSample);
        return a->sampleCounter;
    case 0x0C: return a->interruptTiming;
    }
    return 0;
}

static void ai_write(CxSystem *s, u32 off, u32 v)
{
    CxAI *a = &s->ai;
    switch (off)
    {
    case 0x00:
    {
        u32 keep = AICR_AIINTMSK | AICR_AIINTVLD | AICR_AISFR | AICR_AIDFR;
        u32 oldPlay = a->control & AICR_PSTAT;
        u32 oldRate = a->control & (1u << 6);
        catch_up(s);
        cx_dsp_audio_catch_up(s);
        a->control = (a->control & ~keep) | (v & keep);
        set_stream_rate(s);
        if ((a->control & (1u << 6)) != oldRate) cx_dsp_audio_rate_changed(s);
        if ((v & AICR_PSTAT) != oldPlay)
        {
            a->control = (a->control & ~AICR_PSTAT) | (v & AICR_PSTAT);
            a->lastCycle = s->cpu.cycles;
        }
        if (v & AICR_AIINT) a->control &= ~AICR_AIINT;
        if (v & AICR_SCRESET)
        {
            a->sampleCounter = 0;
            a->lastCycle = s->cpu.cycles;
        }
        update_interrupts(s);
        schedule(s);
        break;
    }
    case 0x04: a->volume = v; break;
    case 0x08:
        a->sampleCounter = v;
        a->lastCycle = s->cpu.cycles;
        schedule(s);
        break;
    case 0x0C:
        catch_up(s);
        a->interruptTiming = v;
        schedule(s);
        break;
    }
}

static u32 ai_mmio_read(void *ctx, u32 addr, int size)
{
    return cx_mmio32_read((CxSystem *)ctx, addr, size, ai_read);
}

static void ai_mmio_write(void *ctx, u32 addr, u32 value, int size)
{
    cx_mmio32_write((CxSystem *)ctx, addr, value, size, ai_read, ai_write);
}

void cx_ai_map(CxSystem *s)
{
    cx_bus_map_mmio(&s->bus, 0x0C006C00, 0x400, ai_mmio_read, ai_mmio_write, s);
}
