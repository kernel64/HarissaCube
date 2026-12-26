// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_hle_thp.h"

#include <string.h>

#if defined(_XBOX)
#include <ppcintrinsics.h>
#endif
#include "../common/cx_endian.h"
#include "../common/cx_atomic.h"
#include "../common/cx_log.h"
#include "../hw/cx_hw.h"
#include "../gx/cx_gx.h"

int g_cxThpCheck;
CxThpStats g_cxThpStats;
u32 g_cxThpCheckRet;
u32 g_cxThpPc, g_cxThpOldPc;
CxSystem *g_cxThpSys;
int g_cxThpOn = 1;
int g_cxThpStaged = 1;
int g_cxThpSplitNoSync = 1;

void cx_thp_find(CxSystem *s)
{
    u32 a;
    g_cxThpPc = g_cxThpOldPc = 0;
    g_cxThpSys = s;
    if (!g_cxThpOn) return;
    for (a = 0x3000; a + 640 <= CX_RAM_SIZE && !(g_cxThpPc && g_cxThpOldPc); a += 4)
    {
        if (!g_cxThpPc && cx_thp_match(s->bus.ram + a, 640)) g_cxThpPc = 0x80000000u | a;
        if (!g_cxThpOldPc && cx_thp_old_match(s->bus.ram + a, 64)) g_cxThpOldPc = 0x80000000u | a;
    }
}

static const u32 s_oldDecompress[15] = {
    0x7C0802A6u, 0x90010004u, 0x9421FFE0u, 0x93E1001Cu, 0x7C7F1B78u, 0x908308F0u, 0x90A308F4u, 0x90C308F8u,
    0x38600007u, 0x64630007u, 0x7C75E3A6u, 0x38603D04u, 0x64633D04u, 0x7C76E3A6u, 0x387F0000u,
};

int cx_thp_old_match(const u8 *code, u32 n)
{
    u32 k;
    if (n < sizeof(s_oldDecompress)) return 0;
    for (k = 0; k < 15; k++)
        if (cx_load_be32(code + 4 * k) != s_oldDecompress[k]) return 0;
    return 1;
}

int cx_thp_match(const u8 *code, u32 n)
{
    static const u32 need[] = { 0x280000FFu, 0x280000D7u, 0x280000C4u, 0x280000C0u, 0x280000DDu, 0x280000DBu, 0x280000DAu };
    u32 found = 0, k, i, words = n / 4 < 160 ? n / 4 : 160, pro = 0;
    if (words < 64 || (cx_load_be32(code) != 0x7C0802A6u && (cx_load_be32(code) >> 16) != 0x9421u)) return 0;
    for (i = 0; i < 3; i++)
    {
        u32 w = cx_load_be32(code + 4 * i);
        if (w == 0x7C0802A6u) pro |= 1;
        else if ((w >> 16) == 0x9001u) pro |= 2;
        else if ((w >> 16) == 0x9421u) pro |= 4;
    }
    if (pro != 7) return 0;
    if ((cx_load_be32(code + 12) >> 16) == 0x3961u && (cx_load_be32(code + 16) & 0xFC000003u) == 0x48000001u &&
        cx_load_be32(code + 20) == 0x2C030000u && cx_load_be32(code + 24) == 0x7C7A1B78u)
    {
    }
    else if ((cx_load_be32(code + 12) >> 16) != 0xBF61u || cx_load_be32(code + 16) != 0x7C7B1B79u) return 0;
    for (i = 0; i < words; i++)
    {
        u32 w = cx_load_be32(code + 4 * i);
        if (w == 0x4E800020u && i < 100) return 0;
        for (k = 0; k < sizeof(need) / sizeof(need[0]); k++)
            if (w == need[k]) found |= 1u << k;
    }
    return found == (1u << (sizeof(need) / sizeof(need[0]))) - 1;
}

struct Huff
{
    u16 fast[512];
    s32 maxCode[18];
    s32 valPtr[17];
    u8 syms[256];
};

struct Bits
{
    const u8 *p, *end;
    u32 acc;
    s32 n;
};

static void bits_fill(Bits *b)
{
    while (b->n <= 24)
    {
        u32 v = b->p < b->end ? *b->p++ : 0;
        b->acc |= v << (24 - b->n);
        b->n += 8;
    }
}

static u32 bits_get(Bits *b, s32 k)
{
    u32 v;
    if (!k) return 0;
    bits_fill(b);
    v = b->acc >> (32 - k);
    b->acc <<= k;
    b->n -= k;
    return v;
}

static int huff_build(Huff *h, const u8 *counts, const u8 *syms, u32 nsyms)
{
    u32 l, i, k = 0, code = 0;
    memset(h->fast, 0, sizeof(h->fast));
    if (nsyms > 256) return -1;
    memcpy(h->syms, syms, nsyms);
    for (l = 1; l <= 16; l++)
    {
        h->valPtr[l] = (s32)k - (s32)code;
        for (i = 0; i < counts[l - 1]; i++, k++, code++)
        {
            if (l <= 9)
            {
                u32 lo = code << (9 - l), m, cnt = 1u << (9 - l);
                for (m = 0; m < cnt; m++) h->fast[lo + m] = (u16)((l << 8) | syms[k]);
            }
        }
        h->maxCode[l] = counts[l - 1] ? (s32)code - 1 : -1;
        if (code > (1u << l)) return -1;
        code <<= 1;
    }
    h->maxCode[17] = 0x7FFFFFFF;
    return 0;
}

static u32 huff_slow(u32 acc, const Huff *h)
{
    u32 l;
    for (l = 10; l <= 16; l++)
    {
        s32 code = (s32)(acc >> (32 - l));
        if (code <= h->maxCode[l]) return (l << 8) | h->syms[(h->valPtr[l] + code) & 255];
    }
    return 16u << 8;
}

static int huff_decode(Bits *b, const Huff *h)
{
    u32 f, l;
    s32 code;
    bits_fill(b);
    f = h->fast[b->acc >> 23];
    if (f)
    {
        l = f >> 8;
        b->acc <<= l;
        b->n -= (s32)l;
        return (int)(f & 0xFF);
    }
    code = (s32)(b->acc >> 23);
    for (l = 10; l <= 16; l++)
    {
        code = (s32)(b->acc >> (32 - l));
        if (code <= h->maxCode[l])
        {
            b->acc <<= l;
            b->n -= (s32)l;
            return h->syms[(h->valPtr[l] + code) & 255];
        }
    }
    b->acc <<= 16;
    b->n -= 16;
    return 0;
}

static s32 extend(u32 v, u32 s) { return s && v < (1u << (s - 1)) ? (s32)v - (1 << s) + 1 : (s32)v; }

static const u8 s_zigzag[64] = { 0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,  12, 19, 26, 33, 40, 48,
                                 41, 34, 27, 20, 13, 6,  7,  14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23,
                                 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63 };

#define FIX(x) ((s32)((x) * 8192 + 0.5))
static CX_INLINE u32 pix8(s32 v)
{
    s32 p = (v >> 18) + 128;
    return (u32)(p < 0 ? 0 : p > 255 ? 255 : p);
}
static void idct8x8(const s32 *in, u8 *outA, u8 *outB)
{
    s32 ws[64], i;
    for (i = 0; i < 8; i++)
    {
        const s32 *c = in + i;
        s32 *w = ws + i;
        s32 z1, z2, z3, z4, z5, t0, t1, t2, t3, t10, t11, t12, t13;
        if (!(c[8] | c[16] | c[24] | c[32] | c[40] | c[48] | c[56]))
        {
            s32 dc = c[0] << 2;
            w[0] = w[8] = w[16] = w[24] = w[32] = w[40] = w[48] = w[56] = dc;
            continue;
        }
        z2 = c[16];
        z3 = c[48];
        z1 = (z2 + z3) * FIX(0.541196100);
        t2 = z1 + z3 * -FIX(1.847759065);
        t3 = z1 + z2 * FIX(0.765366865);
        t0 = (c[0] + c[32]) << 13;
        t1 = (c[0] - c[32]) << 13;
        t10 = t0 + t3;
        t13 = t0 - t3;
        t11 = t1 + t2;
        t12 = t1 - t2;
        t0 = c[56];
        t1 = c[40];
        t2 = c[24];
        t3 = c[8];
        z1 = t0 + t3;
        z2 = t1 + t2;
        z3 = t0 + t2;
        z4 = t1 + t3;
        z5 = (z3 + z4) * FIX(1.175875602);
        t0 *= FIX(0.298631336);
        t1 *= FIX(2.053119869);
        t2 *= FIX(3.072711026);
        t3 *= FIX(1.501321110);
        z1 *= -FIX(0.899976223);
        z2 *= -FIX(2.562915447);
        z3 = z3 * -FIX(1.961570560) + z5;
        z4 = z4 * -FIX(0.390180644) + z5;
        t0 += z1 + z3;
        t1 += z2 + z4;
        t2 += z2 + z3;
        t3 += z1 + z4;
        w[0] = (t10 + t3 + (1 << 10)) >> 11;
        w[56] = (t10 - t3 + (1 << 10)) >> 11;
        w[8] = (t11 + t2 + (1 << 10)) >> 11;
        w[48] = (t11 - t2 + (1 << 10)) >> 11;
        w[16] = (t12 + t1 + (1 << 10)) >> 11;
        w[40] = (t12 - t1 + (1 << 10)) >> 11;
        w[24] = (t13 + t0 + (1 << 10)) >> 11;
        w[32] = (t13 - t0 + (1 << 10)) >> 11;
    }
    for (i = 0; i < 8; i++)
    {
        const s32 *w = ws + 8 * i;
        u8 *o = i < 4 ? outA + i * 8 : outB + (i - 4) * 8;
        s32 z1, z2, z3, z4, z5, t0, t1, t2, t3, t10, t11, t12, t13;
        if (!(w[1] | w[2] | w[3] | w[4] | w[5] | w[6] | w[7]))
        {
            s32 p = (w[0] >> 5) + 128;
            u32 f = (u32)(p < 0 ? 0 : p > 255 ? 255 : p) * 0x01010101u;
            cx_store_be32(o, f);
            cx_store_be32(o + 4, f);
            continue;
        }
        z2 = w[2];
        z3 = w[6];
        z1 = (z2 + z3) * FIX(0.541196100);
        t2 = z1 + z3 * -FIX(1.847759065);
        t3 = z1 + z2 * FIX(0.765366865);
        t0 = (w[0] + w[4]) << 13;
        t1 = (w[0] - w[4]) << 13;
        t10 = t0 + t3;
        t13 = t0 - t3;
        t11 = t1 + t2;
        t12 = t1 - t2;
        t0 = w[7];
        t1 = w[5];
        t2 = w[3];
        t3 = w[1];
        z1 = t0 + t3;
        z2 = t1 + t2;
        z3 = t0 + t2;
        z4 = t1 + t3;
        z5 = (z3 + z4) * FIX(1.175875602);
        t0 *= FIX(0.298631336);
        t1 *= FIX(2.053119869);
        t2 *= FIX(3.072711026);
        t3 *= FIX(1.501321110);
        z1 *= -FIX(0.899976223);
        z2 *= -FIX(2.562915447);
        z3 = z3 * -FIX(1.961570560) + z5;
        z4 = z4 * -FIX(0.390180644) + z5;
        t0 += z1 + z3;
        t1 += z2 + z4;
        t2 += z2 + z3;
        t3 += z1 + z4;
        cx_store_be32(o, (pix8(t10 + t3) << 24) | (pix8(t11 + t2) << 16) | (pix8(t12 + t1) << 8) | pix8(t13 + t0));
        cx_store_be32(o + 4, (pix8(t13 - t0) << 24) | (pix8(t12 - t1) << 16) | (pix8(t11 - t2) << 8) | pix8(t10 - t3));
    }
}

static void put_block(u8 *plane, u32 w, u32 bx, u32 by, const u8 *pix)
{
    u32 r, tilesRow = w / 8;
    for (r = 0; r < 8; r++)
    {
        u32 y = by * 8 + r;
        u8 *d = plane + ((y >> 2) * tilesRow + bx) * 32 + (y & 3) * 8;
        memcpy(d, pix + r * 8, 8);
    }
}

static u8 *guest_ptr(CxSystem *s, u32 addr, u32 len)
{
    u32 phys = addr & 0x3FFFFFFFu;
    if ((addr >> 30) != 2 && (addr >> 30) != 3) return NULL;
    if (phys + len < phys) return NULL;
    if (phys + len <= CX_RAM_SIZE) return s->bus.ram + phys;
    if (g_cxWii && phys >= CX_MEM2_BASE && phys + len <= (u32)CX_MEM2_BASE + CX_MEM2_SIZE) return s->bus.ram + phys;
    return NULL;
}

static const u8 *guest_end(CxSystem *s, u32 addr)
{
    u32 phys = addr & 0x3FFFFFFFu;
    return s->bus.ram + (g_cxWii && phys >= CX_MEM2_BASE ? (u32)CX_MEM2_BASE + CX_MEM2_SIZE : (u32)CX_RAM_SIZE);
}

static int decode_bytes(const u8 *p, const u8 *end, u8 *outY, u8 *outU, u8 *outV, u32 *wOut, u32 *hOut, int dryRun, const u8 **used);
static int decode_frame(CxSystem *s, u32 file, u8 *outY, u8 *outU, u8 *outV, u32 *wOut, u32 *hOut, int dryRun)
{
    const u8 *p = guest_ptr(s, file, 4);
    if (!p) return -1;
    return decode_bytes(p, guest_end(s, file), outY, outU, outV, wOut, hOut, dryRun, NULL);
}

static int decode_bytes(const u8 *p, const u8 *end, u8 *outY, u8 *outU, u8 *outV, u32 *wOut, u32 *hOut, int dryRun, const u8 **used)
{
    u16 q[4][64];
    Huff dc[2], ac[2];
    u32 haveQ = 0, haveH = 0, w = 0, h = 0, ncomp = 0, k, i, restart = 0, untilRestart;
    struct { u32 id, hs, vs, tq, td, ta; } comp[3];
    Bits b;
    const u8 *bp;
    u32 acc;
    s32 nb;
    s32 pred[3] = { 0, 0, 0 };
    u32 mx, my, mw, mh;
    if (p + 4 > end || p[0] != 0xFF || p[1] != 0xD8) return -1;
    p += 2;
    for (;;)
    {
        u32 m, len;
        const u8 *seg;
        if (p + 4 > end) return -1;
        while (p < end && *p == 0xFF && p[1] == 0xFF) p++;
        if (p[0] != 0xFF) return -1;
        m = p[1];
        p += 2;
        if (m == 0xD8) continue;
        len = ((u32)p[0] << 8) | p[1];
        if (len < 2 || p + len > end) return -1;
        seg = p + 2;
        len -= 2;
        if (m == 0xDB)
        {
            for (k = 0; k + 65 <= len;)
            {
                u32 t = seg[k] & 3;
                if (seg[k] >> 4) return -1;
                for (i = 0; i < 64; i++) q[t][s_zigzag[i]] = seg[k + 1 + i];
                haveQ |= 1u << t;
                k += 65;
            }
        }
        else if (m == 0xC4)
        {
            for (k = 0; k + 17 <= len;)
            {
                u32 tc = seg[k] >> 4, th = seg[k] & 15, n = 0;
                for (i = 0; i < 16; i++) n += seg[k + 1 + i];
                if (tc > 1 || th > 1 || k + 17 + n > len) return -1;
                if (huff_build(tc ? &ac[th] : &dc[th], seg + k + 1, seg + k + 17, n)) return -1;
                haveH |= 1u << (tc * 2 + th);
                k += 17 + n;
            }
        }
        else if (m == 0xC0)
        {
            if (len < 6 || seg[0] != 8) return -1;
            h = ((u32)seg[1] << 8) | seg[2];
            w = ((u32)seg[3] << 8) | seg[4];
            ncomp = seg[5];
            if (ncomp != 3 || len < 6 + 9) return -1;
            for (i = 0; i < 3; i++)
            {
                comp[i].id = seg[6 + 3 * i];
                comp[i].hs = seg[7 + 3 * i] >> 4;
                comp[i].vs = seg[7 + 3 * i] & 15;
                comp[i].tq = seg[8 + 3 * i] & 3;
            }
            if (comp[0].hs != 2 || comp[0].vs != 2 || comp[1].hs != 1 || comp[1].vs != 1 || comp[2].hs != 1 || comp[2].vs != 1)
                return -1;
            if (!w || !h || (w & 15) || (h & 15) || w > 1024 || h > 1024) return -1;
        }
        else if (m == 0xDD)
        {
            if (len < 2) return -1;
            restart = ((u32)seg[0] << 8) | seg[1];
        }
        else if (m == 0xDA)
        {
            if (!ncomp || seg[0] != 3 || len < 1 + 6) return -1;
            for (i = 0; i < 3; i++)
            {
                u32 id = seg[1 + 2 * i], j;
                for (j = 0; j < 3 && comp[j].id != id; j++) {}
                if (j == 3) return -1;
                comp[j].td = seg[2 + 2 * i] >> 4 & 1;
                comp[j].ta = seg[2 + 2 * i] & 1;
            }
            p += len + 2;
            break;
        }
        else if (m == 0xD9)
            return -1;
        p += len + 2;
    }
    for (i = 0; i < 3; i++)
        if (!(haveQ >> comp[i].tq & 1) || !(haveH >> comp[i].td & 1) || !(haveH >> (2 + comp[i].ta) & 1)) return -1;
    *wOut = w;
    *hOut = h;
    if (dryRun) return 0;
#define THP_FILL() while (nb <= 24) { u32 v_ = bp < end ? *bp++ : 0; acc |= v_ << (24 - nb); nb += 8; }
#define THP_HUFF(tab, out) { u32 f_; THP_FILL(); f_ = (tab)->fast[acc >> 23]; if (!f_) f_ = huff_slow(acc, tab); \
                             acc <<= (f_ >> 8); nb -= (s32)(f_ >> 8); out = f_ & 0xFF; }
#define THP_GET(k, out) { u32 k_ = (k); if (!k_) out = 0; else { THP_FILL(); out = acc >> (32 - k_); acc <<= k_; nb -= (s32)k_; } }
    bp = p;
    acc = 0;
    nb = 0;
    (void)b;
    mw = w / 16;
    mh = h / 16;
    untilRestart = restart;
    for (my = 0; my < mh; my++)
        for (mx = 0; mx < mw; mx++)
        {
            if (restart && !untilRestart--)
            {
                acc <<= nb & 7;
                nb &= ~7;
                pred[0] = pred[1] = pred[2] = 0;
                untilRestart = restart - 1;
            }
            for (i = 0; i < 6; i++)
            {
                u32 ci = i < 4 ? 0 : i - 3, t, bits;
                s32 blk[64], kk;
                u32 anyAc = 0;
                const u16 *qt = q[comp[ci].tq];
                const Huff *hac = &ac[comp[ci].ta];
                u8 *dA, *dB;
                if (ci == 0)
                {
                    u32 tilesRow = w / 8;
                    dA = outY + ((my * 4 + (i >> 1) * 2) * tilesRow + mx * 2 + (i & 1)) * 32;
                    dB = dA + tilesRow * 32;
                }
                else
                {
                    u32 tilesRow = w / 16;
                    dA = (ci == 1 ? outU : outV) + (my * 2 * tilesRow + mx) * 32;
                    dB = dA + tilesRow * 32;
                }
                THP_HUFF(&dc[comp[ci].td], t);
                if (t > 11) return -2;
                THP_GET(t, bits);
                pred[ci] += extend(bits, t);
                for (kk = 1; kk < 64;)
                {
                    u32 rs, r, sz, zz;
                    THP_HUFF(hac, rs);
                    r = rs >> 4;
                    sz = rs & 15;
                    if (!sz)
                    {
                        if (r != 15) break;
                        kk += 16;
                        continue;
                    }
                    kk += (s32)r;
                    if (kk > 63) return -2;
                    if (!anyAc)
                    {
                        memset(blk, 0, sizeof(blk));
                        anyAc = 1;
                    }
                    zz = s_zigzag[kk];
                    THP_GET(sz, bits);
                    blk[zz] = extend(bits, sz) * qt[zz];
                    kk++;
                }
                if (anyAc)
                {
                    blk[0] = pred[ci] * qt[0];
                    idct8x8(blk, dA, dB);
                }
                else
                {
                    s32 pv = ((pred[ci] * qt[0]) >> 3) + 128;
                    int f = pv < 0 ? 0 : pv > 255 ? 255 : pv;
                    memset(dA, f, 32);
                    memset(dB, f, 32);
                }
            }
        }
#undef THP_FILL
#undef THP_HUFF
#undef THP_GET
    if (used) *used = bp;
    return 0;
}

int cx_thp_decode(CxSystem *s, u32 file, u32 tileY, u32 tileU, u32 tileV)
{
    u32 w, h;
    u8 *y, *u, *v;
    if (decode_frame(s, file, NULL, NULL, NULL, &w, &h, 1)) return -1;
    y = guest_ptr(s, tileY, w * h);
    u = guest_ptr(s, tileU, w * h / 4);
    v = guest_ptr(s, tileV, w * h / 4);
    if (!y || !u || !v) return -1;
    if (decode_frame(s, file, y, u, v, &w, &h, 0)) return -1;
    cx_bus_mark(&s->bus, tileY & 0x3FFFFFFFu, w * h);
    cx_bus_mark(&s->bus, tileU & 0x3FFFFFFFu, w * h / 4);
    cx_bus_mark(&s->bus, tileV & 0x3FFFFFFFu, w * h / 4);
    return 0;
}

static u8 *s_chk;
static u32 s_chkW, s_chkH, s_chkY, s_chkU, s_chkV;
static int s_chkOld;

enum { STAGES = 8, THP_IN_MAX = 384 * 1024 };
enum { ST_FREE = 0, ST_DECODED = 1, ST_QUEUED = 2 };
struct Stage
{
    u8 *buf;
    u32 cap;
    u8 *dst[3];
    u32 len[3];
    volatile u32 busy;
    u8 *in;
    u32 inLen, w, h;
    volatile u32 state;
    const u8 *src, *srcEnd;
    u32 pending, seq;
};
volatile u32 g_cxThpPending;
static u32 s_seq;
static Stage s_stage[STAGES];
static volatile u32 s_worker;
static void (*s_workerKick)(void *);
static void (*s_workerYield)(void *);
static void *s_workerUser;
enum { THP_WORKERS = 2 };
static volatile u32 s_queued, s_done[THP_WORKERS], s_nWorkers = 1;
static u32 s_queueSlot[STAGES];

void cx_thp_worker_begin(void (*kick)(void *user), void (*yield)(void *user), void *user, u32 workers)
{
    s_nWorkers = workers < 1 ? 1 : workers > THP_WORKERS ? (u32)THP_WORKERS : workers;
    s_done[0] = s_done[1] = 0;
    s_workerKick = kick;
    s_workerYield = yield;
    {
        u32 k;
        for (k = 0; k < STAGES; k++)
        {
            s_stage[k].busy = 0;
            s_stage[k].pending = 0;
            s_stage[k].state = ST_FREE;
        }
        g_cxThpPending = 0;
    }
    s_workerUser = user;
    s_queued = 0;
    cx_lwsync();
    s_worker = 1;
}

void cx_thp_worker_end(void)
{
    s_worker = 0;
    cx_lwsync();
}

int cx_thp_worker_run(u32 worker)
{
    Stage *st;
    u32 w, h, job;
    const u8 *used = NULL;
    if (worker >= s_nWorkers) return 0;
    job = s_done[worker] * s_nWorkers + worker;
    if ((s32)(s_queued - job) <= 0) return 0;
    cx_lwsync();
    st = &s_stage[s_queueSlot[job % STAGES]];
    if (decode_bytes(st->in, st->in + st->inLen, st->buf, st->buf + st->w * st->h, st->buf + st->w * st->h + st->w * st->h / 4, &w, &h, 0, &used) ||
        (used >= st->in + st->inLen && st->srcEnd - st->src > (ptrdiff_t)st->inLen))
        decode_bytes(st->src, st->srcEnd, st->buf, st->buf + st->w * st->h, st->buf + st->w * st->h + st->w * st->h / 4, &w, &h, 0, NULL);
    cx_lwsync();
    st->state = ST_DECODED;
    s_done[worker] = s_done[worker] + 1;
    return 1;
}

static void stage_copy(Stage *st);

static void flush_pending(int wait)
{
    while (g_cxThpPending)
    {
        Stage *st = NULL;
        u32 k;
        for (k = 0; k < STAGES; k++)
            if (s_stage[k].pending && (!st || (s32)(s_stage[k].seq - st->seq) < 0)) st = &s_stage[k];
        if (!st) break;
        if (!wait && st->state == ST_QUEUED)
        {
            g_cxThpStats.late++;
            break;
        }
        st->pending = 0;
        g_cxThpPending = g_cxThpPending - 1;
        stage_copy(st);
    }
}

void cx_thp_flush(void) { flush_pending(1); }

void cx_thp_need(const u8 *tex, u32 bytes)
{
    u32 k, j;
    for (k = 0; k < STAGES; k++)
        if (s_stage[k].pending)
            for (j = 0; j < 3; j++)
                if (tex < s_stage[k].dst[j] + s_stage[k].len[j] && s_stage[k].dst[j] < tex + bytes)
                {
                    flush_pending(g_cxThpPending > 2);
                    return;
                }
}

void cx_thp_commit(u32 slot)
{
    Stage *st = &s_stage[slot % STAGES];
    if (st->state == ST_QUEUED)
    {
        st->seq = ++s_seq;
        st->pending = 1;
        g_cxThpPending = g_cxThpPending + 1;
        return;
    }
    stage_copy(st);
}

static void stage_copy(Stage *st)
{
    u32 k, off = 0;
    if (st->state == ST_QUEUED) g_cxThpStats.blocked++;
    while (st->state == ST_QUEUED)
    {
        if (s_workerYield) s_workerYield(s_workerUser);
        cx_lwsync();
    }
    for (k = 0; k < 3; k++)
    {
        memcpy(st->dst[k], st->buf + off, st->len[k]);
        off += st->len[k];
    }
    g_cxTexWriteGen++;
    cx_lwsync();
    st->state = ST_FREE;
    st->busy = 0;
}

static int thp_staged(CxSystem *s, u32 file, u32 ty, u32 tu, u32 tv)
{
    u32 w, h, n, k;
    Stage *st = NULL;
    u8 *y, *u, *v;
    if (decode_frame(s, file, NULL, NULL, NULL, &w, &h, 1)) return -1;
    y = guest_ptr(s, ty, w * h);
    u = guest_ptr(s, tu, w * h / 4);
    v = guest_ptr(s, tv, w * h / 4);
    if (!y || !u || !v) return -1;
    for (k = 0; k < STAGES && !st; k++)
        if (!s_stage[k].busy) st = &s_stage[k];
    if (!st)
    {
        g_cxThpStats.syncs++;
        cx_gpu_ring_sync(s);
        cx_thp_flush();
        st = &s_stage[0];
    }
    n = w * h * 3 / 2;
    if (st->cap < n)
    {
        delete[] st->buf;
        st->buf = new u8[n];
        st->cap = n;
    }
    if (s_worker)
    {
        const u8 *src = guest_ptr(s, file, 4), *srcEnd = guest_end(s, file);
        u32 len = (u32)(srcEnd - src) < (u32)THP_IN_MAX ? (u32)(srcEnd - src) : (u32)THP_IN_MAX;
        if (!st->in) st->in = new u8[THP_IN_MAX];
        memcpy(st->in, src, len);
        st->inLen = len;
        st->src = src;
        st->srcEnd = srcEnd;
        st->w = w;
        st->h = h;
        g_cxThpStats.decodedPixels += w * h;
    }
    else
    {
#if defined(_XBOX)
        u64 t0 = __mftb();
#endif
        if (decode_frame(s, file, st->buf, st->buf + w * h, st->buf + w * h + w * h / 4, &w, &h, 0)) return -1;
#if defined(_XBOX)
        g_cxThpStats.decodeTicks += __mftb() - t0;
#endif
        g_cxThpStats.decodedPixels += w * h;
    }
    st->dst[0] = y;
    st->dst[1] = u;
    st->dst[2] = v;
    st->len[0] = w * h;
    st->len[1] = st->len[2] = w * h / 4;
    st->busy = 1;
    if (s_worker)
    {
        st->state = ST_QUEUED;
        s_queueSlot[s_queued % STAGES] = (u32)(st - s_stage);
        cx_lwsync();
        s_queued = s_queued + 1;
        if (s_workerKick) s_workerKick(s_workerUser);
    }
    cx_lwsync();
    cx_gpu_ring_special(s, CX_RING_THP, (u32)(st - s_stage));
    return 0;
}

static int thp_run(CxSystem *s, u32 file, u32 ty, u32 tu, u32 tv, int old)
{
    CxGekko *c = &s->cpu;
    u32 w, h;
    int staged;
    if (g_cxThpCheck)
    {
        u32 n;
        if (g_cxThpCheckRet || decode_frame(s, file, NULL, NULL, NULL, &w, &h, 1)) return 0;
        n = w * h * 3 / 2;
        if (!s_chk) s_chk = new u8[1024 * 1024 * 3 / 2];
        if (decode_frame(s, file, s_chk, s_chk + w * h, s_chk + w * h + w * h / 4, &w, &h, 0)) return 0;
        (void)n;
        s_chkW = w;
        s_chkH = h;
        s_chkY = ty;
        s_chkU = tu;
        s_chkV = tv;
        g_cxThpCheckRet = c->lr;
        s_chkOld = old;
        return 0;
    }
    staged = s->gpu.ring && g_cxThpStaged && !s->bus.cardsOn;
    if (!staged && !(s->bus.cardsOn && g_cxThpSplitNoSync)) cx_gpu_ring_sync(s);
    if (staged ? thp_staged(s, file, ty, tu, tv) : cx_thp_decode(s, file, ty, tu, tv))
    {
        g_cxThpStats.fallbacks++;
        return 0;
    }
    if (!staged) g_cxTexWriteGen++;
    g_cxThpStats.decoded++;
    if (old)
    {
        u8 *wk = guest_ptr(s, c->gpr[3], 0x900);
        cx_store_be32(wk + 0x8F0, ty);
        cx_store_be32(wk + 0x8F4, tu);
        cx_store_be32(wk + 0x8F8, tv);
        cx_bus_mark(&s->bus, (c->gpr[3] & 0x3FFFFFFFu) + 0x8F0, 12);
        c->spr[CX_SPR_GQR0 + 5] = 0x00070007u;
        c->spr[CX_SPR_GQR0 + 6] = 0x3D043D04u;
    }
    else c->gpr[3] = 0;
    c->pc = c->npc = c->lr & ~3u;
    c->cycles += 400000;
    return 1;
}

int cx_thp_call(CxSystem *s)
{
    CxGekko *c = &s->cpu;
    u32 file = c->gpr[3], ty = c->gpr[4], tu = c->gpr[5], tv = c->gpr[6];
    g_cxThpStats.calls++;
    if (!file || !ty || !tu || !tv || !c->gpr[7] || !(c->spr[CX_SPR_HID2] & 0x10000000u) || !(c->msr & CX_MSR_DR))
    {
        g_cxThpStats.fallbacks++;
        return 0;
    }
    return thp_run(s, file, ty, tu, tv, 0);
}

int cx_thp_old_call(CxSystem *s)
{
    CxGekko *c = &s->cpu;
    u32 work = c->gpr[3], ty = c->gpr[4], tu = c->gpr[5], tv = c->gpr[6], file;
    const u8 *wk;
    g_cxThpStats.calls++;
    wk = work ? guest_ptr(s, work, 0x900) : NULL;
    file = wk ? cx_load_be32(wk + 0xC) : 0;
    if (!wk || !file || !ty || !tu || !tv || !(c->msr & CX_MSR_DR))
    {
        g_cxThpStats.fallbacks++;
        return 0;
    }
    {
        static int logged;
        int r = thp_run(s, file, ty, tu, tv, 1);
        if (logged < 3)
        {
            logged++;
            CX_INFO("[thp] older library: work %08X frame %08X planes %08X %08X %08X lr %08X: %s", work, file, ty, tu, tv, c->lr,
                    r ? "decoded" : "left to the game");
        }
        return r;
    }
}

void cx_thp_check_return(CxSystem *s)
{
    u32 w = s_chkW, h = s_chkH, i, n = w * h;
    const u8 *g[3];
    const u8 *m[3];
    u32 len[3];
    g_cxThpCheckRet = 0;
    if (!s_chkOld && s->cpu.gpr[3] != 0) return;
    g[0] = guest_ptr(s, s_chkY, n);
    g[1] = guest_ptr(s, s_chkU, n / 4);
    g[2] = guest_ptr(s, s_chkV, n / 4);
    m[0] = s_chk;
    m[1] = s_chk + n;
    m[2] = s_chk + n + n / 4;
    len[0] = n;
    len[1] = len[2] = n / 4;
    if (!g[0] || !g[1] || !g[2]) return;
    g_cxThpStats.checked++;
    for (i = 0; i < 3; i++)
    {
        u32 k;
        for (k = 0; k < len[i]; k++)
        {
            s32 d = (s32)g[i][k] - (s32)m[i][k];
            if (d < 0) d = -d;
            g_cxThpStats.pixels++;
            if (!d) g_cxThpStats.exact++;
            else if (d == 1) g_cxThpStats.off1++;
            if ((u64)d > g_cxThpStats.worst) g_cxThpStats.worst = (u64)d;
        }
    }
}
