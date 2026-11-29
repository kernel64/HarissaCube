// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_jit_internal.h"

#include <string.h>

#include "../common/cx_endian.h"
#include "../common/cx_log.h"
#include "../hw/cx_hw.h"

static int loop_range(CxJit *j, u32 a, u32 n, int stores)
{
    u32 k;
    if (a < 0x80000000u || a - 0x80000000u > (u32)CX_RAM_SIZE || n > (u32)CX_RAM_SIZE - (a - 0x80000000u)) return 0;
    if (stores && j->codeMap && n)
        for (k = (a - 0x80000000u) >> 5; k <= (a - 0x80000000u + n - 1) >> 5; k++)
            if (j->codeMap[k]) return 0;
    return 1;
}

static const u32 s_simpYuv[111] = {
    0xA3D50000u, 0x80B40000u, 0x3AB50002u, 0x57C7D5BAu, 0xA0760000u, 0x7CCF382Eu, 0x54A055BAu, 0x7D97002Eu,
    0x54A995BAu, 0x7FF7482Eu, 0x54C6103Au, 0x7C06602Eu, 0x546AD5BAu, 0x7D26F82Eu, 0x57DE15BAu, 0x7D71382Eu,
    0x5400801Eu, 0x7D10502Eu, 0x7C004B78u, 0x80930000u, 0x54BBD5BAu, 0x7CF2502Eu, 0x7D085A14u, 0x90190000u,
    0x5508103Au, 0x54E7103Au, 0x549D55BAu, 0x7D67602Eu, 0x549C95BAu, 0x7C08602Eu, 0x54A515BAu, 0x7D28F82Eu,
    0x556B801Eu, 0x5400C00Eu, 0x7D47F82Eu, 0x7C005B78u, 0x5529402Eu, 0x7C004B78u, 0x546315BAu, 0x7C005378u,
    0x549AD5BAu, 0x90190020u, 0x548415BAu, 0x3AD60002u, 0x3A940004u, 0x7D97E82Eu, 0x3A730004u, 0x7FF7E02Eu,
    0x7C06602Eu, 0x7D26F82Eu, 0x5400801Eu, 0x7C004B78u, 0x90180000u, 0x7D27602Eu, 0x7C08602Eu, 0x7D68F82Eu,
    0x5529801Eu, 0x5400C00Eu, 0x7D47F82Eu, 0x7C004B78u, 0x556B402Eu, 0x7C005B78u, 0x7C005378u, 0x90180020u,
    0x7CCFF02Eu, 0x7D97D82Eu, 0x7FF7282Eu, 0x54C6103Au, 0x7C06602Eu, 0x7D26F82Eu, 0x7D50182Eu, 0x5400801Eu,
    0x7D71F02Eu, 0x7C004B78u, 0x7CF2182Eu, 0x7D0A5A14u, 0x90190004u, 0x5508103Au, 0x54E7103Au, 0x7D27602Eu,
    0x7C08602Eu, 0x7D68F82Eu, 0x5529801Eu, 0x5400C00Eu, 0x7D47F82Eu, 0x7C004B78u, 0x556B402Eu, 0x7C005B78u,
    0x7C005378u, 0x90190024u, 0x3B390040u, 0x7D97D02Eu, 0x7FF7202Eu, 0x7C06602Eu, 0x7D26F82Eu, 0x5400801Eu,
    0x7C004B78u, 0x90180004u, 0x7D27602Eu, 0x7C08602Eu, 0x7D68F82Eu, 0x5529801Eu, 0x5400C00Eu, 0x7D47F82Eu,
    0x7C004B78u, 0x556B402Eu, 0x7C005B78u, 0x7C005378u, 0x90180024u, 0x3B180040u, 0x4200FE48u,
};

const u32 *cx_jit_loop_simpyuv_words(u32 *count)
{
    *count = (u32)(sizeof(s_simpYuv) / sizeof(s_simpYuv[0]));
    return s_simpYuv;
}

int cx_jit_hle_loop_simpyuv(CxJit *j, u32 pc, u32 index)
{
    CxGekko *c = &j->sys->cpu;
    u8 *ram = j->sys->bus.ram;
    const u32 M = 0x01FFFFFFu;
    u32 n = c->ctr, k;
    u32 r0, r3, r4, r5, r6, r7, r8, r9, r10, r11, r12, r26, r27, r28, r29, r30, r31;
    u32 r15 = c->gpr[15], r16 = c->gpr[16], r17 = c->gpr[17], r18 = c->gpr[18], r19 = c->gpr[19], r20 = c->gpr[20];
    u32 r21 = c->gpr[21], r22 = c->gpr[22], r23 = c->gpr[23], r24 = c->gpr[24], r25 = c->gpr[25];
    (void)pc;
    j->curIndex = index;
    if (n < 4 || n > 0x100000u) return 0;
    n--;
    if (!loop_range(j, r19, 4 * n, 0) || !loop_range(j, r20, 4 * n, 0) || !loop_range(j, r21, 2 * n, 0) || !loop_range(j, r22, 2 * n, 0) ||
        !loop_range(j, r24, 0x40 * (n - 1) + 0x28, 1) || !loop_range(j, r25, 0x40 * (n - 1) + 0x28, 1))
        return 0;
    for (k = 0; k < n; k++)
    {
        r30 = (u32)cx_load_be16(ram + ((r21 + 0) & M));
        r5 = cx_load_be32(ram + ((r20 + 0) & M));
        r21 = r21 + 2;
        r7 = ((r30 << 26) | (r30 >> 6)) & 0x000003FCu;
        r3 = (u32)cx_load_be16(ram + ((r22 + 0) & M));
        r6 = cx_load_be32(ram + ((r15 + r7) & M));
        r0 = ((r5 << 10) | (r5 >> 22)) & 0x000003FCu;
        r12 = cx_load_be32(ram + ((r23 + r0) & M));
        r9 = ((r5 << 18) | (r5 >> 14)) & 0x000003FCu;
        r31 = cx_load_be32(ram + ((r23 + r9) & M));
        r6 = ((r6 << 2) | (r6 >> 30)) & 0xFFFFFFFCu;
        r0 = cx_load_be32(ram + ((r6 + r12) & M));
        r10 = ((r3 << 26) | (r3 >> 6)) & 0x000003FCu;
        r9 = cx_load_be32(ram + ((r6 + r31) & M));
        r30 = ((r30 << 2) | (r30 >> 30)) & 0x000003FCu;
        r11 = cx_load_be32(ram + ((r17 + r7) & M));
        r0 = ((r0 << 16) | (r0 >> 16)) & 0xFFFF0000u;
        r8 = cx_load_be32(ram + ((r16 + r10) & M));
        r0 = r0 | r9;
        r4 = cx_load_be32(ram + ((r19 + 0) & M));
        r27 = ((r5 << 26) | (r5 >> 6)) & 0x000003FCu;
        r7 = cx_load_be32(ram + ((r18 + r10) & M));
        r8 = r8 + r11;
        cx_store_be32(ram + ((r25 + 0) & M), r0);
        r8 = ((r8 << 2) | (r8 >> 30)) & 0xFFFFFFFCu;
        r7 = ((r7 << 2) | (r7 >> 30)) & 0xFFFFFFFCu;
        r29 = ((r4 << 10) | (r4 >> 22)) & 0x000003FCu;
        r11 = cx_load_be32(ram + ((r7 + r12) & M));
        r28 = ((r4 << 18) | (r4 >> 14)) & 0x000003FCu;
        r0 = cx_load_be32(ram + ((r8 + r12) & M));
        r5 = ((r5 << 2) | (r5 >> 30)) & 0x000003FCu;
        r9 = cx_load_be32(ram + ((r8 + r31) & M));
        r11 = ((r11 << 16) | (r11 >> 16)) & 0xFFFF0000u;
        r0 = ((r0 << 24) | (r0 >> 8)) & 0xFF000000u;
        r10 = cx_load_be32(ram + ((r7 + r31) & M));
        r0 = r0 | r11;
        r9 = ((r9 << 8) | (r9 >> 24)) & 0xFFFFFF00u;
        r0 = r0 | r9;
        r3 = ((r3 << 2) | (r3 >> 30)) & 0x000003FCu;
        r0 = r0 | r10;
        r26 = ((r4 << 26) | (r4 >> 6)) & 0x000003FCu;
        cx_store_be32(ram + ((r25 + 32) & M), r0);
        r4 = ((r4 << 2) | (r4 >> 30)) & 0x000003FCu;
        r22 = r22 + 2;
        r20 = r20 + 4;
        r12 = cx_load_be32(ram + ((r23 + r29) & M));
        r19 = r19 + 4;
        r31 = cx_load_be32(ram + ((r23 + r28) & M));
        r0 = cx_load_be32(ram + ((r6 + r12) & M));
        r9 = cx_load_be32(ram + ((r6 + r31) & M));
        r0 = ((r0 << 16) | (r0 >> 16)) & 0xFFFF0000u;
        r0 = r0 | r9;
        cx_store_be32(ram + ((r24 + 0) & M), r0);
        r9 = cx_load_be32(ram + ((r7 + r12) & M));
        r0 = cx_load_be32(ram + ((r8 + r12) & M));
        r11 = cx_load_be32(ram + ((r8 + r31) & M));
        r9 = ((r9 << 16) | (r9 >> 16)) & 0xFFFF0000u;
        r0 = ((r0 << 24) | (r0 >> 8)) & 0xFF000000u;
        r10 = cx_load_be32(ram + ((r7 + r31) & M));
        r0 = r0 | r9;
        r11 = ((r11 << 8) | (r11 >> 24)) & 0xFFFFFF00u;
        r0 = r0 | r11;
        r0 = r0 | r10;
        cx_store_be32(ram + ((r24 + 32) & M), r0);
        r6 = cx_load_be32(ram + ((r15 + r30) & M));
        r12 = cx_load_be32(ram + ((r23 + r27) & M));
        r31 = cx_load_be32(ram + ((r23 + r5) & M));
        r6 = ((r6 << 2) | (r6 >> 30)) & 0xFFFFFFFCu;
        r0 = cx_load_be32(ram + ((r6 + r12) & M));
        r9 = cx_load_be32(ram + ((r6 + r31) & M));
        r10 = cx_load_be32(ram + ((r16 + r3) & M));
        r0 = ((r0 << 16) | (r0 >> 16)) & 0xFFFF0000u;
        r11 = cx_load_be32(ram + ((r17 + r30) & M));
        r0 = r0 | r9;
        r7 = cx_load_be32(ram + ((r18 + r3) & M));
        r8 = r10 + r11;
        cx_store_be32(ram + ((r25 + 4) & M), r0);
        r8 = ((r8 << 2) | (r8 >> 30)) & 0xFFFFFFFCu;
        r7 = ((r7 << 2) | (r7 >> 30)) & 0xFFFFFFFCu;
        r9 = cx_load_be32(ram + ((r7 + r12) & M));
        r0 = cx_load_be32(ram + ((r8 + r12) & M));
        r11 = cx_load_be32(ram + ((r8 + r31) & M));
        r9 = ((r9 << 16) | (r9 >> 16)) & 0xFFFF0000u;
        r0 = ((r0 << 24) | (r0 >> 8)) & 0xFF000000u;
        r10 = cx_load_be32(ram + ((r7 + r31) & M));
        r0 = r0 | r9;
        r11 = ((r11 << 8) | (r11 >> 24)) & 0xFFFFFF00u;
        r0 = r0 | r11;
        r0 = r0 | r10;
        cx_store_be32(ram + ((r25 + 36) & M), r0);
        r25 = r25 + 64;
        r12 = cx_load_be32(ram + ((r23 + r26) & M));
        r31 = cx_load_be32(ram + ((r23 + r4) & M));
        r0 = cx_load_be32(ram + ((r6 + r12) & M));
        r9 = cx_load_be32(ram + ((r6 + r31) & M));
        r0 = ((r0 << 16) | (r0 >> 16)) & 0xFFFF0000u;
        r0 = r0 | r9;
        cx_store_be32(ram + ((r24 + 4) & M), r0);
        r9 = cx_load_be32(ram + ((r7 + r12) & M));
        r0 = cx_load_be32(ram + ((r8 + r12) & M));
        r11 = cx_load_be32(ram + ((r8 + r31) & M));
        r9 = ((r9 << 16) | (r9 >> 16)) & 0xFFFF0000u;
        r0 = ((r0 << 24) | (r0 >> 8)) & 0xFF000000u;
        r10 = cx_load_be32(ram + ((r7 + r31) & M));
        r0 = r0 | r9;
        r11 = ((r11 << 8) | (r11 >> 24)) & 0xFFFFFF00u;
        r0 = r0 | r11;
        r0 = r0 | r10;
        cx_store_be32(ram + ((r24 + 36) & M), r0);
        r24 = r24 + 64;
    }
    c->gpr[19] = r19;
    c->gpr[20] = r20;
    c->gpr[21] = r21;
    c->gpr[22] = r22;
    c->gpr[24] = r24;
    c->gpr[25] = r25;
    c->ctr = 1;
    c->cycles += 111 * (u64)n;
    j->stats.nativeLoops++;
    j->stats.nativeLoopIters += n;
    (void)r0; (void)r3; (void)r4; (void)r5; (void)r6; (void)r7; (void)r8; (void)r9; (void)r10; (void)r11; (void)r12;
    (void)r26; (void)r27; (void)r28; (void)r29; (void)r30; (void)r31;
    return 0;
}

static const u32 s_g4qSkin[89] = {
    0x801B0008u, 0x80B80064u, 0x7CC01A14u, 0x93E10030u, 0xA0060002u, 0x28050000u, 0xA0C60000u, 0x90010034u,
    0xCBC10030u, 0xEFDED028u, 0xEFDEC824u, 0xD3C10008u, 0x41820010u, 0x1C06000Cu, 0x7CE50214u, 0x48000010u,
    0x80B8003Cu, 0x54C02036u, 0x7CE50214u, 0x54C52036u, 0x8018003Cu, 0x3925000Cu, 0xE2270000u, 0x7D204A14u,
    0x93E10038u, 0x88A90001u, 0x11E20458u, 0x88090000u, 0x1D06000Cu, 0x7CA50774u, 0x12030458u, 0x7C060774u,
    0x6CC68000u, 0x6CA58000u, 0x90C1003Cu, 0x7CDD4214u, 0x88090002u, 0x7D3C4214u, 0xCBC10038u, 0x11E47C5Eu,
    0x7C000774u, 0x93E10040u, 0x6C008000u, 0xEFDEF828u, 0x90A10044u, 0xE2478008u, 0x1205845Eu, 0xCB810040u,
    0x38630004u, 0x9001004Cu, 0x11E67C9Cu, 0xEF7CF828u, 0xEF9E0772u, 0x93E10048u, 0x1207849Cu, 0xC1810008u,
    0xEF7B0772u, 0xCBC10048u, 0xD3810020u, 0x11E8782Au, 0xEFDEF828u, 0xE2660000u, 0xD3610024u, 0x1209802Au,
    0xE2868008u, 0xE0010020u, 0xEF9E0772u, 0xE1A90000u, 0x11420018u, 0xE1C98008u, 0x11630018u, 0x38840001u,
    0xD3810028u, 0x1144501Eu, 0x1165581Eu, 0xE0218028u, 0x11EF9B1Cu, 0x1210A31Cu, 0x1146505Cu, 0x1167585Cu,
    0x114A6B1Cu, 0x116B731Cu, 0xF1490000u, 0xF1698008u, 0xF1E60000u, 0xF2068008u, 0x801B0004u, 0x7C040000u,
    0x4180FEA0u,
};

const u32 *cx_jit_loop_g4qskin_words(u32 *count)
{
    *count = (u32)(sizeof(s_g4qSkin) / sizeof(s_g4qSkin[0]));
    return s_g4qSkin;
}

static CX_INLINE float g4q_lf(const u8 *p)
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

static CX_INLINE void g4q_sf(u8 *p, float f)
{
#if CX_HOST_BIG_ENDIAN
    *(float *)p = f;
#else
    u32 v;
    memcpy(&v, &f, 4);
    cx_store_be32(p, v);
#endif
}

static int g4q_apart(u32 a, u32 n, u32 b, u32 m) { return a + n <= b || b + m <= a; }

static CX_INLINE u8 *g4q_at(CxJit *j, u32 ea, u32 n, int write)
{
    u32 phys, e;
    if ((ea & 0xFFF) > 0x1000 - n) return NULL;
    if (ea - 0x80000000u < (u32)CX_RAM_SIZE) phys = ea - 0x80000000u;
    else if (g_cxVmTab && g_cxVmOwner == &j->sys->cpu && (e = g_cxVmTab[ea >> 12]) != 0 && (!write || (e & 1)))
        phys = (e & ~0xFFFu) | (ea & 0xFFF);
    else return NULL;
    if (phys > (u32)CX_RAM_SIZE - n) return NULL;
    if (write && j->codeMap && (j->codeMap[phys >> 5] || j->codeMap[(phys + n - 1) >> 5])) return NULL;
    return j->sys->bus.ram + phys;
}

static CX_INLINE int g4q_r32(CxJit *j, u32 ea, u32 *v)
{
    const u8 *p = g4q_at(j, ea, 4, 0);
    if (!p) return 0;
    *v = cx_load_be32(p);
    return 1;
}

int cx_jit_hle_loop_g4qskin(CxJit *j, u32 pc, u32 index)
{
    enum { CHUNK = 64 };
    CxGekko *c = &j->sys->cpu;
    u32 r3 = c->gpr[3], r4 = c->gpr[4], r24 = c->gpr[24], r27 = c->gpr[27], r28 = c->gpr[28], r29 = c->gpr[29];
    u32 count, n, done, pairs, vc, base64, base3c, k;
    float wsc;
    static float s_ntab[256];
    static u64 s_nkey = 1;
    static u32 s_stamp[0x10000], s_gen;
    static float s_rec[12 + 16 * CHUNK];
    u8 *out[CHUNK][2];
    union { u64 u; double d; } wb[CHUNK];
    u32 vid[CHUNK];
    (void)pc;
    j->curIndex = index;
    if (!j->g4qKernel || !(c->msr & CX_MSR_FP) || c->spr[CX_SPR_GQR0] != 0 || !(c->spr[CX_SPR_HID2] & 0x80000000u) ||
        c->gpr[31] != 0x43300000u || c->ps0[26] != 0x4330000000000000ull || c->ps0[31] != 0x4330000080000000ull)
    {
        j->stats.nativeLoopRefused++;
        return 0;
    }
    if (g_cxPeSync & 4) cx_gpu_wait_drawn(j->sys);
    if (!g4q_r32(j, r27 + 4, &count) || !g4q_r32(j, r27 + 8, &pairs) || !g4q_r32(j, r24 + 0x38, &vc) || !g4q_r32(j, r24 + 0x64, &base64) ||
        !g4q_r32(j, r24 + 0x3C, &base3c))
    {
        j->stats.nativeLoopRefused++;
        return 0;
    }
    if ((s32)count - (s32)r4 < 2) return 0;
    n = count - r4 - 1;
    pairs += r3;
    if (!vc || vc > 0x10000u || n > 0x100000u || !g4q_apart(r29, 12 * vc, r28, 12 * vc))
    {
        j->stats.nativeLoopRefused++;
        return 0;
    }
    for (k = 0; k < 2; k++)
    {
        u32 a = k ? r28 : r29;
        if (!g4q_apart(a, 12 * vc, pairs, 4 * n) || !g4q_apart(a, 12 * vc, base3c, 16 * vc) ||
            (base64 && !g4q_apart(a, 12 * vc, base64, 12 * vc)) || !g4q_apart(a, 12 * vc, r24, 0x68) || !g4q_apart(a, 12 * vc, r27, 12))
        {
            j->stats.nativeLoopRefused++;
            return 0;
        }
    }
    {
        static const u8 fr[12] = { 2, 2, 3, 4, 4, 5, 6, 6, 7, 8, 8, 9 }, hi[12] = { 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0 };
        for (k = 0; k < 12; k++) s_rec[k] = (float)*(const double *)(hi[k] ? &c->ps1[fr[k]] : &c->ps0[fr[k]]);
    }
    wsc = (float)*(const double *)&c->ps0[25];
    if (s_nkey != c->ps0[29])
    {
        float f29 = (float)*(const double *)&c->ps0[29];
        for (k = 0; k < 256; k++) s_ntab[k] = (float)(s32)(s8)k * f29;
        s_nkey = c->ps0[29];
    }
    for (done = 0; done < n;)
    {
        u32 len = n - done < CHUNK ? n - done : CHUNK, i, got, m;
        for (got = 0; got < len; got++)
        {
            const u8 *p = g4q_at(j, pairs + 4 * (done + got), 4, 0);
            if (!p) break;
            vid[got] = cx_load_be16(p);
            wb[got].u = 0x4330000000000000ull | cx_load_be16(p + 2);
        }
        if (!++s_gen)
        {
            memset(s_stamp, 0, sizeof(s_stamp));
            s_gen = 1;
        }
        for (i = 0; i < got; i++)
        {
            u32 v = vid[i];
            const u8 *src, *nb;
            u8 *pa, *na;
            float *r = s_rec + 12 + 16 * i;
            if (v >= vc || s_stamp[v] == s_gen) break;
            src = base64 ? g4q_at(j, base64 + 12 * v, 12, 0) : g4q_at(j, base3c + 16 * v, 12, 0);
            nb = g4q_at(j, base3c + 16 * v + 12, 3, 0);
            pa = g4q_at(j, r29 + 12 * v, 12, 1);
            na = g4q_at(j, r28 + 12 * v, 12, 1);
            if (!src || !nb || !pa || !na) break;
            s_stamp[v] = s_gen;
            r[0] = (float)(wb[i].d - 4503599627370496.0) / wsc;
            r[1] = g4q_lf(src);
            r[2] = g4q_lf(src + 4);
            r[3] = g4q_lf(src + 8);
            r[4] = s_ntab[nb[0]];
            r[5] = s_ntab[nb[1]];
            r[6] = s_ntab[nb[2]];
            r[8] = g4q_lf(pa);
            r[9] = g4q_lf(pa + 4);
            r[10] = g4q_lf(pa + 8);
            r[12] = g4q_lf(na);
            r[13] = g4q_lf(na + 4);
            r[14] = g4q_lf(na + 8);
            out[i][0] = pa;
            out[i][1] = na;
        }
        if (i) j->g4qKernel(s_rec, i);
        for (m = 0; m < i; m++)
        {
            const float *r = s_rec + 12 + 16 * m;
            u8 *pa = out[m][0], *na = out[m][1];
            g4q_sf(na, r[12]);
            g4q_sf(na + 4, r[13]);
            g4q_sf(na + 8, r[14]);
            g4q_sf(pa, r[8]);
            g4q_sf(pa + 4, r[9]);
            g4q_sf(pa + 8, r[10]);
        }
        done += i;
        if (i < got && (vid[i] >= vc || s_stamp[vid[i]] != s_gen)) break;
        if (got < len) break;
    }
    c->gpr[3] = r3 + 4 * done;
    c->gpr[4] = r4 + done;
    c->cycles += 86 * (u64)done;
    j->stats.nativeLoops++;
    j->stats.nativeLoopIters += done;
    return 0;
}

static const u32 s_osLockMutex[55] = {
    0x7C0802A6u, 0x90010004u, 0x9421FFE0u, 0x93E1001Cu, 0x93C10018u, 0x93A10014u, 0x93810010u, 0x7C7C1B78u,
    0x4BFFF445u, 0x7C7D1B78u, 0x48001B01u, 0x3BC30000u, 0x3BE00000u, 0x801C0008u, 0x28000000u, 0x40820040u,
    0x93DC0008u, 0x807C000Cu, 0x38030001u, 0x901C000Cu, 0x807E02F8u, 0x28030000u, 0x4082000Cu, 0x939E02F4u,
    0x48000008u, 0x93830010u, 0x907C0014u, 0x38000000u, 0x901C0010u, 0x939E02F8u, 0x4800003Cu, 0x7C00F040u,
    0x40820014u, 0x807C000Cu, 0x38030001u, 0x901C000Cu, 0x48000024u, 0x939E02F0u, 0x807C0008u, 0x809E02D0u,
    0x48001D79u, 0x7F83E378u, 0x48002A15u, 0x93FE02F0u, 0x4BFFFF84u, 0x7FA3EB78u, 0x4BFFF3D5u, 0x80010024u,
    0x83E1001Cu, 0x83C10018u, 0x83A10014u, 0x83810010u, 0x38210020u, 0x7C0803A6u, 0x4E800020u,
};
static const u32 s_osUnlockMutex[50] = {
    0x7C0802A6u, 0x90010004u, 0x9421FFE0u, 0x93E1001Cu, 0x93C10018u, 0x93A10014u, 0x7C7D1B78u, 0x4BFFF36Du,
    0x7C7F1B78u, 0x48001A29u, 0x801D0008u, 0x3BC30000u, 0x7C00F040u, 0x40820070u, 0x807D000Cu, 0x3403FFFFu,
    0x901D000Cu, 0x40820060u, 0x807D0010u, 0x809D0014u, 0x28030000u, 0x4082000Cu, 0x909E02F8u, 0x48000008u,
    0x90830014u, 0x28040000u, 0x4082000Cu, 0x907E02F4u, 0x48000008u, 0x90640010u, 0x38000000u, 0x901D0008u,
    0x807E02D0u, 0x801E02D4u, 0x7C030000u, 0x40800010u, 0x7FC3F378u, 0x48001AADu, 0x907E02D0u, 0x7FA3EB78u,
    0x48002A2Du, 0x7FE3FB78u, 0x4BFFF309u, 0x80010024u, 0x83E1001Cu, 0x83C10018u, 0x83A10014u, 0x38210020u,
    0x7C0803A6u, 0x4E800020u,
};

int cx_jit_mutex_match(const u8 *code, u32 bytesLeft)
{
    u32 k, which;
    for (which = 0; which < 2; which++)
    {
        const u32 *w = which ? s_osUnlockMutex : s_osLockMutex;
        u32 n = which ? 50 : 55;
        if (bytesLeft < n * 4) continue;
        for (k = 0; k < n; k++)
        {
            u32 a = cx_load_be32(code + 4 * k), e = w[k];
            if ((e >> 26) == 18 && (e & 1)) { a &= 0xFC000003u; e &= 0xFC000003u; }
            if (a != e) break;
        }
        if (k == n) return (int)which + 1;
    }
    return 0;
}

u32 g_cxMutexExtra;

#define MX_LD(a) cx_load_be32(ram + ((a) - 0x80000000u))
#define MX_ST(a, v) cx_store_be32(ram + ((a) - 0x80000000u), (v))

static void mutex_return(CxGekko *c)
{
    u32 msr = c->msr, level = (msr >> 15) & 1;
    c->gpr[4] = msr & ~0x8000u;
    c->gpr[5] = level ? (msr | 0x8000u) : (msr & ~0x8000u);
    c->gpr[3] = 0;
    c->gpr[0] = c->lr;
    c->cr = (c->cr & 0x0FFFFFFFu) | (level ? 0x40000000u : 0x20000000u) | ((c->xer >> 3) & 0x10000000u);
    c->pc = c->npc = c->lr;
}

int cx_jit_hle_oslock(CxJit *j, u32 pc, u32 index)
{
    CxGekko *c = &j->sys->cpu;
    u8 *ram = j->sys->bus.ram;
    u32 mutex = c->gpr[3], cur, owner, prev;
    (void)pc;
    j->curIndex = index;
    cur = cx_load_be32(ram + 0xE4);
    if (!loop_range(j, mutex, 0x18, 1) || !loop_range(j, cur, 0x300, 1)) return 0;
    owner = MX_LD(mutex + 8);
    if (!owner)
    {
        prev = MX_LD(cur + 0x2F8);
        if (prev && !loop_range(j, prev, 0x18, 1)) return 0;
        MX_ST(mutex + 8, cur);
        MX_ST(mutex + 0xC, MX_LD(mutex + 0xC) + 1);
        if (!prev) MX_ST(cur + 0x2F4, mutex);
        else MX_ST(prev + 0x10, mutex);
        MX_ST(mutex + 0x14, prev);
        MX_ST(mutex + 0x10, 0);
        MX_ST(cur + 0x2F8, mutex);
    }
    else if (owner == cur) MX_ST(mutex + 0xC, MX_LD(mutex + 0xC) + 1);
    else return 0;
    mutex_return(c);
    c->cycles += 52 + g_cxMutexExtra;
    j->stats.mutexCalls++;
    return 1;
}

int cx_jit_hle_osunlock(CxJit *j, u32 pc, u32 index)
{
    CxGekko *c = &j->sys->cpu;
    u8 *ram = j->sys->bus.ram;
    u32 mutex = c->gpr[3], cur, count, next, prev, phys, wake, k, hint = 0;
    j->curIndex = index;
    cur = cx_load_be32(ram + 0xE4);
    if (!loop_range(j, mutex, 0x18, 1) || !loop_range(j, cur, 0x300, 1)) return 0;
    if (MX_LD(mutex + 8) != cur) return 0;
    count = MX_LD(mutex + 0xC);
    if (count != 1)
    {
        MX_ST(mutex + 0xC, count - 1);
        mutex_return(c);
        c->cycles += 44;
        j->stats.mutexCalls++;
        return 1;
    }
    if (MX_LD(mutex) || (s32)MX_LD(cur + 0x2D0) < (s32)MX_LD(cur + 0x2D4)) return 0;
    {
        u32 bl = cx_load_be32(ram + (pc - 0x80000000u) + 40 * 4);
        s32 off = (s32)(bl << 6) >> 6;
        wake = pc + 40 * 4 + (u32)(off & ~3);
    }
    if (!loop_range(j, wake, 0x140, 0)) return 0;
    phys = wake - 0x80000000u;
    for (k = 0; k < 0x4C; k++)
    {
        u32 w = cx_load_be32(ram + phys + 4 * k);
        if ((w & 0xFFFF0000u) == 0x800D0000u && cx_load_be32(ram + phys + 4 * k + 4) == 0x2C000000u)
        {
            hint = c->gpr[13] + (u32)(s32)(s16)(w & 0xFFFF);
            break;
        }
    }
    if (!hint || !loop_range(j, hint, 4, 0) || MX_LD(hint)) return 0;
    next = MX_LD(mutex + 0x10);
    prev = MX_LD(mutex + 0x14);
    if ((next && !loop_range(j, next, 0x18, 1)) || (prev && !loop_range(j, prev, 0x18, 1))) return 0;
    MX_ST(mutex + 0xC, 0);
    if (!next) MX_ST(cur + 0x2F8, prev);
    else MX_ST(next + 0x14, prev);
    if (!prev) MX_ST(cur + 0x2F4, next);
    else MX_ST(prev + 0x10, next);
    MX_ST(mutex + 8, 0);
    mutex_return(c);
    c->cycles += 95;
    j->stats.mutexCalls++;
    return 1;
}
