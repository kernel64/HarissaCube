// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_gx.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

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

static const char *const s_regName[4] = { "prev", "r0", "r1", "r2" };
static const char s_comp[] = "rgba";

static void konst_rgb(char *out, u32 sel)
{
    static const int frac[8] = { 255, 223, 191, 159, 128, 96, 64, 32 };
    if (sel < 8) sprintf(out, "(%.6f).xxx", frac[sel] / 255.0);
    else if (sel < 12) strcpy(out, "(0.0).xxx");
    else if (sel < 16) sprintf(out, "cK[%u].rgb", sel - 12);
    else sprintf(out, "cK[%u].%c%c%c", sel & 3, s_comp[(sel - 16) >> 2], s_comp[(sel - 16) >> 2], s_comp[(sel - 16) >> 2]);
}

static void konst_a(char *out, u32 sel)
{
    static const int frac[8] = { 255, 223, 191, 159, 128, 96, 64, 32 };
    if (sel < 8) sprintf(out, "%.6f", frac[sel] / 255.0);
    else if (sel < 16) strcpy(out, "0.0");
    else sprintf(out, "cK[%u].%c", sel & 3, s_comp[(sel - 16) >> 2]);
}

static const char *color_in(u32 i)
{
    static const char *const in[16] = { "prev.rgb", "prev.aaa", "r0.rgb", "r0.aaa", "r1.rgb", "r1.aaa", "r2.rgb", "r2.aaa",
                                        "tex.rgb", "tex.aaa", "ras.rgb", "ras.aaa", "(1.0).xxx", "(128.0/255.0).xxx",
                                        "kon.rgb", "(0.0).xxx" };
    return in[i & 15];
}

static const char *alpha_in(u32 i)
{
    static const char *const in[8] = { "prev.a", "r0.a", "r1.a", "r2.a", "tex.a", "ras.a", "kon.a", "0.0" };
    return in[i & 7];
}

int g_cxPsTevExact = 1;
static void tev_exact(Src *s, const char *res, const char *ty, const char *d, u32 bias, u32 sub, u32 scale, const char *a, const char *b,
                      const char *c)
{
    static const char *const mul[4] = { "1.0", "2.0", "4.0", "1.0" };
    const char *rb = scale == 3 ? "0.0" : sub ? "127.0" : "128.0";
    put(s, "  { %s tA = floor(%s * 255.0 + 0.5), tB = floor(%s * 255.0 + 0.5), tC = floor(%s * 255.0 + 0.5);\n", ty, a, b, c);
    put(s, "    tC += floor(tC / 128.0);\n");
    put(s, "    %s tL = floor(((tA * (256.0 - tC) + tB * tC) * %s + %s) / 256.0);\n", ty, mul[scale], rb);
    put(s, "    %s tE = floor((%s) * 255.0 + 0.5) * %s %c tL + %s * %s;\n", ty, d, mul[scale], sub ? '-' : '+',
        bias == 1 ? "128.0" : bias == 2 ? "-128.0" : "0.0", mul[scale]);
    if (scale == 3) put(s, "    tE = floor(tE * 0.5);\n");
    put(s, "    %s = tE / 255.0; }\n", res);
}

static void in8(char *out, const char *arg, u32 index, int alpha, u32 wide)
{
    int isReg = alpha ? index < 4 : index < 8;
    u32 bit = alpha ? 2 * index + 1 : index;
    sprintf(out, isReg && ((wide >> bit) & 1) ? "w8(%s)" : "saturate(%s)", arg);
}

static void alpha_cmp(char *out, u32 func, const char *a, const char *ref)
{
    static const char *const op[8] = { "", "<", "==", "<=", ">", "!=", ">=", "" };
    if (func == 0) strcpy(out, "false");
    else if (func == 7) strcpy(out, "true");
    else sprintf(out, "(%s %s %s)", a, op[func], ref);
}

int g_cxPsDepthOut;
extern int g_cxDepthCopyOld;
int g_cxPsNoDepth;
int g_cxPsIndFix = 1;
int g_cxPsDepthViz;
int g_cxPsBatchViz;

u32 cx_gx_copy_ps_source(u32 format, int intensity, int depth, int filter, int half, char *out, u32 size)
{
    Src s;
    s.p = out;
    s.len = 0;
    s.size = size;
    s.overflow = 0;
    if (!size) return 0;
    put(&s, "sampler s0 : register(s0);\nfloat4 cF : register(c0);\nfloat4 cV : register(c1);\n"
            "float4 S(float2 u) { return tex2D(s0, u)%s; }\n"
            "float4 main(float2 uv : TEXCOORD0) : COLOR0 {\n  float4 c = S(uv);\n", depth == 2 ? ".argb" : "");
    if (half)
        put(&s, "  { float2 h = float2(0.5 / %u.0, 0.5 / %u.0);\n"
                "    float4 t = floor(S(uv - h) * 255.0 + 0.5) + floor(S(uv + float2(h.x, -h.y)) * 255.0 + 0.5)"
                " + floor(S(uv + float2(-h.x, h.y)) * 255.0 + 0.5) + floor(S(uv + h) * 255.0 + 0.5);\n"
                "    c = floor(t / 4.0) / 255.0; }\n", (u32)CX_EFB_W, (u32)CX_EFB_H);
    if (filter)
        put(&s, "  float3 cp = S(float2(uv.x, max(uv.y - cV.z, cV.x))).rgb;\n"
                "  float3 cn = S(float2(uv.x, min(uv.y + cV.z, cV.y))).rgb;\n"
                "  float3 f = floor((floor(cp * 255.0 + 0.5) * cF.x + floor(c.rgb * 255.0 + 0.5) * cF.y + floor(cn * 255.0 + 0.5) * cF.z) / 64.0);\n"
                "  f = min(f - 512.0 * floor(f / 512.0), 255.0);\n"
                "  if (cF.w > 0.0) f = floor(pow(f / 255.0, cF.w) * 255.0 + 0.5);\n"
                "  c.rgb = f / 255.0;\n");
    if (depth == 2) put(&s, "  c.a = 1.0;\n");
    if (intensity && format <= 3 && !depth)
        put(&s, "  c.rgb = (floor((dot(floor(saturate(c.rgb) * 255.0 + 0.5), float3(66.0, 129.0, 25.0)) + 128.0) / 256.0) + 16.0).xxx / 255.0;\n");
    if (format == 0 || format == 2 || format == 4 || format == 5)
        put(&s, "  float4 q = floor(saturate(c) * 255.0 + 0.5);\n");
    if (format == 0 || format == 2) put(&s, "  c = floor(q / 16.0) * 17.0 / 255.0;\n");
    if (format == 4)
        put(&s, "  { float3 v = floor(q.rgb / float3(8.0, 4.0, 8.0));"
                " c.rgb = (v * float3(8.0, 4.0, 8.0) + floor(v / float3(4.0, 16.0, 4.0))) / 255.0; }\n");
    if (format == 5)
        put(&s, "  if (q.a >= 224.0) { float3 v = floor(q.rgb / 8.0); c = float4((v * 8.0 + floor(v / 4.0)) / 255.0, 1.0); }"
                " else { float a3 = floor(q.a / 32.0); c = float4(floor(q.rgb / 16.0) * 17.0, a3 * 32.0 + a3 * 4.0 + floor(a3 / 2.0)) / 255.0; }\n");
    switch (format)
    {
    case 0: case 1: case 8: put(&s, "  return c.rrrr;\n"); break;
    case 2: case 3: put(&s, "  return c.rrra;\n"); break;
    case 4: put(&s, "  return float4(c.rgb, 1.0);\n"); break;
    case 5: put(&s, "  return c;\n"); break;
    case 7: put(&s, "  return c.aaaa;\n"); break;
    case 9: put(&s, "  return c.gggg;\n"); break;
    case 10: put(&s, "  return c.bbbb;\n"); break;
    case 11: put(&s, depth && g_cxDepthCopyOld ? "  return float4(c.ggg, c.r);\n" : "  return float4(c.rrr, c.g);\n"); break;
    case 12: put(&s, depth && g_cxDepthCopyOld ? "  return float4(c.bbb, c.g);\n" : "  return float4(c.ggg, c.b);\n"); break;
    default: put(&s, "  return c;\n"); break;
    }
    put(&s, "}\n");
    return s.overflow ? 0 : s.len;
}

u32 cx_gx_ps_source(const CxGxPipe *p, char *out, u32 size)
{
    Src s;
    int depthOut, zfr = (p->genMode >> 19) & 1;
    u32 stages = ((p->genMode >> 10) & 15) + 1, ntg = p->genMode & 15, i, k, lastC = 0, lastA = 0;
    u32 nInd = (p->genMode >> 16) & 7;
    u32 wide = p->genMode >> 24;
    int track = wide != 0;
    if (nInd > 4) nInd = 4;
    s.p = out;
    s.len = 0;
    s.size = size;
    s.overflow = 0;
    if (!size) return 0;
    out[0] = 0;
    for (i = 0; i < 8; i++)
        if (p->texUsed & (1u << i)) put(&s, "sampler s%u : register(s%u);\n", i, i);
    put(&s, "float4 cReg[4] : register(c0);\nfloat4 cK[4] : register(c4);\nfloat4 cAref : register(c8);\n"
            "float4 cFog : register(c9);\nfloat4 cFogCol : register(c10);\nfloat4 cMisc : register(c11);\n"
            "float4 cSU[8] : register(c12);\nfloat4 cMap[8] : register(c20);\nfloat4 cInd[6] : register(c28);\n");
    if (g_cxPsBatchViz) put(&s, "float4 cDbg : register(c34);\n");
    put(&s, "struct PIN { float4 c0 : COLOR0; float4 c1 : COLOR1;");
    for (k = 0; k < ntg && k < 8; k++) put(&s, " float3 t%u : TEXCOORD%u;", k, k);
    depthOut = (ntg < 8 || zfr) && !g_cxPsNoDepth;
    if (((p->fogMode >> 1) & 7) || (depthOut && !zfr)) put(&s, " float4 zw : TEXCOORD8;");
    if (zfr) put(&s, " float2 vp : VPOS;");
    put(&s, " };\n");
    if (depthOut)
        put(&s, g_cxPsDepthOut ? "struct POUT { float4 c : COLOR0; float4 z : COLOR1; float d : DEPTH; };\n"
                               : "struct POUT { float4 c : COLOR0; float d : DEPTH; };\n");
    put(&s, "float q8(float v) { return floor(saturate(v) * 255.0 + 0.5); }\n"
            "float lowb(float v, float m) { return v - m * floor(v / m); }\n");
    for (i = 0; i < stages; i++)
        if (!((p->tevColor[i] >> 19) & 1) || !((p->tevAlpha[i] >> 19) & 1)) track = 1;
    if (track)
        put(&s, "float w8(float v) { float x = floor(v * 255.0 + 0.5); return (x - 256.0 * floor(x / 256.0)) / 255.0; }\n"
                "float3 w8(float3 v) { float3 x = floor(v * 255.0 + 0.5); return (x - 256.0 * floor(x / 256.0)) / 255.0; }\n");
    put(&s, depthOut ? "POUT main(PIN i) {\n" : "float4 main(PIN i) : COLOR0 {\n");
    put(&s, ""
            "  float4 prev = cReg[0], r0 = cReg[1], r1 = cReg[2], r2 = cReg[3];\n"
            "  float4 tex = 0, ras = 0, kon = 0, ltex = 0; float3 res; float resa;\n"
            "  float2 uv = 0, pc = 0, tr; float3 ic; float bump = 0;\n");
    if (zfr) put(&s, "  float zf = clamp(floor(cAref.z + cMisc.z * i.vp.x + cMisc.w * i.vp.y), 0.0, 16777215.0);\n");
    for (i = 0; i < nInd; i++)
    {
        u32 map = (p->indRef >> (6 * i)) & 7, crd = (p->indRef >> (6 * i + 3)) & 7;
        u32 ss = (p->indShift >> (8 * i)) & 0xFF;
        float sc = 1.0f / (float)(1u << (ss & 15)), tc = 1.0f / (float)(1u << ((ss >> 4) & 15));
        if (crd < ntg)
            put(&s, "  float3 ind%u = floor(tex2D(s%u, (i.t%u.z == 0.0 ? i.t%u.xy : i.t%u.xy / i.t%u.z) * cSU[%u].xy * float2(%.9g, %.9g) * cMap[%u].xy + cMap[%u].zw).abg * 255.0 + 0.5);\n",
                i, map, crd, crd, crd, crd, crd, sc, tc, map, map);
        else
            put(&s, "  float3 ind%u = floor(tex2D(s%u, cMap[%u].zw).abg * 255.0 + 0.5);\n", i, map, map);
    }
    for (i = 0; i < stages; i++)
    {
        u32 c = p->tevColor[i], a = p->tevAlpha[i], order = p->tref[i / 2] >> (12 * (i & 1));
        u32 ksel = p->ksel[i / 2], kc = (ksel >> ((i & 1) ? 14 : 4)) & 31, ka = (ksel >> ((i & 1) ? 19 : 9)) & 31;
        u32 texmap = order & 7, texcoord = (order >> 3) & 7, texOn = (order >> 6) & 1, chan = (order >> 7) & 7;
        u32 rswap = a & 3, tswap = (a >> 2) & 3;
        u32 cD = c & 15, cC = (c >> 4) & 15, cB = (c >> 8) & 15, cA = (c >> 12) & 15, cBias = (c >> 16) & 3;
        u32 cSub = (c >> 18) & 1, cClamp = (c >> 19) & 1, cScale = (c >> 20) & 3, cDest = (c >> 22) & 3;
        u32 aD = (a >> 4) & 7, aC = (a >> 7) & 7, aB = (a >> 10) & 7, aA = (a >> 13) & 7, aBias = (a >> 16) & 3;
        u32 aSub = (a >> 18) & 1, aClamp = (a >> 19) & 1, aScale = (a >> 20) & 3, aDest = (a >> 22) & 3;
        char sw[5], kr[48], kal[48];
        const char *dc = s_regName[cDest], *da = s_regName[aDest];
        put(&s, "  // stage %u\n", i);
        if (texcoord < ntg)
            put(&s, "  uv = (i.t%u.z == 0.0 ? i.t%u.xy : i.t%u.xy / i.t%u.z) * cSU[%u].xy;\n", texcoord, texcoord, texcoord, texcoord, texcoord);
        else put(&s, "  uv = 0;\n");
        if (p->tevInd[i])
        {
            static const float fmtDiv[4] = { 1.0f, 8.0f, 16.0f, 32.0f }, bumpLow[4] = { 8.0f, 8.0f, 16.0f, 32.0f },
                               bumpMul[4] = { 1.0f, 32.0f, 16.0f, 8.0f };
            static const int wrapSize[8] = { 0, 256, 128, 64, 32, 16, -1, -1 };
            u32 ind = p->tevInd[i], st = ind & 3, fmt = (ind >> 2) & 3, bias = (ind >> 4) & 7, bs = (ind >> 7) & 3;
            u32 mtx = (ind >> 9) & 15, ws = (ind >> 13) & 7, wt = (ind >> 16) & 7, addPrev = (ind >> 20) & 1;
            if (st < nInd)
            {
                if (fmt) put(&s, "  ic = floor(ind%u / %.1f);\n", st, fmtDiv[fmt]);
                else put(&s, "  ic = ind%u;\n", st);
                if (bs && fmt) put(&s, "  bump = lowb(ind%u.%c, %.1f) * %.1f;\n", st, "xyz"[bs - 1], bumpLow[fmt], bumpMul[fmt]);
                else if (bs) put(&s, "  bump = ind%u.%c - lowb(ind%u.%c, 8.0);\n", st, "xyz"[bs - 1], st, "xyz"[bs - 1]);
                for (k = 0; k < 3; k++)
                    if (bias & (1u << k)) put(&s, "  ic.%c += %s;\n", "xyz"[k], fmt == 0 ? "-128.0" : "1.0");
            }
            else
                put(&s, "  ic = 0;\n");
            if (mtx & 3)
            {
                u32 m = (mtx & 3) - 1;
                if (mtx < 4) put(&s, "  tr = float2(dot(cInd[%u].xyz, ic), dot(cInd[%u].xyz, ic));\n", 2 * m, 2 * m + 1);
                else put(&s, "  tr = uv * ic.%c * (cInd[%u].w / 256.0);\n", mtx < 8 ? 'x' : 'y', 2 * m);
            }
            else
                put(&s, "  tr = 0;\n");
            for (k = 0; k < 2; k++)
            {
                int w = wrapSize[k ? wt : ws];
                char ax = "xy"[k];
                if (w < 0) put(&s, "  uv.%c = 0;\n", ax);
                else if (w > 0) put(&s, "  uv.%c = lowb(uv.%c, %d.0);\n", ax, ax, w);
            }
            put(&s, addPrev ? "  uv += tr + pc;\n" : "  uv += tr;\n");
        }
        put(&s, "  pc = uv;\n");
        if (p->tevInd[i] && texOn && g_cxPsIndFix) put(&s, "  uv = (floor(uv * 128.0) + 0.5) / 128.0;\n");
        if (texOn)
        {
            for (k = 0; k < 4; k++)
                sw[k] = s_comp[k < 2 ? (p->ksel[2 * tswap] >> (2 * k)) & 3 : (p->ksel[2 * tswap + 1] >> (2 * (k - 2))) & 3];
            sw[4] = 0;
            put(&s, "  tex = tex2D(s%u, uv * cMap[%u].xy + cMap[%u].zw).%s;\n", texmap, texmap, texmap, sw);
            put(&s, "  ltex = tex;\n");
        }
        else
            put(&s, "  tex = 0;\n");
        for (k = 0; k < 4; k++)
            sw[k] = s_comp[k < 2 ? (p->ksel[2 * rswap] >> (2 * k)) & 3 : (p->ksel[2 * rswap + 1] >> (2 * (k - 2))) & 3];
        sw[4] = 0;
        if (chan < 2) put(&s, "  ras = i.c%u.%s;\n", chan, sw);
        else if (chan == 5) put(&s, "  ras = (bump / 255.0).xxxx;\n");
        else if (chan == 6) put(&s, "  ras = ((bump + floor(bump / 32.0)) / 255.0).xxxx;\n");
        else put(&s, "  ras = 0;\n");
        konst_rgb(kr, kc);
        konst_a(kal, ka);
        put(&s, "  kon = float4(%s, %s);\n", kr, kal);
        if (cBias != 3)
        {
            static const char *const bias[3] = { "", " + (128.0/255.0)", " - (128.0/255.0)" };
            static const char *const scale[4] = { "", " * 2.0", " * 4.0", " * 0.5" };
            char ia[48], ib[48], ic8[48];
            in8(ia, color_in(cA), cA, 0, wide);
            in8(ib, color_in(cB), cB, 0, wide);
            in8(ic8, color_in(cC), cC, 0, wide);
            if (g_cxPsTevExact) tev_exact(&s, "res", "float3", color_in(cD), cBias, cSub, cScale, ia, ib, ic8);
            else
                put(&s, "  res = ((%s)%s %c lerp(%s, %s, %s))%s;\n", color_in(cD), bias[cBias], cSub ? '-' : '+', ia, ib, ic8, scale[cScale]);
        }
        else
        {
            u32 mode = (cScale << 1) | cSub;
            char ca[48], cb[48], cc8[48];
            in8(ca, color_in(cA), cA, 0, wide);
            in8(cb, color_in(cB), cB, 0, wide);
            in8(cc8, color_in(cC), cC, 0, wide);
            if (mode < 6)
            {
                char va[200], vb[200];
                if (mode < 2) sprintf(va, "q8((%s).r)", ca), sprintf(vb, "q8((%s).r)", cb);
                else if (mode < 4)
                    sprintf(va, "(q8((%s).g) * 256.0 + q8((%s).r))", ca, ca), sprintf(vb, "(q8((%s).g) * 256.0 + q8((%s).r))", cb, cb);
                else
                    sprintf(va, "(q8((%s).b) * 65536.0 + q8((%s).g) * 256.0 + q8((%s).r))", ca, ca, ca),
                    sprintf(vb, "(q8((%s).b) * 65536.0 + q8((%s).g) * 256.0 + q8((%s).r))", cb, cb, cb);
                put(&s, "  res = (%s) + ((%s %s %s) ? (%s) : (0.0).xxx);\n", color_in(cD), va, (mode & 1) ? "==" : ">", vb, cc8);
            }
            else
                for (k = 0; k < 3; k++)
                    put(&s, "  res.%c = (%s).%c + ((q8((%s).%c) %s q8((%s).%c)) ? (%s).%c : 0.0);\n", s_comp[k], color_in(cD), s_comp[k], ca,
                        s_comp[k], (mode & 1) ? "==" : ">", cb, s_comp[k], cc8, s_comp[k]);
        }
        if (aBias != 3)
        {
            static const char *const bias[3] = { "", " + (128.0/255.0)", " - (128.0/255.0)" };
            static const char *const scale[4] = { "", " * 2.0", " * 4.0", " * 0.5" };
            char ia[48], ib[48], ic8[48];
            in8(ia, alpha_in(aA), aA, 1, wide);
            in8(ib, alpha_in(aB), aB, 1, wide);
            in8(ic8, alpha_in(aC), aC, 1, wide);
            if (g_cxPsTevExact) tev_exact(&s, "resa", "float", alpha_in(aD), aBias, aSub, aScale, ia, ib, ic8);
            else
                put(&s, "  resa = ((%s)%s %c lerp(%s, %s, %s))%s;\n", alpha_in(aD), bias[aBias], aSub ? '-' : '+', ia, ib, ic8,
                    scale[aScale]);
        }
        else
        {
            u32 mode = (aScale << 1) | aSub;
            char ca[48], cb[48], aa8[48], ab8[48], ac8[48];
            char va[200], vb[200];
            in8(ca, color_in(cA), cA, 0, wide);
            in8(cb, color_in(cB), cB, 0, wide);
            in8(aa8, alpha_in(aA), aA, 1, wide);
            in8(ab8, alpha_in(aB), aB, 1, wide);
            in8(ac8, alpha_in(aC), aC, 1, wide);
            if (mode < 2) sprintf(va, "q8((%s).r)", ca), sprintf(vb, "q8((%s).r)", cb);
            else if (mode < 4)
                sprintf(va, "(q8((%s).g) * 256.0 + q8((%s).r))", ca, ca), sprintf(vb, "(q8((%s).g) * 256.0 + q8((%s).r))", cb, cb);
            else if (mode < 6)
                sprintf(va, "(q8((%s).b) * 65536.0 + q8((%s).g) * 256.0 + q8((%s).r))", ca, ca, ca),
                sprintf(vb, "(q8((%s).b) * 65536.0 + q8((%s).g) * 256.0 + q8((%s).r))", cb, cb, cb);
            else sprintf(va, "q8(%s)", aa8), sprintf(vb, "q8(%s)", ab8);
            put(&s, "  resa = %s + ((%s %s %s) ? (%s) : 0.0);\n", alpha_in(aD), va, (mode & 1) ? "==" : ">", vb, ac8);
        }
        if (cClamp) wide &= ~(1u << (2 * cDest));
        else if (track) wide |= 1u << (2 * cDest);
        if (aClamp) wide &= ~(2u << (2 * aDest));
        else if (track) wide |= 2u << (2 * aDest);
        if (cClamp) put(&s, "  %s.rgb = saturate(res);\n", dc);
        else put(&s, "  %s.rgb = clamp(res, -1024.0/255.0, 1023.0/255.0);\n", dc);
        if (aClamp) put(&s, "  %s.a = saturate(resa);\n", da);
        else put(&s, "  %s.a = clamp(resa, -1024.0/255.0, 1023.0/255.0);\n", da);
        lastC = cDest;
        lastA = aDest;
    }
    put(&s, "  float4 o = float4(%s(%s.rgb), %s(%s.a));\n", ((wide >> (2 * lastC)) & 1) ? "w8" : "saturate", s_regName[lastC],
        ((wide >> (2 * lastA + 1)) & 1) ? "w8" : "saturate", s_regName[lastA]);
    {
        u32 f0 = p->alphaFunc & 7, f1 = (p->alphaFunc >> 3) & 7, logic = (p->alphaFunc >> 6) & 3;
        int always = (logic == 0 && f0 == 7 && f1 == 7) || (logic == 1 && (f0 == 7 || f1 == 7));
        if (!always)
        {
            static const char *const op[4] = { "&&", "||", "!=", "==" };
            char e0[64], e1[64];
            alpha_cmp(e0, f0, "a8", "cAref.x");
            alpha_cmp(e1, f1, "a8", "cAref.y");
            put(&s, "  float a8 = q8(o.a);\n  clip((%s %s %s) ? 1.0 : -1.0);\n", e0, op[logic], e1);
        }
    }
    {
        u32 type = (p->fogMode >> 1) & 7, ortho = p->fogMode & 1;
        if (type)
        {
            put(&s, zfr ? "  float z24 = zf;\n" : "  float z24 = 16777215.0 - floor(saturate(i.zw.z / i.zw.y) * 16777215.0 + 0.5);\n");
            if (ortho) put(&s, "  float ze = cFog.x * (z24 / 16777215.0);\n");
            else put(&s, "  float den = cFog.y - floor(z24 * cFog.z); float ze = den == 0.0 ? 1e30 : cFog.x * 16777215.0 / den;\n");
            put(&s, "  ze = saturate(ze - cFog.w); float f;\n");
            switch (type)
            {
            case 4: put(&s, "  f = 1.0 - exp2(-8.0 * ze);\n"); break;
            case 5: put(&s, "  f = 1.0 - exp2(-8.0 * ze * ze);\n"); break;
            case 6: put(&s, "  f = exp2(-8.0 * (1.0 - ze));\n"); break;
            case 7: put(&s, "  f = exp2(-8.0 * (1.0 - ze) * (1.0 - ze));\n"); break;
            default: put(&s, "  f = ze;\n"); break;
            }
            put(&s, "  { float f8 = min(floor(saturate(f) * 256.0), 256.0);\n"
                    "    o.rgb = floor((floor(saturate(o.rgb) * 255.0 + 0.5) * (256.0 - f8) + floor(cFogCol.rgb * 255.0 + 0.5) * f8) / 256.0) / 255.0; }\n");
        }
    }
    if (p->dstAlphaOn == 1) put(&s, "  o.a = cMisc.x;\n");
    if (p->efbFmt == 1) put(&s, "  { float4 k6 = floor(floor(saturate(o) * 255.0 + 0.5) / 4.0); o = (k6 * 4.0 + floor(k6 / 16.0)) / 255.0; }\n");
    else if (p->efbFmt == 2)
        put(&s, "  { float3 k5 = floor(floor(saturate(o.rgb) * 255.0 + 0.5) / float3(8.0, 4.0, 8.0));"
                "    o.rgb = (k5 * float3(8.0, 4.0, 8.0) + floor(k5 / float3(4.0, 16.0, 4.0))) / 255.0; }\n");
    if (depthOut)
    {
        put(&s, zfr ? "  POUT r; r.c = o; r.d = zf / 16777216.0;\n"
                    : "  POUT r; r.c = o; r.d = (16777215.0 - floor(saturate(i.zw.z / i.zw.y) * 16777215.0 + 0.5)) / 16777215.0;\n");
        if (p->zTex)
        {
            u32 type = p->zTex & 3, op = (p->zTex >> 2) & 3;
            put(&s, "  { float4 lt = floor(saturate(ltex) * 255.0 + 0.5); float zt = %s;\n",
                type == 0 ? "lt.a" : type == 1 ? "lt.a * 256.0 + lt.r" : "lt.r * 65536.0 + lt.g * 256.0 + lt.b");
            put(&s, "    float zr = %s zt + cMisc.y; zr -= 16777216.0 * floor(zr / 16777216.0); r.d = zr / 16777215.0; }\n",
                op == 1 ? "floor(r.d * 16777215.0 + 0.5) +" : "");
        }
        if (g_cxPsDepthOut)
            put(&s, "  float zd = floor(r.d * 16777215.0 + 0.5);\n"
                    "  float zh = floor(zd / 65536.0); float zm = floor((zd - zh * 65536.0) / 256.0);\n"
                    "  r.z = float4(zh, zm, zd - zh * 65536.0 - zm * 256.0, 255.0) / 255.0;\n");
        if (g_cxPsDepthViz)
            put(&s, "  r.c = float4(r.d > 0.9 ? 1.0 : 0.0, r.d > 0.99 ? 1.0 : 0.0, r.d > 0.999 ? 1.0 : 0.25, 1.0);\n");
        if (g_cxPsBatchViz) put(&s, "  r.c = cDbg;\n");
        put(&s, "  return r;\n}\n");
    }
    else
        put(&s, g_cxPsBatchViz ? "  return cDbg;\n}\n" : "  return o;\n}\n");
    return s.overflow ? 0 : s.len;
}
