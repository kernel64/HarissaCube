// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_hw.h"

#include <string.h>

#include "../common/cx_log.h"
#include "../wii/cx_wii.h"
#include "../system/cx_profile.h"
#include "../common/cx_endian.h"
#include "../gx/cx_gx.h"
#include "../system/cx_diag.h"
#include <stdio.h>
#if !defined(_MSC_VER)
#define _snprintf snprintf
#endif

enum
{
    VTR = 0x00 / 2, DCR = 0x02 / 2, HTR0_HI = 0x04 / 2, HTR0_LO = 0x06 / 2, VTO_HI = 0x0C / 2, VTO_LO = 0x0E / 2,
    VTE_HI = 0x10 / 2, VTE_LO = 0x12 / 2, TFBL_HI = 0x1C / 2, TFBL_LO = 0x1E / 2, BFBL_HI = 0x24 / 2,
    BFBL_LO = 0x26 / 2, DPV = 0x2C / 2, DPH = 0x2E / 2, DI0_HI = 0x30 / 2, CLOCK = 0x6C / 2, DTV = 0x6E / 2
};

static u32 equ(const CxVI *v) { return v->regs[VTR] & 0xF; }
static u32 acv(const CxVI *v) { return (v->regs[VTR] >> 4) & 0x3FF; }
static u32 hlw(const CxVI *v) { return v->regs[HTR0_LO] & 0x3FF; }
static u32 prb_odd(const CxVI *v) { return v->regs[VTO_LO] & 0x3FF; }
static u32 psb_odd(const CxVI *v) { return v->regs[VTO_HI] & 0x3FF; }
static u32 prb_even(const CxVI *v) { return v->regs[VTE_LO] & 0x3FF; }
static u32 psb_even(const CxVI *v) { return v->regs[VTE_HI] & 0x3FF; }

static u32 half_lines_odd(const CxVI *v) { return 3 * equ(v) + prb_odd(v) + 2 * acv(v) + psb_odd(v); }
static u32 half_lines_even(const CxVI *v) { return 3 * equ(v) + prb_even(v) + 2 * acv(v) + psb_even(v); }

static void update_timing(CxSystem *s)
{
    CxVI *v = &s->vi;
    u32 w = hlw(v) ? hlw(v) : 429;
    v->ticksPerHalfLine = (u32)(2 * cx_hz() * w / ((v->regs[CLOCK] & 1) ? 54000000 : 27000000));
}

void cx_vi_retime(CxSystem *s) { update_timing(s); }

static u32 total_half_lines(const CxVI *v)
{
    u32 t = half_lines_odd(v) + half_lines_even(v);
    return t ? t : 1;
}

static u32 ticks(const CxVI *v) { return v->ticksPerHalfLine ? v->ticksPerHalfLine : 1; }

static u64 half_line_start(const CxVI *v) { return v->lineStartCycle + ((v->halfLine & 1) ? ticks(v) : 0); }

static void vi_catch_up(CxSystem *s, int toEnd)
{
    CxVI *v = &s->vi;
    u64 now = s->cpu.cycles, start = half_line_start(v), k;
    u32 t = ticks(v), h;
    if (now <= start) return;
    k = (now - start) / t;
    if (toEnd && k && start + k * t == now) k--;
    if (!k) return;
    h = (u32)((v->halfLine + k) % total_half_lines(v));
    start += k * t;
    v->halfLine = h;
    v->lineStartCycle = start - ((h & 1) ? t : 0);
}

static u32 vi_next(const CxVI *v)
{
    u32 total = total_half_lines(v), oddHl = half_lines_odd(v), best = total, i;
    u32 cand[7], n = 0, k;
    cand[n++] = 0;
    cand[n++] = oddHl % total;
    if (v->nextSiPoll < total) cand[n++] = v->nextSiPoll;
    for (i = 0; i < 4; i++)
    {
        u16 hi = v->regs[DI0_HI + i * 2], lo = v->regs[DI0_HI + i * 2 + 1];
        u32 vct = hi & 0x7FF, hct = lo & 0x7FF, target = hct > hlw(v) ? 1 : 0, h;
        if (!vct) continue;
        h = 2 * (vct - 1) + target;
        if (h < total) cand[n++] = (h + total - 1) % total;
    }
    for (k = 0; k < n; k++)
    {
        u32 d = (cand[k] + total - v->halfLine) % total + 1;
        if (d < best) best = d;
    }
    return best;
}

static void update_interrupts(CxSystem *s)
{
    int i, on = 0;
    for (i = 0; i < 4; i++)
    {
        u16 hi = s->vi.regs[DI0_HI + i * 2];
        if ((hi & 0x8000) && (hi & 0x1000)) on = 1;
    }
    cx_pi_set_interrupt(s, CX_INT_VI, on);
}

void cx_vi_reset(CxSystem *s)
{
    CxVI *v = &s->vi;
    memset(v, 0, sizeof(*v));
    v->regs[VTR] = 6;
    v->regs[DCR] = (u16)(1 | ((s->ntsc ? 0 : 1) << 8));
    v->regs[HTR0_HI] = (u16)((105 >> 0) << 0 | (71 << 8));
    v->regs[HTR0_LO] = 429;
    v->regs[VTO_HI] = 5;
    v->regs[VTO_LO] = 502;
    v->regs[VTE_HI] = 4;
    v->regs[VTE_LO] = 503;
    v->regs[DI0_HI] = (u16)(263 | 0x1000);
    v->regs[DI0_HI + 1] = 430;
    v->regs[DI0_HI + 2] = (u16)(1 | 0x1000);
    v->regs[DI0_HI + 3] = 1;
    v->regs[CLOCK] = (u16)(s->ntsc ? 1 : 0);
    v->nextSiPoll = 7 * 2 + 1;
    update_timing(s);
    v->lineStartCycle = s->cpu.cycles;
    cx_sched_set(&s->cpu.sched, CX_EV_VI, s->cpu.cycles + (u64)vi_next(v) * ticks(v));
}

u32 cx_vi_xfb_top(const CxSystem *s)
{
    u32 info = ((u32)s->vi.regs[TFBL_HI] << 16) | s->vi.regs[TFBL_LO];
    u32 fbb = info & 0xFFFFFF;
    return (info & (1u << 28)) ? fbb << 5 : fbb;
}

void cx_vi_size(const CxSystem *s, u32 *w, u32 *h)
{
    const CxVI *v = &s->vi;
    u32 picconf = v->regs[0x48 / 2], wpl = (picconf >> 8) & 0x7F, std = picconf & 0xFF;
    *w = wpl * 16;
    *h = acv(v);
    if (!(v->regs[DCR] & 4) && std >= 2 * wpl) *h *= 2;
}

static u8 clamp_u8(s32 v) { return (u8)(v < 0 ? 0 : v > 255 ? 255 : v); }

void cx_vi_xfb_layout(const CxSystem *s, u32 *w, u32 *h, u32 *lineBytes)
{
    const CxVI *v = &s->vi;
    u32 picconf = v->regs[0x48 / 2], wpl = (picconf >> 8) & 0x7F, std = picconf & 0xFF;
    *w = wpl * 16;
    *h = acv(v);
    *lineBytes = std * 32;
    if (!(v->regs[DCR] & 4) && std >= 2 * wpl)
    {
        *h *= 2;
        *lineBytes = std * 16;
    }
}

int cx_vi_scanout(const CxSystem *s, u8 *rgb, u32 maxW, u32 maxH, u32 *outW, u32 *outH)
{
    u32 w, h, lineBytes, addr = cx_vi_xfb_top(s) & g_cxRamMask, x, y;
    cx_vi_xfb_layout(s, &w, &h, &lineBytes);
    if (!w || !h || w > maxW || h > maxH || addr + lineBytes * h > g_cxRamAlloc) return -1;
    for (y = 0; y < h; y++)
    {
        const u8 *src = s->bus.ram + addr + y * lineBytes;
        u8 *dst = rgb + y * w * 3;
        for (x = 0; x < w; x += 2, src += 4, dst += 6)
        {
            s32 y0 = (src[0] - 16) * 298, y1 = (src[2] - 16) * 298, u = src[1] - 128, vv = src[3] - 128;
            s32 r = 409 * vv + 128, g = -100 * u - 208 * vv + 128, b = 516 * u + 128;
            dst[0] = clamp_u8((y0 + r) >> 8);
            dst[1] = clamp_u8((y0 + g) >> 8);
            dst[2] = clamp_u8((y0 + b) >> 8);
            dst[3] = clamp_u8((y1 + r) >> 8);
            dst[4] = clamp_u8((y1 + g) >> 8);
            dst[5] = clamp_u8((y1 + b) >> 8);
        }
    }
    *outW = w;
    *outH = h;
    return 0;
}

static void apply_patches(CxSystem *s)
{
    const u32 *p;
    u32 k;
    for (k = 0; k < g_cxDbPatchCount; k++)
        for (p = g_cxDbPatches[k]; p[0]; p += 4)
        {
            u32 phys = p[0] & 0x3FFFFFFFu, size = p[2] & 7, cur;
            u8 *q;
            static u32 told;
            if (!cx_bus_ram_range(phys, size)) continue;
            q = cx_ram(s, phys);
            cur = size == 4 ? cx_load_be32(q) : size == 2 ? cx_load_be16(q) : q[0];
            if (cur == p[1] || ((p[2] & 0x100) && cur != p[3])) continue;
            if (size == 4) cx_store_be32(q, p[1]);
            else if (size == 2) cx_store_be16(q, (u16)p[1]);
            else q[0] = (u8)p[1];
            cx_bus_code_written(&s->bus, phys, size);
            if (told < 64)
            {
                told++;
                CX_INFO("[patch] %08X: %0*X -> %0*X (Dolphin's database, frame %llu)", p[0], (int)size * 2, cur, (int)size * 2, p[1],
                        (unsigned long long)s->frames);
            }
        }
    for (p = g_cxPatches; p && p[0]; p += 3)
    {
        u32 phys = p[0] & 0x3FFFFFFFu;
        u8 *q;
        if (phys >= 0x01800000u - 4) continue;
        q = s->bus.ram + phys;
        if (cx_load_be32(q) == p[2] && !p[3]) g_cxPatchSeen = 1;
        if (cx_load_be32(q) != p[1]) continue;
        cx_store_be32(q, p[2]);
        if (!p[3]) g_cxPatchSeen = 1;
        cx_bus_code_written(&s->bus, phys, 4);
        CX_INFO("[patch] %08X: %08X -> %08X (frame %llu)", p[0], p[1], p[2], (unsigned long long)s->frames);
    }
}

void cx_vi_event(CxSystem *s)
{
    CxVI *v = &s->vi;
    u32 oddHl, total;
    int i;
    vi_catch_up(s, 1);
    oddHl = half_lines_odd(v);
    total = total_half_lines(v);
    if (v->halfLine == 0 || v->halfLine == oddHl)
    {
        v->fields++;
        if (!(v->regs[DCR] & 4) && v->halfLine == 0) s->frames++;
        if (v->regs[DCR] & 4) s->frames++;
        if (g_cxPatches || g_cxDbPatchCount) apply_patches(s);
        cx_di_tick(s);
        if (g_cxExcStorm)
        {
            char why[96];
            u32 pc = g_cxExcStorm, phys = pc & 0x3FFFFFFFu, word = 0;
            g_cxExcStorm = 0;
            if ((pc & 0x80000000u) && cx_bus_is_ram(phys)) word = cx_load_be32(s->bus.ram + (phys & g_cxRamMask));
            _snprintf(why, sizeof(why), "program exception storm at %08X (word %08X: no code there); now", pc, word);
            why[sizeof(why) - 1] = 0;
            cx_diag_halt(s, why);
            if (!word) g_cxGameDead = pc;
        }
        if (g_cxGxRamQ) cx_gx_ramq_apply(s);
        if (g_cxSpanProf) cx_spanprof_vi(s->frames);
        if (s->onField) s->onField(s->fieldCtx, s);
        if (g_cxWii) cx_wii_bt_field(s);
        v->nextSiPoll = v->halfLine + 7 * 2 + 1;
    }
    if (v->halfLine == v->nextSiPoll)
    {
        cx_si_poll(s);
        v->nextSiPoll += 2 * cx_si_poll_lines(s);
    }
    v->halfLine++;
    if (v->halfLine >= total) v->halfLine = 0;
    if (!(v->halfLine & 1)) v->lineStartCycle = s->cpu.cycles;
    for (i = 0; i < 4; i++)
    {
        u16 hi = v->regs[DI0_HI + i * 2], lo = v->regs[DI0_HI + i * 2 + 1];
        u32 vct = hi & 0x7FF, hct = lo & 0x7FF, target = hct > hlw(v) ? 1 : 0;
        if (1 + v->halfLine / 2 == vct && (v->halfLine & 1) == target) v->regs[DI0_HI + i * 2] = (u16)(hi | 0x8000);
    }
    update_interrupts(s);
    update_timing(s);
    cx_sched_set(&s->cpu.sched, CX_EV_VI, s->cpu.cycles + (u64)vi_next(v) * ticks(v));
}

static void vi_reschedule(CxSystem *s)
{
    CxVI *v = &s->vi;
    u64 when = half_line_start(v) + (u64)vi_next(v) * ticks(v);
    if (when <= s->cpu.cycles) when = s->cpu.cycles + 1;
    cx_sched_set(&s->cpu.sched, CX_EV_VI, when);
}

static u16 vi_read(CxSystem *s, u32 off)
{
    CxVI *v = &s->vi;
    u32 r = (off & 0x7E) >> 1;
    if (off >= 0x80) return 0;
    if (r == DPV || r == DPH) vi_catch_up(s, 0);
    if (r == DPV) return (u16)(1 + v->halfLine / 2);
    if (r == DPH)
    {
        u32 per = v->ticksPerHalfLine ? v->ticksPerHalfLine : 1;
        u32 h = 1 + (u32)((u64)hlw(v) * (s->cpu.cycles - v->lineStartCycle) / per);
        if (h > 2 * hlw(v)) h = 2 * hlw(v);
        return (u16)h;
    }
    return v->regs[r];
}

static void vi_write_reg(CxSystem *s, u32 r, u16 val);

static void vi_write(CxSystem *s, u32 off, u16 val)
{
    u32 r = (off & 0x7E) >> 1;
    if (off >= 0x80 || r == DPV || r == DPH) return;
    vi_catch_up(s, 0);
    vi_write_reg(s, r, val);
    vi_reschedule(s);
}

static void vi_write_reg(CxSystem *s, u32 r, u16 val)
{
    CxVI *v = &s->vi;
    if (r == DCR)
    {
        v->regs[DCR] = (u16)(val & ~2);
        if (val & 2)
        {
            int i;
            for (i = 0; i < 8; i++) v->regs[DI0_HI + i] = 0;
            update_interrupts(s);
        }
        update_timing(s);
        return;
    }
    if (r == TFBL_HI || r == BFBL_HI)
    {
        v->regs[r] = val;
        if (val & 0xE000) v->regs[r] &= ~0x1000;
        return;
    }
    v->regs[r] = val;
    if (r >= DI0_HI && r < DI0_HI + 8) update_interrupts(s);
    update_timing(s);
}

static u32 vi_mmio_read(void *ctx, u32 addr, int size)
{
    return cx_mmio16_read((CxSystem *)ctx, addr, size, vi_read);
}

static void vi_mmio_write(void *ctx, u32 addr, u32 value, int size)
{
    cx_mmio16_write((CxSystem *)ctx, addr, value, size, vi_read, vi_write);
}

void cx_vi_map(CxSystem *s)
{
    cx_bus_map_mmio(&s->bus, 0x0C002000, 0x1000, vi_mmio_read, vi_mmio_write, s);
}
