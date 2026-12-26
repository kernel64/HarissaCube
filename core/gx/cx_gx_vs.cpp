// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_gx.h"

#include <stdarg.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#include "../hw/cx_hw.h"

enum
{
    XF_NUMCHAN = 0x1009, XF_AMBIENT0 = 0x100A, XF_MATERIAL0 = 0x100C, XF_COLOR0 = 0x100E, XF_ALPHA0 = 0x1010,
    XF_DUALTEX = 0x1012, XF_MATIDX_A = 0x1018, XF_MATIDX_B = 0x1019, XF_VIEWPORT = 0x101A, XF_PROJ = 0x1020,
    XF_PROJ_TYPE = 0x1026, XF_NUMTEXGEN = 0x103F, XF_TEXMTXINFO = 0x1040, XF_POSTMTXINFO = 0x1050,
    XF_NORMAL_MTX = 0x0400, XF_POST_MTX = 0x0500, XF_LIGHTS = 0x0600,
    BP_SCISSOR_OFFSET = 0x59
};

u32 cx_gx_vs_stride(u32 inputs)
{
    u32 m = inputs & (CX_VS_NRM | CX_VS_COL0 | CX_VS_COL1 | (0xFFu * CX_VS_TEX0)), n;
    m = m - ((m >> 1) & 0x55555555u);
    m = (m & 0x33333333u) + ((m >> 2) & 0x33333333u);
    m = (m + (m >> 4)) & 0x0F0F0F0Fu;
    n = (m * 0x01010101u) >> 24;
    n += 1 + ((inputs & CX_VS_TEXIDX) ? 2 : 0) + ((inputs & CX_VS_POINT) ? 1 : 0) + ((inputs & (CX_VS_LINE | CX_VS_MIXED)) ? 2 : 0);
    return n * 16;
}

static void rgba(u32 v, float *out)
{
    out[0] = (float)(v >> 24) / 255.0f;
    out[1] = (float)((v >> 16) & 0xFF) / 255.0f;
    out[2] = (float)((v >> 8) & 0xFF) / 255.0f;
    out[3] = (float)(v & 0xFF) / 255.0f;
}

void cx_gx_vs_xf_written(CxGx *gx, u32 addr, u32 count)
{
    u32 a, end = addr + count;
    if (end > XF_POST_MTX && addr < XF_LIGHTS) gx->xfRegGen++;
    if (end > 0x1000 && !(addr >= XF_MATIDX_A && end <= XF_MATIDX_B + 1)) gx->xfRegGen++;
    for (a = addr; a < end && a < CX_XF_SIZE; a++)
    {
        if (a < 0x100)
        {
            gx->vsConst[a >> 2][a & 3] = gx->xff[a];
            gx->vsDirtyMtx |= 1ull << (a >> 2);
        }
        else if (a >= XF_NORMAL_MTX && a < XF_NORMAL_MTX + 96)
        {
            u32 q = (a - XF_NORMAL_MTX) / 3;
            gx->vsConst[64 + q][(a - XF_NORMAL_MTX) % 3] = gx->xff[a];
            gx->vsDirtyNrm |= 1u << q;
        }
        else if (a >= XF_LIGHTS && a < XF_LIGHTS + 128)
        {
            u32 i = (a - XF_LIGHTS) >> 4, w = a & 15;
            float *c = gx->vsConst[96 + 5 * i];
            if (w == 3) rgba(gx->xf[a], c);
            else if (w >= 4 && w < 7) c[4 + w - 4] = gx->xff[a];
            else if (w >= 7 && w < 10) c[8 + w - 7] = gx->xff[a];
            else if (w >= 10 && w < 13) c[12 + w - 10] = gx->xff[a];
            else if (w >= 13) c[16 + w - 13] = gx->xff[a];
            gx->vsDirtyMisc |= 1u << i;
        }
    }
}

int g_cxGxHugeDrop = 1;

void cx_gx_vs_setup(CxSystem *s, u32 vat, CxGxVsKey *k)
{
    CxGx *gx = s->gx;
    const u32 *xf = gx->xf, *bp = s->gpu.bpRegs;
    u32 lo = s->gpu.vcdLo, hi = s->gpu.vcdHi, i, j, matA = xf[XF_MATIDX_A], matB = xf[XF_MATIDX_B];
    float m[40][4];
    float offx = (float)((bp[BP_SCISSOR_OFFSET] & 0x3FF) * 2), offy = (float)(((bp[BP_SCISSOR_OFFSET] >> 10) & 0x3FF) * 2);
    (void)vat;
    memset(k, 0, sizeof(*k));
    if ((lo >> 11) & 3) k->inputs |= CX_VS_NRM;
    if ((lo >> 13) & 3) k->inputs |= CX_VS_COL0;
    if ((lo >> 15) & 3) k->inputs |= CX_VS_COL1;
    for (i = 0; i < 8; i++)
        if ((hi >> (2 * i)) & 3) k->inputs |= CX_VS_TEX0 << i;
    if (lo & 0x1FE) k->inputs |= CX_VS_TEXIDX;
    k->numTexGen = xf[XF_NUMTEXGEN] & 15;
    if (k->numTexGen > 8) k->numTexGen = 8;
    k->numChan = xf[XF_NUMCHAN] & 3;
    for (i = 0; i < 2; i++)
    {
        k->color[i] = xf[XF_COLOR0 + i] & 0x7FFF;
        k->alpha[i] = xf[XF_ALPHA0 + i] & 0x7FFF;
    }
    k->dualTex = xf[XF_DUALTEX] & 1;
    for (i = 0; i < k->numTexGen; i++)
    {
        k->texInfo[i] = xf[XF_TEXMTXINFO + i] & 0x3FFFF;
        if (k->dualTex && ((xf[XF_POSTMTXINFO + i] >> 8) & 1)) k->postNormalize |= 1u << i;
    }
    k->projOrtho = xf[XF_PROJ_TYPE] & 1;
    k->pnIdx = lo & 1;
    {
        const u32 *w = &k->inputs;
        u32 n = (u32)(offsetof(CxGxVsKey, keyEnd) / 4);
        u64 h = 0xCBF29CE484222325ull;
        for (i = 0; i < n; i++)
        {
            h ^= w[i];
            h *= 0x100000001B3ull;
        }
        k->hash = h;
    }
    memset(m, 0, sizeof(m));
    for (i = 0; i < 8; i++)
    {
        u32 base = XF_POST_MTX + (xf[XF_POSTMTXINFO + i] & 63) * 4;
        for (j = 0; j < 3; j++)
            if (base + 4 * j + 4 <= XF_LIGHTS) memcpy(m[3 * i + j], &gx->xff[base + 4 * j], 16);
    }
    for (i = 0; i < 2; i++)
    {
        rgba(xf[XF_MATERIAL0 + i], m[24 + i]);
        rgba(xf[XF_AMBIENT0 + i], m[26 + i]);
    }
    memcpy(m[28], &gx->xff[XF_PROJ], 16);
    if (g_cxGxWidescreen && !(xf[XF_PROJ_TYPE] & 1))
    {
        m[28][0] *= 0.75f;
        m[28][1] *= 0.75f;
    }
    m[29][0] = gx->xff[XF_PROJ + 4];
    m[29][1] = gx->xff[XF_PROJ + 5];
    m[30][0] = gx->xff[XF_VIEWPORT] * (2.0f / CX_EFB_W);
    m[30][1] = (gx->xff[XF_VIEWPORT + 3] - offx) * (2.0f / CX_EFB_W) - 1.0f;
    m[30][2] = -gx->xff[XF_VIEWPORT + 1] * (2.0f / CX_EFB_H);
    m[30][3] = 1.0f - (gx->xff[XF_VIEWPORT + 4] - offy) * (2.0f / CX_EFB_H);
    m[31][0] = gx->xff[XF_VIEWPORT + 2] * (1.0f / 16777216.0f);
    m[31][1] = gx->xff[XF_VIEWPORT + 5] * (1.0f / 16777216.0f);
    {
        u32 nan = 0x7FC00000u;
        memcpy(&m[31][2], &nan, 4);
    }
    memcpy(m[35], gx->vsConst[171], sizeof(m[35]));
    m[32][0] = (float)(matA & 63);
    for (i = 0; i < 8; i++)
    {
        u32 r = i < 4 ? (matA >> (6 + 6 * i)) & 63 : (matB >> (6 * (i - 4))) & 63;
        m[32 + (i + 1) / 4][(i + 1) & 3] = (float)r;
    }
    if (!cx_same_words(m, gx->vsConst[136], sizeof(m)))
    {
        memcpy(gx->vsConst[136], m, sizeof(m));
        gx->vsDirtyMisc |= 0x100;
    }
}

void cx_gx_vs_matidx(CxSystem *s)
{
    CxGx *gx = s->gx;
    u32 matA = gx->xf[XF_MATIDX_A], matB = gx->xf[XF_MATIDX_B], i;
    float m[3][4];
    memset(m, 0, sizeof(m));
    m[0][0] = (float)(matA & 63);
    for (i = 0; i < 8; i++)
    {
        u32 r = i < 4 ? (matA >> (6 + 6 * i)) & 63 : (matB >> (6 * (i - 4))) & 63;
        m[(i + 1) / 4][(i + 1) & 3] = (float)r;
    }
    if (!cx_same_words(m, gx->vsConst[168], sizeof(m)))
    {
        memcpy(gx->vsConst[168], m, sizeof(m));
        gx->vsDirtyMisc |= 0x100;
    }
}

struct Src
{
    char *p;
    u32 len, size;
    int overflow;
};

static void put(Src *s, const char *fmt, ...)
{
    va_list ap;
    int n;
    if (s->overflow) return;
    va_start(ap, fmt);
    n = vsnprintf(s->p + s->len, s->size - s->len, fmt, ap);
    va_end(ap);
    if (n < 0 || (u32)n >= s->size - s->len)
    {
        s->overflow = 1;
        return;
    }
    s->len += (u32)n;
}

static void light(Src *s, u32 ctrl, const char *mat, const char *amb, const char *out, const char *comps)
{
    u32 mask = ((ctrl >> 2) & 15) | (((ctrl >> 11) & 15) << 4), diff = (ctrl >> 7) & 3, attnf = (ctrl >> 9) & 3, i;
    if (!((ctrl >> 1) & 1))
    {
        put(s, "  %s.%s = %s.%s;\n", out, comps, mat, comps);
        return;
    }
    put(s, "  { float4 sum = floor(%s * 255.0 + 0.5);\n", amb);
    for (i = 0; i < 8; i++)
    {
        if (!(mask & (1u << i))) continue;
        put(s, "    { float3 ld = cL[%u].xyz - p; float d2 = dot(ld, ld); float dist = sqrt(d2);\n", 5 * i + 3);
        put(s, "      float3 dir = dist > 0.0 ? ld / dist : ld; float att = 1.0;\n");
        if (attnf == 3)
            put(s, "      { float cs = max(dot(dir, cL[%u].xyz), 0.0); float an = dot(cL[%u].xyz, float3(1.0, cs, cs * cs));\n"
                   "        float ad = dot(cL[%u].xyz, float3(1.0, dist, d2)); att = an < 0.0 ? 0.0 : (ad != 0.0 ? an / ad : (an > 0.0 ? 1.0 : 0.0)); }\n",
                5 * i + 4, 5 * i + 1, 5 * i + 2);
        else if (attnf == 1)
            put(s, "      { float h = dot(n, cL[%u].xyz); if (h < 0.0 || dot(n, dir) < 0.0) h = 0.0;\n"
                   "        float3 kd = cL[%u].xyz;%s\n"
                   "        float an = dot(cL[%u].xyz, float3(1.0, h, h * h)); float ad = dot(kd, float3(1.0, h, h * h));\n"
                   "        att = an < 0.0 ? 0.0 : (ad != 0.0 ? an / ad : (an > 0.0 ? 1.0 : 0.0)); }\n",
                5 * i + 4, 5 * i + 2, diff != 0 ? " if (dot(kd, kd) > 0.0) kd = normalize(kd);" : "", 5 * i + 1);
        if (diff == 0) put(s, "      float4 lt = att * cL[%u] * 255.0;\n", 5 * i);
        else if (diff == 1) put(s, "      float4 lt = att * dot(dir, n) * cL[%u] * 255.0;\n", 5 * i);
        else put(s, "      float4 lt = att * max(dot(dir, n), 0.0) * cL[%u] * 255.0;\n", 5 * i);
        put(s, "      sum += sign(lt) * floor(abs(lt) + 0.5); }\n");
    }
    put(s, "    sum = clamp(sum, 0.0, 255.0);\n"
           "    %s.%s = (floor(floor(%s * 255.0 + 0.5) * (sum + floor(sum / 128.0)) / 256.0) / 255.0).%s; }\n",
        out, comps, mat, comps);
}

static void line_other_end(Src *s, const CxGxVsKey *k)
{
    put(s, "    float4 od = (i.oth + cDec[0]) * cDec[1]; int pn2 = %s; float4 q4 = float4(od.xyz, 1.0);\n"
           "    float3 p2 = float3(dot(cM[pn2], q4), dot(cM[pn2 + 1], q4), dot(cM[pn2 + 2], q4));\n",
        k->pnIdx ? "(int)od.w" : "pn");
    if (k->projOrtho)
        put(s, "    float4 c2 = float4(cProj[0].x * p2.x + cProj[0].y, cProj[0].z * p2.y + cProj[0].w, 0.0, 1.0);\n");
    else
        put(s, "    float4 c2 = float4(cProj[0].x * p2.x + cProj[0].y * p2.z, cProj[0].z * p2.y + cProj[0].w * p2.z, 0.0, -p2.z);\n");
    put(s, "    if (c2.w <= 0.0) ok = 0.0;\n"
           "    float2 b = float2(c2.x * cClip[0].x + c2.w * cClip[0].y, c2.y * cClip[0].z + c2.w * cClip[0].w) / c2.w;\n"
           "    float2 dd = (b - a) * float2(%u.0, %u.0);\n",
        (u32)CX_EFB_W, (u32)CX_EFB_H);
}

u32 cx_gx_vs_source(const CxGxVsKey *k, char *out, u32 size)
{
    Src s;
    u32 i, slot = 1, ch;
    s.p = out;
    s.len = 0;
    s.size = size;
    s.overflow = 0;
    if (!size) return 0;
    put(&s, "float4 cM[64] : register(c0);\nfloat4 cN[32] : register(c64);\nfloat4 cL[40] : register(c96);\n"
            "float4 cPost[24] : register(c136);\nfloat4 cMat[2] : register(c160);\nfloat4 cAmb[2] : register(c162);\n"
            "float4 cProj[2] : register(c164);\nfloat4 cClip[2] : register(c166);\nfloat4 cIdx[4] : register(c168);\n"
            "float4 cDec[28] : register(c176);\n");
    if (k->inputs & CX_VS_MERGE) put(&s, "float4 cP[42] : register(c212);\n");
    put(&s, "struct VIN { float4 pos : POSITION;");
    if (k->inputs & CX_VS_NRM) put(&s, " float4 nrm : NORMAL;");
    if (k->inputs & CX_VS_COL0) put(&s, " float4 c0 : COLOR0;");
    if (k->inputs & CX_VS_COL1) put(&s, " float4 c1 : COLOR1;");
    for (i = 0; i < 8; i++)
        if (k->inputs & (CX_VS_TEX0 << i)) put(&s, " float4 t%u : TEXCOORD%u;", i, i);
    if (k->inputs & CX_VS_TEXIDX) put(&s, " float4 ia : BLENDINDICES0; float4 ib : BLENDINDICES1;");
    if (k->inputs & (CX_VS_POINT | CX_VS_LINE | CX_VS_MIXED)) put(&s, " float4 ex : TANGENT0;");
    if (k->inputs & (CX_VS_LINE | CX_VS_MIXED)) put(&s, " float4 oth : BINORMAL0;");
    put(&s, " };\nstruct VOUT { float4 pos : POSITION; float4 c0 : COLOR0; float4 c1 : COLOR1;");
    for (i = 0; i < k->numTexGen; i++) put(&s, " float3 t%u : TEXCOORD%u;", i, i);
    put(&s, " float4 zw : TEXCOORD8; };\n");
    (void)slot;
    put(&s, "VOUT main(VIN i) {\n  VOUT o;\n");
    {
        u32 e = 1;
        put(&s, "  i.pos = (i.pos + cDec[0]) * cDec[1];\n");
        if (k->inputs & CX_VS_NRM) put(&s, "  i.nrm = (i.nrm + cDec[%u]) * cDec[%u];\n", 2 * e, 2 * e + 1), e++;
        if (k->inputs & CX_VS_COL0) put(&s, "  i.c0 = (i.c0 + cDec[%u]) * cDec[%u];\n", 2 * e, 2 * e + 1), e++;
        if (k->inputs & CX_VS_COL1) put(&s, "  i.c1 = (i.c1 + cDec[%u]) * cDec[%u];\n", 2 * e, 2 * e + 1), e++;
        for (i = 0; i < 8; i++)
            if (k->inputs & (CX_VS_TEX0 << i)) put(&s, "  i.t%u = (i.t%u + cDec[%u]) * cDec[%u];\n", i, i, 2 * e, 2 * e + 1), e++;
        if (k->inputs & CX_VS_TEXIDX)
            put(&s, "  i.ia = (i.ia + cDec[%u]) * cDec[%u];\n  i.ib = (i.ib + cDec[%u]) * cDec[%u];\n", 2 * e, 2 * e + 1,
                2 * e + 2, 2 * e + 3);
    }
    put(&s, k->pnIdx ? "  float pf = i.pos.w;" : "  float pf = cIdx[0].x;");
    if (k->inputs & CX_VS_MERGE)
    {
        put(&s, "  int pn = (int)pf; int sl = (int)(i.pos.w + 0.5) * 6; float4 p4 = float4(i.pos.xyz, 1.0);\n"
                "  float3 p = float3(dot(cP[sl], p4), dot(cP[sl + 1], p4), dot(cP[sl + 2], p4));\n"
                "  float3 n = float3(0.0, 0.0, 1.0);\n");
        if (k->inputs & CX_VS_NRM)
            put(&s, "  { float3 nn = float3(dot(cP[sl + 3].xyz, i.nrm.xyz), dot(cP[sl + 4].xyz, i.nrm.xyz), dot(cP[sl + 5].xyz, i.nrm.xyz));\n"
                    "    float len = length(nn); n = len > 0.0 ? nn / len : nn; }\n");
    }
    else
        put(&s, "  int pn = (int)pf; float4 p4 = float4(i.pos.xyz, 1.0);\n"
                "  float3 p = float3(dot(cM[pn], p4), dot(cM[pn + 1], p4), dot(cM[pn + 2], p4));\n"
                "  float3 n = float3(0.0, 0.0, 1.0);\n");
    if ((k->inputs & CX_VS_NRM) && !(k->inputs & CX_VS_MERGE))
        put(&s, "  { int q = (int)(pf - 32.0 * floor(pf / 32.0));\n"
                "    float3 nn = float3(dot(cN[q].xyz, i.nrm.xyz), dot(cN[q + 1].xyz, i.nrm.xyz), dot(cN[q + 2].xyz, i.nrm.xyz));\n"
                "    float len = length(nn); n = len > 0.0 ? nn / len : nn; }\n");
    if (k->projOrtho)
        put(&s, "  float4 c = float4(cProj[0].x * p.x + cProj[0].y, cProj[0].z * p.y + cProj[0].w, cProj[1].x * p.z + cProj[1].y, 1.0);\n");
    else
        put(&s, "  float4 c = float4(cProj[0].x * p.x + cProj[0].y * p.z, cProj[0].z * p.y + cProj[0].w * p.z, cProj[1].x * p.z + cProj[1].y, -p.z);\n");
    put(&s, "  o.pos = float4(c.x * cClip[0].x + c.w * cClip[0].y, c.y * cClip[0].z + c.w * cClip[0].w,\n"
            "                 min(c.z * 0.9999999 + c.w, c.w), c.w);\n"
            "  o.zw = float4(c.z * cClip[1].x + c.w * cClip[1].y, c.w, c.w * (1.0 - cClip[1].y) - c.z * cClip[1].x, 0.0);\n");
    if (k->projOrtho && g_cxGxHugeDrop)
    {
        put(&s, "  if (max(abs(o.pos.x), abs(o.pos.y)) > 65536.0) o.pos = cClip[1].zzzz;\n");
    }
    if (k->inputs & (CX_VS_POINT | CX_VS_LINE))
    {
        put(&s, "  { float4 P = o.pos; float ok = c.w > 0.0 ? 1.0 : 0.0; float2 a = P.xy / P.w; float2 off;\n");
        if (k->inputs & CX_VS_POINT)
            put(&s, "    off = i.ex.xy * cIdx[3].xy;\n");
        else
        {
            line_other_end(&s, k);
            put(&s, "    off = abs(dd.x) >= abs(dd.y) ? float2(0.0, i.ex.x * cIdx[3].y) : float2(-i.ex.x * cIdx[3].x, 0.0);\n");
        }
        put(&s, "    o.pos = ok > 0.0 ? float4(a + off, P.z / P.w, 1.0) : float4(0.0, 0.0, 0.0, 1.0);\n"
                "    o.zw = float4(o.zw.x / P.w, 1.0, o.zw.z / P.w, 0.0); }\n");
    }
    else if (k->inputs & CX_VS_MIXED)
    {
        put(&s, "  if (i.ex.z > 0.5) { float4 P = o.pos; float ok = c.w > 0.0 ? 1.0 : 0.0; float2 a = P.xy / P.w;\n"
                "    float2 hw = i.ex.w * float2(%.9f, %.9f); float2 off = i.ex.xy * hw;\n"
                "    if (i.ex.z > 1.5) {\n", 2.0 / CX_EFB_W, 2.0 / CX_EFB_H);
        line_other_end(&s, k);
        put(&s, "    off = abs(dd.x) >= abs(dd.y) ? float2(0.0, i.ex.x * hw.y) : float2(-i.ex.x * hw.x, 0.0); }\n"
                "    o.pos = ok > 0.0 ? float4(a + off, P.z / P.w, 1.0) : float4(0.0, 0.0, 0.0, 1.0);\n"
                "    o.zw = float4(o.zw.x / P.w, 1.0, o.zw.z / P.w, 0.0); }\n");
    }
    put(&s, "  float4 vc0 = %s; float4 vc1 = %s;\n", (k->inputs & CX_VS_COL0) ? "i.c0" : "float4(1.0, 1.0, 1.0, 1.0)",
        (k->inputs & CX_VS_COL1) ? "i.c1" : (k->inputs & CX_VS_COL0) ? "i.c0" : "float4(1.0, 1.0, 1.0, 1.0)");
    for (ch = 0; ch < 2; ch++)
    {
        u32 cc = k->color[ch], ac = k->alpha[ch];
        char mat[64], amb[64], outc[8];
        sprintf(outc, "o.c%u", ch);
        sprintf(mat, "float4(%s.rgb, cMat[%u].a)", (cc & 1) ? (ch ? "vc1" : "vc0") : (ch ? "cMat[1]" : "cMat[0]"), ch);
        sprintf(amb, "float4(%s.rgb, cAmb[%u].a)", (cc & 0x40) ? (ch ? "vc1" : "vc0") : (ch ? "cAmb[1]" : "cAmb[0]"), ch);
        put(&s, "  { float4 mat = %s; float4 amb = %s;\n", mat, amb);
        light(&s, cc, "mat", "amb", outc, "rgb");
        put(&s, "  }\n");
        sprintf(mat, "float4(cMat[%u].rgb, %s.a)", ch, (ac & 1) ? (ch ? "vc1" : "vc0") : (ch ? "cMat[1]" : "cMat[0]"));
        sprintf(amb, "float4(cAmb[%u].rgb, %s.a)", ch, (ac & 0x40) ? (ch ? "vc1" : "vc0") : (ch ? "cAmb[1]" : "cAmb[0]"));
        put(&s, "  { float4 mat = %s; float4 amb = %s;\n", mat, amb);
        light(&s, ac, "mat", "amb", outc, "a");
        put(&s, "  }\n");
    }
    for (i = 0; i < k->numTexGen; i++)
    {
        u32 info = k->texInfo[i], type = (info >> 4) & 7, row = (info >> 7) & 31;
        char idx[48];
        if (type == 2 || type == 3)
        {
            put(&s, "  o.t%u = float3(o.c0.r, o.c0.g, 1.0);\n", i);
            continue;
        }
        if (type == 1)
        {
            u32 from = (info >> 12) & 7;
            if (from < i) put(&s, "  o.t%u = o.t%u;\n", i, from);
            else put(&s, "  o.t%u = float3(0.0, 0.0, 1.0);\n", i);
            continue;
        }
        put(&s, "  { float4 src = float4(0.0, 0.0, 1.0, 1.0);\n");
        if (row == 0) put(&s, "    src.xyz = i.pos.xyz;\n");
        else if (row == 1 && (k->inputs & CX_VS_NRM)) put(&s, "    src.xyz = i.nrm.xyz;\n");
        else if (row >= 5 && row <= 12 && (k->inputs & (CX_VS_TEX0 << (row - 5)))) put(&s, "    src.xy = i.t%u.xy;\n", row - 5);
        if (!((info >> 2) & 1)) put(&s, "    src.z = 1.0;\n");
        if (k->inputs & CX_VS_TEXIDX) sprintf(idx, "i.%s.%c", i < 4 ? "ia" : "ib", "xyzw"[i & 3]);
        else sprintf(idx, "cIdx[%u].%c", (i + 1) / 4, "xyzw"[(i + 1) & 3]);
        if (k->inputs & CX_VS_MERGE)
            put(&s, "    int tm = (int)%s; float4 m0 = cM[tm], m1 = cM[tm + 1], m2 = cM[tm + 2];\n"
                    "    if (tm == pn) { m0 = cP[sl]; m1 = cP[sl + 1]; m2 = cP[sl + 2]; }\n"
                    "    float3 t = float3(dot(m0, src), dot(m1, src), %s);\n", idx, ((info >> 1) & 1) ? "dot(m2, src)" : "1.0");
        else
            put(&s, "    int tm = (int)%s; float3 t = float3(dot(cM[tm], src), dot(cM[tm + 1], src), %s);\n", idx,
                ((info >> 1) & 1) ? "dot(cM[tm + 2], src)" : "1.0");
        if (k->dualTex)
        {
            put(&s, "    float4 q = float4(t, 1.0);\n");
            if ((k->postNormalize >> i) & 1) put(&s, "    { float len = length(q.xyz); if (len > 0.0) q.xyz /= len; }\n");
            put(&s, "    t = float3(dot(cPost[%u], q), dot(cPost[%u], q), dot(cPost[%u], q));\n", 3 * i, 3 * i + 1, 3 * i + 2);
        }
        put(&s, "    if (t.z == 0.0) t.xy = clamp(t.xy * 0.5, -1.0, 1.0);\n");
        put(&s, "    o.t%u = t; }\n", i);
    }
    put(&s, "  return o;\n}\n");
    return s.overflow ? 0 : s.len;
}

u32 cx_gx_vs_fetch_source(const CxGxVsKey *k, const CxGxFetch *f, char *out, u32 size)
{
    static const char *const kMain = "VOUT main(VIN i) {\n  VOUT o;\n";
    const char *names[16];
    char *tmp;
    const char *vin, *mainAt;
    u32 nElems = 0, i, used = 1, len;
    Src s;
    if (!size) return 0;
    tmp = (char *)malloc(size);
    if (!tmp) return 0;
    len = cx_gx_vs_source(k, tmp, size);
    vin = len ? strstr(tmp, "struct VIN") : NULL;
    mainAt = len ? strstr(tmp, kMain) : NULL;
    if (!vin || !mainAt)
    {
        free(tmp);
        return 0;
    }
    names[nElems++] = "pos";
    if (k->inputs & CX_VS_NRM) names[nElems++] = "nrm";
    if (k->inputs & CX_VS_COL0) names[nElems++] = "c0";
    if (k->inputs & CX_VS_COL1) names[nElems++] = "c1";
    {
        static const char *const tn[8] = { "t0", "t1", "t2", "t3", "t4", "t5", "t6", "t7" };
        for (i = 0; i < 8; i++)
            if (k->inputs & (CX_VS_TEX0 << i)) names[nElems++] = tn[i];
    }
    if (k->inputs & CX_VS_TEXIDX)
    {
        names[nElems++] = "ia";
        names[nElems++] = "ib";
    }
    for (i = 0; i < f->nOps; i++)
        if (f->op[i].type >= 2) used |= 2u << f->op[i].array;
    s.p = out;
    s.len = 0;
    s.size = size;
    s.overflow = 0;
    put(&s, "%.*s", (int)(vin - tmp), tmp);
    put(&s, "float4 cF[7] : register(c204);\n");
    for (i = 0; i < 13; i++)
    {
        char usage[16];
        if (!((used >> i) & 1)) continue;
        if (i == 0) strcpy(usage, "position0");
        else sprintf(usage, "texcoord%u", i - 1);
        put(&s, "void fb%u(float a, out float4 lo, out float4 hi) { float d = floor(a * 0.25); float r = a - d * 4.0;\n"
                "  float d1 = d + 1.0, d2 = d + 2.0; float4 v0, v1, v2;\n"
                "  asm { vfetch v0, d, %s };\n  asm { vfetch v1, d1, %s };\n  asm { vfetch v2, d2, %s };\n"
                "  if (r < 0.5) { lo = v0; hi = v1; } else if (r < 1.5) { lo = float4(v0.yzw, v1.x); hi = float4(v1.yzw, v2.x); }\n"
                "  else if (r < 2.5) { lo = float4(v0.zw, v1.xy); hi = float4(v1.zw, v2.xy); } else { lo = float4(v0.w, v1.xyz); hi = float4(v1.w, v2.xyz); } }\n"
                "void fs%u(float a, out float4 lo, out float4 hi) { float d = floor(a * 0.25); float r = a - d * 4.0;\n"
                "  float d1 = d + 1.0; float4 v0, v1;\n"
                "  asm { vfetch v0, d, %s };\n  asm { vfetch v1, d1, %s };\n"
                "  if (r < 0.5) { lo = v0; hi = v1; } else if (r < 1.5) { lo = float4(v0.yzw, v1.x); hi = float4(v1.yzw, 0.0); }\n"
                "  else if (r < 2.5) { lo = float4(v0.zw, v1.xy); hi = float4(v1.zw, 0.0, 0.0); } else { lo = float4(v0.w, v1.xyz); hi = float4(v1.w, 0.0, 0.0, 0.0); } }\n",
            i, usage, usage, usage, i, usage, usage);
    }
    put(&s, "%.*s", (int)(mainAt - vin), vin);
    put(&s, "VOUT main(int vi : INDEX) {\n  VOUT o;\n  VIN i;\n  float rv = (float)vi * %u.0;\n", f->vtxBytes);
    for (i = 0; i < nElems && 4 * i + 3 < 60; i++)
        put(&s, "  i.%s = float4(%.9g, %.9g, %.9g, %.9g);\n", names[i], f->init[4 * i], f->init[4 * i + 1], f->init[4 * i + 2],
            f->init[4 * i + 3]);
    for (i = 0; i < (f->vtxBytes + 7) / 8; i++) put(&s, "  float4 R%ul, R%uh; fb0(rv + %u.0, R%ul, R%uh);\n", i, i, 8 * i, i, i);
    for (i = 0; i < f->nOps; i++)
    {
        const CxGxFetchOp *op = &f->op[i];
        static const char comp[4] = { 'x', 'y', 'z', 'w' };
        static const u32 colorBytes[8] = { 2, 3, 4, 2, 3, 4, 4, 4 };
        u32 st = op->type >= 2 ? 1u + op->array : 0, j, len, c0;
        char b[12][24];
        const char *el;
        if (op->out == 0xFF || op->out / 4 >= nElems) continue;
        el = names[op->out / 4];
        c0 = op->out & 3;
        if (op->kind == 0)
        {
            u32 r = op->rawOff;
            put(&s, "  { float b = R%u%c.%c; i.%s.%c = 8388608.0 + b - floor(b / 64.0) * 64.0; }\n", r / 8, (r & 7) < 4 ? 'l' : 'h',
                comp[r & 3], el, comp[c0]);
            continue;
        }
        len = op->kind == 3 ? colorBytes[op->fmt] : (op->kind == 2 ? 3u : op->count) * (op->fmt >= 2 ? 2u : 1u);
        if (len > 8) len = 8;
        if (op->type >= 2)
        {
            u32 r = op->rawOff;
            if (op->type == 2)
                put(&s, "  float ix%u = R%u%c.%c;\n", i, r / 8, (r & 7) < 4 ? 'l' : 'h', comp[r & 3]);
            else
                put(&s, "  float ix%u = R%u%c.%c * 256.0 + R%u%c.%c;\n", i, r / 8, (r & 7) < 4 ? 'l' : 'h', comp[r & 3], (r + 1) / 8,
                    ((r + 1) & 7) < 4 ? 'l' : 'h', comp[(r + 1) & 3]);
            put(&s, "  float4 E%ul, E%uh; f%c%u(ix%u * cF[%u].%c + cF[%u].%c, E%ul, E%uh);\n", i, i, len <= 5 ? 's' : 'b', st, i,
                st / 2, (st & 1) ? 'w' : 'y', st / 2, (st & 1) ? 'z' : 'x', i, i);
            for (j = 0; j < len; j++) sprintf(b[j], "E%u%c.%c", i, j < 4 ? 'l' : 'h', comp[j & 3]);
        }
        else
            for (j = 0; j < len; j++)
            {
                u32 r = op->rawOff + j;
                sprintf(b[j], "R%u%c.%c", r / 8, (r & 7) < 4 ? 'l' : 'h', comp[r & 3]);
            }
        if (op->kind == 3)
        {
            put(&s, "  { float b0 = %s, b1 = %s", b[0], b[1]);
            if (len >= 3) put(&s, ", b2 = %s", b[2]);
            if (len >= 4) put(&s, ", b3 = %s", b[3]);
            put(&s, ";\n    float4 c;\n");
            switch (op->fmt)
            {
            case 0:
                put(&s, "    float v = b0 * 256.0 + b1; float r5 = floor(v / 2048.0), g6 = floor(v / 32.0) - floor(v / 2048.0) * 64.0,\n"
                        "      b5 = v - floor(v / 32.0) * 32.0;\n"
                        "    c = float4(r5 * 8.0 + floor(r5 / 4.0), g6 * 4.0 + floor(g6 / 16.0), b5 * 8.0 + floor(b5 / 4.0), 255.0);\n");
                break;
            case 1: case 2:
                put(&s, "    c = float4(b0, b1, b2, 255.0);\n");
                break;
            case 3:
                put(&s, "    c = float4(floor(b0 / 16.0), b0 - floor(b0 / 16.0) * 16.0, floor(b1 / 16.0), b1 - floor(b1 / 16.0) * 16.0) * 17.0;\n");
                break;
            case 4:
                put(&s, "    float v = b0 * 65536.0 + b1 * 256.0 + b2;\n"
                        "    float4 q = float4(floor(v / 262144.0), floor(v / 4096.0) - floor(v / 262144.0) * 64.0,\n"
                        "      floor(v / 64.0) - floor(v / 4096.0) * 64.0, v - floor(v / 64.0) * 64.0);\n"
                        "    c = q * 4.0 + floor(q / 16.0);\n");
                break;
            default:
                put(&s, "    c = float4(b0, b1, b2, b3);\n");
                break;
            }
            put(&s, "    i.%s = 8388608.0 + c; }\n", el);
            continue;
        }
        for (j = 0; j < op->count && c0 + j < 4 && (op->fmt >= 2 ? 2 * j + 1 : j) < len; j++)
        {
            switch (op->fmt)
            {
            case 0: put(&s, "  i.%s.%c = 8388608.0 + %s;\n", el, comp[c0 + j], b[j]); break;
            case 1: put(&s, "  { float t = %s; i.%s.%c = 8388608.0 + (t < 128.0 ? t + 128.0 : t - 128.0); }\n", b[j], el, comp[c0 + j]); break;
            case 2: put(&s, "  i.%s.%c = 8388608.0 + %s * 256.0 + %s;\n", el, comp[c0 + j], b[2 * j], b[2 * j + 1]); break;
            default: put(&s, "  { float t = %s * 256.0 + %s; i.%s.%c = 8388608.0 + (t < 32768.0 ? t + 32768.0 : t - 32768.0); }\n",
                         b[2 * j], b[2 * j + 1], el, comp[c0 + j]); break;
            }
        }
    }
    put(&s, "%s", mainAt + strlen(kMain));
    free(tmp);
    return s.overflow ? 0 : s.len;
}
