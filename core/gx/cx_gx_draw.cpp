// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_gx.h"

#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../common/cx_endian.h"
#include "../common/cx_log.h"
#include "../common/cx_mem.h"
#include "../hw/cx_hw.h"
#include "../system/cx_hle_thp.h"
#include "../jit/cx_ppc_emit.h"

enum
{
    XF_INVTXSPEC = 0x1008, XF_NUMCHAN = 0x1009, XF_AMBIENT0 = 0x100A, XF_MATERIAL0 = 0x100C, XF_COLOR0 = 0x100E,
    XF_ALPHA0 = 0x1010, XF_MATIDX_A = 0x1018, XF_MATIDX_B = 0x1019, XF_VIEWPORT = 0x101A, XF_PROJ = 0x1020,
    XF_PROJ_TYPE = 0x1026, XF_NUMTEXGEN = 0x103F, XF_TEXMTXINFO = 0x1040, XF_POSTMTXINFO = 0x1050,
    XF_DUALTEX = 0x1012, XF_LIGHTS = 0x0600, XF_NORMAL_MTX = 0x0400,
    BP_GENMODE = 0x00, BP_SCISSOR_TL = 0x20, BP_SCISSOR_BR = 0x21, BP_ZMODE = 0x40, BP_BLENDMODE = 0x41,
    BP_PE_CONTROL = 0x43, BP_SCISSOR_OFFSET = 0x59, BP_TEV_IND = 0x10, BP_TREF = 0x28, BP_SU_SSIZE = 0x30,
    BP_CONSTANT_ALPHA = 0x42, BP_TEV_COLOR = 0xC0, BP_TEV_ALPHA = 0xC1, BP_ALPHA_COMPARE = 0xF3, BP_KSEL = 0xF6,
    BP_IND_MTX = 0x06, BP_RAS1_SS0 = 0x25, BP_RAS1_IREF = 0x27, BP_SU_LPSIZE = 0x22, BP_ZTEX1 = 0xF4, BP_ZTEX2 = 0xF5, BP_FOG_A = 0xEE, BP_FOG_B_MAG = 0xEF, BP_FOG_B_SHIFT = 0xF0, BP_FOG_C = 0xF1, BP_FOG_COLOR = 0xF2
};

static float xf_f(const CxGx *gx, u32 addr) { return gx->xff[addr]; }

int g_cxGxSameState = 1;

void cx_gx_xf_load(CxSystem *s, u32 addr, u32 count, const u8 *data)
{
    u32 i;
    u32 a0 = addr;
    if (addr + count <= 0x100)
    {
        if (g_cxGxDrawLogHi && s->gx->primitives <= g_cxGxDrawLogHi && addr < 0x84 && addr + count > 0x78)
            CX_INFO("[draw] (before %llu) XF load %03X x%u: first %08X", (unsigned long long)s->gx->primitives, addr, count,
                    cx_load_be32(data));
        CxGx *gx = s->gx;
        u32 *vc = (u32 *)&gx->vsConst[0][0];
        for (i = 0; i < count; i++)
        {
            u32 v = cx_load_be32(data + 4 * i);
            gx->xf[addr + i] = v;
            vc[addr + i] = v;
        }
        for (i = addr >> 2; i <= (addr + count - 1) >> 2; i++) gx->vsDirtyMtx |= 1ull << i;
        return;
    }
    if (g_cxGxDrawLogHi && s->gx->primitives <= g_cxGxDrawLogHi && ((a0 < 0x680 && a0 + count > 0x400) || (a0 < 0x84 && a0 + count > 0x78)))
        CX_INFO("[draw] (before %llu) XF load %03X x%u: first %08X", (unsigned long long)s->gx->primitives, a0, count,
                cx_load_be32(data));
    if (g_cxGxSameState && addr >= 0x1000)
    {
        u32 *xf = s->gx->xf, diff = 0;
        for (i = 0; i < count; i++, addr++)
            if (addr < CX_XF_SIZE)
            {
                u32 v = cx_load_be32(data + 4 * i);
                diff |= v ^ xf[addr];
                xf[addr] = v;
            }
        if (diff) cx_gx_vs_xf_written(s->gx, a0, count);
        return;
    }
    for (i = 0; i < count; i++, addr++)
        if (addr < CX_XF_SIZE) s->gx->xf[addr] = cx_load_be32(data + 4 * i);
    cx_gx_vs_xf_written(s->gx, a0, count);
}

void cx_gx_xf_indexed(CxSystem *s, u32 which, u32 arg)
{
    u32 index = arg >> 16, count = ((arg >> 12) & 0xF) + 1, addr = arg & 0xFFF, i;
    u32 base = s->gpu.cpRegs[0xA0 + 12 + which], stride = s->gpu.cpRegs[0xB0 + 12 + which];
    u32 src = (base + index * stride) & g_cxRamMask;
    u32 a0 = addr;
    if (g_cxGxDrawLogHi && s->gx->primitives <= g_cxGxDrawLogHi && ((a0 < 0x680 && a0 + count > 0x400) || (a0 < 0x84 && a0 + count > 0x78)))
        CX_INFO("[draw] (before %llu) XF indexed load %u: %03X x%u from %08X (index %u)", (unsigned long long)s->gx->primitives,
                which, a0, count, src, index);
    for (i = 0; i < count; i++, addr++)
        if (addr < CX_XF_SIZE && src + 4 * i + 4 <= g_cxRamAlloc) s->gx->xf[addr] = cx_load_be32(s->bus.ram + src + 4 * i);
    cx_gx_vs_xf_written(s->gx, a0, count);
}

struct Vtx
{
    float pos[3], nrm[3];
    float tex[8][2];
    u8 col[2][4];
    u32 pnmtx, texmtx[8];
    int hasNrm, hasCol[2];
};

static float read_comp(const u8 *p, u32 fmt, float scale)
{
    switch (fmt)
    {
    case 0: return p[0] * scale;
    case 1: return (s8)p[0] * scale;
    case 2: return cx_load_be16(p) * scale;
    case 3: return (s16)cx_load_be16(p) * scale;
    default:
    {
        float f;
        u32 v = cx_load_be32(p);
        memcpy(&f, &v, 4);
        return f;
    }
    }
}

static const u32 s_compBytes[8] = { 1, 1, 2, 2, 4, 4, 4, 4 };

static const u8 *attr_ptr(CxSystem *s, const u8 **p, u32 type, u32 array, u32 directSize)
{
    u32 idx;
    const u8 *q = *p;
    if (type == 1)
    {
        *p += directSize;
        return q;
    }
    if (type == 2)
    {
        idx = q[0];
        *p += 1;
    }
    else
    {
        idx = cx_load_be16(q);
        *p += 2;
    }
    return s->bus.ram + ((s->gpu.cpRegs[0xA0 + array] + idx * s->gpu.cpRegs[0xB0 + array]) & g_cxRamMask);
}

static void read_color(const u8 *p, u32 fmt, u8 *out)
{
    u32 v;
    switch (fmt)
    {
    case 0:
        v = cx_load_be16(p);
        out[0] = (u8)(((v >> 11) << 3) | (v >> 13));
        out[1] = (u8)((((v >> 5) & 63) << 2) | ((v >> 9) & 3));
        out[2] = (u8)(((v & 31) << 3) | ((v >> 2) & 7));
        out[3] = 255;
        break;
    case 1: case 2:
        out[0] = p[0];
        out[1] = p[1];
        out[2] = p[2];
        out[3] = 255;
        break;
    case 3:
        out[0] = (u8)((p[0] >> 4) * 17);
        out[1] = (u8)((p[0] & 15) * 17);
        out[2] = (u8)((p[1] >> 4) * 17);
        out[3] = (u8)((p[1] & 15) * 17);
        break;
    case 4:
        v = ((u32)p[0] << 16) | ((u32)p[1] << 8) | p[2];
        out[0] = (u8)(((v >> 18) << 2) | ((v >> 22) & 3));
        out[1] = (u8)((((v >> 12) & 63) << 2) | ((v >> 16) & 3));
        out[2] = (u8)((((v >> 6) & 63) << 2) | ((v >> 10) & 3));
        out[3] = (u8)(((v & 63) << 2) | ((v >> 4) & 3));
        break;
    default:
        out[0] = p[0];
        out[1] = p[1];
        out[2] = p[2];
        out[3] = p[3];
        break;
    }
}

static const u32 s_colorBytes[8] = { 2, 3, 4, 2, 3, 4, 4, 4 };

static void load_vertex(CxSystem *s, u32 vat, const u8 **p, Vtx *v)
{
    const CxGPU *g = &s->gpu;
    u32 lo = g->vcdLo, hi = g->vcdHi, a = g->vat[vat][0], b = g->vat[vat][1], c = g->vat[vat][2], i;
    u32 matA = s->gx->xf[XF_MATIDX_A], matB = s->gx->xf[XF_MATIDX_B];
    memset(v, 0, sizeof(*v));
    v->pnmtx = matA & 63;
    for (i = 0; i < 8; i++) v->texmtx[i] = i < 4 ? (matA >> (6 + 6 * i)) & 63 : (matB >> (6 * (i - 4))) & 63;
    if (lo & 1) v->pnmtx = *(*p)++ & 63;
    for (i = 0; i < 8; i++)
        if (lo & (2u << i)) v->texmtx[i] = *(*p)++ & 63;
    {
        u32 type = (lo >> 9) & 3, n = (a & 1) ? 3 : 2, fmt = (a >> 1) & 7, k;
        float scale = 1.0f / (float)(1u << ((a >> 4) & 31));
        if (type)
        {
            const u8 *q = attr_ptr(s, p, type, 0, n * s_compBytes[fmt]);
            for (k = 0; k < n; k++) v->pos[k] = read_comp(q + k * s_compBytes[fmt], fmt, scale);
        }
    }
    {
        u32 type = (lo >> 11) & 3, fmt = (a >> 10) & 7, nbt = (a >> 9) & 1, idx3 = (a >> 31) & 1, k;
        float scale = fmt == 0 ? 1.0f / 128 : fmt == 1 ? 1.0f / 64 : fmt == 2 ? 1.0f / 32768 : fmt == 3 ? 1.0f / 16384 : 1.0f;
        if (type)
        {
            u32 one = 3 * s_compBytes[fmt];
            const u8 *q = attr_ptr(s, p, type, 1, (nbt ? 3 : 1) * one);
            if (type >= 2 && nbt && idx3) *p += 2 * (type == 2 ? 1 : 2);
            for (k = 0; k < 3; k++) v->nrm[k] = read_comp(q + k * s_compBytes[fmt], fmt, scale);
            v->hasNrm = 1;
        }
    }
    for (i = 0; i < 2; i++)
    {
        u32 type = (lo >> (13 + 2 * i)) & 3, fmt = (a >> (14 + 4 * i)) & 7;
        if (type)
        {
            const u8 *q = attr_ptr(s, p, type, 2 + i, s_colorBytes[fmt]);
            read_color(q, fmt, v->col[i]);
            v->hasCol[i] = 1;
        }
    }
    for (i = 0; i < 8; i++)
    {
        u32 type = (hi >> (2 * i)) & 3, elems, fmt, frac, k;
        switch (i)
        {
        case 0: elems = (a >> 21) & 1; fmt = (a >> 22) & 7; frac = (a >> 25) & 31; break;
        case 1: elems = b & 1; fmt = (b >> 1) & 7; frac = (b >> 4) & 31; break;
        case 2: elems = (b >> 9) & 1; fmt = (b >> 10) & 7; frac = (b >> 13) & 31; break;
        case 3: elems = (b >> 18) & 1; fmt = (b >> 19) & 7; frac = (b >> 22) & 31; break;
        case 4: elems = (b >> 27) & 1; fmt = (b >> 28) & 7; frac = c & 31; break;
        case 5: elems = (c >> 5) & 1; fmt = (c >> 6) & 7; frac = (c >> 9) & 31; break;
        case 6: elems = (c >> 14) & 1; fmt = (c >> 15) & 7; frac = (c >> 18) & 31; break;
        default: elems = (c >> 23) & 1; fmt = (c >> 24) & 7; frac = (c >> 27) & 31; break;
        }
        if (type)
        {
            u32 n = elems ? 2 : 1;
            float scale = 1.0f / (float)(1u << frac);
            const u8 *q = attr_ptr(s, p, type, 4 + i, n * s_compBytes[fmt]);
            for (k = 0; k < n; k++) v->tex[i][k] = read_comp(q + k * s_compBytes[fmt], fmt, scale);
        }
    }
}

struct Out
{
    float x, y, z, w;
    float col[2][4];
    float tex[8][3];
    float sx, sy, sz;
};

static void mtx_row(const CxGx *gx, u32 base, u32 row, float *m4)
{
    u32 k;
    for (k = 0; k < 4; k++) m4[k] = xf_f(gx, (base + row * 4 + k) & 0xFFF);
}

static float dot4(const float *m, const float *v) { return m[0] * v[0] + m[1] * v[1] + m[2] * v[2] + m[3] * v[3]; }

static float round_away(float f) { return f < 0 ? -floorf(-f + 0.5f) : floorf(f + 0.5f); }

static int s_lightLog;
static void light_channel(const CxGx *gx, u32 ctrl, const float *matCol, const float *ambCol, const float *pos,
                          const float *nrm, int alpha, float *out)
{
    float sum[4];
    u32 i, k, mask = ((ctrl >> 2) & 15) | (((ctrl >> 11) & 15) << 4), diff = (ctrl >> 7) & 3, attnf = (ctrl >> 9) & 3;
    (void)alpha;
    if (!((ctrl >> 1) & 1))
    {
        for (k = 0; k < 4; k++) out[k] = matCol[k];
        return;
    }
    for (k = 0; k < 4; k++) sum[k] = floorf(ambCol[k] + 0.5f);
    for (i = 0; i < 8; i++)
    {
        u32 base = XF_LIGHTS + i * 16, lc = gx->xf[base + 3];
        float lp[3], ld[3], dir[3], dist2, dist, att = 1.0f, d, dif;
        if (!(mask & (1u << i))) continue;
        for (k = 0; k < 3; k++)
        {
            lp[k] = xf_f(gx, base + 10 + k);
            ld[k] = xf_f(gx, base + 13 + k);
            dir[k] = lp[k] - pos[k];
        }
        dist2 = dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2];
        dist = sqrtf(dist2);
        if (dist > 0)
            for (k = 0; k < 3; k++) dir[k] /= dist;
        if (attnf == 3)
        {
            float cosine = dir[0] * ld[0] + dir[1] * ld[1] + dir[2] * ld[2], an, ad;
            if (cosine < 0) cosine = 0;
            an = xf_f(gx, base + 4) + xf_f(gx, base + 5) * cosine + xf_f(gx, base + 6) * cosine * cosine;
            ad = xf_f(gx, base + 7) + xf_f(gx, base + 8) * dist + xf_f(gx, base + 9) * dist2;
            att = an < 0 ? 0 : ad != 0 ? an / ad : (an > 0 ? 1.0f : 0.0f);
        }
        else if (attnf == 1)
        {
            float h = nrm[0] * ld[0] + nrm[1] * ld[1] + nrm[2] * ld[2], an, ad;
            float k0 = xf_f(gx, base + 7), k1 = xf_f(gx, base + 8), k2 = xf_f(gx, base + 9), kl;
            if (h < 0 || nrm[0] * dir[0] + nrm[1] * dir[1] + nrm[2] * dir[2] < 0) h = 0;
            if (diff != 0 && (kl = sqrtf(k0 * k0 + k1 * k1 + k2 * k2)) > 0)
            {
                k0 /= kl;
                k1 /= kl;
                k2 /= kl;
            }
            an = xf_f(gx, base + 4) + xf_f(gx, base + 5) * h + xf_f(gx, base + 6) * h * h;
            ad = k0 + k1 * h + k2 * h * h;
            att = an < 0 ? 0 : ad != 0 ? an / ad : (an > 0 ? 1.0f : 0.0f);
        }
        d = dir[0] * nrm[0] + dir[1] * nrm[1] + dir[2] * nrm[2];
        dif = diff == 0 ? 1.0f : diff == 1 ? d : (d < 0 ? 0 : d);
        if (s_lightLog)
            CX_INFO("[draw]     light %u: dist %g att %g dif %g -> +%g (pos %g %g %g nrm %g %g %g)", i, dist, att, dif,
                    att * dif * (float)(lc >> 24), pos[0], pos[1], pos[2], nrm[0], nrm[1], nrm[2]);
        sum[0] += round_away(att * dif * (float)(lc >> 24));
        sum[1] += round_away(att * dif * (float)((lc >> 16) & 0xFF));
        sum[2] += round_away(att * dif * (float)((lc >> 8) & 0xFF));
        sum[3] += round_away(att * dif * (float)(lc & 0xFF));
    }
    for (k = 0; k < 4; k++)
    {
        s32 lacc = sum[k] < 0 ? 0 : sum[k] > 255 ? 255 : (s32)sum[k], m = (s32)floorf(matCol[k] + 0.5f);
        out[k] = (float)((m * (lacc + (lacc >> 7))) >> 8);
    }
}

static void rgba_of(u32 v, float *out)
{
    out[0] = (float)(v >> 24);
    out[1] = (float)((v >> 16) & 0xFF);
    out[2] = (float)((v >> 8) & 0xFF);
    out[3] = (float)(v & 0xFF);
}

static void transform(CxSystem *s, const Vtx *v, Out *o)
{
    const CxGx *gx = s->gx;
    float r0[4], r1[4], r2[4], p[3], n[3] = { 0, 0, 1 }, pr[6];
    u32 base = v->pnmtx * 4, k, ch, ntg = gx->xf[XF_NUMTEXGEN] & 15;
    mtx_row(gx, base, 0, r0);
    mtx_row(gx, base, 1, r1);
    mtx_row(gx, base, 2, r2);
    p[0] = r0[0] * v->pos[0] + r0[1] * v->pos[1] + r0[2] * v->pos[2] + r0[3];
    p[1] = r1[0] * v->pos[0] + r1[1] * v->pos[1] + r1[2] * v->pos[2] + r1[3];
    p[2] = r2[0] * v->pos[0] + r2[1] * v->pos[1] + r2[2] * v->pos[2] + r2[3];
    if (v->hasNrm)
    {
        u32 nb = XF_NORMAL_MTX + (v->pnmtx & 31) * 3;
        float len;
        for (k = 0; k < 3; k++)
            n[k] = xf_f(gx, nb + k * 3) * v->nrm[0] + xf_f(gx, nb + k * 3 + 1) * v->nrm[1] + xf_f(gx, nb + k * 3 + 2) * v->nrm[2];
        len = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        if (len > 0)
            for (k = 0; k < 3; k++) n[k] /= len;
    }
    for (k = 0; k < 6; k++) pr[k] = xf_f(gx, XF_PROJ + k);
    if (g_cxGxWidescreen && !(gx->xf[XF_PROJ_TYPE] & 1))
    {
        pr[0] *= 0.75f;
        pr[1] *= 0.75f;
    }
    if (gx->xf[XF_PROJ_TYPE] & 1)
    {
        o->x = pr[0] * p[0] + pr[1];
        o->y = pr[2] * p[1] + pr[3];
        o->z = pr[4] * p[2] + pr[5];
        o->w = 1.0f;
    }
    else
    {
        o->x = pr[0] * p[0] + pr[1] * p[2];
        o->y = pr[2] * p[1] + pr[3] * p[2];
        o->z = pr[4] * p[2] + pr[5];
        o->w = -p[2];
    }
    for (ch = 0; ch < 2; ch++)
    {
        float mat[4], amb[4], vc[4], c3[4], a1[4];
        u32 cctl = gx->xf[XF_COLOR0 + ch], actl = gx->xf[XF_ALPHA0 + ch];
        for (k = 0; k < 4; k++) vc[k] = v->hasCol[ch] ? v->col[ch][k] : (v->hasCol[0] ? v->col[0][k] : 255.0f);
        rgba_of(gx->xf[XF_MATERIAL0 + ch], mat);
        rgba_of(gx->xf[XF_AMBIENT0 + ch], amb);
        if (cctl & 1) for (k = 0; k < 3; k++) mat[k] = vc[k];
        if (cctl & 0x40) for (k = 0; k < 3; k++) amb[k] = vc[k];
        light_channel(gx, cctl, mat, amb, p, n, 0, c3);
        rgba_of(gx->xf[XF_MATERIAL0 + ch], mat);
        rgba_of(gx->xf[XF_AMBIENT0 + ch], amb);
        if (actl & 1) mat[3] = vc[3];
        if (actl & 0x40) amb[3] = vc[3];
        light_channel(gx, actl, mat, amb, p, n, 1, a1);
        o->col[ch][0] = c3[0];
        o->col[ch][1] = c3[1];
        o->col[ch][2] = c3[2];
        o->col[ch][3] = a1[3];
    }
    for (k = 0; k < 8; k++)
    {
        u32 info = gx->xf[XF_TEXMTXINFO + k], type = (info >> 4) & 7, row = (info >> 7) & 31;
        float src[4] = { 0, 0, 1, 1 }, m0[4], m1[4], m2[4], *t = o->tex[k];
        t[0] = t[1] = 0;
        t[2] = 1;
        if (k >= ntg) continue;
        if (type == 2 || type == 3)
        {
            t[0] = o->col[0][0] / 255.0f;
            t[1] = o->col[0][1] / 255.0f;
            continue;
        }
        if (type == 1)
        {
            u32 from = (info >> 12) & 7;
            if (from < k) memcpy(t, o->tex[from], sizeof(o->tex[0]));
            continue;
        }
        if (row == 0) memcpy(src, v->pos, 3 * sizeof(float));
        else if (row == 1) memcpy(src, v->nrm, 3 * sizeof(float));
        else if (row >= 5 && row <= 12)
        {
            src[0] = v->tex[row - 5][0];
            src[1] = v->tex[row - 5][1];
        }
        if (!((info >> 2) & 1)) src[2] = 1.0f;
        base = v->texmtx[k] * 4;
        mtx_row(gx, base, 0, m0);
        mtx_row(gx, base, 1, m1);
        t[0] = dot4(m0, src);
        t[1] = dot4(m1, src);
        if ((info >> 1) & 1)
        {
            mtx_row(gx, base, 2, m2);
            t[2] = dot4(m2, src);
        }
        if (gx->xf[XF_DUALTEX] & 1)
        {
            u32 post = gx->xf[XF_POSTMTXINFO + k], pb = 0x500 + (post & 63) * 4;
            float q[4] = { t[0], t[1], t[2], 1.0f };
            if ((post >> 8) & 1)
            {
                float len = sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2]);
                if (len > 0) q[0] /= len, q[1] /= len, q[2] /= len;
            }
            mtx_row(gx, pb, 0, m0);
            mtx_row(gx, pb, 1, m1);
            mtx_row(gx, pb, 2, m2);
            t[0] = dot4(m0, q);
            t[1] = dot4(m1, q);
            t[2] = dot4(m2, q);
        }
        if (t[2] == 0.0f)
        {
            t[0] = t[0] * 0.5f < -1.0f ? -1.0f : t[0] * 0.5f > 1.0f ? 1.0f : t[0] * 0.5f;
            t[1] = t[1] * 0.5f < -1.0f ? -1.0f : t[1] * 0.5f > 1.0f ? 1.0f : t[1] * 0.5f;
        }
    }
}

static void project(CxSystem *s, Out *o)
{
    const CxGx *gx = s->gx;
    float invw = o->w != 0 ? 1.0f / o->w : 0.0f;
    float offx = (float)((s->gpu.bpRegs[BP_SCISSOR_OFFSET] & 0x3FF) * 2);
    float offy = (float)(((s->gpu.bpRegs[BP_SCISSOR_OFFSET] >> 10) & 0x3FF) * 2);
    o->sx = o->x * invw * xf_f(gx, XF_VIEWPORT) + xf_f(gx, XF_VIEWPORT + 3) - offx;
    o->sy = o->y * invw * xf_f(gx, XF_VIEWPORT + 1) + xf_f(gx, XF_VIEWPORT + 4) - offy;
    o->sz = o->z * invw * xf_f(gx, XF_VIEWPORT + 2) + xf_f(gx, XF_VIEWPORT + 5);
}

int g_cxGxZFreeze = 1;
int g_cxGxZTexEarly = 1;
int g_cxGxZfCulled = 1;
int g_cxGxLogDraws;
int g_cxGxDropXfb;
volatile u32 g_cxXfbDropped;
float g_cxGxZFreezePix = 0.5f;
static int s_zfSeen;
static float s_zSlope[3];

static u32 vsize(const CxGPU *g, u32 vat)
{
    static u32 key[8][5] = { { ~0u }, { ~0u }, { ~0u }, { ~0u }, { ~0u }, { ~0u }, { ~0u }, { ~0u } }, val[8];
    u32 *k;
    vat &= 7;
    k = key[vat];
    if (k[0] != g->vcdLo || k[1] != g->vcdHi || k[2] != g->vat[vat][0] || k[3] != g->vat[vat][1] || k[4] != g->vat[vat][2])
    {
        val[vat] = cx_gpu_vertex_size(g, vat);
        k[0] = g->vcdLo, k[1] = g->vcdHi, k[2] = g->vat[vat][0], k[3] = g->vat[vat][1], k[4] = g->vat[vat][2];
    }
    return val[vat];
}

enum { ZF_RAW = 160 };
static struct
{
    int pending;
    u8 raw[3][ZF_RAW];
    u32 lo, a, posBase, posStride, ortho;
    float mtx[3][12], pr[6], vp[6], offx, offy;
} s_zf;

static void zslope_update(CxSystem *s, const u8 *data, u32 vat, u32 n)
{
    const CxGx *gx = s->gx;
    const CxGPU *g = &s->gpu;
    u32 vs = vsize(g, vat), lo = g->vcdLo, i, k;
    if (n < 3 || !((lo >> 9) & 3) || !data || vs > ZF_RAW) return;
    for (i = 0; i < 3; i++)
    {
        const u8 *p = data + (n - 3 + i) * vs;
        u32 base = ((lo & 1) ? p[0] & 63 : gx->xf[XF_MATIDX_A] & 63) * 4;
        memcpy(s_zf.raw[i], p, vs);
        for (k = 0; k < 12; k++) s_zf.mtx[i][k] = xf_f(gx, (base + k) & 0xFFF);
    }
    for (k = 0; k < 6; k++)
    {
        s_zf.pr[k] = xf_f(gx, XF_PROJ + k);
        s_zf.vp[k] = xf_f(gx, XF_VIEWPORT + k);
    }
    s_zf.ortho = gx->xf[XF_PROJ_TYPE] & 1;
    if (g_cxGxWidescreen && !s_zf.ortho)
    {
        s_zf.pr[0] *= 0.75f;
        s_zf.pr[1] *= 0.75f;
    }
    s_zf.offx = (float)((g->bpRegs[BP_SCISSOR_OFFSET] & 0x3FF) * 2);
    s_zf.offy = (float)(((g->bpRegs[BP_SCISSOR_OFFSET] >> 10) & 0x3FF) * 2);
    s_zf.lo = lo;
    s_zf.a = g->vat[vat][0];
    s_zf.posBase = g->cpRegs[0xA0];
    s_zf.posStride = g->cpRegs[0xB0];
    s_zf.pending = 1;
}

static void zslope_resolve(CxSystem *s)
{
    u32 lo = s_zf.lo, a = s_zf.a, type = (lo >> 9) & 3, nc = (a & 1) ? 3 : 2, fmt = (a >> 1) & 7, i, k, m;
    float scale = 1.0f / (float)(1u << ((a >> 4) & 31));
    float sx[3], sy[3], sz[3], dx31, dx12, dy12, dy31, df31, df21, ca, cb, cc;
    if (!s_zf.pending) return;
    s_zf.pending = 0;
    for (i = 0; i < 3; i++)
    {
        const u8 *p = s_zf.raw[i], *q;
        const float *r = s_zf.mtx[i], *pr = s_zf.pr;
        float pos[3] = { 0.0f, 0.0f, 0.0f }, e0, e1, e2, x, y, z, w, iw;
        for (m = 0; m < 9; m++)
            if (lo & (1u << m)) p++;
        if (type == 1) q = p;
        else
        {
            u32 idx = type == 2 ? p[0] : cx_load_be16(p);
            q = s->bus.ram + ((s_zf.posBase + idx * s_zf.posStride) & g_cxRamMask);
        }
        for (k = 0; k < nc; k++) pos[k] = read_comp(q + k * s_compBytes[fmt], fmt, scale);
        e0 = r[0] * pos[0] + r[1] * pos[1] + r[2] * pos[2] + r[3];
        e1 = r[4] * pos[0] + r[5] * pos[1] + r[6] * pos[2] + r[7];
        e2 = r[8] * pos[0] + r[9] * pos[1] + r[10] * pos[2] + r[11];
        if (s_zf.ortho)
        {
            x = pr[0] * e0 + pr[1];
            y = pr[2] * e1 + pr[3];
            z = pr[4] * e2 + pr[5];
            w = 1.0f;
        }
        else
        {
            x = pr[0] * e0 + pr[1] * e2;
            y = pr[2] * e1 + pr[3] * e2;
            z = pr[4] * e2 + pr[5];
            w = -e2;
        }
        if (w == 0.0f) return;
        iw = 1.0f / w;
        sx[i] = x * iw * s_zf.vp[0] + s_zf.vp[3] - s_zf.offx;
        sy[i] = y * iw * s_zf.vp[1] + s_zf.vp[4] - s_zf.offy;
        sz[i] = z * iw * s_zf.vp[2] + s_zf.vp[5];
    }
    dx31 = sx[2] - sx[0];
    dx12 = sx[0] - sx[1];
    dy12 = sy[0] - sy[1];
    dy31 = sy[2] - sy[0];
    df31 = sz[2] - sz[0];
    df21 = sz[1] - sz[0];
    ca = df31 * -dy12 - df21 * dy31;
    cb = dx31 * df21 + dx12 * df31;
    cc = -dx12 * dy31 - dx31 * -dy12;
    if (cc == 0.0f) return;
    s_zSlope[0] = -ca / cc;
    s_zSlope[1] = -cb / cc;
    s_zSlope[2] = sz[0] - (sx[0] * s_zSlope[0] + sy[0] * s_zSlope[1]);
}

static const u8 *skip_vertices(CxSystem *s, u32 vat, const u8 *data, u32 *n);

void cx_gx_zfreeze_track(CxSystem *s, u32 cmd, const u8 *data, u32 n)
{
    if (s_zfSeen) data = skip_vertices(s, cmd & 7, data, &n);
    if (s_zfSeen && ((cmd >> 3) & 7) < 5 && !((s->gpu.bpRegs[BP_GENMODE] >> 19) & 1)) zslope_update(s, data, cmd & 7, n);
}

static void zslope_to_pipe(CxSystem *s, CxGxPipe *p)
{
    s_zfSeen = 1;
    zslope_resolve(s);
    p->zSlope[0] = s_zSlope[0];
    p->zSlope[1] = s_zSlope[1];
    p->zSlope[2] = s_zSlope[2] + g_cxGxZFreezePix * (s_zSlope[0] + s_zSlope[1]);
}

struct Stage
{
    u32 cA, cB, cC, cD, cBias, cSub, cClamp, cScale, cDest;
    u32 aA, aB, aC, aD, aBias, aSub, aClamp, aScale, aDest;
    u32 rswap, tswap, texmap, texcoord, texOn, chan;
    s32 kc[3], ka;
    u32 indOn, indStage, indFmt, indBias, indBump, indMtx, indWrapS, indWrapT, indAddPrev;
};

struct PixState
{
    u32 stages, texgens;
    Stage st[16];
    u8 swap[4][4];
    CxGxTex tex[8];
    float suS[8], suT[8];
    u32 alphaRef0, alphaRef1, alphaComp0, alphaComp1, alphaLogic;
    u32 zOn, zFunc, zUpdate, zEarly, fmt, zFreeze;
    u32 zTexOp, zTexType, zTexBias;
    u32 blend, dstAlpha;
    u32 fogType, fogPersp, fogBMag, fogBShift, fogColor[3];
    float fogA, fogC;
    u32 indStages, indMap[4], indCoord[4], indShiftS[4], indShiftT[4];
    s32 indM[3][2][3], indScale[3];
};

static s32 konst_value(const CxGx *gx, u32 sel, u32 comp)
{
    static const s32 frac[8] = { 255, 223, 191, 159, 128, 96, 64, 32 };
    if (sel < 8) return frac[sel];
    if (sel < 12) return 0;
    if (sel < 16) return comp < 3 ? gx->tevKonst[sel - 12][comp] : 0;
    return gx->tevKonst[sel & 3][(sel - 16) >> 2];
}

static float fog_float(u32 v)
{
    u32 bits = (((v >> 19) & 1) << 31) | (((v >> 11) & 0xFF) << 23) | ((v & 0x7FF) << 12);
    float f;
    memcpy(&f, &bits, 4);
    return f;
}

static void pix_setup(CxSystem *s, PixState *ps)
{
    const u32 *bp = s->gpu.bpRegs;
    const CxGx *gx = s->gx;
    u32 i, k;
    ps->stages = ((bp[BP_GENMODE] >> 10) & 15) + 1;
    ps->texgens = bp[BP_GENMODE] & 15;
    for (i = 0; i < 4; i++)
    {
        ps->swap[i][0] = (u8)(bp[BP_KSEL + 2 * i] & 3);
        ps->swap[i][1] = (u8)((bp[BP_KSEL + 2 * i] >> 2) & 3);
        ps->swap[i][2] = (u8)(bp[BP_KSEL + 2 * i + 1] & 3);
        ps->swap[i][3] = (u8)((bp[BP_KSEL + 2 * i + 1] >> 2) & 3);
    }
    for (i = 0; i < ps->stages; i++)
    {
        Stage *st = &ps->st[i];
        u32 c = bp[BP_TEV_COLOR + 2 * i], a = bp[BP_TEV_ALPHA + 2 * i], order = bp[BP_TREF + i / 2] >> (12 * (i & 1));
        u32 ksel = bp[BP_KSEL + i / 2], kc = (ksel >> ((i & 1) ? 14 : 4)) & 31, ka = (ksel >> ((i & 1) ? 19 : 9)) & 31;
        st->cD = c & 15;
        st->cC = (c >> 4) & 15;
        st->cB = (c >> 8) & 15;
        st->cA = (c >> 12) & 15;
        st->cBias = (c >> 16) & 3;
        st->cSub = (c >> 18) & 1;
        st->cClamp = (c >> 19) & 1;
        st->cScale = (c >> 20) & 3;
        st->cDest = (c >> 22) & 3;
        st->rswap = a & 3;
        st->tswap = (a >> 2) & 3;
        st->aD = (a >> 4) & 7;
        st->aC = (a >> 7) & 7;
        st->aB = (a >> 10) & 7;
        st->aA = (a >> 13) & 7;
        st->aBias = (a >> 16) & 3;
        st->aSub = (a >> 18) & 1;
        st->aClamp = (a >> 19) & 1;
        st->aScale = (a >> 20) & 3;
        st->aDest = (a >> 22) & 3;
        st->texmap = order & 7;
        st->texcoord = (order >> 3) & 7;
        st->texOn = (order >> 6) & 1;
        st->chan = (order >> 7) & 7;
        for (k = 0; k < 3; k++) st->kc[k] = konst_value(gx, kc, k) & 255;
        st->ka = konst_value(gx, ka, 3) & 255;
        {
            u32 ind = bp[BP_TEV_IND + i];
            st->indOn = (ind & 0x1FFF80) != 0;
            st->indStage = ind & 3;
            st->indFmt = (ind >> 2) & 3;
            st->indBias = (ind >> 4) & 7;
            st->indBump = (ind >> 7) & 3;
            st->indMtx = (ind >> 9) & 15;
            st->indWrapS = (ind >> 13) & 7;
            st->indWrapT = (ind >> 16) & 7;
            st->indAddPrev = (ind >> 20) & 1;
        }
    }
    ps->indStages = (bp[BP_GENMODE] >> 16) & 7;
    for (i = 0; i < 4; i++)
    {
        u32 ss = bp[BP_RAS1_SS0 + (i >> 1)] >> (8 * (i & 1));
        ps->indMap[i] = (bp[BP_RAS1_IREF] >> (6 * i)) & 7;
        ps->indCoord[i] = (bp[BP_RAS1_IREF] >> (6 * i + 3)) & 7;
        ps->indShiftS[i] = ss & 15;
        ps->indShiftT[i] = (ss >> 4) & 15;
    }
    for (i = 0; i < 3; i++)
    {
        u32 ra = bp[BP_IND_MTX + 3 * i], rb = bp[BP_IND_MTX + 3 * i + 1], rc = bp[BP_IND_MTX + 3 * i + 2];
        ps->indM[i][0][0] = (s32)(ra << 21) >> 21;
        ps->indM[i][1][0] = (s32)((ra >> 11) << 21) >> 21;
        ps->indM[i][0][1] = (s32)(rb << 21) >> 21;
        ps->indM[i][1][1] = (s32)((rb >> 11) << 21) >> 21;
        ps->indM[i][0][2] = (s32)(rc << 21) >> 21;
        ps->indM[i][1][2] = (s32)((rc >> 11) << 21) >> 21;
        ps->indScale[i] = (s32)(((ra >> 22) & 3) | (((rb >> 22) & 3) << 2) | (((rc >> 22) & 1) << 4)) - 17;
    }
    for (i = 0; i < 8; i++)
    {
        cx_gx_tex_setup(s, i, &ps->tex[i]);
        ps->suS[i] = (float)((bp[BP_SU_SSIZE + 2 * i] & 0xFFFF) + 1);
        ps->suT[i] = (float)((bp[BP_SU_SSIZE + 2 * i + 1] & 0xFFFF) + 1);
    }
    ps->alphaRef0 = bp[BP_ALPHA_COMPARE] & 0xFF;
    ps->alphaRef1 = (bp[BP_ALPHA_COMPARE] >> 8) & 0xFF;
    ps->alphaComp0 = (bp[BP_ALPHA_COMPARE] >> 16) & 7;
    ps->alphaComp1 = (bp[BP_ALPHA_COMPARE] >> 19) & 7;
    ps->alphaLogic = (bp[BP_ALPHA_COMPARE] >> 22) & 3;
    ps->zOn = bp[BP_ZMODE] & 1;
    ps->zFreeze = g_cxGxZFreeze ? (bp[BP_GENMODE] >> 19) & 1 : 0;
    ps->zFunc = (bp[BP_ZMODE] >> 1) & 7;
    ps->zUpdate = (bp[BP_ZMODE] >> 4) & 1;
    ps->zTexOp = (bp[BP_ZTEX2] >> 2) & 3;
    ps->zTexType = bp[BP_ZTEX2] & 3;
    ps->zTexBias = bp[BP_ZTEX1] & 0xFFFFFF;
    if (g_cxGxZTexEarly)
    {
        ps->zEarly = ((bp[BP_PE_CONTROL] >> 6) & 1) && !((bp[BP_GENMODE] >> 19) & 1);
        if (ps->zEarly) ps->zTexOp = 0;
    }
    else ps->zEarly = ps->zTexOp ? 0 : (bp[BP_PE_CONTROL] >> 6) & 1;
    ps->fmt = bp[BP_PE_CONTROL] & 7;
    ps->blend = bp[BP_BLENDMODE];
    ps->dstAlpha = bp[BP_CONSTANT_ALPHA];
    ps->fogType = (bp[BP_FOG_C] >> 21) & 7;
    ps->fogPersp = !((bp[BP_FOG_C] >> 20) & 1);
    ps->fogA = fog_float(bp[BP_FOG_A]);
    ps->fogC = fog_float(bp[BP_FOG_C]);
    ps->fogBMag = bp[BP_FOG_B_MAG] & 0xFFFFFF;
    ps->fogBShift = bp[BP_FOG_B_SHIFT] & 31;
    ps->fogColor[0] = (bp[BP_FOG_COLOR] >> 16) & 0xFF;
    ps->fogColor[1] = (bp[BP_FOG_COLOR] >> 8) & 0xFF;
    ps->fogColor[2] = bp[BP_FOG_COLOR] & 0xFF;
}

static int compare(u32 func, s32 a, s32 b)
{
    switch (func)
    {
    case 0: return 0;
    case 1: return a < b;
    case 2: return a == b;
    case 3: return a <= b;
    case 4: return a > b;
    case 5: return a != b;
    case 6: return a >= b;
    default: return 1;
    }
}

static s32 tev_op(s32 a, s32 b, s32 c, s32 d, u32 bias, u32 sub, u32 scale)
{
    static const s32 biasLut[4] = { 0, 128, -128, 0 }, lsh[4] = { 0, 1, 2, 0 }, rsh[4] = { 0, 0, 0, 1 };
    s32 cc = c + (c >> 7), t = a * (256 - cc) + b * cc;
    t <<= lsh[scale];
    t += scale == 3 ? 0 : sub ? 127 : 128;
    t >>= 8;
    if (sub) t = -t;
    return (((d + biasLut[bias]) << lsh[scale]) + t) >> rsh[scale];
}

static s32 clamp_tev(s32 v, u32 clamp)
{
    if (clamp) return v < 0 ? 0 : v > 255 ? 255 : v;
    return v < -1024 ? -1024 : v > 1023 ? 1023 : v;
}

u32 g_cxGxPixLog = 0xFFFFFFFFu;

static void shade(CxSystem *s, const PixState *ps, u32 idx, u32 z, const s32 ras[2][4], const float uvq[8][6])
{
    CxGx *gx = s->gx;
    s32 reg[4][4], out[4], fuv[8][2], ind[4][3], prev[2] = { 0, 0 }, lastTex[4] = { 0, 0, 0, 0 };
    u32 i, k, pass, keep = 0, dst, rgba, src8[4], dst8[4];
    for (i = 0; i < 4; i++)
        for (k = 0; k < 4; k++) reg[i][k] = gx->tevReg[i][k];
    if (ps->zOn && ps->zEarly && !compare(ps->zFunc, (s32)z, (s32)gx->depth[idx]))
    {
        gx->zFails++;
        return;
    }
    for (k = 0; k < 8; k++)
    {
        fuv[k][0] = k < ps->texgens ? (s32)floorf(uvq[k][0] * ps->suS[k] * 128.0f) : 0;
        fuv[k][1] = k < ps->texgens ? (s32)floorf(uvq[k][1] * ps->suT[k] * 128.0f) : 0;
    }
    for (i = 0; i < ps->indStages; i++)
    {
        u8 t8[4];
        const s32 *c = fuv[ps->indCoord[i]];
        cx_gx_tex_sample(&ps->tex[ps->indMap[i]], (float)(c[0] >> ps->indShiftS[i]) / 128.0f,
                         (float)(c[1] >> ps->indShiftT[i]) / 128.0f, 0.0f, t8);
        ind[i][0] = t8[3];
        ind[i][1] = t8[2];
        ind[i][2] = t8[1];
    }
    for (i = 0; i < ps->stages; i++)
    {
        const Stage *st = &ps->st[i];
        s32 tex[4] = { 0, 0, 0, 0 }, rc[4] = { 0, 0, 0, 0 }, ci[16][3], ai[8], r[4], *sw, coord[2], bump = 0;
        const u8 *swt;
        coord[0] = fuv[st->texcoord][0];
        coord[1] = fuv[st->texcoord][1];
        if (st->indOn)
        {
            static const s32 fmtShift[4] = { 0, 3, 4, 5 }, bumpShift[4] = { 0, 5, 4, 3 };
            static const s32 wrapSize[8] = { 0, 256, 128, 64, 32, 16, -1, -1 };
            s32 crd[3] = { 0, 0, 0 }, tr[2] = { 0, 0 }, w[2];
            if (st->indStage < ps->indStages)
            {
                for (k = 0; k < 3; k++) crd[k] = ind[st->indStage][k] >> fmtShift[st->indFmt];
                if (st->indBump) bump = (ind[st->indStage][st->indBump - 1] << bumpShift[st->indFmt]) & 248;
                for (k = 0; k < 3; k++)
                    if (st->indBias & (1u << k)) crd[k] += st->indFmt == 0 ? -128 : 1;
            }
            if (st->indMtx & 3)
            {
                u32 m = (st->indMtx & 3) - 1;
                s32 sh = ps->indScale[m];
                if (st->indMtx < 4)
                {
                    tr[0] = (ps->indM[m][0][0] * crd[0] + ps->indM[m][0][1] * crd[1] + ps->indM[m][0][2] * crd[2]) >> 3;
                    tr[1] = (ps->indM[m][1][0] * crd[0] + ps->indM[m][1][1] * crd[1] + ps->indM[m][1][2] * crd[2]) >> 3;
                }
                else if (st->indMtx < 8)
                {
                    tr[0] = (coord[0] * crd[0]) >> 8;
                    tr[1] = (coord[1] * crd[0]) >> 8;
                }
                else
                {
                    tr[0] = (coord[0] * crd[1]) >> 8;
                    tr[1] = (coord[1] * crd[1]) >> 8;
                }
                for (k = 0; k < 2; k++) tr[k] = sh >= 0 ? tr[k] << sh : tr[k] >> -sh;
            }
            w[0] = wrapSize[st->indWrapS];
            w[1] = wrapSize[st->indWrapT];
            for (k = 0; k < 2; k++)
            {
                s32 wc = w[k] < 0 ? 0 : w[k] == 0 ? coord[k] : coord[k] & ((w[k] << 7) - 1);
                coord[k] = wc + tr[k] + (st->indAddPrev ? prev[k] : 0);
            }
        }
        prev[0] = coord[0];
        prev[1] = coord[1];
        if (st->texOn)
        {
            u8 t8[4];
            float lod = 0.0f;
            if (st->texcoord < ps->texgens && (ps->tex[st->texmap].minFilter & 3))
            {
                const float *c = uvq[st->texcoord];
                float su = ps->suS[st->texcoord], sv = ps->suT[st->texcoord];
                float lx = (c[2] * su) * (c[2] * su) + (c[3] * sv) * (c[3] * sv);
                float ly = (c[4] * su) * (c[4] * su) + (c[5] * sv) * (c[5] * sv);
                float m = lx > ly ? lx : ly;
                lod = m > 0 ? 0.7213475f * logf(m) : -16.0f;
            }
            cx_gx_tex_sample(&ps->tex[st->texmap], (float)coord[0] / 128.0f, (float)coord[1] / 128.0f, lod, t8);
            swt = ps->swap[st->tswap];
            for (k = 0; k < 4; k++) tex[k] = t8[swt[k]];
            memcpy(lastTex, tex, sizeof(tex));
        }
        if (st->chan < 2)
        {
            swt = ps->swap[st->rswap];
            for (k = 0; k < 4; k++) rc[k] = ras[st->chan][swt[k]];
        }
        else if (st->chan == 5 || st->chan == 6)
        {
            s32 b = st->chan == 6 ? bump | (bump >> 5) : bump;
            rc[0] = rc[1] = rc[2] = rc[3] = b;
        }
        for (k = 0; k < 3; k++)
        {
            ci[0][k] = reg[0][k];
            ci[1][k] = reg[0][3];
            ci[2][k] = reg[1][k];
            ci[3][k] = reg[1][3];
            ci[4][k] = reg[2][k];
            ci[5][k] = reg[2][3];
            ci[6][k] = reg[3][k];
            ci[7][k] = reg[3][3];
            ci[8][k] = tex[k];
            ci[9][k] = tex[3];
            ci[10][k] = rc[k];
            ci[11][k] = rc[3];
            ci[12][k] = 255;
            ci[13][k] = 128;
            ci[14][k] = st->kc[k];
            ci[15][k] = 0;
        }
        ai[0] = reg[0][3];
        ai[1] = reg[1][3];
        ai[2] = reg[2][3];
        ai[3] = reg[3][3];
        ai[4] = tex[3];
        ai[5] = rc[3];
        ai[6] = st->ka;
        ai[7] = 0;
        if (st->cBias != 3)
            for (k = 0; k < 3; k++)
                r[k] = tev_op(ci[st->cA][k] & 255, ci[st->cB][k] & 255, ci[st->cC][k] & 255, ci[st->cD][k], st->cBias,
                              st->cSub, st->cScale);
        else
        {
            u32 mode = (st->cScale << 1) | st->cSub;
            const s32 *a = ci[st->cA], *b = ci[st->cB];
            s32 va = 0, vb = 0;
            int t = 0;
            if (mode < 6)
            {
                if (mode < 2) va = a[0] & 255, vb = b[0] & 255;
                else if (mode < 4) va = ((a[1] & 255) << 8) | (a[0] & 255), vb = ((b[1] & 255) << 8) | (b[0] & 255);
                else
                    va = ((a[2] & 255) << 16) | ((a[1] & 255) << 8) | (a[0] & 255),
                    vb = ((b[2] & 255) << 16) | ((b[1] & 255) << 8) | (b[0] & 255);
                t = (mode & 1) ? va == vb : va > vb;
                for (k = 0; k < 3; k++) r[k] = ci[st->cD][k] + (t ? (ci[st->cC][k] & 255) : 0);
            }
            else
                for (k = 0; k < 3; k++)
                {
                    t = (mode & 1) ? (a[k] & 255) == (b[k] & 255) : (a[k] & 255) > (b[k] & 255);
                    r[k] = ci[st->cD][k] + (t ? (ci[st->cC][k] & 255) : 0);
                }
        }
        if (st->aBias != 3)
            r[3] = tev_op(ai[st->aA] & 255, ai[st->aB] & 255, ai[st->aC] & 255, ai[st->aD], st->aBias, st->aSub,
                          st->aScale);
        else
        {
            u32 mode = (st->aScale << 1) | st->aSub;
            const s32 *ca = ci[st->cA], *cb = ci[st->cB];
            s32 va, vb;
            int t;
            if (mode < 2) va = ca[0] & 255, vb = cb[0] & 255;
            else if (mode < 4) va = ((ca[1] & 255) << 8) | (ca[0] & 255), vb = ((cb[1] & 255) << 8) | (cb[0] & 255);
            else if (mode < 6)
                va = ((ca[2] & 255) << 16) | ((ca[1] & 255) << 8) | (ca[0] & 255),
                vb = ((cb[2] & 255) << 16) | ((cb[1] & 255) << 8) | (cb[0] & 255);
            else va = ai[st->aA] & 255, vb = ai[st->aB] & 255;
            t = (mode & 1) ? va == vb : va > vb;
            r[3] = ai[st->aD] + (t ? (ai[st->aC] & 255) : 0);
        }
        if (idx == g_cxGxPixLog)
            CX_INFO("[pix %u,%u] draw %llu stage %u: coord %u (%.3f, %.3f texels) map %u tex %d %d %d %d ras %d %d %d %d -> %d %d %d %d",
                    idx % CX_EFB_W, idx / CX_EFB_W, (unsigned long long)gx->primitives - 1, i, st->texcoord, coord[0] / 128.0,
                    coord[1] / 128.0, st->texmap, tex[0], tex[1], tex[2], tex[3], rc[0], rc[1], rc[2], rc[3], r[0], r[1], r[2], r[3]);
        sw = reg[st->cDest];
        for (k = 0; k < 3; k++) sw[k] = clamp_tev(r[k], st->cClamp);
        reg[st->aDest][3] = clamp_tev(r[3], st->aClamp);
        if (i == ps->stages - 1)
        {
            for (k = 0; k < 3; k++) out[k] = reg[st->cDest][k] & 255;
            out[3] = reg[st->aDest][3] & 255;
        }
    }
    {
        int p0 = compare(ps->alphaComp0, out[3], (s32)ps->alphaRef0), p1 = compare(ps->alphaComp1, out[3], (s32)ps->alphaRef1);
        switch (ps->alphaLogic)
        {
        case 0: pass = p0 && p1; break;
        case 1: pass = p0 || p1; break;
        case 2: pass = p0 != p1; break;
        default: pass = p0 == p1; break;
        }
    }
    if (ps->zTexOp == 1 || ps->zTexOp == 2)
    {
        u32 zt = ps->zTexType == 0 ? (u32)lastTex[3]
                 : ps->zTexType == 1 ? ((u32)lastTex[3] << 8) | (u32)lastTex[0]
                                     : ((u32)lastTex[0] << 16) | ((u32)lastTex[1] << 8) | (u32)lastTex[2];
        zt += ps->zTexBias;
        if (ps->zTexOp == 1) zt += z;
        z = zt & 0xFFFFFF;
    }
    if (ps->zOn && !ps->zEarly && !compare(ps->zFunc, (s32)z, (s32)gx->depth[idx]))
    {
        gx->zFails++;
        return;
    }
    if (ps->zOn && ps->zUpdate && (pass || ps->zEarly)) gx->depth[idx] = z;
    if (!pass)
    {
        gx->alphaFails++;
        return;
    }
    if (ps->fogType)
    {
        float ze, f;
        u32 fi;
        if (ps->fogPersp)
        {
            s32 denom = (s32)ps->fogBMag - (s32)(z >> ps->fogBShift);
            ze = denom == 0 ? 1e30f : ps->fogA * 16777215.0f / (float)denom;
        }
        else ze = ps->fogA * ((float)z / 16777215.0f);
        ze -= ps->fogC;
        ze = ze < 0 ? 0 : ze > 1 ? 1 : ze;
        switch (ps->fogType)
        {
        case 4: f = 1.0f - powf(2.0f, -8.0f * ze); break;
        case 5: f = 1.0f - powf(2.0f, -8.0f * ze * ze); break;
        case 6: f = powf(2.0f, -8.0f * (1.0f - ze)); break;
        case 7: f = powf(2.0f, -8.0f * (1.0f - ze) * (1.0f - ze)); break;
        default: f = ze; break;
        }
        fi = (u32)(f * 256.0f);
        if (fi > 256) fi = 256;
        for (k = 0; k < 3; k++) out[k] = (s32)(((u32)out[k] * (256 - fi) + ps->fogColor[k] * fi) >> 8);
    }
    dst = gx->color[idx];
    for (k = 0; k < 4; k++)
    {
        src8[k] = (u32)out[k];
        dst8[k] = (dst >> (24 - 8 * k)) & 0xFF;
    }
    if (ps->fmt != 1) dst8[3] = 255;
    if (ps->blend & 1)
    {
        u32 sf = (ps->blend >> 8) & 7, df = (ps->blend >> 5) & 7, res[4];
        for (k = 0; k < 4; k++)
        {
            if ((ps->blend >> 11) & 1)
                res[k] = dst8[k] > src8[k] ? dst8[k] - src8[k] : 0;
            else
            {
                u32 fs, fd, sum;
                switch (sf)
                {
                case 0: fs = 0; break;
                case 1: fs = 255; break;
                case 2: fs = dst8[k]; break;
                case 3: fs = 255 - dst8[k]; break;
                case 4: fs = src8[3]; break;
                case 5: fs = 255 - src8[3]; break;
                case 6: fs = dst8[3]; break;
                default: fs = 255 - dst8[3]; break;
                }
                switch (df)
                {
                case 0: fd = 0; break;
                case 1: fd = 255; break;
                case 2: fd = src8[k]; break;
                case 3: fd = 255 - src8[k]; break;
                case 4: fd = src8[3]; break;
                case 5: fd = 255 - src8[3]; break;
                case 6: fd = dst8[3]; break;
                default: fd = 255 - dst8[3]; break;
                }
                fs += fs >> 7;
                fd += fd >> 7;
                sum = (src8[k] * fs + dst8[k] * fd) >> 8;
                res[k] = sum > 255 ? 255 : sum;
            }
        }
        memcpy(src8, res, sizeof(res));
    }
    else if ((ps->blend >> 1) & 1)
    {
        u32 op = (ps->blend >> 12) & 15;
        for (k = 0; k < 4; k++)
        {
            u32 a = src8[k], b = dst8[k], r;
            switch (op)
            {
            case 0: r = 0; break;
            case 1: r = a & b; break;
            case 2: r = a & ~b; break;
            case 3: r = a; break;
            case 4: r = ~a & b; break;
            case 5: r = b; break;
            case 6: r = a ^ b; break;
            case 7: r = a | b; break;
            case 8: r = ~(a | b); break;
            case 9: r = ~(a ^ b); break;
            case 10: r = ~b; break;
            case 11: r = a | ~b; break;
            case 12: r = ~a; break;
            case 13: r = ~a | b; break;
            case 14: r = ~(a & b); break;
            default: r = 255; break;
            }
            src8[k] = r & 255;
        }
    }
    if ((ps->dstAlpha >> 8) & 1) src8[3] = ps->dstAlpha & 0xFF;
    if (ps->fmt == 1)
        for (k = 0; k < 4; k++) src8[k] = ((src8[k] >> 2) << 2) | (src8[k] >> 6);
    else if (ps->fmt == 2)
    {
        src8[0] = ((src8[0] >> 3) << 3) | (src8[0] >> 5);
        src8[1] = ((src8[1] >> 2) << 2) | (src8[1] >> 6);
        src8[2] = ((src8[2] >> 3) << 3) | (src8[2] >> 5);
    }
    if (ps->fmt != 1) src8[3] = 255;
    rgba = (src8[0] << 24) | (src8[1] << 16) | (src8[2] << 8) | src8[3];
    if (!((ps->blend >> 3) & 1)) keep |= 0xFFFFFF00u;
    if (!((ps->blend >> 4) & 1) && ps->fmt == 1) keep |= 0xFFu;
    gx->color[idx] = (dst & keep) | (rgba & ~keep);
    gx->pixels++;
}

static float min3(float a, float b, float c) { return a < b ? (a < c ? a : c) : (b < c ? b : c); }
static float max3(float a, float b, float c) { return a > b ? (a > c ? a : c) : (b > c ? b : c); }

static float edge(float ax, float ay, float bx, float by, float px, float py)
{
    return (bx - ax) * (py - ay) - (by - ay) * (px - ax);
}

static void tc_at(const Out *a, const Out *b, const Out *c, float wa, float wb, float wc, float l0, float l1, u32 k,
                  float *st)
{
    float l2 = 1.0f - l0 - l1, p0 = l0 * wa, p1 = l1 * wb, p2 = l2 * wc;
    float q = p0 * a->tex[k][2] + p1 * b->tex[k][2] + p2 * c->tex[k][2];
    float iq = q != 0 ? 1.0f / q : 1.0f;
    st[0] = (p0 * a->tex[k][0] + p1 * b->tex[k][0] + p2 * c->tex[k][0]) * iq;
    st[1] = (p0 * a->tex[k][1] + p1 * b->tex[k][1] + p2 * c->tex[k][1]) * iq;
}

int g_cxGxFillRule = 1;
static CX_INLINE int covers(float l, float gx, float gy)
{
    return l > 0 || (l == 0 && (!g_cxGxFillRule || gx > 0 || (gx == 0 && gy > 0)));
}

static void raster_triangle(CxSystem *s, const PixState *ps, const Out *a, const Out *b, const Out *c, int noCull)
{
    CxGx *gx = s->gx;
    const u32 *bp = s->gpu.bpRegs;
    float area, inv, wa, wb, wc, dl0x, dl0y, dl1x, dl1y, dl2x, dl2y;
    s32 minx, miny, maxx, maxy, x, y, sl, st, sr, sb;
    u32 cull = (bp[BP_GENMODE] >> 14) & 3, offx = (bp[BP_SCISSOR_OFFSET] & 0x3FF) * 2;
    u32 offy = ((bp[BP_SCISSOR_OFFSET] >> 10) & 0x3FF) * 2, ntg = ps->texgens, k, ch;
    area = edge(a->sx, a->sy, b->sx, b->sy, c->sx, c->sy);
    if (area == 0) return;
    if (!noCull && (cull == 3 || (cull == 1 && area < 0) || (cull == 2 && area > 0)))
    {
        gx->culled++;
        return;
    }
    gx->triangles++;
    sl = (s32)(bp[BP_SCISSOR_TL] >> 12 & 0x7FF) - (s32)offx;
    st = (s32)(bp[BP_SCISSOR_TL] & 0x7FF) - (s32)offy;
    sr = (s32)(bp[BP_SCISSOR_BR] >> 12 & 0x7FF) - (s32)offx;
    sb = (s32)(bp[BP_SCISSOR_BR] & 0x7FF) - (s32)offy;
    minx = (s32)floorf(min3(a->sx, b->sx, c->sx));
    maxx = (s32)ceilf(max3(a->sx, b->sx, c->sx));
    miny = (s32)floorf(min3(a->sy, b->sy, c->sy));
    maxy = (s32)ceilf(max3(a->sy, b->sy, c->sy));
    if (minx < sl) minx = sl;
    if (miny < st) miny = st;
    if (maxx > sr) maxx = sr;
    if (maxy > sb) maxy = sb;
    if (minx < 0) minx = 0;
    if (miny < 0) miny = 0;
    if (maxx > CX_EFB_W - 1) maxx = CX_EFB_W - 1;
    if (maxy > CX_EFB_H - 1) maxy = CX_EFB_H - 1;
    if (minx > maxx || miny > maxy) gx->emptyBoxes++;
    inv = 1.0f / area;
    dl0x = -(c->sy - b->sy) * inv;
    dl0y = (c->sx - b->sx) * inv;
    dl1x = -(a->sy - c->sy) * inv;
    dl1y = (a->sx - c->sx) * inv;
    dl2x = -(b->sy - a->sy) * inv;
    dl2y = (b->sx - a->sx) * inv;
    wa = 1.0f / a->w;
    wb = 1.0f / b->w;
    wc = 1.0f / c->w;
    for (y = miny; y <= maxy; y++)
        for (x = minx; x <= maxx; x++)
        {
            float px = x + 0.5f, py = y + 0.5f;
            float l0 = edge(b->sx, b->sy, c->sx, c->sy, px, py) * inv;
            float l1 = edge(c->sx, c->sy, a->sx, a->sy, px, py) * inv;
            float l2 = 1.0f - l0 - l1, pw, z, p0, p1, p2, uvq[8][6];
            s32 ras[2][4];
            u32 zi;
            if (!covers(l0, dl0x, dl0y) || !covers(l1, dl1x, dl1y) ||
                !covers(edge(a->sx, a->sy, b->sx, b->sy, px, py) * inv, dl2x, dl2y))
                continue;
            z = ps->zFreeze ? s_zSlope[2] + s_zSlope[0] * px + s_zSlope[1] * py
                            : (float)((double)l0 * a->sz + (double)l1 * b->sz + (1.0 - (double)l0 - (double)l1) * c->sz);
            zi = z < 0 ? 0 : z > 16777215.0f ? 0xFFFFFF : (u32)z;
            pw = 1.0f / (l0 * wa + l1 * wb + l2 * wc);
            p0 = l0 * wa * pw;
            p1 = l1 * wb * pw;
            p2 = l2 * wc * pw;
            for (ch = 0; ch < 2; ch++)
                for (k = 0; k < 4; k++)
                {
                    float v = p0 * a->col[ch][k] + p1 * b->col[ch][k] + p2 * c->col[ch][k];
                    ras[ch][k] = v < 0 ? 0 : v > 255 ? 255 : (s32)(v + 0.5f);
                }
            for (k = 0; k < ntg; k++)
            {
                float q = p0 * a->tex[k][2] + p1 * b->tex[k][2] + p2 * c->tex[k][2];
                float iq = q != 0 ? 1.0f / q : 1.0f;
                uvq[k][0] = (p0 * a->tex[k][0] + p1 * b->tex[k][0] + p2 * c->tex[k][0]) * iq;
                uvq[k][1] = (p0 * a->tex[k][1] + p1 * b->tex[k][1] + p2 * c->tex[k][1]) * iq;
                tc_at(a, b, c, wa, wb, wc, l0 + dl0x, l1 + dl1x, k, &uvq[k][2]);
                tc_at(a, b, c, wa, wb, wc, l0 + dl0y, l1 + dl1y, k, &uvq[k][4]);
                uvq[k][2] -= uvq[k][0];
                uvq[k][3] -= uvq[k][1];
                uvq[k][4] -= uvq[k][0];
                uvq[k][5] -= uvq[k][1];
            }
            shade(s, ps, (u32)y * CX_EFB_W + (u32)x, zi, ras, uvq);
        }
}

static void lerp_out(const Out *a, const Out *b, float t, Out *o)
{
    const float *pa = &a->x, *pb = &b->x;
    float *po = &o->x;
    u32 k, n = (u32)(sizeof(Out) / sizeof(float));
    for (k = 0; k < n; k++) po[k] = pa[k] + (pb[k] - pa[k]) * t;
}

static void draw_triangle(CxSystem *s, const PixState *ps, const Out *a, const Out *b, const Out *c)
{
    Out in[3], poly[4];
    u32 n = 0, k;
    in[0] = *a;
    in[1] = *b;
    in[2] = *c;
    for (k = 0; k < 3; k++)
    {
        const Out *p = &in[k], *q = &in[(k + 1) % 3];
        float dp = p->z + p->w, dq = q->z + q->w;
        if (dp >= 0) poly[n++] = *p;
        if ((dp >= 0) != (dq >= 0)) lerp_out(p, q, dp / (dp - dq), &poly[n++]);
    }
    if (n < 3)
    {
        s->gx->clipped++;
        return;
    }
    for (k = 0; k < n; k++)
    {
        if (poly[k].w <= 0)
        {
            s->gx->behind++;
            return;
        }
        project(s, &poly[k]);
    }
    raster_triangle(s, ps, &poly[0], &poly[1], &poly[2], 0);
    if (n == 4) raster_triangle(s, ps, &poly[0], &poly[2], &poly[3], 0);
}

static int visible(const Out *o) { return o->w > 0 && o->z + o->w >= 0; }

static void draw_line(CxSystem *s, const PixState *ps, const Out *a, const Out *b)
{
    Out q[4];
    float half = (float)(s->gpu.bpRegs[BP_SU_LPSIZE] & 0xFF) / 12.0f, dx, dy;
    if (!visible(a) || !visible(b))
    {
        s->gx->clipped++;
        return;
    }
    q[0] = q[1] = *a;
    q[2] = q[3] = *b;
    project(s, &q[0]);
    project(s, &q[2]);
    q[1] = q[0];
    q[3] = q[2];
    dx = q[2].sx - q[0].sx;
    dy = q[2].sy - q[0].sy;
    if (fabsf(dx) >= fabsf(dy))
    {
        q[0].sy -= half, q[1].sy += half;
        q[2].sy -= half, q[3].sy += half;
    }
    else
    {
        q[0].sx -= half, q[1].sx += half;
        q[2].sx -= half, q[3].sx += half;
    }
    raster_triangle(s, ps, &q[0], &q[2], &q[3], 1);
    raster_triangle(s, ps, &q[0], &q[3], &q[1], 1);
}

static void draw_point(CxSystem *s, const PixState *ps, const Out *a)
{
    Out q[4];
    float half = (float)((s->gpu.bpRegs[BP_SU_LPSIZE] >> 8) & 0xFF) / 12.0f;
    u32 k;
    if (!visible(a))
    {
        s->gx->clipped++;
        return;
    }
    q[0] = *a;
    project(s, &q[0]);
    for (k = 1; k < 4; k++) q[k] = q[0];
    q[0].sx -= half, q[0].sy -= half;
    q[1].sx += half, q[1].sy -= half;
    q[2].sx += half, q[2].sy += half;
    q[3].sx -= half, q[3].sy += half;
    raster_triangle(s, ps, &q[0], &q[1], &q[2], 1);
    raster_triangle(s, ps, &q[0], &q[2], &q[3], 1);
}

void cx_gx_bbox_track(CxSystem *s, u32 cmd, const u8 *data, u32 n)
{
    const u32 *bp = s->gpu.bpRegs;
    u32 vat = cmd & 7, i;
    float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
    s32 offx = (s32)((bp[BP_SCISSOR_OFFSET] & 0x3FF) * 2), offy = (s32)(((bp[BP_SCISSOR_OFFSET] >> 10) & 0x3FF) * 2);
    s32 sx0 = (s32)((bp[BP_SCISSOR_TL] >> 12) & 0x7FF) - offx, sy0 = (s32)(bp[BP_SCISSOR_TL] & 0x7FF) - offy;
    s32 sx1 = (s32)((bp[BP_SCISSOR_BR] >> 12) & 0x7FF) - offx, sy1 = (s32)(bp[BP_SCISSOR_BR] & 0x7FF) - offy;
    s32 l, r, t, b;
    Vtx v;
    Out o;
    if (!n) return;
    for (i = 0; i < n; i++)
    {
        load_vertex(s, vat, &data, &v);
        transform(s, &v, &o);
        if (o.w <= 0) continue;
        project(s, &o);
        if (o.sx < x0) x0 = o.sx;
        if (o.sx > x1) x1 = o.sx;
        if (o.sy < y0) y0 = o.sy;
        if (o.sy > y1) y1 = o.sy;
    }
    if (x0 > x1 || y0 > y1) return;
    l = (s32)ceilf(x0 - 0.5f);
    r = (s32)floorf(x1 - 0.5f);
    t = (s32)ceilf(y0 - 0.5f);
    b = (s32)floorf(y1 - 0.5f);
    if (sx0 < 0) sx0 = 0;
    if (sy0 < 0) sy0 = 0;
    if (sx1 > CX_EFB_W - 1) sx1 = CX_EFB_W - 1;
    if (sy1 > CX_EFB_H - 1) sy1 = CX_EFB_H - 1;
    if (l < sx0) l = sx0;
    if (t < sy0) t = sy0;
    if (r > sx1) r = sx1;
    if (b > sy1) b = sy1;
    if (l > r || t > b) return;
    l &= ~1;
    t &= ~1;
    r |= 1;
    b |= 1;
    if ((u32)l < g_cxBbox[0]) g_cxBbox[0] = (u32)l;
    if ((u32)r > g_cxBbox[1]) g_cxBbox[1] = (u32)r;
    if ((u32)t < g_cxBbox[2]) g_cxBbox[2] = (u32)t;
    if ((u32)b > g_cxBbox[3]) g_cxBbox[3] = (u32)b;
}

int g_cxGxVtxSkip = 1;

static const u8 *skip_vertices(CxSystem *s, u32 vat, const u8 *data, u32 *n)
{
    static u8 *buf;
    static u32 cap;
    const CxGPU *g = &s->gpu;
    u32 lo = g->vcdLo, type = (lo >> 9) & 3, vs, off = 0, i, m, kept = 0;
    if (!g_cxGxVtxSkip || type < 2 || !data) return data;
    vs = vsize(g, vat);
    for (m = 0; m < 9; m++)
        if (lo & (1u << m)) off++;
    for (i = 0; i < *n; i++)
    {
        const u8 *p = data + i * vs + off;
        if (type == 2 ? p[0] == 0xFF : (p[0] == 0xFF && p[1] == 0xFF)) break;
    }
    if (i == *n) return data;
    g_cxGxSeen[0]++;
    if (cap < *n * vs)
    {
        free(buf);
        cap = *n * vs + 4096;
        buf = (u8 *)malloc(cap);
        if (!buf)
        {
            cap = 0;
            return data;
        }
    }
    for (i = 0; i < *n; i++)
    {
        const u8 *v = data + i * vs, *p = v + off;
        if (type == 2 ? p[0] == 0xFF : (p[0] == 0xFF && p[1] == 0xFF)) continue;
        memcpy(buf + kept * vs, v, vs);
        kept++;
    }
    *n = kept;
    return buf;
}

s64 g_cxGxDrawMax = -1;
u64 g_cxGxDrawLogLo = 1, g_cxGxDrawLogHi = 0;

static void draw_log(CxSystem *s, u32 cmd, const u8 *data, u32 n, u64 idx)
{
    const CxGx *gx = s->gx;
    u32 vat = cmd & 7, ch, i, mask = 0;
    const u8 *d = data;
    CX_INFO("[draw %llu] cmd %02X n %u genmode %08X tev %u stages, chans %u", (unsigned long long)idx, cmd, n,
            s->gpu.bpRegs[0], ((s->gpu.bpRegs[0] >> 10) & 15) + 1, gx->xf[0x1009] & 3);
    {
        const u32 *bp = s->gpu.bpRegs;
        CX_INFO("[draw]   ind: cmd0 %06X cmd1 %06X iref %06X mtx0 %06X %06X %06X scale %06X %06X", bp[0x10], bp[0x11], bp[0x27],
                bp[0x06], bp[0x07], bp[0x08], bp[0x25], bp[0x26]);
        for (i = 0; i < ((bp[0] >> 10) & 15) + 1; i++)
            CX_INFO("[draw]   tev stage %u: order %06X colour %06X alpha %06X ksel %06X ind %06X", i, bp[0x28 + i / 2],
                    bp[0xC0 + 2 * i], bp[0xC1 + 2 * i], bp[0xF6 + i / 2], bp[0x10 + i]);
        CX_INFO("[draw]   alpha compare %06X, blend %06X, const alpha %06X, z mode %06X, swap %06X %06X %06X %06X", bp[0xF3], bp[0x41],
                bp[0x42], bp[0x40], bp[0xF6], bp[0xF7], bp[0xF8], bp[0xF9]);
        for (i = 0; i < 3; i++)
            CX_INFO("[draw]   tex %u: mode %06X size %06X image %06X; texgen %08X post %08X", i, bp[0x80 + i], bp[0x88 + i],
                    bp[0x94 + i], gx->xf[0x1040 + i], gx->xf[0x1050 + i]);
        CX_INFO("[draw]   fog %06X %06X blend %06X zmode %06X", bp[0xEE], bp[0xF1], bp[0x41], bp[0x40]);
        for (i = 0; i < 4; i++)
            CX_INFO("[draw]   tev reg %u: %d %d %d %d  konst %u: %d %d %d %d", i, gx->tevReg[i][0], gx->tevReg[i][1], gx->tevReg[i][2],
                    gx->tevReg[i][3], i, gx->tevKonst[i][0], gx->tevKonst[i][1], gx->tevKonst[i][2], gx->tevKonst[i][3]);
    }
    for (ch = 0; ch < 2; ch++)
    {
        u32 cc = gx->xf[XF_COLOR0 + ch], ac = gx->xf[XF_ALPHA0 + ch];
        CX_INFO("[draw]   chan %u: colour ctl %08X alpha ctl %08X material %08X ambient %08X", ch, cc, ac,
                gx->xf[XF_MATERIAL0 + ch], gx->xf[XF_AMBIENT0 + ch]);
        mask |= ((cc >> 2) & 15) | (((cc >> 11) & 15) << 4) | ((ac >> 2) & 15) | (((ac >> 11) & 15) << 4);
    }
    for (i = 0; i < 8; i++)
        if (mask & (1u << i))
        {
            u32 b = XF_LIGHTS + i * 16;
            CX_INFO("[draw]   light %u: colour %08X a %g %g %g k %g %g %g pos %g %g %g dir %g %g %g", i, gx->xf[b + 3],
                    xf_f(gx, b + 4), xf_f(gx, b + 5), xf_f(gx, b + 6), xf_f(gx, b + 7), xf_f(gx, b + 8), xf_f(gx, b + 9),
                    xf_f(gx, b + 10), xf_f(gx, b + 11), xf_f(gx, b + 12), xf_f(gx, b + 13), xf_f(gx, b + 14), xf_f(gx, b + 15));
        }
    for (i = 0; i < n && i < 8; i++)
    {
        Vtx v;
        Out o;
        load_vertex(s, vat, &d, &v);
        s_lightLog = i == 0;
        transform(s, &v, &o);
        s_lightLog = 0;
        CX_INFO("[draw]     clip %g %g %g w %g, tex0 %g %g %g", o.x, o.y, o.z, o.w, o.tex[0][0], o.tex[0][1], o.tex[0][2]);
        {
            u32 info = gx->xf[XF_TEXMTXINFO + 1], post = gx->xf[XF_POSTMTXINFO + 1], b = v.texmtx[1] * 4, pb = 0x500 + (post & 63) * 4;
            CX_INFO("[draw]     tex1: info %08X post %08X dual %u mtx %u: %g %g %g %g / %g %g %g %g / %g %g %g %g", info, post,
                    gx->xf[XF_DUALTEX] & 1, v.texmtx[1], xf_f(gx, b), xf_f(gx, b + 1), xf_f(gx, b + 2), xf_f(gx, b + 3), xf_f(gx, b + 4),
                    xf_f(gx, b + 5), xf_f(gx, b + 6), xf_f(gx, b + 7), xf_f(gx, b + 8), xf_f(gx, b + 9), xf_f(gx, b + 10), xf_f(gx, b + 11));
            CX_INFO("[draw]     post: %g %g %g %g / %g %g %g %g / %g %g %g %g -> s t q %g %g %g", xf_f(gx, pb), xf_f(gx, pb + 1),
                    xf_f(gx, pb + 2), xf_f(gx, pb + 3), xf_f(gx, pb + 4), xf_f(gx, pb + 5), xf_f(gx, pb + 6), xf_f(gx, pb + 7),
                    xf_f(gx, pb + 8), xf_f(gx, pb + 9), xf_f(gx, pb + 10), xf_f(gx, pb + 11), o.tex[1][0], o.tex[1][1], o.tex[1][2]);
        }
        CX_INFO("[draw]   v%u: pnmtx %u pos %g %g %g nrm(%u) %g %g %g col0 %g %g %g %g -> lit0 %g %g %g %g lit1 %g %g %g %g", i,
                v.pnmtx, v.pos[0], v.pos[1], v.pos[2], v.hasNrm, v.nrm[0], v.nrm[1], v.nrm[2], (double)v.col[0][0], (double)v.col[0][1],
                (double)v.col[0][2], (double)v.col[0][3], o.col[0][0], o.col[0][1], o.col[0][2], o.col[0][3], o.col[1][0], o.col[1][1],
                o.col[1][2], o.col[1][3]);
    }
}

void cx_gx_draw(CxSystem *s, u32 cmd, const u8 *data, u32 n)
{
    static Out buf[3];
    static PixState ps;
    Out first, prev, cur;
    Vtx v;
    u32 prim = (cmd >> 3) & 7, vat = cmd & 7, i;
    const u8 *data0;
    data = skip_vertices(s, vat, data, &n);
    data0 = data;
    if (!n) return;
    if (g_cxBboxActive) cx_gx_bbox_track(s, cmd, data, n);
    if (s->gx->primitives >= g_cxGxDrawLogLo && s->gx->primitives <= g_cxGxDrawLogHi) draw_log(s, cmd, data, n, s->gx->primitives);
    if (g_cxGxDrawMax >= 0 && s->gx->primitives >= (u64)g_cxGxDrawMax)
    {
        s->gx->primitives++;
        return;
    }
    s->gx->primitives++;
    pix_setup(s, &ps);
    if (ps.zFreeze)
    {
        s_zfSeen = 1;
        zslope_resolve(s);
    }
    if (prim >= 5) s->gx->lines++;
    for (i = 0; i < n; i++)
    {
        load_vertex(s, vat, &data, &v);
        transform(s, &v, &cur);
        switch (prim)
        {
        case 0: case 1:
            buf[i & 3 ? (i & 3) - 1 : 0] = cur;
            if ((i & 3) == 0) first = cur;
            else if ((i & 3) == 2) draw_triangle(s, &ps, &first, &buf[0], &cur);
            else if ((i & 3) == 3) draw_triangle(s, &ps, &first, &buf[1], &cur);
            break;
        case 2:
            buf[i % 3] = cur;
            if (i % 3 == 2) draw_triangle(s, &ps, &buf[0], &buf[1], &buf[2]);
            break;
        case 3:
            if (i >= 2)
            {
                if (i & 1) draw_triangle(s, &ps, &prev, &buf[1], &cur);
                else draw_triangle(s, &ps, &buf[0], &prev, &cur);
            }
            buf[i & 1] = cur;
            prev = cur;
            break;
        case 4:
            if (i == 0) first = cur;
            else if (i >= 2) draw_triangle(s, &ps, &first, &prev, &cur);
            prev = cur;
            break;
        case 5:
            if (i & 1) draw_line(s, &ps, &prev, &cur);
            prev = cur;
            break;
        case 6:
            if (i) draw_line(s, &ps, &prev, &cur);
            prev = cur;
            break;
        default:
            draw_point(s, &ps, &cur);
            break;
        }
    }
    if (!ps.zFreeze && prim < 5) zslope_update(s, data0, vat, n);
}

static float pow2f(s32 e)
{
    union
    {
        u32 u;
        float f;
    } v;
    v.u = (u32)(e + 127) << 23;
    return v.f;
}

static float s_tev255[2048];
static int s_tev255Ready;
static float tev255(s16 v)
{
    if (!s_tev255Ready)
    {
        s32 k;
        for (k = 0; k < 2048; k++) s_tev255[k] = (float)(k - 1024) / 255.0f;
        s_tev255Ready = 1;
    }
    return s_tev255[(v + 1024) & 2047];
}

static void thp_planes_for(CxSystem *s, const CxGxPipe *p)
{
    u32 tm;
    for (tm = 0; tm < 8; tm++)
        if (p->texUsed & (1u << tm)) cx_thp_need(cx_ram(s, p->tex[tm].addr), (u32)p->tex[tm].width * p->tex[tm].height * 4);
}

void cx_gx_pipe_setup(CxSystem *s, CxGxPipe *p)
{
    const u32 *bp = s->gpu.bpRegs;
    const CxGx *gx = s->gx;
    u32 i, k, stages = ((bp[BP_GENMODE] >> 10) & 15) + 1;
    u32 offx = (bp[BP_SCISSOR_OFFSET] & 0x3FF) * 2, offy = ((bp[BP_SCISSOR_OFFSET] >> 10) & 0x3FF) * 2;
    memset(p, 0, sizeof(*p));
    p->genMode = bp[BP_GENMODE] & 0x7FFFFFu & ~(3u << 14);
    if (!g_cxGxZFreeze) p->genMode &= ~(1u << 19);
    for (i = 0; i < stages; i++)
    {
        u32 order = bp[BP_TREF + i / 2] >> (12 * (i & 1));
        p->tevColor[i] = bp[BP_TEV_COLOR + 2 * i] & 0xFFFFFF;
        p->tevAlpha[i] = bp[BP_TEV_ALPHA + 2 * i] & 0xFFFFFF;
        p->tref[i / 2] |= (order & 0xFFF) << (12 * (i & 1));
        if ((order >> 6) & 1) p->texUsed |= 1u << (order & 7);
        p->tevInd[i] = (bp[BP_TEV_IND + i] & 0x1FFF80) ? bp[BP_TEV_IND + i] & 0x1FFFFF : 0;
    }
    {
        u32 nInd = (bp[BP_GENMODE] >> 16) & 7;
        if (nInd > 4) nInd = 4;
        if (nInd)
        {
            p->indRef = bp[BP_RAS1_IREF] & ((1u << (6 * nInd)) - 1);
            p->indShift = (bp[BP_RAS1_SS0] & 0xFFFF) | ((bp[BP_RAS1_SS0 + 1] & 0xFFFF) << 16);
            for (i = 0; i < nInd; i++) p->texUsed |= 1u << ((p->indRef >> (6 * i)) & 7);
        }
        for (i = 0; i < 3; i++)
        {
            u32 ra = bp[BP_IND_MTX + 3 * i], rb = bp[BP_IND_MTX + 3 * i + 1], rc = bp[BP_IND_MTX + 3 * i + 2];
            s32 sh = (s32)(((ra >> 22) & 3) | (((rb >> 22) & 3) << 2) | (((rc >> 22) & 1) << 4)) - 17;
            float f = pow2f(sh);
            p->indMtx[i][0][0] = (float)((s32)(ra << 21) >> 21) * f / 1024.0f;
            p->indMtx[i][1][0] = (float)((s32)((ra >> 11) << 21) >> 21) * f / 1024.0f;
            p->indMtx[i][0][1] = (float)((s32)(rb << 21) >> 21) * f / 1024.0f;
            p->indMtx[i][1][1] = (float)((s32)((rb >> 11) << 21) >> 21) * f / 1024.0f;
            p->indMtx[i][0][2] = (float)((s32)(rc << 21) >> 21) * f / 1024.0f;
            p->indMtx[i][1][2] = (float)((s32)((rc >> 11) << 21) >> 21) * f / 1024.0f;
            p->indMtx[i][0][3] = f;
            p->indMtx[i][1][3] = 0.0f;
        }
    }
    for (i = 0; i < 8; i++) p->ksel[i] = bp[BP_KSEL + i] & 0xFFFFFF;
    p->alphaFunc = (bp[BP_ALPHA_COMPARE] >> 16) & 0xFF;
    p->fogMode = (bp[BP_FOG_C] >> 20) & 15;
    p->blendMode = bp[BP_BLENDMODE];
    p->pixelFmt = bp[BP_PE_CONTROL] & 7;
    p->efbFmt = (bp[BP_PE_CONTROL] & 7) == 1 || (bp[BP_PE_CONTROL] & 7) == 2 ? bp[BP_PE_CONTROL] & 7 : 0;
    p->dstAlphaOn = 0;
    if (((bp[BP_CONSTANT_ALPHA] >> 8) & 1) && p->pixelFmt == 1)
    {
        u32 bm = p->blendMode, sf = (bm >> 8) & 7, df = (bm >> 5) & 7;
        int readsSrcA = (bm & 1) && !((bm >> 11) & 1) && (sf == 4 || sf == 5 || df == 4 || df == 5);
        if (!readsSrcA) p->dstAlphaOn = 1;
        else if (!(bp[BP_CONSTANT_ALPHA] & 0xFF)) p->dstAlphaOn = 2;
    }
    p->zTex = ((bp[BP_ZTEX2] >> 2) & 3) == 1 || ((bp[BP_ZTEX2] >> 2) & 3) == 2 ? bp[BP_ZTEX2] & 15 : 0;
    if (g_cxGxZTexEarly && ((bp[BP_PE_CONTROL] >> 6) & 1) && !((bp[BP_GENMODE] >> 19) & 1))
        p->zTex = 0;
    for (i = 0; i < 4; i++)
    {
        if ((u32)gx->tevReg[i][0] > 255u || (u32)gx->tevReg[i][1] > 255u || (u32)gx->tevReg[i][2] > 255u) p->genMode |= 1u << (24 + 2 * i);
        if ((u32)gx->tevReg[i][3] > 255u) p->genMode |= 1u << (25 + 2 * i);
    }
    for (i = 0; i <= ((p->genMode >> 10) & 15); i++)
        if (!((p->tevColor[i] >> 19) & 1) || !((p->tevAlpha[i] >> 19) & 1)) p->genMode |= 1u << 23;
    p->psHash = cx_gx_pipe_hash(p);
    for (i = 0; i < 4; i++)
        for (k = 0; k < 4; k++)
        {
            p->tevReg[i][k] = tev255(gx->tevReg[i][k]);
            p->konst[i][k] = tev255(gx->tevKonst[i][k]);
        }
    p->alphaRef[0] = (float)(bp[BP_ALPHA_COMPARE] & 0xFF);
    p->alphaRef[1] = (float)((bp[BP_ALPHA_COMPARE] >> 8) & 0xFF);
    p->fog[0] = fog_float(bp[BP_FOG_A]);
    p->fog[1] = (float)(bp[BP_FOG_B_MAG] & 0xFFFFFF);
    p->fog[2] = 1.0f / (float)(1u << (bp[BP_FOG_B_SHIFT] & 31));
    p->fog[3] = fog_float(bp[BP_FOG_C]);
    p->fogColor[0] = ((bp[BP_FOG_COLOR] >> 16) & 0xFF) / 255.0f;
    p->fogColor[1] = ((bp[BP_FOG_COLOR] >> 8) & 0xFF) / 255.0f;
    p->fogColor[2] = (bp[BP_FOG_COLOR] & 0xFF) / 255.0f;
    p->fogColor[3] = 1.0f;
    p->dstAlpha = (bp[BP_CONSTANT_ALPHA] & 0xFF) / 255.0f;
    p->zTexBias = (float)(bp[BP_ZTEX1] & 0xFFFFFF);
    for (i = 0; i < 8; i++)
    {
        if (p->texUsed & (1u << i)) cx_gx_tex_setup(s, i, &p->tex[i]);
        p->su[i][0] = (float)((bp[BP_SU_SSIZE + 2 * i] & 0xFFFF) + 1);
        p->su[i][1] = (float)((bp[BP_SU_SSIZE + 2 * i + 1] & 0xFFFF) + 1);
    }
    p->cull = (bp[BP_GENMODE] >> 14) & 3;
    p->zMode = bp[BP_ZMODE];
    p->scissor[0] = (s32)(bp[BP_SCISSOR_TL] >> 12 & 0x7FF) - (s32)offx;
    p->scissor[1] = (s32)(bp[BP_SCISSOR_TL] & 0x7FF) - (s32)offy;
    p->scissor[2] = (s32)(bp[BP_SCISSOR_BR] >> 12 & 0x7FF) - (s32)offx;
    p->scissor[3] = (s32)(bp[BP_SCISSOR_BR] & 0x7FF) - (s32)offy;
}

u64 cx_gx_pipe_hash(const CxGxPipe *p)
{
    const u32 *w = &p->genMode;
    u32 n = (u32)(offsetof(CxGxPipe, psKeyEnd) / 4), i;
    u64 h0 = 0xCBF29CE484222325ull, h1 = 0x84222325CBF29CE4ull, h2 = 0x9E3779B97F4A7C15ull, h3 = 0xC2B2AE3D27D4EB4Full;
    const u64 P = 0x100000001B3ull;
    for (i = 0; i + 4 <= n; i += 4)
    {
        h0 = (h0 ^ w[i]) * P;
        h1 = (h1 ^ w[i + 1]) * P;
        h2 = (h2 ^ w[i + 2]) * P;
        h3 = (h3 ^ w[i + 3]) * P;
    }
    for (; i < n; i++) h0 = (h0 ^ w[i]) * P;
    h0 ^= (h1 << 16 | h1 >> 48) ^ (h2 << 32 | h2 >> 32) ^ (h3 << 48 | h3 >> 16);
    h0 ^= h0 >> 29;
    h0 *= 0xBF58476D1CE4E5B9ull;
    return h0 ^ (h0 >> 32);
}

static CxGxVertex *s_hwVtx, *s_hwTri;
static u32 s_hwVtxCap, s_hwTriCap;

static int hw_reserve(CxGxVertex **buf, u32 *cap, u32 n)
{
    if (n <= *cap) return 1;
    {
        u32 c = n < 4096 ? 4096 : n * 2;
        CxGxVertex *b = (CxGxVertex *)realloc(*buf, c * sizeof(CxGxVertex));
        if (!b) return 0;
        *buf = b;
        *cap = c;
    }
    return 1;
}

static void hw_quad(const CxGxVertex *a, const CxGxVertex *b, float halfPx, int point, CxGxVertex *out)
{
    float ax = a->pos[0] / a->pos[3], ay = a->pos[1] / a->pos[3], bx = b->pos[0] / b->pos[3], by = b->pos[1] / b->pos[3];
    float hx = halfPx * (2.0f / CX_EFB_W), hy = halfPx * (2.0f / CX_EFB_H), ox[4], oy[4];
    CxGxVertex q[4];
    u32 k;
    if (point)
    {
        ox[0] = -hx, oy[0] = hy, ox[1] = hx, oy[1] = hy, ox[2] = hx, oy[2] = -hy, ox[3] = -hx, oy[3] = -hy;
        bx = ax, by = ay;
    }
    else if (fabsf((bx - ax) * CX_EFB_W) >= fabsf((by - ay) * CX_EFB_H))
        ox[0] = ox[1] = ox[2] = ox[3] = 0, oy[0] = hy, oy[1] = -hy, oy[2] = hy, oy[3] = -hy;
    else
        oy[0] = oy[1] = oy[2] = oy[3] = 0, ox[0] = -hx, ox[1] = hx, ox[2] = -hx, ox[3] = hx;
    for (k = 0; k < 4; k++)
    {
        int atA = point || k < 2;
        const CxGxVertex *src = atA ? a : b;
        q[k] = *src;
        q[k].pos[0] = (atA ? ax : bx) + ox[k];
        q[k].pos[1] = (atA ? ay : by) + oy[k];
        q[k].pos[2] = src->pos[2] / src->pos[3];
        q[k].depth = src->depth / src->pos[3];
        q[k].pos[3] = 1.0f;
    }
    if (point)
    {
        out[0] = q[0], out[1] = q[1], out[2] = q[2];
        out[3] = q[0], out[4] = q[2], out[5] = q[3];
    }
    else
    {
        out[0] = q[0], out[1] = q[2], out[2] = q[3];
        out[3] = q[0], out[4] = q[3], out[5] = q[1];
    }
}

enum { OP_MTXIDX, OP_POS, OP_NRM, OP_COL, OP_TEX };
struct LoadOp
{
    u8 kind, type, fmt, count;
    u8 array, out;
    u16 size;
    float scale;
};
struct Loader
{
    LoadOp op[24];
    u32 n, stride;
    float init[60];
    float dec[14][2][4];
};

static void set_dec(Loader *l, u32 out, u32 count, float add, float mul)
{
    u32 k;
    for (k = 0; k < count; k++)
    {
        l->dec[(out + k) >> 2][0][(out + k) & 3] = add;
        l->dec[(out + k) >> 2][1][(out + k) & 3] = mul;
    }
}

static float fmt_add(u32 fmt)
{
    switch (fmt)
    {
    case 0: case 2: return -8388608.0f;
    case 1: return -8388736.0f;
    case 3: return -8421376.0f;
    default: return 0.0f;
    }
}

static void build_loader(CxSystem *s, u32 vat, u32 inputs, u32 matA, u32 matB, Loader *l)
{
    const CxGPU *g = &s->gpu;
    u32 lo = g->vcdLo, hi = g->vcdHi, a = g->vat[vat][0], b = g->vat[vat][1], c = g->vat[vat][2], i, o;
    u32 texOut[8], nTex = 0;
    LoadOp *op = l->op;
    memset(l, 0, sizeof(*l));
    for (i = 0; i < 14; i++)
        for (o = 0; o < 4; o++) l->dec[i][1][o] = 1.0f;
    o = 4;
    {
        u32 nrmOut = o, col0Out, col1Out, texIdxOut;
        if (inputs & CX_VS_NRM) o += 4;
        col0Out = o;
        if (inputs & CX_VS_COL0) o += 4;
        col1Out = o;
        if (inputs & CX_VS_COL1) o += 4;
        for (i = 0; i < 8; i++)
            if (inputs & (CX_VS_TEX0 << i))
            {
                texOut[i] = o;
                o += 4;
                nTex++;
            }
        texIdxOut = o;
        if (inputs & CX_VS_TEXIDX) o += 8;
        l->stride = o;
        if (inputs & CX_VS_TEXIDX)
            for (i = 0; i < 8; i++)
                l->init[texIdxOut + i] = (float)(i < 4 ? (matA >> (6 + 6 * i)) & 63 : (matB >> (6 * (i - 4))) & 63);
        if (lo & 1)
        {
            op->kind = OP_MTXIDX;
            op->out = 3;
            set_dec(l, 3, 1, -8388608.0f, 1.0f);
            op++;
        }
        for (i = 0; i < 8; i++)
            if (lo & (2u << i))
            {
                op->kind = OP_MTXIDX;
                op->out = (u8)(texIdxOut + i);
                if (!(inputs & CX_VS_TEXIDX)) op->out = 0xFF;
                else set_dec(l, texIdxOut + i, 1, -8388608.0f, 1.0f);
                op++;
            }
        {
            u32 type = (lo >> 9) & 3, fmt = (a >> 1) & 7;
            if (type)
            {
                op->kind = OP_POS;
                op->type = (u8)type;
                op->fmt = (u8)fmt;
                op->count = (a & 1) ? 3 : 2;
                op->array = 0;
                op->out = 0;
                op->size = (u16)(op->count * s_compBytes[fmt]);
                op->scale = 1.0f / (float)(1u << ((a >> 4) & 31));
                if (fmt < 4) set_dec(l, 0, op->count, fmt_add(fmt), op->scale);
                op++;
            }
        }
        {
            u32 type = (lo >> 11) & 3, fmt = (a >> 10) & 7, nbt = (a >> 9) & 1, idx3 = (a >> 31) & 1;
            if (type)
            {
                op->kind = OP_NRM;
                op->type = (u8)type;
                op->fmt = (u8)fmt;
                op->count = 3;
                op->array = 1;
                op->out = (u8)nrmOut;
                op->size = (u16)((nbt ? 3 : 1) * 3 * s_compBytes[fmt]);
                if (type >= 2 && nbt && idx3) op->size = 0xFFFF;
                op->scale = fmt == 0 ? 1.0f / 128 : fmt == 1 ? 1.0f / 64 : fmt == 2 ? 1.0f / 32768 : fmt == 3 ? 1.0f / 16384 : 1.0f;
                if (fmt < 4) set_dec(l, nrmOut, 3, fmt_add(fmt), op->scale);
                op++;
            }
        }
        for (i = 0; i < 2; i++)
        {
            u32 type = (lo >> (13 + 2 * i)) & 3, fmt = (a >> (14 + 4 * i)) & 7;
            if (type)
            {
                op->kind = OP_COL;
                op->type = (u8)type;
                op->fmt = (u8)fmt;
                op->array = (u8)(2 + i);
                op->out = (u8)(i ? col1Out : col0Out);
                op->size = (u16)s_colorBytes[fmt];
                set_dec(l, op->out, 4, -8388608.0f, 1.0f / 255.0f);
                op++;
            }
        }
    }
    for (i = 0; i < 8; i++)
    {
        u32 type = (hi >> (2 * i)) & 3, elems, fmt, frac;
        switch (i)
        {
        case 0: elems = (a >> 21) & 1; fmt = (a >> 22) & 7; frac = (a >> 25) & 31; break;
        case 1: elems = b & 1; fmt = (b >> 1) & 7; frac = (b >> 4) & 31; break;
        case 2: elems = (b >> 9) & 1; fmt = (b >> 10) & 7; frac = (b >> 13) & 31; break;
        case 3: elems = (b >> 18) & 1; fmt = (b >> 19) & 7; frac = (b >> 22) & 31; break;
        case 4: elems = (b >> 27) & 1; fmt = (b >> 28) & 7; frac = c & 31; break;
        case 5: elems = (c >> 5) & 1; fmt = (c >> 6) & 7; frac = (c >> 9) & 31; break;
        case 6: elems = (c >> 14) & 1; fmt = (c >> 15) & 7; frac = (c >> 18) & 31; break;
        default: elems = (c >> 23) & 1; fmt = (c >> 24) & 7; frac = (c >> 27) & 31; break;
        }
        if (!type) continue;
        op->kind = OP_TEX;
        op->type = (u8)type;
        op->fmt = (u8)fmt;
        op->count = elems ? 2 : 1;
        op->array = (u8)(4 + i);
        op->out = (u8)texOut[i];
        op->size = (u16)(op->count * s_compBytes[fmt]);
        op->scale = 1.0f / (float)(1u << frac);
        if (fmt < 4) set_dec(l, op->out, op->count, fmt_add(fmt), op->scale);
        op++;
    }
    l->n = (u32)(op - l->op);
}

#if defined(_XBOX)
#include <ppcintrinsics.h>
#define CX_PREFETCH(a) __dcbt(0, (void *)(a))
#elif defined(__GNUC__)
#define CX_PREFETCH(a) __builtin_prefetch((const void *)(a))
#else
#define CX_PREFETCH(a) ((void)(a))
#endif
int g_cxGxPrefetch = 0;
static void loader_prefetch(CxSystem *s, const Loader *l, const u8 *p, u32 n)
{
    const u8 *ram = s->bus.ram;
    const u32 *cp = s->gpu.cpRegs;
    u32 v, k, last = 0xFFFFFFFFu;
    for (v = 0; v < n; v++)
        for (k = 0; k < l->n; k++)
        {
            const LoadOp *op = &l->op[k];
            u32 idx, a;
            if (op->kind == OP_MTXIDX)
            {
                p++;
                continue;
            }
            if (op->type == 1)
            {
                p += op->size;
                continue;
            }
            if (op->type == 2) idx = *p++;
            else
            {
                idx = cx_load_be16(p);
                p += 2;
            }
            if (op->size == 0xFFFF) p += op->type == 2 ? 2 : 4;
            a = (cp[0xA0 + op->array] + idx * cp[0xB0 + op->array]) & g_cxRamMask & ~127u;
            if (a != last) CX_PREFETCH(ram + a);
            last = a;
        }
}

static void run_loader(CxSystem *s, const Loader *l, const u8 *p, u32 n, float *outF)
{
    const u8 *ram = s->bus.ram;
    const u32 *cp = s->gpu.cpRegs;
    u32 *out = (u32 *)outF, v, k;
    for (v = 0; v < n; v++, out += l->stride)
    {
        memcpy(out, l->init, l->stride * 4);
        for (k = 0; k < l->n; k++)
        {
            const LoadOp *op = &l->op[k];
            const u8 *q;
            u32 *o;
            if (op->kind == OP_MTXIDX)
            {
                if (op->out != 0xFF) out[op->out] = 0x4B000000u | (*p & 63);
                p++;
                continue;
            }
            if (op->type == 1)
            {
                q = p;
                p += op->size;
            }
            else
            {
                u32 idx;
                if (op->type == 2) idx = *p++;
                else
                {
                    idx = cx_load_be16(p);
                    p += 2;
                }
                if (op->size == 0xFFFF) p += op->type == 2 ? 2 : 4;
                q = ram + ((cp[0xA0 + op->array] + idx * cp[0xB0 + op->array]) & g_cxRamMask);
            }
            o = out + op->out;
            if (op->kind == OP_COL)
            {
                u8 c4[4];
                read_color(q, op->fmt, c4);
                o[0] = 0x4B000000u | c4[0];
                o[1] = 0x4B000000u | c4[1];
                o[2] = 0x4B000000u | c4[2];
                o[3] = 0x4B000000u | c4[3];
                continue;
            }
            switch (op->fmt)
            {
            case 0:
                o[0] = 0x4B000000u | q[0];
                if (op->count > 1) o[1] = 0x4B000000u | q[1];
                if (op->count > 2) o[2] = 0x4B000000u | q[2];
                break;
            case 1:
                o[0] = 0x4B000000u | (u8)(q[0] ^ 0x80);
                if (op->count > 1) o[1] = 0x4B000000u | (u8)(q[1] ^ 0x80);
                if (op->count > 2) o[2] = 0x4B000000u | (u8)(q[2] ^ 0x80);
                break;
            case 2:
                o[0] = 0x4B000000u | cx_load_be16(q);
                if (op->count > 1) o[1] = 0x4B000000u | cx_load_be16(q + 2);
                if (op->count > 2) o[2] = 0x4B000000u | cx_load_be16(q + 4);
                break;
            case 3:
                o[0] = 0x4B000000u | (cx_load_be16(q) ^ 0x8000u);
                if (op->count > 1) o[1] = 0x4B000000u | (cx_load_be16(q + 2) ^ 0x8000u);
                if (op->count > 2) o[2] = 0x4B000000u | (cx_load_be16(q + 4) ^ 0x8000u);
                break;
            default:
                o[0] = cx_load_be32(q);
                if (op->count > 1) o[1] = cx_load_be32(q + 4);
                if (op->count > 2) o[2] = cx_load_be32(q + 8);
                break;
            }
        }
    }
}

typedef void (*VtxFn)(const u8 *src, u32 n, u32 *out, const u8 *ram, const u32 *cp);

struct VtxJitEntry
{
    u64 hash;
    VtxFn fn;
};

static struct
{
    u8 *mem;
    u32 size, used;
    void (*flush)(void *addr, u32 len);
    VtxJitEntry cache[256];
    u32 count;
    int check;
    u64 checked, mismatches;
} s_vtx;
void (*g_cxGxVtxLock)(void);
void (*g_cxGxVtxUnlock)(void);
int g_cxGxVtxNoReset;
static u32 s_vtxGen;

void cx_gx_vtxjit_init(void *mem, u32 size, void (*flush)(void *addr, u32 len), int check)
{
    s_vtx.mem = (u8 *)mem;
    s_vtx.size = size;
    s_vtx.used = 0;
    s_vtx.flush = flush;
    s_vtx.count = 0;
    s_vtxGen++;
    s_vtx.check = check;
}

void cx_gx_vtxjit_stats(u64 *checked, u64 *mismatches)
{
    *checked = s_vtx.checked;
    *mismatches = s_vtx.mismatches;
}

static u64 loader_hash(const Loader *l)
{
    const u8 *b = (const u8 *)l;
    u64 h = 0xCBF29CE484222325ull;
    u32 i, len = (u32)offsetof(Loader, dec);
    for (i = 0; i < len; i++)
    {
        h ^= b[i];
        h *= 0x100000001B3ull;
    }
    return h;
}

static void vj_store_int(CxPpcCode *c, u32 reg, u32 w)
{
    ppc_oris(c, reg, reg, 0x4B00);
    ppc_stw(c, reg, (s32)(4 * w), 5);
}

static void vj_li32(CxPpcCode *c, u32 rt, u32 v)
{
    if ((s32)v >= -32768 && (s32)v < 32768) ppc_li(c, rt, (s32)v);
    else
    {
        ppc_lis(c, rt, (s32)(s16)(v >> 16));
        if (v & 0xFFFF) ppc_ori(c, rt, rt, v & 0xFFFF);
    }
}

static void vj_color(CxPpcCode *c, u32 fmt, u32 base, s32 d, u32 out)
{
    switch (fmt)
    {
    case 0:
        ppc_lhz(c, 12, d, base);
        ppc_rlwinm(c, 10, 12, 32 - 8, 24, 28);
        ppc_rlwinm(c, 11, 12, 32 - 13, 29, 31);
        ppc_or(c, 10, 10, 11);
        vj_store_int(c, 10, out);
        ppc_rlwinm(c, 10, 12, 32 - 3, 24, 29);
        ppc_rlwinm(c, 11, 12, 32 - 9, 30, 31);
        ppc_or(c, 10, 10, 11);
        vj_store_int(c, 10, out + 1);
        ppc_rlwinm(c, 10, 12, 3, 24, 28);
        ppc_rlwinm(c, 11, 12, 32 - 2, 29, 31);
        ppc_or(c, 10, 10, 11);
        vj_store_int(c, 10, out + 2);
        ppc_li(c, 10, 255);
        vj_store_int(c, 10, out + 3);
        break;
    case 1: case 2:
    {
        u32 k;
        for (k = 0; k < 3; k++)
        {
            ppc_lbz(c, 10, d + (s32)k, base);
            vj_store_int(c, 10, out + k);
        }
        ppc_li(c, 10, 255);
        vj_store_int(c, 10, out + 3);
        break;
    }
    case 3:
    {
        u32 k;
        for (k = 0; k < 2; k++)
        {
            ppc_lbz(c, 12, d + (s32)k, base);
            ppc_rlwinm(c, 10, 12, 32 - 4, 28, 31);
            ppc_mulli(c, 10, 10, 17);
            vj_store_int(c, 10, out + 2 * k);
            ppc_rlwinm(c, 10, 12, 0, 28, 31);
            ppc_mulli(c, 10, 10, 17);
            vj_store_int(c, 10, out + 2 * k + 1);
        }
        break;
    }
    case 4:
        ppc_lbz(c, 12, d, base);
        ppc_lbz(c, 11, d + 1, base);
        ppc_rlwinm(c, 12, 12, 8, 0, 23);
        ppc_or(c, 12, 12, 11);
        ppc_lbz(c, 11, d + 2, base);
        ppc_rlwinm(c, 12, 12, 8, 0, 23);
        ppc_or(c, 12, 12, 11);
        ppc_rlwinm(c, 10, 12, 32 - 16, 24, 29);
        ppc_rlwinm(c, 11, 12, 32 - 22, 30, 31);
        ppc_or(c, 10, 10, 11);
        vj_store_int(c, 10, out);
        ppc_rlwinm(c, 10, 12, 32 - 10, 24, 29);
        ppc_rlwinm(c, 11, 12, 32 - 16, 30, 31);
        ppc_or(c, 10, 10, 11);
        vj_store_int(c, 10, out + 1);
        ppc_rlwinm(c, 10, 12, 32 - 4, 24, 29);
        ppc_rlwinm(c, 11, 12, 32 - 10, 30, 31);
        ppc_or(c, 10, 10, 11);
        vj_store_int(c, 10, out + 2);
        ppc_rlwinm(c, 10, 12, 2, 24, 29);
        ppc_rlwinm(c, 11, 12, 32 - 4, 30, 31);
        ppc_or(c, 10, 10, 11);
        vj_store_int(c, 10, out + 3);
        break;
    default:
    {
        u32 k;
        for (k = 0; k < 4; k++)
        {
            ppc_lbz(c, 10, d + (s32)k, base);
            vj_store_int(c, 10, out + k);
        }
        break;
    }
    }
}

static VtxFn vj_finish(CxPpcCode *c)
{
    VtxFn fn;
    if (c->overflow) return 0;
#if defined(__powerpc64__) && !defined(_XBOX)
    {
        u64 *desc;
        u32 at = (c->pos * 4 + 7) & ~7u;
        desc = (u64 *)((u8 *)c->buf + at);
        desc[0] = (u64)(uintptr_t)c->buf;
        desc[1] = 0;
        desc[2] = 0;
        if (s_vtx.flush) s_vtx.flush(c->buf, c->pos * 4);
        s_vtx.used += (at + 24 + 63) & ~63u;
        memcpy(&fn, &desc, sizeof(fn));
        return fn;
    }
#else
    if (s_vtx.flush) s_vtx.flush(c->buf, c->pos * 4);
    s_vtx.used += (c->pos * 4 + 63) & ~63u;
    {
        void *p = c->buf;
        memcpy(&fn, &p, sizeof(fn));
    }
    return fn;
#endif
}

enum { VJ_FRAME = 128 };

static int vj_mask_mb(void) { return g_cxWii ? 3 : 7; }

static VtxFn vj_compile(const Loader *l)
{
    CxPpcCode cc, *c = &cc;
    u8 written[64];
    u32 k, i, o = 0, loop, arr[4], nArr = 0, constVal[2], nConst = 0;
    if (!s_vtx.mem || l->stride > 60) return 0;
    if (s_vtx.used + 8192 > s_vtx.size)
    {
        if (g_cxGxVtxNoReset) return 0;
        s_vtx.used = 0;
        s_vtx.count = 0;
        s_vtxGen++;
    s_vtxGen++;
    }
    c->buf = (u32 *)(s_vtx.mem + s_vtx.used);
    c->pos = 0;
    c->cap = 8192 / 4 - 8;
    c->overflow = 0;
    memset(written, 0, sizeof(written));
    for (k = 0; k < l->n; k++)
    {
        const LoadOp *op = &l->op[k];
        u32 cnt = op->kind == OP_MTXIDX ? 1 : op->kind == OP_COL ? 4 : op->count;
        if (op->kind == OP_MTXIDX && op->out == 0xFF) continue;
        for (i = 0; i < cnt && op->out + i < 64; i++) written[op->out + i] = 1;
    }
    {
        u32 cv[2] = { 0, 0 }, cn[2] = { 0, 0 }, a;
        for (i = 0; i < l->stride; i++)
            if (!written[i])
            {
                u32 v;
                memcpy(&v, &l->init[i], 4);
                for (a = 0; a < nConst && cv[a] != v; a++) {}
                if (a < nConst) cn[a]++;
                else if (nConst < 2)
                {
                    cv[nConst] = v;
                    cn[nConst++] = 1;
                }
            }
        memcpy(constVal, cv, sizeof(cv));
        for (k = 0; k < l->n; k++)
        {
            const LoadOp *op = &l->op[k];
            if (op->kind == OP_MTXIDX || op->type == 1) continue;
            for (a = 0; a < nArr && arr[a] != op->array; a++) {}
            if (a == nArr && nArr < 4) arr[nArr++] = op->array;
        }
#if defined(_XBOX)
        ppc_stwu(c, 1, -VJ_FRAME, 1);
#else
        ppc_stdu(c, 1, -VJ_FRAME, 1);
#endif
        for (a = 0; a < 10; a++) ppc_std(c, 14 + a, 48 + 8 * (s32)a, 1);
        for (a = 0; a < nArr; a++)
        {
            ppc_lwz(c, 14 + 2 * a, (s32)(4 * (0xA0 + arr[a])), 7);
            ppc_rlwinm(c, 14 + 2 * a, 14 + 2 * a, 0, vj_mask_mb(), 31);
            ppc_add(c, 14 + 2 * a, 14 + 2 * a, 6);
            ppc_lwz(c, 15 + 2 * a, (s32)(4 * (0xB0 + arr[a])), 7);
        }
        for (a = 0; a < nConst; a++) vj_li32(c, 22 + a, cv[a]);
    }
    ppc_mtctr(c, 4);
    loop = c->pos;
    for (i = 0; i < l->stride; i++)
        if (!written[i])
        {
            u32 v, a;
            memcpy(&v, &l->init[i], 4);
            for (a = 0; a < nConst && constVal[a] != v; a++) {}
            if (a < nConst) ppc_stw(c, 22 + a, (s32)(4 * i), 5);
            else
            {
                vj_li32(c, 10, v);
                ppc_stw(c, 10, (s32)(4 * i), 5);
            }
        }
    for (k = 0; k < l->n; k++)
    {
        const LoadOp *op = &l->op[k];
        u32 base, f;
        s32 d;
        if (op->kind == OP_MTXIDX)
        {
            if (op->out != 0xFF)
            {
                ppc_lbz(c, 10, (s32)o, 3);
                ppc_rlwinm(c, 10, 10, 0, 26, 31);
                vj_store_int(c, 10, op->out);
            }
            o++;
            continue;
        }
        if (op->type == 1)
        {
            base = 3;
            d = (s32)o;
            o += op->size;
        }
        else
        {
            if (op->type == 2)
            {
                ppc_lbz(c, 8, (s32)o, 3);
                o++;
            }
            else
            {
                ppc_lhz(c, 8, (s32)o, 3);
                o += 2;
            }
            if (op->size == 0xFFFF) o += op->type == 2 ? 2 : 4;
            {
                u32 a;
                for (a = 0; a < nArr && arr[a] != op->array; a++) {}
                if (a < nArr)
                {
                    ppc_mullw(c, 8, 8, 15 + 2 * a);
                    ppc_add(c, 8, 8, 14 + 2 * a);
                }
                else
                {
                    ppc_lwz(c, 9, (s32)(4 * (0xB0 + op->array)), 7);
                    ppc_mullw(c, 8, 8, 9);
                    ppc_lwz(c, 9, (s32)(4 * (0xA0 + op->array)), 7);
                    ppc_add(c, 8, 8, 9);
                    ppc_rlwinm(c, 8, 8, 0, vj_mask_mb(), 31);
                    ppc_add(c, 8, 8, 6);
                }
            }
            base = 8;
            d = 0;
        }
        if (op->kind == OP_COL)
        {
            vj_color(c, op->fmt, base, d, op->out);
            continue;
        }
        f = op->fmt;
        for (i = 0; i < op->count; i++)
        {
            switch (f)
            {
            case 0:
                ppc_lbz(c, 10, d + (s32)i, base);
                vj_store_int(c, 10, op->out + i);
                break;
            case 1:
                ppc_lbz(c, 10, d + (s32)i, base);
                ppc_xori(c, 10, 10, 0x80);
                vj_store_int(c, 10, op->out + i);
                break;
            case 2:
                ppc_lhz(c, 10, d + 2 * (s32)i, base);
                vj_store_int(c, 10, op->out + i);
                break;
            case 3:
                ppc_lhz(c, 10, d + 2 * (s32)i, base);
                ppc_xori(c, 10, 10, 0x8000);
                vj_store_int(c, 10, op->out + i);
                break;
            default:
                ppc_lwz(c, 10, d + 4 * (s32)i, base);
                ppc_stw(c, 10, (s32)(4 * (op->out + i)), 5);
                break;
            }
        }
    }
    ppc_addi(c, 3, 3, (s32)o);
    ppc_addi(c, 5, 5, (s32)(4 * l->stride));
    ppc_put(c, 0x42000000u | ((u32)((s32)(loop - c->pos) * 4) & 0xFFFCu));
    {
        u32 a;
        for (a = 0; a < 10; a++) ppc_ld(c, 14 + a, 48 + 8 * (s32)a, 1);
        ppc_addi(c, 1, 1, VJ_FRAME);
    }
    ppc_blr(c);
    return vj_finish(c);
}

int g_cxGxVtxJit2 = 1;

struct VjItem
{
    u8 conv;
    u8 base;
    u8 out;
    s16 d;
};

static void vj_wave(CxPpcCode *c, const VjItem *it, u32 n)
{
    static const u8 pool[7] = { 0, 4, 8, 9, 10, 11, 12 };
    u32 j;
    for (j = 0; j < n; j++)
    {
        u32 r = pool[j];
        switch (it[j].conv)
        {
        case 0: case 1: case 5: ppc_lbz(c, r, it[j].d, it[j].base); break;
        case 2: case 3: ppc_lhz(c, r, it[j].d, it[j].base); break;
        default: ppc_lwz(c, r, it[j].d, it[j].base); break;
        }
    }
    for (j = 0; j < n; j++)
    {
        u32 r = pool[j];
        if (it[j].conv == 1) ppc_xori(c, r, r, 0x80);
        else if (it[j].conv == 3) ppc_xori(c, r, r, 0x8000);
        else if (it[j].conv == 5) ppc_rlwinm(c, r, r, 0, 26, 31);
    }
    for (j = 0; j < n; j++)
        if (it[j].conv != 4) ppc_oris(c, pool[j], pool[j], 0x4B00);
    for (j = 0; j < n; j++) ppc_stw(c, pool[j], (s32)(4 * it[j].out), 5);
}

static void vj_consts(CxPpcCode *c, const Loader *l, const u8 *written, const u32 *constVal, u32 nConst)
{
    u32 i, a;
    for (i = 0; i < l->stride; i++)
        if (!written[i])
        {
            u32 v;
            memcpy(&v, &l->init[i], 4);
            for (a = 0; a < nConst && constVal[a] != v; a++) {}
            if (a < nConst) ppc_stw(c, 22 + a, (s32)(4 * i), 5);
            else
            {
                vj_li32(c, 10, v);
                ppc_stw(c, 10, (s32)(4 * i), 5);
            }
        }
}

static VtxFn vj_compile2(const Loader *l)
{
    CxPpcCode cc, *c = &cc;
    u8 written[64], opAt[24], reg[24];
    u32 k, i, o = 0, loop, arr[4], nArr = 0, constVal[2], nConst = 0, maxReg = 23, frame, a;
    VjItem it[7];
    u32 nIt = 0;
    if (!s_vtx.mem || l->stride > 60 || l->n > 24) return 0;
    if (s_vtx.used + 8192 > s_vtx.size)
    {
        if (g_cxGxVtxNoReset) return 0;
        s_vtx.used = 0;
        s_vtx.count = 0;
        s_vtxGen++;
    s_vtxGen++;
    }
    c->buf = (u32 *)(s_vtx.mem + s_vtx.used);
    c->pos = 0;
    c->cap = 8192 / 4 - 8;
    c->overflow = 0;
    memset(written, 0, sizeof(written));
    memset(reg, 0, sizeof(reg));
    for (k = 0; k < l->n; k++)
    {
        const LoadOp *op = &l->op[k];
        u32 cnt = op->kind == OP_MTXIDX ? 1 : op->kind == OP_COL ? 4 : op->count;
        opAt[k] = (u8)o;
        if (op->kind == OP_MTXIDX) o++;
        else if (op->type == 1) o += op->size;
        else
        {
            o += op->type == 2 ? 1 : 2;
            if (op->size == 0xFFFF) o += op->type == 2 ? 2 : 4;
        }
        if (op->kind == OP_MTXIDX && op->out == 0xFF) continue;
        for (i = 0; i < cnt && op->out + i < 64; i++) written[op->out + i] = 1;
    }
    {
        u32 cv[2] = { 0, 0 }, cn[2] = { 0, 0 }, nIdx = 0;
        for (i = 0; i < l->stride; i++)
            if (!written[i])
            {
                u32 v;
                memcpy(&v, &l->init[i], 4);
                for (a = 0; a < nConst && cv[a] != v; a++) {}
                if (a < nConst) cn[a]++;
                else if (nConst < 2)
                {
                    cv[nConst] = v;
                    cn[nConst++] = 1;
                }
            }
        memcpy(constVal, cv, sizeof(cv));
        for (k = 0; k < l->n; k++)
        {
            const LoadOp *op = &l->op[k];
            if (op->kind == OP_MTXIDX || op->type == 1) continue;
            nIdx++;
            for (a = 0; a < nArr && arr[a] != op->array; a++) {}
            if (a == nArr && nArr < 4) arr[nArr++] = op->array;
        }
        if (nIdx) maxReg = 23 + (nIdx < 8 ? nIdx : 8);
        frame = (48 + 8 * (maxReg - 13) + 15) & ~15u;
#if defined(_XBOX)
        ppc_stwu(c, 1, -(s32)frame, 1);
#else
        ppc_stdu(c, 1, -(s32)frame, 1);
#endif
        for (a = 14; a <= maxReg; a++) ppc_std(c, a, 48 + 8 * (s32)(a - 14), 1);
        for (a = 0; a < nArr; a++)
        {
            ppc_lwz(c, 14 + 2 * a, (s32)(4 * (0xA0 + arr[a])), 7);
            ppc_lwz(c, 15 + 2 * a, (s32)(4 * (0xB0 + arr[a])), 7);
        }
        for (a = 0; a < nArr; a++)
        {
            ppc_rlwinm(c, 14 + 2 * a, 14 + 2 * a, 0, vj_mask_mb(), 31);
            ppc_add(c, 14 + 2 * a, 14 + 2 * a, 6);
        }
        for (a = 0; a < nConst; a++) vj_li32(c, 22 + a, cv[a]);
    }
    ppc_mtctr(c, 4);
    loop = c->pos;
    k = 0;
    while (k < l->n)
    {
        u32 k0 = k, k1, nI = 0;
        for (k1 = k0; k1 < l->n; k1++)
        {
            const LoadOp *op = &l->op[k1];
            if (op->kind != OP_MTXIDX && op->type != 1)
            {
                if (nI == 8) break;
                reg[k1] = (u8)(24 + nI++);
            }
        }
        for (k = k0; k < k1; k++)
        {
            const LoadOp *op = &l->op[k];
            if (op->kind == OP_MTXIDX || op->type == 1) continue;
            if (op->type == 2) ppc_lbz(c, reg[k], opAt[k], 3);
            else ppc_lhz(c, reg[k], opAt[k], 3);
        }
        if (k0 == 0) vj_consts(c, l, written, constVal, nConst);
        for (k = k0; k < k1; k++)
        {
            const LoadOp *op = &l->op[k];
            if (op->kind == OP_MTXIDX || op->type == 1) continue;
            for (a = 0; a < nArr && arr[a] != op->array; a++) {}
            if (a < nArr) ppc_mullw(c, reg[k], reg[k], 15 + 2 * a);
            else
            {
                ppc_lwz(c, 9, (s32)(4 * (0xB0 + op->array)), 7);
                ppc_mullw(c, reg[k], reg[k], 9);
                ppc_lwz(c, 9, (s32)(4 * (0xA0 + op->array)), 7);
                ppc_add(c, reg[k], reg[k], 9);
                ppc_rlwinm(c, reg[k], reg[k], 0, vj_mask_mb(), 31);
                ppc_add(c, reg[k], reg[k], 6);
            }
        }
        for (k = k0; k < k1; k++)
        {
            const LoadOp *op = &l->op[k];
            if (op->kind == OP_MTXIDX || op->type == 1) continue;
            for (a = 0; a < nArr && arr[a] != op->array; a++) {}
            if (a < nArr) ppc_add(c, reg[k], reg[k], 14 + 2 * a);
        }
        for (k = k0; k < k1; k++)
        {
            const LoadOp *op = &l->op[k];
            int direct = op->kind == OP_MTXIDX || op->type == 1;
            u32 base = direct ? 3 : reg[k];
            s32 d = direct ? opAt[k] : 0;
            if (op->kind == OP_MTXIDX)
            {
                if (op->out == 0xFF) continue;
                it[nIt].conv = 5, it[nIt].base = 3, it[nIt].d = (s16)opAt[k], it[nIt].out = op->out;
                if (++nIt == 7) vj_wave(c, it, nIt), nIt = 0;
                continue;
            }
            if (op->kind == OP_COL)
            {
                if (nIt) vj_wave(c, it, nIt), nIt = 0;
                vj_color(c, op->fmt, base, d, op->out);
                continue;
            }
            for (i = 0; i < op->count; i++)
            {
                u32 f = op->fmt > 4 ? 4 : op->fmt;
                it[nIt].conv = (u8)f;
                it[nIt].base = (u8)base;
                it[nIt].d = (s16)(d + (s32)i * (f < 2 ? 1 : f < 4 ? 2 : 4));
                it[nIt].out = (u8)(op->out + i);
                if (++nIt == 7) vj_wave(c, it, nIt), nIt = 0;
            }
        }
        if (nIt) vj_wave(c, it, nIt), nIt = 0;
        k = k1;
    }
    if (!l->n) vj_consts(c, l, written, constVal, nConst);
    ppc_addi(c, 3, 3, (s32)o);
    ppc_addi(c, 5, 5, (s32)(4 * l->stride));
    ppc_put(c, 0x42000000u | ((u32)((s32)(loop - c->pos) * 4) & 0xFFFCu));
    for (a = 14; a <= maxReg; a++) ppc_ld(c, a, 48 + 8 * (s32)(a - 14), 1);
    ppc_addi(c, 1, 1, (s32)frame);
    ppc_blr(c);
    return vj_finish(c);
}

int g_cxGxVtxDump;
static VtxFn vj_get_locked(const Loader *l);
static VtxFn vj_get(const Loader *l)
{
    VtxFn fn;
    if (!g_cxGxVtxLock) return vj_get_locked(l);
    g_cxGxVtxLock();
    fn = vj_get_locked(l);
    g_cxGxVtxUnlock();
    return fn;
}

static VtxFn vj_get_locked(const Loader *l)
{
    u64 h;
    u32 i;
    VtxFn fn;
    if (!s_vtx.mem) return 0;
    h = loader_hash(l);
    for (i = 0; i < s_vtx.count; i++)
        if (s_vtx.cache[i].hash == h) return s_vtx.cache[i].fn;
    fn = g_cxGxVtxJit2 ? vj_compile2(l) : vj_compile(l);
    if (g_cxGxVtxDump > 0)
    {
        char line[512];
        int at = 0;
        g_cxGxVtxDump--;
        at += sprintf(line + at, "[vtxjit] loader %016llX stride %u:", (unsigned long long)h, l->stride);
        for (i = 0; i < l->n && at < 440; i++)
            at += sprintf(line + at, " [k%u t%u f%u c%u s%u o%u a%u]", l->op[i].kind, l->op[i].type, l->op[i].fmt, l->op[i].count,
                          l->op[i].size, l->op[i].out, l->op[i].array);
        CX_INFO("%s", line);
    }
#if !defined(_XBOX)
    if (getenv("CX_VTX_DUMP"))
    {
        u32 k;
        printf("[vtxjit] loader %016llX stride %u:", (unsigned long long)h, l->stride);
        for (k = 0; k < l->n; k++)
            printf(" [kind %u type %u fmt %u count %u size %u out %u arr %u]", l->op[k].kind, l->op[k].type, l->op[k].fmt,
                   l->op[k].count, l->op[k].size, l->op[k].out, l->op[k].array);
        printf("\n");
    }
#endif
    if (!fn) return 0;
    if (s_vtx.count == 256) s_vtx.count = 0, s_vtxGen++;
    s_vtx.cache[s_vtx.count].hash = h;
    s_vtx.cache[s_vtx.count].fn = fn;
    s_vtx.count++;
    return fn;
}

int g_cxGxDrawTiming;
int g_cxGxWidescreen;
volatile u32 g_cxTexWriteGen;
int g_cxGxQuadsVs = 3;
#define DCLK (g_cxGxDrawTiming ? s->gpu.clock : (u64 (*)(void))0)
u64 g_cxGxTicks[8];
u64 g_cxGxSeen[8];
u64 g_cxGxCapFail[8];
int g_cxDlcMixed = 1;
int g_cxGxInList;
int g_cxGxLoadScratch;
int g_cxGxVCache;
u64 g_cxGxVCacheHits, g_cxGxVCacheMisses;

enum { VC_SLOTS = 65536, VC_BYTES = 48u << 20 };
struct VcEntry { u64 key; u32 n, words; float *v; };
static VcEntry *s_vc;
static float *s_vcArena;
static u32 s_vcUsed;

static u64 vc_key(CxSystem *s, const u8 *data, u32 n, u32 rawSize, u32 vat, u32 inputs)
{
    u64 h = 1469598103934665603ull;
    u32 k, w[8];
    const u32 *cp = s->gpu.cpRegs;
#define VC_MIX(x) (h = (h ^ (u64)(x)) * 1099511628211ull)
    VC_MIX(s->gpu.vcdLo); VC_MIX(s->gpu.vcdHi); VC_MIX(s->gpu.vat[vat][0]); VC_MIX(s->gpu.vat[vat][1]);
    VC_MIX(s->gpu.vat[vat][2]); VC_MIX(inputs); VC_MIX(n); VC_MIX(vat);
    for (k = 0; k < 12; k++) VC_MIX(cp[0xA0 + k]);
    if (rawSize >= 32)
    {
        memcpy(w, data, 16);
        memcpy(w + 4, data + rawSize - 16, 16);
        for (k = 0; k < 8; k++) VC_MIX(w[k]);
    }
    else
        for (k = 0; k < rawSize; k++) VC_MIX(data[k]);
#undef VC_MIX
    return h | 1;
}

static const float *vcache_find(u64 key, u32 n, u32 words, int *store)
{
    VcEntry *e;
    *store = 0;
    if (!s_vc)
    {
        s_vc = (VcEntry *)calloc(VC_SLOTS, sizeof(VcEntry));
        s_vcArena = (float *)malloc(VC_BYTES);
        if (!s_vc || !s_vcArena) { free(s_vc); free(s_vcArena); s_vc = NULL; s_vcArena = NULL; g_cxGxVCache = 0; return NULL; }
    }
    e = &s_vc[key & (VC_SLOTS - 1)];
    if (e->key == key && e->n == n && e->words == words)
    {
        if (e->v) return e->v;
        *store = 1;
        return NULL;
    }
    e->key = key;
    e->n = n;
    e->words = words;
    e->v = NULL;
    return NULL;
}

static void vcache_put(u64 key, u32 words, const float *v)
{
    VcEntry *e = &s_vc[key & (VC_SLOTS - 1)];
    if (s_vcUsed + words > VC_BYTES / 4)
    {
        memset(s_vc, 0, VC_SLOTS * sizeof(VcEntry));
        s_vcUsed = 0;
        return;
    }
    e->v = s_vcArena + s_vcUsed;
    s_vcUsed += (words + 31) & ~31u;
    memcpy(e->v, v, words * 4);
}
int g_cxGxLoadWarm;
u64 g_cxGxInterpDraws;
static float *s_vsVtx;
static u16 *s_vsIdx;
static u32 s_vsVtxCap, s_vsIdxCap;
static u32 s_preEach;
static const u32 *s_pre;
static u32 s_preStride;

static CxGxVsKey s_vsKey;
static CxGxPipe *s_mainPipe;

static u64 s_mixed[256];
static u32 s_mixedCount;
static int mixed_has(u64 h)
{
    u32 k;
    if (!s_mixedCount || !h) return 0;
    for (k = (u32)h & 255;; k = (k + 1) & 255)
    {
        if (s_mixed[k] == h) return 1;
        if (!s_mixed[k]) return 0;
    }
}
static void mixed_add(u64 h)
{
    u32 k;
    if (!h || s_mixedCount >= 192 || mixed_has(h)) return;
    for (k = (u32)h & 255; s_mixed[k]; k = (k + 1) & 255) {}
    s_mixed[k] = h;
    s_mixedCount++;
}
static u64 mixed_hash(u64 h) { return (h ^ CX_VS_MIXED) * 0x100000001B3ull; }

static void mixed_spread(u32 *v, u32 n, u32 stride)
{
    u32 i, k, os = stride + 8;
    for (i = n; i-- > 0;)
    {
        u32 *d = v + i * os;
        if (i) memmove(d, v + i * stride, stride * 4);
        for (k = 0; k < 8; k++) d[stride + k] = 0;
    }
}

static void cap_add(u32 inputs, u32 stride, const float *v, u32 n, const u16 *x, u32 m, u32 base);
static int cap_on(void);
static CX_NOINLINE void hw_draw_quads(CxSystem *s, CxGxPipe *pipe, u32 prim, const u8 *data, u32 n, u32 quads, u32 stride,
                                      VtxFn loaderFn, const Loader *loader, int flip, int both)
{
    g_cxGxSeen[1]++;
    g_cxGxSeen[2] += g_cxGxInList != 0;
    static CxGxVsKey key;
    static const float cornerX[4] = { -1.0f, 1.0f, 1.0f, -1.0f }, cornerY[4] = { 1.0f, 1.0f, -1.0f, -1.0f };
    static const u16 ptIdx[6] = { 0, 1, 2, 0, 2, 3 }, ptIdxFlip[6] = { 0, 2, 1, 0, 3, 2 }, lnIdx[6] = { 0, 2, 3, 0, 3, 1 };
    CxGx *gx = s->gx;
    CxGxBackend *be = s->gxBackend;
    CxGxVsDraw d;
    int mixed = g_cxGxQuadsVs >= 2 && (prim == 7 || g_cxGxQuadsVs >= 3);
    u32 extra = mixed || prim != 7 ? 2 : 1, ostride = stride + 4 * extra, q, k, base = 0, ni = both ? 12 : 6;
    float half;
    u32 flag = mixed ? CX_VS_MIXED : prim == 7 ? CX_VS_POINT : CX_VS_LINE;
    u32 *tmp = (u32 *)s_vsVtx + quads * 4 * ostride;
    const u32 *src;
    u32 *dst = (u32 *)s_vsVtx;
    u16 *x = s_vsIdx;
    const u16 *pat = prim == 7 ? (flip ? ptIdxFlip : ptIdx) : lnIdx;
    float h[4];
    int direct = 0;
    {
        u32 lp = s->gpu.bpRegs[BP_SU_LPSIZE];
        half = (float)((prim == 7 ? lp >> 8 : lp) & 0xFF) / 12.0f;
        h[0] = half * (2.0f / CX_EFB_W);
        h[1] = half * (2.0f / CX_EFB_H);
        h[2] = h[3] = 0.0f;
        if (!mixed && !cx_same_words(gx->vsConst[171], h, sizeof(h)))
        {
            memcpy(gx->vsConst[171], h, sizeof(h));
            gx->vsDirtyMisc |= 0x100;
        }
    }
    if (key.inputs != (s_vsKey.inputs | flag) || key.hash != (s_vsKey.hash ^ flag) * 0x100000001B3ull)
    {
        key = s_vsKey;
        key.inputs |= flag;
        key.hash = (s_vsKey.hash ^ flag) * 0x100000001B3ull;
    }
    if (mixed) mixed_add(s_vsKey.hash);
    if (s_pre)
        src = s_pre;
    else
    {
        if (loaderFn) loaderFn(data, n, tmp, s->bus.ram, s->gpu.cpRegs);
        else run_loader(s, loader, data, n, (float *)tmp);
        src = tmp;
    }
    d.key = &key;
    d.consts = (const float (*)[4])gx->vsConst;
    d.dirtyMtx = gx->vsDirtyMtx;
    d.dirtyNrm = gx->vsDirtyNrm;
    d.dirtyMisc = gx->vsDirtyMisc;
    d.vertices = NULL;
    d.count = quads * 4;
    d.indices = NULL;
    d.indexCount = quads * ni;
    if (be->vsBegin)
    {
        float *p = be->vsBegin(be->user, pipe, &d, &x, &base);
        if (p)
        {
            dst = (u32 *)p;
            direct = 1;
        }
        else
        {
            x = s_vsIdx;
            base = 0;
        }
    }
    for (q = 0; q < quads; q++)
    {
        u32 a = prim == 7 ? q : prim == 5 ? 2 * q : q, b = prim == 7 ? q : a + 1;
        for (k = 0; k < 4; k++)
        {
            u32 *o = dst + (q * 4 + k) * ostride, self = prim == 7 || k < 2 ? a : b, other = self == a ? b : a, w;
            const u32 *sv = src + self * stride;
            float *e = (float *)(o + stride);
            for (w = 0; w < stride; w++) o[w] = sv[w];
            if (prim == 7)
            {
                e[0] = cornerX[k];
                e[1] = cornerY[k];
                if (mixed) o[stride + 4] = o[stride + 5] = o[stride + 6] = o[stride + 7] = 0;
            }
            else
            {
                e[0] = (k & 1) ? -1.0f : 1.0f;
                e[1] = 0.0f;
                const u32 *ov = src + other * stride;
                o[stride + 4] = ov[0], o[stride + 5] = ov[1], o[stride + 6] = ov[2], o[stride + 7] = ov[3];
            }
            e[2] = mixed ? (prim == 7 ? 1.0f : 2.0f) : 0.0f;
            e[3] = mixed ? half : 0.0f;
        }
        for (k = 0; k < 6; k++) x[q * ni + k] = (u16)(base + q * 4 + pat[k]);
        if (both)
            for (k = 0; k < 6; k++) x[q * ni + 6 + k] = (u16)(base + q * 4 + pat[k / 3 * 3 + 2 - k % 3]);
    }
    gx->vsDirtyMtx = 0;
    gx->vsDirtyNrm = 0;
    gx->vsDirtyMisc = 0;
    if (cap_on()) cap_add(key.inputs, ostride, (const float *)dst, quads * 4, x, quads * ni, base);
    if (direct)
    {
        be->vsEnd(be->user, quads * 4, quads * ni);
        return;
    }
    d.vertices = (const float *)dst;
    d.indices = s_vsIdx;
    be->drawVs(be->user, pipe, &d);
}

enum { CAP_MAX_V = CX_DLC_CHUNKS * 65535, CAP_MAX_I = CX_DLC_CHUNKS * 3 * 65536 };
static struct
{
    int on, ok;
    u32 inputs, stride, nv, ni;
    u32 nChunks, chunkV[CX_DLC_CHUNKS], chunkI[CX_DLC_CHUNKS];
    float *v;
    u16 *i;
    u32 capV, capI;
} s_cap;
static const CxGxDlCached *s_replay;
static int s_replayDone;

void cx_gx_dl_capture_begin(void)
{
    s_cap.on = 1;
    s_cap.ok = 1;
    s_cap.nv = s_cap.ni = 0;
    s_cap.inputs = s_cap.stride = 0;
    s_cap.nChunks = 1;
    s_cap.chunkV[0] = s_cap.chunkI[0] = 0;
}

void cx_gx_dl_capture_fail(void) { if (s_cap.ok) g_cxGxCapFail[7]++; s_cap.ok = 0; }

int cx_gx_dl_capture_end(const float **v, u32 *nv, u32 *stride, u32 *inputs, const u16 **idx, u32 *ni)
{
    s_cap.on = 0;
    if (s_cap.ok && (!s_cap.nv || !s_cap.ni)) g_cxGxCapFail[6]++;
    if (!s_cap.ok || !s_cap.nv || !s_cap.ni) return 0;
    *v = s_cap.v;
    *nv = s_cap.nv;
    *stride = s_cap.stride;
    *inputs = s_cap.inputs;
    *idx = s_cap.i;
    *ni = s_cap.ni;
    return 1;
}

static int cap_on(void) { return s_cap.on; }

void cx_gx_dl_capture_chunks(CxGxDlCached *c)
{
    u32 k;
    c->nChunks = s_cap.nChunks;
    for (k = 0; k < s_cap.nChunks; k++)
    {
        c->chunkV[k] = s_cap.chunkV[k];
        c->chunkI[k] = s_cap.chunkI[k];
    }
}

static void cap_add(u32 inputs, u32 stride, const float *v, u32 n, const u16 *x, u32 m, u32 base)
{
    u32 k;
    if (!s_cap.ok) return;
    if (!s_cap.nv)
    {
        s_cap.inputs = inputs;
        s_cap.stride = stride;
    }
    else if (s_cap.inputs != inputs || s_cap.stride != stride)
    {
        s_cap.ok = 0;
        g_cxGxCapFail[0]++;
        return;
    }
    if (s_cap.nv + n > CAP_MAX_V || s_cap.ni + m > CAP_MAX_I || n > 65535) { s_cap.ok = 0; g_cxGxCapFail[1]++; return; }
    if (s_cap.nv + n - s_cap.chunkV[s_cap.nChunks - 1] > 65535)
    {
        if (s_cap.nChunks == CX_DLC_CHUNKS) { s_cap.ok = 0; g_cxGxCapFail[1]++; return; }
        s_cap.chunkV[s_cap.nChunks] = s_cap.nv;
        s_cap.chunkI[s_cap.nChunks] = s_cap.ni;
        s_cap.nChunks++;
    }
    if (s_cap.capV < (s_cap.nv + n) * stride)
    {
        u32 c = (s_cap.nv + n) * stride * 2 + 4096;
        float *b = (float *)realloc(s_cap.v, c * sizeof(float));
        if (!b) { s_cap.ok = 0; return; }
        s_cap.v = b;
        s_cap.capV = c;
    }
    if (s_cap.capI < s_cap.ni + m)
    {
        u32 c = (s_cap.ni + m) * 2 + 4096;
        u16 *b = (u16 *)realloc(s_cap.i, c * sizeof(u16));
        if (!b) { s_cap.ok = 0; return; }
        s_cap.i = b;
        s_cap.capI = c;
    }
    memcpy(s_cap.v + s_cap.nv * stride, v, n * stride * 4);
    {
        u32 at = s_cap.nv - s_cap.chunkV[s_cap.nChunks - 1];
        for (k = 0; k < m; k++) s_cap.i[s_cap.ni + k] = (u16)(x[k] - base + at);
    }
    s_cap.nv += n;
    s_cap.ni += m;
}

int g_cxGxFetch;
int g_cxGxMerge;
u64 g_cxGxFetchStats[4];
u64 g_cxGxFetchTicks[4];
static CxGxFetch s_fetch;
static u64 s_fetchBuilt = ~0ull;
static int s_fetchOk;

static u64 fetch_hash(const void *p, u32 bytes, u64 h)
{
    const u32 *w = (const u32 *)p;
    u32 i;
    for (i = 0; i < bytes / 4; i++) h = (h ^ w[i]) * 0x9E3779B97F4A7C15ull;
    return h ^ (h >> 29);
}

static int fetch_build(CxSystem *s, const Loader *l, u32 vat, CxGxFetch *f)
{
    u32 k, off = 0;
    memset(f, 0, sizeof(*f));
    if (l->n > CX_GXF_MAX_OPS) return 0;
    for (k = 0; k < l->n; k++)
    {
        const LoadOp *op = &l->op[k];
        CxGxFetchOp *o = &f->op[k];
        o->kind = op->kind;
        o->type = op->type;
        o->fmt = op->fmt;
        o->count = op->count;
        o->out = op->out;
        o->array = op->array;
        o->rawOff = (u16)off;
        if (op->kind == OP_MTXIDX)
        {
            off += 1;
            continue;
        }
        if (op->kind != OP_COL && op->fmt > 3) return 0;
        if (op->kind == OP_COL && op->fmt > 5) return 0;
        if (op->size == 0xFFFF) return 0;
        if (op->type == 1) off += op->size;
        else off += op->type == 2 ? 1 : 2;
    }
    f->nOps = l->n;
    f->vtxBytes = off;
    f->outFloats = l->stride;
    if (off != vsize(&s->gpu, vat) || !off || l->stride > 60) return 0;
    memcpy(f->init, l->init, sizeof(f->init));
    f->hash = fetch_hash(f, (u32)((const u8 *)&f->hash - (const u8 *)f), 14695981039346656037ull);
    return 1;
}

static u32 fetch_indices(u32 prim, u32 n, u32 base, u16 *x)
{
    u32 i, m = 0;
    switch (prim)
    {
    case 0: case 1:
        for (i = 0; i + 3 < n; i += 4)
        {
            u32 v0 = base + i;
            x[m++] = (u16)v0, x[m++] = (u16)(v0 + 1), x[m++] = (u16)(v0 + 2);
            x[m++] = (u16)v0, x[m++] = (u16)(v0 + 2), x[m++] = (u16)(v0 + 3);
        }
        break;
    case 2:
        for (i = 0; i + 2 < n; i += 3) x[m++] = (u16)(base + i), x[m++] = (u16)(base + i + 1), x[m++] = (u16)(base + i + 2);
        break;
    case 3:
        for (i = 2; i < n; i++)
        {
            if (i & 1) x[m++] = (u16)(base + i - 1), x[m++] = (u16)(base + i - 2), x[m++] = (u16)(base + i);
            else x[m++] = (u16)(base + i - 2), x[m++] = (u16)(base + i - 1), x[m++] = (u16)(base + i);
        }
        break;
    default:
        for (i = 2; i < n; i++) x[m++] = (u16)base, x[m++] = (u16)(base + i - 1), x[m++] = (u16)(base + i);
        break;
    }
    return m;
}

static int fetch_draw(CxSystem *s, CxGxPipe *pipe, CxGxVsDraw *d, const Loader *l, u32 prim, u32 vat, const u8 *data, u32 n)
{
    CxGxBackend *be = s->gxBackend;
    CxGxFetch *f = &s_fetch;
    const u32 *cp = s->gpu.cpRegs;
    u32 k, base = 0, m;
    u16 *x = NULL;
    u8 *dst;
    u64 c0 = DCLK ? DCLK() : 0, c1, c2, c3;
    if (s_fetchBuilt != g_cxGxTicks[5])
    {
        s_fetchOk = fetch_build(s, l, vat, f);
        s_fetchBuilt = g_cxGxTicks[5];
    }
    c1 = DCLK ? DCLK() : 0;
    if (!s_fetchOk)
    {
        g_cxGxFetchStats[1]++;
        return 0;
    }
    int exact = 0;
again:
    f->arrays = 0;
    for (k = 0; k < f->nOps; k++)
    {
        const CxGxFetchOp *op = &f->op[k];
        u32 a = op->array, v, mx = op->type == 2 ? 255 : 65535, elem;
        const u8 *p = data + op->rawOff;
        if (op->kind == OP_MTXIDX || op->type < 2) continue;
        if (exact && op->type == 2)
            for (v = 0, mx = 0; v < n; v++, p += f->vtxBytes) { if (*p > mx) mx = *p; }
        else if (exact)
            for (v = 0, mx = 0; v < n; v++, p += f->vtxBytes)
            {
                u32 q = ((u32)p[0] << 8) | p[1];
                if (q > mx) mx = q;
            }
        elem = op->kind == OP_COL ? s_colorBytes[op->fmt] : op->count * s_compBytes[op->fmt];
        if (op->kind == OP_NRM) elem = 3 * s_compBytes[op->fmt];
        if (!((f->arrays >> a) & 1))
        {
            f->arrays |= 1u << a;
            f->arrBase[a] = cp[0xA0 + a];
            f->arrStride[a] = cp[0xB0 + a];
            f->arrBytes[a] = 0;
        }
        if (mx * f->arrStride[a] + elem > f->arrBytes[a]) f->arrBytes[a] = mx * f->arrStride[a] + elem;
    }
    c2 = DCLK ? DCLK() : 0;
    dst = be->vsFetchBegin(be->user, pipe, d, f, &x, &base);
    c3 = DCLK ? DCLK() : 0;
    if (c0)
    {
        g_cxGxFetchTicks[0] += c1 - c0;
        g_cxGxFetchTicks[1] += c2 - c1;
        g_cxGxFetchTicks[2] += c3 - c2;
    }
    if (!dst && !exact)
    {
        exact = 1;
        goto again;
    }
    if (!dst)
    {
        g_cxGxFetchStats[2]++;
        return 0;
    }
    memcpy(dst, data, n * f->vtxBytes);
    m = fetch_indices(prim, n, base, x);
    be->vsEnd(be->user, n, m);
    s->gx->vsDirtyMtx = 0;
    s->gx->vsDirtyNrm = 0;
    s->gx->vsDirtyMisc = 0;
    g_cxGxFetchStats[0]++;
    g_cxGxFetchStats[3] += n;
    if (c0) g_cxGxFetchTicks[3] += DCLK() - c3;
    return 1;
}

enum { LD_CACHE = 64 };
struct LdEntry
{
    u32 lo, hi, a, b, c, vat, inputs, matA, matB, valid, gen;
    VtxFn fn;
    Loader l;
};
static LdEntry s_ldCache[LD_CACHE];
int g_cxGxLdCache = 1;

int g_cxGxDecMerge;
struct DecConv
{
    u32 out;
    float add, mul;
};
static DecConv s_dc[56];
static u32 s_dcN, s_ldSerial;
static u32 s_decSerial = ~0u;
static int s_decExact = -1, s_decFresh = 1;

void cx_gx_dec_frame(void)
{
    s_decFresh = 1;
    s_decExact = -1;
}

static void dec_apply(CxGx *gx, const Loader *ld, int exact)
{
    u32 e, r, n = 0;
    int changed = 0;
    s_dcN = 0;
    if (exact || s_decFresh)
    {
        if (!exact) s_decFresh = 0;
        if (!cx_same_words(gx->vsConst[CX_VS_DECODE], ld->dec, sizeof(ld->dec)))
        {
            memcpy(gx->vsConst[CX_VS_DECODE], ld->dec, sizeof(ld->dec));
            gx->vsDirtyMisc |= 0x200;
        }
        return;
    }
    for (e = 0; e < 14; e++)
    {
        float *ca = gx->vsConst[CX_VS_DECODE + 2 * e], *cm = gx->vsConst[CX_VS_DECODE + 2 * e + 1];
        if (cx_same_words(ca, ld->dec[e], sizeof(ld->dec[e]))) continue;
        for (r = 0; r < 4; r++)
        {
            float la = ld->dec[e][0][r], lm = ld->dec[e][1][r];
            if (la == ca[r] && lm == cm[r]) continue;
            if (ca[r] != 0.0f || cm[r] != 1.0f)
            {
                ca[r] = 0.0f;
                cm[r] = 1.0f;
                changed = 1;
            }
            if (la != 0.0f || lm != 1.0f)
            {
                s_dc[n].out = e * 4 + r;
                s_dc[n].add = la;
                s_dc[n].mul = lm;
                n++;
            }
        }
    }
    s_dcN = n;
    if (changed) gx->vsDirtyMisc |= 0x200;
}

static void dec_convert(float *v, u32 n, u32 stride)
{
    u32 i, k, nc = s_dcN;
    if (nc == 2)
    {
        u32 o0 = s_dc[0].out, o1 = s_dc[1].out;
        float a0 = s_dc[0].add, m0 = s_dc[0].mul, a1 = s_dc[1].add, m1 = s_dc[1].mul;
        for (i = 0; i < n; i++, v += stride)
        {
            float x0 = v[o0], x1 = v[o1];
            v[o0] = (x0 + a0) * m0;
            v[o1] = (x1 + a1) * m1;
        }
        return;
    }
    for (i = 0; i < n; i++, v += stride)
        for (k = 0; k < nc; k++)
        {
            u32 o = s_dc[k].out;
            v[o] = (v[o] + s_dc[k].add) * s_dc[k].mul;
        }
}

int g_cxGxRun = 2;
u32 g_cxGxGapStat[4], g_cxGxGapNext[256], g_cxGxGapReg[2][256];
u64 g_cxGxRunStat[2], g_cxGxRunWhy[8];
static const u8 *const *s_runData;
static const u32 *s_runN;
static u32 s_runK, s_runTaken, s_runWN;
static const CxGxRunWrite *s_runW;

static CX_INLINE u32 run_writes(u32 *cpRegs, u32 r, u32 wi)
{
    for (; wi < s_runWN && s_runW[wi].at <= r; wi++) cpRegs[s_runW[wi].reg] = s_runW[wi].value;
    return wi;
}

void cx_gx_run_offer(const u8 *const *data, const u32 *n, u32 k, const CxGxRunWrite *w, u32 nw)
{
    s_runW = w;
    s_runWN = nw;
    s_runData = data;
    s_runN = n;
    s_runK = k;
    s_runTaken = 0;
}

u32 cx_gx_run_taken(void)
{
    u32 t = s_runTaken;
    s_runK = 0;
    s_runTaken = 0;
    return t;
}

static int has_skipped(const CxSystem *s, u32 vat, const u8 *data, u32 n)
{
    const CxGPU *g = &s->gpu;
    u32 lo = g->vcdLo, type = (lo >> 9) & 3, vs, off = 0, i, m;
    if (!g_cxGxVtxSkip || type < 2) return 0;
    vs = vsize(g, vat);
    for (m = 0; m < 9; m++)
        if (lo & (1u << m)) off++;
    for (i = 0; i < n; i++)
    {
        const u8 *p = data + i * vs + off;
        if (type == 2 ? p[0] == 0xFF : (p[0] == 0xFF && p[1] == 0xFF)) return 1;
    }
    return 0;
}

static CX_INLINE void hw_draw_vs(CxSystem *s, CxGxPipe *pipe, u32 prim, u32 vat, const u8 *data, u32 n)
{
    static CxGxVsKey key;
    static u32 keyXf = ~0u, keyLo = ~0u, keyHi = ~0u, keyScissor = ~0u, keyMatA = ~0u, keyMatB = ~0u;
    static u32 ldLo = ~0u, ldHi = ~0u, ldA = ~0u, ldB = ~0u, ldC = ~0u, ldMatA = ~0u, ldMatB = ~0u, ldVat = ~0u, ldInputs = ~0u;
    static Loader *ldp = &s_ldCache[0].l;
    static VtxFn loaderFn;
    static CxGxVsKey mkey;
    static CxGxVsKey gkey;
    static u64 gkeyBase;
    int merge;
    static u64 mkeyBase;
    int mixed;
    CxGx *gx = s->gx;
    CxGxVsDraw d;
    u32 stride, i, m = 0, tris;
    u64 tp0 = DCLK ? DCLK() : 0, tp1 = 0;
    static u32 keyEpoch;
    static int keyWide;
    if (n > 65535) n = 65535;
    if (keyEpoch != g_cxGxEpoch)
    {
        keyEpoch = g_cxGxEpoch;
        keyXf = keyLo = keyHi = keyScissor = keyMatA = keyMatB = ~0u;
        ldLo = ldHi = ldA = ldB = ldC = ldMatA = ldMatB = ldVat = ldInputs = ~0u;
    }
    if (keyXf != gx->xfRegGen || keyLo != s->gpu.vcdLo || keyHi != s->gpu.vcdHi ||
        keyScissor != s->gpu.bpRegs[BP_SCISSOR_OFFSET] || keyWide != g_cxGxWidescreen)
    {
        cx_gx_vs_setup(s, vat, &key);
        s_vsKey = key;
        g_cxGxTicks[4]++;
        keyXf = gx->xfRegGen;
        keyWide = g_cxGxWidescreen;
        keyLo = s->gpu.vcdLo;
        keyHi = s->gpu.vcdHi;
        keyScissor = s->gpu.bpRegs[BP_SCISSOR_OFFSET];
        keyMatA = gx->xf[XF_MATIDX_A];
        keyMatB = gx->xf[XF_MATIDX_B];
    }
    else if (keyMatA != gx->xf[XF_MATIDX_A] || keyMatB != gx->xf[XF_MATIDX_B])
    {
        cx_gx_vs_matidx(s);
        keyMatA = gx->xf[XF_MATIDX_A];
        keyMatB = gx->xf[XF_MATIDX_B];
    }
    stride = cx_gx_vs_stride(key.inputs) / 4;
    mixed = prim < 5 && g_cxGxQuadsVs >= 2 && mixed_has(key.hash);
    if (mixed && mkeyBase != key.hash)
    {
        mkey = key;
        mkey.inputs |= CX_VS_MIXED;
        mkey.hash = mixed_hash(key.hash);
        mkeyBase = key.hash;
    }
    if (prim >= 5)
        tris = prim == 7 ? n * 2 : prim == 5 ? n / 2 * 2 : (n >= 2 ? (n - 1) * 2 : 0);
    else
        tris = prim < 2 ? n / 4 * 2 : prim == 2 ? n / 3 : (n >= 3 ? n - 2 : 0);
    if (!tris) return;
    {
        u32 need = n * (stride + 8) + (prim >= 5 ? tris * 2 * (stride + 8) : 0);
        if (s_vsVtxCap < need)
        {
            float *b = (float *)realloc(s_vsVtx, (need + 4096) * sizeof(float));
            if (!b) return;
            s_vsVtx = b;
            s_vsVtxCap = need + 4096;
        }
    }
    if (s_vsIdxCap < tris * 6)
    {
        u16 *b = (u16 *)realloc(s_vsIdx, (tris * 6 + 4096) * sizeof(u16));
        if (!b) return;
        s_vsIdx = b;
        s_vsIdxCap = tris * 6 + 4096;
    }
    if (s_pre)
    {
        if (s_preStride != stride) return;
    }
    else if (ldLo != s->gpu.vcdLo || ldHi != s->gpu.vcdHi || ldA != s->gpu.vat[vat][0] || ldB != s->gpu.vat[vat][1] ||
        ldC != s->gpu.vat[vat][2] ||
        ((key.inputs & CX_VS_TEXIDX) && (ldMatA != gx->xf[XF_MATIDX_A] || ldMatB != gx->xf[XF_MATIDX_B])) || ldVat != vat ||
        ldInputs != key.inputs)
    {
        u32 matA = (key.inputs & CX_VS_TEXIDX) ? gx->xf[XF_MATIDX_A] : 0, matB = (key.inputs & CX_VS_TEXIDX) ? gx->xf[XF_MATIDX_B] : 0;
        u32 hh = (s->gpu.vcdLo * 0x9E3779B1u ^ s->gpu.vcdHi * 0x85EBCA77u ^ s->gpu.vat[vat][0] * 0xC2B2AE3Du ^
                  s->gpu.vat[vat][1] * 0x27D4EB2Fu ^ s->gpu.vat[vat][2] * 0x165667B1u ^ key.inputs * 0xD3A2646Cu ^ vat ^ matA ^ (matB << 7)) >> 26;
        LdEntry *le = &s_ldCache[hh & (LD_CACHE - 1)];
        if (!g_cxGxLdCache || !le->valid || le->gen != s_vtxGen || le->lo != s->gpu.vcdLo || le->hi != s->gpu.vcdHi ||
            le->a != s->gpu.vat[vat][0] || le->b != s->gpu.vat[vat][1] || le->c != s->gpu.vat[vat][2] || le->vat != vat ||
            le->inputs != key.inputs || le->matA != matA || le->matB != matB)
        {
            build_loader(s, vat, key.inputs, gx->xf[XF_MATIDX_A], gx->xf[XF_MATIDX_B], &le->l);
            g_cxGxTicks[5]++;
            le->fn = vj_get(&le->l);
            le->gen = s_vtxGen;
            le->lo = s->gpu.vcdLo;
            le->hi = s->gpu.vcdHi;
            le->a = s->gpu.vat[vat][0];
            le->b = s->gpu.vat[vat][1];
            le->c = s->gpu.vat[vat][2];
            le->vat = vat;
            le->inputs = key.inputs;
            le->matA = matA;
            le->matB = matB;
            le->valid = 1;
        }
        ldp = &le->l;
        loaderFn = le->fn;
        s_ldSerial++;
        ldLo = s->gpu.vcdLo;
        ldHi = s->gpu.vcdHi;
        ldA = s->gpu.vat[vat][0];
        ldB = s->gpu.vat[vat][1];
        ldC = s->gpu.vat[vat][2];
        ldMatA = gx->xf[XF_MATIDX_A];
        ldMatB = gx->xf[XF_MATIDX_B];
        ldVat = vat;
        ldInputs = key.inputs;
    }
    if (!s_pre)
    {
        int exact = !g_cxGxDecMerge || s_replay || s_cap.on || prim >= 5 || mixed || g_cxGxFetch || g_cxGxVCache || s_vtx.check;
        if (s_decSerial != s_ldSerial || s_decExact != exact)
        {
            dec_apply(gx, ldp, exact);
            s_decSerial = s_ldSerial;
            s_decExact = exact;
        }
    }
    {
        int qmixed = prim >= 5 && g_cxGxQuadsVs >= 2 && (prim == 7 || g_cxGxQuadsVs >= 3) && g_cxDlcMixed;
        int refuse = s_pre || (prim >= 5 && !qmixed) || (mixed && !g_cxDlcMixed);
        if (s_cap.on && s_cap.ok && refuse) g_cxGxCapFail[prim >= 5 ? 2 : mixed ? 3 : 4]++;
        if (s_cap.on && refuse) s_cap.ok = 0;
        if (s_replay && refuse) return;
    }
    if (prim >= 5 && !s_replay)
    {
        int mp = g_cxGxQuadsVs >= 2 && (prim == 7 || g_cxGxQuadsVs >= 3) && s_mainPipe && s_mainPipe->cull != 3;
        hw_draw_quads(s, mp ? s_mainPipe : pipe, prim, data, n, tris / 2, stride, loaderFn, ldp,
                      mp && prim == 7 && s_mainPipe->cull == 2, mp && prim != 7 && s_mainPipe->cull != 0);
        return;
    }
    d.key = mixed ? &mkey : &key;
    merge = g_cxGxMerge && !g_cxGxFetch && !mixed && !key.pnIdx && !s_cap.on && !s_replay && !s_pre && s->gxBackend->vsBegin;
    if (merge)
    {
        if (gkeyBase != key.hash)
        {
            gkey = key;
            gkey.inputs |= CX_VS_MERGE;
            gkey.hash = (key.hash ^ CX_VS_MERGE) * 0x100000001B3ull;
            gkeyBase = key.hash;
        }
        d.key = &gkey;
    }
    d.slot = 0;
    d.consts = (const float (*)[4])gx->vsConst;
    d.dirtyMtx = gx->vsDirtyMtx;
    d.dirtyNrm = gx->vsDirtyNrm;
    d.dirtyMisc = gx->vsDirtyMisc;
    d.vertices = NULL;
    d.count = n;
    d.indices = NULL;
    d.indexCount = tris * 3;
    if (s_replay)
    {
        CxGxBackend *be = s->gxBackend;
        static CxGxVsKey rkey;
        const CxGxVsKey *rk = &key;
        CxGxPipe *rp = pipe;
        u32 rs = cx_gx_vs_stride(key.inputs) / 4;
        if (s_replay->inputs & CX_VS_MIXED)
        {
            rkey = key;
            rkey.inputs |= CX_VS_MIXED;
            rkey.hash = mixed_hash(key.hash);
            rk = &rkey;
            rs += 8;
            if (prim >= 5 && s_mainPipe) rp = s_mainPipe;
        }
        if (rk->inputs == s_replay->inputs && rs == s_replay->stride)
        {
            u64 t0 = DCLK ? DCLK() : 0;
            d.key = rk;
            d.count = s_replay->nv;
            d.indexCount = s_replay->ni;
            be->dlDraw(be->user, rp, &d, s_replay);
            if (DCLK) s->gpu.ticksBackend += DCLK() - t0;
            gx->vsDirtyMtx = 0;
            gx->vsDirtyNrm = 0;
            gx->vsDirtyMisc = 0;
            s_replayDone = 1;
        }
        return;
    }
    if (g_cxGxFetch && s->gxBackend->vsFetchBegin && !mixed && !s_pre && !s_cap.on && !s_vtx.check && !g_cxGxVCache)
    {
        if (tp0) g_cxGxTicks[0] += DCLK() - tp0;
        if (fetch_draw(s, pipe, &d, ldp, prim, vat, data, n)) return;
    }
    {
        float *dst = s_vsVtx;
        u16 *x = s_vsIdx;
        u32 base = 0;
        CxGxBackend *be = s->gxBackend;
        int direct = 0;
        int run = s_runK && prim < 5 && !mixed && !merge && !s_cap.on && !s_pre && be->vsBegin && !s_vtx.check &&
                  !g_cxGxVCache && !g_cxGxLoadScratch && !s_zfSeen;
        if (s_runK && !run)
            g_cxGxRunWhy[mixed ? 1 : merge ? 2 : s_cap.on ? 3 : s_pre ? 4 : s_zfSeen ? 6 : 7]++;
        u32 runN = n, r;
        if (run)
        {
            u32 runTris = tris;
            for (r = 0; r < s_runK; r++)
            {
                u32 c = s_runN[r];
                runN += c;
                runTris += prim < 2 ? c / 4 * 2 : prim == 2 ? c / 3 : (c >= 3 ? c - 2 : 0);
            }
            if (runN > 65535) run = 0;
            else
            {
                d.count = runN;
                d.indexCount = runTris * 3;
            }
        }
        if (tp0) g_cxGxTicks[0] += DCLK() - tp0;
        if (g_cxGxPrefetch && !s_pre && n) loader_prefetch(s, ldp, data, n);
        if (be->vsBegin && (!s_vtx.check || s_pre))
        {
            u64 t0 = DCLK ? DCLK() : 0;
            float *p = be->vsBegin(be->user, pipe, &d, &x, &base);
            if (!p && run)
            {
                run = 0;
                d.count = n;
                d.indexCount = tris * 3;
                p = be->vsBegin(be->user, pipe, &d, &x, &base);
            }
            if (DCLK) s->gpu.ticksBackend += DCLK() - t0;
            if (p)
            {
                dst = p;
                direct = 1;
                gx->vsDirtyMtx = 0;
                gx->vsDirtyNrm = 0;
                gx->vsDirtyMisc = 0;
            }
            else
                x = s_vsIdx;
        }
        if (!direct) run = 0;
        if (tp0) tp1 = DCLK();
        const float *vc = NULL;
        u64 vck = 0;
        int vcStore = 0;
        if (g_cxGxVCache && !s_pre && loaderFn)
        {
            vck = vc_key(s, data, n, n * vsize(&s->gpu, vat), vat, key.inputs);
            vc = vcache_find(vck, n, n * stride, &vcStore);
            if (vc) g_cxGxVCacheHits++;
            else g_cxGxVCacheMisses++;
        }
        if (vc)
            cx_copy(dst, vc, n * stride * 4);
        else if (s_pre)
            cx_copy(dst, s_pre, n * stride * 4);
        else if (loaderFn && g_cxGxLoadScratch && direct && s_vsVtx && n * stride <= s_vsVtxCap)
        {
            u64 tc = 0;
            loaderFn(data, n, (u32 *)s_vsVtx, s->bus.ram, s->gpu.cpRegs);
            if (s_dcN) dec_convert(s_vsVtx, n, stride);
            if (tp0) tc = DCLK();
            cx_copy(dst, s_vsVtx, n * stride * 4);
            if (tp0)
            {
                g_cxGxTicks[7] += DCLK() - tc;
                tp1 += DCLK() - tc;
            }
        }
        else if (loaderFn)
        {
            loaderFn(data, n, (u32 *)dst, s->bus.ram, s->gpu.cpRegs);
            if (run)
            {
                u32 at = n, wi = 0;
                for (r = 0; r < s_runK; r++)
                {
                    wi = run_writes(s->gpu.cpRegs, r, wi);
                    if (s_runN[r]) loaderFn(s_runData[r], s_runN[r], (u32 *)(dst + at * stride), s->bus.ram, s->gpu.cpRegs);
                    at += s_runN[r];
                }
            }
            if (s_dcN) dec_convert(dst, run ? runN : n, stride);
            if (s_vtx.check)
            {
                static float *ref;
                static u32 refCap;
                if (refCap < n * ldp->stride)
                {
                    free(ref);
                    refCap = n * ldp->stride + 4096;
                    ref = (float *)malloc(refCap * sizeof(float));
                }
                if (ref)
                {
                    run_loader(s, ldp, data, n, ref);
                    s_vtx.checked++;
                    if (memcmp(ref, dst, n * ldp->stride * 4))
                    {
                        u32 w;
                        for (w = 0; w < n * ldp->stride && ((u32 *)ref)[w] == ((u32 *)dst)[w]; w++) {}
                        if (s_vtx.mismatches++ < 8)
                            CX_ERROR("[vtxjit] draw %llu: word %u (vertex %u, element %u): compiled %08X, interpreter %08X",
                                     (unsigned long long)s_vtx.checked, w, w / ldp->stride, w % ldp->stride,
                                     ((u32 *)dst)[w], ((u32 *)ref)[w]);
                    }
                }
            }
        }
        else
        {
            run_loader(s, ldp, data, n, dst);
            if (run)
            {
                u32 at = n, wi = 0;
                for (r = 0; r < s_runK; r++)
                {
                    wi = run_writes(s->gpu.cpRegs, r, wi);
                    if (s_runN[r]) run_loader(s, ldp, s_runData[r], s_runN[r], dst + at * stride);
                    at += s_runN[r];
                }
            }
            if (s_dcN) dec_convert(dst, run ? runN : n, stride);
            g_cxGxInterpDraws++;
        }
        if (vcStore) vcache_put(vck, n * stride, dst);
        if (tp0) g_cxGxTicks[6] += DCLK() - tp1;
        if (tp0 && g_cxGxLoadWarm && loaderFn && !s_pre)
        {
            u64 tw = DCLK();
            loaderFn(data, n, (u32 *)dst, s->bus.ram, s->gpu.cpRegs);
            g_cxGxTicks[7] += DCLK() - tw;
        }
        if (mixed) mixed_spread((u32 *)dst, n, stride);
        if (merge)
        {
            float sl = (float)d.slot;
            u32 w = stride;
            for (i = 0; i < n; i++) dst[i * w + 3] = sl;
        }
        {
            u32 pn = n, pb = base, preLeft = 0;
            if (s_pre && s_preEach && prim >= 3 && prim < 5)
            {
                pn = s_preEach;
                preLeft = n - pn;
            }
            for (r = 0;; r++)
            {
                switch (prim)
                {
                case 0: case 1:
                    for (i = 0; i + 3 < pn; i += 4)
                    {
                        u32 v0 = pb + i;
                        x[m++] = (u16)v0, x[m++] = (u16)(v0 + 1), x[m++] = (u16)(v0 + 2);
                        x[m++] = (u16)v0, x[m++] = (u16)(v0 + 2), x[m++] = (u16)(v0 + 3);
                    }
                    break;
                case 2:
                    for (i = 0; i + 2 < pn; i += 3) x[m++] = (u16)(pb + i), x[m++] = (u16)(pb + i + 1), x[m++] = (u16)(pb + i + 2);
                    break;
                case 3:
                    for (i = 2; i < pn; i++)
                    {
                        if (i & 1) x[m++] = (u16)(pb + i - 1), x[m++] = (u16)(pb + i - 2), x[m++] = (u16)(pb + i);
                        else x[m++] = (u16)(pb + i - 2), x[m++] = (u16)(pb + i - 1), x[m++] = (u16)(pb + i);
                    }
                    break;
                default:
                    for (i = 2; i < pn; i++) x[m++] = (u16)pb, x[m++] = (u16)(pb + i - 1), x[m++] = (u16)(pb + i);
                    break;
                }
                if (preLeft)
                {
                    pb += pn;
                    preLeft -= pn;
                    continue;
                }
                if (!run || r >= s_runK) break;
                pb += pn;
                pn = s_runN[r];
            }
        }
        if (tp0)
        {
            g_cxGxTicks[3] += run ? runN : n;
            g_cxGxTicks[2]++;
        }
        if (s_cap.on) cap_add(mixed ? mkey.inputs : key.inputs, mixed ? stride + 8 : stride, dst, n, x, m, base);
        if (direct)
        {
            be->vsEnd(be->user, run ? runN : n, m);
            if (run)
            {
                s_runTaken = s_runK;
                g_cxGxRunStat[0]++;
                g_cxGxRunStat[1] += s_runK;
            }
            if (tp0) g_cxGxTicks[1] += DCLK() - tp1;
            return;
        }
    }
    gx->vsDirtyMtx = 0;
    gx->vsDirtyNrm = 0;
    gx->vsDirtyMisc = 0;
    if (s_cap.on) cap_add(mixed ? mkey.inputs : key.inputs, mixed ? stride + 8 : stride, s_vsVtx, n, s_vsIdx, m, 0);
    d.vertices = s_vsVtx;
    d.indices = s_vsIdx;
    d.indexCount = m;
    {
        u64 t0 = DCLK ? DCLK() : 0;
        s->gxBackend->drawVs(s->gxBackend->user, pipe, &d);
        if (DCLK) s->gpu.ticksBackend += DCLK() - t0;
    }
}

int cx_gx_dl_replay(CxSystem *s, u32 cmd, const u8 *data, u32 n, const CxGxDlCached *c)
{
    if (!s->gxBackend || !s->gxBackend->dlDraw) return 0;
    s_replay = c;
    s_replayDone = 0;
    cx_gx_hw_draw(s, cmd, data, n);
    s_replay = NULL;
    return s_replayDone;
}

void cx_gx_hw_draw_pre(CxSystem *s, u32 cmd, const u32 *v, u32 n, u32 stride, u32 each)
{
    if (!s->gxBackend || !s->gxBackend->drawVs) return;
    s_pre = v;
    s_preEach = each;
    s_preStride = stride;
    cx_gx_hw_draw(s, cmd, NULL, n);
    s_pre = NULL;
}

void cx_gx_vtx_decode(CxSystem *s, const float *dec)
{
    CxGx *gx = s->gx;
    if (!cx_same_words(gx->vsConst[CX_VS_DECODE], dec, 14 * 2 * 4 * 4))
    {
        memcpy(gx->vsConst[CX_VS_DECODE], dec, 14 * 2 * 4 * 4);
        gx->vsDirtyMisc |= 0x200;
    }
    s_decExact = -1;
}

static Loader s_cvLoader;
static VtxFn s_cvFn;
static u32 s_cvKey[8] = { ~0u, ~0u, ~0u, ~0u, ~0u, ~0u, ~0u, ~0u };

u32 cx_gx_vtx_prepare(CxSystem *s, u32 vat, u32 matA, u32 matB, const float **dec)
{
    const CxGPU *g = &s->gpu;
    u32 lo = g->vcdLo, hi = g->vcdHi, inputs = 0, i;
    if ((lo >> 11) & 3) inputs |= CX_VS_NRM;
    if ((lo >> 13) & 3) inputs |= CX_VS_COL0;
    if ((lo >> 15) & 3) inputs |= CX_VS_COL1;
    for (i = 0; i < 8; i++)
        if ((hi >> (2 * i)) & 3) inputs |= CX_VS_TEX0 << i;
    if (lo & 0x1FE) inputs |= CX_VS_TEXIDX;
    else matA = matB = 0;
    if (s_cvKey[0] != lo || s_cvKey[1] != hi || s_cvKey[2] != g->vat[vat][0] || s_cvKey[3] != g->vat[vat][1] ||
        s_cvKey[4] != g->vat[vat][2] || s_cvKey[5] != matA || s_cvKey[6] != matB || s_cvKey[7] != vat)
    {
        build_loader(s, vat, inputs, matA, matB, &s_cvLoader);
        s_cvFn = vj_get(&s_cvLoader);
        s_cvKey[0] = lo;
        s_cvKey[1] = hi;
        s_cvKey[2] = g->vat[vat][0];
        s_cvKey[3] = g->vat[vat][1];
        s_cvKey[4] = g->vat[vat][2];
        s_cvKey[5] = matA;
        s_cvKey[6] = matB;
        s_cvKey[7] = vat;
    }
    *dec = &s_cvLoader.dec[0][0][0];
    return s_cvLoader.stride;
}

void cx_gx_vtx_convert(CxSystem *s, const u8 *data, u32 n, u32 *dst)
{
    if (s_cvFn) s_cvFn(data, n, dst, s->bus.ram, s->gpu.cpRegs);
    else run_loader(s, &s_cvLoader, data, n, (float *)dst);
}

void cx_gx_hw_draw(CxSystem *s, u32 cmd, const u8 *data, u32 n)
{
    g_cxGxSeen[4] += g_cxGxInList != 0;
    static CxGxPipe pipe, linePipe;
    static u32 pipeBp = ~0u, serial, lineFrom, pipeEpoch;
    CxGxPipe *pp = &pipe;
    CxGxBackend *be = s->gxBackend;
    const CxGx *gx = s->gx;
    const u32 *bp = s->gpu.bpRegs;
    u32 prim = (cmd >> 3) & 7, vat = cmd & 7, i, k, m = 0, tris;
    const u8 *data0;
    float offx, offy;
    float kx0, kx1, ky0, ky1, kz0, kz1, half;
    Vtx v;
    Out o;
    u64 t0 = DCLK ? DCLK() : 0, t1, t2;
    if (s_runK)
    {
        u32 r;
        g_cxGxRunWhy[0]++;
        if (prim >= 5 || !n || has_skipped(s, vat, data, n)) s_runK = 0;
        for (r = 0; r < s_runK; r++)
            if (has_skipped(s, vat, s_runData[r], s_runN[r]))
            {
                s_runK = 0;
                break;
            }
    }
    data = skip_vertices(s, vat, data, &n);
    data0 = data;
    if (!be || !n) return;
    if (g_cxGxLogDraws && n >= 2 && prim < 5)
    {
        u32 vs = vsize(&s->gpu, vat), b;
        char h[3][80];
        const u8 *pl = data + (n - 1) * vs;
        for (b = 0; b < 24 && b < vs; b++) sprintf(h[0] + 3 * b, "%02X ", data[b]);
        for (b = 0; b < 24 && b < vs; b++) sprintf(h[1] + 3 * b, "%02X ", pl[b]);
        for (b = 0; b < 16; b++) sprintf(h[2] + 3 * b, "%02X ", pl[vs + b]);
        CX_INFO("[gxlog]   draw cmd %02X n %u vertex %u bytes vcd %08X/%08X; first %s| last %s| after %s", cmd, n, vs, s->gpu.vcdLo,
                s->gpu.vcdHi, h[0], h[1], h[2]);
    }
    if (pipeEpoch != g_cxGxEpoch)
    {
        pipeEpoch = g_cxGxEpoch;
        pipeBp = ~0u;
    }
    if (g_cxThpPending && pipeBp == s->gpu.bpGen) thp_planes_for(s, &pipe);
    if (pipeBp != s->gpu.bpGen)
    {
        cx_gx_pipe_setup(s, &pipe);
        if ((pipe.genMode >> 19) & 1)
        {
            zslope_to_pipe(s, &pipe);
            g_cxGxSeen[3]++;
        }
        pipe.serial = ++serial;
        pipeBp = s->gpu.bpGen;
        if (g_cxThpPending) thp_planes_for(s, &pipe);
    }
#if !defined(_XBOX)
    else if (getenv("CX_PIPE_CHECK"))
    {
        static CxGxPipe q;
        static int reported;
        u32 serialSave = pipe.serial, w;
        cx_gx_pipe_setup(s, &q);
        q.serial = serialSave;
        memcpy(q.zSlope, pipe.zSlope, sizeof(q.zSlope));
        if (memcmp(&q, &pipe, sizeof(q)) && reported < 10)
        {
            for (w = 0; w < sizeof(q) / 4; w++)
                if (((u32 *)&q)[w] != ((u32 *)&pipe)[w])
                {
                    printf("[pipecheck] word %u (offset %u): cached %08X fresh %08X" "\n", w, w * 4, ((u32 *)&pipe)[w],
                           ((u32 *)&q)[w]);
                    break;
                }
            reported++;
        }
    }
#endif
    t1 = DCLK ? DCLK() : 0;
    if (pipe.cull == 3 && prim < 5)
    {
        if (s_zfSeen && g_cxGxZfCulled && !s_replay && !((pipe.genMode >> 19) & 1)) zslope_update(s, data0, vat, n);
        if (s_cap.on && s_cap.ok) g_cxGxCapFail[5]++;
        if (s_cap.on) s_cap.ok = 0;
        if (s_replay) s_replayDone = 1;
        return;
    }
    if ((s_cap.on || s_replay) && !(be->drawVs && (prim < 5 || (g_cxDlcMixed && g_cxGxQuadsVs >= 2)))) { s_cap.ok = 0; return; }
    if (be->drawVs && (prim < 5 || g_cxGxQuadsVs))
    {
        u64 t1v = DCLK ? DCLK() : 0, b0 = s->gpu.ticksBackend;
        if (prim >= 5 && lineFrom != pipe.serial)
        {
            memcpy(&linePipe, &pipe, sizeof(pipe));
            linePipe.cull = 0;
            linePipe.serial = ++serial;
            lineFrom = pipe.serial;
        }
        s_mainPipe = &pipe;
        hw_draw_vs(s, prim >= 5 ? &linePipe : &pipe, prim, vat, data, n);
        if (DCLK)
        {
            s->gpu.ticksPipe += t1 - t0;
            s->gpu.ticksVertices += DCLK() - t1v - (s->gpu.ticksBackend - b0);
        }
        s->gpu.hwDraws++;
        s->gpu.hwVertices += n;
        if (s_runTaken)
        {
            u32 r;
            s->gpu.hwDraws += s_runTaken;
            for (r = 0; r < s_runTaken; r++) s->gpu.hwVertices += s_runN[r];
        }
        if (s_zfSeen && prim < 5 && !s_replay && !((pipe.genMode >> 19) & 1)) zslope_update(s, data0, vat, n);
        return;
    }
    switch (prim)
    {
    case 0: case 1: tris = n / 4 * 2; break;
    case 2: tris = n / 3; break;
    case 3: case 4: tris = n >= 3 ? n - 2 : 0; break;
    case 5: tris = n / 2 * 2; break;
    case 6: tris = n >= 2 ? (n - 1) * 2 : 0; break;
    default: tris = n * 2; break;
    }
    if (!tris || !hw_reserve(&s_hwVtx, &s_hwVtxCap, n) || !hw_reserve(&s_hwTri, &s_hwTriCap, tris * 3)) return;
    if (prim >= 5)
    {
        if (lineFrom != pipe.serial)
        {
            memcpy(&linePipe, &pipe, sizeof(pipe));
            linePipe.cull = 0;
            linePipe.serial = ++serial;
            lineFrom = pipe.serial;
        }
        pp = &linePipe;
    }
    offx = (float)((bp[BP_SCISSOR_OFFSET] & 0x3FF) * 2);
    offy = (float)(((bp[BP_SCISSOR_OFFSET] >> 10) & 0x3FF) * 2);
    kx0 = xf_f(gx, XF_VIEWPORT) * (2.0f / CX_EFB_W);
    kx1 = (xf_f(gx, XF_VIEWPORT + 3) - offx) * (2.0f / CX_EFB_W) - 1.0f;
    ky0 = -xf_f(gx, XF_VIEWPORT + 1) * (2.0f / CX_EFB_H);
    ky1 = 1.0f - (xf_f(gx, XF_VIEWPORT + 4) - offy) * (2.0f / CX_EFB_H);
    kz0 = xf_f(gx, XF_VIEWPORT + 2) * (1.0f / 16777216.0f);
    kz1 = xf_f(gx, XF_VIEWPORT + 5) * (1.0f / 16777216.0f);
    for (i = 0; i < n; i++)
    {
        CxGxVertex *d = &s_hwVtx[i];
        load_vertex(s, vat, &data, &v);
        transform(s, &v, &o);
        d->pos[0] = o.x * kx0 + o.w * kx1;
        d->pos[1] = o.y * ky0 + o.w * ky1;
        d->depth = o.z * kz0 + o.w * kz1;
        d->pos[2] = o.z + o.w < o.w ? o.z + o.w : o.w;
        d->pos[3] = o.w;
        for (k = 0; k < 4; k++)
        {
            d->col[0][k] = o.col[0][k] * (1.0f / 255.0f);
            d->col[1][k] = o.col[1][k] * (1.0f / 255.0f);
        }
        memcpy(d->tex, o.tex, sizeof(d->tex));
    }
    {
        const CxGxVertex *t = s_hwVtx;
        CxGxVertex *out = s_hwTri;
        switch (prim)
        {
        case 0: case 1:
            for (i = 0; i + 3 < n; i += 4)
            {
                out[m++] = t[i], out[m++] = t[i + 1], out[m++] = t[i + 2];
                out[m++] = t[i], out[m++] = t[i + 2], out[m++] = t[i + 3];
            }
            break;
        case 2:
            for (i = 0; i + 2 < n; i += 3) out[m++] = t[i], out[m++] = t[i + 1], out[m++] = t[i + 2];
            break;
        case 3:
            for (i = 2; i < n; i++)
            {
                if (i & 1) out[m++] = t[i - 1], out[m++] = t[i - 2], out[m++] = t[i];
                else out[m++] = t[i - 2], out[m++] = t[i - 1], out[m++] = t[i];
            }
            break;
        case 4:
            for (i = 2; i < n; i++) out[m++] = t[0], out[m++] = t[i - 1], out[m++] = t[i];
            break;
        case 5: case 6:
            half = (float)(bp[BP_SU_LPSIZE] & 0xFF) / 12.0f;
            for (i = 1; i < n; i += prim == 5 ? 2 : 1)
                if (t[i - 1].pos[3] > 0 && t[i].pos[3] > 0)
                {
                    hw_quad(&t[i - 1], &t[i], half, 0, out + m);
                    m += 6;
                }
            break;
        default:
            half = (float)((bp[BP_SU_LPSIZE] >> 8) & 0xFF) / 12.0f;
            for (i = 0; i < n; i++)
                if (t[i].pos[3] > 0)
                {
                    hw_quad(&t[i], &t[i], half, 1, out + m);
                    m += 6;
                }
            break;
        }
    }
    t2 = DCLK ? DCLK() : 0;
    if (m) be->draw(be->user, pp, s_hwTri, m);
    if (DCLK)
    {
        s->gpu.ticksPipe += t1 - t0;
        s->gpu.ticksVertices += t2 - t1;
        s->gpu.ticksBackend += DCLK() - t2;
    }
    s->gpu.hwDraws++;
    s->gpu.hwVertices += n;
    if (s_zfSeen && prim < 5 && !((pp->genMode >> 19) & 1)) zslope_update(s, data0, vat, n);
}
