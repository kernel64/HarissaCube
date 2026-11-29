// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_hw.h"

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

static s16 clamp16(s64 v) { return (s16)(v < -0x8000 ? -0x8000 : v > 0x7FFF ? 0x7FFF : v); }
static u32 get32(const u16 *v, int h) { return ((u32)v[h] << 16) | v[h + 1]; }
static void set32(u16 *v, int h, u32 x)
{
    v[h] = (u16)(x >> 16);
    v[h + 1] = (u16)x;
}

static void read_words(CxSystem *s, u32 addr, u16 *out, u32 n)
{
    u32 i;
    for (i = 0; i < n; i++) out[i] = cx_load_be16(cx_ram(s, addr + 2 * i));
}

static void write_words(CxSystem *s, u32 addr, const s16 *in, u32 n)
{
    u32 i;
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

static void volume_in_place(s16 *b, u32 n, u16 vol, int shiftBits)
{
    u32 i;
    for (i = 0; i < n; i++) b[i] = clamp16(((s32)b[i] * (s32)vol) >> (16 - shiftBits));
}

static void add_with_volume(s16 *dst, const s16 *src, u32 n, u16 vol)
{
    while (n--) *dst = (s16)(*dst + clamp16(((s32)*src++ * (s32)vol) >> 15)), dst++;
}

static s32 add_with_ramp(s16 *dst, const s16 *src, s32 vol, s32 step)
{
    u32 i;
    if (!vol && !step) return vol;
    for (i = 0; i < N; i++)
    {
        dst[i] = (s16)(dst[i] + ((((s32)(vol >> 16)) * src[i]) >> 16));
        vol += step;
    }
    return vol;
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
            int i, j, d;
            for (i = 0; i < 8; i++) b[i] = r->reverbLast8[k][i];
            read_words(s, mram, raw, N);
            for (i = 0; i < N; i++) b[8 + i] = (s16)raw[i];
            for (i = 0; i < 8; i++) r->reverbLast8[k][i] = b[N + i];
            for (int pass = 0; pass < 2; pass++)
            {
                if (pass == 0 && (rpb[0] & 1))
                    for (i = 0; i < N; i++)
                    {
                        s32 v = 0;
                        for (j = 0; j < 8; j++) v += (s32)b[i + j] * (s16)rpb[8 + j];
                        b[i] = clamp16(v >> 15);
                    }
                if (pass == 0)
                    for (d = 0; d < 2; d++)
                    {
                        s16 *dst;
                        if (!rpb[4 + d * 2]) continue;
                        dst = buffer_for_id(r, rpb[4 + d * 2]);
                        if (dst) add_with_volume(dst, b, N, rpb[5 + d * 2]);
                    }
                if (pass == 1 && (rpb[0] & 2))
                    for (i = 0; i < N; i++)
                    {
                        s32 v = 0;
                        for (j = 0; j < 8; j++) v += (s32)b[i + j] * (s16)rpb[8 + j];
                        b[i] = clamp16(v >> 15);
                    }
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
}

void cx_zelda_finalize_frame(CxSystem *s)
{
    CxZeldaRender *r = &s->dsp.zelda.r;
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
}

static u8 aram(CxSystem *s, u32 a)
{
    if (s->dsp.zelda.flags & CX_ZELDA_NO_ARAM) return *cx_ram(s, s->dsp.ax.compressorPos + a);
    return s->dsp.aram[a & 0xFFFFFF];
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
        for (i = 0; i < n; i++)
        {
            if (bytes == 1) *dst++ = (s16)((s8)aram(s, a + i) << 8);
            else *dst++ = (s16)((aram(s, a + 2 * i) << 8) | aram(s, a + 2 * i + 1));
        }
        set32(v, V_REMAINING_H, get32(v, V_REMAINING_H) - n);
        set32(v, V_ARAM_H, a + n * bytes);
        count -= n;
        if (!get32(v, V_REMAINING_H)) v[V_END_REACHED] = 1;
    }
}

static void decode_afc(CxSystem *s, u16 *v, s16 *dst, u32 blocks)
{
    CxZeldaRender *r = &s->dsp.zelda.r;
    u32 a = get32(v, V_ARAM_H), b;
    u16 type = v[V_SOURCE];
    set32(v, V_ARAM_H, a + blocks * type);
    for (b = 0; b < blocks; b++)
    {
        s16 nib[16];
        u8 h = aram(s, a++);
        s16 delta = (s16)(1 << ((h >> 4) & 0xF)), idx = (s16)(h & 0xF);
        s32 yn1 = (s16)v[V_AFC_YN1], yn2 = (s16)v[V_AFC_YN2];
        int i;
        if (type == SRC_AFC_HQ)
            for (i = 0; i < 16; i += 2)
            {
                u8 c = aram(s, a++);
                nib[i] = (s16)((s16)((c >> 4) << 12) >> 1);
                nib[i + 1] = (s16)((s16)((c & 0xF) << 12) >> 1);
            }
        else
            for (i = 0; i < 16; i += 4)
            {
                u8 c = aram(s, a++);
                nib[i] = (s16)((s16)(((c >> 6) & 3) << 14) >> 1);
                nib[i + 1] = (s16)((s16)(((c >> 4) & 3) << 14) >> 1);
                nib[i + 2] = (s16)((s16)(((c >> 2) & 3) << 14) >> 1);
                nib[i + 3] = (s16)((s16)((c & 3) << 14) >> 1);
            }
        for (i = 0; i < 16; i++)
        {
            s32 smp = (delta * nib[i] + yn1 * r->afcCoeffs[idx * 2] + yn2 * r->afcCoeffs[idx * 2 + 1]) >> 11;
            smp = smp < -0x8000 ? -0x8000 : smp > 0x7FFF ? 0x7FFF : smp;
            *dst++ = (s16)smp;
            yn2 = yn1;
            yn1 = smp;
        }
        v[V_AFC_YN2] = (u16)yn2;
        v[V_AFC_YN1] = (u16)yn1;
    }
}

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
        for (i = 0; i < N; i++)
        {
            const s16 *c = &r->resampleCoeffs[((pos & 0xFFF) >> 6) * 4];
            const s16 *in = &src[pos >> 12];
            s64 acc = 0;
            int k;
            for (k = 0; k < 4; k++) acc += (s64)2 * c[k] * in[k];
            dst[i] = clamp16(acc >> 16);
            pos += ratio;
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
        break;
    }
    case SRC_PCM8_ARAM:
        download_pcm(s, raw + 4, v, need, 1);
        resample(r, v, raw, out);
        break;
    case SRC_PCM16_ARAM:
        download_pcm(s, raw + 4, v, need, 2);
        resample(r, v, raw, out);
        break;
    case SRC_AFC_HQ: case SRC_AFC_LQ:
        download_afc(s, raw + 4, v, need);
        resample(r, v, raw, out);
        break;
    case SRC_PCM16_MRAM:
        download_mram(s, raw + 4, v, need);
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
}

static void fetch_vpb(CxSystem *s, u16 id, u16 *v)
{
    CxZelda *z = &s->dsp.zelda;
    u32 size = (z->flags & CX_ZELDA_TINY_VPB) ? 0x80 : 0xC0, i;
    memset(v, 0, V_WORDS * 2);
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
    fetch_vpb(s, id, v);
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
    if (!v[V_ENABLED] || v[V_DONE]) return;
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
        for (k = 0; k < 8; k++)
        {
            s16 vol = k < 4 ? q[k] : rv[k - 4], dv = k < 4 ? dq[k] : drv[k - 4];
            add_with_ramp(r->buf[dst[k]], in, (s32)vol << 16, ((s32)dv << 16) / N);
        }
        v[V_DOLBY_CUR] = v[V_DOLBY_TARGET];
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
    store_vpb(s, id, v);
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
