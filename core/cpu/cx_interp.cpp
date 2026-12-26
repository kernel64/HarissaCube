// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_gekko.h"
#include "cx_fpu.h"
#include "../system/cx_core2.h"

#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>

#include "../common/cx_log.h"

#define OPCD(i) ((i) >> 26)
#define RD(i) (((i) >> 21) & 31)
#define RA(i) (((i) >> 16) & 31)
#define RB(i) (((i) >> 11) & 31)
#define RC(i) (((i) >> 6) & 31)
#define SIMM(i) ((u32)(s32)(s16)(i))
#define UIMM(i) ((i) & 0xFFFF)
#define RCBIT(i) ((i) & 1)
#define OE(i) (((i) >> 10) & 1)
#define XO10(i) (((i) >> 1) & 0x3FF)
#define XO5(i) (((i) >> 1) & 0x1F)
#define CRFD(i) (((i) >> 23) & 7)
#define CRFS(i) (((i) >> 18) & 7)

#define XER_SO 0x80000000u
#define XER_OV 0x40000000u
#define XER_CA 0x20000000u

static CX_INLINE u32 rotl(u32 x, u32 n)
{
    n &= 31;
    return n ? (x << n) | (x >> (32 - n)) : x;
}

static CX_INLINE u32 rot_mask(u32 mb, u32 me)
{
    u32 begin = 0xFFFFFFFFu >> mb, end = me < 31 ? (0xFFFFFFFFu >> (me + 1)) : 0, m = begin ^ end;
    return me < mb ? ~m : m;
}

static CX_INLINE u32 clz32(u32 x)
{
    u32 n = 0;
    if (!x) return 32;
    while (!(x & 0x80000000u))
    {
        x <<= 1;
        n++;
    }
    return n;
}

static CX_INLINE void set_cr_field(CxGekko *c, u32 field, u32 v)
{
    u32 shift = 28 - field * 4;
    c->cr = (c->cr & ~(0xFu << shift)) | ((v & 0xF) << shift);
}

static CX_INLINE u32 cr_bit(const CxGekko *c, u32 bit) { return (c->cr >> (31 - bit)) & 1; }

static CX_INLINE void set_cr_bit(CxGekko *c, u32 bit, u32 v)
{
    if (v) c->cr |= 0x80000000u >> bit;
    else c->cr &= ~(0x80000000u >> bit);
}

static CX_INLINE void update_cr0(CxGekko *c, u32 r)
{
    u32 v = (s32)r < 0 ? 8 : r ? 4 : 2;
    set_cr_field(c, 0, v | ((c->xer & XER_SO) ? 1 : 0));
}

static CX_INLINE void update_cr1(CxGekko *c) { set_cr_field(c, 1, c->fpscr >> 28); }

static CX_INLINE void set_ca(CxGekko *c, int ca)
{
    if (ca) c->xer |= XER_CA;
    else c->xer &= ~XER_CA;
}

static CX_INLINE u32 get_ca(const CxGekko *c) { return (c->xer >> 29) & 1; }

int g_cxFastKeepFlags;
int g_cxYieldIdle;
const struct CxWaitLoop *g_cxWaitLoops;
int g_cxWaitLoopForce = -1;
int g_cxFastIgnoreEnables = 1;
int g_cxYieldIdleForce = -1;
int g_cxSearchNone, g_cxSearchNoneForce = -1;
int g_cxDrawSkip, g_cxFrameSkip;
int g_cxSkipLate, g_cxSkipMax, g_cxSkipGap;
const u32 *g_cxDrawFn;
const u32 *const *g_cxDrawPrep;
const u32 *const *g_cxDrawFill;
u32 g_cxDrawFillPc[4];
const u32 *g_cxDrawHold;
u32 g_cxDrawStep;
int g_cxStepSkip;
u32 g_cxDrawFnPc;
u32 g_cxDrawSpan[5];
int g_cxIcbiLog;
int g_cxFprf;

static CX_INLINE float force_single(const CxGekko *c, u32 fpscr, double d)
{
    return c->fastFpu ? cx_force_single_fast(fpscr, d) : cx_force_single(fpscr, d);
}

static CX_INLINE void set_ov(CxGekko *c, int ov)
{
    if (ov) c->xer |= XER_OV | XER_SO;
    else c->xer &= ~XER_OV;
}

static CX_INLINE int carry(u32 a, u32 b) { return b > ~a; }
static CX_INLINE int carry3(u32 a, u32 b, u32 cin) { return (((u64)a + b + cin) >> 32) != 0; }
static CX_INLINE int add_overflow(u32 a, u32 b, u32 r) { return ((a ^ r) & (b ^ r)) >> 31; }

static CX_INLINE double ps0d(const CxGekko *c, u32 r) { return cx_u2d(c->ps0[r]); }
static CX_INLINE double ps1d(const CxGekko *c, u32 r) { return cx_u2d(c->ps1[r]); }
static CX_INLINE void set_ps0(CxGekko *c, u32 r, double v) { c->ps0[r] = cx_d2u(v); }
static CX_INLINE void set_both(CxGekko *c, u32 r, double a, double b)
{
    c->ps0[r] = cx_d2u(a);
    c->ps1[r] = cx_d2u(b);
}
static CX_INLINE void fill(CxGekko *c, u32 r, double v) { c->ps0[r] = c->ps1[r] = cx_d2u(v); }

static CX_INLINE void fprf_double(CxGekko *c, double v)
{
    c->fpscr = (c->fpscr & ~CX_FPSCR_FPRF_MASK) | (cx_fp_classify_double(v) << CX_FPSCR_FPRF_SHIFT);
}

static CX_INLINE void fprf_single(CxGekko *c, float v)
{
    c->fpscr = (c->fpscr & ~CX_FPSCR_FPRF_MASK) | (cx_fp_classify_float(v) << CX_FPSCR_FPRF_SHIFT);
}

static CX_INLINE void fprf_fast_double(CxGekko *c, double v)
{
    if (!c->fastFpu) fprf_double(c, v);
    else if (g_cxFprf) c->spr[CX_SPR_FPRF_SHADOW] = cx_fp_classify_double(v) << CX_FPSCR_FPRF_SHIFT;
}

static CX_INLINE void fprf_fast_single(CxGekko *c, float v)
{
    if (!c->fastFpu) fprf_single(c, v);
    else if (g_cxFprf) c->spr[CX_SPR_FPRF_SHADOW] = cx_fp_classify_float(v) << CX_FPSCR_FPRF_SHIFT;
}

static CX_INLINE int privileged(CxGekko *c)
{
    if (c->msr & CX_MSR_PR)
    {
        cx_gekko_program_exception(c, CX_PROG_PRIVILEGED);
        return 1;
    }
    return 0;
}

static CX_INLINE int fp_unavailable(CxGekko *c)
{
    if (!(c->msr & CX_MSR_FP))
    {
        c->exceptions |= CX_EXC_FPU_UNAVAILABLE;
        return 1;
    }
    return 0;
}

static void illegal(CxGekko *c, u32 inst)
{
    static u32 reported;
    if (reported++ < 16) CX_WARN("[gekko] illegal instruction %08X at %08X", inst, c->pc);
    cx_gekko_program_exception(c, CX_PROG_ILLEGAL);
}

static CX_INLINE void check_fp_exceptions(CxGekko *c)
{
    if ((c->fpscr & CX_FPSCR_FEX) && (c->msr & (CX_MSR_FE0 | CX_MSR_FE1))) cx_gekko_program_exception(c, CX_PROG_FP);
}

static CX_INLINE int mem_failed(const CxGekko *c) { return (c->exceptions & CX_EXC_DSI) != 0; }

static void arith31(CxGekko *c, u32 i, u32 xo)
{
    u32 d = RD(i), a = c->gpr[RA(i)], b = c->gpr[RB(i)], r = 0;
    int ov = 0, useOv = OE(i);
    switch (xo)
    {
    case 266:
        r = a + b;
        ov = add_overflow(a, b, r);
        break;
    case 10:
        r = a + b;
        set_ca(c, carry(a, b));
        ov = add_overflow(a, b, r);
        break;
    case 138:
    {
        u32 ca = get_ca(c);
        r = a + b + ca;
        set_ca(c, carry3(a, b, ca));
        ov = add_overflow(a, b, r);
        break;
    }
    case 234:
    {
        u32 ca = get_ca(c);
        r = a + ca - 1;
        set_ca(c, carry3(a, 0xFFFFFFFFu, ca));
        ov = add_overflow(a, 0xFFFFFFFFu, r);
        break;
    }
    case 202:
    {
        u32 ca = get_ca(c);
        r = a + ca;
        set_ca(c, carry3(a, 0, ca));
        ov = add_overflow(a, 0, r);
        break;
    }
    case 40:
        r = b - a;
        ov = ((~a ^ r) & (b ^ r)) >> 31;
        break;
    case 8:
        r = b - a;
        set_ca(c, carry3(~a, b, 1));
        ov = ((~a ^ r) & (b ^ r)) >> 31;
        break;
    case 136:
    {
        u32 ca = get_ca(c);
        r = ~a + b + ca;
        set_ca(c, carry3(~a, b, ca));
        ov = add_overflow(~a, b, r);
        break;
    }
    case 232:
    {
        u32 ca = get_ca(c);
        r = ~a + ca - 1;
        set_ca(c, carry3(~a, 0xFFFFFFFFu, ca));
        ov = add_overflow(~a, 0xFFFFFFFFu, r);
        break;
    }
    case 200:
    {
        u32 ca = get_ca(c);
        r = ~a + ca;
        set_ca(c, carry3(~a, 0, ca));
        ov = add_overflow(~a, 0, r);
        break;
    }
    case 104:
        r = 0 - a;
        ov = a == 0x80000000u;
        break;
    case 235:
    {
        s64 p = (s64)(s32)a * (s64)(s32)b;
        r = (u32)p;
        ov = p < -0x80000000LL || p > 0x7FFFFFFFLL;
        break;
    }
    case 75:
        r = (u32)(((s64)(s32)a * (s64)(s32)b) >> 32);
        useOv = 0;
        break;
    case 11:
        r = (u32)(((u64)a * (u64)b) >> 32);
        useOv = 0;
        break;
    case 491:
        ov = b == 0 || (a == 0x80000000u && b == 0xFFFFFFFFu);
        if (ov) r = (s32)a < 0 ? 0xFFFFFFFFu : 0;
        else r = (u32)((s32)a / (s32)b);
        break;
    case 459:
        ov = b == 0;
        r = ov ? 0 : a / b;
        break;
    }
    c->gpr[d] = r;
    if (useOv) set_ov(c, ov);
    if (RCBIT(i)) update_cr0(c, r);
}

static void bc(CxGekko *c, u32 i, u32 target)
{
    u32 bo = RD(i), bi = RA(i);
    int ctrOk, condOk;
    if (!(bo & 4)) c->ctr--;
    ctrOk = (bo & 4) || ((c->ctr != 0) ^ ((bo >> 1) & 1));
    condOk = (bo & 16) || (cr_bit(c, bi) == ((bo >> 3) & 1));
    if (i & 1) c->lr = c->pc + 4;
    if (ctrOk && condOk) c->npc = target;
}

static u32 spr_index(u32 i) { return ((i >> 16) & 0x1F) | ((i >> 6) & 0x3E0); }

static void mfspr(CxGekko *c, u32 i)
{
    u32 n = spr_index(i), v;
    if ((c->msr & CX_MSR_PR) && n != CX_SPR_XER && n != CX_SPR_LR && n != CX_SPR_CTR && n != CX_SPR_TBL &&
        n != CX_SPR_TBU)
    {
        cx_gekko_program_exception(c, CX_PROG_PRIVILEGED);
        return;
    }
    switch (n)
    {
    case CX_SPR_XER: v = c->xer; break;
    case CX_SPR_LR: v = c->lr; break;
    case CX_SPR_CTR: v = c->ctr; break;
    case CX_SPR_DEC: v = cx_gekko_dec(c); break;
    case CX_SPR_TBL: v = (u32)cx_gekko_tb(c); break;
    case CX_SPR_TBU: v = (u32)(cx_gekko_tb(c) >> 32); break;
    case CX_SPR_UPMC1: v = c->spr[CX_SPR_PMC1]; break;
    case CX_SPR_UPMC2: v = c->spr[CX_SPR_PMC2]; break;
    case CX_SPR_UPMC3: v = c->spr[CX_SPR_PMC3]; break;
    case CX_SPR_UPMC4: v = c->spr[CX_SPR_PMC4]; break;
    case CX_SPR_IABR: v = c->spr[n] & ~1u; break;
    case CX_SPR_WPAR: v = c->spr[n] & ~1u; break;
    default: v = c->spr[n]; break;
    }
    c->gpr[RD(i)] = v;
}

static void locked_cache_dma(CxGekko *c)
{
    u32 dmau = c->spr[CX_SPR_DMAU], dmal = c->spr[CX_SPR_DMAL];
    u32 mem = dmau & 0xFFFFFFE0u, lc = dmal & 0xFFFFFFE0u;
    u32 len = (((dmau & 0x1F) << 2) | ((dmal >> 2) & 3)), k;
    u32 dmaMask = g_cxWii ? 0x1FFFFFFFu : 0x0FFFFFFFu;
    if (!len) len = 128;
    len *= 32;
    mem &= dmaMask;
    if (g_cxWii ? cx_bus_ram_range(mem, len) : mem + len <= g_cxRamAlloc)
    {
        u8 *ram = c->bus->ram;
        u8 *l1 = c->bus->l1;
        for (k = 0; k < len;)
        {
            u32 off = (lc + k) & (CX_L1_SIZE - 1), n = CX_L1_SIZE - off;
            if (n > len - k) n = len - k;
            if (dmal & 0x10) memcpy(l1 + off, ram + mem + k, n);
            else memcpy(ram + mem + k, l1 + off, n);
            k += n;
        }
        if (!(dmal & 0x10))
        {
            g_cxCodeSrc = CX_CODE_SRC_LCDMA;
            cx_bus_code_written(c->bus, mem, len);
            g_cxCodeSrc = 0;
        }
        return;
    }
    for (k = 0; k < len; k += 4)
    {
        if (dmal & 0x10)
            cx_bus_write(c->bus, 0xE0000000u | ((lc + k) & (CX_L1_SIZE - 1)), cx_bus_read(c->bus, (mem + k) & dmaMask, 4), 4);
        else
            cx_bus_write(c->bus, (mem + k) & dmaMask, cx_bus_read(c->bus, 0xE0000000u | ((lc + k) & (CX_L1_SIZE - 1)), 4), 4);
    }
}

void cx_jit_mtspr_dmal(CxGekko *c, u32 v)
{
    c->spr[CX_SPR_DMAL] = v;
    if (v & 2) locked_cache_dma(c);
    c->spr[CX_SPR_DMAL] &= ~2u;
}

static void mtspr(CxGekko *c, u32 i)
{
    u32 n = spr_index(i), v = c->gpr[RD(i)], old;
    if ((c->msr & CX_MSR_PR) && n != CX_SPR_XER && n != CX_SPR_LR && n != CX_SPR_CTR)
    {
        cx_gekko_program_exception(c, CX_PROG_PRIVILEGED);
        return;
    }
    switch (n)
    {
    case CX_SPR_XER: c->xer = v & 0xE000FF7Fu; return;
    case CX_SPR_LR: c->lr = v; return;
    case CX_SPR_CTR: c->ctr = v; return;
    case CX_SPR_DEC: cx_gekko_set_dec(c, v); return;
    case CX_SPR_TBL_W: cx_gekko_set_tb(c, (cx_gekko_tb(c) & 0xFFFFFFFF00000000ull) | v); return;
    case CX_SPR_TBU_W: cx_gekko_set_tb(c, (cx_gekko_tb(c) & 0xFFFFFFFFull) | ((u64)v << 32)); return;
    case CX_SPR_PVR: return;
    case CX_SPR_TBL:
    case CX_SPR_TBU: return;
    }
    old = c->spr[n];
    c->spr[n] = v;
    switch (n)
    {
    case CX_SPR_HID0:
        if (v & (1u << 11))
        {
            c->spr[n] &= ~(1u << 11);
            if (g_cxIcbiLog > 0)
            {
                g_cxIcbiLog--;
                CX_INFO("[icbi] HID0.ICFI at pc %08X lr %08X", c->pc, c->lr);
            }
            if (c->bus->codeMap)
            {
                g_cxCodeSrc = CX_CODE_SRC_ICFI;
                cx_bus_code_written(c->bus, 0, CX_RAM_SIZE);
                g_cxCodeSrc = 0;
            }
        }
        break;
    case CX_SPR_HID1: c->spr[n] &= 0xF8000000u; break;
    case CX_SPR_SDR1:
        if (old != v) cx_gekko_vm_flush(c, 1, 0);
        if (v && !g_cxMmuUsed)
        {
            g_cxMmuUsed = 1;
            CX_INFO("[gekko] SDR1 = %08X at pc %08X: the game sets up a page table", v, c->pc);
        }
        break;
    case CX_SPR_HID2: c->spr[n] = (c->spr[n] & 0xF0FF0000u) | (old & 0x0F000000u); break;
    case CX_SPR_DMAL:
        if (v & 2) locked_cache_dma(c);
        c->spr[n] &= ~2u;
        break;
    case CX_SPR_WPAR:
    {
        const CxMmioBlock *m = &c->bus->mmio[0x3018 >> 10];
        if (m->write) m->write(m->ctx, 0x0C003018u, 1, 4);
        break;
    }
    default:
        if ((n >= CX_SPR_IBAT0U && n < CX_SPR_IBAT0U + 16) && old != v) cx_gekko_update_bats(c);
        else if (g_cxWii && ((n >= CX_SPR_IBAT4U && n < CX_SPR_IBAT4U + 16) || n == CX_SPR_HID4) && old != v)
            cx_gekko_update_bats(c);
        break;
    }
}

static CX_INLINE u32 ea_d(const CxGekko *c, u32 i) { return (RA(i) ? c->gpr[RA(i)] : 0) + SIMM(i); }
static CX_INLINE u32 ea_x(const CxGekko *c, u32 i) { return (RA(i) ? c->gpr[RA(i)] : 0) + c->gpr[RB(i)]; }

static void load_int(CxGekko *c, u32 i, u32 ea, int size, int sign, int update, int swap)
{
    u32 v = cx_gekko_read(c, ea, size);
    if (mem_failed(c)) return;
    if (swap) v = size == 4 ? cx_bswap32(v) : cx_bswap16((u16)v);
    if (sign) v = size == 2 ? (u32)(s32)(s16)v : (u32)(s32)(s8)v;
    c->gpr[RD(i)] = v;
    if (update) c->gpr[RA(i)] = ea;
}

static void store_int(CxGekko *c, u32 i, u32 ea, int size, int update, int swap)
{
    u32 v = c->gpr[RD(i)];
    if (swap) v = size == 4 ? cx_bswap32(v) : cx_bswap16((u16)v);
    cx_gekko_write(c, ea, v, size);
    if (mem_failed(c)) return;
    if (update) c->gpr[RA(i)] = ea;
}

static void load_fp(CxGekko *c, u32 i, u32 ea, int dbl, int update)
{
    if (ea & 3)
    {
        cx_gekko_alignment(c, ea);
        return;
    }
    if (dbl)
    {
        u64 v = cx_gekko_read64(c, ea);
        if (mem_failed(c)) return;
        c->ps0[RD(i)] = v;
    }
    else
    {
        u32 v = cx_gekko_read(c, ea, 4);
        if (mem_failed(c)) return;
        c->ps0[RD(i)] = c->ps1[RD(i)] = cx_convert_to_double(v);
    }
    if (update) c->gpr[RA(i)] = ea;
}

static void store_fp(CxGekko *c, u32 i, u32 ea, int kind, int update)
{
    if (ea & 3)
    {
        cx_gekko_alignment(c, ea);
        return;
    }
    if (kind == 2) cx_gekko_write64(c, ea, c->ps0[RD(i)]);
    else if (kind == 1) cx_gekko_write(c, ea, cx_convert_to_single(c->ps0[RD(i)]), 4);
    else cx_gekko_write(c, ea, (u32)c->ps0[RD(i)], 4);
    if (mem_failed(c)) return;
    if (update) c->gpr[RA(i)] = ea;
}

static void zero_line(CxGekko *c, u32 ea)
{
    u32 k;
    ea &= ~31u;
    for (k = 0; k < 32; k += 4)
    {
        cx_gekko_write(c, ea + k, 0, 4);
        if (mem_failed(c)) return;
    }
}

static void load_string(CxGekko *c, u32 i, u32 ea, u32 n)
{
    u32 r = RD(i), b = 0;
    u32 regs[32];
    memcpy(regs, c->gpr, sizeof(regs));
    while (n > 0)
    {
        u32 v = cx_gekko_read(c, ea, 1);
        if (mem_failed(c)) return;
        if (b == 0) regs[r] = 0;
        regs[r] |= v << (24 - b);
        b += 8;
        if (b == 32)
        {
            b = 0;
            r = (r + 1) & 31;
        }
        ea++;
        n--;
    }
    memcpy(c->gpr, regs, sizeof(regs));
}

static void store_string(CxGekko *c, u32 i, u32 ea, u32 n)
{
    u32 r = RD(i), b = 0;
    while (n > 0)
    {
        cx_gekko_write(c, ea, (c->gpr[r] >> (24 - b)) & 0xFF, 1);
        if (mem_failed(c)) return;
        b += 8;
        if (b == 32)
        {
            b = 0;
            r = (r + 1) & 31;
        }
        ea++;
        n--;
    }
}

static float load_scale(u32 scale) { return (float)ldexp(1.0, scale < 32 ? -(int)scale : 64 - (int)scale); }
static float store_scale(u32 scale) { return (float)ldexp(1.0, scale < 32 ? (int)scale : (int)scale - 64); }

static double dequant(u32 type, u32 raw, u32 scale)
{
    float v;
    switch (type)
    {
    case 4: v = (float)(u8)raw; break;
    case 5: v = (float)(u16)raw; break;
    case 6: v = (float)(s8)raw; break;
    case 7: v = (float)(s16)raw; break;
    default: return 0.0;
    }
    return (double)(v * load_scale(scale));
}

static u32 quant(u32 type, double ps, u32 scale)
{
    float v = (float)ps * store_scale(scale);
    float lo, hi;
    switch (type)
    {
    case 4: lo = 0.0f; hi = 255.0f; break;
    case 5: lo = 0.0f; hi = 65535.0f; break;
    case 6: lo = -128.0f; hi = 127.0f; break;
    default: lo = -32768.0f; hi = 32767.0f; break;
    }
    if (v < lo) v = lo;
    if (v > hi) v = hi;
    if (v != v) return 0;
    if (type == 4 || type == 5) return (u32)v;
    return (u32)(s32)v;
}

static void psq_load(CxGekko *c, u32 rd, u32 ea, u32 gqrIndex, u32 w)
{
    u32 gqr = c->spr[CX_SPR_GQR0 + gqrIndex], type = (gqr >> 16) & 7, scale = (gqr >> 24) & 0x3F;
    double p0, p1;
    if (type == 0)
    {
        if (w)
        {
            u32 v = cx_gekko_read(c, ea, 4);
            if (mem_failed(c)) return;
            p0 = cx_u2d(cx_convert_to_double(v));
            p1 = 1.0;
        }
        else
        {
            u64 v = cx_gekko_read64(c, ea);
            if (mem_failed(c)) return;
            p0 = cx_u2d(cx_convert_to_double((u32)(v >> 32)));
            p1 = cx_u2d(cx_convert_to_double((u32)v));
        }
    }
    else if (type >= 4)
    {
        int size = (type == 4 || type == 6) ? 1 : 2;
        if (w)
        {
            u32 v = cx_gekko_read(c, ea, size);
            if (mem_failed(c)) return;
            p0 = dequant(type, v, scale);
            p1 = 1.0;
        }
        else
        {
            u32 v = cx_gekko_read(c, ea, size * 2);
            if (mem_failed(c)) return;
            p0 = dequant(type, size == 1 ? v >> 8 : v >> 16, scale);
            p1 = dequant(type, size == 1 ? v & 0xFF : v & 0xFFFF, scale);
        }
    }
    else
    {
        p0 = p1 = 0.0;
    }
    set_both(c, rd, p0, p1);
}

static void psq_store(CxGekko *c, u32 rs, u32 ea, u32 gqrIndex, u32 w)
{
    u32 gqr = c->spr[CX_SPR_GQR0 + gqrIndex], type = gqr & 7, scale = (gqr >> 8) & 0x3F;
    if (type == 0)
    {
        u32 (*conv)(u64) = c->fastFpu == 2 ? cx_convert_to_single : cx_convert_to_single_ftz;
        u32 a = conv(c->ps0[rs]);
        if (w) cx_gekko_write(c, ea, a, 4);
        else cx_gekko_write64(c, ea, ((u64)a << 32) | conv(c->ps1[rs]));
    }
    else if (type >= 4)
    {
        int size = (type == 4 || type == 6) ? 1 : 2;
        u32 a = quant(type, ps0d(c, rs), scale) & (size == 1 ? 0xFF : 0xFFFF);
        if (w) cx_gekko_write(c, ea, a, size);
        else
        {
            u32 b = quant(type, ps1d(c, rs), scale) & (size == 1 ? 0xFF : 0xFFFF);
            cx_gekko_write(c, ea, (a << (8 * size)) | b, size * 2);
        }
    }
}

static void fcompare(CxGekko *c, u32 i, double a, double b, int ordered)
{
    u32 r;
    if (cx_isnan(a) || cx_isnan(b))
    {
        r = 1;
        if (cx_issnan(a) || cx_issnan(b))
        {
            cx_fp_set_exception(&c->fpscr, CX_FPSCR_VXSNAN);
            if (ordered && !(c->fpscr & CX_FPSCR_VE)) cx_fp_set_exception(&c->fpscr, CX_FPSCR_VXVC);
        }
        else if (ordered)
            cx_fp_set_exception(&c->fpscr, CX_FPSCR_VXVC);
    }
    else if (a < b) r = 8;
    else if (a > b) r = 4;
    else r = 2;
    if (!c->fastFpu || r == 1) c->fpscr = (c->fpscr & ~(0xFu << CX_FPSCR_FPRF_SHIFT)) | (r << CX_FPSCR_FPRF_SHIFT);
    if (c->fastFpu && g_cxFprf)
        c->spr[CX_SPR_FPRF_SHADOW] = (c->spr[CX_SPR_FPRF_SHADOW] & ~(0xFu << CX_FPSCR_FPRF_SHIFT)) | (r << CX_FPSCR_FPRF_SHIFT);
    set_cr_field(c, CRFD(i), r);
}

static void fctiw(CxGekko *c, u32 i, int mode)
{
    double b = ps0d(c, RB(i)), rounded;
    u32 value;
    int exc = 0;
    switch (mode)
    {
    case 0:
    {
        double big = cx_signbit(b) ? -4503599627370496.0 : 4503599627370496.0;
        rounded = cx_fabs(b) >= 4503599627370496.0 ? b : (b + big) - big;
        break;
    }
    case 1: rounded = b < 0 ? ceil(b) : floor(b); break;
    case 2: rounded = ceil(b); break;
    default: rounded = floor(b); break;
    }
    if (cx_isnan(b))
    {
        if (cx_issnan(b)) cx_fp_set_exception(&c->fpscr, CX_FPSCR_VXSNAN);
        value = 0x80000000u;
        cx_fp_set_exception(&c->fpscr, CX_FPSCR_VXCVI);
        exc = 1;
    }
    else if (rounded >= 2147483648.0)
    {
        value = 0x7FFFFFFFu;
        cx_fp_set_exception(&c->fpscr, CX_FPSCR_VXCVI);
        exc = 1;
    }
    else if (rounded < -2147483648.0)
    {
        value = 0x80000000u;
        cx_fp_set_exception(&c->fpscr, CX_FPSCR_VXCVI);
        exc = 1;
    }
    else
    {
        s32 sv = (s32)rounded;
        double di = (double)sv;
        value = (u32)sv;
        if (di == b)
            cx_fp_clear_fifr(&c->fpscr);
        else
        {
            cx_fp_set_exception(&c->fpscr, CX_FPSCR_XX);
            c->fpscr |= CX_FPSCR_FI;
            if (cx_fabs(di) > cx_fabs(b)) c->fpscr |= CX_FPSCR_FR;
            else c->fpscr &= ~CX_FPSCR_FR;
        }
    }
    if (exc) cx_fp_clear_fifr(&c->fpscr);
    if (!exc || !(c->fpscr & CX_FPSCR_VE))
    {
        u64 res = 0xFFF8000000000000ull | value;
        if (value == 0 && cx_signbit(b)) res |= 0x100000000ull;
        c->ps0[RD(i)] = res;
    }
    if (RCBIT(i)) update_cr1(c);
}

static double force25(const CxGekko *c, double d) { return c->fastFpu ? cx_force25_fast(d) : cx_force25(d); }
static int madd_mode(const CxGekko *c, int single) { return single ? (c->fastFpu ? 2 : 1) : 0; }

static void fp_arith(CxGekko *c, u32 i, u32 xo, int single)
{
    u32 d = RD(i);
    double a = ps0d(c, RA(i)), b = ps0d(c, RB(i)), cc = ps0d(c, RC(i));
    CxFpResult r;
    int neg = 0, store = 1;
    switch (xo)
    {
    case 18: r = single ? cx_fp_div_s(&c->fpscr, a, b) : cx_fp_div(&c->fpscr, a, b);
        store = (!(c->fpscr & CX_FPSCR_ZE) || r.exception != CX_FPSCR_ZX) && (!(c->fpscr & CX_FPSCR_VE) || cx_fp_no_invalid(&r));
        break;
    case 20: r = single ? cx_fp_sub_s(&c->fpscr, a, b) : cx_fp_sub(&c->fpscr, a, b); break;
    case 21: r = single ? cx_fp_add_s(&c->fpscr, a, b) : cx_fp_add(&c->fpscr, a, b); break;
    case 25: r = single ? cx_fp_mul_s(&c->fpscr, a, force25(c, cc)) : cx_fp_mul(&c->fpscr, a, cc); break;
    case 28: r = cx_fp_madd(&c->fpscr, a, cc, b, 1, madd_mode(c, single)); break;
    case 29: r = cx_fp_madd(&c->fpscr, a, cc, b, 0, madd_mode(c, single)); break;
    case 30: r = cx_fp_madd(&c->fpscr, a, cc, b, 1, madd_mode(c, single)); neg = 1; break;
    case 31: r = cx_fp_madd(&c->fpscr, a, cc, b, 0, madd_mode(c, single)); neg = 1; break;
    default: illegal(c, i); return;
    }
    if (xo != 18) store = !(c->fpscr & CX_FPSCR_VE) || cx_fp_no_invalid(&r);
    if (store)
    {
        if (single)
        {
            float f = force_single(c, c->fpscr, r.value);
            if (neg && !cx_isnanf(f)) f = -f;
            fill(c, d, f);
            fprf_single(c, f);
            if (xo == 25) c->fpscr &= ~(CX_FPSCR_FI | CX_FPSCR_FR);
            if (xo == 29) c->fpscr = (c->fpscr & ~(CX_FPSCR_FI | CX_FPSCR_FR)) | (r.value != (double)f ? CX_FPSCR_FI : 0);
        }
        else
        {
            double v = cx_force_double(c->fpscr, r.value);
            if (neg && !cx_isnan(v)) v = -v;
            set_ps0(c, d, v);
            fprf_double(c, v);
            if (xo == 25) c->fpscr &= ~(CX_FPSCR_FI | CX_FPSCR_FR);
        }
    }
    if (RCBIT(i)) update_cr1(c);
}

static void fres(CxGekko *c, u32 i)
{
    double b = ps0d(c, RB(i));
    int compute = 1;
    if (b == 0.0)
    {
        cx_fp_set_exception(&c->fpscr, CX_FPSCR_ZX);
        cx_fp_clear_fifr(&c->fpscr);
        compute = !(c->fpscr & CX_FPSCR_ZE);
    }
    else if (cx_issnan(b))
    {
        cx_fp_set_exception(&c->fpscr, CX_FPSCR_VXSNAN);
        cx_fp_clear_fifr(&c->fpscr);
        compute = !(c->fpscr & CX_FPSCR_VE);
    }
    else if (cx_isnan(b) || cx_isinf(b))
        cx_fp_clear_fifr(&c->fpscr);
    if (compute)
    {
        double r = cx_approx_recip(b);
        fill(c, RD(i), r);
        fprf_fast_single(c, (float)r);
    }
    if (RCBIT(i)) update_cr1(c);
}

static void frsqrte(CxGekko *c, u32 i)
{
    double b = ps0d(c, RB(i));
    int compute = 1;
    if (b < 0.0)
    {
        cx_fp_set_exception(&c->fpscr, CX_FPSCR_VXSQRT);
        cx_fp_clear_fifr(&c->fpscr);
        compute = !(c->fpscr & CX_FPSCR_VE);
    }
    else if (b == 0.0)
    {
        cx_fp_set_exception(&c->fpscr, CX_FPSCR_ZX);
        cx_fp_clear_fifr(&c->fpscr);
        compute = !(c->fpscr & CX_FPSCR_ZE);
    }
    else if (cx_issnan(b))
    {
        cx_fp_set_exception(&c->fpscr, CX_FPSCR_VXSNAN);
        cx_fp_clear_fifr(&c->fpscr);
        compute = !(c->fpscr & CX_FPSCR_VE);
    }
    else if (cx_isnan(b) || cx_isinf(b))
        cx_fp_clear_fifr(&c->fpscr);
    if (compute)
    {
        double r = cx_approx_rsqrt(b);
        set_ps0(c, RD(i), r);
        fprf_fast_double(c, r);
    }
    if (RCBIT(i)) update_cr1(c);
}

static void frsp(CxGekko *c, u32 i)
{
    double b = ps0d(c, RB(i));
    float r = force_single(c, c->fpscr, b);
    if (cx_isnan(b))
    {
        int snan = cx_issnan(b);
        if (snan) cx_fp_set_exception(&c->fpscr, CX_FPSCR_VXSNAN);
        if (!snan || !(c->fpscr & CX_FPSCR_VE))
        {
            fill(c, RD(i), r);
            fprf_single(c, r);
        }
        cx_fp_clear_fifr(&c->fpscr);
    }
    else
    {
        if (b != (double)r)
        {
            cx_fp_set_exception(&c->fpscr, CX_FPSCR_XX);
            c->fpscr |= CX_FPSCR_FI;
        }
        else
            c->fpscr &= ~CX_FPSCR_FI;
        if (cx_fabs(r) > cx_fabs(b)) c->fpscr |= CX_FPSCR_FR;
        else c->fpscr &= ~CX_FPSCR_FR;
        fprf_single(c, r);
        fill(c, RD(i), r);
    }
    if (RCBIT(i)) update_cr1(c);
}

static void fpscr_written(CxGekko *c)
{
    if (c->fastFpu && g_cxFprf) c->spr[CX_SPR_FPRF_SHADOW] = c->fpscr & CX_FPRF_BITS;
    cx_fp_update_summary(&c->fpscr);
    cx_gekko_fpscr_changed(c);
}

static void op63(CxGekko *c, u32 i)
{
    u32 d = RD(i), b = RB(i);
    if (fp_unavailable(c)) return;
    if (XO5(i) & 16)
    {
        switch (XO5(i))
        {
        case 23:
            set_ps0(c, d, ps0d(c, RA(i)) >= -0.0 ? ps0d(c, RC(i)) : ps0d(c, b));
            if (RCBIT(i)) update_cr1(c);
            return;
        case 26: frsqrte(c, i); return;
        default: fp_arith(c, i, XO5(i), 0); return;
        }
    }
    switch (XO10(i))
    {
    case 0: fcompare(c, i, ps0d(c, RA(i)), ps0d(c, b), 0); return;
    case 32: fcompare(c, i, ps0d(c, RA(i)), ps0d(c, b), 1); return;
    case 12: frsp(c, i); return;
    case 14: fctiw(c, i, (int)(c->fpscr & 3)); return;
    case 15: fctiw(c, i, 1); return;
    case 40: c->ps0[d] = c->ps0[b] ^ CX_DOUBLE_SIGN; break;
    case 72: c->ps0[d] = c->ps0[b]; break;
    case 136: c->ps0[d] = c->ps0[b] | CX_DOUBLE_SIGN; break;
    case 264: c->ps0[d] = c->ps0[b] & ~CX_DOUBLE_SIGN; break;
    case 583:
        if (c->fastFpu && g_cxFprf) c->fpscr = (c->fpscr & ~CX_FPRF_BITS) | (c->spr[CX_SPR_FPRF_SHADOW] & CX_FPRF_BITS);
        c->ps0[d] = 0xFFF8000000000000ull | c->fpscr;
        break;
    case 38:
    {
        u32 m = 0x80000000u >> d;
        if (m & (CX_FPSCR_OX | CX_FPSCR_UX | CX_FPSCR_ZX | CX_FPSCR_XX | CX_FPSCR_VX_ANY)) cx_fp_set_exception(&c->fpscr, m);
        else c->fpscr |= m;
        fpscr_written(c);
        break;
    }
    case 70:
        c->fpscr &= ~(0x80000000u >> d);
        fpscr_written(c);
        break;
    case 64:
    {
        u32 shift = 4 * (7 - CRFS(i)), flags;
        if (c->fastFpu && g_cxFprf) c->fpscr = (c->fpscr & ~CX_FPRF_BITS) | (c->spr[CX_SPR_FPRF_SHADOW] & CX_FPRF_BITS);
        flags = (c->fpscr >> shift) & 0xF;
        c->fpscr &= ~((0xFu << shift) & (CX_FPSCR_FX | CX_FPSCR_OX | CX_FPSCR_UX | CX_FPSCR_ZX | CX_FPSCR_XX | CX_FPSCR_VX_ANY));
        fpscr_written(c);
        set_cr_field(c, CRFD(i), flags);
        return;
    }
    case 134:
    {
        u32 field = CRFD(i), mask = 0xF0000000u >> (4 * field), imm = (i << 16) & 0xF0000000u;
        c->fpscr = (c->fpscr & ~mask) | (imm >> (4 * field));
        fpscr_written(c);
        break;
    }
    case 711:
    {
        u32 fm = (i >> 17) & 0xFF, m = 0, k;
        for (k = 0; k < 8; k++)
            if (fm & (1u << k)) m |= 0xFu << (k * 4);
        c->fpscr = (c->fpscr & ~m) | ((u32)c->ps0[b] & m);
        fpscr_written(c);
        break;
    }
    default: illegal(c, i); return;
    }
    if (RCBIT(i)) update_cr1(c);
}

static void op59(CxGekko *c, u32 i)
{
    if (fp_unavailable(c)) return;
    switch (XO5(i))
    {
    case 18: case 20: case 21: case 25: case 28: case 29: case 30: case 31:
        fp_arith(c, i, XO5(i), 1);
        return;
    case 24: fres(c, i); return;
    default: illegal(c, i); return;
    }
}

static void ps_arith(CxGekko *c, u32 i)
{
    u32 d = RD(i);
    double a0 = ps0d(c, RA(i)), a1 = ps1d(c, RA(i)), b0 = ps0d(c, RB(i)), b1 = ps1d(c, RB(i));
    double c0 = ps0d(c, RC(i)), c1 = ps1d(c, RC(i));
    u32 *f = &c->fpscr;
    float r0, r1;
    switch (XO5(i))
    {
    case 10: r0 = force_single(c, *f, cx_fp_add_s(f, a0, b1).value); r1 = force_single(c, *f, c1); break;
    case 11: r0 = force_single(c, *f, c0); r1 = force_single(c, *f, cx_fp_add_s(f, a0, b1).value);
        set_both(c, d, r0, r1);
        fprf_single(c, r1);
        if (RCBIT(i)) update_cr1(c);
        return;
    case 12: c0 = force25(c, c0);
        r0 = force_single(c, *f, cx_fp_mul_s(f, a0, c0).value);
        r1 = force_single(c, *f, cx_fp_mul_s(f, a1, c0).value);
        break;
    case 13: c1 = force25(c, c1);
        r0 = force_single(c, *f, cx_fp_mul_s(f, a0, c1).value);
        r1 = force_single(c, *f, cx_fp_mul_s(f, a1, c1).value);
        break;
    case 14:
        r0 = force_single(c, *f, cx_fp_madd(f, a0, c0, b0, 0, madd_mode(c, 1)).value);
        r1 = force_single(c, *f, cx_fp_madd(f, a1, c0, b1, 0, madd_mode(c, 1)).value);
        break;
    case 15:
        r0 = force_single(c, *f, cx_fp_madd(f, a0, c1, b0, 0, madd_mode(c, 1)).value);
        r1 = force_single(c, *f, cx_fp_madd(f, a1, c1, b1, 0, madd_mode(c, 1)).value);
        break;
    case 18:
        r0 = force_single(c, *f, cx_fp_div_s(f, a0, b0).value);
        r1 = force_single(c, *f, cx_fp_div_s(f, a1, b1).value);
        break;
    case 20:
        r0 = force_single(c, *f, cx_fp_sub_s(f, a0, b0).value);
        r1 = force_single(c, *f, cx_fp_sub_s(f, a1, b1).value);
        break;
    case 21:
        r0 = force_single(c, *f, cx_fp_add_s(f, a0, b0).value);
        r1 = force_single(c, *f, cx_fp_add_s(f, a1, b1).value);
        break;
    case 23:
        set_both(c, d, a0 >= -0.0 ? c0 : b0, a1 >= -0.0 ? c1 : b1);
        if (RCBIT(i)) update_cr1(c);
        return;
    case 24:
    {
        double p0, p1;
        if (b0 == 0.0 || b1 == 0.0)
        {
            cx_fp_set_exception(f, CX_FPSCR_ZX);
            cx_fp_clear_fifr(f);
        }
        if (cx_isnan(b0) || cx_isinf(b0) || cx_isnan(b1) || cx_isinf(b1)) cx_fp_clear_fifr(f);
        if (cx_issnan(b0) || cx_issnan(b1)) cx_fp_set_exception(f, CX_FPSCR_VXSNAN);
        p0 = cx_approx_recip(b0);
        p1 = cx_approx_recip(b1);
        set_both(c, d, p0, p1);
        fprf_single(c, (float)p0);
        if (RCBIT(i)) update_cr1(c);
        return;
    }
    case 25:
        r0 = force_single(c, *f, cx_fp_mul_s(f, a0, force25(c, c0)).value);
        r1 = force_single(c, *f, cx_fp_mul_s(f, a1, force25(c, c1)).value);
        break;
    case 26:
        if (b0 == 0.0 || b1 == 0.0)
        {
            cx_fp_set_exception(f, CX_FPSCR_ZX);
            cx_fp_clear_fifr(f);
        }
        if (b0 < 0.0 || b1 < 0.0)
        {
            cx_fp_set_exception(f, CX_FPSCR_VXSQRT);
            cx_fp_clear_fifr(f);
        }
        if (cx_isnan(b0) || cx_isinf(b0) || cx_isnan(b1) || cx_isinf(b1)) cx_fp_clear_fifr(f);
        if (cx_issnan(b0) || cx_issnan(b1)) cx_fp_set_exception(f, CX_FPSCR_VXSNAN);
        r0 = force_single(c, *f, cx_approx_rsqrt(b0));
        r1 = force_single(c, *f, cx_approx_rsqrt(b1));
        break;
    case 28:
        r0 = force_single(c, *f, cx_fp_madd(f, a0, c0, b0, 1, madd_mode(c, 1)).value);
        r1 = force_single(c, *f, cx_fp_madd(f, a1, c1, b1, 1, madd_mode(c, 1)).value);
        break;
    case 29:
        r0 = force_single(c, *f, cx_fp_madd(f, a0, c0, b0, 0, madd_mode(c, 1)).value);
        r1 = force_single(c, *f, cx_fp_madd(f, a1, c1, b1, 0, madd_mode(c, 1)).value);
        break;
    case 30:
    case 31:
    {
        int sub = XO5(i) == 30;
        float t0 = force_single(c, *f, cx_fp_madd(f, a0, c0, b0, sub, madd_mode(c, 1)).value);
        float t1 = force_single(c, *f, cx_fp_madd(f, a1, c1, b1, sub, madd_mode(c, 1)).value);
        r0 = cx_isnanf(t0) ? t0 : -t0;
        r1 = cx_isnanf(t1) ? t1 : -t1;
        break;
    }
    default: illegal(c, i); return;
    }
    set_both(c, d, r0, r1);
    fprf_single(c, r0);
    if (RCBIT(i)) update_cr1(c);
}

static void op4(CxGekko *c, u32 i)
{
    u32 d = RD(i), b = RB(i), a = RA(i);
    switch (XO5(i))
    {
    case 6:
    case 7:
    {
        int update = (i >> 6) & 1;
        u32 ea = update ? c->gpr[a] + c->gpr[b] : (a ? c->gpr[a] : 0) + c->gpr[b];
        if (fp_unavailable(c)) return;
        if (XO5(i) == 6) psq_load(c, d, ea, (i >> 7) & 7, (i >> 10) & 1);
        else psq_store(c, d, ea, (i >> 7) & 7, (i >> 10) & 1);
        if (!mem_failed(c) && update) c->gpr[a] = ea;
        return;
    }
    case 22:
        if (XO10(i) != 1014) break;
        if (!(c->spr[CX_SPR_HID2] & CX_HID2_LCE))
        {
            cx_gekko_program_exception(c, CX_PROG_ILLEGAL);
            return;
        }
        if (!(c->spr[CX_SPR_HID0] & CX_HID0_DCE))
        {
            cx_gekko_alignment(c, ea_x(c, i));
            return;
        }
        zero_line(c, ea_x(c, i));
        return;
    case 0: case 8: case 16:
        if (fp_unavailable(c)) return;
        switch (XO10(i))
        {
        case 0: fcompare(c, i, ps0d(c, a), ps0d(c, b), 0); return;
        case 32: fcompare(c, i, ps0d(c, a), ps0d(c, b), 1); return;
        case 64: fcompare(c, i, ps1d(c, a), ps1d(c, b), 0); return;
        case 96: fcompare(c, i, ps1d(c, a), ps1d(c, b), 1); return;
        case 40: c->ps0[d] = c->ps0[b] ^ CX_DOUBLE_SIGN; c->ps1[d] = c->ps1[b] ^ CX_DOUBLE_SIGN; break;
        case 72: c->ps0[d] = c->ps0[b]; c->ps1[d] = c->ps1[b]; break;
        case 136: c->ps0[d] = c->ps0[b] | CX_DOUBLE_SIGN; c->ps1[d] = c->ps1[b] | CX_DOUBLE_SIGN; break;
        case 264: c->ps0[d] = c->ps0[b] & ~CX_DOUBLE_SIGN; c->ps1[d] = c->ps1[b] & ~CX_DOUBLE_SIGN; break;
        case 528: { u64 x = c->ps0[a], y = c->ps0[b]; c->ps0[d] = x; c->ps1[d] = y; break; }
        case 560: { u64 x = c->ps0[a], y = c->ps1[b]; c->ps0[d] = x; c->ps1[d] = y; break; }
        case 592: { u64 x = c->ps1[a], y = c->ps0[b]; c->ps0[d] = x; c->ps1[d] = y; break; }
        case 624: { u64 x = c->ps1[a], y = c->ps1[b]; c->ps0[d] = x; c->ps1[d] = y; break; }
        default: illegal(c, i); return;
        }
        if (RCBIT(i)) update_cr1(c);
        return;
    default:
        if (fp_unavailable(c)) return;
        ps_arith(c, i);
        return;
    }
    illegal(c, i);
}

static void op19(CxGekko *c, u32 i)
{
    u32 d = RD(i), a = RA(i), b = RB(i), x, y, r;
    switch (XO10(i))
    {
    case 0:
        set_cr_field(c, CRFD(i), (c->cr >> (28 - CRFS(i) * 4)) & 0xF);
        return;
    case 16:
    {
        u32 target = c->lr & ~3u, bo = d;
        int ctrOk, condOk;
        if (!(bo & 4)) c->ctr--;
        ctrOk = (bo & 4) || ((c->ctr != 0) ^ ((bo >> 1) & 1));
        condOk = (bo & 16) || (cr_bit(c, a) == ((bo >> 3) & 1));
        if (ctrOk && condOk) c->npc = target;
        if (i & 1) c->lr = c->pc + 4;
        return;
    }
    case 528:
    {
        u32 bo = d;
        if ((bo & 16) || (cr_bit(c, a) == ((bo >> 3) & 1))) c->npc = c->ctr & ~3u;
        if (i & 1) c->lr = c->pc + 4;
        return;
    }
    case 50:
        if (privileged(c)) return;
        {
            u32 old = c->msr;
            c->msr = (c->msr & ~0x87C0FFFFu) | (c->spr[CX_SPR_SRR1] & 0x87C0FFFFu);
            c->msr &= 0xFFFBFFFFu;
            if (g_cxCore2On && ((old ^ c->msr) & CX_MSR_EE)) cx_core2_ee(c, old);
        }
        c->npc = c->spr[CX_SPR_SRR0];
#if !defined(_XBOX)
        {
            static int s_left = -2;
            if (s_left == -2) s_left = getenv("CX_RFI_LOG") ? atoi(getenv("CX_RFI_LOG")) : 0;
            if (s_left > 0)
            {
                s_left--;
                CX_INFO("[gekko] rfi at %08X to %08X (msr %04X, lr %08X)", c->pc, c->npc, c->msr & 0xFFFF, c->lr);
            }
        }
#endif
        return;
    case 150:
        return;
    }
    x = cr_bit(c, a);
    y = cr_bit(c, b);
    switch (XO10(i))
    {
    case 257: r = x & y; break;
    case 129: r = x & !y; break;
    case 289: r = !(x ^ y); break;
    case 225: r = !(x & y); break;
    case 33: r = !(x | y); break;
    case 449: r = x | y; break;
    case 417: r = x | !y; break;
    case 193: r = x ^ y; break;
    default: illegal(c, i); return;
    }
    set_cr_bit(c, d, r);
}

static void op31(CxGekko *c, u32 i)
{
    u32 d = RD(i), a = RA(i), b = RB(i), xo = XO10(i), r;
    switch (xo)
    {
    case 266: case 266 + 512: case 10: case 10 + 512: case 138: case 138 + 512: case 234: case 234 + 512:
    case 202: case 202 + 512: case 40: case 40 + 512: case 8: case 8 + 512: case 136: case 136 + 512:
    case 232: case 232 + 512: case 200: case 200 + 512: case 104: case 104 + 512: case 235: case 235 + 512:
    case 491: case 491 + 512: case 459: case 459 + 512: case 75: case 11:
        arith31(c, i, xo & 0x1FF);
        return;

    case 0: case 32:
    {
        u32 x = c->gpr[a], y = c->gpr[b], v;
        if (xo == 0) v = (s32)x < (s32)y ? 8 : (s32)x > (s32)y ? 4 : 2;
        else v = x < y ? 8 : x > y ? 4 : 2;
        set_cr_field(c, CRFD(i), v | ((c->xer & XER_SO) ? 1 : 0));
        return;
    }
    case 4:
    {
        s32 x = (s32)c->gpr[a], y = (s32)c->gpr[b];
        u32 to = d;
        if (((to & 16) && x < y) || ((to & 8) && x > y) || ((to & 4) && x == y) ||
            ((to & 2) && (u32)x < (u32)y) || ((to & 1) && (u32)x > (u32)y))
            cx_gekko_program_exception(c, CX_PROG_TRAP);
        return;
    }
    case 28: r = c->gpr[d] & c->gpr[b]; break;
    case 60: r = c->gpr[d] & ~c->gpr[b]; break;
    case 284: r = ~(c->gpr[d] ^ c->gpr[b]); break;
    case 476: r = ~(c->gpr[d] & c->gpr[b]); break;
    case 124: r = ~(c->gpr[d] | c->gpr[b]); break;
    case 444: r = c->gpr[d] | c->gpr[b]; break;
    case 412: r = c->gpr[d] | ~c->gpr[b]; break;
    case 316: r = c->gpr[d] ^ c->gpr[b]; break;
    case 26: r = clz32(c->gpr[d]); break;
    case 954: r = (u32)(s32)(s8)c->gpr[d]; break;
    case 922: r = (u32)(s32)(s16)c->gpr[d]; break;
    case 24:
    {
        u32 n = c->gpr[b] & 0x3F;
        r = n & 32 ? 0 : c->gpr[d] << n;
        break;
    }
    case 536:
    {
        u32 n = c->gpr[b] & 0x3F;
        r = n & 32 ? 0 : c->gpr[d] >> n;
        break;
    }
    case 792:
    {
        u32 n = c->gpr[b] & 0x3F;
        s32 s = (s32)c->gpr[d];
        if (n & 32)
        {
            r = s < 0 ? 0xFFFFFFFFu : 0;
            set_ca(c, s < 0);
        }
        else
        {
            r = (u32)(s >> n);
            set_ca(c, s < 0 && n > 0 && ((u32)s << (32 - n)) != 0);
        }
        break;
    }
    case 824:
    {
        u32 n = b;
        s32 s = (s32)c->gpr[d];
        r = (u32)(s >> n);
        set_ca(c, s < 0 && n > 0 && ((u32)s << (32 - n)) != 0);
        break;
    }

    case 19: c->gpr[d] = c->cr; return;
    case 144:
    {
        u32 crm = (i >> 12) & 0xFF, m = 0, k;
        for (k = 0; k < 8; k++)
            if (crm & (1u << k)) m |= 0xFu << (k * 4);
        c->cr = (c->cr & ~m) | (c->gpr[d] & m);
        return;
    }
    case 512:
        set_cr_field(c, CRFD(i), c->xer >> 28);
        c->xer &= ~(XER_SO | XER_OV | XER_CA);
        return;
    case 83: if (!privileged(c)) c->gpr[d] = c->msr; return;
    case 146:
        if (privileged(c)) return;
        {
            u32 old = c->msr;
            c->msr = c->gpr[d];
            if (g_cxCore2On && ((old ^ c->msr) & CX_MSR_EE)) cx_core2_ee(c, old);
        }
        check_fp_exceptions(c);
        return;
    case 339: case 371: mfspr(c, i); return;
    case 467: mtspr(c, i); return;
    case 595: if (!privileged(c)) c->gpr[d] = c->sr[a & 15]; return;
    case 659: if (!privileged(c)) c->gpr[d] = c->sr[c->gpr[b] >> 28]; return;
    case 210: if (!privileged(c)) { c->sr[a & 15] = c->gpr[d]; cx_gekko_vm_flush(c, 1, 0); } return;
    case 242: if (!privileged(c)) { c->sr[c->gpr[b] >> 28] = c->gpr[d]; cx_gekko_vm_flush(c, 1, 0); } return;
    case 306: if (!privileged(c)) cx_gekko_vm_flush(c, 0, c->gpr[b]); return;
    case 566: privileged(c); return;
    case 598: case 854: return;
    case 54: case 86:
        if (g_cxGpuFlush)
        {
            u32 phys;
            if (!cx_gekko_translate(c, ea_x(c, i), 1, 0, &phys)) cx_bus_host_flush(c->bus, phys & ~31u, 32);
        }
        return;
    case 246: case 278: return;
    case 470: privileged(c); return;
    case 982:
        {
            u32 phys;
            if (g_cxIcbiLog > 0 && c->pc < 0x81200000u)
            {
                static u32 lastPage = 0xFFFFFFFFu;
                if ((ea_x(c, i) >> 12) != lastPage)
                {
                    lastPage = ea_x(c, i) >> 12;
                    g_cxIcbiLog--;
                    CX_INFO("[icbi] %08X at pc %08X lr %08X msr %04X", ea_x(c, i), c->pc, c->lr, c->msr & 0xFFFF);
                }
            }
            if (!cx_gekko_translate(c, ea_x(c, i) & ~31u, 0, 0, &phys) && c->bus->codeMap)
            {
                g_cxCodeSrc = CX_CODE_SRC_ICBI;
                cx_bus_code_written(c->bus, phys, 32);
                g_cxCodeSrc = 0;
            }
        }
        return;
    case 1014:
        if (!(c->spr[CX_SPR_HID0] & CX_HID0_DCE))
        {
            cx_gekko_alignment(c, ea_x(c, i));
            return;
        }
        if (((ea_x(c, i) ^ c->pc) & ~31u) == 0) cx_gekko_ic_keep(c, c->pc);
        zero_line(c, ea_x(c, i));
        return;

    case 23: load_int(c, i, ea_x(c, i), 4, 0, 0, 0); return;
    case 55: load_int(c, i, ea_x(c, i), 4, 0, 1, 0); return;
    case 87: load_int(c, i, ea_x(c, i), 1, 0, 0, 0); return;
    case 119: load_int(c, i, ea_x(c, i), 1, 0, 1, 0); return;
    case 279: load_int(c, i, ea_x(c, i), 2, 0, 0, 0); return;
    case 311: load_int(c, i, ea_x(c, i), 2, 0, 1, 0); return;
    case 343: load_int(c, i, ea_x(c, i), 2, 1, 0, 0); return;
    case 375: load_int(c, i, ea_x(c, i), 2, 1, 1, 0); return;
    case 534: load_int(c, i, ea_x(c, i), 4, 0, 0, 1); return;
    case 790: load_int(c, i, ea_x(c, i), 2, 0, 0, 1); return;
    case 310: load_int(c, i, ea_x(c, i), 4, 0, 0, 0); return;
    case 151: store_int(c, i, ea_x(c, i), 4, 0, 0); return;
    case 183: store_int(c, i, ea_x(c, i), 4, 1, 0); return;
    case 215: store_int(c, i, ea_x(c, i), 1, 0, 0); return;
    case 247: store_int(c, i, ea_x(c, i), 1, 1, 0); return;
    case 407: store_int(c, i, ea_x(c, i), 2, 0, 0); return;
    case 439: store_int(c, i, ea_x(c, i), 2, 1, 0); return;
    case 662: store_int(c, i, ea_x(c, i), 4, 0, 1); return;
    case 918: store_int(c, i, ea_x(c, i), 2, 0, 1); return;
    case 438: store_int(c, i, ea_x(c, i), 4, 0, 0); return;
    case 20:
    {
        u32 ea = ea_x(c, i), v;
        if (ea & 3)
        {
            cx_gekko_alignment(c, ea);
            return;
        }
        v = cx_gekko_read(c, ea, 4);
        if (mem_failed(c)) return;
        c->gpr[d] = v;
        c->reserve = 1;
        c->reserveAddr = ea;
        return;
    }
    case 150:
    {
        u32 ea = ea_x(c, i);
        if (ea & 3)
        {
            cx_gekko_alignment(c, ea);
            return;
        }
        if (c->reserve && ea == c->reserveAddr)
        {
            cx_gekko_write(c, ea, c->gpr[d], 4);
            if (!mem_failed(c))
            {
                c->reserve = 0;
                set_cr_field(c, 0, 2 | ((c->xer & XER_SO) ? 1 : 0));
                return;
            }
        }
        set_cr_field(c, 0, (c->xer & XER_SO) ? 1 : 0);
        return;
    }
    case 533: load_string(c, i, ea_x(c, i), c->xer & 0x7F); return;
    case 597: load_string(c, i, a ? c->gpr[a] : 0, b ? b : 32); return;
    case 661: store_string(c, i, ea_x(c, i), c->xer & 0x7F); return;
    case 725: store_string(c, i, a ? c->gpr[a] : 0, b ? b : 32); return;

    case 535: if (!fp_unavailable(c)) load_fp(c, i, ea_x(c, i), 0, 0); return;
    case 567: if (!fp_unavailable(c)) load_fp(c, i, ea_x(c, i), 0, 1); return;
    case 599: if (!fp_unavailable(c)) load_fp(c, i, ea_x(c, i), 1, 0); return;
    case 631: if (!fp_unavailable(c)) load_fp(c, i, ea_x(c, i), 1, 1); return;
    case 663: if (!fp_unavailable(c)) store_fp(c, i, ea_x(c, i), 1, 0); return;
    case 695: if (!fp_unavailable(c)) store_fp(c, i, ea_x(c, i), 1, 1); return;
    case 727: if (!fp_unavailable(c)) store_fp(c, i, ea_x(c, i), 2, 0); return;
    case 759: if (!fp_unavailable(c)) store_fp(c, i, ea_x(c, i), 2, 1); return;
    case 983: if (!fp_unavailable(c)) store_fp(c, i, ea_x(c, i), 0, 0); return;

    default:
        illegal(c, i);
        return;
    }
    c->gpr[a] = r;
    if (RCBIT(i)) update_cr0(c, r);
}

static int estimate_ok(double v, int root) { return v == v && v != 0.0 && !cx_isinf(v) && (!root || v > 0.0); }

u32 cx_jit_fpscr_bits(CxGekko *c, u32 i, u32 hostFpscr)
{
    if (g_cxFprf && c->fastFpu) c->spr[CX_SPR_FPRF_SHADOW] = hostFpscr & CX_FPRF_BITS;
    op63(c, i);
    return c->fpscr & 0xFC;
}

u32 cx_jit_mcrfs(CxGekko *c, u32 crfs, u32 hostFpscr)
{
    u32 shift = 4 * (7 - crfs), flags;
    if (g_cxFprf) c->fpscr = (c->fpscr & ~CX_FPRF_BITS) | (hostFpscr & CX_FPRF_BITS);
    flags = (c->fpscr >> shift) & 0xF;
    c->fpscr &= ~((0xFu << shift) & (CX_FPSCR_FX | CX_FPSCR_OX | CX_FPSCR_UX | CX_FPSCR_ZX | CX_FPSCR_XX | CX_FPSCR_VX_ANY));
    fpscr_written(c);
    return flags;
}

void cx_jit_fcmp_nan(CxGekko *c, u32 ordered, double a, double b)
{
    if (cx_issnan(a) || cx_issnan(b))
    {
        cx_fp_set_exception(&c->fpscr, CX_FPSCR_VXSNAN);
        if (ordered && !(c->fpscr & CX_FPSCR_VE)) cx_fp_set_exception(&c->fpscr, CX_FPSCR_VXVC);
    }
    else if (ordered)
        cx_fp_set_exception(&c->fpscr, CX_FPSCR_VXVC);
    c->fpscr = (c->fpscr & ~(0xFu << CX_FPSCR_FPRF_SHIFT)) | (1u << CX_FPSCR_FPRF_SHIFT);
}

int cx_interp_estimate(CxGekko *c, u32 i, const double *in, double *out)
{
    u32 opcd = OPCD(i), xo = XO5(i);
    if (RCBIT(i)) return 0;
    if (opcd == 59 && xo == 24)
    {
        double r;
        if (!estimate_ok(in[0], 0)) return 0;
        r = cx_approx_recip(in[0]);
        out[0] = out[1] = r;
        fprf_fast_single(c, (float)r);
        return 1;
    }
    if (opcd == 63 && xo == 26)
    {
        double r;
        if (!estimate_ok(in[0], 1)) return 0;
        r = cx_approx_rsqrt(in[0]);
        out[0] = r;
        fprf_fast_double(c, r);
        return 2;
    }
    if (opcd == 4 && xo == 24)
    {
        if (!estimate_ok(in[0], 0) || !estimate_ok(in[1], 0)) return 0;
        out[0] = cx_approx_recip(in[0]);
        out[1] = cx_approx_recip(in[1]);
        fprf_single(c, (float)out[0]);
        return 1;
    }
    if (opcd == 4 && xo == 26)
    {
        if (!estimate_ok(in[0], 1) || !estimate_ok(in[1], 1)) return 0;
        out[0] = force_single(c, c->fpscr, cx_approx_rsqrt(in[0]));
        out[1] = force_single(c, c->fpscr, cx_approx_rsqrt(in[1]));
        fprf_single(c, (float)out[0]);
        return 1;
    }
    return 0;
}

static double est_nan(void)
{
    union
    {
        u64 u;
        double d;
    } n;
    n.u = 0x7FF8000000000000ull;
    return n.d;
}

double cx_jit_est_recip(double v)
{
    if (!estimate_ok(v, 0)) return est_nan();
    return cx_approx_recip(v);
}

double cx_jit_est_rsqrt(double v)
{
    if (!estimate_ok(v, 1)) return est_nan();
    return cx_approx_rsqrt(v);
}

int cx_fast_fpu_op(u32 i)
{
    u32 xo = XO5(i);
    if (RCBIT(i)) return 0;
    switch (OPCD(i))
    {
    case 63:
        if (XO10(i) == 12 || XO10(i) == 14 || XO10(i) == 15) return 1;
        if (!(xo & 16)) return 0;
    case 59:
        return xo == 18 || xo == 20 || xo == 21 || xo == 25 || xo >= 28;
    case 4:
        return (xo >= 10 && xo <= 15) || xo == 18 || xo == 20 || xo == 21 || xo == 25 || xo >= 28;
    }
    return 0;
}

void cx_interp_execute(CxGekko *c, u32 i)
{
    u32 d = RD(i), a = RA(i);
    switch (OPCD(i))
    {
    case 3:
    {
        s32 x = (s32)c->gpr[a], y = (s32)SIMM(i);
        if (((d & 16) && x < y) || ((d & 8) && x > y) || ((d & 4) && x == y) ||
            ((d & 2) && (u32)x < (u32)y) || ((d & 1) && (u32)x > (u32)y))
            cx_gekko_program_exception(c, CX_PROG_TRAP);
        return;
    }
    case 4:
        if (c->fastFpu && cx_fast_fpu_op(i))
        {
            u32 f = c->fpscr;
            if (g_cxFprf) c->fpscr = (f & ~CX_FPRF_BITS) | (c->spr[CX_SPR_FPRF_SHADOW] & CX_FPRF_BITS);
            if (g_cxFastIgnoreEnables) c->fpscr &= ~CX_FPSCR_ANY_E;
            op4(c, i);
            if (g_cxFprf) c->spr[CX_SPR_FPRF_SHADOW] = c->fpscr & CX_FPRF_BITS;
            if (!g_cxFastKeepFlags) c->fpscr = f;
            else c->fpscr = (c->fpscr & ~CX_FPSCR_ANY_E) | (f & CX_FPSCR_ANY_E);
        }
        else
            op4(c, i);
        break;
    case 7: c->gpr[d] = c->gpr[a] * SIMM(i); return;
    case 8:
    {
        u32 imm = SIMM(i), x = c->gpr[a];
        c->gpr[d] = imm - x;
        set_ca(c, x == 0 || carry(0 - x, imm));
        return;
    }
    case 10:
    {
        u32 x = c->gpr[a], y = UIMM(i);
        set_cr_field(c, CRFD(i), (x < y ? 8 : x > y ? 4 : 2) | ((c->xer & XER_SO) ? 1 : 0));
        return;
    }
    case 11:
    {
        s32 x = (s32)c->gpr[a], y = (s32)SIMM(i);
        set_cr_field(c, CRFD(i), (x < y ? 8 : x > y ? 4 : 2) | ((c->xer & XER_SO) ? 1 : 0));
        return;
    }
    case 12:
    case 13:
    {
        u32 x = c->gpr[a], imm = SIMM(i);
        c->gpr[d] = x + imm;
        set_ca(c, carry(x, imm));
        if (OPCD(i) == 13) update_cr0(c, c->gpr[d]);
        return;
    }
    case 14: c->gpr[d] = (a ? c->gpr[a] : 0) + SIMM(i); return;
    case 15: c->gpr[d] = (a ? c->gpr[a] : 0) + (UIMM(i) << 16); return;
    case 16:
    {
        u32 target = (u32)(s32)(s16)(i & 0xFFFC);
        if (!(i & 2)) target += c->pc;
        bc(c, i, target);
        return;
    }
    case 17:
        c->exceptions |= CX_EXC_SYSCALL;
        return;
    case 18:
    {
        u32 target = i & 0x03FFFFFC;
        if (target & 0x02000000) target |= 0xFC000000u;
        if (!(i & 2)) target += c->pc;
        if (i & 1) c->lr = c->pc + 4;
        c->npc = target;
        return;
    }
    case 19: op19(c, i); return;
    case 20:
    {
        u32 m = rot_mask(RC(i), (i >> 1) & 31);
        c->gpr[a] = (c->gpr[a] & ~m) | (rotl(c->gpr[d], RB(i)) & m);
        if (RCBIT(i)) update_cr0(c, c->gpr[a]);
        return;
    }
    case 21:
        c->gpr[a] = rotl(c->gpr[d], RB(i)) & rot_mask(RC(i), (i >> 1) & 31);
        if (RCBIT(i)) update_cr0(c, c->gpr[a]);
        return;
    case 23:
        c->gpr[a] = rotl(c->gpr[d], c->gpr[RB(i)] & 31) & rot_mask(RC(i), (i >> 1) & 31);
        if (RCBIT(i)) update_cr0(c, c->gpr[a]);
        return;
    case 24: c->gpr[a] = c->gpr[d] | UIMM(i); return;
    case 25: c->gpr[a] = c->gpr[d] | (UIMM(i) << 16); return;
    case 26: c->gpr[a] = c->gpr[d] ^ UIMM(i); return;
    case 27: c->gpr[a] = c->gpr[d] ^ (UIMM(i) << 16); return;
    case 28: c->gpr[a] = c->gpr[d] & UIMM(i); update_cr0(c, c->gpr[a]); return;
    case 29: c->gpr[a] = c->gpr[d] & (UIMM(i) << 16); update_cr0(c, c->gpr[a]); return;
    case 31: op31(c, i); return;
    case 32: load_int(c, i, ea_d(c, i), 4, 0, 0, 0); return;
    case 33: load_int(c, i, ea_d(c, i), 4, 0, 1, 0); return;
    case 34: load_int(c, i, ea_d(c, i), 1, 0, 0, 0); return;
    case 35: load_int(c, i, ea_d(c, i), 1, 0, 1, 0); return;
    case 40: load_int(c, i, ea_d(c, i), 2, 0, 0, 0); return;
    case 41: load_int(c, i, ea_d(c, i), 2, 0, 1, 0); return;
    case 42: load_int(c, i, ea_d(c, i), 2, 1, 0, 0); return;
    case 43: load_int(c, i, ea_d(c, i), 2, 1, 1, 0); return;
    case 36: store_int(c, i, ea_d(c, i), 4, 0, 0); return;
    case 37: store_int(c, i, ea_d(c, i), 4, 1, 0); return;
    case 38: store_int(c, i, ea_d(c, i), 1, 0, 0); return;
    case 39: store_int(c, i, ea_d(c, i), 1, 1, 0); return;
    case 44: store_int(c, i, ea_d(c, i), 2, 0, 0); return;
    case 45: store_int(c, i, ea_d(c, i), 2, 1, 0); return;
    case 46:
    {
        u32 ea = ea_d(c, i), regs[32], r;
        if (ea & 3)
        {
            cx_gekko_alignment(c, ea);
            return;
        }
        memcpy(regs, c->gpr, sizeof(regs));
        for (r = d; r < 32; r++, ea += 4)
        {
            regs[r] = cx_gekko_read(c, ea, 4);
            if (mem_failed(c)) return;
        }
        memcpy(c->gpr, regs, sizeof(regs));
        return;
    }
    case 47:
    {
        u32 ea = ea_d(c, i), r;
        if (ea & 3)
        {
            cx_gekko_alignment(c, ea);
            return;
        }
        for (r = d; r < 32; r++, ea += 4)
        {
            cx_gekko_write(c, ea, c->gpr[r], 4);
            if (mem_failed(c)) return;
        }
        return;
    }
    case 48: if (!fp_unavailable(c)) load_fp(c, i, ea_d(c, i), 0, 0); return;
    case 49: if (!fp_unavailable(c)) load_fp(c, i, ea_d(c, i), 0, 1); return;
    case 50: if (!fp_unavailable(c)) load_fp(c, i, ea_d(c, i), 1, 0); return;
    case 51: if (!fp_unavailable(c)) load_fp(c, i, ea_d(c, i), 1, 1); return;
    case 52: if (!fp_unavailable(c)) store_fp(c, i, ea_d(c, i), 1, 0); return;
    case 53: if (!fp_unavailable(c)) store_fp(c, i, ea_d(c, i), 1, 1); return;
    case 54: if (!fp_unavailable(c)) store_fp(c, i, ea_d(c, i), 2, 0); return;
    case 55: if (!fp_unavailable(c)) store_fp(c, i, ea_d(c, i), 2, 1); return;
    case 56: case 57: case 60: case 61:
    {
        u32 off = (u32)(((s32)(i << 20)) >> 20);
        int update = OPCD(i) & 1;
        u32 ea = update ? c->gpr[a] + off : (a ? c->gpr[a] : 0) + off;
        if (fp_unavailable(c)) return;
        if (!(c->spr[CX_SPR_HID2] & CX_HID2_LSQE))
        {
            cx_gekko_program_exception(c, CX_PROG_ILLEGAL);
            return;
        }
        if (OPCD(i) < 60) psq_load(c, d, ea, (i >> 12) & 7, (i >> 15) & 1);
        else psq_store(c, d, ea, (i >> 12) & 7, (i >> 15) & 1);
        if (!mem_failed(c) && update) c->gpr[a] = ea;
        return;
    }
    case 59:
    case 63:
        if (c->fastFpu && cx_fast_fpu_op(i))
        {
            u32 f = c->fpscr;
            if (g_cxFprf) c->fpscr = (f & ~CX_FPRF_BITS) | (c->spr[CX_SPR_FPRF_SHADOW] & CX_FPRF_BITS);
            if (g_cxFastIgnoreEnables) c->fpscr &= ~CX_FPSCR_ANY_E;
            if (OPCD(i) == 59) op59(c, i);
            else op63(c, i);
            if (g_cxFprf) c->spr[CX_SPR_FPRF_SHADOW] = c->fpscr & CX_FPRF_BITS;
            if (!g_cxFastKeepFlags) c->fpscr = f;
            else c->fpscr = (c->fpscr & ~CX_FPSCR_ANY_E) | (f & CX_FPSCR_ANY_E);
        }
        else if (OPCD(i) == 59)
            op59(c, i);
        else
            op63(c, i);
        break;
    default:
        illegal(c, i);
        return;
    }
    check_fp_exceptions(c);
}
