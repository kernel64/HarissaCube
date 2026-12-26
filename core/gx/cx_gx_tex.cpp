// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_gx.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "../common/cx_endian.h"
#include "../hw/cx_hw.h"

enum
{
    FMT_I4 = 0, FMT_I8 = 1, FMT_IA4 = 2, FMT_IA8 = 3, FMT_RGB565 = 4, FMT_RGB5A3 = 5, FMT_RGBA8 = 6,
    FMT_C4 = 8, FMT_C8 = 9, FMT_C14X2 = 10, FMT_CMPR = 14
};

static u32 level_bytes(u32 w, u32 h, u32 fmt);
static void preload_tex(CxSystem *s, u32 line, u32 line2, CxGxTex *t);

void cx_gx_tex_setup(CxSystem *s, u32 map, CxGxTex *t)
{
    const u32 *bp = s->gpu.bpRegs;
    u32 o = map < 4 ? map : 0x20 + (map - 4);
    u32 mode0 = bp[0x80 + o], image0 = bp[0x88 + o], image3 = bp[0x94 + o], tlut = bp[0x98 + o];
    t->width = (image0 & 0x3FF) + 1;
    t->height = ((image0 >> 10) & 0x3FF) + 1;
    t->format = (image0 >> 20) & 15;
    t->addr = (image3 << 5) & g_cxRamMask;
    t->data = s->bus.ram + t->addr;
    t->data2 = NULL;
    t->tlut = s->gx->tmem + (((tlut & 0x3FF) << 9) & (CX_TMEM_SIZE - 1));
    t->tlutFormat = (tlut >> 10) & 3;
    t->wrapS = mode0 & 3;
    t->wrapT = (mode0 >> 2) & 3;
    t->linear = (mode0 >> 4) & 1;
    t->minFilter = (mode0 >> 5) & 7;
    t->lodBias = (float)(s8)((mode0 >> 9) & 0xFF) / 32.0f;
    t->minLod = (float)(bp[0x84 + o] & 0xFF) / 16.0f;
    t->maxLod = (float)((bp[0x84 + o] >> 8) & 0xFF) / 16.0f;
    t->tmem = 0;
    t->inval = g_cxTexQuickFmt && cx_gx_tex_quick_whole(t) ? g_cxTexInvalGen : 0;
    if ((bp[0x8C + o] >> 21) & 1) preload_tex(s, bp[0x8C + o] & 0x7FFF, bp[0x90 + o] & 0x7FFF, t);
}

enum { PRE_SLOTS = 64, PRE_COPIES = 8 };
struct Preload
{
    u32 line;
    u32 stamp;
    int copy;
    int ram;
};
static Preload s_pre[PRE_SLOTS];
static u32 s_preStamp;
static u32 s_preGen = 1;
static u32 s_preCopies[PRE_COPIES], s_preCopyNext;

void cx_gx_preload_reset(void)
{
    u32 k;
    for (k = 0; k < PRE_SLOTS; k++) s_pre[k].line = 0, s_pre[k].copy = 0;
    s_preGen++;
    for (k = 0; k < PRE_COPIES; k++) s_preCopies[k] = 0xFFFFFFFFu;
}

void cx_gx_preload_copy(u32 addr)
{
    u32 k;
    for (k = 0; k < PRE_COPIES; k++)
        if (s_preCopies[k] == addr) return;
    s_preCopies[s_preCopyNext++ % PRE_COPIES] = addr;
}

static Preload *preload_find(u32 line)
{
    u32 k;
    for (k = 0; k < PRE_SLOTS; k++)
        if (s_pre[k].line == line + 1) return &s_pre[k];
    return NULL;
}

static Preload *preload_slot(CxGxBackend *be, u32 line)
{
    Preload *p = preload_find(line);
    u32 k;
    if (!p)
    {
        p = &s_pre[0];
        for (k = 0; k < PRE_SLOTS; k++)
        {
            if (!s_pre[k].line) { p = &s_pre[k]; break; }
            if (s_pre[k].stamp < p->stamp) p = &s_pre[k];
        }
        if (p->line && p->copy && be && be->preload) be->preload(be->user, 0xFFFFFFFFu, p->line - 1);
        p->line = line + 1;
        p->copy = 0;
    }
    p->stamp = ++s_preStamp;
    p->ram = 0;
    return p;
}

void cx_gx_preload(CxSystem *s)
{
    const u32 *bp = s->gpu.bpRegs;
    u32 info = bp[0x63], count = info & 0x7FFF, type = (info >> 15) & 3;
    u32 src = (bp[0x60] << 5) & g_cxRamMask, line = bp[0x61] & 0x7FFF, line2 = bp[0x62] & 0x7FFF, k;
    Preload *p;
    CxGxBackend *be = s->softGpu ? NULL : s->gxBackend;
    int copy = 0, changed = 0;
    if (!count || !(info & 0xFFFFFF)) return;
    if (be && be->preload)
        for (k = 0; k < PRE_COPIES; k++)
            if (s_preCopies[k] == src) copy = 1;
    p = preload_slot(be, line);
    if (copy)
    {
        if (!p->copy) s->gpu.bpGen++;
        p->copy = 1;
        be->preload(be->user, src, line);
        return;
    }
    if (p->copy)
    {
        if (be && be->preload) be->preload(be->user, 0xFFFFFFFFu, line);
        p->copy = 0;
        changed = 1;
    }
    if (src >= g_cxRamAlloc) return;
    if (type == 3)
    {
        static u8 s_half[2][4096];
        u32 at = 0;
        if (count > (g_cxRamAlloc - src) / 64) count = (g_cxRamAlloc - src) / 64;
        while (at < count)
        {
            u32 n = count - at < 128 ? count - at : 128, i;
            const u8 *r = s->bus.ram + src + at * 64;
            for (i = 0; i < n; i++)
            {
                memcpy(s_half[0] + 32 * i, r + 64 * i, 32);
                memcpy(s_half[1] + 32 * i, r + 64 * i + 32, 32);
            }
            changed |= cx_gx_tmem_put(s, (line + at) * 32, s_half[0], n * 32);
            changed |= cx_gx_tmem_put(s, (line2 + at) * 32, s_half[1], n * 32);
            at += n;
        }
    }
    else
    {
        if (count > (g_cxRamAlloc - src) / 32) count = (g_cxRamAlloc - src) / 32;
        changed = cx_gx_tmem_put(s, line * 32, s->bus.ram + src, count * 32) || changed;
    }
    if (changed)
    {
        s_preGen++;
        s->gpu.bpGen++;
    }
}

static void preload_tex(CxSystem *s, u32 line, u32 line2, CxGxTex *t)
{
    Preload *p = preload_find(line);
    u32 a = line * 32, b = line2 * 32, n, levels, w = t->width, h = t->height, fit = 0;
    if (!p)
    {
        u32 i, size = level_bytes(w, h, t->format);
        p = preload_slot(s->softGpu ? NULL : s->gxBackend, line);
        if (size > CX_TMEM_SIZE || a + size > CX_TMEM_SIZE) size = CX_TMEM_SIZE - a;
        for (i = 0; i < size && !s->gx->tmem[a + i]; i++) {}
        p->ram = i == size;
    }
    p->stamp = ++s_preStamp;
    if (p->copy)
    {
        t->tmem = line + 1;
        return;
    }
    if (p->ram) return;
    levels = cx_gx_tex_levels(t);
    for (n = 0; n < levels; n++)
    {
        u32 size = level_bytes(w, h, t->format), c = b;
        if (t->format == FMT_RGBA8)
        {
            size /= 2;
            if (b + size > CX_TMEM_SIZE) break;
            c += size;
        }
        if (a + size > CX_TMEM_SIZE) break;
        b = a + size;
        a = c;
        w = w > 1 ? w >> 1 : 1;
        h = h > 1 ? h >> 1 : 1;
        fit++;
    }
    if (!fit) return;
    if (fit < levels) t->minFilter &= 4;
    t->data = s->gx->tmem + line * 32;
    t->data2 = s->gx->tmem + line2 * 32;
    t->tmem = line + 1;
    t->inval = s_preGen;
}

static u8 x4(u32 v) { return (u8)(v * 17); }
static u8 x5(u32 v) { return (u8)((v << 3) | (v >> 2)); }
static u8 x6(u32 v) { return (u8)((v << 2) | (v >> 4)); }
static u8 x3(u32 v) { return (u8)((v << 5) | (v << 2) | (v >> 1)); }

static void put(u8 *o, u32 r, u32 g, u32 b, u32 a)
{
    o[0] = (u8)r;
    o[1] = (u8)g;
    o[2] = (u8)b;
    o[3] = (u8)a;
}

static void decode16(u32 v, u32 fmt, u8 *o)
{
    switch (fmt)
    {
    case 0:
        put(o, v & 0xFF, v & 0xFF, v & 0xFF, v >> 8);
        break;
    case 1:
        put(o, x5(v >> 11), x6((v >> 5) & 63), x5(v & 31), 255);
        break;
    default:
        if (v & 0x8000) put(o, x5((v >> 10) & 31), x5((v >> 5) & 31), x5(v & 31), 255);
        else put(o, x4((v >> 8) & 15), x4((v >> 4) & 15), x4(v & 15), x3((v >> 12) & 7));
        break;
    }
}

static void texel(const CxGxTex *t, u32 x, u32 y, u8 *o)
{
    const u8 *d = t->data;
    u32 bw, bh, bytes, row, idx, v, x0 = x, y0 = y;
    switch (t->format)
    {
    case FMT_I4: case FMT_C4: case FMT_CMPR: bw = 8; bh = 8; bytes = 32; break;
    case FMT_I8: case FMT_IA4: case FMT_C8: bw = 8; bh = 4; bytes = 32; break;
    case FMT_RGBA8: bw = 4; bh = 4; bytes = 64; break;
    default: bw = 4; bh = 4; bytes = 32; break;
    }
    row = (t->width + bw - 1) / bw;
    d += ((y / bh) * row + x / bw) * bytes;
    x %= bw;
    y %= bh;
    idx = y * bw + x;
    switch (t->format)
    {
    case FMT_I4:
        v = (d[idx >> 1] >> ((idx & 1) ? 0 : 4)) & 15;
        put(o, x4(v), x4(v), x4(v), x4(v));
        break;
    case FMT_I8:
        put(o, d[idx], d[idx], d[idx], d[idx]);
        break;
    case FMT_IA4:
        put(o, x4(d[idx] & 15), x4(d[idx] & 15), x4(d[idx] & 15), x4(d[idx] >> 4));
        break;
    case FMT_IA8:
        put(o, d[2 * idx + 1], d[2 * idx + 1], d[2 * idx + 1], d[2 * idx]);
        break;
    case FMT_RGB565:
        decode16(cx_load_be16(d + 2 * idx), 1, o);
        break;
    case FMT_RGB5A3:
        decode16(cx_load_be16(d + 2 * idx), 2, o);
        break;
    case FMT_RGBA8:
        if (t->data2)
        {
            u32 at = ((y0 / bh) * row + x0 / bw) * 32 + 2 * idx;
            put(o, t->data[at + 1], t->data2[at], t->data2[at + 1], t->data[at]);
            break;
        }
        put(o, d[2 * idx + 1], d[32 + 2 * idx], d[32 + 2 * idx + 1], d[2 * idx]);
        break;
    case FMT_C4:
        v = (d[idx >> 1] >> ((idx & 1) ? 0 : 4)) & 15;
        decode16(cx_load_be16(t->tlut + 2 * v), t->tlutFormat, o);
        break;
    case FMT_C8:
        decode16(cx_load_be16(t->tlut + 2 * d[idx]), t->tlutFormat, o);
        break;
    case FMT_C14X2:
        v = cx_load_be16(d + 2 * idx) & 0x3FFF;
        decode16(cx_load_be16(t->tlut + ((2 * v) & (CX_TMEM_SIZE / 2 - 1))), t->tlutFormat, o);
        break;
    case FMT_CMPR:
    {
        const u8 *sb = d + 8 * ((y >> 2) * 2 + (x >> 2));
        u32 c0 = cx_load_be16(sb), c1 = cx_load_be16(sb + 2), sel = (sb[4 + (y & 3)] >> (6 - 2 * (x & 3))) & 3;
        u32 r0 = x5(c0 >> 11), g0 = x6((c0 >> 5) & 63), b0 = x5(c0 & 31);
        u32 r1 = x5(c1 >> 11), g1 = x6((c1 >> 5) & 63), b1 = x5(c1 & 31);
        if (sel == 0) put(o, r0, g0, b0, 255);
        else if (sel == 1) put(o, r1, g1, b1, 255);
        else if (c0 > c1)
        {
            if (sel == 2) put(o, (r0 * 5 + r1 * 3) >> 3, (g0 * 5 + g1 * 3) >> 3, (b0 * 5 + b1 * 3) >> 3, 255);
            else put(o, (r0 * 3 + r1 * 5) >> 3, (g0 * 3 + g1 * 5) >> 3, (b0 * 3 + b1 * 5) >> 3, 255);
        }
        else if (sel == 2) put(o, (r0 + r1) >> 1, (g0 + g1) >> 1, (b0 + b1) >> 1, 255);
        else put(o, (r0 + r1) >> 1, (g0 + g1) >> 1, (b0 + b1) >> 1, 0);
        break;
    }
    default:
        put(o, 255, 0, 255, 255);
        break;
    }
}

static s32 wrap(s32 c, u32 size, u32 mode)
{
    s32 n = (s32)size;
    if (mode == 1)
    {
        c %= n;
        return c < 0 ? c + n : c;
    }
    if (mode == 2)
    {
        s32 p = c % (2 * n);
        if (p < 0) p += 2 * n;
        return p < n ? p : 2 * n - 1 - p;
    }
    return c < 0 ? 0 : c >= n ? n - 1 : c;
}

static void sample_level(const CxGxTex *t, float u, float v, u32 linear, u8 *rgba)
{
    if (!linear)
    {
        texel(t, (u32)wrap((s32)floorf(u), t->width, t->wrapS), (u32)wrap((s32)floorf(v), t->height, t->wrapT), rgba);
        return;
    }
    {
        float fu = u - 0.5f, fv = v - 0.5f, flu = floorf(fu), flv = floorf(fv);
        s32 x0 = (s32)flu, y0 = (s32)flv, wu = (s32)((fu - flu) * 128.0f), wv = (s32)((fv - flv) * 128.0f), k;
        u32 xa = (u32)wrap(x0, t->width, t->wrapS), xb = (u32)wrap(x0 + 1, t->width, t->wrapS);
        u32 ya = (u32)wrap(y0, t->height, t->wrapT), yb = (u32)wrap(y0 + 1, t->height, t->wrapT);
        u8 c00[4], c10[4], c01[4], c11[4];
        texel(t, xa, ya, c00);
        texel(t, xb, ya, c10);
        texel(t, xa, yb, c01);
        texel(t, xb, yb, c11);
        for (k = 0; k < 4; k++)
        {
            s32 top = c00[k] * (128 - wu) + c10[k] * wu, bot = c01[k] * (128 - wu) + c11[k] * wu;
            rgba[k] = (u8)((top * (128 - wv) + bot * wv + 8192) >> 14);
        }
    }
}

static u32 level_bytes(u32 w, u32 h, u32 fmt)
{
    u32 bw = 4, bh = 4, bytes = 32;
    switch (fmt)
    {
    case FMT_I4: case FMT_C4: case FMT_CMPR: bw = 8; bh = 8; break;
    case FMT_I8: case FMT_IA4: case FMT_C8: bw = 8; bh = 4; break;
    case FMT_RGBA8: bytes = 64; break;
    default: break;
    }
    return ((w + bw - 1) / bw) * ((h + bh - 1) / bh) * bytes;
}

static void level_of(const CxGxTex *t, u32 n, CxGxTex *l)
{
    u32 i;
    *l = *t;
    for (i = 0; i < n && (l->width > 1 || l->height > 1); i++)
    {
        u32 bytes = level_bytes(l->width, l->height, l->format);
        if (l->data2)
        {
            const u8 *next = l->data + (l->format == FMT_RGBA8 ? bytes / 2 : bytes);
            l->data = l->data2 + (l->format == FMT_RGBA8 ? bytes / 2 : 0);
            l->data2 = next;
        }
        else
            l->data += bytes;
        l->width = l->width > 1 ? l->width >> 1 : 1;
        l->height = l->height > 1 ? l->height >> 1 : 1;
    }
}

int g_cxGxMips = 1;

void cx_gx_tex_level(const CxGxTex *t, u32 n, CxGxTex *l) { level_of(t, n, l); }

u32 cx_gx_tex_levels(const CxGxTex *t)
{
    u32 mip = t->minFilter & 3, n = 1, w = t->width, h = t->height, max;
    if (!g_cxGxMips || mip == 0 || mip == 3) return 1;
    max = (u32)t->maxLod + 1;
    while ((w > 1 || h > 1) && n < max && n < 11)
    {
        w = w > 1 ? w >> 1 : 1;
        h = h > 1 ? h >> 1 : 1;
        n++;
    }
    return n;
}

void cx_gx_tex_sample(const CxGxTex *t, float u, float v, float lod, u8 *rgba)
{
    u32 mip = t->minFilter & 3, linear = t->minFilter >= 4, n;
    float l, scale;
    CxGxTex lv;
    lod += t->lodBias;
    if (lod <= 0 || mip == 0 || mip == 3)
    {
        sample_level(t, u, v, lod <= 0 ? t->linear : linear, rgba);
        return;
    }
    l = lod < t->minLod ? t->minLod : lod > t->maxLod ? t->maxLod : lod;
    if (mip == 1) l = floorf(l + 0.5f);
    n = (u32)l;
    level_of(t, n, &lv);
    scale = 1.0f / (float)(1u << n);
    sample_level(&lv, u * scale, v * scale, linear, rgba);
    if (mip == 2 && l > (float)n && (float)n < t->maxLod)
    {
        u8 c2[4];
        s32 w = (s32)((l - (float)n) * 256.0f), k;
        CxGxTex lv2;
        level_of(t, n + 1, &lv2);
        sample_level(&lv2, u * scale * 0.5f, v * scale * 0.5f, linear, c2);
        for (k = 0; k < 4; k++) rgba[k] = (u8)((rgba[k] * (256 - w) + c2[k] * w + 128) >> 8);
    }
}

void cx_gx_tex_decode_ref(const CxGxTex *t, u32 *argb, u32 pitch)
{
    u32 x, y;
    u8 c[4];
    for (y = 0; y < t->height; y++)
        for (x = 0; x < t->width; x++)
        {
            texel(t, x, y, c);
            argb[y * pitch + x] = ((u32)c[3] << 24) | ((u32)c[0] << 16) | ((u32)c[1] << 8) | c[2];
        }
}

static u32 argb_of(u32 r, u32 g, u32 b, u32 a) { return (a << 24) | (r << 16) | (g << 8) | b; }

static u32 argb16(u32 v, u32 fmt)
{
    u8 c[4];
    decode16(v, fmt, c);
    return argb_of(c[0], c[1], c[2], c[3]);
}

void cx_gx_tex_decode(const CxGxTex *t, u32 *argb, u32 pitch)
{
    u32 bw = 4, bh = 4, bytes = 32, bx, by, row, n, i, x, y;
    u32 blk[64], pal[256];
    const u8 *d = t->data;
    if (t->data2 && t->format == FMT_RGBA8)
    {
        cx_gx_tex_decode_ref(t, argb, pitch);
        return;
    }
    switch (t->format)
    {
    case FMT_I4: case FMT_C4: case FMT_CMPR: bw = 8; bh = 8; break;
    case FMT_I8: case FMT_IA4: case FMT_C8: bw = 8; bh = 4; break;
    case FMT_RGBA8: bytes = 64; break;
    case FMT_IA8: case FMT_RGB565: case FMT_RGB5A3: case FMT_C14X2: break;
    default:
        cx_gx_tex_decode_ref(t, argb, pitch);
        return;
    }
    if (t->format == FMT_C4 || t->format == FMT_C8)
        for (i = 0; i < (t->format == FMT_C4 ? 16u : 256u); i++) pal[i] = argb16(cx_load_be16(t->tlut + 2 * i), t->tlutFormat);
    row = (t->width + bw - 1) / bw;
    n = bw * bh;
    if (t->format == FMT_I8 && !(t->width & 7) && !(t->height & 3))
    {
        for (by = 0; by < t->height / 4; by++)
            for (bx = 0; bx < row; bx++, d += 32)
                for (y = 0; y < 4; y++)
                {
                    u32 *o = argb + (by * 4 + y) * pitch + bx * 8;
                    const u8 *q = d + y * 8;
                    for (x = 0; x < 8; x++)
                    {
                        u32 v = q[x];
                        v |= v << 8;
                        o[x] = v | (v << 16);
                    }
                }
        return;
    }
    for (by = 0; by < (t->height + bh - 1) / bh; by++)
        for (bx = 0; bx < row; bx++, d += bytes)
        {
            u32 w, h;
            switch (t->format)
            {
            case FMT_I4:
                for (i = 0; i < n; i += 2)
                {
                    u32 hi = x4(d[i >> 1] >> 4), lo = x4(d[i >> 1] & 15);
                    blk[i] = hi * 0x01010101u;
                    blk[i + 1] = lo * 0x01010101u;
                }
                break;
            case FMT_I8:
                for (i = 0; i < n; i++) blk[i] = d[i] * 0x01010101u;
                break;
            case FMT_IA4:
                for (i = 0; i < n; i++) blk[i] = ((u32)x4(d[i] >> 4) << 24) | (x4(d[i] & 15) * 0x010101u);
                break;
            case FMT_IA8:
                for (i = 0; i < n; i++) blk[i] = ((u32)d[2 * i] << 24) | (d[2 * i + 1] * 0x010101u);
                break;
            case FMT_RGB565:
                for (i = 0; i < n; i++)
                {
                    u32 v = cx_load_be16(d + 2 * i);
                    blk[i] = argb_of(x5(v >> 11), x6((v >> 5) & 63), x5(v & 31), 255);
                }
                break;
            case FMT_RGB5A3:
                for (i = 0; i < n; i++) blk[i] = argb16(cx_load_be16(d + 2 * i), 2);
                break;
            case FMT_RGBA8:
                for (i = 0; i < n; i++) blk[i] = argb_of(d[2 * i + 1], d[32 + 2 * i], d[32 + 2 * i + 1], d[2 * i]);
                break;
            case FMT_C4:
                for (i = 0; i < n; i += 2)
                {
                    blk[i] = pal[d[i >> 1] >> 4];
                    blk[i + 1] = pal[d[i >> 1] & 15];
                }
                break;
            case FMT_C8:
                for (i = 0; i < n; i++) blk[i] = pal[d[i]];
                break;
            case FMT_C14X2:
                for (i = 0; i < n; i++)
                {
                    u32 v = cx_load_be16(d + 2 * i) & 0x3FFF;
                    blk[i] = argb16(cx_load_be16(t->tlut + ((2 * v) & (CX_TMEM_SIZE / 2 - 1))), t->tlutFormat);
                }
                break;
            default:
            {
                u32 s;
                for (s = 0; s < 4; s++)
                {
                    const u8 *sb = d + 8 * s;
                    u32 c0 = cx_load_be16(sb), c1 = cx_load_be16(sb + 2), c[4], sx = (s & 1) * 4, sy = (s >> 1) * 4;
                    u32 r0 = x5(c0 >> 11), g0 = x6((c0 >> 5) & 63), b0 = x5(c0 & 31);
                    u32 r1 = x5(c1 >> 11), g1 = x6((c1 >> 5) & 63), b1 = x5(c1 & 31);
                    c[0] = argb_of(r0, g0, b0, 255);
                    c[1] = argb_of(r1, g1, b1, 255);
                    if (c0 > c1)
                    {
                        c[2] = argb_of((r0 * 5 + r1 * 3) >> 3, (g0 * 5 + g1 * 3) >> 3, (b0 * 5 + b1 * 3) >> 3, 255);
                        c[3] = argb_of((r0 * 3 + r1 * 5) >> 3, (g0 * 3 + g1 * 5) >> 3, (b0 * 3 + b1 * 5) >> 3, 255);
                    }
                    else
                    {
                        c[2] = argb_of((r0 + r1) >> 1, (g0 + g1) >> 1, (b0 + b1) >> 1, 255);
                        c[3] = argb_of((r0 + r1) >> 1, (g0 + g1) >> 1, (b0 + b1) >> 1, 0);
                    }
                    for (y = 0; y < 4; y++)
                        for (x = 0; x < 4; x++) blk[(sy + y) * 8 + sx + x] = c[(sb[4 + y] >> (6 - 2 * x)) & 3];
                }
                break;
            }
            }
            w = t->width - bx * bw < bw ? t->width - bx * bw : bw;
            h = t->height - by * bh < bh ? t->height - by * bh : bh;
            for (y = 0; y < h; y++)
            {
                u32 *o = argb + (by * bh + y) * pitch + bx * bw;
                const u32 *s = blk + y * bw;
                for (x = 0; x < w; x++) o[x] = s[x];
            }
        }
}

static u64 hash_bytes(u64 h, const u8 *p, u32 n, u32 step)
{
    u32 i;
    for (i = 0; i + 8 <= n; i += step)
    {
        h ^= ((u64)cx_load_be32(p + i) << 32) | cx_load_be32(p + i + 4);
        h *= 0x100000001B3ull;
    }
    return h;
}

static u64 hash_tmem(const CxGxTex *t)
{
    u64 h = 0xCBF29CE484222325ull ^ ((u64)t->format << 40) ^ ((u64)t->width << 20) ^ t->height;
    u32 n, levels = cx_gx_tex_levels(t);
    for (n = 0; n < levels; n++)
    {
        CxGxTex l;
        u32 bytes;
        level_of(t, n, &l);
        bytes = level_bytes(l.width, l.height, l.format);
        if (t->format == FMT_RGBA8) h = hash_bytes(hash_bytes(h, l.data, bytes / 2, 8), l.data2, bytes / 2, 8);
        else h = hash_bytes(h, l.data, bytes, 8);
    }
    if (t->format == FMT_C4 || t->format == FMT_C8 || t->format == FMT_C14X2)
        h = hash_bytes(h ^ t->tlutFormat, t->tlut, t->format == FMT_C4 ? 32 : t->format == FMT_C8 ? 512 : 1024, 8);
    return h;
}

u32 g_cxTexQuickFull;
int g_cxTexQuickFullForce = -1;
u32 g_cxTexQuickFmt;
int g_cxTexQuickFmtForce = -1;
u32 g_cxTexInvalGen;

int cx_gx_tex_quick_whole(const CxGxTex *t)
{
    return g_cxTexQuickFmt && ((g_cxTexQuickFmt >> (t->format & 31)) & 1) && level_bytes(t->width, t->height, t->format) <= g_cxTexQuickFull;
}

u64 cx_gx_tex_hash_quick(const CxGxTex *t, u32 lines)
{
    u32 bytes = level_bytes(t->width, t->height, t->format), step;
    u64 h = 0xCBF29CE484222325ull ^ ((u64)t->format << 40) ^ ((u64)t->width << 20) ^ t->height;
    if (t->data2) return hash_tmem(t);
    if (!lines) lines = 1;
    step = bytes <= g_cxTexQuickFull && (!g_cxTexQuickFmt || ((g_cxTexQuickFmt >> (t->format & 31)) & 1)) ? 8 : bytes / lines;
    step = step <= 8 ? 8 : (step + 127) & ~127u;
    if (t->addr + bytes <= g_cxRamAlloc)
    {
        h = hash_bytes(h, t->data, bytes, step);
        if (bytes >= 8) h = hash_bytes(h, t->data + ((bytes - 8) & ~7u), 8, 8);
    }
    if (t->format == FMT_C4 || t->format == FMT_C8 || t->format == FMT_C14X2)
    {
        u32 n = t->format == FMT_C4 ? 32 : t->format == FMT_C8 ? 512 : 1024;
        h = hash_bytes(h ^ t->tlutFormat, t->tlut, n, 8);
    }
    return h;
}

u64 cx_gx_tex_hash_whole(const CxGxTex *t)
{
    u32 bytes = level_bytes(t->width, t->height, t->format);
    if (t->data2) return hash_tmem(t);
    return t->addr + bytes <= g_cxRamAlloc ? hash_bytes(0xCBF29CE484222325ull, t->data, bytes, 8) : 1;
}

u64 cx_gx_tex_hash(const CxGxTex *t)
{
    u32 bytes = level_bytes(t->width, t->height, t->format), step = 8;
    u64 h = 0xCBF29CE484222325ull ^ ((u64)t->format << 40) ^ ((u64)t->width << 20) ^ t->height;
    if (t->data2) return hash_tmem(t);
    if (bytes > 8192) step = (bytes / 1024) & ~7u;
    if (t->addr + bytes <= g_cxRamAlloc) h = hash_bytes(h, t->data, bytes, step);
    if (t->format == FMT_C4 || t->format == FMT_C8 || t->format == FMT_C14X2)
    {
        u32 n = t->format == FMT_C4 ? 32 : t->format == FMT_C8 ? 512 : 1024;
        h = hash_bytes(h ^ t->tlutFormat, t->tlut, n, 8);
    }
    return h;
}
