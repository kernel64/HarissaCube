// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_hw.h"

#include <stdlib.h>
#include <string.h>

#include "../common/cx_endian.h"
#include "../common/cx_log.h"
#include "../wii/cx_wii.h"

enum
{
    PB_NEXT_HI = 0, PB_NEXT_LO = 1, PB_SRC_TYPE = 4, PB_COEF_SELECT = 5, PB_MIXER_CONTROL = 6, PB_RUNNING = 7,
    PB_IS_STREAM = 8,
    PB_MIXER = 9,
    PB_ITD_ON = 27,
    PB_NUM_UPDATES = 34, PB_UPDATES_HI = 39, PB_UPDATES_LO = 40,
    PB_DPOP = 41,
    PB_VOL = 50, PB_VOL_DELTA = 51,
    PB_LOOPING = 55, PB_FORMAT = 56, PB_LOOP_HI = 57, PB_LOOP_LO = 58, PB_END_HI = 59, PB_END_LO = 60,
    PB_CUR_HI = 61, PB_CUR_LO = 62,
    PB_COEFS = 63, PB_GAIN = 79, PB_PRED_SCALE = 80, PB_YN1 = 81, PB_YN2 = 82,
    PB_RATIO_HI = 83, PB_RATIO_LO = 84, PB_FRAC = 85, PB_LAST = 86,
    PB_LOOP_PRED_SCALE = 90, PB_LOOP_YN1 = 91, PB_LOOP_YN2 = 92,
    PB_LPF_ON = 93, PB_LPF_YN1 = 94, PB_LPF_A0 = 95, PB_LPF_B0 = 96,
    PB_LOOP_COUNTER = 97,
    PB_WORDS = 122,

    MAIN_L = 0, MAIN_R, MAIN_S, AUXA_L, AUXA_R, AUXA_S, AUXB_L, AUXB_R, AUXB_S,
    FRAME = 5 * 32,

    MIX_MAIN_L = 0x000001, MIX_MAIN_L_RAMP = 0x000002, MIX_MAIN_R = 0x000004, MIX_MAIN_R_RAMP = 0x000008,
    MIX_MAIN_S = 0x000010, MIX_MAIN_S_RAMP = 0x000020, MIX_AUXA_L = 0x000040, MIX_AUXA_L_RAMP = 0x000080,
    MIX_AUXA_R = 0x000100, MIX_AUXA_R_RAMP = 0x000200, MIX_AUXA_S = 0x000400, MIX_AUXA_S_RAMP = 0x000800,
    MIX_AUXB_L = 0x001000, MIX_AUXB_L_RAMP = 0x002000, MIX_AUXB_R = 0x004000, MIX_AUXB_R_RAMP = 0x008000,
    MIX_AUXB_S = 0x010000, MIX_AUXB_S_RAMP = 0x020000, MIX_ALL_RAMPS = 0xAAAAAA,

    SRC_POLYPHASE = 0, SRC_LINEAR = 1, SRC_NEAREST = 2
};

static const u32 OLD_AX = 0x4E8A8B21u;

static s16 clamp16(s64 v) { return (s16)(v < -0x8000 ? -0x8000 : v > 0x7FFF ? 0x7FFF : v); }
static CX_INLINE s32 sat16(s32 v)
{
    s32 over = (0x7FFF - v) >> 31, under = (v + 0x8000) >> 31;
    return (v & ~(over | under)) | (0x7FFF & over) | (-0x8000 & under);
}
static u32 hilo(const u16 *w, int hi) { return ((u32)w[hi] << 16) | w[hi + 1]; }
int g_cxAxOld;
static int g_cxAxTestOld = 15;

static void read_words(CxSystem *s, u32 addr, u16 *out, u32 n)
{
    u32 i;
    for (i = 0; i < n; i++) out[i] = cx_load_be16(cx_ram(s, addr + 2 * i));
}

static void write_words(CxSystem *s, u32 addr, const u16 *in, u32 n)
{
    u32 i;
    for (i = 0; i < n; i++) cx_store_be16(cx_ram(s, addr + 2 * i), in[i]);
    cx_bus_mark(&s->bus, addr, 2 * n);
}

static void upload(CxSystem *s, u32 addr, const int *buf)
{
    u32 i;
    for (i = 0; i < FRAME; i++) cx_store_be32(cx_ram(s, addr + 4 * i), (u32)buf[i]);
    cx_bus_mark(&s->bus, addr, FRAME * 4);
}

static void read_pb(CxSystem *s, u32 addr, u16 *pb)
{
    if (s->dsp.ucodeCrc != OLD_AX)
    {
        read_words(s, addr, pb, PB_WORDS);
        return;
    }
    read_words(s, addr, pb, PB_LPF_ON);
    memset(pb + PB_LPF_ON, 0, (PB_LOOP_COUNTER - PB_LPF_ON) * 2);
    read_words(s, addr + PB_LPF_ON * 2, pb + PB_LOOP_COUNTER, PB_WORDS - PB_LOOP_COUNTER);
}

static void write_pb(CxSystem *s, u32 addr, const u16 *pb)
{
    if (s->dsp.ucodeCrc != OLD_AX)
    {
        write_words(s, addr, pb, PB_WORDS);
        return;
    }
    write_words(s, addr, pb, PB_LPF_ON);
    write_words(s, addr + PB_LPF_ON * 2, pb + PB_LOOP_COUNTER, PB_WORDS - PB_LOOP_COUNTER);
}

struct PbLayout
{
    int running, isStream, looping, loopPredScale, loopYn1, loopYn2, coefs, loopCounter;
};
static const PbLayout s_gcLayout = { PB_RUNNING, PB_IS_STREAM, PB_LOOPING, PB_LOOP_PRED_SCALE, PB_LOOP_YN1, PB_LOOP_YN2,
                                     PB_COEFS, PB_LOOP_COUNTER };

struct Accel
{
    u32 start, end, cur;
    u16 format, predScale;
    s16 yn1, yn2, gain;
    int stopped;
    u16 *pb;
    const PbLayout *L;
};

static int wii_ram_ok(u32 a)
{
    a &= 0x1FFFFFFFu;
    return a < 0x01800000u || (a >= 0x10000000u && a < 0x14000000u);
}

static u8 aram_byte(CxSystem *s, u32 a)
{
    if (g_cxWii) return wii_ram_ok(a) ? *cx_ram(s, a & 0x1FFFFFFFu) : 0;
    return s->dsp.aram[a & 0xFFFFFF];
}

static u16 current_sample(CxSystem *s, const Accel *a)
{
    switch (a->format & 3)
    {
    case 0:
    {
        u16 v = aram_byte(s, a->cur >> 1);
        return (a->cur & 1) ? (u16)(v & 0xF) : (u16)(v >> 4);
    }
    case 1: return aram_byte(s, a->cur);
    case 2: return (u16)((aram_byte(s, a->cur * 2) << 8) | aram_byte(s, a->cur * 2 + 1));
    }
    return 0;
}

static void end_exception(Accel *a)
{
    u16 *pb = a->pb;
    const PbLayout *L = a->L;
    if (pb[L->looping])
    {
        a->predScale = pb[L->loopPredScale] & 0x7F;
        if (pb[L->isStream] != 1)
        {
            a->yn1 = (s16)pb[L->loopYn1];
            a->yn2 = (s16)pb[L->loopYn2];
        }
        else if (L->loopCounter >= 0)
            pb[L->loopCounter]++;
        a->stopped = 0;
    }
    else
        pb[L->running] = 0;
}

static s16 read_sample(CxSystem *s, Accel *a, const u16 *pb)
{
    s16 raw, val = 0;
    u32 step = 0, decode = (a->format >> 2) & 3;
    int idx = (a->predScale >> 4) & 7;
    s32 c1 = (s16)pb[a->L->coefs + idx * 2], c2 = (s16)pb[a->L->coefs + idx * 2 + 1];
    if (a->stopped) return 0;
    raw = (s16)current_sample(s, a);
    if (decode == 0)
    {
        int scale = 1 << (a->predScale & 0xF);
        s32 v;
        raw &= 0xF;
        if (raw >= 8) raw -= 16;
        v = scale * raw + ((0x400 + c1 * a->yn1 + c2 * a->yn2) >> 11);
        val = clamp16(v);
        step = 2;
        a->yn2 = a->yn1;
        a->yn1 = val;
        a->cur++;
        if ((a->end & 0xF) == 0 && a->cur == a->end)
            a->cur = a->start + 1;
        else if ((a->end & 0xF) == 1 && a->cur == a->end - 1)
            a->cur = a->start;
        else if ((a->cur & 15) == 0)
        {
            a->predScale = aram_byte(s, (a->cur & ~15u) >> 1);
            a->cur += 2;
            step += 2;
        }
    }
    else
    {
        u32 shift = ((a->format >> 4) & 3) == 0 ? 11 : ((a->format >> 4) & 3) == 2 ? 16 : 0;
        s32 v = ((s32)a->gain * raw >> shift) + ((c1 * a->yn1) >> shift) + ((c2 * a->yn2) >> shift);
        val = (s16)v;
        a->yn2 = a->yn1;
        a->yn1 = val;
        step = 2;
        if (decode != 1) a->cur++;
    }
    if (a->cur == a->end + step - 1)
    {
        a->cur = a->start;
        a->stopped = 1;
        end_exception(a);
    }
    a->cur &= 0xBFFFFFFFu;
    return val;
}

static u32 mixer_control(CxSystem *s, u32 m)
{
    u32 r = 0;
    if (s->dsp.ucodeCrc == OLD_AX)
    {
        if (m & 0x10)
        {
            r |= MIX_MAIN_L | MIX_MAIN_R;
            if ((m & 6) == 0) r |= MIX_AUXB_L | MIX_AUXB_R;
            if ((m & 7) == 1) r |= MIX_AUXA_L | MIX_AUXA_R | MIX_AUXA_S;
        }
        else
        {
            r |= MIX_MAIN_L | MIX_MAIN_R;
            if (m & 1) r |= MIX_AUXA_L | MIX_AUXA_R;
            if (m & 2) r |= MIX_AUXB_L | MIX_AUXB_R;
            if (m & 4)
            {
                r |= MIX_MAIN_S;
                if (r & MIX_AUXA_L) r |= MIX_AUXA_S;
                if (r & MIX_AUXB_L) r |= MIX_AUXB_S;
            }
        }
        if (m & 8) r |= MIX_ALL_RAMPS;
        return r;
    }
    if (m & 0x0001) r |= MIX_MAIN_L;
    if (m & 0x0002) r |= MIX_MAIN_R;
    if (m & 0x0004) r |= MIX_MAIN_S;
    if (m & 0x0008) r |= MIX_MAIN_L_RAMP | MIX_MAIN_R_RAMP | MIX_MAIN_S_RAMP;
    if (m & 0x0010) r |= MIX_AUXA_L;
    if (m & 0x0020) r |= MIX_AUXA_R;
    if (m & 0x0040) r |= MIX_AUXA_L_RAMP | MIX_AUXA_R_RAMP;
    if (m & 0x0080) r |= MIX_AUXA_S;
    if (m & 0x0100) r |= MIX_AUXA_S_RAMP;
    if (m & 0x0200) r |= MIX_AUXB_L;
    if (m & 0x0400) r |= MIX_AUXB_R;
    if (m & 0x0800) r |= MIX_AUXB_L_RAMP | MIX_AUXB_R_RAMP;
    if (m & 0x1000) r |= MIX_AUXB_S;
    if (m & 0x2000) r |= MIX_AUXB_S_RAMP;
    return r;
}

static void mix_add(int *out, const s16 *in, u32 n, u16 *vd, u16 *dpop, int ramp)
{
    u16 vol = vd[0], delta = ramp ? vd[1] : 0;
    u32 i;
    s16 v = 0;
    if (g_cxAxOld & 4)
    {
        for (i = 0; i < n; i++)
        {
            v = clamp16(((s64)in[i] * vol) >> 15);
            out[i] += v;
            vol = (u16)(vol + delta);
            *dpop = (u16)v;
        }
        vd[0] = vol;
        return;
    }
    for (i = 0; i + 4 <= n; i += 4)
    {
        u32 v1 = (u16)(vol + delta), v2 = (u16)(v1 + delta), v3 = (u16)(v2 + delta);
        s32 m0 = sat16(((s32)in[i] * (s32)vol) >> 15), m1 = sat16(((s32)in[i + 1] * (s32)v1) >> 15);
        s32 m2 = sat16(((s32)in[i + 2] * (s32)v2) >> 15), m3 = sat16(((s32)in[i + 3] * (s32)v3) >> 15);
        out[i] += m0;
        out[i + 1] += m1;
        out[i + 2] += m2;
        out[i + 3] += m3;
        vol = (u16)(v3 + delta);
        v = (s16)m3;
    }
    for (; i < n; i++)
    {
        v = (s16)sat16(((s32)in[i] * (s32)vol) >> 15);
        out[i] += v;
        vol = (u16)(vol + delta);
    }
    if (n) *dpop = (u16)v;
    vd[0] = vol;
}

struct VoiceFields
{
    int loopHi, endHi, curHi, format, yn1, yn2, gain, predScale, frac, ratioHi, srcType, last;
};
static const VoiceFields s_gcFields = { PB_LOOP_HI, PB_END_HI, PB_CUR_HI, PB_FORMAT, PB_YN1, PB_YN2, PB_GAIN,
                                        PB_PRED_SCALE, PB_FRAC, PB_RATIO_HI, PB_SRC_TYPE, PB_LAST };

static void voice_samples_old(CxSystem *s, u16 *pb, const PbLayout *L, const VoiceFields *F, s16 *samples, u32 count)
{
    s16 last[4];
    Accel a;
    u32 pos, ratio, i, read = 0;
    int k, idx = 0, type;
    s16 ring[4];
    a.start = hilo(pb, F->loopHi) & 0x3FFFFFFF;
    a.end = hilo(pb, F->endHi) & 0x3FFFFFFF;
    a.cur = hilo(pb, F->curHi) & 0xBFFFFFFF;
    a.format = pb[F->format];
    a.yn1 = (s16)pb[F->yn1];
    a.yn2 = (s16)pb[F->yn2];
    a.gain = (s16)pb[F->gain];
    a.predScale = pb[F->predScale] & 0x7F;
    a.stopped = 0;
    a.pb = pb;
    a.L = L;
    pos = pb[F->frac];
    ratio = hilo(pb, F->ratioHi);
    type = pb[F->srcType];
    for (k = 0; k < 4; k++) last[k] = (s16)pb[F->last + k];
    if (type == SRC_NEAREST)
    {
        for (i = 0; i < count; i++) samples[i] = read_sample(s, &a, pb);
        for (k = 0; k < 4; k++) last[k] = samples[count - 4 + k];
    }
    else
    {
        for (k = 0; k < 4; k++) ring[idx++ & 3] = last[k];
        for (i = 0; i < count; i++)
        {
            u16 frac, inv;
            pos += ratio;
            while (pos >= 0x10000)
            {
                ring[idx++ & 3] = read_sample(s, &a, pb);
                read++;
                pos -= 0x10000;
            }
            frac = (u16)(pos & 0xFFFF);
            inv = (u16)(0x10000 - frac);
            if (frac)
            {
                s32 s0 = ring[idx++ & 3], s1 = ring[idx++ & 3];
                samples[i] = (s16)((s0 * (s32)inv + s1 * (s32)frac) >> 16);
                idx += 2;
            }
            else
            {
                samples[i] = ring[idx++ & 3];
                idx += 3;
            }
        }
        for (k = 3; k >= 0; k--) last[k] = ring[--idx & 3];
    }
    (void)read;
    pb[F->frac] = (u16)(pos & 0xFFFF);
    for (k = 0; k < 4; k++) pb[F->last + k] = (u16)last[k];
    pb[F->curHi] = (u16)(a.cur >> 16);
    pb[F->curHi + 1] = (u16)a.cur;
    pb[F->yn1] = (u16)a.yn1;
    pb[F->yn2] = (u16)a.yn2;
    pb[F->predScale] = a.predScale;
}

static void voice_samples(CxSystem *s, u16 *pb, const PbLayout *L, const VoiceFields *F, s16 *samples, u32 count)
{
    Accel a;
    u32 pos, ratio, i, start, end, cur, decode, fsize, shift;
    s32 yn1, yn2, gain, r0, r1, r2, r3, c1, c2, scale;
    u16 ps;
    int stopped = 0, type, wii = g_cxWii;
    const u8 *aram = s->dsp.aram;
    const int coefs = L->coefs;
    if (g_cxAxOld & 1)
    {
        voice_samples_old(s, pb, L, F, samples, count);
        return;
    }
    start = hilo(pb, F->loopHi) & 0x3FFFFFFF;
    end = hilo(pb, F->endHi) & 0x3FFFFFFF;
    cur = hilo(pb, F->curHi) & 0xBFFFFFFF;
    a.format = pb[F->format];
    yn1 = (s16)pb[F->yn1];
    yn2 = (s16)pb[F->yn2];
    gain = (s16)pb[F->gain];
    ps = pb[F->predScale] & 0x7F;
    a.pb = pb;
    a.L = L;
    decode = (a.format >> 2) & 3;
    fsize = a.format & 3;
    shift = ((a.format >> 4) & 3) == 0 ? 11 : ((a.format >> 4) & 3) == 2 ? 16 : 0;
    pos = pb[F->frac];
    ratio = hilo(pb, F->ratioHi);
    type = pb[F->srcType];
#define AX_BYTE(ad) (wii ? aram_byte(s, (ad)) : aram[(ad) & 0xFFFFFF])
#define AX_PS()                                                                                         \
    do {                                                                                                \
        int i_ = (ps >> 4) & 7;                                                                         \
        c1 = (s16)pb[coefs + i_ * 2];                                                                   \
        c2 = (s16)pb[coefs + i_ * 2 + 1];                                                               \
        scale = 1 << (ps & 0xF);                                                                        \
    } while (0)
#define AX_SHIFT(x) (shift == 11 ? (x) >> 11 : shift == 16 ? (x) >> 16 : (x))
    AX_PS();
#define AX_READ(v)                                                                                      \
    do {                                                                                                \
        s16 raw_;                                                                                       \
        u32 step_ = 2;                                                                                  \
        if (stopped) { (v) = 0; break; }                                                                \
        if (fsize == 0) { u8 b_ = AX_BYTE(cur >> 1); raw_ = (s16)((cur & 1) ? (b_ & 0xF) : (b_ >> 4)); } \
        else if (fsize == 1) raw_ = (s16)AX_BYTE(cur);                                                  \
        else if (fsize == 2) raw_ = (s16)((AX_BYTE(cur * 2) << 8) | AX_BYTE(cur * 2 + 1));              \
        else raw_ = 0;                                                                                  \
        if (decode == 0)                                                                                \
        {                                                                                               \
            s32 t_;                                                                                     \
            raw_ &= 0xF;                                                                                \
            if (raw_ >= 8) raw_ -= 16;                                                                  \
            t_ = scale * raw_ + ((0x400 + c1 * yn1 + c2 * yn2) >> 11);                                  \
            (v) = clamp16(t_);                                                                          \
            yn2 = yn1;                                                                                  \
            yn1 = (v);                                                                                  \
            cur++;                                                                                      \
            if ((end & 0xF) == 0 && cur == end) cur = start + 1;                                        \
            else if ((end & 0xF) == 1 && cur == end - 1) cur = start;                                   \
            else if ((cur & 15) == 0)                                                                   \
            {                                                                                           \
                ps = AX_BYTE((cur & ~15u) >> 1);                                                        \
                AX_PS();                                                                                \
                cur += 2;                                                                               \
                step_ += 2;                                                                             \
            }                                                                                           \
        }                                                                                               \
        else                                                                                            \
        {                                                                                               \
            (v) = (s16)(AX_SHIFT((s32)gain * raw_) + AX_SHIFT(c1 * yn1) + AX_SHIFT(c2 * yn2));          \
            yn2 = yn1;                                                                                  \
            yn1 = (v);                                                                                  \
            if (decode != 1) cur++;                                                                     \
        }                                                                                               \
        if (cur == end + step_ - 1)                                                                     \
        {                                                                                               \
            cur = start;                                                                                \
            a.predScale = ps; a.yn1 = (s16)yn1; a.yn2 = (s16)yn2; a.stopped = 1;                        \
            end_exception(&a);                                                                          \
            ps = a.predScale; yn1 = a.yn1; yn2 = a.yn2; stopped = a.stopped;                            \
            AX_PS();                                                                                    \
        }                                                                                               \
        cur &= 0xBFFFFFFFu;                                                                             \
    } while (0)
    r0 = (s16)pb[F->last]; r1 = (s16)pb[F->last + 1]; r2 = (s16)pb[F->last + 2]; r3 = (s16)pb[F->last + 3];
    if (type == SRC_NEAREST)
    {
        for (i = 0; i < count; i++)
        {
            s16 v;
            AX_READ(v);
            samples[i] = v;
        }
        r0 = samples[count - 4]; r1 = samples[count - 3]; r2 = samples[count - 2]; r3 = samples[count - 1];
    }
    else
    {
        for (i = 0; i < count; i++)
        {
            u32 frac;
            pos += ratio;
            while (pos >= 0x10000)
            {
                s16 v;
                AX_READ(v);
                r0 = r1; r1 = r2; r2 = r3; r3 = v;
                pos -= 0x10000;
            }
            frac = pos & 0xFFFF;
            if (frac) samples[i] = (s16)((r0 * (s32)(0x10000 - frac) + r1 * (s32)frac) >> 16);
            else samples[i] = (s16)r0;
        }
    }
#undef AX_READ
#undef AX_BYTE
#undef AX_PS
#undef AX_SHIFT
    pb[F->frac] = (u16)(pos & 0xFFFF);
    pb[F->last] = (u16)r0; pb[F->last + 1] = (u16)r1; pb[F->last + 2] = (u16)r2; pb[F->last + 3] = (u16)r3;
    pb[F->curHi] = (u16)(cur >> 16);
    pb[F->curHi + 1] = (u16)cur;
    pb[F->yn1] = (u16)yn1;
    pb[F->yn2] = (u16)yn2;
    pb[F->predScale] = ps;
}

static void process_voice(CxSystem *s, u16 *pb, int **bufs, u32 count)
{
    static const int order[9] = { MAIN_L, MAIN_R, AUXA_L, AUXA_R, AUXB_L, AUXB_R, AUXB_S, MAIN_S, AUXA_S };
    static const u32 bit[9] = { MIX_MAIN_L, MIX_MAIN_R, MIX_AUXA_L, MIX_AUXA_R, MIX_AUXB_L, MIX_AUXB_R, MIX_AUXB_S,
                                MIX_MAIN_S, MIX_AUXA_S };
    static const int dpop[9] = { 0, 3, 1, 4, 2, 5, 8, 6, 7 };
    s16 samples[32];
    u32 i, mc;
    int k;
    if (pb[PB_RUNNING] != 1) return;
    voice_samples(s, pb, &s_gcLayout, &s_gcFields, samples, count);
    if (g_cxAxOld & 2)
        for (i = 0; i < count; i++)
        {
            s32 vol = (s16)pb[PB_VOL];
            samples[i] = clamp16(((s32)samples[i] * vol) >> 15);
            pb[PB_VOL] = (u16)(pb[PB_VOL] + pb[PB_VOL_DELTA]);
        }
    else
    {
        u16 vol = pb[PB_VOL], dv = pb[PB_VOL_DELTA];
        for (i = 0; i + 4 <= count; i += 4)
        {
            u16 v1 = (u16)(vol + dv), v2 = (u16)(v1 + dv), v3 = (u16)(v2 + dv);
            s32 e0 = sat16(((s32)samples[i] * (s32)(s16)vol) >> 15), e1 = sat16(((s32)samples[i + 1] * (s32)(s16)v1) >> 15);
            s32 e2 = sat16(((s32)samples[i + 2] * (s32)(s16)v2) >> 15), e3 = sat16(((s32)samples[i + 3] * (s32)(s16)v3) >> 15);
            samples[i] = (s16)e0; samples[i + 1] = (s16)e1; samples[i + 2] = (s16)e2; samples[i + 3] = (s16)e3;
            vol = (u16)(v3 + dv);
        }
        for (; i < count; i++)
        {
            samples[i] = (s16)sat16(((s32)samples[i] * (s32)(s16)vol) >> 15);
            vol = (u16)(vol + dv);
        }
        pb[PB_VOL] = vol;
    }
    if (pb[PB_LPF_ON])
    {
        s16 y = (s16)pb[PB_LPF_YN1];
        s32 a0 = pb[PB_LPF_A0], b0 = (s16)pb[PB_LPF_B0];
        for (i = 0; i < count; i++) y = samples[i] = clamp16((a0 * samples[i] + b0 * y) >> 15);
        pb[PB_LPF_YN1] = (u16)y;
    }
    mc = mixer_control(s, pb[PB_MIXER_CONTROL]);
    for (k = 0; k < 9; k++)
        if (mc & bit[k]) mix_add(bufs[order[k]], samples, count, pb + PB_MIXER + 2 * k, pb + PB_DPOP + dpop[k], (mc & (bit[k] << 1)) != 0);
}

static u32 s_voices, s_running, s_lists;

int g_cxAxDebug = -1;

static int ax_debug(void)
{
#if !defined(_XBOX)
    if (g_cxAxDebug < 0) g_cxAxDebug = getenv("CX_AX_DEBUG") != NULL;
#endif
    return g_cxAxDebug > 0;
}

static void process_pbs(CxSystem *s, u32 pbAddr)
{
    CxAX *ax = &s->dsp.ax;
    u16 pb[PB_WORDS];
    int n = 0;
    while (pbAddr && n++ < 512)
    {
        u16 updates[64];
        int ms, k, *bufs[9];
        if (!(g_cxAxOld & 8) && cx_load_be16(cx_ram(s, pbAddr + 2 * PB_RUNNING)) != 1)
        {
            u32 u = 0;
            for (k = 0; k < 5; k++) u |= cx_load_be16(cx_ram(s, pbAddr + 2 * (PB_NUM_UPDATES + k)));
            if (!u)
            {
                s_voices++;
                pbAddr = ((u32)cx_load_be16(cx_ram(s, pbAddr)) << 16) | cx_load_be16(cx_ram(s, pbAddr + 2));
                continue;
            }
        }
        read_pb(s, pbAddr, pb);
        s_voices++;
        if (pb[PB_RUNNING] == 1) s_running++;
        read_words(s, hilo(pb, PB_UPDATES_HI), updates, 64);
        for (k = 0; k < 9; k++) bufs[k] = ax->buf[k];
        for (ms = 0; ms < 5; ms++)
        {
            u32 start = 0, count, i;
            int j;
            for (j = 0; j < ms; j++) start += pb[PB_NUM_UPDATES + j];
            count = pb[PB_NUM_UPDATES + ms];
            if (start < 32 && count <= 32 - start)
                for (i = start; i < start + count; i++)
                    if (updates[2 * i] < PB_WORDS) pb[updates[2 * i]] = updates[2 * i + 1];
            process_voice(s, pb, bufs, 32);
            for (k = 0; k < 9; k++) bufs[k] += 32;
        }
        write_pb(s, pbAddr, pb);
        pbAddr = hilo(pb, PB_NEXT_HI);
    }
}

static void setup(CxSystem *s, u32 addr)
{
    CxAX *ax = &s->dsp.ax;
    u16 init[27];
    int b, j;
    read_words(s, addr, init, 27);
    for (b = 0; b < 9; b++)
    {
        s32 v = (s32)(((u32)init[3 * b] << 16) | init[3 * b + 1]);
        s16 d = (s16)init[3 * b + 2];
        for (j = 0; j < FRAME; j++) ax->buf[b][j] = v ? v + j * d : 0;
    }
}

static void download(CxSystem *s, u32 addr, int *buf, int add)
{
    u32 i;
    for (i = 0; i < FRAME; i++)
    {
        s32 v = (s32)cx_load_be32(cx_ram(s, addr + 4 * i));
        buf[i] = add ? buf[i] + v : v;
    }
}

static void output(CxSystem *s, u32 lrAddr, u32 surroundAddr)
{
    CxAX *ax = &s->dsp.ax;
    u32 i;
    int debug = ax_debug();
    if (debug && ++s_lists % 200 == 0)
    {
        int peak = 0;
        for (i = 0; i < FRAME; i++)
            if (abs(ax->buf[MAIN_L][i]) > peak) peak = abs(ax->buf[MAIN_L][i]);
        CX_INFO("[ax] %u outputs: %u voices seen, %u running (last 200), peak %d, L/R to %08X", s_lists, s_voices,
                s_running, peak, lrAddr);
        s_voices = s_running = 0;
    }
    upload(s, surroundAddr, ax->buf[MAIN_S]);
    for (i = 0; i < FRAME; i++)
    {
        cx_store_be16(cx_ram(s, lrAddr + 4 * i), (u16)clamp16(ax->buf[MAIN_R][i]));
        cx_store_be16(cx_ram(s, lrAddr + 4 * i + 2), (u16)clamp16(ax->buf[MAIN_L][i]));
    }
    cx_bus_code_written(&s->bus, lrAddr, FRAME * 4);
}

static void compressor(CxSystem *s, u16 threshold, u16 frames, u32 table)
{
    CxAX *ax = &s->dsp.ax;
    u32 i, off;
    int hit = 0;
    for (i = 0; i < FRAME && !hit; i++)
        if (ax->buf[MAIN_L][i] > (int)threshold || -ax->buf[MAIN_L][i] > (int)threshold ||
            ax->buf[MAIN_R][i] > (int)threshold || -ax->buf[MAIN_R][i] > (int)threshold)
            hit = 1;
    if (hit)
    {
        off = ax->compressorPos * FRAME * 2;
        ax->compressorPos = frames;
    }
    else if (ax->compressorPos)
    {
        ax->compressorPos--;
        off = (11 + ax->compressorPos) * FRAME * 2;
    }
    else
        return;
    for (i = 0; i < FRAME; i++)
    {
        u16 c = cx_load_be16(cx_ram(s, table + off + 2 * i));
        ax->buf[MAIN_L][i] = (int)(((s64)ax->buf[MAIN_L][i] * c) >> 15);
        ax->buf[MAIN_R][i] = (int)(((s64)ax->buf[MAIN_R][i] * c) >> 15);
    }
}

static void wii_command_list(CxSystem *s, u32 addr, u32 size);

void cx_ax_command_list(CxSystem *s, u32 addr, u32 size)
{
    CxAX *ax = &s->dsp.ax;
    if (g_cxWii)
    {
        wii_command_list(s, addr, size);
        return;
    }
    u16 *cl = ax->cmdlist;
    u32 i = 0, pbAddr = 0, guard = 0;
    if (size >= sizeof(ax->cmdlist) / 2) size = sizeof(ax->cmdlist) / 2 - 1;
    read_words(s, addr, cl, size ? size : 1);
    while (guard++ < 4096 && i < sizeof(ax->cmdlist) / 2 - 16)
    {
        u16 cmd = cl[i++];
        u32 a1, a2;
        switch (cmd)
        {
        case 0x00: setup(s, hilo(cl, i)); i += 2; break;
        case 0x01:
        {
            u32 a = hilo(cl, i), b, j, k;
            u16 vol[3];
            vol[0] = cl[i + 2], vol[1] = cl[i + 3], vol[2] = cl[i + 4];
            i += 5;
            for (b = 0; b < 3; b++)
                for (j = 0; j < 3; j++)
                    for (k = 0; k < FRAME; k++, a += 4)
                        ax->buf[b * 3 + j][k] += (int)(((s64)(s32)cx_load_be32(cx_ram(s, a)) * vol[b]) >> 15);
            break;
        }
        case 0x02: pbAddr = hilo(cl, i); i += 2; break;
        case 0x03: process_pbs(s, pbAddr); break;
        case 0x04: case 0x05:
        {
            int base = cmd == 0x04 ? AUXA_L : AUXB_L;
            a1 = hilo(cl, i);
            a2 = hilo(cl, i + 2);
            i += 4;
            if (a1)
            {
                upload(s, a1, ax->buf[base]);
                upload(s, a1 + FRAME * 4, ax->buf[base + 1]);
                upload(s, a1 + FRAME * 8, ax->buf[base + 2]);
            }
            download(s, a2, ax->buf[MAIN_L], 1);
            download(s, a2 + FRAME * 4, ax->buf[MAIN_R], 1);
            download(s, a2 + FRAME * 8, ax->buf[MAIN_S], 1);
            break;
        }
        case 0x06:
            a1 = hilo(cl, i);
            i += 2;
            upload(s, a1, ax->buf[MAIN_L]);
            upload(s, a1 + FRAME * 4, ax->buf[MAIN_R]);
            upload(s, a1 + FRAME * 8, ax->buf[MAIN_S]);
            break;
        case 0x07: case 0x11:
        {
            u32 k;
            a1 = hilo(cl, i);
            i += 2;
            for (k = 0; k < FRAME; k++)
            {
                int v = (int)cx_load_be32(cx_ram(s, a1 + 4 * k));
                ax->buf[MAIN_L][k] = cmd == 0x11 ? -v : v;
                ax->buf[MAIN_R][k] = v;
                ax->buf[MAIN_S][k] = 0;
            }
            break;
        }
        case 0x08: i += 10; break;
        case 0x09:
            a2 = hilo(cl, i);
            i += 2;
            download(s, a2, ax->buf[MAIN_L], 1);
            download(s, a2 + FRAME * 4, ax->buf[MAIN_R], 1);
            download(s, a2 + FRAME * 8, ax->buf[MAIN_S], 1);
            break;
        case 0x0A: case 0x0B: case 0x0C: break;
        case 0x0D:
            a1 = hilo(cl, i);
            size = cl[i + 2];
            if (size >= sizeof(ax->cmdlist) / 2) size = sizeof(ax->cmdlist) / 2 - 1;
            read_words(s, a1, cl, size ? size : 1);
            i = 0;
            break;
        case 0x0E:
            output(s, hilo(cl, i + 2), hilo(cl, i));
            i += 4;
            break;
        case 0x0F: return;
        case 0x10:
        {
            u32 k;
            a1 = hilo(cl, i);
            a2 = hilo(cl, i + 2);
            i += 4;
            upload(s, a1, ax->buf[AUXB_L]);
            upload(s, a1 + FRAME * 4, ax->buf[AUXB_R]);
            for (k = 0; k < FRAME; k++)
            {
                int l = (int)cx_load_be32(cx_ram(s, a2 + 4 * k)), r = (int)cx_load_be32(cx_ram(s, a2 + FRAME * 4 + 4 * k));
                ax->buf[AUXB_L][k] = l;
                ax->buf[MAIN_L][k] += l;
                ax->buf[AUXB_R][k] = r;
                ax->buf[MAIN_R][k] += r;
            }
            break;
        }
        case 0x12:
            compressor(s, cl[i], cl[i + 1], hilo(cl, i + 2));
            i += 4;
            break;
        case 0x13:
        {
            u32 up1 = hilo(cl, i), up2 = hilo(cl, i + 2);
            upload(s, up1, ax->buf[AUXA_L]);
            upload(s, up1 + FRAME * 4, ax->buf[AUXA_R]);
            upload(s, up1 + FRAME * 8, ax->buf[AUXA_S]);
            upload(s, up2, ax->buf[AUXB_S]);
            download(s, hilo(cl, i + 4), ax->buf[MAIN_L], 1);
            download(s, hilo(cl, i + 6), ax->buf[MAIN_R], 1);
            download(s, hilo(cl, i + 8), ax->buf[AUXB_L], 1);
            download(s, hilo(cl, i + 10), ax->buf[AUXB_R], 1);
            i += 12;
            break;
        }
        default:
        {
            static u32 reported;
            if (reported++ < 8) CX_WARN("[dsp] AX: unknown command %04X", cmd);
            return;
        }
        }
    }
}

enum
{
    W_NEXT_HI = 0, W_SRC_TYPE = 4, W_COEF_SELECT = 5, W_MC_HI = 6, W_RUNNING = 8, W_IS_STREAM = 9,
    W_MIXER = 10,
    W_DPOP = 41,
    W_NUM_UPDATES = 53, W_UPDATES_HI = 56,
    W_VOL = 58, W_VOL_DELTA = 59,
    W_LOOPING = 60, W_FORMAT = 61, W_LOOP_HI = 62, W_END_HI = 64, W_CUR_HI = 66,
    W_COEFS = 68, W_GAIN = 84, W_PRED_SCALE = 85, W_YN1 = 86, W_YN2 = 87,
    W_RATIO_HI = 88, W_FRAC = 90, W_LAST = 91,
    W_LOOP_PRED_SCALE = 95, W_LOOP_YN1 = 96, W_LOOP_YN2 = 97,
    W_LPF_ON = 98, W_LPF_YN1 = 99, W_LPF_A0 = 100, W_LPF_B0 = 101,
    W_BIQUAD = 102,
    W_WORDS = 155,
    WFRAME = 96,
    WBUFS = 12
};

static const PbLayout s_wiiLayout = { W_RUNNING, W_IS_STREAM, W_LOOPING, W_LOOP_PRED_SCALE, W_LOOP_YN1, W_LOOP_YN2,
                                      W_COEFS, -1 };
static const VoiceFields s_wiiFields = { W_LOOP_HI, W_END_HI, W_CUR_HI, W_FORMAT, W_YN1, W_YN2, W_GAIN,
                                         W_PRED_SCALE, W_FRAC, W_RATIO_HI, W_SRC_TYPE, W_LAST };

static int s_wbuf[WBUFS][WFRAME];
static u16 s_wLastMain = 0x8000, s_wLastAux[3] = { 0x8000, 0x8000, 0x8000 };
static u32 s_wCompressorPos;
static u16 s_wcl[1024];

u32 cx_ax_wii_parts(CxWiiStatePart *out)
{
    out[0].p = s_wbuf;
    out[0].size = (u32)sizeof(s_wbuf);
    out[1].p = &s_wLastMain;
    out[1].size = (u32)sizeof(s_wLastMain);
    out[2].p = s_wLastAux;
    out[2].size = (u32)sizeof(s_wLastAux);
    out[3].p = &s_wCompressorPos;
    out[3].size = (u32)sizeof(s_wCompressorPos);
    return 4;
}

static int wii_old(u32 crc) { return crc == 0xFA450138u || crc == 0x7699AF32u; }
static int wii_new_filter(u32 crc) { return crc == 0x347112BAu || crc == 0x4CC52064u; }

static u8 *wmem(CxSystem *s, u32 a) { return cx_ram(s, a & 0x1FFFFFFFu); }

static void wread(CxSystem *s, u32 addr, u16 *out, u32 n)
{
    u32 i;
    if (!wii_ram_ok(addr) || !wii_ram_ok(addr + 2 * n))
    {
        memset(out, 0, n * 2);
        return;
    }
    for (i = 0; i < n; i++) out[i] = cx_load_be16(wmem(s, addr + 2 * i));
}

static void wwrite(CxSystem *s, u32 addr, const u16 *in, u32 n)
{
    u32 i;
    if (!wii_ram_ok(addr) || !wii_ram_ok(addr + 2 * n)) return;
    for (i = 0; i < n; i++) cx_store_be16(wmem(s, addr + 2 * i), in[i]);
}

static void wupload(CxSystem *s, u32 addr, const int *buf, u32 n)
{
    u32 i;
    if (!wii_ram_ok(addr) || !wii_ram_ok(addr + 4 * n)) return;
    for (i = 0; i < n; i++) cx_store_be32(wmem(s, addr + 4 * i), (u32)buf[i]);
}

static s32 wload32(CxSystem *s, u32 a) { return wii_ram_ok(a) ? (s32)cx_load_be32(wmem(s, a)) : 0; }

static void wii_segments(u32 crc, int seg[3][2], int *n)
{
    if (wii_old(crc))
    {
        seg[0][0] = 0, seg[0][1] = W_BIQUAD + 4;
        seg[1][0] = W_BIQUAD + 10, seg[1][1] = W_WORDS;
        *n = 2;
    }
    else if (crc == 0xD9C4BF34u || crc == 0xADBC06BDu)
    {
        seg[0][0] = 0, seg[0][1] = W_NUM_UPDATES;
        seg[1][0] = W_NUM_UPDATES + 5, seg[1][1] = W_BIQUAD + 4;
        seg[2][0] = W_BIQUAD + 10, seg[2][1] = W_WORDS;
        *n = 3;
    }
    else
    {
        seg[0][0] = 0, seg[0][1] = W_NUM_UPDATES;
        seg[1][0] = W_NUM_UPDATES + 5, seg[1][1] = W_WORDS;
        *n = 2;
    }
}

static void wii_pb(CxSystem *s, u32 addr, u16 *pb, int write)
{
    int seg[3][2], n, k;
    u32 a = addr;
    wii_segments(s->dsp.ucodeCrc, seg, &n);
    if (!write) memset(pb, 0, W_WORDS * 2);
    for (k = 0; k < n; k++)
    {
        u32 len = (u32)(seg[k][1] - seg[k][0]);
        if (write) wwrite(s, a, pb + seg[k][0], len);
        else wread(s, a, pb + seg[k][0], len);
        a += len * 2;
    }
}

#define WON(b) (1u << (2 * (b)))
#define WRAMP(b) (1u << (2 * (b) + 1))

static u32 wii_mix_control(u32 m)
{
    u32 r = 0;
    if (m & 0x00000001) r |= WON(0);
    if (m & 0x00000002) r |= WON(1);
    if (m & 0x00000004) r |= WON(0) | WON(1) | WRAMP(0) | WRAMP(1);
    if (m & 0x00000008) r |= WON(2);
    if (m & 0x00000010) r |= WON(2) | WRAMP(2);
    if (m & 0x00010000) r |= WON(3);
    if (m & 0x00020000) r |= WON(4);
    if (m & 0x00040000) r |= WON(3) | WON(4) | WRAMP(3) | WRAMP(4);
    if (m & 0x00080000) r |= WON(5);
    if (m & 0x00100000) r |= WON(5) | WRAMP(5);
    if (m & 0x00200000) r |= WON(6);
    if (m & 0x00400000) r |= WON(7);
    if (m & 0x00800000) r |= WON(6) | WON(7) | WRAMP(6) | WRAMP(7);
    if (m & 0x01000000) r |= WON(8);
    if (m & 0x02000000) r |= WON(8) | WRAMP(8);
    if (m & 0x04000000) r |= WON(9);
    if (m & 0x08000000) r |= WON(10);
    if (m & 0x10000000) r |= WON(9) | WON(10) | WRAMP(9) | WRAMP(10);
    if (m & 0x20000000) r |= WON(11);
    if (m & 0x40000000) r |= WON(11) | WRAMP(11);
    return r;
}

static void biquad(s16 *x, u32 n, u16 *f)
{
    u32 i;
    s64 b0 = (s16)f[5], b1 = (s16)f[6], b2 = (s16)f[7], a1 = (s16)f[8], a2 = (s16)f[9];
    s16 x1 = (s16)f[1], x2 = (s16)f[2], y1 = (s16)f[3], y2 = (s16)f[4];
    for (i = 0; i < n; i++)
    {
        s16 xn0 = x[i], yn0;
        s64 t = b0 * xn0 + b1 * x1 + b2 * x2 + a1 * y1 + a2 * y2;
        t <<= 2;
        t += (t & 0x10000) ? 0x8000 : 0x7FFF;
        yn0 = clamp16(t >> 16);
        x2 = x1; y2 = y1; x1 = xn0; y1 = yn0;
        x[i] = yn0;
    }
    f[1] = (u16)x1; f[2] = (u16)x2; f[3] = (u16)y1; f[4] = (u16)y2;
}

static void wii_voice(CxSystem *s, u16 *pb, int **bufs, u32 count)
{
    static const int mixer[WBUFS] = { 0, 1, 8, 2, 3, 9, 4, 5, 10, 6, 7, 11 };
    static const int dpop[WBUFS] = { 0, 4, 8, 1, 5, 9, 2, 6, 10, 3, 7, 11 };
    s16 samples[WFRAME];
    u32 i, mc;
    int b;
    if (pb[W_RUNNING] != 1) return;
    voice_samples(s, pb, &s_wiiLayout, &s_wiiFields, samples, count);
    if (g_cxAxOld & 2)
        for (i = 0; i < count; i++)
        {
            s32 vol = pb[W_VOL];
            samples[i] = clamp16(((s32)samples[i] * vol) >> 15);
            pb[W_VOL] = (u16)(pb[W_VOL] + pb[W_VOL_DELTA]);
        }
    else
    {
        u16 vol = pb[W_VOL], dv = pb[W_VOL_DELTA];
        for (i = 0; i + 4 <= count; i += 4)
        {
            u16 v1 = (u16)(vol + dv), v2 = (u16)(v1 + dv), v3 = (u16)(v2 + dv);
            s32 e0 = sat16(((s32)samples[i] * (s32)vol) >> 15), e1 = sat16(((s32)samples[i + 1] * (s32)v1) >> 15);
            s32 e2 = sat16(((s32)samples[i + 2] * (s32)v2) >> 15), e3 = sat16(((s32)samples[i + 3] * (s32)v3) >> 15);
            samples[i] = (s16)e0; samples[i + 1] = (s16)e1; samples[i + 2] = (s16)e2; samples[i + 3] = (s16)e3;
            vol = (u16)(v3 + dv);
        }
        for (; i < count; i++)
        {
            samples[i] = (s16)sat16(((s32)samples[i] * (s32)vol) >> 15);
            vol = (u16)(vol + dv);
        }
        pb[W_VOL] = vol;
    }
    if (pb[W_LPF_ON])
    {
        s16 y = (s16)pb[W_LPF_YN1];
        s32 a0 = pb[W_LPF_A0], b0 = (s16)pb[W_LPF_B0];
        for (i = 0; i < count; i++) y = samples[i] = clamp16((a0 * samples[i] + b0 * y) >> 15);
        pb[W_LPF_YN1] = (u16)y;
    }
    if (wii_new_filter(s->dsp.ucodeCrc) && pb[W_BIQUAD]) biquad(samples, count, pb + W_BIQUAD);
    mc = wii_mix_control(hilo(pb, W_MC_HI));
    for (b = 0; b < WBUFS; b++)
        if (mc & WON(b))
            mix_add(bufs[b], samples, count, pb + W_MIXER + 2 * mixer[b], pb + W_DPOP + dpop[b], (mc & WRAMP(b)) != 0);
}

static void wii_process(CxSystem *s, u32 pbAddr)
{
    u16 pb[W_WORDS];
    int n = 0, b, old = wii_old(s->dsp.ucodeCrc);
    while (pbAddr && n++ < 512)
    {
        int *bufs[WBUFS];
        if (!(g_cxAxOld & 8) && wii_ram_ok(pbAddr) && wii_ram_ok(pbAddr + 2 * W_WORDS) &&
            cx_load_be16(wmem(s, pbAddr + 2 * W_RUNNING)) != 1 &&
            (!old || !(cx_load_be16(wmem(s, pbAddr + 2 * W_NUM_UPDATES)) | cx_load_be16(wmem(s, pbAddr + 2 * W_NUM_UPDATES + 2)) |
                       cx_load_be16(wmem(s, pbAddr + 2 * W_NUM_UPDATES + 4)))))
        {
            s_voices++;
            pbAddr = ((u32)cx_load_be16(wmem(s, pbAddr)) << 16) | cx_load_be16(wmem(s, pbAddr + 2));
            continue;
        }
        wii_pb(s, pbAddr, pb, 0);
        s_voices++;
        if (pb[W_RUNNING] == 1) s_running++;
        for (b = 0; b < WBUFS; b++) bufs[b] = s_wbuf[b];
        if (old && (pb[W_NUM_UPDATES] | pb[W_NUM_UPDATES + 1] | pb[W_NUM_UPDATES + 2]))
        {
            u16 updates[64];
            int ms;
            wread(s, hilo(pb, W_UPDATES_HI), updates, 64);
            for (ms = 0; ms < 3; ms++)
            {
                u32 start = 0, count, i;
                int j;
                for (j = 0; j < ms; j++) start += pb[W_NUM_UPDATES + j];
                count = pb[W_NUM_UPDATES + ms];
                if (start < 32 && count <= 32 - start)
                    for (i = start; i < start + count; i++)
                        if (updates[2 * i] < W_WORDS) pb[updates[2 * i]] = updates[2 * i + 1];
                wii_voice(s, pb, bufs, 32);
                for (b = 0; b < WBUFS; b++) bufs[b] += 32;
            }
        }
        else
            wii_voice(s, pb, bufs, WFRAME);
        wii_pb(s, pbAddr, pb, 1);
        pbAddr = hilo(pb, W_NEXT_HI);
    }
}

static void wii_ramp(u16 *out, u16 v1, u16 v2, u32 n)
{
    float cur = v1;
    u32 i;
    for (i = 0; i < n; i++)
    {
        cur += ((float)v2 - (float)v1) / (float)n;
        out[i] = (u16)cur;
    }
}

static void wii_setup(CxSystem *s, u32 addr)
{
    u16 init[3 * WBUFS];
    int b, j;
    wread(s, addr, init, 3 * WBUFS);
    for (b = 0; b < WBUFS; b++)
    {
        s32 v = (s32)(((u32)init[3 * b] << 16) | init[3 * b + 1]);
        s16 d = (s16)init[3 * b + 2];
        for (j = 0; j < WFRAME; j++) s_wbuf[b][j] = v ? v + j * d : 0;
    }
}

static void wii_mix_aux(CxSystem *s, int aux, u32 writeAddr, u32 readAddr, u16 volume)
{
    u16 ramp[WFRAME];
    int k;
    u32 j;
    wii_ramp(ramp, s_wLastAux[aux], volume, WFRAME);
    s_wLastAux[aux] = volume;
    if (writeAddr)
        for (k = 0; k < 3; k++) wupload(s, writeAddr + k * WFRAME * 4, s_wbuf[3 + 3 * aux + k], WFRAME);
    for (k = 0; k < 3; k++)
        for (j = 0; j < WFRAME; j++)
            s_wbuf[k][j] += (s32)(((s64)wload32(s, readAddr + (k * WFRAME + j) * 4) * ramp[j]) >> 15);
}

static void wii_upload_aux_mix(CxSystem *s, int aux, const u32 *addr, u16 volume)
{
    int *l = s_wbuf[3 + 3 * aux], *r = s_wbuf[4 + 3 * aux], *sur = s_wbuf[5 + 3 * aux];
    int *auxc = aux ? s_wbuf[11] : s_wbuf[10];
    int *dest[4] = { s_wbuf[0], s_wbuf[1], s_wbuf[2], s_wbuf[9] };
    u16 ramp[WFRAME];
    u32 m, i;
    wupload(s, addr[0], l, WFRAME);
    wupload(s, addr[0] + WFRAME * 4, r, WFRAME);
    wupload(s, addr[0] + WFRAME * 8, sur, WFRAME);
    wupload(s, addr[1], auxc, WFRAME);
    wii_ramp(ramp, s_wLastAux[aux], volume, WFRAME);
    s_wLastAux[aux] = volume;
    for (m = 0; m < 4; m++)
        for (i = 0; i < WFRAME; i++)
            dest[m][i] += (s32)(((s64)wload32(s, addr[2 + m] + 4 * i) * ramp[i]) >> 15);
}

static void wii_add_lr(CxSystem *s, u32 addr, int neg, int sub)
{
    u32 i;
    for (i = 0; i < WFRAME; i++)
    {
        s32 v = wload32(s, addr + 4 * i);
        if (neg) v = -v;
        s_wbuf[0][i] += v;
        if (!sub) s_wbuf[1][i] += v;
    }
    if (sub)
        for (i = 0; i < WFRAME; i++) s_wbuf[1][i] -= wload32(s, addr + WFRAME * 4 + 4 * i);
}

static void wii_compressor(CxSystem *s, u16 threshold, u16 frames, u32 table)
{
    u32 i, off;
    int hit = 0;
    for (i = 0; i < WFRAME && !hit; i++)
        if (abs(s_wbuf[0][i]) > (int)threshold || abs(s_wbuf[1][i]) > (int)threshold) hit = 1;
    if (hit)
    {
        off = s_wCompressorPos * WFRAME * 2;
        s_wCompressorPos = frames;
    }
    else if (s_wCompressorPos)
    {
        s_wCompressorPos--;
        off = (11 + s_wCompressorPos) * WFRAME * 2;
    }
    else
        return;
    for (i = 0; i < WFRAME; i++)
    {
        u32 a = table + off + 2 * i;
        u16 c = wii_ram_ok(a) ? cx_load_be16(wmem(s, a)) : 0x8000;
        s_wbuf[0][i] = (int)(((s64)s_wbuf[0][i] * c) >> 15);
        s_wbuf[1][i] = (int)(((s64)s_wbuf[1][i] * c) >> 15);
    }
}

static void wii_output(CxSystem *s, u32 lrAddr, u32 surroundAddr, u16 volume, int auxc)
{
    u16 ramp[WFRAME];
    u32 i;
    int debug = ax_debug();
    wii_ramp(ramp, s_wLastMain, volume, WFRAME);
    s_wLastMain = volume;
    wupload(s, surroundAddr, s_wbuf[2], WFRAME);
    if (auxc) wupload(s, surroundAddr + WFRAME * 4, s_wbuf[9], WFRAME);
    if (debug && ++s_lists % 300 == 0)
    {
        int peak = 0;
        for (i = 0; i < WFRAME; i++)
            if (abs(s_wbuf[0][i]) > peak) peak = abs(s_wbuf[0][i]);
        CX_INFO("[ax] Wii: %u outputs: %u voices seen, %u running (last 300), peak %d, L/R to %08X", s_lists, s_voices,
                s_running, peak, lrAddr);
        s_voices = s_running = 0;
    }
    if (!wii_ram_ok(lrAddr) || !wii_ram_ok(lrAddr + WFRAME * 4)) return;
    for (i = 0; i < WFRAME; i++)
    {
        s16 l = clamp16(((s64)s_wbuf[0][i] * ramp[i]) >> 15), r = clamp16(((s64)s_wbuf[1][i] * ramp[i]) >> 15);
        cx_store_be16(wmem(s, lrAddr + 4 * i), (u16)r);
        cx_store_be16(wmem(s, lrAddr + 4 * i + 2), (u16)l);
    }
    cx_bus_code_written(&s->bus, lrAddr & 0x1FFFFFFFu, WFRAME * 4);
}

static void wii_wm_output(CxSystem *s, const u32 *addr)
{
    u16 zero[18];
    int k;
    memset(zero, 0, sizeof(zero));
    for (k = 0; k < 4; k++) wwrite(s, addr[k], zero, 18);
}

static void wii_command_list(CxSystem *s, u32 addr, u32 size)
{
    u16 *cl = s_wcl;
    u32 i = 0, guard = 0, crc = s->dsp.ucodeCrc, pbAddr = 0;
    int old = wii_old(crc);
    if (size >= sizeof(s_wcl) / 2) size = sizeof(s_wcl) / 2 - 1;
    wread(s, addr, cl, size ? size : 1);
    while (guard++ < 4096 && i < sizeof(s_wcl) / 2 - 16)
    {
        u16 cmd = cl[i++];
        if (old)
        {
            if (cmd == 4)
            {
                pbAddr = hilo(cl, i);
                i += 2;
                continue;
            }
            if (cmd == 5)
            {
                wii_process(s, pbAddr);
                continue;
            }
            if (cmd > 5) cmd--;
        }
        switch (cmd)
        {
        case 0x00: wii_setup(s, hilo(cl, i)); i += 2; break;
        case 0x01: case 0x02: wii_add_lr(s, hilo(cl, i), cmd == 2, 0); i += 2; break;
        case 0x03: wii_add_lr(s, hilo(cl, i), 0, 1); i += 2; break;
        case 0x04: wii_process(s, hilo(cl, i)); i += 2; break;
        case 0x05: case 0x06: case 0x07:
            wii_mix_aux(s, cmd - 5, hilo(cl, i + 1), hilo(cl, i + 3), cl[i]);
            i += 5;
            break;
        case 0x08: case 0x09:
        {
            u32 a[6];
            int k;
            u16 vol = cl[i++];
            for (k = 0; k < 6; k++) a[k] = hilo(cl, i + 2 * k);
            i += 12;
            wii_upload_aux_mix(s, cmd == 9, a, vol);
            break;
        }
        case 0x0A: wii_compressor(s, cl[i], cl[i + 1], hilo(cl, i + 2)); i += 4; break;
        case 0x0B: case 0x0C:
        {
            u16 vol = (old || crc == 0xD9C4BF34u) ? 0x8000 : cl[i++];
            wii_output(s, hilo(cl, i + 2), hilo(cl, i), vol, cmd == 0x0C);
            i += 4;
            break;
        }
        case 0x0D:
        {
            u32 a[4];
            int k;
            for (k = 0; k < 4; k++) a[k] = hilo(cl, i + 2 * k);
            i += 8;
            wii_wm_output(s, a);
            break;
        }
        case 0x0E: return;
        default:
        {
            static u32 reported;
            if (reported++ < 8) CX_WARN("[dsp] AX Wii: unknown command %04X", cmd);
            return;
        }
        }
    }
}

static u32 ax_rnd(u32 *x)
{
    *x ^= *x << 13;
    *x ^= *x >> 17;
    *x ^= *x << 5;
    return *x;
}

static void biquad_old(s16 *x, u32 n, u16 *f)
{
    u32 i;
    for (i = 0; i < n; i++)
    {
        s16 xn0 = x[i], yn0;
        s64 t = (s64)(s16)f[5] * xn0 + (s64)(s16)f[6] * (s16)f[1] + (s64)(s16)f[7] * (s16)f[2] +
                (s64)(s16)f[8] * (s16)f[3] + (s64)(s16)f[9] * (s16)f[4];
        t <<= 2;
        t += (t & 0x10000) ? 0x8000 : 0x7FFF;
        yn0 = clamp16(t >> 16);
        f[2] = f[1];
        f[4] = f[3];
        f[1] = (u16)xn0;
        f[3] = (u16)yn0;
        x[i] = yn0;
    }
}

static void ax_test_pb(u32 *x, u16 *pb, int words, const VoiceFields *F, int running, int wii)
{
    int k;
    u32 len = 16 + ax_rnd(x) % 600, start = ax_rnd(x) % (wii ? 0x200000u : 0x800000u), cur = start + ax_rnd(x) % len;
    u32 ratio = 0x800 + ax_rnd(x) % 0x30000;
    for (k = 0; k < words; k++) pb[k] = (u16)ax_rnd(x);
    pb[running] = (ax_rnd(x) & 15) ? 1 : 0;
    pb[F->srcType] = (u16)(ax_rnd(x) % 3);
    pb[F->format] = (u16)(ax_rnd(x) & 0x3F);
    pb[F->loopHi] = (u16)(start >> 16); pb[F->loopHi + 1] = (u16)start;
    pb[F->endHi] = (u16)((start + len) >> 16); pb[F->endHi + 1] = (u16)(start + len);
    pb[F->curHi] = (u16)(cur >> 16); pb[F->curHi + 1] = (u16)cur;
    pb[F->ratioHi] = (u16)(ratio >> 16); pb[F->ratioHi + 1] = (u16)ratio;
    pb[F->predScale] &= 0x7F;
}

int cx_ax_selftest(u32 cases, u32 seed)
{
    CxSystem *s = (CxSystem *)calloc(1, sizeof(CxSystem));
    u32 x = seed ? seed : 1, c, i, bad = 0;
    int wiiWas = g_cxWii, oldWas = g_cxAxOld;
    static int bA[WBUFS][WFRAME], bB[WBUFS][WFRAME];
#if !defined(_XBOX)
    if (getenv("CX_AX_TESTOLD")) g_cxAxTestOld = atoi(getenv("CX_AX_TESTOLD"));
#endif
    s->dsp.aram = (u8 *)malloc(16 << 20);
    s->bus.ram = (u8 *)malloc(0x02000000);
    for (i = 0; i < (16u << 20); i++) s->dsp.aram[i] = (u8)ax_rnd(&x);
    for (i = 0; i < 0x02000000u; i++) s->bus.ram[i] = (u8)ax_rnd(&x);
    for (c = 0; c < cases && bad < 5; c++)
    {
        int wii = (int)(c & 1), b, ms, k;
        u16 pA[W_WORDS], pB[W_WORDS];
        int *bufA[WBUFS], *bufB[WBUFS];
        g_cxWii = wii;
        s->dsp.ucodeCrc = wii ? ((ax_rnd(&x) & 1) ? 0x347112BAu : 0x3AD3B7ACu) : ((ax_rnd(&x) & 3) ? 0x3DAF59B9u : OLD_AX);
        if (wii) ax_test_pb(&x, pA, W_WORDS, &s_wiiFields, W_RUNNING, 1);
        else ax_test_pb(&x, pA, PB_WORDS, &s_gcFields, PB_RUNNING, 0);
        if (c & 2)
            for (k = 0; k < 4; k++) pA[ax_rnd(&x) % (u32)(wii ? W_WORDS : PB_WORDS)] = (u16)(ax_rnd(&x) & 1);
        pA[wii ? W_RUNNING : PB_RUNNING] = 1;
        memcpy(pB, pA, sizeof(pA));
        for (b = 0; b < WBUFS; b++)
            for (i = 0; i < WFRAME; i++) bA[b][i] = bB[b][i] = (int)(s16)ax_rnd(&x);
        for (ms = 0; ms < 3; ms++)
        {
            for (b = 0; b < WBUFS; b++) { bufA[b] = bA[b] + 32 * ms; bufB[b] = bB[b] + 32 * ms; }
            g_cxAxOld = 15;
            if (wii) wii_voice(s, pA, bufA, 32); else process_voice(s, pA, bufA, 32);
            g_cxAxOld = 0;
            if (wii) wii_voice(s, pB, bufB, 32); else process_voice(s, pB, bufB, 32);
        }
        if (memcmp(pA, pB, (wii ? W_WORDS : PB_WORDS) * 2) || memcmp(bA, bB, sizeof(bA)))
        {
            for (k = 0; k < (wii ? W_WORDS : PB_WORDS) && pA[k] == pB[k]; k++) {}
            CX_WARN("[ax-test] case %u (%s, format %02X, src %u, ratio %04X%04X, cur %04X%04X, end %04X%04X): differs (first PB word %d: %04X vs %04X)", c, wii ? "Wii" : "GC",
                    pA[wii ? W_FORMAT : PB_FORMAT], pA[wii ? W_SRC_TYPE : PB_SRC_TYPE], pA[wii ? W_RATIO_HI : PB_RATIO_HI], pA[(wii ? W_RATIO_HI : PB_RATIO_HI) + 1],
                    pA[wii ? W_CUR_HI : PB_CUR_HI], pA[(wii ? W_CUR_HI : PB_CUR_HI) + 1], pA[wii ? W_END_HI : PB_END_HI], pA[(wii ? W_END_HI : PB_END_HI) + 1],
                    k, k < W_WORDS ? pA[k] : 0, k < W_WORDS ? pB[k] : 0);
            bad++;
        }
        {
            s16 xa[96], xb[96];
            u16 fa[10], fb[10];
            for (i = 0; i < 96; i++) xa[i] = xb[i] = (s16)ax_rnd(&x);
            for (i = 0; i < 10; i++) fa[i] = fb[i] = (u16)ax_rnd(&x);
            biquad_old(xa, 96, fa);
            biquad(xb, 96, fb);
            if (memcmp(xa, xb, sizeof(xa)) || memcmp(fa, fb, sizeof(fa)))
            {
                CX_WARN("[ax-test] case %u: biquad differs", c);
                bad++;
            }
        }
    }
    {
        enum { CHAIN = 40, BASE = 0x00100000, STRIDE = 0x200, UPD = 0x00180000, REGION = 0x00100000 };
        static u8 snap[REGION], after[REGION];
        static int bufSnap[9][FRAME], bufOld[9][FRAME], wbufSnap[WBUFS][WFRAME], wbufOld[WBUFS][WFRAME];
        u32 chains = cases / 50 + 1, ch;
        for (ch = 0; ch < chains && bad < 5; ch++)
        {
            int wii = (int)(ch & 1), v, k;
            g_cxWii = wii;
            s->dsp.ucodeCrc = wii ? ((ax_rnd(&x) & 1) ? 0xFA450138u : 0x3AD3B7ACu) : ((ax_rnd(&x) & 3) ? 0x3DAF59B9u : OLD_AX);
            for (v = 0; v < CHAIN; v++)
            {
                u16 pb[W_WORDS];
                u32 a = BASE + STRIDE * (u32)v, next = v + 1 < CHAIN ? a + STRIDE : 0, r = ax_rnd(&x);
                int words = wii ? W_WORDS : PB_WORDS, nu = wii ? W_NUM_UPDATES : PB_NUM_UPDATES, nn = wii ? 3 : 5;
                if (wii) ax_test_pb(&x, pb, W_WORDS, &s_wiiFields, W_RUNNING, 1);
                else ax_test_pb(&x, pb, PB_WORDS, &s_gcFields, PB_RUNNING, 0);
                pb[wii ? W_RUNNING : PB_RUNNING] = (r & 3) == 0 ? 1 : (u16)(r >> 8 & 3);
                for (k = 0; k < nn; k++) pb[nu + k] = (r & 0x30) == 0 ? (u16)(ax_rnd(&x) % 4) : 0;
                pb[wii ? W_UPDATES_HI : PB_UPDATES_HI] = (u16)((UPD + 0x100u * (u32)v) >> 16);
                pb[(wii ? W_UPDATES_HI : PB_UPDATES_HI) + 1] = (u16)(UPD + 0x100u * (u32)v);
                pb[0] = (u16)(next >> 16);
                pb[1] = (u16)next;
                for (k = 0; k < 64; k += 2)
                {
                    u32 ua = UPD + 0x100u * (u32)v + 2u * (u32)k;
                    u16 idx = (ax_rnd(&x) & 1) ? (u16)(wii ? W_RUNNING : PB_RUNNING) : (u16)(2 + ax_rnd(&x) % (u32)(words - 2));
                    cx_store_be16(s->bus.ram + ua, idx);
                    cx_store_be16(s->bus.ram + ua + 2, (u16)(ax_rnd(&x) & 1));
                }
                if (wii) wii_pb(s, a, pb, 1);
                else write_pb(s, a, pb);
            }
            memcpy(snap, s->bus.ram + BASE, REGION);
            memcpy(bufSnap, s->dsp.ax.buf, sizeof(bufSnap));
            memcpy(wbufSnap, s_wbuf, sizeof(wbufSnap));
            g_cxAxOld = g_cxAxTestOld;
            if (wii) wii_process(s, BASE); else process_pbs(s, BASE);
            memcpy(after, s->bus.ram + BASE, REGION);
            memcpy(bufOld, s->dsp.ax.buf, sizeof(bufOld));
            memcpy(wbufOld, s_wbuf, sizeof(wbufOld));
            memcpy(s->bus.ram + BASE, snap, REGION);
            memcpy(s->dsp.ax.buf, bufSnap, sizeof(bufSnap));
            memcpy(s_wbuf, wbufSnap, sizeof(wbufSnap));
            g_cxAxOld = 0;
            if (wii) wii_process(s, BASE); else process_pbs(s, BASE);
            if (memcmp(after, s->bus.ram + BASE, REGION) || memcmp(bufOld, s->dsp.ax.buf, sizeof(bufOld)) ||
                memcmp(wbufOld, s_wbuf, sizeof(wbufOld)))
            {
                u32 o = 0;
                while (o < REGION && after[o] == s->bus.ram[BASE + o]) o++;
                CX_WARN("[ax-test] chain %u (%s, crc %08X): differs (RAM at +%X: voice %u word %u, %02X vs %02X; buffers %s)", ch,
                        wii ? "Wii" : "GC", s->dsp.ucodeCrc, o, o / STRIDE, (o % STRIDE) / 2, o < REGION ? after[o] : 0,
                        o < REGION ? s->bus.ram[BASE + o] : 0,
                        memcmp(bufOld, s->dsp.ax.buf, sizeof(bufOld)) || memcmp(wbufOld, s_wbuf, sizeof(wbufOld)) ? "differ" : "equal");
                bad++;
            }
        }
        CX_INFO("AX TEST: %u voice chains", ch);
    }
    g_cxWii = wiiWas;
    g_cxAxOld = oldWas;
    CX_INFO("AX TEST: %u cases, %u differ", c, bad);
    free(s->dsp.aram);
    free(s->bus.ram);
    free(s);
    return bad ? 1 : 0;
}

void cx_ax_bench(u32 n, u64 (*clock)(void), double cyclesPerTick)
{
    enum { V = 18 };
    CxSystem *s = (CxSystem *)calloc(1, sizeof(CxSystem));
    u32 x = 12345, i, v, it;
    int pass, wiiWas = g_cxWii, oldWas = g_cxAxOld;
    static u16 pbs[V][PB_WORDS];
    s->dsp.aram = (u8 *)malloc(16 << 20);
    s->bus.ram = (u8 *)malloc(0x02000000);
    for (i = 0; i < (16u << 20); i += 4) *(u32 *)(s->dsp.aram + i) = ax_rnd(&x);
    memset(s->bus.ram, 0, 0x02000000);
    g_cxWii = 0;
    s->dsp.ucodeCrc = 0x3DAF59B9u;
    for (v = 0; v < V; v++)
    {
        u16 *pb = pbs[v];
        ax_test_pb(&x, pb, PB_WORDS, &s_gcFields, PB_RUNNING, 0);
        pb[PB_RUNNING] = 1;
        pb[PB_FORMAT] = (v & 1) ? 0x00 : 0x0A;
        pb[PB_SRC_TYPE] = SRC_LINEAR;
        pb[PB_RATIO_HI] = 0; pb[PB_RATIO_LO] = (u16)(0x8000 + 0x800 * v);
        pb[PB_LOOPING] = 1;
        pb[PB_MIXER_CONTROL] = 0x0003 | ((v & 3) == 0 ? 0x0010 | 0x0020 : 0);
        for (i = 0; i < 5; i++) pb[PB_NUM_UPDATES + i] = 0;
        pb[PB_UPDATES_HI] = 0x0010; pb[PB_UPDATES_LO] = 0;
        pb[PB_NEXT_HI] = (u16)(v + 1 < V ? (0x00200000u + 0x100u * (v + 1)) >> 16 : 0);
        pb[PB_NEXT_LO] = (u16)(v + 1 < V ? (0x00200000u + 0x100u * (v + 1)) : 0);
        write_words(s, 0x00200000u + 0x100u * v, pb, PB_WORDS);
    }
    for (pass = 0; pass < 4; pass++)
    {
        u64 t0, t1;
        g_cxAxOld = (pass & 1) ? 15 : 0;
        t0 = clock();
        for (it = 0; it < n; it++)
        {
            if (pass < 2) process_pbs(s, 0x00200000u);
            else
                for (v = 0; v < V; v++)
                {
                    int *bufs[9], k, ms;
                    for (k = 0; k < 9; k++) bufs[k] = s->dsp.ax.buf[k];
                    for (ms = 0; ms < 5; ms++)
                    {
                        process_voice(s, pbs[v], bufs, 32);
                        for (k = 0; k < 9; k++) bufs[k] += 32;
                    }
                }
        }
        t1 = clock();
        CX_INFO("[axbench] %s, %s loops: %.0f Xenon cycles a list (%u voices), %.1f a voice-sample", pass < 2 ? "process_pbs" : "voices only",
                (pass & 1) ? "old" : "new", (double)(t1 - t0) * cyclesPerTick / n, (u32)V, (double)(t1 - t0) * cyclesPerTick / n / (V * FRAME));
    }
    {
        static s16 smp[32];
        u64 t0, t1, t2;
        int *buf = s->dsp.ax.buf[0];
        g_cxAxOld = 0;
        t0 = clock();
        for (it = 0; it < n; it++)
            for (v = 0; v < V; v++)
                for (i = 0; i < 5; i++) voice_samples(s, pbs[v], &s_gcLayout, &s_gcFields, smp, 32);
        t1 = clock();
        for (it = 0; it < n; it++)
            for (v = 0; v < V; v++)
                for (i = 0; i < 5; i++) mix_add(buf, smp, 32, pbs[v] + PB_MIXER, pbs[v] + PB_DPOP, 1);
        t2 = clock();
        CX_INFO("[axbench] parts a voice-sample: samples %.1f, one mix %.1f Xenon cycles", (double)(t1 - t0) * cyclesPerTick / n / (V * FRAME),
                (double)(t2 - t1) * cyclesPerTick / n / (V * FRAME));
    }
    g_cxWii = wiiWas;
    g_cxAxOld = oldWas;
    free(s->dsp.aram);
    free(s->bus.ram);
    free(s);
}
