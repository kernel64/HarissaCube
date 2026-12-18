// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_hw.h"

#include <stdlib.h>
#include <string.h>

#include "../common/cx_endian.h"
#include "../common/cx_log.h"

enum
{
    N = 0x50,

    V_ENABLED = 0x00, V_DONE = 0x01, V_RATIO = 0x02, V_RESET = 0x04, V_END_REACHED = 0x05, V_USE_CONST = 0x06,
    V_CHANNELS = 0x08,
    V_DOLBY_POS = 0x28, V_DOLBY_REVERB = 0x29, V_DOLBY_CUR = 0x2A, V_DOLBY_TARGET = 0x2B, V_USE_DOLBY = 0x2C,
    V_POS_FRAC = 0x30, V_AFC_REMAINING = 0x32, V_CONST_SAMPLE = 0x33, V_CUR_POS_H = 0x34, V_CUR_POS_L = 0x35,
    V_BEFORE_LOOP = 0x36, V_ARAM_H = 0x38, V_ARAM_L = 0x39, V_REMAINING_H = 0x3A, V_REMAINING_L = 0x3B,
    V_RESAMPLE_BUF = 0x3C, V_BQ_XN1 = 0x54, V_BQ_XN2 = 0x55, V_BQ_YN1 = 0x56, V_BQ_YN2 = 0x57,
    V_AFC_SAMPLES = 0x58, V_AFC_YN2 = 0x66, V_AFC_YN1 = 0x67, V_LP_YN1 = 0x68, V_LP_XN1 = 0x69,
    V_SOURCE = 0x80, V_LOOPING = 0x81, V_LOOP_YN1 = 0x82, V_LOOP_YN2 = 0x83, V_FILTERS = 0x84, V_END_REQUESTED = 0x85,
    V_LOOP_ADDR_H = 0x88, V_LOOP_ADDR_L = 0x89, V_LOOP_START_H = 0x8A, V_LOOP_START_L = 0x8B, V_BASE_H = 0x8C,
    V_BASE_L = 0x8D, V_BQ_BN1 = 0xA4, V_BQ_BN2 = 0xA5, V_BQ_AN1 = 0xA6, V_BQ_AN2 = 0xA7, V_LP_COEFF = 0xA8,
    V_WORDS = 0x170,

    SRC_SQUARE = 0, SRC_SAW = 1, SRC_SQUARE_25 = 3, SRC_PATTERN_1 = 4, SRC_AFC_LQ = 5, SRC_PATTERN_0 = 7,
    SRC_PCM8_ARAM = 8, SRC_AFC_HQ = 9, SRC_PATTERN_0_VAR = 10, SRC_PATTERN_2 = 11, SRC_PATTERN_3 = 12,
    SRC_PCM16_ARAM = 16, SRC_PCM16_MRAM = 33,

    B_FRONT_L = 0, B_FRONT_R, B_BACK_L, B_BACK_R, B_FRONT_L_REV, B_FRONT_R_REV, B_BACK_L_REV, B_BACK_R_REV, B_UNK0_REV,
    B_UNK1_REV, B_UNK0, B_UNK1, B_UNK2
};

CxZeldaProf g_cxZeldaProf;
static u64 s_zpT;
static void zp_start(void)
{
    if (g_cxZeldaProf.on) s_zpT = g_cxZeldaProf.clock();
}
static void zp_lap(int k)
{
    if (g_cxZeldaProf.on)
    {
        u64 t = g_cxZeldaProf.clock();
        g_cxZeldaProf.t[k] += t - s_zpT;
        s_zpT = t;
    }
}
#define ZP_COUNT(k) (g_cxZeldaProf.n[k] += g_cxZeldaProf.on ? 1 : 0)

static CX_INLINE s32 sat16(s32 x)
{
    const s32 hi = (0x7FFF - x) >> 31;
    const s32 lo = (x + 0x8000) >> 31;
    return (x & ~(hi | lo)) | (0x7FFF & hi) | (-0x8000 & lo);
}
static CX_INLINE s16 clamp16(s64 v) { return (s16)sat16((s32)v); }
static u32 get32(const u16 *v, int h) { return ((u32)v[h] << 16) | v[h + 1]; }
static void set32(u16 *v, int h, u32 x)
{
    v[h] = (u16)(x >> 16);
    v[h + 1] = (u16)x;
}

static void read_words(CxSystem *s, u32 addr, u16 *out, u32 n)
{
    u32 a = addr & g_cxRamMask, i;
    if (a + 2 * n - 1 <= g_cxRamMask)
    {
        const u8 *p = s->bus.ram + a;
#if CX_HOST_BIG_ENDIAN
        memcpy(out, p, 2 * n);
#else
        for (i = 0; i < n; i++) out[i] = cx_load_be16(p + 2 * i);
#endif
        return;
    }
    for (i = 0; i < n; i++) out[i] = cx_load_be16(cx_ram(s, addr + 2 * i));
}

static void write_words(CxSystem *s, u32 addr, const s16 *in, u32 n)
{
    u32 a = addr & g_cxRamMask, i;
    if (a + 2 * n - 1 <= g_cxRamMask)
    {
        u8 *p = s->bus.ram + a;
#if CX_HOST_BIG_ENDIAN
        memcpy(p, in, 2 * n);
#else
        for (i = 0; i < n; i++) cx_store_be16(p + 2 * i, (u16)in[i]);
#endif
        cx_bus_mark(&s->bus, a, 2 * n);
        return;
    }
    for (i = 0; i < n; i++) cx_store_be16(cx_ram(s, addr + 2 * i), (u16)in[i]);
}

static s16 *buffer_for_id(CxZeldaRender *r, u16 id)
{
    switch (id)
    {
    case 0x0D00: return r->buf[B_FRONT_L];
    case 0x0D60: return r->buf[B_FRONT_R];
    case 0x0F40: return r->buf[B_BACK_L];
    case 0x0CA0: return r->buf[B_BACK_R];
    case 0x0E80: return r->buf[B_FRONT_L_REV];
    case 0x0EE0: return r->buf[B_FRONT_R_REV];
    case 0x0C00: return r->buf[B_BACK_L_REV];
    case 0x0C50: return r->buf[B_BACK_R_REV];
    case 0x0DC0: return r->buf[B_UNK0_REV];
    case 0x0E20: return r->buf[B_UNK1_REV];
    case 0x09A0: return r->buf[B_UNK0];
    case 0x0FA0: return r->buf[B_UNK1];
    case 0x0B00: return r->buf[B_UNK2];
    }
    return NULL;
}

#define CX_DW_HEAD(p, i, n) while ((i) < (n) && ((size_t)((p) + (i)) & 7))

static void volume_in_place(s16 *b, u32 n, u16 vol, int shiftBits)
{
    u32 i = 0;
    const s32 v = vol;
    const int sh = 16 - shiftBits;
    CX_DW_HEAD(b, i, n)
    {
        b[i] = clamp16((b[i] * v) >> sh);
        i++;
    }
    for (; i + 4 <= n; i += 4)
    {
        s32 b0 = b[i], b1 = b[i + 1], b2 = b[i + 2], b3 = b[i + 3];
        b[i] = clamp16((b0 * v) >> sh);
        b[i + 1] = clamp16((b1 * v) >> sh);
        b[i + 2] = clamp16((b2 * v) >> sh);
        b[i + 3] = clamp16((b3 * v) >> sh);
    }
    for (; i < n; i++) b[i] = clamp16((b[i] * v) >> sh);
}

static void add_with_volume(s16 *dst, const s16 *src, u32 n, u16 vol)
{
    u32 i = 0;
    const s32 v = vol;
    CX_DW_HEAD(dst, i, n)
    {
        dst[i] = (s16)(dst[i] + clamp16((src[i] * v) >> 15));
        i++;
    }
    for (; i + 4 <= n; i += 4)
    {
        s32 d0 = dst[i], d1 = dst[i + 1], d2 = dst[i + 2], d3 = dst[i + 3];
        dst[i] = (s16)(d0 + clamp16((src[i] * v) >> 15));
        dst[i + 1] = (s16)(d1 + clamp16((src[i + 1] * v) >> 15));
        dst[i + 2] = (s16)(d2 + clamp16((src[i + 2] * v) >> 15));
        dst[i + 3] = (s16)(d3 + clamp16((src[i + 3] * v) >> 15));
    }
    for (; i < n; i++) dst[i] = (s16)(dst[i] + clamp16((src[i] * v) >> 15));
}

static CX_INLINE s64 pk_hi_lo(s32 hi, s32 lo) { return (s64)((u64)(s64)hi << 32) + lo; }
static CX_INLINE s64 pk_high(s64 p) { return (p - (s32)p) >> 32; }

static s32 add_with_ramp(s16 *dst, const s16 *src, s32 vol, s32 step)
{
    u32 i = 0;
    if (!vol && !step) return vol;
    CX_DW_HEAD(dst, i, N)
    {
        dst[i] = (s16)(dst[i] + (((vol >> 16) * src[i]) >> 16));
        vol += step;
        i++;
    }
    for (; i + 4 <= N; i += 4)
    {
        s32 d0 = dst[i], d1 = dst[i + 1], d2 = dst[i + 2], d3 = dst[i + 3];
        s32 v0 = vol, v1 = v0 + step, v2 = v1 + step, v3 = v2 + step;
        dst[i] = (s16)(d0 + (((v0 >> 16) * src[i]) >> 16));
        dst[i + 1] = (s16)(d1 + (((v1 >> 16) * src[i + 1]) >> 16));
        dst[i + 2] = (s16)(d2 + (((v2 >> 16) * src[i + 2]) >> 16));
        dst[i + 3] = (s16)(d3 + (((v3 >> 16) * src[i + 3]) >> 16));
        vol = v3 + step;
    }
    for (; i < N; i++)
    {
        dst[i] = (s16)(dst[i] + (((vol >> 16) * src[i]) >> 16));
        vol += step;
    }
    return vol;
}

static void add_with_ramp2(s16 *da, s16 *db, const s16 *src, s32 *volA, s32 stepA, s32 *volB, s32 stepB)
{
    u32 i = 0;
    s32 va = *volA, vb = *volB;
    if (da == db || (((size_t)da ^ (size_t)db) & 7))
    {
        *volA = add_with_ramp(da, src, va, stepA);
        *volB = add_with_ramp(db, src, vb, stepB);
        return;
    }
    CX_DW_HEAD(da, i, N)
    {
        s32 a0 = da[i], b0 = db[i];
        const s64 p = pk_hi_lo(va >> 16, vb >> 16) * src[i];
        da[i] = (s16)(a0 + (pk_high(p) >> 16));
        db[i] = (s16)(b0 + ((s32)p >> 16));
        va += stepA;
        vb += stepB;
        i++;
    }
    for (; i + 4 <= N; i += 4)
    {
        s32 a0 = da[i], a1 = da[i + 1], a2 = da[i + 2], a3 = da[i + 3];
        s32 b0 = db[i], b1 = db[i + 1], b2 = db[i + 2], b3 = db[i + 3];
        const s16 *x = src + i;
        s64 p0 = pk_hi_lo(va >> 16, vb >> 16) * x[0];
        s64 p1 = pk_hi_lo((va + stepA) >> 16, (vb + stepB) >> 16) * x[1];
        s64 p2 = pk_hi_lo((va + 2 * stepA) >> 16, (vb + 2 * stepB) >> 16) * x[2];
        s64 p3 = pk_hi_lo((va + 3 * stepA) >> 16, (vb + 3 * stepB) >> 16) * x[3];
        da[i] = (s16)(a0 + (pk_high(p0) >> 16));
        da[i + 1] = (s16)(a1 + (pk_high(p1) >> 16));
        da[i + 2] = (s16)(a2 + (pk_high(p2) >> 16));
        da[i + 3] = (s16)(a3 + (pk_high(p3) >> 16));
        db[i] = (s16)(b0 + ((s32)p0 >> 16));
        db[i + 1] = (s16)(b1 + ((s32)p1 >> 16));
        db[i + 2] = (s16)(b2 + ((s32)p2 >> 16));
        db[i + 3] = (s16)(b3 + ((s32)p3 >> 16));
        va += 4 * stepA;
        vb += 4 * stepB;
    }
    for (; i < N; i++)
    {
        s32 a0 = da[i], b0 = db[i];
        const s64 p = pk_hi_lo(va >> 16, vb >> 16) * src[i];
        da[i] = (s16)(a0 + (pk_high(p) >> 16));
        db[i] = (s16)(b0 + ((s32)p >> 16));
        va += stepA;
        vb += stepB;
    }
    *volA = va;
    *volB = vb;
}

struct ZrRamp
{
    s16 *dst;
    s32 vol, step;
};

static void run_ramps(ZrRamp *rp, int n, const s16 *in)
{
    int k = 0, m = 0, j;
    for (j = 0; j < n; j++)
        if (rp[j].vol || rp[j].step) rp[m++] = rp[j];
    for (; k + 2 <= m; k += 2) add_with_ramp2(rp[k].dst, rp[k + 1].dst, in, &rp[k].vol, rp[k].step, &rp[k + 1].vol, rp[k + 1].step);
    if (k < m) rp[k].vol = add_with_ramp(rp[k].dst, in, rp[k].vol, rp[k].step);
}

#if defined(_XBOX)
#include <ppcintrinsics.h>
static CX_INLINE double zr_bits_to_double(double bits) { return __fcfid(bits); }
static CX_INLINE double zr_double_to_bits(double d) { return __fctidz(d); }
#else
static CX_INLINE double zr_bits_to_double(double bits)
{
    s64 i;
    memcpy(&i, &bits, 8);
    return (double)i;
}
static CX_INLINE double zr_double_to_bits(double d)
{
    s64 i = (s64)d;
    double r;
    memcpy(&r, &i, 8);
    return r;
}
#endif

enum { RS_IN_MAX = 4 + 0x500 + 0x20 };
union ZrWords
{
    s64 i[RS_IN_MAX];
    double d[RS_IN_MAX];
};
static ZrWords s_rsIn, s_rsOut;
static void fir8(s16 *b, const u16 *rpb)
{
    ZrWords &x = s_rsIn, &o = s_rsOut;
    const double c0 = (s16)rpb[8], c1 = (s16)rpb[9], c2 = (s16)rpb[10], c3 = (s16)rpb[11], c4 = (s16)rpb[12],
                 c5 = (s16)rpb[13], c6 = (s16)rpb[14], c7 = (s16)rpb[15];
    int i;
    for (i = 0; i < N + 8; i++) x.i[i] = b[i];
    for (i = 0; i < N + 8; i++) x.d[i] = zr_bits_to_double(x.d[i]);
    for (i = 0; i < N; i += 2)
    {
        const double *y = x.d + i;
        double a0 = ((y[0] * c0 + y[1] * c1) + (y[2] * c2 + y[3] * c3)) + ((y[4] * c4 + y[5] * c5) + (y[6] * c6 + y[7] * c7));
        double a1 = ((y[1] * c0 + y[2] * c1) + (y[3] * c2 + y[4] * c3)) + ((y[5] * c4 + y[6] * c5) + (y[7] * c6 + y[8] * c7));
        o.d[i] = zr_double_to_bits(a0);
        o.d[i + 1] = zr_double_to_bits(a1);
    }
    for (i = 0; i < N; i++) b[i] = clamp16((s32)o.i[i] >> 15);
}

static void apply_reverb(CxSystem *s, int post)
{
    CxZeldaRender *r = &s->dsp.zelda.r;
    static const int bufs[4] = { B_UNK0_REV, B_UNK1_REV, B_FRONT_L_REV, B_FRONT_R_REV };
    int k;
    if (!r->reverbBase) return;
    for (k = 0; k < 4; k++)
    {
        u16 rpb[16];
        u32 mram;
        read_words(s, r->reverbBase + k * 32, rpb, 16);
        if (!rpb[0]) continue;
        mram = get32(rpb, 2) + r->reverbFrame[k] * N * 2;
        if (!post)
        {
            s16 b[N + 8];
            u16 raw[N];
            int i, d;
            for (i = 0; i < 8; i++) b[i] = r->reverbLast8[k][i];
            read_words(s, mram, raw, N);
            for (i = 0; i < N; i++) b[8 + i] = (s16)raw[i];
            for (i = 0; i < 8; i++) r->reverbLast8[k][i] = b[N + i];
            for (int pass = 0; pass < 2; pass++)
            {
                if (pass == 0 && (rpb[0] & 1)) fir8(b, rpb);
                if (pass == 0)
                    for (d = 0; d < 2; d++)
                    {
                        s16 *dst;
                        if (!rpb[4 + d * 2]) continue;
                        dst = buffer_for_id(r, rpb[4 + d * 2]);
                        if (dst) add_with_volume(dst, b, N, rpb[5 + d * 2]);
                    }
                if (pass == 1 && (rpb[0] & 2)) fir8(b, rpb);
            }
            memcpy(r->buf[bufs[k]], b, N * 2);
        }
        else
        {
            write_words(s, mram, r->buf[bufs[k]], N);
            r->reverbFrame[k] = (u16)((r->reverbFrame[k] + 1) % (rpb[1] ? rpb[1] : 1));
        }
    }
}

void cx_zelda_prepare_frame(CxSystem *s)
{
    CxZeldaRender *r = &s->dsp.zelda.r;
    s16 *p2, *p3, acc, step;
    s32 yn1, yn2, v;
    int i;
    if (r->prepared) return;
    zp_start();
    ZP_COUNT(0);
    memset(r->buf[B_FRONT_L], 0, N * 2);
    memset(r->buf[B_FRONT_R], 0, N * 2);
    volume_in_place(r->buf[B_BACK_L], N, 0x6784, 1);
    volume_in_place(r->buf[B_BACK_R], N, 0x6784, 1);
    apply_reverb(s, 0);
    add_with_volume(r->buf[B_FRONT_L_REV], r->buf[B_BACK_L_REV], N, 0x7FFF);
    add_with_volume(r->buf[B_FRONT_R_REV], r->buf[B_BACK_L_REV], N, 0xB820);
    add_with_volume(r->buf[B_FRONT_L_REV], r->buf[B_BACK_R_REV] + 0x28, 0x28, 0xB820);
    add_with_volume(r->buf[B_FRONT_R_REV], r->buf[B_BACK_R_REV] + 0x28, 0x28, 0x7FFF);
    memset(r->buf[B_BACK_L_REV], 0, N * 2);
    memset(r->buf[B_BACK_R_REV], 0, N * 2);
    p2 = r->patterns + 2 * 0x40;
    yn2 = p2[0x40 - 2];
    yn1 = p2[0x40 - 1];
    for (i = 0; i < 0x40; i += 2)
    {
        v = yn2 * yn1 - (p2[i] << 16);
        yn2 = yn1;
        yn1 = p2[i];
        p2[i] = (s16)(v >> 16);
        v = 2 * (yn2 * yn1 + (p2[i + 1] << 16));
        yn2 = yn1;
        yn1 = p2[i + 1];
        p2[i + 1] = (s16)(v >> 16);
    }
    p3 = r->patterns + 3 * 0x40;
    yn2 = p3[0x40 - 2];
    yn1 = p3[0x40 - 1];
    acc = (s16)yn1;
    step = (s16)(p3[0] + ((yn1 * yn2 + ((yn2 << 16) + yn1)) >> 16));
    step = (s16)((step & 0x1FF) | 0x2000);
    for (i = 0; i < 0x40; i++) p3[i] = (s16)(acc + (i + 1) * step);
    r->prepared = 1;
    zp_lap(0);
}

void cx_zelda_finalize_frame(CxSystem *s)
{
    CxZeldaRender *r = &s->dsp.zelda.r;
    zp_start();
    volume_in_place(r->buf[B_FRONT_L], N, r->outVolume, 4);
    volume_in_place(r->buf[B_FRONT_R], N, r->outVolume, 4);
    write_words(s, r->outL, r->buf[B_FRONT_L], N);
    write_words(s, r->outR, r->buf[B_FRONT_R], N);
    cx_bus_code_written(&s->bus, r->outL & 0x01FFFFFF, N * 2);
    cx_bus_code_written(&s->bus, r->outR & 0x01FFFFFF, N * 2);
    r->outL += N * 2;
    r->outR += N * 2;
    apply_reverb(s, 1);
    r->prepared = 0;
    zp_lap(1);
}

struct AramView
{
    const u8 *base;
    u32 off, mask;
};

static AramView aram_view(CxSystem *s)
{
    AramView w;
    if (s->dsp.zelda.flags & CX_ZELDA_NO_ARAM)
    {
        w.base = s->bus.ram;
        w.off = s->dsp.ax.compressorPos;
        w.mask = g_cxRamMask;
    }
    else
    {
        w.base = s->dsp.aram;
        w.off = 0;
        w.mask = 0xFFFFFF;
    }
    return w;
}

static void download_pcm(CxSystem *s, s16 *dst, u16 *v, u32 count, int bytes)
{
    if (v[V_DONE])
    {
        memset(dst, 0, count * 2);
        return;
    }
    if (v[V_RESET])
    {
        set32(v, V_REMAINING_H, get32(v, V_LOOP_START_H) - get32(v, V_CUR_POS_H));
        set32(v, V_ARAM_H, get32(v, V_BASE_H) + get32(v, V_CUR_POS_H) * bytes);
    }
    v[V_END_REACHED] = 0;
    while (count)
    {
        u32 n, i, a;
        if (v[V_END_REACHED])
        {
            v[V_END_REACHED] = 0;
            if (!v[V_LOOPING])
            {
                memset(dst, 0, count * 2);
                v[V_DONE] = 1;
                break;
            }
            set32(v, V_CUR_POS_H, get32(v, V_LOOP_ADDR_H));
            set32(v, V_REMAINING_H, get32(v, V_LOOP_START_H) - get32(v, V_CUR_POS_H));
            set32(v, V_ARAM_H, get32(v, V_BASE_H) + get32(v, V_CUR_POS_H) * bytes);
        }
        n = get32(v, V_REMAINING_H) < count ? get32(v, V_REMAINING_H) : count;
        a = get32(v, V_ARAM_H);
        {
            AramView w = aram_view(s);
            const u8 *base = w.base;
            const u32 off = w.off + a, mask = w.mask;
            if (bytes == 1)
                for (i = 0; i < n; i++) *dst++ = (s16)((s8)base[(off + i) & mask] << 8);
            else
                for (i = 0; i < n; i++) *dst++ = (s16)((base[(off + 2 * i) & mask] << 8) | base[(off + 2 * i + 1) & mask]);
        }
        set32(v, V_REMAINING_H, get32(v, V_REMAINING_H) - n);
        set32(v, V_ARAM_H, a + n * bytes);
        count -= n;
        if (!get32(v, V_REMAINING_H)) v[V_END_REACHED] = 1;
    }
}

static const s16 s_afcNibHQ[16] = { 0, 2048, 4096, 6144, 8192, 10240, 12288, 14336,
                                    -16384, -14336, -12288, -10240, -8192, -6144, -4096, -2048 };
static const s16 s_afcNibLQ[4] = { 0, 8192, -16384, -8192 };

static s32 s_afcScaledHQ[16][16], s_afcScaledLQ[16][4];
static int s_afcScaledReady;

static void afc_scaled_tables(void)
{
    int k, n;
    for (k = 0; k < 16; k++)
    {
        const s32 delta = (s16)(1 << k);
        for (n = 0; n < 16; n++) s_afcScaledHQ[k][n] = delta * s_afcNibHQ[n];
        for (n = 0; n < 4; n++) s_afcScaledLQ[k][n] = delta * s_afcNibLQ[n];
    }
    s_afcScaledReady = 1;
}

#define AFC_SAMPLE(dn)                                                    \
    do                                                                    \
    {                                                                     \
        const s64 p = ym * cm;                                            \
        s32 smp = (s32)((u32)(dn) + (u32)pk_high(p)) >> 11;               \
        smp = sat16(smp);                                                 \
        *dst++ = (s16)smp;                                                \
        yn2 = yn1;                                                        \
        yn1 = smp;                                                        \
        ym = pk_hi_lo(yn1, yn2);                                          \
    } while (0)

static void decode_afc(CxSystem *s, u16 *v, s16 *dst, u32 blocks)
{
    CxZeldaRender *r = &s->dsp.zelda.r;
    u32 a = get32(v, V_ARAM_H), b;
    u16 type = v[V_SOURCE];
    AramView w = aram_view(s);
    const u8 *base = w.base;
    const u32 off = w.off, mask = w.mask;
    const s16 *coeffs = r->afcCoeffs;
    s32 yn1 = (s16)v[V_AFC_YN1], yn2 = (s16)v[V_AFC_YN2];
    set32(v, V_ARAM_H, a + blocks * type);
    if (!blocks) return;
    if (!s_afcScaledReady) afc_scaled_tables();
    for (b = 0; b < blocks; b++)
    {
        u32 h = base[(off + a++) & mask];
        const s32 c1 = coeffs[(h & 0xF) * 2], c2 = coeffs[(h & 0xF) * 2 + 1];
        const s64 cm = pk_hi_lo(c2, c1);
        s64 ym = pk_hi_lo(yn1, yn2);
        int i;
        if (type == SRC_AFC_HQ)
        {
            const s32 *dn = s_afcScaledHQ[(h >> 4) & 0xF];
            for (i = 0; i < 8; i++)
            {
                u32 c = base[(off + a++) & mask];
                AFC_SAMPLE(dn[c >> 4]);
                AFC_SAMPLE(dn[c & 0xF]);
            }
        }
        else
        {
            const s32 *dn = s_afcScaledLQ[(h >> 4) & 0xF];
            for (i = 0; i < 4; i++)
            {
                u32 c = base[(off + a++) & mask];
                AFC_SAMPLE(dn[(c >> 6) & 3]);
                AFC_SAMPLE(dn[(c >> 4) & 3]);
                AFC_SAMPLE(dn[(c >> 2) & 3]);
                AFC_SAMPLE(dn[c & 3]);
            }
        }
    }
    v[V_AFC_YN2] = (u16)yn2;
    v[V_AFC_YN1] = (u16)yn1;
}

#undef AFC_SAMPLE

static void download_afc(CxSystem *s, s16 *dst, u16 *v, u32 count)
{
    s16 *afc = (s16 *)(v + V_AFC_SAMPLES);
    if (v[V_RESET])
    {
        v[V_AFC_YN1] = v[V_AFC_YN2] = 0;
        v[V_AFC_REMAINING] = 0;
        set32(v, V_REMAINING_H, get32(v, V_LOOP_START_H));
        set32(v, V_ARAM_H, get32(v, V_BASE_H));
    }
    if (v[V_DONE])
    {
        memset(dst, 0, count * 2);
        return;
    }
    if (v[V_AFC_REMAINING] > 0x10) v[V_AFC_REMAINING] = 0x10;
    for (;;)
    {
        u32 out = v[V_AFC_REMAINING] < count ? v[V_AFC_REMAINING] : count, i;
        s16 *base = afc + 0x10 - v[V_AFC_REMAINING];
        for (i = 0; i < out; i++) *dst++ = base[i];
        v[V_AFC_REMAINING] = (u16)(v[V_AFC_REMAINING] - out);
        count -= out;
        if (!count) return;
        if (count <= get32(v, V_REMAINING_H))
        {
            u32 blocks = (count + 0xF) >> 4, decoded = blocks << 4;
            if (decoded < get32(v, V_REMAINING_H))
            {
                v[V_AFC_REMAINING] = (u16)(decoded - count);
                set32(v, V_REMAINING_H, get32(v, V_REMAINING_H) - decoded);
            }
            else
            {
                v[V_AFC_REMAINING] = (u16)(get32(v, V_REMAINING_H) - count);
                set32(v, V_REMAINING_H, 0);
            }
            decode_afc(s, v, dst, blocks);
            if (v[V_AFC_REMAINING])
            {
                for (i = 0; i < 0x10; i++) afc[i] = dst[decoded - 0x10 + i];
                if (!get32(v, V_REMAINING_H) && get32(v, V_LOOP_START_H))
                {
                    s16 *b2 = afc + ((get32(v, V_LOOP_START_H) + 0xF) & 0xF);
                    for (i = 0; i < v[V_AFC_REMAINING]; i++) afc[0x10 - i - 1] = *b2--;
                }
            }
            return;
        }
        if (get32(v, V_REMAINING_H))
        {
            u32 rem = get32(v, V_REMAINING_H);
            count -= rem;
            decode_afc(s, v, dst, (rem + 0xF) >> 4);
            dst += rem;
        }
        if (!v[V_LOOPING])
        {
            v[V_DONE] = 1;
            memset(dst, 0, count * 2);
            return;
        }
        {
            u32 loopOff = (get32(v, V_LOOP_ADDR_H) >> 4) * v[V_SOURCE], remaining;
            set32(v, V_ARAM_H, get32(v, V_BASE_H) + loopOff);
            v[V_AFC_YN2] = v[V_LOOP_YN2];
            v[V_AFC_YN1] = v[V_LOOP_YN1];
            decode_afc(s, v, afc, 1);
            v[V_AFC_REMAINING] = (u16)(0x10 - (get32(v, V_LOOP_ADDR_H) & 0xF));
            remaining = get32(v, V_LOOP_START_H) - v[V_AFC_REMAINING] - get32(v, V_LOOP_ADDR_H);
            set32(v, V_REMAINING_H, remaining);
        }
    }
}

static void download_mram(CxSystem *s, s16 *dst, u16 *v, u32 count)
{
    u32 addr = get32(v, V_BASE_H) + v[V_CUR_POS_H] * 2, remaining = get32(v, V_REMAINING_H), i;
    if (count > remaining)
    {
        s16 last = 0;
        for (i = 0; i < remaining; i++) dst[i] = (s16)cx_load_be16(cx_ram(s, addr + 2 * i));
        if (remaining) last = dst[remaining - 1];
        for (i = remaining; i < count; i++) dst[i] = last;
        v[V_CUR_POS_H] = (u16)(v[V_CUR_POS_H] + remaining);
        set32(v, V_REMAINING_H, 0);
        v[V_DONE] = 1;
        return;
    }
    set32(v, V_REMAINING_H, remaining - count);
    v[V_BEFORE_LOOP] = (u16)(v[V_LOOP_START_H] - v[V_CUR_POS_H]);
    if (count <= v[V_BEFORE_LOOP])
    {
        for (i = 0; i < count; i++) dst[i] = (s16)cx_load_be16(cx_ram(s, addr + 2 * i));
        v[V_CUR_POS_H] = (u16)(v[V_CUR_POS_H] + count);
    }
    else
    {
        u32 before = v[V_BEFORE_LOOP], loop = get32(v, V_LOOP_ADDR_H);
        for (i = 0; i < before; i++) dst[i] = (s16)cx_load_be16(cx_ram(s, addr + 2 * i));
        set32(v, V_BASE_H, loop);
        v[V_CUR_POS_H] = (u16)(count - before);
        for (i = 0; i < v[V_CUR_POS_H]; i++) dst[before + i] = (s16)cx_load_be16(cx_ram(s, loop + 2 * i));
    }
}

static s64 s_rsPacked[64][2];
static s16 s_rsCoeffsOf[0x100];
static int s_rsCoeffsReady, s_rsUnsafe;

static void resample_coeffs(const CxZeldaRender *r)
{
    int i;
    if (s_rsCoeffsReady && !memcmp(s_rsCoeffsOf, r->resampleCoeffs, sizeof(s_rsCoeffsOf))) return;
    s_rsUnsafe = 0;
    for (i = 0; i < 64; i++)
    {
        const s16 *c = r->resampleCoeffs + i * 4;
        s_rsPacked[i][0] = pk_hi_lo(c[1], c[0]);
        s_rsPacked[i][1] = pk_hi_lo(c[3], c[2]);
        if ((c[0] == -0x8000 && c[1] == -0x8000) || (c[2] == -0x8000 && c[3] == -0x8000)) s_rsUnsafe = 1;
    }
    memcpy(s_rsCoeffsOf, r->resampleCoeffs, sizeof(s_rsCoeffsOf));
    s_rsCoeffsReady = 1;
}

void cx_zelda_render_check(CxSystem *s) { resample_coeffs(&s->dsp.zelda.r); }

static void resample(CxZeldaRender *r, u16 *v, const s16 *src, s16 *dst)
{
    u32 ratio = v[V_RATIO], pos = v[V_POS_FRAC], i;
    if ((ratio >> 12) >= 4)
        for (i = 0; i < N; i++)
        {
            pos += ratio;
            dst[i] = src[pos >> 12];
        }
    else
    {
        if (!s_rsCoeffsReady) resample_coeffs(r);
        if (s_rsUnsafe)
        {
            const s16 *coeffs = r->resampleCoeffs;
            for (i = 0; i < N; i++)
            {
                const s16 *c = coeffs + ((pos & 0xFFF) >> 6) * 4;
                const s16 *in = src + (pos >> 12);
                s32 p0 = (s32)c[0] * in[0], p1 = (s32)c[1] * in[1], p2 = (s32)c[2] * in[2], p3 = (s32)c[3] * in[3];
                s64 acc = ((s64)p0 + (s64)p1) + ((s64)p2 + (s64)p3);
                dst[i] = clamp16(acc >> 15);
                pos += ratio;
            }
        }
        else
            for (i = 0; i < N; i += 2)
            {
                const u32 q = pos + ratio;
                const s64 *c0 = s_rsPacked[(pos & 0xFFF) >> 6], *c1 = s_rsPacked[(q & 0xFFF) >> 6];
                const s16 *x0 = src + (pos >> 12), *x1 = src + (q >> 12);
                const s64 p00 = pk_hi_lo(x0[0], x0[1]) * c0[0], p01 = pk_hi_lo(x0[2], x0[3]) * c0[1];
                const s64 p10 = pk_hi_lo(x1[0], x1[1]) * c1[0], p11 = pk_hi_lo(x1[2], x1[3]) * c1[1];
                dst[i] = (s16)sat16((s32)((pk_high(p00) + pk_high(p01)) >> 15));
                dst[i + 1] = (s16)sat16((s32)((pk_high(p10) + pk_high(p11)) >> 15));
                pos = q + ratio;
            }
    }
    for (i = 0; i < 4; i++) v[V_RESAMPLE_BUF + i] = (u16)src[(pos >> 12) + i];
    v[V_CONST_SAMPLE] = (u16)dst[N - 1];
    v[V_POS_FRAC] = (u16)(pos & 0xFFF);
}

static void load_input(CxSystem *s, u16 *v, s16 *out)
{
    CxZeldaRender *r = &s->dsp.zelda.r;
    static s16 raw[4 + 0x500 + 0x20];
    u32 need, i;
    for (i = 0; i < 4; i++) raw[i] = (s16)v[V_RESAMPLE_BUF + i];
    if (v[V_USE_CONST])
    {
        for (i = 0; i < N; i++) out[i] = (s16)v[V_CONST_SAMPLE];
        zp_lap(4);
        return;
    }
    need = (v[V_POS_FRAC] + N * (u32)v[V_RATIO]) >> 12;
    if (need > 0x500 + 0x10) need = 0x500 + 0x10;
    switch (v[V_SOURCE])
    {
    case SRC_SQUARE: case SRC_SQUARE_25:
    {
        u32 shift = v[V_SOURCE] == SRC_SQUARE ? 1 : 2, mask = (1u << shift) - 1, ratio = (u32)v[V_RATIO] << (shift - 1);
        u32 pos = (u32)v[V_POS_FRAC] << shift;
        for (i = 0; i < N; i++)
        {
            out[i] = (s16)(((pos >> 16) & mask) ? 0xC000 : 0x4000);
            pos += ratio;
        }
        v[V_POS_FRAC] = (u16)((pos >> shift) & 0xFFFF);
        break;
    }
    case SRC_SAW:
    {
        u32 pos = v[V_POS_FRAC];
        for (i = 0; i < N; i++)
        {
            out[i] = (s16)(pos & 0xFFFF);
            pos += v[V_RATIO] >> 1;
        }
        v[V_POS_FRAC] = (u16)(pos & 0xFFFF);
        break;
    }
    case SRC_PATTERN_0: case SRC_PATTERN_0_VAR: case SRC_PATTERN_1: case SRC_PATTERN_2: case SRC_PATTERN_3:
    {
        u16 src = v[V_SOURCE];
        u32 idx = src == SRC_PATTERN_1 ? 1 : src == SRC_PATTERN_2 ? 2 : src == SRC_PATTERN_3 ? 3 : 0;
        int variable = src == SRC_PATTERN_0_VAR;
        const s16 *pat = r->patterns + idx * 0x40;
        u32 pos = (u32)v[V_POS_FRAC] << 6, step = (u32)v[V_RATIO] << 5;
        for (i = 0; i < N; i++)
        {
            out[i] = pat[pos >> 16];
            pos = (pos + step) % (0x40u << 16);
            if (variable) pos = ((pos << 10) + (u32)(r->buf[B_BACK_R][i] * (s32)v[V_RATIO])) >> 10;
        }
        v[V_POS_FRAC] = (u16)(pos >> 6);
        ZP_COUNT(6);
        break;
    }
    case SRC_PCM8_ARAM:
        download_pcm(s, raw + 4, v, need, 1);
        ZP_COUNT(4);
        zp_lap(3);
        resample(r, v, raw, out);
        break;
    case SRC_PCM16_ARAM:
        download_pcm(s, raw + 4, v, need, 2);
        ZP_COUNT(4);
        zp_lap(3);
        resample(r, v, raw, out);
        break;
    case SRC_AFC_HQ: case SRC_AFC_LQ:
        download_afc(s, raw + 4, v, need);
        ZP_COUNT(3);
        zp_lap(3);
        resample(r, v, raw, out);
        break;
    case SRC_PCM16_MRAM:
        download_mram(s, raw + 4, v, need);
        ZP_COUNT(5);
        zp_lap(3);
        resample(r, v, raw, out);
        break;
    default:
    {
        static u32 reported;
        if (reported++ < 4) CX_WARN("[dsp] Zelda: unknown sample source %04X", v[V_SOURCE]);
        memset(out, 0, N * 2);
        break;
    }
    }
    zp_lap(4);
}

static void fetch_vpb(CxSystem *s, u16 id, u16 *v)
{
    CxZelda *z = &s->dsp.zelda;
    u32 size = (z->flags & CX_ZELDA_TINY_VPB) ? 0x80 : 0xC0, i;
    memset(v + size, 0, (V_WORDS - size) * 2);
    read_words(s, z->r.vpbBase + id * size * 2, v, size);
    if (z->flags & CX_ZELDA_TINY_VPB)
    {
        for (i = 0; i < 0x40; i++) v[0x80 + i] = v[0x40 + i], v[0x40 + i] = 0;
        for (i = 0; i < 0x10; i++) v[0x58 + i] = v[0x30 + i], v[0x30 + i] = 0;
        for (i = 0; i < 0x18; i++) v[0x30 + i] = v[0x18 + i], v[0x18 + i] = 0;
    }
}

static void store_vpb(CxSystem *s, u16 id, u16 *v)
{
    CxZelda *z = &s->dsp.zelda;
    u32 size = (z->flags & CX_ZELDA_TINY_VPB) ? 0x80 : 0xC0, i;
    if (z->flags & CX_ZELDA_TINY_VPB)
    {
        for (i = 0; i < 0x18; i++) v[0x18 + i] = v[0x30 + i], v[0x30 + i] = 0;
        for (i = 0; i < 0x10; i++) v[0x30 + i] = v[0x58 + i], v[0x58 + i] = 0;
        for (i = 0; i < 0x40; i++) v[0x40 + i] = v[0x80 + i], v[0x80 + i] = 0;
    }
    write_words(s, z->r.vpbBase + id * size * 2, (const s16 *)v, size - 0x40);
}

void cx_zelda_add_voice(CxSystem *s, u16 id)
{
    CxZelda *z = &s->dsp.zelda;
    CxZeldaRender *r = &z->r;
    u16 v[V_WORDS];
    s16 in[N];
    u32 i;
    zp_start();
    fetch_vpb(s, id, v);
    ZP_COUNT(1);
    if (g_cxAxDebug > 0)
    {
        static u32 played[8], peak[8], done, off, lastFrame, mramBase, mramRatio, mramRemaining;
        u32 src = v[V_SOURCE], k = src == SRC_AFC_HQ ? 0 : src == SRC_AFC_LQ ? 1 : src == SRC_PCM8_ARAM ? 2 :
                  src == SRC_PCM16_ARAM ? 3 : src == SRC_PCM16_MRAM ? 4 : src == SRC_SQUARE || src == SRC_SQUARE_25 || src == SRC_SAW ? 5 : 6;
        if (!v[V_ENABLED]) off++;
        else if (v[V_DONE]) done++;
        else
        {
            played[k]++;
            if (k == 4) mramBase = get32(v, V_BASE_H), mramRatio = v[V_RATIO], mramRemaining = get32(v, V_REMAINING_H);
            load_input(s, v, in);
            for (i = 0; i < N; i++)
            {
                u32 a = (u32)(in[i] < 0 ? -in[i] : in[i]);
                if (a > peak[k]) peak[k] = a;
            }
            fetch_vpb(s, id, v);
        }
        if ((u32)s->frames - lastFrame >= 60)
        {
            lastFrame = (u32)s->frames;
            CX_INFO("[dsp] Zelda voices: AFC HQ %u (peak %u), AFC LQ %u (%u), PCM8 %u (%u), PCM16 %u (%u), RAM stream %u (%u; base %08X "
                    "ratio %04X remaining %u), synth %u (%u), other %u (%u); done %u, off %u",
                    played[0], peak[0], played[1], peak[1], played[2], peak[2], played[3], peak[3], played[4], peak[4], mramBase,
                    mramRatio, mramRemaining, played[5], peak[5], played[6], peak[6], done, off);
            memset(played, 0, sizeof(played));
            memset(peak, 0, sizeof(peak));
            done = off = 0;
        }
    }
    if (!v[V_ENABLED] || v[V_DONE])
    {
        zp_lap(2);
        return;
    }
    ZP_COUNT(2);
    zp_lap(2);
    load_input(s, v, in);
    if (v[V_LP_COEFF])
    {
        s32 yn1 = v[V_RESET] ? 0 : (s16)v[V_LP_YN1], xn1 = v[V_RESET] ? 0 : (s16)v[V_LP_XN1], c = v[V_LP_COEFF];
        for (i = 0; i < N; i++)
        {
            s32 x0 = in[i];
            s16 y0 = clamp16((((s64)(x0 - xn1) * c) >> 7) + yn1);
            in[i] = y0;
            yn1 = y0;
            xn1 = x0;
        }
        v[V_LP_YN1] = (u16)yn1;
        v[V_LP_XN1] = (u16)xn1;
    }
    if (((v[V_FILTERS] >> 5) & 1) &&
        (v[V_BQ_AN2] != 0 || v[V_BQ_AN1] != 0 || v[V_BQ_BN2] != 0 || v[V_BQ_BN1] != 0x7FFF))
    {
        s32 x1 = (s16)v[V_BQ_XN1], x2 = (s16)v[V_BQ_XN2], y1 = (s16)v[V_BQ_YN1], y2 = (s16)v[V_BQ_YN2];
        for (i = 0; i < N; i++)
        {
            s32 x0 = in[i];
            s64 t = (s64)(s16)v[V_BQ_BN1] * x1 + (s64)(s16)v[V_BQ_BN2] * x2 + (s64)(s16)v[V_BQ_AN1] * y1 +
                    (s64)(s16)v[V_BQ_AN2] * y2;
            s16 y0 = clamp16(t >> 15);
            in[i] = y0;
            x2 = x1;
            x1 = x0;
            y2 = y1;
            y1 = y0;
        }
        v[V_BQ_XN1] = (u16)x1;
        v[V_BQ_XN2] = (u16)x2;
        v[V_BQ_YN1] = (u16)y1;
        v[V_BQ_YN2] = (u16)y2;
    }
    zp_lap(5);
    if (v[V_USE_DOLBY])
    {
        u16 shift = (z->flags & CX_ZELDA_MAKE_DOLBY_LOUDER) ? 15 : 16;
        u8 x = (u8)((v[V_DOLBY_POS] >> 8) & 0x7F), y = (u8)(v[V_DOLBY_POS] & 0x7F);
        s16 right = r->sineTable[x], back = r->sineTable[y], left = r->sineTable[x ^ 0x7F], front = r->sineTable[y ^ 0x7F];
        s16 q[4], dq[4], rv[4], drv[4], delta;
        static const int dst[8] = { B_FRONT_L, B_BACK_L, B_FRONT_R, B_BACK_R, B_FRONT_L_REV, B_BACK_L_REV, B_FRONT_R_REV,
                                    B_BACK_R_REV };
        int k;
        if (v[V_END_REQUESTED])
        {
            v[V_DOLBY_TARGET] = (u16)((s16)v[V_DOLBY_CUR] / 2);
            if (!v[V_DOLBY_TARGET]) v[V_DONE] = 1;
        }
        q[0] = (s16)((left * front) >> shift);
        q[1] = (s16)((left * back) >> shift);
        q[2] = (s16)((right * front) >> shift);
        q[3] = (s16)((right * back) >> shift);
        delta = (s16)((s16)v[V_DOLBY_TARGET] - (s16)v[V_DOLBY_CUR]);
        for (k = 0; k < 4; k++) dq[k] = (s16)(((u16)q[k] * delta) >> shift);
        for (k = 0; k < 4; k++) q[k] = (s16)((q[k] * (s16)v[V_DOLBY_CUR]) >> shift);
        for (k = 0; k < 4; k++)
        {
            rv[k] = (s16)((q[k] * (s16)v[V_DOLBY_REVERB]) >> shift);
            drv[k] = (s16)((dq[k] * (s16)v[V_DOLBY_REVERB]) >> shift);
        }
        {
            ZrRamp rp[8];
            for (k = 0; k < 8; k++)
            {
                s16 vol = k < 4 ? q[k] : rv[k - 4], dv = k < 4 ? dq[k] : drv[k - 4];
                rp[k].dst = r->buf[dst[k]];
                rp[k].vol = (s32)vol << 16;
                rp[k].step = ((s32)dv << 16) / N;
            }
            run_ramps(rp, 8, in);
        }
        v[V_DOLBY_CUR] = v[V_DOLBY_TARGET];
        ZP_COUNT(7);
    }
    else
    {
        int channels = (z->flags & CX_ZELDA_FOUR_MIXING_DESTS) ? 4 : 6, k;
        if (v[V_END_REQUESTED])
        {
            int mute = 1;
            for (k = 0; k < channels; k++)
            {
                u16 *c = v + V_CHANNELS + 4 * k;
                c[1] = (u16)((s16)c[2] / 2);
                mute &= c[1] == 0;
            }
            if (mute) v[V_DONE] = 1;
        }
        for (k = 0; k < channels; k++)
        {
            u16 *c = v + V_CHANNELS + 4 * k;
            s16 delta;
            s32 step;
            s16 *dst;
            if (!c[0]) continue;
            delta = (z->flags & CX_ZELDA_VOLUME_EXPLICIT_STEP) ? (s16)c[1] : (s16)((s16)c[1] - (s16)c[2]);
            step = ((s32)delta << 16) / N;
            if (!c[2] && !step) continue;
            dst = buffer_for_id(r, c[0]);
            if (!dst) continue;
            c[2] = (u16)(add_with_ramp(dst, in, (s32)(s16)c[2] << 16, step) >> 16);
        }
    }
    if (!v[V_USE_CONST]) v[V_RESET] = 0;
    zp_lap(6);
    store_vpb(s, id, v);
    zp_lap(7);
}

void cx_zelda_setup(CxSystem *s, u32 vpbBase, u32 tables, u32 afc, u32 reverbBase)
{
    CxZeldaRender *r = &s->dsp.zelda.r;
    read_words(s, tables, (u16 *)r->resampleCoeffs, 0x100);
    read_words(s, tables + 0x200, (u16 *)r->patterns, 0x100);
    if (!(s->dsp.zelda.flags & 0x04)) read_words(s, tables + 0x400, (u16 *)r->sineTable, 0x80);
    read_words(s, afc, (u16 *)r->afcCoeffs, 0x20);
    r->vpbBase = vpbBase;
    r->reverbBase = reverbBase;
}

static u32 zt_rnd(u32 *x)
{
    *x ^= *x << 13;
    *x ^= *x >> 17;
    *x ^= *x << 5;
    return *x;
}

static s16 zt_sample(u32 *x)
{
    u32 k = zt_rnd(x);
    switch (k & 7)
    {
    case 0: return -0x8000;
    case 1: return 0x7FFF;
    default: return (s16)(k >> 8);
    }
}

static s16 zt_clamp(s64 v) { return (s16)(v < -0x8000 ? -0x8000 : v > 0x7FFF ? 0x7FFF : v); }

static void zt_fir8_old(s16 *b, const u16 *rpb)
{
    s16 o[N];
    int i, k;
    for (i = 0; i < N; i++)
    {
        u32 v = 0;
        for (k = 0; k < 8; k++) v += (u32)(b[i + k] * (s32)(s16)rpb[8 + k]);
        o[i] = zt_clamp((s32)v >> 15);
    }
    memcpy(b, o, sizeof(o));
}

static void zt_resample_old(const s16 *coeffs, u32 ratio, u32 pos, const s16 *src, s16 *dst)
{
    u32 i;
    for (i = 0; i < N; i++)
    {
        const s16 *c = coeffs + ((pos & 0xFFF) >> 6) * 4;
        const s16 *in = src + (pos >> 12);
        s32 p0 = (s32)c[0] * in[0], p1 = (s32)c[1] * in[1], p2 = (s32)c[2] * in[2], p3 = (s32)c[3] * in[3];
        s64 acc = ((s64)p0 + (s64)p1) + ((s64)p2 + (s64)p3);
        dst[i] = zt_clamp(acc >> 15);
        pos += ratio;
    }
}

static void zt_afc_old(const u8 *in, const s16 *coeffs, int hq, s32 *yn1p, s32 *yn2p, s16 *dst, u32 blocks)
{
    u32 b, j = 0;
    s32 yn1 = *yn1p, yn2 = *yn2p;
    for (b = 0; b < blocks; b++)
    {
        u32 h = in[j++];
        s32 delta = (s16)(1 << ((h >> 4) & 0xF));
        s32 c1 = coeffs[(h & 0xF) * 2], c2 = coeffs[(h & 0xF) * 2 + 1];
        int i, n = 16, per = hq ? 2 : 4;
        for (i = 0; i < n; i++)
        {
            u32 c = in[j + i / per];
            s32 nib = hq ? s_afcNibHQ[(c >> (4 * (1 - i % 2))) & 0xF] : s_afcNibLQ[(c >> (2 * (3 - i % 4))) & 3];
            s32 smp = (delta * nib + yn1 * c1 + yn2 * c2) >> 11;
            smp = smp < -0x8000 ? -0x8000 : smp > 0x7FFF ? 0x7FFF : smp;
            *dst++ = (s16)smp;
            yn2 = yn1;
            yn1 = smp;
        }
        j += hq ? 8 : 4;
    }
    *yn1p = yn1;
    *yn2p = yn2;
}

int cx_zelda_selftest(u32 cases, u32 seed)
{
    CxSystem *s = (CxSystem *)calloc(1, sizeof(CxSystem));
    CxZeldaRender *r = &s->dsp.zelda.r;
    u32 x = seed ? seed : 1, c, i, bad[4] = { 0, 0, 0, 0 };
    static s16 src[RS_IN_MAX], outA[N], outB[N];
    s->dsp.aram = (u8 *)malloc(16 << 20);
    for (c = 0; c < cases; c++)
    {
        {
            s16 bA[N + 8], bB[N + 8];
            u16 rpb[16];
            for (i = 0; i < N + 8; i++) bA[i] = bB[i] = zt_sample(&x);
            for (i = 0; i < 16; i++) rpb[i] = (u16)zt_sample(&x);
            zt_fir8_old(bA, rpb);
            fir8(bB, rpb);
            if (memcmp(bA, bB, N * 2) && bad[0]++ < 3) CX_WARN("[zelda-test] case %u: reverb filter differs", c);
        }
        {
            u16 v[V_WORDS];
            u32 ratio = zt_rnd(&x) % 0x4000, pos = zt_rnd(&x) & 0xFFF, n = ((pos + (N - 1) * ratio) >> 12) + 4;
            for (i = 0; i < 0x100; i++)
            {
                s16 k = zt_sample(&x);
                r->resampleCoeffs[i] = (c & 1) && k == -0x8000 ? -0x7FFF : k;
            }
            for (i = 0; i < n; i++) src[i] = zt_sample(&x);
            memset(v, 0, sizeof(v));
            v[V_RATIO] = (u16)ratio;
            v[V_POS_FRAC] = (u16)pos;
            zt_resample_old(r->resampleCoeffs, ratio, pos, src, outA);
            resample_coeffs(r);
            resample(r, v, src, outB);
            if (memcmp(outA, outB, sizeof(outA)) && bad[1]++ < 3) CX_WARN("[zelda-test] case %u: resampler differs (ratio %04X)", c, ratio);
        }
        {
            static s16 in[N];
            s16 *a1 = r->buf[0], *b1 = r->buf[1], *a2 = r->buf[2], *b2 = r->buf[3];
            s32 va = (s32)zt_rnd(&x), vb = (s32)zt_rnd(&x), sa = (s32)zt_rnd(&x) >> 8, sb = (s32)zt_rnd(&x) >> 8;
            s32 va2 = va, vb2 = vb, ra, rb;
            for (i = 0; i < N; i++)
            {
                in[i] = zt_sample(&x);
                a1[i] = a2[i] = zt_sample(&x);
                b1[i] = b2[i] = zt_sample(&x);
            }
            ra = add_with_ramp(a1, in, va, sa);
            rb = add_with_ramp(b1, in, vb, sb);
            add_with_ramp2(a2, b2, in, &va2, sa, &vb2, sb);
            if ((memcmp(a1, a2, N * 2) || memcmp(b1, b2, N * 2) || ra != va2 || rb != vb2) && bad[3]++ < 3)
                CX_WARN("[zelda-test] case %u: ramp pair differs", c);
        }
        {
            u16 v[V_WORDS];
            s16 dA[5 * 16], dB[5 * 16];
            u8 in[5 * 9];
            int hq = (int)(c & 1);
            s32 yn1 = zt_sample(&x), yn2 = zt_sample(&x);
            u32 a = zt_rnd(&x) & 0xFFFF00;
            for (i = 0; i < 0x20; i++) r->afcCoeffs[i] = zt_sample(&x);
            for (i = 0; i < sizeof(in); i++) in[i] = s->dsp.aram[a + i] = (u8)zt_rnd(&x);
            memset(v, 0, sizeof(v));
            v[V_SOURCE] = (u16)(hq ? SRC_AFC_HQ : SRC_AFC_LQ);
            set32(v, V_ARAM_H, a);
            v[V_AFC_YN1] = (u16)yn1;
            v[V_AFC_YN2] = (u16)yn2;
            zt_afc_old(in, r->afcCoeffs, hq, &yn1, &yn2, dA, 5);
            decode_afc(s, v, dB, 5);
            if ((memcmp(dA, dB, sizeof(dA)) || (s16)v[V_AFC_YN1] != yn1 || (s16)v[V_AFC_YN2] != yn2) && bad[2]++ < 3)
                CX_WARN("[zelda-test] case %u: AFC %s decoder differs", c, hq ? "HQ" : "LQ");
        }
    }
    s_rsCoeffsReady = 0;
    free(s->dsp.aram);
    free(s);
    CX_INFO("[zelda-test] %u cases: reverb filter %u, resampler %u, AFC %u, ramp pairs %u differences", cases, bad[0], bad[1], bad[2],
            bad[3]);
    return bad[0] || bad[1] || bad[2] || bad[3];
}

#if defined(_XBOX)
#include <vectorintrinsics.h>
static CX_NOINLINE void zb_rmw16(s16 *a, u32 n, u32 step)
{
    u32 i;
    for (i = 0; i < n; i += step) a[i] = (s16)(a[i] + 1);
}
static CX_NOINLINE void zb_rmw64(s64 *a, u32 n, u32 step)
{
    u32 i;
    for (i = 0; i < n; i += step) a[i] = a[i] + 1;
}
static CX_NOINLINE void zb_copy16(const s16 *src, s16 *dst, u32 n)
{
    u32 i;
    for (i = 0; i < n; i++) dst[i] = src[i];
}

static CX_NOINLINE void zb_fill16(s16 *a, u32 n, s16 v)
{
    u32 i;
    for (i = 0; i < n; i++) a[i] = v;
}
static CX_NOINLINE void zb_fill64(s64 *a, u32 n, s64 v)
{
    u32 i;
    for (i = 0; i < n; i++) a[i] = v;
}
static CX_NOINLINE void zb_fill64x4(s64 *a, u32 n, s64 v)
{
    u32 i;
    for (i = 0; i < n; i += 4)
    {
        a[i] = v;
        a[i + 1] = v;
        a[i + 2] = v;
        a[i + 3] = v;
    }
}
static CX_NOINLINE s32 zb_sum16(const s16 *a, u32 n)
{
    u32 i;
    s32 t = 0;
    for (i = 0; i < n; i++) t += a[i];
    return t;
}
static CX_NOINLINE void zb_fillvmx(__vector4 *a, u32 n)
{
    u32 i;
    __vector4 z = __vzero();
    for (i = 0; i < n; i++) a[i] = z;
}
static CX_NOINLINE void zb_copy64(const s64 *src, s64 *dst, u32 n)
{
    u32 i;
    for (i = 0; i < n; i++) dst[i] = src[i];
}
static CX_NOINLINE void zb_filld(double *a, u32 n, double v)
{
    u32 i;
    for (i = 0; i < n; i++) a[i] = v;
}

static volatile s32 zb_vb;
static volatile double zb_vdb;
static CX_NOINLINE s32 zb_mul_dep(s32 a, s32 b0, u32 n)
{
    u32 i;
    s32 b = b0 + zb_vb;
    for (i = 0; i < n; i++)
    {
        a = a * b; a = a * b; a = a * b; a = a * b;
        a = a * b; a = a * b; a = a * b; a = a * b;
    }
    return a;
}
static CX_NOINLINE s32 zb_mul_ind(s32 a, s32 b0, u32 n)
{
    u32 i;
    s32 b = b0 + zb_vb;
    s32 t0 = 0, t1 = 0, t2 = 0, t3 = 0, t4 = 0, t5 = 0, t6 = 0, t7 = 0;
    for (i = 0; i < n; i++)
    {
        t0 += a * b; t1 += (a + 1) * b; t2 += (a + 2) * b; t3 += (a + 3) * b;
        t4 += (a + 4) * b; t5 += (a + 5) * b; t6 += (a + 6) * b; t7 += (a + 7) * b;
        a ^= (s32)i;
    }
    return t0 + t1 + t2 + t3 + t4 + t5 + t6 + t7;
}
static CX_NOINLINE s32 zb_mulhw_ind(s32 a, s32 b0, u32 n)
{
    u32 i;
    s32 b = b0 + zb_vb;
    s32 t0 = 0, t1 = 0, t2 = 0, t3 = 0, t4 = 0, t5 = 0, t6 = 0, t7 = 0;
    for (i = 0; i < n; i++)
    {
        t0 += (s32)(((s64)(a) * b) >> 32); t1 += (s32)(((s64)(a + 1) * b) >> 32); t2 += (s32)(((s64)(a + 2) * b) >> 32); t3 += (s32)(((s64)(a + 3) * b) >> 32);
        t4 += (s32)(((s64)(a + 4) * b) >> 32); t5 += (s32)(((s64)(a + 5) * b) >> 32); t6 += (s32)(((s64)(a + 6) * b) >> 32); t7 += (s32)(((s64)(a + 7) * b) >> 32);
        a ^= (s32)i;
    }
    return t0 + t1 + t2 + t3 + t4 + t5 + t6 + t7;
}
static CX_NOINLINE s32 zb_add_ind(s32 a, s32 b0, u32 n)
{
    u32 i;
    s32 b = b0 + zb_vb;
    s32 t0 = 0, t1 = 0, t2 = 0, t3 = 0, t4 = 0, t5 = 0, t6 = 0, t7 = 0;
    for (i = 0; i < n; i++)
    {
        t0 += a + b; t1 += (a + 1) ^ b; t2 += (a + 2) + b; t3 += (a + 3) ^ b;
        t4 += (a + 4) + b; t5 += (a + 5) ^ b; t6 += (a + 6) + b; t7 += (a + 7) ^ b;
        a ^= (s32)i;
    }
    return t0 + t1 + t2 + t3 + t4 + t5 + t6 + t7;
}
static CX_NOINLINE double zb_fmul_ind(double a, double b0, u32 n)
{
    u32 i;
    double b = b0 + zb_vdb;
    double t0 = 0, t1 = 0, t2 = 0, t3 = 0;
    for (i = 0; i < n; i++)
    {
        t0 += a * b; t1 += (a + 1) * b; t2 += (a + 2) * b; t3 += (a + 3) * b;
        t0 += a * b; t1 += (a + 1) * b; t2 += (a + 2) * b; t3 += (a + 3) * b;
    }
    return t0 + t1 + t2 + t3;
}
static CX_NOINLINE void zb_empty(u32 n)
{
    u32 i;
    for (i = 0; i < n; i++) __emit(0x60000000);
}

static void zb_probes(u64 (*clock)(void), double cyclesPerTick)
{
    static __declspec(align(128)) s16 a16[16384];
    static __declspec(align(128)) s64 a64[4096];
    const u32 reps = 2000;
    u32 it, step;
    u64 t0;
    {
        static __declspec(align(128)) __vector4 vbuf[512];
        volatile s32 sink;
#define ZB_TIME(what, count, call)                                                                                  \
    do                                                                                                              \
    {                                                                                                               \
        t0 = clock();                                                                                               \
        for (it = 0; it < reps; it++) call;                                                                         \
        CX_INFO("[zelda-bench] %s: %.1f cycles each", what, (clock() - t0) * cyclesPerTick / (reps * (double)(count))); \
    } while (0)
        {
            volatile s32 vs;
            volatile double vd;
            ZB_TIME("empty loop (taken branch)", 1024, zb_empty(1024));
            ZB_TIME("mullw dependent, small operands", 8192, vs = zb_mul_dep((3) + (it & 1), 1, 1024));
            ZB_TIME("mullw dependent, 16-bit operands", 8192, vs = zb_mul_dep((0x1234) + (it & 1), -1, 1024));
            ZB_TIME("mullw independent, small operands", 8192, vs = zb_mul_ind((3) + (it & 1), 5, 1024));
            ZB_TIME("mullw independent, 16-bit operands", 8192, vs = zb_mul_ind((0x1234) + (it & 1), -0x5678, 1024));
            ZB_TIME("mullw independent, 32-bit operands", 8192, vs = zb_mul_ind((0x12345678) + (it & 1), -0x56789ABC, 1024));
            ZB_TIME("high 32-bit product (s64 multiply) independent", 8192, vs = zb_mulhw_ind((0x12345678) + (it & 1), -0x56789ABC, 1024));
            ZB_TIME("add independent", 8192, vs = zb_add_ind((0x1234) + (it & 1), 0x5678, 1024));
            ZB_TIME("fmul+fadd independent", 8192, vd = zb_fmul_ind((1.5) + (it & 1), 0.75, 1024));
            (void)vs;
            (void)vd;
        }
        ZB_TIME("s16 store loop (sth)", 1024, zb_fill16(a16, 1024, 3));
        ZB_TIME("s64 store loop (std)", 1024, zb_fill64(a64, 1024, 3));
        ZB_TIME("s64 store loop x4 unrolled (std)", 1024, zb_fill64x4(a64, 1024, 3));
        ZB_TIME("double store loop (stfd)", 1024, zb_filld((double *)a64, 1024, 3.0));
        ZB_TIME("VMX store loop (stvx, 16 bytes)", 512, zb_fillvmx(vbuf, 512));
        ZB_TIME("s16 load loop (lhz)", 1024, sink = zb_sum16(a16 + (it & 1), 1024));
        ZB_TIME("s64 copy loop (ld+std)", 1024, zb_copy64(a64, a64 + 2048, 1024));
        (void)sink;
#undef ZB_TIME
    }
    for (step = 1; step <= 64; step *= 2)
    {
        u32 n = 256 * step;
        t0 = clock();
        for (it = 0; it < reps; it++) zb_rmw16(a16, n, step);
        CX_INFO("[zelda-bench] s16 a[i] += 1, %u bytes apart: %.1f cycles each", step * 2, (clock() - t0) * cyclesPerTick / (reps * 256.0));
    }
    for (step = 1; step <= 16; step *= 2)
    {
        u32 n = 256 * step;
        t0 = clock();
        for (it = 0; it < reps; it++) zb_rmw64(a64, n, step);
        CX_INFO("[zelda-bench] s64 a[i] += 1, %u bytes apart: %.1f cycles each", step * 8, (clock() - t0) * cyclesPerTick / (reps * 256.0));
    }
    {
        u32 off;
        for (off = 0; off <= 4096; off = off ? off * 2 : 2)
        {
            t0 = clock();
            for (it = 0; it < reps; it++) zb_copy16(a16, a16 + 4096 + off / 2, 256);
            CX_INFO("[zelda-bench] s16 copy, dst %u bytes after a 4 KB multiple from src: %.1f cycles each", off,
                    (clock() - t0) * cyclesPerTick / (reps * 256.0));
        }
    }
}
#endif

void cx_zelda_bench(u32 n, u64 (*clock)(void), double cyclesPerTick)
{
    CxSystem *s = (CxSystem *)calloc(1, sizeof(CxSystem));
    CxZeldaRender *r = &s->dsp.zelda.r;
    u32 x = 4321, i, it;
    static s16 src[RS_IN_MAX], out[N], b[N + 8];
    u16 v[V_WORDS], rpb[16];
    u64 t0;
    double k;
    const u32 ratio = 0x0E00;
    if (!n) n = 1;
    k = cyclesPerTick / n;
    s->dsp.aram = (u8 *)malloc(16 << 20);
    s->bus.ram = (u8 *)calloc(1, 0x02000000);
    for (i = 0; i < (16u << 20); i++) s->dsp.aram[i] = (u8)zt_rnd(&x);
    for (i = 0; i < 0x100; i++) r->resampleCoeffs[i] = (s16)(zt_rnd(&x) >> 18);
    for (i = 0; i < 0x80; i++) r->sineTable[i] = (s16)(i * 0x100);
    for (i = 0; i < 0x20; i++) r->afcCoeffs[i] = (s16)((zt_rnd(&x) >> 20) - 0x800);
    for (i = 0; i < RS_IN_MAX; i++) src[i] = (s16)(zt_rnd(&x) >> 17);
    for (i = 0; i < 16; i++) rpb[i] = (u16)(zt_rnd(&x) >> 18);
    resample_coeffs(r);

    t0 = clock();
    for (it = 0; it < n; it++) zt_resample_old(r->resampleCoeffs, ratio, it & 0xFFF, src, out);
    CX_INFO("[zelda-bench] resample, integer: %.1f cycles a sample", (clock() - t0) * k / N);
    t0 = clock();
    for (it = 0; it < n; it++)
    {
        memset(v, 0, sizeof(v));
        v[V_RATIO] = (u16)ratio;
        v[V_POS_FRAC] = (u16)(it & 0xFFF);
        resample(r, v, src, out);
    }
    CX_INFO("[zelda-bench] resample, packed multiplies: %.1f cycles a sample", (clock() - t0) * k / N);

    for (i = 0; i < N + 8; i++) b[i] = (s16)(zt_rnd(&x) >> 17);
    t0 = clock();
    for (it = 0; it < n; it++) zt_fir8_old(b, rpb);
    CX_INFO("[zelda-bench] reverb filter, integer: %.1f cycles a sample", (clock() - t0) * k / N);
    t0 = clock();
    for (it = 0; it < n; it++) fir8(b, rpb);
    CX_INFO("[zelda-bench] reverb filter, FPU: %.1f cycles a sample", (clock() - t0) * k / N);

    {
        s16 d[5 * 16];
        s32 yn1 = 0, yn2 = 0;
        t0 = clock();
        for (it = 0; it < n; it++) zt_afc_old(s->dsp.aram + (it & 0xFF) * 45, r->afcCoeffs, 1, &yn1, &yn2, d, 5);
        CX_INFO("[zelda-bench] AFC HQ, multiply: %.1f cycles a sample", (clock() - t0) * k / (5 * 16));
        t0 = clock();
        for (it = 0; it < n; it++)
        {
            memset(v, 0, sizeof(v));
            v[V_SOURCE] = SRC_AFC_HQ;
            set32(v, V_ARAM_H, (it & 0xFF) * 45);
            decode_afc(s, v, d, 5);
        }
        CX_INFO("[zelda-bench] AFC HQ, table: %.1f cycles a sample", (clock() - t0) * k / (5 * 16));
    }

    t0 = clock();
    for (it = 0; it < n; it++)
    {
        int j;
        for (j = 0; j < 8; j++) add_with_ramp(r->buf[j], out, 0x12340000, 0x1000);
    }
    CX_INFO("[zelda-bench] 8 ramps (a Dolby voice's mix): %.1f cycles a sample", (clock() - t0) * k / N);
    t0 = clock();
    for (it = 0; it < n; it++)
    {
        int j;
        for (j = 0; j < 8; j += 2)
        {
            s32 va = 0x12340000, vb = 0x23450000;
            add_with_ramp2(r->buf[j], r->buf[j + 1], out, &va, 0x1000, &vb, -0x1000);
        }
    }
    CX_INFO("[zelda-bench] 8 ramps in pairs: %.1f cycles a sample", (clock() - t0) * k / N);

    {
        u16 vpb[0xC0];
        memset(vpb, 0, sizeof(vpb));
        vpb[V_ENABLED] = 1;
        vpb[V_RATIO] = (u16)ratio;
        vpb[V_USE_DOLBY] = 1;
        vpb[V_DOLBY_POS] = 0x2040;
        vpb[V_DOLBY_REVERB] = 0x2000;
        vpb[V_DOLBY_CUR] = 0x6000;
        vpb[V_DOLBY_TARGET] = 0x6000;
        vpb[V_SOURCE] = SRC_AFC_HQ;
        vpb[V_LOOPING] = 1;
        set32(vpb, V_LOOP_START_H, 0x100000);
        set32(vpb, V_BASE_H, 0x1000);
        vpb[V_RESET] = 1;
        r->vpbBase = 0x00100000;
        write_words(s, r->vpbBase, (const s16 *)vpb, 0xC0);
        t0 = clock();
        for (it = 0; it < n; it++) cx_zelda_add_voice(s, 0);
        CX_INFO("[zelda-bench] whole voice: %.0f cycles (%.1f a sample)", (clock() - t0) * k, (clock() - t0) * k / N);
    }
#if defined(_XBOX)
    zb_probes(clock, cyclesPerTick);
#endif
    s_rsCoeffsReady = 0;
    free(s->bus.ram);
    free(s->dsp.aram);
    free(s);
}
