// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_axfx.h"

#include <string.h>

#include "../common/cx_endian.h"
#include "../mem/cx_bus.h"
#if defined(_XBOX)
#include <ppcintrinsics.h>
#include <vectorintrinsics.h>
#endif

enum { REV_WORDS = 329, REV_N = 96 };
enum { REV_CYC = 58, REV_CYC_SAMPLE = 442 };
static const u32 s_reverb[REV_WORDS] = {
    0x9421FF90u, 0x7C0802A6u, 0x90010074u, 0x39610070u, 0x48062331u, 0x8004010Cu, 0x2C000000u, 0x41820010u,
    0x540007FAu, 0x9004010Cu, 0x480004E4u, 0x80E40138u, 0x80C30000u, 0x80A30004u, 0x2C070000u, 0x80030008u,
    0x90C1002Cu, 0x90A10030u, 0x90010034u, 0x4182001Cu, 0x80A70000u, 0x80670004u, 0x80070008u, 0x90A10008u,
    0x9061000Cu, 0x90010010u, 0x80E4013Cu, 0x2C070000u, 0x41820010u, 0x80670000u, 0x80A70004u, 0x80C70008u,
    0xC0029508u, 0x3BE00000u, 0xC0240108u, 0x3BA00000u, 0xC0A2950Cu, 0x3C004330u, 0xC0640134u, 0xEC800828u,
    0xC0429510u, 0x3BC00003u, 0xC004012Cu, 0xECA500F2u, 0xC06400F8u, 0xECC20032u, 0xC8029518u, 0x60000000u,
    0x7C892378u, 0x7C8A2378u, 0x7C8B2378u, 0x38E10008u, 0x3901002Cu, 0x39810014u, 0x7FC903A6u, 0x60000000u,
    0x83440138u, 0x2C1A0000u, 0x41820038u, 0x83670000u, 0x83880000u, 0x835B0000u, 0x3B7B0004u, 0x839C0000u,
    0x90010038u, 0x7F5CD214u, 0x6F5A8000u, 0x9341003Cu, 0xC8410038u, 0x93670000u, 0xED620028u, 0x48000020u,
    0x83480000u, 0x90010040u, 0x835A0000u, 0x6F5A8000u, 0x93410044u, 0xC8410040u, 0xED620028u, 0x8384000Cu,
    0x83640010u, 0x83440014u, 0x579C103Au, 0x83290000u, 0x577B103Au, 0xC1240020u, 0x575A103Au, 0x7D19E42Eu,
    0xC0E40024u, 0x7C59DC2Eu, 0xED090232u, 0xC1440028u, 0x7D39D42Eu, 0xEC4700B2u, 0x7D79D52Eu, 0xECEA0272u,
    0xEC48102Au, 0x8364003Cu, 0x2C1B0000u, 0xEC47102Au, 0x4182001Cu, 0x83640038u, 0x8389002Cu, 0x577B103Au,
    0x7D3CDC2Eu, 0x7D7CDD2Eu, 0x48000008u, 0xFD205890u, 0x83640068u, 0x832A0044u, 0x577B103Au, 0xC0E4008Cu,
    0x7D19DC2Eu, 0xC1429504u, 0xECE801F2u, 0xED4A402Au, 0xECE9382Au, 0x7CF9DD2Eu, 0x8364006Cu, 0x834A0048u,
    0x577B103Au, 0xC0E40090u, 0x7D1ADC2Eu, 0xECE801F2u, 0xED4A402Au, 0xECE9382Au, 0x7CFADD2Eu, 0x83640070u,
    0x838A004Cu, 0x577B103Au, 0xC0E40094u, 0x7D1CDC2Eu, 0xECE801F2u, 0xED4A402Au, 0xECE9382Au, 0x7CFCDD2Eu,
    0x836400B0u, 0x832B0098u, 0x577B103Au, 0x7D19DC2Eu, 0xECE800F2u, 0xECEA382Au, 0x7CF9DD2Eu, 0xECE700F2u,
    0x836400B4u, 0x834B009Cu, 0x577B103Au, 0xED083828u, 0x7D3ADC2Eu, 0xECE900F2u, 0xECE8382Au, 0x7CFADD2Eu,
    0xED0700F2u, 0xC0E900FCu, 0xED094028u, 0xECE101F2u, 0xED040232u, 0xED28382Au, 0xD12900FCu, 0x836900D4u,
    0x838900C8u, 0x577B103Au, 0x7D1CDC2Eu, 0xECE800F2u, 0xECE9382Au, 0x7CFCDD2Eu, 0xECE700F2u, 0x836900D4u,
    0x3B7B0001u, 0x936900D4u, 0xECE83828u, 0x838900E0u, 0xD0EC0000u, 0x7C1BE040u, 0x41800008u, 0x93A900D4u,
    0xC0EC0000u, 0x38E70004u, 0x39080004u, 0x39290004u, 0xECE70172u, 0x394A000Cu, 0x396B0008u, 0xEC47102Au,
    0xD04C0000u, 0x398C0004u, 0x4200FDF8u, 0xC1810018u, 0xC161001Cu, 0xC1410014u, 0xEC4C582Au, 0x8181002Cu,
    0xECEA582Au, 0x81010034u, 0x396C0004u, 0x81410030u, 0xED2201B2u, 0x38E80004u, 0xED0701B2u, 0x392A0004u,
    0xC0440140u, 0xEDAA602Au, 0xED2A482Au, 0x9161002Cu, 0xED0C402Au, 0xECED01B2u, 0x90E10034u, 0xEC4900B2u,
    0xD1210020u, 0xECEB382Au, 0xFC40101Eu, 0xD1010024u, 0xD8410040u, 0x81610044u, 0x916C0000u, 0xC0440140u,
    0xD0E10028u, 0xEC4800B2u, 0x91210030u, 0xFC40101Eu, 0xD8410038u, 0x80E1003Cu, 0x90EA0000u, 0xC0440140u,
    0xEC4700B2u, 0xFC40101Eu, 0xD8410048u, 0x80E1004Cu, 0x90E80000u, 0x80E4013Cu, 0x2C070000u, 0x41820058u,
    0xC0440144u, 0xEC4900B2u, 0xFC40101Eu, 0xD8410048u, 0x80E1004Cu, 0x90E30000u, 0x38630004u, 0xC0440144u,
    0xEC4800B2u, 0xFC40101Eu, 0xD8410040u, 0x80E10044u, 0x90E50000u, 0x38A50004u, 0xC0440144u, 0xEC4700B2u,
    0xFC40101Eu, 0xD8410038u, 0x80E1003Cu, 0x90E60000u, 0x38C60004u, 0x80E4000Cu, 0x39070001u, 0x9104000Cu,
    0x80E40018u, 0x7C083840u, 0x41800008u, 0x93A4000Cu, 0x80E40010u, 0x39070001u, 0x91040010u, 0x80E40018u,
    0x7C083840u, 0x41800008u, 0x93A40010u, 0x80E40014u, 0x39240008u, 0x39070001u, 0x91040014u, 0x80E40018u,
    0x7C083840u, 0x41800008u, 0x93A9000Cu, 0x8104003Cu, 0x2C080000u, 0x4182001Cu, 0x80E40038u, 0x38E70001u,
    0x90E40038u, 0x7C074040u, 0x41800008u, 0x93A40038u, 0x80E40068u, 0x39070001u, 0x91040068u, 0x80E40074u,
    0x7C083840u, 0x41800008u, 0x93A40068u, 0x80E4006Cu, 0x39070001u, 0x9104006Cu, 0x80E40078u, 0x7C083840u,
    0x41800008u, 0x93A4006Cu, 0x80E40070u, 0x39240008u, 0x39070001u, 0x91040070u, 0x80E4007Cu, 0x7C083840u,
    0x41800008u, 0x93A90068u, 0x80E400B0u, 0x39070001u, 0x910400B0u, 0x80E400B8u, 0x7C083840u, 0x41800008u,
    0x93A400B0u, 0x80E400B4u, 0x39070001u, 0x910400B4u, 0x80E400BCu, 0x7C083840u, 0x41800008u, 0x93A400B4u,
    0x3BFF0001u, 0x281F0060u, 0x4180FBB8u, 0x39610070u, 0x48061E7Du, 0x80010074u, 0x7C0803A6u, 0x38210070u,
    0x4E800020u,
};

const u32 *cx_axfx_reverb_words(u32 *count)
{
    *count = REV_WORDS;
    return s_reverb;
}

int cx_axfx_reverb_match(const u8 *code, u32 room)
{
    u32 k;
    if (room < 4 * REV_WORDS) return 0;
    for (k = 0; k < REV_WORDS; k++)
    {
        u32 w = cx_load_be32(code + 4 * k), e = s_reverb[k];
        if ((e & 0xFC000003u) == 0x48000001u) { w &= 0xFC000003u; e &= 0xFC000003u; }
        else if ((e >> 26) >= 32 && ((e >> 16) & 31) == 2) { w >>= 16; e >>= 16; }
        if (w != e) return 0;
    }
    return 1;
}

static CX_INLINE float lf(const u8 *p)
{
#if CX_HOST_BIG_ENDIAN
    return *(const float *)p;
#else
    u32 v = cx_load_be32(p);
    float f;
    memcpy(&f, &v, 4);
    return f;
#endif
}

static CX_INLINE void sf(u8 *p, float f)
{
#if CX_HOST_BIG_ENDIAN
    *(float *)p = f;
#else
    u32 v;
    memcpy(&v, &f, 4);
    cx_store_be32(p, v);
#endif
}

static u32 ram_at(const CxGekko *c, u32 ea, u32 n)
{
    u32 phys = ea & 0x3FFFFFFFu;
    if ((ea & 3) || (ea >> 30) != ((c->msr & CX_MSR_DR) ? 2u : 0u) || !cx_bus_ram_range(phys, n)) return 0xFFFFFFFFu;
    return phys;
}

static int apart(u32 a, u32 n, u32 b, u32 m) { return a + n <= b || b + m <= a; }

static int has_code(const CxBus *b, u32 phys, u32 n)
{
    u32 k;
    if (b->codeMap)
        for (k = phys >> 5; k <= (phys + n - 1) >> 5; k++)
            if (b->codeMap[k]) return 1;
    return 0;
}

typedef struct Line
{
    u8 *p;
    u32 i, len;
} Line;

#define RUN_BEGIN(l) \
    for (n = 0, i = (l).i; n < REV_N;) \
    { \
        u8 *q = (l).p + 4 * i; \
        u32 m = (l).len - i < REV_N - n ? (l).len - i : REV_N - n, e = n + m; \
        i += m; \
        if (i == (l).len) i = 0; \
        for (; n + 4 <= e; n += 4, q += 16) \
        {
#define RUN_ONE \
        } \
        for (; n < e; n++, q += 4) \
        {
#define RUN_END \
        } \
    }

static void predelay(const Line *l, const float *in, float *out)
{
    u32 n, i;
    RUN_BEGIN(*l)
        float a = lf(q), b = lf(q + 4), c = lf(q + 8), d = lf(q + 12);
        sf(q, in[n]);
        sf(q + 4, in[n + 1]);
        sf(q + 8, in[n + 2]);
        sf(q + 12, in[n + 3]);
        out[n] = a;
        out[n + 1] = b;
        out[n + 2] = c;
        out[n + 3] = d;
    RUN_ONE
        float a = lf(q);
        sf(q, in[n]);
        out[n] = a;
    RUN_END
}

static void comb(const Line *l, const float *in, float *sum, float g)
{
    u32 n, i;
    RUN_BEGIN(*l)
        float a = lf(q), b = lf(q + 4), c = lf(q + 8), d = lf(q + 12);
        float a1 = a * g, b1 = b * g, c1 = c * g, d1 = d * g;
        a = sum[n] + a;
        b = sum[n + 1] + b;
        c = sum[n + 2] + c;
        d = sum[n + 3] + d;
        a1 = in[n] + a1;
        b1 = in[n + 1] + b1;
        c1 = in[n + 2] + c1;
        d1 = in[n + 3] + d1;
        sum[n] = a;
        sum[n + 1] = b;
        sum[n + 2] = c;
        sum[n + 3] = d;
        sf(q, a1);
        sf(q + 4, b1);
        sf(q + 8, c1);
        sf(q + 12, d1);
    RUN_ONE
        float a = lf(q), a1 = a * g;
        sum[n] = sum[n] + a;
        sf(q, in[n] + a1);
    RUN_END
}

static void allpass(const Line *l, float *x, float g)
{
    u32 n, i;
    RUN_BEGIN(*l)
        float a = lf(q), b = lf(q + 4), c = lf(q + 8), d = lf(q + 12);
        float a1 = a * g, b1 = b * g, c1 = c * g, d1 = d * g;
        a1 = x[n] + a1;
        b1 = x[n + 1] + b1;
        c1 = x[n + 2] + c1;
        d1 = x[n + 3] + d1;
        sf(q, a1);
        sf(q + 4, b1);
        sf(q + 8, c1);
        sf(q + 12, d1);
        a1 = a1 * g;
        b1 = b1 * g;
        c1 = c1 * g;
        d1 = d1 * g;
        x[n] = a - a1;
        x[n + 1] = b - b1;
        x[n + 2] = c - c1;
        x[n + 3] = d - d1;
    RUN_ONE
        float a = lf(q), a1 = a * g;
        a1 = x[n] + a1;
        sf(q, a1);
        a1 = a1 * g;
        x[n] = a - a1;
    RUN_END
}

static void early(u8 *p, u32 len, const u32 *idx, const float *in, float *out, float g0, float g1, float g2)
{
    u32 a = idx[0], b = idx[1], c = idx[2], n = 0;
    u32 da = c >= a ? c - a : c + len - a, db = c >= b ? c - b : c + len - b;
    int four = len >= 8 && (da == 0 || da > 3) && (db == 0 || db > 3);
    while (n < REV_N)
    {
        u32 top = a > b ? a : b, m, e;
        u8 *pa = p + 4 * a, *pb = p + 4 * b, *pc = p + 4 * c;
        if (c > top) top = c;
        m = len - top;
        if (m > REV_N - n) m = REV_N - n;
        a += m;
        b += m;
        c += m;
        if (a == len) a = 0;
        if (b == len) b = 0;
        if (c == len) c = 0;
        e = n + m;
        for (; four && n + 4 <= e; n += 4, pa += 16, pb += 16, pc += 16)
        {
            float x0 = lf(pa), x1 = lf(pa + 4), x2 = lf(pa + 8), x3 = lf(pa + 12);
            float y0 = lf(pb), y1 = lf(pb + 4), y2 = lf(pb + 8), y3 = lf(pb + 12);
            float z0 = lf(pc), z1 = lf(pc + 4), z2 = lf(pc + 8), z3 = lf(pc + 12);
            x0 = g0 * x0;
            x1 = g0 * x1;
            x2 = g0 * x2;
            x3 = g0 * x3;
            y0 = g1 * y0;
            y1 = g1 * y1;
            y2 = g1 * y2;
            y3 = g1 * y3;
            z0 = g2 * z0;
            z1 = g2 * z1;
            z2 = g2 * z2;
            z3 = g2 * z3;
            x0 = x0 + y0;
            x1 = x1 + y1;
            x2 = x2 + y2;
            x3 = x3 + y3;
            sf(pc, in[n]);
            sf(pc + 4, in[n + 1]);
            sf(pc + 8, in[n + 2]);
            sf(pc + 12, in[n + 3]);
            out[n] = z0 + x0;
            out[n + 1] = z1 + x1;
            out[n + 2] = z2 + x2;
            out[n + 3] = z3 + x3;
        }
        for (; n < e; n++, pa += 4, pb += 4, pc += 4)
        {
            float x = g0 * lf(pa), y = g1 * lf(pb), z = g2 * lf(pc);
            x = x + y;
            sf(pc, in[n]);
            out[n] = z + x;
        }
    }
}

static void to_float(const u8 *in, const u8 *add, float *out)
{
#if defined(_XBOX)
    __declspec(align(16)) s32 t[REV_N];
#endif
    u32 n;
#if defined(_XBOX)
    if (add)
        for (n = 0; n < REV_N; n++) t[n] = ((const s32 *)in)[n] + ((const s32 *)add)[n];
    else
        for (n = 0; n < REV_N; n++) t[n] = ((const s32 *)in)[n];
    for (n = 0; n < REV_N; n += 4) __stvx(__vcfsx(__lvx(t + n, 0), 0), out + n, 0);
#else
    for (n = 0; n < REV_N; n++) out[n] = (float)(s32)(cx_load_be32(in + 4 * n) + (add ? cx_load_be32(add + 4 * n) : 0u));
#endif
}

static void to_int(const float *x, float scale, u8 *out)
{
    u32 n;
#if defined(_XBOX)
    __declspec(align(16)) float f[REV_N];
    __declspec(align(16)) s32 t[REV_N];
    for (n = 0; n < REV_N; n += 4)
    {
        float a = x[n] * scale, b = x[n + 1] * scale, c = x[n + 2] * scale, d = x[n + 3] * scale;
        f[n] = a;
        f[n + 1] = b;
        f[n + 2] = c;
        f[n + 3] = d;
    }
    for (n = 0; n < REV_N; n += 4) __stvx(__vctsxs(__lvx(f + n, 0), 0), t + n, 0);
    for (n = 0; n < REV_N; n++) ((s32 *)out)[n] = t[n];
#else
    for (n = 0; n < REV_N; n++)
    {
        float f = x[n] * scale;
        s32 v = f != f || f <= -2147483648.0f ? (s32)0x80000000u : f >= 2147483648.0f ? 0x7FFFFFFF : (s32)f;
        cx_store_be32(out + 4 * n, (u32)v);
    }
#endif
}

enum { REV_LINES = 24 };

int cx_axfx_reverb_run(CxGekko *c, const u8 *code)
{
    static const u8 *s_ram;
    static u32 s_key[2 * REV_LINES], s_lo, s_hi;
#if defined(_XBOX)
    __declspec(align(16)) float in[3][REV_N], er[3][REV_N], x[3][REV_N], pd[REV_N];
#else
    float in[3][REV_N], er[3][REV_N], x[3][REV_N], pd[REV_N];
#endif
    CxBus *bus = c->bus;
    u8 *ram = bus->ram, *fx;
    const u8 *r2;
    u32 key[2 * REV_LINES], buf[9], fxp = ram_at(c, c->gpr[4], 0x148), list = ram_at(c, c->gpr[3], 12), nBuf = 3, k, ch, n, add, out2, pre, wraps = 0, kaddr;
    u32 taps[3], len0, ci[3], cl[3], ai[2], al[2], pi, li[3], ll[3];
    float g0, g1, g2, gc[3], ga, lp, lpIn, wet, cross, k0, k1, k2, kZero, s0, s1, s2;

    if (fxp == 0xFFFFFFFFu || list == 0xFFFFFFFFu || bus->cardsOn || !(c->msr & CX_MSR_FP)) return 0;
    fx = ram + fxp;
    if (cx_load_be32(fx + 0x10C)) return 0;
#define FX(o) cx_load_be32(fx + (o))
    add = FX(0x138);
    out2 = FX(0x13C);
    pre = FX(0x3C);
    len0 = FX(0x18);

    kaddr = ram_at(c, c->gpr[2] + (u32)(s32)(s16)cx_load_be32(code + 4 * 32), 4);
    if (kaddr == 0xFFFFFFFFu) return 0;
    k0 = lf(ram + kaddr);
    kaddr = ram_at(c, c->gpr[2] + (u32)(s32)(s16)cx_load_be32(code + 4 * 36), 4);
    if (kaddr == 0xFFFFFFFFu) return 0;
    k1 = lf(ram + kaddr);
    kaddr = ram_at(c, c->gpr[2] + (u32)(s32)(s16)cx_load_be32(code + 4 * 40), 4);
    if (kaddr == 0xFFFFFFFFu) return 0;
    k2 = lf(ram + kaddr);
    kaddr = ram_at(c, c->gpr[2] + (u32)(s32)(s16)cx_load_be32(code + 4 * 113), 4);
    if (kaddr == 0xFFFFFFFFu) return 0;
    kZero = lf(ram + kaddr);
    kaddr = ram_at(c, c->gpr[2] + (u32)(s32)(s16)cx_load_be32(code + 4 * 46), 8);
    if (kaddr == 0xFFFFFFFFu) return 0;
    r2 = ram + kaddr;
    if (cx_load_be32(r2) != 0x43300000u || cx_load_be32(r2 + 4) != 0x80000000u) return 0;

    for (ch = 0; ch < 3; ch++)
    {
        u32 *q = key + 16 * ch;
        q[0] = FX(4 * ch), q[1] = len0;
        q[2] = pre ? FX(0x2C + 4 * ch) : 0, q[3] = pre;
        for (k = 0; k < 3; k++) q[4 + 2 * k] = FX(0x44 + 12 * ch + 4 * k), q[5 + 2 * k] = FX(0x74 + 4 * k);
        for (k = 0; k < 2; k++) q[10 + 2 * k] = FX(0x98 + 8 * ch + 4 * k), q[11 + 2 * k] = FX(0xB8 + 4 * k);
        q[14] = FX(0xC8 + 4 * ch), q[15] = FX(0xE0 + 4 * ch);
    }
    if (s_ram != ram || memcmp(key, s_key, sizeof(key)))
    {
        u32 ph[REV_LINES], a, lo = 0xFFFFFFFFu, hi = 0;
        s_ram = NULL;
        for (k = 0; k < REV_LINES; k++)
        {
            u32 l = key[2 * k + 1];
            ph[k] = 0;
            if (!pre && (k & 7) == 1) continue;
            if (!l || l > 0x100000) return 0;
            ph[k] = ram_at(c, key[2 * k], 4 * l);
            if (ph[k] == 0xFFFFFFFFu || has_code(bus, ph[k], 4 * l) || !apart(ph[k], 4 * l, fxp, 0x148)) return 0;
            for (a = 0; a < k; a++)
                if ((pre || (a & 7) != 1) && !apart(ph[k], 4 * l, ph[a], 4 * key[2 * a + 1])) return 0;
            if (ph[k] < lo) lo = ph[k];
            if (ph[k] + 4 * l > hi) hi = ph[k] + 4 * l;
        }
        memcpy(s_key, key, sizeof(key));
        s_lo = lo;
        s_hi = hi;
        s_ram = ram;
    }
    for (k = 0; k < 3; k++) buf[k] = cx_load_be32(ram + list + 4 * k);
    if (add)
    {
        u32 a = ram_at(c, add, 12);
        if (a == 0xFFFFFFFFu) return 0;
        for (k = 0; k < 3; k++) buf[3 + k] = cx_load_be32(ram + a + 4 * k);
        nBuf = 6;
    }
    if (out2)
    {
        u32 a = ram_at(c, out2, 12);
        if (a == 0xFFFFFFFFu) return 0;
        for (k = 0; k < 3; k++) buf[nBuf + k] = cx_load_be32(ram + a + 4 * k);
        nBuf += 3;
    }
    for (k = 0; k < nBuf; k++)
    {
        u32 a;
        buf[k] = ram_at(c, buf[k], 4 * REV_N);
        if (buf[k] == 0xFFFFFFFFu || has_code(bus, buf[k], 4 * REV_N) || !apart(buf[k], 4 * REV_N, fxp, 0x148)) return 0;
        if (!apart(buf[k], 4 * REV_N, s_lo, s_hi - s_lo))
            for (a = 0; a < REV_LINES; a++)
                if ((pre || (a & 7) != 1) && !apart(buf[k], 4 * REV_N, key[2 * a] & 0x3FFFFFFFu, 4 * key[2 * a + 1])) return 0;
        for (a = 0; a < k; a++)
            if (!apart(buf[k], 4 * REV_N, buf[a], 4 * REV_N) && !(buf[k] == buf[a] && k % 3 == a % 3)) return 0;
    }
    for (k = 0; k < 3; k++)
    {
        taps[k] = FX(0x0C + 4 * k);
        ci[k] = FX(0x68 + 4 * k), cl[k] = FX(0x74 + 4 * k);
        li[k] = FX(0xD4 + 4 * k), ll[k] = FX(0xE0 + 4 * k);
        if (taps[k] >= len0 || ci[k] >= cl[k] || li[k] >= ll[k]) return 0;
    }
    for (k = 0; k < 2; k++)
    {
        ai[k] = FX(0xB0 + 4 * k), al[k] = FX(0xB8 + 4 * k);
        if (ai[k] >= al[k]) return 0;
    }
    pi = FX(0x38);
    if (pre && pi >= pre) return 0;

    g0 = lf(fx + 0x20), g1 = lf(fx + 0x24), g2 = lf(fx + 0x28);
    for (k = 0; k < 3; k++) gc[k] = lf(fx + 0x8C + 4 * k);
    ga = lf(fx + 0xF8);
    lp = lf(fx + 0x108);
    lpIn = k0 - lp;
    wet = k1 * lf(fx + 0x134);
    cross = k2 * lf(fx + 0x12C);

    for (ch = 0; ch < 3; ch++)
    {
        const u32 *q = key + 16 * ch;
        const float *src = in[ch];
        Line l;
        to_float(ram + buf[ch], add ? ram + buf[3 + ch] : NULL, in[ch]);
        early(ram + (q[0] & 0x3FFFFFFFu), len0, taps, in[ch], er[ch], g0, g1, g2);
        if (pre)
        {
            l.p = ram + (q[2] & 0x3FFFFFFFu), l.i = pi, l.len = pre;
            predelay(&l, in[ch], pd);
            src = pd;
        }
        for (n = 0; n < REV_N; n++) x[ch][n] = kZero;
        for (k = 0; k < 3; k++)
        {
            l.p = ram + (q[4 + 2 * k] & 0x3FFFFFFFu), l.i = ci[k], l.len = cl[k];
            comb(&l, src, x[ch], gc[k]);
        }
        for (k = 0; k < 2; k++)
        {
            l.p = ram + (q[10 + 2 * k] & 0x3FFFFFFFu), l.i = ai[k], l.len = al[k];
            allpass(&l, x[ch], ga);
        }
    }
    s0 = lf(fx + 0xFC), s1 = lf(fx + 0x100), s2 = lf(fx + 0x104);
    for (n = 0; n < REV_N; n++)
    {
        float a = x[0][n], b = x[1][n], d = x[2][n];
        s0 = lp * s0;
        s1 = lp * s1;
        s2 = lp * s2;
        a = lpIn * a;
        b = lpIn * b;
        d = lpIn * d;
        s0 = a + s0;
        s1 = b + s1;
        s2 = d + s2;
        x[0][n] = s0;
        x[1][n] = s1;
        x[2][n] = s2;
    }
    sf(fx + 0xFC, s0);
    sf(fx + 0x100, s1);
    sf(fx + 0x104, s2);
    for (ch = 0; ch < 3; ch++)
    {
        Line l;
        l.p = ram + (key[16 * ch + 14] & 0x3FFFFFFFu), l.i = li[ch], l.len = ll[ch];
        allpass(&l, x[ch], ga);
    }
    for (n = 0; n < REV_N; n++)
    {
        float a = x[0][n] * wet, b = x[1][n] * wet, d = x[2][n] * wet, bd, ad, ab;
        a = a + er[0][n];
        b = b + er[1][n];
        d = d + er[2][n];
        bd = b + d;
        ad = a + d;
        ab = a + b;
        bd = bd * cross;
        ad = ad * cross;
        ab = ab * cross;
        x[0][n] = a + bd;
        x[1][n] = b + ad;
        x[2][n] = d + ab;
    }
    for (ch = 0; ch < 3; ch++) to_int(x[ch], lf(fx + 0x140), ram + buf[ch]);
    if (out2)
        for (ch = 0; ch < 3; ch++) to_int(x[ch], lf(fx + 0x144), ram + buf[nBuf - 3 + ch]);

#define STEP(o, i, len) \
    do \
    { \
        wraps += ((i) + REV_N) / (len); \
        cx_store_be32(fx + (o), ((i) + REV_N) % (len)); \
    } while (0)
    for (k = 0; k < 3; k++)
    {
        STEP(0x0C + 4 * k, taps[k], len0);
        STEP(0x68 + 4 * k, ci[k], cl[k]);
        STEP(0xD4 + 4 * k, li[k], ll[k]);
    }
    for (k = 0; k < 2; k++) STEP(0xB0 + 4 * k, ai[k], al[k]);
    if (pre) STEP(0x38, pi, pre);
    c->cycles += REV_CYC + REV_CYC_SAMPLE * REV_N + wraps + (add ? 6 + 18 * REV_N : 0) + (pre ? 20 * REV_N : 0) + (out2 ? 3 + 21 * REV_N : 0);
    c->pc = c->npc = c->lr;
    return 1;
}
