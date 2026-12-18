// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_jit_internal.h"

#include <string.h>

#include "../common/cx_endian.h"
#include "../common/cx_log.h"
#include "../hw/cx_hw.h"
#include "../cpu/cx_fpu.h"
#if defined(_XBOX)
#include <ppcintrinsics.h>
#include <vectorintrinsics.h>
#endif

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

static const u32 s_wrWaterV[33] = {
    0x80BA0078u, 0x5400103Au, 0x38600001u, 0x7CA54214u, 0x7CC50214u, 0x48000050u, 0xA9250000u, 0x38630001u,
    0xA9460000u, 0xA8E50002u, 0x7C095050u, 0x7C0B2E70u, 0x7C0A4A14u, 0x7C094E70u, 0x7C095850u, 0x7C070214u,
    0xB0050002u, 0x7CEB4A14u, 0x38A60000u, 0xA8060002u, 0x7C070050u, 0xB0060002u, 0xA81A0020u, 0x5400103Au,
    0x7CC60214u, 0xA81A0022u, 0x7C030000u, 0x4180FFACu, 0x39080004u, 0x38840001u, 0xA81A0020u, 0x7C040000u,
    0x4180FF80u,
};
static const u32 s_wrWaterH[33] = {
    0xA81A0020u, 0x38E00001u, 0x807A0078u, 0x7C0601D6u, 0x5400103Au, 0x7C630214u, 0x39230000u, 0x39430004u,
    0x48000048u, 0xA8890000u, 0x38E70001u, 0xA8AA0000u, 0xA8690002u, 0x7C042850u, 0x7C082E70u, 0x7C052214u,
    0x7C044E70u, 0x7C044050u, 0x7C030214u, 0xB0090002u, 0x7C682214u, 0x392A0000u, 0xA80A0002u, 0x7C030050u,
    0xB00A0002u, 0x394A0004u, 0xA81A0020u, 0x7C070000u, 0x4180FFB4u, 0x38C60001u, 0xA81A0022u, 0x7C060000u,
    0x4180FF80u,
};
static const u32 s_wrWaterD[24] = {
    0x38800001u, 0x48000034u, 0xA8060002u, 0x38840001u, 0xA8660000u, 0x1C0002AAu, 0x7C005670u, 0x7C030214u,
    0xB0060000u, 0xA8660002u, 0x7C603E70u, 0x7C001850u, 0xB0060002u, 0x38C60004u, 0xA87A0020u, 0x3803FFFFu,
    0x7C040000u, 0x4180FFC4u, 0x38C60008u, 0x38A50001u, 0xA87A0022u, 0x3803FFFFu, 0x7C050000u, 0x4180FFA4u,
};

static const u32 *cx_jit_loop_wrinject_words(u32 *count);

const u32 *cx_jit_loop_wrwater_words(int pass, u32 *count)
{
    if (pass == 0) { *count = 33; return s_wrWaterV; }
    if (pass == 1) { *count = 33; return s_wrWaterH; }
    if (pass == 3) return cx_jit_loop_wrinject_words(count);
    *count = 24;
    return s_wrWaterD;
}

static CX_INLINE void wr_line(u8 *p, u32 stride, u32 m)
{
    s32 a = (s16)cx_load_be16(p), sp = (s16)cx_load_be16(p + 2);
    for (; m; m--)
    {
        u8 *q = p + stride;
        s32 b = (s16)cx_load_be16(q), e = (s16)cx_load_be16(q + 2);
        s32 hi = (b - a) >> 5, lo = (b + a) >> 9;
        cx_store_be16(p + 2, (u16)(sp + (hi - lo)));
        sp = (s16)(e - (hi + lo));
        a = b;
        p = q;
    }
    cx_store_be16(p + 2, (u16)sp);
}

static int wr_patch(CxJit *j, u32 r26, s32 *w, s32 *h, u32 *cells)
{
    const u8 *ram = j->sys->bus.ram;
    if (!loop_range(j, r26, 0x8C, 0)) return 0;
    *w = (s16)cx_load_be16(ram + (r26 - 0x80000000u) + 0x20);
    *h = (s16)cx_load_be16(ram + (r26 - 0x80000000u) + 0x22);
    *cells = cx_load_be32(ram + (r26 - 0x80000000u) + 0x78);
    return *w >= 2 && *h >= 2 && *w <= 1024 && *h <= 1024;
}

static int wr_cells(CxJit *j, u32 a, u32 n, u32 r26)
{
    if (!loop_range(j, a, n, 1)) return 0;
    return a + n <= r26 || r26 + 0x8C <= a;
}

int cx_jit_hle_loop_wrwater_v(CxJit *j, u32 pc, u32 index)
{
    CxGekko *c = &j->sys->cpu;
    u8 *ram = j->sys->bus.ram;
    s32 w, h, col = (s32)c->gpr[4];
    u32 cells, r8 = c->gpr[8], n, k, first;
    (void)pc;
    j->curIndex = index;
    if (!wr_patch(j, c->gpr[26], &w, &h, &cells) || col < 0 || w - col < 2 || (s32)c->gpr[0] != w) return 0;
    n = (u32)(w - col) - 1;
    first = cells + r8;
    if (r8 > 4096u * 4u || !wr_cells(j, first, (n - 1) * 4 + (u32)(h - 1) * (u32)w * 4 + 4, c->gpr[26]))
    {
        j->stats.nativeLoopRefused++;
        return 0;
    }
    for (k = 0; k < n; k++) wr_line(ram + (first - 0x80000000u) + 4 * k, (u32)w * 4, (u32)h - 1);
    c->gpr[4] = (u32)col + n;
    c->gpr[8] = r8 + 4 * n;
    c->cycles += (u64)n * (14 + 22 * (u64)(h - 1));
    j->stats.nativeLoops++;
    j->stats.nativeLoopIters += (u64)n * (u32)(h - 1);
    return 0;
}

int cx_jit_hle_loop_wrwater_h(CxJit *j, u32 pc, u32 index)
{
    CxGekko *c = &j->sys->cpu;
    u8 *ram = j->sys->bus.ram;
    s32 w, h, row = (s32)c->gpr[6];
    u32 cells, n, k, first;
    (void)pc;
    j->curIndex = index;
    if (!wr_patch(j, c->gpr[26], &w, &h, &cells) || row < 0 || h - row < 2) return 0;
    n = (u32)(h - row) - 1;
    first = cells + (u32)row * (u32)w * 4;
    if (!wr_cells(j, first, n * (u32)w * 4, c->gpr[26]))
    {
        j->stats.nativeLoopRefused++;
        return 0;
    }
    for (k = 0; k < n; k++) wr_line(ram + (first - 0x80000000u) + k * (u32)w * 4, 4, (u32)w - 1);
    c->gpr[6] = (u32)row + n;
    c->cycles += (u64)n * (16 + 20 * (u64)(w - 1));
    j->stats.nativeLoops++;
    j->stats.nativeLoopIters += (u64)n * (u32)(w - 1);
    return 0;
}

int cx_jit_hle_loop_wrwater_d(CxJit *j, u32 pc, u32 index)
{
    CxGekko *c = &j->sys->cpu;
    u8 *ram = j->sys->bus.ram, *p;
    s32 w, h, row = (s32)c->gpr[5];
    u32 cells, r6 = c->gpr[6], n, m, k, i;
    (void)pc;
    j->curIndex = index;
    if (!wr_patch(j, c->gpr[26], &w, &h, &cells) || row < 0 || (h - 1) - row < 2) return 0;
    n = (u32)(h - 1 - row) - 1;
    m = (u32)w - 2;
    if (!wr_cells(j, r6, n * (4 * m + 8), c->gpr[26]))
    {
        j->stats.nativeLoopRefused++;
        return 0;
    }
    p = ram + (r6 - 0x80000000u);
    for (k = 0; k < n; k++)
    {
        for (i = 0; i < m; i++)
        {
            s32 a = (s16)cx_load_be16(p), sp = (s16)cx_load_be16(p + 2);
            cx_store_be16(p, (u16)(a + ((sp * 0x2AA) >> 10)));
            cx_store_be16(p + 2, (u16)(sp - (sp >> 7)));
            p += 4;
        }
        p += 8;
    }
    c->gpr[5] = (u32)row + n;
    c->gpr[6] = r6 + n * (4 * m + 8);
    c->cycles += (u64)n * (12 + 16 * (u64)m);
    j->stats.nativeLoops++;
    j->stats.nativeLoopIters += (u64)n * m;
    return 0;
}

static const u32 s_wrWaterI[82] = {
    0x38800000u, 0x4800011Cu, 0x81660000u, 0x2C0B0000u, 0x41820100u, 0x811A004Cu, 0x81270000u, 0x801A0044u,
    0x2C080040u, 0x815A0048u, 0x7C090214u, 0x7D400038u, 0x40800080u, 0x5508103Au, 0x7D3D4214u, 0x7C084E70u,
    0x81290000u, 0x2108001Fu, 0x7D284630u, 0x550807FFu, 0x418200C0u, 0x7D682670u, 0xC05A0024u, 0x6D088000u,
    0xA9230000u, 0x91010054u, 0x540024B6u, 0x7D1F0214u, 0x93C10050u, 0x38000000u, 0xC0080000u, 0xC8210050u,
    0xEC21F828u, 0xEC010032u, 0xEC020032u, 0xFC00001Eu, 0xD8010058u, 0x8101005Cu, 0x7D094050u, 0x7D081E70u,
    0x7D094214u, 0xB1030000u, 0xB0030002u, 0x48000064u, 0x7C004000u, 0x4080005Cu, 0x7D682670u, 0xC05A0024u,
    0x6D088000u, 0xA9230000u, 0x91010054u, 0x540024B6u, 0x7D1F0214u, 0x93C10050u, 0x38000000u, 0xC0080000u,
    0xC8210050u, 0xEC21F828u, 0xEC010032u, 0xEC020032u, 0xFC00001Eu, 0xD8010058u, 0x8101005Cu, 0x7D094050u,
    0x7D081E70u, 0x7D094214u, 0xB1030000u, 0xB0030002u, 0x38840001u, 0x38C60004u, 0x38E70004u, 0x38630004u,
    0xA81A001Cu, 0x7C040000u, 0x4180FEE0u, 0x801A0080u, 0x38A50001u, 0x54001838u, 0x7C630214u, 0xA81A001Eu,
    0x7C050000u, 0x4180FEBCu,
};

static const u32 *cx_jit_loop_wrinject_words(u32 *count)
{
    *count = 82;
    return s_wrWaterI;
}

static u64 wr_fctiwz_bits(float q)
{
    double b = q;
    u32 v;
    u64 res;
    if (b != b) v = 0x80000000u;
    else if (b >= 2147483648.0) v = 0x7FFFFFFFu;
    else if (b < -2147483648.0) v = 0x80000000u;
    else v = (u32)(s32)b;
    res = 0xFFF8000000000000ull | v;
    if (v == 0 && (cx_d2u(b) >> 63)) res |= 0x100000000ull;
    return res;
}

#if defined(_XBOX)
static CX_INLINE double wr_i2d(const s64 *p) { return __fcfid(*(const double *)p); }
static CX_INLINE void wr_f2i(float q, s64 *out) { *(double *)out = __fctiwz((double)q); }
#else
static CX_INLINE double wr_i2d(const s64 *p) { return (double)*p; }
static CX_INLINE void wr_f2i(float q, s64 *out) { *out = (s64)(u32)wr_fctiwz_bits(q); }
#endif

static CX_INLINE u32 wr_phase_bit(u32 word, u32 phase, u32 *ca)
{
    u32 n = (0x1Fu - (u32)((s32)phase >> 9)) & 0x3Fu;
    if (n > 31)
    {
        *ca = (word >> 31) & 1;
        return (word >> 31) & 1;
    }
    *ca = (word >> 31) && (word & ((1u << n) - 1)) ? 1 : 0;
    return (u32)((s32)word >> n) & 1;
}

static CX_INLINE int wr_apart(u32 a, u32 an, u32 b, u32 bn) { return a + an <= b || b + bn <= a; }

int cx_jit_hle_loop_wrwater_i(CxJit *j, u32 pc, u32 index)
{
    static s64 s_iv[1024], s_ov[1024];
    static u16 s_ix[1024], s_so[1024];
    CxGekko *c = &j->sys->cpu;
    u8 *ram = j->sys->bus.ram;
    const u8 *pt, *amps, *phs, *sine;
    u8 *cell;
    u32 r26 = c->gpr[26], r3 = c->gpr[3], r6 = c->gpr[6], r7 = c->gpr[7], r1 = c->gpr[1], r29 = c->gpr[29], r31 = c->gpr[31];
    s32 cols, nrows, row = (s32)c->gpr[5];
    u32 p44, p48, p4c, p80, n, k, i, rowBytes, tabBytes, cellBytes, bitWord = 0, bitTab, dummy;
    u32 nz = 0, acts = 0, actOld = 0, actT = 0, actAmp = 0, actSo = 0;
    int haveAct = 0, byBit;
    float f2;
    (void)pc;
    j->curIndex = index;
    if (!c->fastFpu || (c->fpscr & 3) || c->gpr[30] != 0x43300000u || c->ps0[31] != 0x4330000080000000ull) return 0;
    if (!loop_range(j, r26, 0x8C, 0)) return 0;
    pt = ram + (r26 - 0x80000000u);
    cols = (s16)cx_load_be16(pt + 0x1C);
    nrows = (s16)cx_load_be16(pt + 0x1E);
    if (cols < 1 || cols > 1024 || row < 0 || nrows - row < 2) return 0;
    n = (u32)(nrows - row) - 1;
    p44 = cx_load_be32(pt + 0x44);
    p48 = cx_load_be32(pt + 0x48);
    p4c = cx_load_be32(pt + 0x4C);
    p80 = cx_load_be32(pt + 0x80);
    byBit = (s32)p4c < 0x40;
    bitTab = r29 + 4 * p4c;
    rowBytes = 4 * (u32)cols + 8 * p80;
    tabBytes = n * (u32)cols * 4;
    cellBytes = n * rowBytes;
    if (p80 > 4096 || (byBit && (s32)p4c < 0) || !loop_range(j, r6, tabBytes, 0) || !loop_range(j, r7, tabBytes, 0) ||
        !loop_range(j, r31, 0x3FF4, 0) || !wr_cells(j, r3, cellBytes, r26) || !loop_range(j, r1 + 0x50, 16, 1) ||
        (byBit && !loop_range(j, bitTab, 4, 0)) ||
        !wr_apart(r3, cellBytes, r6, tabBytes) || !wr_apart(r3, cellBytes, r7, tabBytes) || !wr_apart(r3, cellBytes, r31, 0x3FF4) ||
        !wr_apart(r3, cellBytes, r1 + 0x50, 16) || !wr_apart(r1 + 0x50, 16, r6, tabBytes) || !wr_apart(r1 + 0x50, 16, r7, tabBytes) ||
        !wr_apart(r1 + 0x50, 16, r31, 0x3FF4) || !wr_apart(r1 + 0x50, 16, r26, 0x8C) ||
        (byBit && (!wr_apart(r3, cellBytes, bitTab, 4) || !wr_apart(r1 + 0x50, 16, bitTab, 4))))
    {
        j->stats.nativeLoopRefused++;
        return 0;
    }
    if (byBit) bitWord = cx_load_be32(ram + (bitTab - 0x80000000u));
    amps = ram + (r6 - 0x80000000u);
    phs = ram + (r7 - 0x80000000u);
    sine = ram + (r31 - 0x80000000u);
    cell = ram + (r3 - 0x80000000u);
    f2 = g4q_lf(pt + 0x24);
    for (k = 0; k < n; k++)
    {
        u32 m = 0;
        for (i = 0; i < (u32)cols; i++)
        {
            u32 amp = cx_load_be32(amps + 4 * i), phase;
            if (!amp) continue;
            nz++;
            phase = (cx_load_be32(phs + 4 * i) + p44) & p48;
            if (byBit)
            {
                if (!wr_phase_bit(bitWord, phase, &dummy)) continue;
            }
            else if ((s32)phase >= (s32)p4c) continue;
            s_iv[m] = (s64)((s32)amp >> 4);
            s_ix[m] = (u16)i;
            s_so[m] = (u16)((phase << 4) & 0x3FF0u);
            m++;
        }
        for (i = 0; i < m; i++)
        {
            float f1 = (float)wr_i2d(&s_iv[i]);
            float p = f1 * g4q_lf(sine + s_so[i]);
            float q = f2 * p;
            wr_f2i(q, &s_ov[i]);
        }
        for (i = 0; i < m; i++)
        {
            u8 *p = cell + 4 * s_ix[i];
            u32 old = (u32)(s32)(s16)cx_load_be16(p), t = (u32)s_ov[i];
            cx_store_be32(p, (old + (u32)((s32)(t - old) >> 3)) << 16);
            actOld = old;
            actT = t;
        }
        if (m)
        {
            haveAct = 1;
            actAmp = cx_load_be32(amps + 4 * s_ix[m - 1]);
            actSo = s_so[m - 1];
            acts += m;
        }
        amps += 4 * cols;
        phs += 4 * cols;
        cell += rowBytes;
    }
    {
        u32 total = n * (u32)cols, g = total, ca = (c->xer >> 29) & 1, x = actT - actOld, ca3 = ((s32)x < 0 && (x & 7)) ? 1 : 0;
        const u8 *a0 = ram + (r6 - 0x80000000u), *p0 = ram + (r7 - 0x80000000u);
        while (g && !cx_load_be32(a0 + 4 * (g - 1))) g--;
        if (haveAct) ca = ca3;
        if (g)
        {
            u32 pw = cx_load_be32(p0 + 4 * (g - 1)), phase = (pw + p44) & p48, bitCa = 0;
            int on = byBit ? (int)wr_phase_bit(bitWord, phase, &bitCa) : (s32)phase < (s32)p4c;
            c->gpr[10] = p48;
            if (on)
            {
                c->gpr[8] = actOld + (u32)((s32)x >> 3);
                c->gpr[9] = actOld;
            }
            else if (byBit)
            {
                c->gpr[8] = 0;
                c->gpr[9] = bitWord;
                ca = bitCa;
            }
            else
            {
                c->gpr[8] = p4c;
                c->gpr[9] = pw;
            }
        }
        c->gpr[11] = cx_load_be32(a0 + 4 * (total - 1));
        c->xer = (c->xer & ~0x20000000u) | (ca << 29);
        if (haveAct)
        {
            s32 v = (s32)actAmp >> 4;
            float f1 = (float)(double)v;
            float p = f1 * g4q_lf(sine + actSo);
            float q = f2 * p;
            u64 bits = wr_fctiwz_bits(q);
            c->ps0[2] = c->ps1[2] = cx_convert_to_double(cx_load_be32(pt + 0x24));
            c->ps0[1] = c->ps1[1] = cx_d2u((double)f1);
            c->ps0[0] = bits;
            c->ps1[0] = cx_d2u((double)q);
            cx_store_be32(ram + (r1 - 0x80000000u) + 0x50, 0x43300000u);
            cx_store_be32(ram + (r1 - 0x80000000u) + 0x54, (u32)v ^ 0x80000000u);
            cx_store_be32(ram + (r1 - 0x80000000u) + 0x58, (u32)(bits >> 32));
            cx_store_be32(ram + (r1 - 0x80000000u) + 0x5C, (u32)bits);
        }
    }
    c->gpr[5] = (u32)row + n;
    c->gpr[6] = r6 + tabBytes;
    c->gpr[7] = r7 + tabBytes;
    c->gpr[3] = r3 + cellBytes;
    c->cycles += (u64)n * (8 + 10 * (u64)cols) + 14 * (u64)nz + 26 * (u64)acts;
    j->stats.nativeLoops++;
    j->stats.nativeLoopIters += (u64)n * (u32)cols;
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
#define MX_ST(a, v) (cx_store_be32(ram + ((a) - 0x80000000u), (v)), cx_bus_mark(&j->sys->bus, (a) - 0x80000000u, 4))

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

static const u32 s_mhEmit[33] = {
    0x7C112A14u, 0x807C0028u, 0x5404083Cu, 0x38A50001u, 0x7C03222Eu, 0x1C00000Cu, 0x7C740214u, 0xC0430008u,
    0xC0230004u, 0xC0030000u, 0xD01F8000u, 0xD03F8000u, 0xD05F8000u, 0x807C0028u, 0x7C03222Eu, 0x1C00000Cu,
    0x7C730214u, 0xC0430008u, 0xC0230004u, 0xC0030000u, 0xD01F8000u, 0xD03F8000u, 0xD05F8000u, 0x807C0028u,
    0x7C03222Eu, 0xB01F8000u, 0x807C0028u, 0x7C03222Eu, 0xB01F8000u, 0x807C001Cu, 0x7C171A2Eu, 0x7C050000u,
    0x4180FF80u,
};

const u32 *cx_jit_loop_mhemit_words(u32 *count)
{
    *count = (u32)(sizeof(s_mhEmit) / sizeof(s_mhEmit[0]));
    return s_mhEmit;
}

static CX_INLINE void mh_gp(CxJit *j, const u8 *p, u32 n)
{
    u8 *d = j->gatherPtr + j->gatherLen;
    u32 k;
    for (k = 0; k < n; k++) d[k] = p[k];
    j->gatherLen += n;
}

int cx_jit_hle_loop_mhemit(CxJit *j, u32 pc, u32 index)
{
    CxGekko *c = &j->sys->cpu;
    u32 r5 = c->gpr[5], r17 = c->gpr[17], r19 = c->gpr[19], r20 = c->gpr[20], r23 = c->gpr[23], r28 = c->gpr[28];
    u32 list, counts, count, done, k;
    const u8 *cp;
    j->curIndex = index;
    if (pc - 0x80000000u >= (u32)CX_RAM_SIZE - sizeof(s_mhEmit)) return 0;
    for (k = 0; k < 33; k++)
        if (cx_load_be32(j->sys->bus.ram + (pc - 0x80000000u) + 4 * k) != s_mhEmit[k])
            return 0;
    if (c->gpr[31] != 0xCC010000u || !g4q_r32(j, r28 + 0x28, &list) || !g4q_r32(j, r28 + 0x1C, &counts) ||
        !(cp = g4q_at(j, counts + r23, 2, 0)))
    {
        j->stats.nativeLoopRefused++;
        return 0;
    }
    count = cx_load_be16(cp);
    if ((s32)r5 >= (s32)count - 1) return 0;
    for (done = 0; (s32)(r5 + done) < (s32)count - 1; done++)
    {
        if (j->gatherLen + j->sys->gpu.gatherCount + 28 >= j->gatherLimit) break;
        const u8 *ip = g4q_at(j, list + 2 * (r17 + r5 + done), 2, 0), *pp, *np;
        u32 i;
        if (!ip) break;
        i = cx_load_be16(ip);
        pp = g4q_at(j, r20 + 12 * i, 12, 0);
        np = g4q_at(j, r19 + 12 * i, 12, 0);
        if (!pp || !np) break;
        mh_gp(j, pp, 4);
        mh_gp(j, pp + 4, 4);
        mh_gp(j, pp + 8, 4);
        mh_gp(j, np, 4);
        mh_gp(j, np + 4, 4);
        mh_gp(j, np + 8, 4);
        mh_gp(j, ip, 2);
        mh_gp(j, ip, 2);
    }
    c->gpr[5] = r5 + done;
    c->cycles += 33 * (u64)done;
    j->stats.nativeLoops++;
    j->stats.nativeLoopIters += done;
    return 0;
}

static const u32 s_ggsBox[49] = {
    0xC0030080u, 0xC0250000u, 0xFC000840u, 0x40800008u, 0x48000008u, 0xFC000890u, 0xD0030080u, 0xC0030084u,
    0xC0250004u, 0xFC000840u, 0x40800008u, 0x48000008u, 0xFC000890u, 0xD0030084u, 0xC0030088u, 0xC0250008u,
    0xFC000840u, 0x40800008u, 0x48000008u, 0xFC000890u, 0xD0030088u, 0xC0030090u, 0xC0250000u, 0xFC000840u,
    0x40810008u, 0x48000008u, 0xFC000890u, 0xD0030090u, 0xC0030094u, 0xC0250004u, 0xFC000840u, 0x40810008u,
    0x48000008u, 0xFC000890u, 0xD0030094u, 0xC0030098u, 0xC0250008u, 0xFC000840u, 0x40810008u, 0x48000008u,
    0xFC000890u, 0xD0030098u, 0x38A50010u, 0x38E70001u, 0xA88300B2u, 0xA80300B0u, 0x7C0401D6u, 0x7C070000u,
    0x4180FF40u,
};

const u32 *cx_jit_loop_ggsbox_words(u32 *count)
{
    *count = (u32)(sizeof(s_ggsBox) / sizeof(s_ggsBox[0]));
    return s_ggsBox;
}

int cx_jit_hle_loop_ggsbox(CxJit *j, u32 pc, u32 index)
{
    CxGekko *c = &j->sys->cpu;
    u32 r3 = c->gpr[3], r5 = c->gpr[5], r7 = c->gpr[7], done, k;
    const u8 *cnt;
    u8 *box;
    float lo[3], hi[3];
    s32 total;
    (void)pc;
    j->curIndex = index;
    box = g4q_at(j, r3 + 0x80, 16, 1);
    cnt = g4q_at(j, r3 + 0xB0, 4, 0);
    if (!box || !cnt || !g4q_at(j, r3 + 0x90, 12, 1))
    {
        j->stats.nativeLoopRefused++;
        return 0;
    }
    total = (s32)((u32)(s32)(s16)cx_load_be16(cnt + 2) * (u32)(s32)(s16)cx_load_be16(cnt));
    if ((s32)r7 >= total - 1) return 0;
    if (!g4q_apart(r5, 16 * (u32)(total - 1 - (s32)r7), r3 + 0x80, 0x34))
    {
        j->stats.nativeLoopRefused++;
        return 0;
    }
    for (k = 0; k < 3; k++)
    {
        lo[k] = g4q_lf(box + 4 * k);
        hi[k] = g4q_lf(g4q_at(j, r3 + 0x90, 12, 1) + 4 * k);
    }
    for (done = 0; (s32)(r7 + done) < total - 1; done++)
    {
        const u8 *v = g4q_at(j, r5 + 16 * done, 12, 0);
        if (!v) break;
        for (k = 0; k < 3; k++)
        {
            float f = g4q_lf(v + 4 * k);
            if (!(lo[k] < f)) lo[k] = f;
            if (!(hi[k] > f)) hi[k] = f;
        }
    }
    {
        u8 *mx = g4q_at(j, r3 + 0x90, 12, 1);
        for (k = 0; k < 3; k++)
        {
            g4q_sf(box + 4 * k, lo[k]);
            g4q_sf(mx + 4 * k, hi[k]);
        }
    }
    c->gpr[5] = r5 + 16 * done;
    c->gpr[7] = r7 + done;
    c->cycles += 49 * (u64)done;
    j->stats.nativeLoops++;
    j->stats.nativeLoopIters += done;
    return 0;
}

static const u32 s_mhSkin[133] = {
    0x801C0014u, 0xC3D50024u, 0x28000000u, 0x41820054u, 0x7C80CA14u, 0xC0350008u, 0xC0040008u, 0x3861002Cu,
    0xC0750004u, 0x38A10014u, 0xC0440004u, 0xEC81002Au, 0xC0350000u, 0xC0040000u, 0xEC43102Au, 0xEC01002Au,
    0xD081001Cu, 0xD0410018u, 0xD0010014u, 0x88150034u, 0x5400103Au, 0x7C9F002Eu, 0x4BFED485u, 0x4800001Cu,
    0x88150034u, 0x7EA5AB78u, 0x3861002Cu, 0x5400103Au, 0x7C9F002Eu, 0x4BFED469u, 0x88150034u, 0x38610020u,
    0x38B50010u, 0x5400103Au, 0x7C9F002Eu, 0x4BFED329u, 0xC001002Cu, 0x3B550004u, 0x3A200001u, 0xEC0007B2u,
    0xD0180000u, 0xC0010030u, 0xEC0007B2u, 0xD0180004u, 0xC0010034u, 0xEC0007B2u, 0xD0180008u, 0xC0010020u,
    0xEC0007B2u, 0xD0170000u, 0xC0010024u, 0xEC0007B2u, 0xD0170004u, 0xC0010028u, 0xEC0007B2u, 0xD0170008u,
    0xC3DA0024u, 0xFC1FF000u, 0x4182010Cu, 0x801C0014u, 0x28000000u, 0x41820058u, 0x7C80CA14u, 0xC0350008u,
    0xC0040008u, 0x38110034u, 0xC0750004u, 0x3861002Cu, 0xC0440004u, 0xEC81002Au, 0xC0350000u, 0x38A10008u,
    0xC0040000u, 0xEC43102Au, 0xEC01002Au, 0xD0810010u, 0xD041000Cu, 0xD0010008u, 0x7C1500AEu, 0x5400103Au,
    0x7C9F002Eu, 0x4BFED399u, 0x48000020u, 0x38110034u, 0x7EA5AB78u, 0x7C1500AEu, 0x3861002Cu, 0x5400103Au,
    0x7C9F002Eu, 0x4BFED379u, 0x38110034u, 0x38610020u, 0x7C1500AEu, 0x38B50010u, 0x5400103Au, 0x7C9F002Eu,
    0x4BFED235u, 0xC021002Cu, 0x3A310001u, 0xC0180000u, 0x2C110004u, 0x3B5A0004u, 0xEC0107BAu, 0xD0180000u,
    0xC0210030u, 0xC0180004u, 0xEC0107BAu, 0xD0180004u, 0xC0210034u, 0xC0180008u, 0xEC0107BAu, 0xD0180008u,
    0xC0210020u, 0xC0170000u, 0xEC0107BAu, 0xD0170000u, 0xC0210024u, 0xC0170004u, 0xEC0107BAu, 0xD0170004u,
    0xC0210028u, 0xC0170008u, 0xEC0107BAu, 0xD0170008u, 0x4180FEF0u, 0x3AB50038u, 0x3B39000Cu, 0x3B18000Cu,
    0x3AF7000Cu, 0x3A520001u, 0x801C0008u, 0x7C120040u, 0x4180FDF0u,
};
static const u32 s_mhXform[37] = {
    0xC0250004u, 0xC0040010u, 0xC0450000u, 0xEC010032u, 0xC0240000u, 0xC0850008u, 0xC0640020u, 0xEC02007Au,
    0xC0240030u, 0xEC0400FAu, 0xEC01002Au, 0xD0030000u, 0xC0250004u, 0xC0040014u, 0xC0450000u, 0xEC010032u,
    0xC0240004u, 0xC0850008u, 0xC0640024u, 0xEC02007Au, 0xC0240034u, 0xEC0400FAu, 0xEC01002Au, 0xD0030004u,
    0xC0250004u, 0xC0040018u, 0xC0450000u, 0xEC010032u, 0xC0240008u, 0xC0850008u, 0xC0640028u, 0xEC02007Au,
    0xC0240038u, 0xEC0400FAu, 0xEC01002Au, 0xD0030008u, 0x4E800020u,
};
static const u32 s_mhNormal[31] = {
    0xC0250004u, 0xC0040010u, 0xC0450000u, 0xEC010032u, 0xC0240000u, 0xC0850008u, 0xC0640020u, 0xEC02007Au,
    0xEC0400FAu, 0xD0030000u, 0xC0250004u, 0xC0040014u, 0xC0450000u, 0xEC010032u, 0xC0240004u, 0xC0850008u,
    0xC0640024u, 0xEC02007Au, 0xEC0400FAu, 0xD0030004u, 0xC0250004u, 0xC0040018u, 0xC0450000u, 0xEC010032u,
    0xC0240008u, 0xC0850008u, 0xC0640028u, 0xEC02007Au, 0xEC0400FAu, 0xD0030008u, 0x4E800020u,
};

const u32 *cx_jit_loop_mhskin_words(u32 *count)
{
    *count = (u32)(sizeof(s_mhSkin) / sizeof(s_mhSkin[0]));
    return s_mhSkin;
}

static int mh_code_is(CxJit *j, u32 ea, const u32 *w, u32 n)
{
    u32 k;
    if (ea - 0x80000000u > (u32)CX_RAM_SIZE - 4 * n) return 0;
    for (k = 0; k < n; k++)
        if (cx_load_be32(j->sys->bus.ram + (ea - 0x80000000u) + 4 * k) != w[k]) return 0;
    return 1;
}

int cx_jit_hle_loop_mhskin(CxJit *j, u32 pc, u32 index)
{
    enum { CHUNK = 64 };
    CxGekko *c = &j->sys->cpu;
    u8 *ram = j->sys->bus.ram;
    u32 r18 = c->gpr[18], r21 = c->gpr[21], r23 = c->gpr[23], r24 = c->gpr[24], r25 = c->gpr[25], r28 = c->gpr[28];
    u32 r1 = c->gpr[1], r31 = c->gpr[31], count, offs, n, done, k, nrec;
    u32 lastMulti = 0xFFFFFFFFu;
    float lastSum[3];
    double f31;
    static float s_rec[16 * 4 * CHUNK];
    u8 *out[CHUNK][2];
    u32 recEnd[CHUNK];
    u64 cyc = 0;
    j->curIndex = index;
    if (!j->mhKernel || !(c->msr & CX_MSR_FP) || !mh_code_is(j, pc, s_mhSkin, 133) || !mh_code_is(j, 0x800EF258u, s_mhXform, 37) ||
        !mh_code_is(j, 0x800EF130u, s_mhNormal, 31) || !g4q_r32(j, r28 + 8, &count) || !g4q_r32(j, r28 + 0x14, &offs))
    {
        j->stats.nativeLoopRefused++;
        return 0;
    }
    if (count <= r18 + 1 || count - r18 > 0x100000u) return 0;
    if (!g4q_at(j, r1 + 8, 12, 1))
    {
        j->stats.nativeLoopRefused++;
        return 0;
    }
    n = count - r18 - 1;
    if (!g4q_apart(r24, 12 * n, r23, 12 * n) || !g4q_apart(r24, 12 * n, r21, 0x38 * n) || !g4q_apart(r23, 12 * n, r21, 0x38 * n) ||
        !g4q_apart(r24, 12 * n, r31, 0x400) || !g4q_apart(r23, 12 * n, r31, 0x400) || !g4q_apart(r24, 12 * n, r1 + 8, 0x30) ||
        !g4q_apart(r23, 12 * n, r1 + 8, 0x30) || !g4q_apart(r1 + 8, 0x30, r21, 0x38 * n) || !g4q_apart(r1 + 8, 0x30, r31, 0x400) ||
        (offs && (!g4q_apart(r24, 12 * n, offs + r25, 12 * n) || !g4q_apart(r23, 12 * n, offs + r25, 12 * n))))
    {
        j->stats.nativeLoopRefused++;
        return 0;
    }
    memcpy(&f31, &c->ps0[31], 8);
    for (done = 0; done < n;)
    {
        u32 len = n - done < CHUNK ? n - done : CHUNK, i, m;
        nrec = 0;
        for (i = 0; i < len; i++)
        {
            u32 v = done + i, b;
            const u8 *pp = g4q_at(j, r21 + 0x38 * v, 12, 0), *np = g4q_at(j, r21 + 0x38 * v + 0x10, 12, 0);
            const u8 *wp = g4q_at(j, r21 + 0x38 * v + 0x24, 16, 0), *bp = g4q_at(j, r21 + 0x38 * v + 0x34, 4, 0), *op = NULL;
            u8 *pa = g4q_at(j, r24 + 12 * v, 12, 1), *na = g4q_at(j, r23 + 12 * v, 12, 1);
            float p[3];
            u32 nb, r0 = nrec;
            if (!pp || !np || !wp || !bp || !pa || !na) break;
            if (offs && !(op = g4q_at(j, offs + r25 + 12 * v, 12, 0))) break;
            for (k = 0; k < 3; k++) p[k] = op ? g4q_lf(pp + 4 * k) + g4q_lf(op + 4 * k) : g4q_lf(pp + 4 * k);
            for (nb = 1; nb < 4 && (double)g4q_lf(wp + 4 * nb) != f31; nb++) {}
            for (b = 0; b < nb; b++)
            {
                float *r = s_rec + 16 * nrec;
                u32 mat;
                const u8 *mp;
                if (!g4q_r32(j, r31 + 4 * bp[b], &mat) || !(mp = g4q_at(j, mat, 0x3C, 0)) || !g4q_apart(mat, 0x3C, r24, 12 * n) ||
                    !g4q_apart(mat, 0x3C, r23, 12 * n) || !g4q_apart(mat, 0x3C, r1 + 8, 0x30))
                    break;
                r[0] = p[0];
                r[1] = p[1];
                r[2] = p[2];
                r[3] = g4q_lf(np);
                r[4] = g4q_lf(np + 4);
                r[5] = g4q_lf(np + 8);
                r[6] = g4q_lf(wp + 4 * b);
                ((u32 *)r)[7] = (u32)(mp - ram);
                ((u32 *)r)[8] = b;
                nrec++;
            }
            if (b < nb)
            {
                nrec = r0;
                break;
            }
            out[i][0] = pa;
            out[i][1] = na;
            recEnd[i] = nrec - 1;
            cyc += 100 + 95 * (u64)(nb - 1);
            if (nb > 1 && offs)
            {
                lastMulti = v;
                lastSum[0] = p[0];
                lastSum[1] = p[1];
                lastSum[2] = p[2];
            }
        }
        if (nrec) j->mhKernel(s_rec, nrec, ram);
        for (m = 0; m < i; m++)
        {
            const float *r = s_rec + 16 * recEnd[m];
            for (k = 0; k < 3; k++)
            {
                g4q_sf(out[m][0] + 4 * k, r[10 + k]);
                g4q_sf(out[m][1] + 4 * k, r[13 + k]);
            }
        }
        done += i;
        if (i < len) break;
    }
    if (lastMulti != 0xFFFFFFFFu)
    {
        u8 *sp = g4q_at(j, r1 + 8, 12, 1);
        if (sp)
            for (k = 0; k < 3; k++) g4q_sf(sp + 4 * k, lastSum[k]);
    }
    c->gpr[18] = r18 + done;
    c->gpr[21] = r21 + 0x38 * done;
    c->gpr[23] = r23 + 12 * done;
    c->gpr[24] = r24 + 12 * done;
    c->gpr[25] = r25 + 12 * done;
    c->cycles += cyc;
    j->stats.nativeLoops++;
    j->stats.nativeLoopIters += done;
    return 0;
}

static const u32 s_ggsQuad[68] = {
    0x7FE3FB78u, 0x7FC4F378u, 0x38A10008u, 0x48C630C5u, 0xA81D0008u, 0x3BDE0010u, 0x93210018u, 0x3B9CFFFFu,
    0x6C008000u, 0xC0210008u, 0x9001001Cu, 0xC8010018u, 0x93210020u, 0xEC00F828u, 0x93210028u, 0xEC010028u,
    0x93210030u, 0xD01A0030u, 0xD01A0000u, 0xA81D0008u, 0xC0210008u, 0x6C008000u, 0x90010024u, 0xC8010020u,
    0xEC00F828u, 0xEC01002Au, 0xD01A0020u, 0xD01A0010u, 0xA81D000Au, 0xC021000Cu, 0x6C008000u, 0x9001002Cu,
    0xC8010028u, 0xEC00F828u, 0xEC010028u, 0xD01A0014u, 0xD01A0004u, 0xA81D000Au, 0xC021000Cu, 0x6C008000u,
    0x90010034u, 0xC8010030u, 0xEC00F828u, 0xEC01002Au, 0xD01A0034u, 0xD01A0024u, 0xC0010010u, 0xD01A0038u,
    0xD01A0028u, 0xD01A0018u, 0xD01A0008u, 0x3B5A0040u, 0xA01D0004u, 0xB01B000Cu, 0xB01B0000u, 0xA01D000Cu,
    0xB01B0008u, 0xB01B0004u, 0xA01D000Eu, 0xB01B0006u, 0xB01B0002u, 0xA01D0006u, 0x3BBD0010u, 0xB01B000Eu,
    0xB01B000Au, 0x3B7B0010u, 0x2C1C0000u, 0x4082FEF4u,
};
static const u32 s_ggsMultVec[21] = {
    0xE0040000u, 0xE0430000u, 0xE0248008u, 0x10820032u, 0xE0630008u, 0x10A3207Au, 0xE1030010u, 0x10C52994u,
    0xE1230018u, 0x11480032u, 0xF0C58000u, 0x1169507Au, 0xE0430020u, 0x118B5B14u, 0xE0630028u, 0x10820032u,
    0xF1858004u, 0x10A3207Au, 0x10C52994u, 0xF0C58008u, 0x4E800020u,
};

const u32 *cx_jit_loop_ggsquad_words(u32 *count)
{
    *count = (u32)(sizeof(s_ggsQuad) / sizeof(s_ggsQuad[0]));
    return s_ggsQuad;
}

int cx_jit_hle_loop_ggsquad(CxJit *j, u32 pc, u32 index)
{
    enum { CHUNK = 64 };
    CxGekko *c = &j->sys->cpu;
    u32 r1 = c->gpr[1], r26 = c->gpr[26], r27 = c->gpr[27], r28 = c->gpr[28], r29 = c->gpr[29], r30 = c->gpr[30], r31 = c->gpr[31];
    u32 n, done, k;
    static float s_rec[16 + 8 * CHUNK];
    const u8 *mp;
    (void)pc;
    j->curIndex = index;
    if (!j->ggsKernel || !(c->msr & CX_MSR_FP) || c->spr[CX_SPR_GQR0] != 0 || (c->spr[CX_SPR_HID2] & 0xA0000000u) != 0xA0000000u ||
        c->gpr[25] != 0x43300000u || c->ps0[31] != 0x4330000080000000ull || !mh_code_is(j, 0x8002591Cu, s_ggsMultVec, 21) ||
        !(mp = g4q_at(j, r31, 0x30, 0)))
    {
        j->stats.nativeLoopRefused++;
        return 0;
    }
    if (r28 < 2 || r28 > 0x10000u) return 0;
    n = r28 - 1;
    if (!g4q_apart(r26, 0x40 * n, r27, 0x10 * n) || !g4q_apart(r26, 0x40 * n, r29, 0x10 * n) || !g4q_apart(r26, 0x40 * n, r30, 0x10 * n) ||
        !g4q_apart(r26, 0x40 * n, r31, 0x30) || !g4q_apart(r26, 0x40 * n, r1 + 8, 0x30) || !g4q_apart(r27, 0x10 * n, r29, 0x10 * n) ||
        !g4q_apart(r27, 0x10 * n, r30, 0x10 * n) || !g4q_apart(r27, 0x10 * n, r31, 0x30) || !g4q_apart(r27, 0x10 * n, r1 + 8, 0x30))
    {
        j->stats.nativeLoopRefused++;
        return 0;
    }
    for (k = 0; k < 12; k++) s_rec[k] = g4q_lf(mp + 4 * k);
    s_rec[12] = 1.0f;
    for (done = 0; done < n;)
    {
        u32 len = n - done < CHUNK ? n - done : CHUNK, i, got;
        u8 *cw[CHUNK], *pw[CHUNK];
        const u8 *sz[CHUNK];
        for (got = 0; got < len; got++)
        {
            u32 v = done + got;
            const u8 *vp = g4q_at(j, r30 + 16 * v, 12, 0);
            float *r = s_rec + 16 + 8 * got;
            sz[got] = g4q_at(j, r29 + 16 * v, 16, 0);
            cw[got] = g4q_at(j, r26 + 0x40 * v, 0x40, 1);
            pw[got] = g4q_at(j, r27 + 0x10 * v, 0x10, 1);
            if (!vp || !sz[got] || !cw[got] || !pw[got]) break;
            r[0] = g4q_lf(vp);
            r[1] = g4q_lf(vp + 4);
            r[2] = g4q_lf(vp + 8);
        }
        if (got) j->ggsKernel(s_rec, got);
        for (i = 0; i < got; i++)
        {
            const float *t = s_rec + 16 + 8 * i + 4;
            const u8 *s = sz[i];
            u8 *q = cw[i], *h = pw[i];
            float a = (float)(s16)cx_load_be16(s + 8), b = (float)(s16)cx_load_be16(s + 10);
            float x0 = t[0] - a, x1 = t[0] + a, y0 = t[1] - b, y1 = t[1] + b;
            u16 h4 = cx_load_be16(s + 4), h6 = cx_load_be16(s + 6), hc = cx_load_be16(s + 12), he = cx_load_be16(s + 14);
            g4q_sf(q + 0x00, x0);
            g4q_sf(q + 0x04, y0);
            g4q_sf(q + 0x08, t[2]);
            g4q_sf(q + 0x10, x1);
            g4q_sf(q + 0x14, y0);
            g4q_sf(q + 0x18, t[2]);
            g4q_sf(q + 0x20, x1);
            g4q_sf(q + 0x24, y1);
            g4q_sf(q + 0x28, t[2]);
            g4q_sf(q + 0x30, x0);
            g4q_sf(q + 0x34, y1);
            g4q_sf(q + 0x38, t[2]);
            cx_store_be16(h + 0x0, h4);
            cx_store_be16(h + 0x2, he);
            cx_store_be16(h + 0x4, hc);
            cx_store_be16(h + 0x6, he);
            cx_store_be16(h + 0x8, hc);
            cx_store_be16(h + 0xA, h6);
            cx_store_be16(h + 0xC, h4);
            cx_store_be16(h + 0xE, h6);
        }
        done += got;
        if (got < len) break;
    }
    c->gpr[26] = r26 + 0x40 * done;
    c->gpr[27] = r27 + 0x10 * done;
    c->gpr[28] = r28 - done;
    c->gpr[29] = r29 + 0x10 * done;
    c->gpr[30] = r30 + 0x10 * done;
    c->cycles += 90 * (u64)done;
    j->stats.nativeLoops++;
    j->stats.nativeLoopIters += done;
    return 0;
}

static const u32 s_g8sYuv[322] = {
    0x9421FEE0u, 0xDBE10110u, 0xF3E10118u, 0xDBC10100u, 0xF3C10108u, 0xDBA100F0u, 0xF3A100F8u, 0xDB8100E0u,
    0xF38100E8u, 0xDB6100D0u, 0xF36100D8u, 0xDB4100C0u, 0xF34100C8u, 0xDB2100B0u, 0xF32100B8u, 0xDB0100A0u,
    0xF30100A8u, 0xDAE10090u, 0xF2E10098u, 0xDAC10080u, 0xF2C10088u, 0xDAA10070u, 0xF2A10078u, 0xBDE1002Cu,
    0x3CC08037u, 0x3CA08025u, 0x3806DCE0u, 0xC2A5DD74u, 0x90010010u, 0x7C14E2A6u, 0x38C00004u, 0x80A10010u,
    0x64C60004u, 0x90050000u, 0x7CD4E3A6u, 0x80E3000Cu, 0x3BA00000u, 0x80C40008u, 0x3AC00000u, 0x7CE01670u,
    0x80A4000Cu, 0x7C000194u, 0x81240000u, 0x9001000Cu, 0x7CC01670u, 0x7C000194u, 0x7C872850u, 0x90010008u,
    0x7C801670u, 0x80830010u, 0x7C000194u, 0x82A30004u, 0x7D3F4B78u, 0x82830008u, 0x54E8F0BEu, 0x83830000u,
    0x548AF87Eu, 0x3BC90020u, 0x540C2036u, 0x80610010u, 0x1C08000Cu, 0x5504103Au, 0x39631020u, 0x39230004u,
    0x38E30804u, 0x90010014u, 0x38C30404u, 0x38A30C04u, 0x55031838u, 0x5548103Au, 0x5540083Cu, 0x91010018u,
    0x5588103Au, 0x9101001Cu, 0x48000364u, 0x8101000Cu, 0x7EBBAB78u, 0x7E9AA378u, 0x7E40A214u, 0x7E60AA14u,
    0x7D0903A6u, 0x2C080000u, 0x40810320u, 0x833C0000u, 0xA31B0000u, 0xA2FA0000u, 0x7C1FEFECu, 0x7C1EEFECu,
    0x572C55BAu, 0x56EAD5BAu, 0x5708D5BAu, 0x56F715BAu, 0x571115BAu, 0x572F95BAu, 0x5730D5BAu, 0x573915BAu,
    0x7C0B642Eu, 0x7C6B7C2Eu, 0x7D09542Eu, 0x10201CE0u, 0x7CC7442Eu, 0x7D46542Eu, 0x7D65442Eu, 0x13E1402Au,
    0x7C8B842Eu, 0x7CABCC2Eu, 0x114A582Au, 0x7D86BC2Eu, 0x1361302Au, 0x7DA58C2Eu, 0x13A1502Au, 0x1335FCA0u,
    0x7D29BC2Eu, 0x10442CE0u, 0x7CE78C2Eu, 0x118C682Au, 0x12FDDC20u, 0x13C2482Au, 0x1382602Au, 0x1342382Au,
    0x1315F4A0u, 0x13F5FCE0u, 0x12DCD420u, 0x13D5F4E0u, 0x137DDCE0u, 0x135CD4E0u, 0xF33F4000u, 0xF3FF4002u,
    0xF31F4004u, 0xF3DF4006u, 0xF2FE4000u, 0xF37E4002u, 0xF2DE4004u, 0xF35E4006u, 0x5710063Eu, 0x7F3C202Eu,
    0x7D09542Eu, 0x572F55BAu, 0x572C95BAu, 0x7D46542Eu, 0x572AC63Eu, 0x7C0B7C2Eu, 0x7CC7442Eu, 0x7D65442Eu,
    0x7C6B642Eu, 0x10201CE0u, 0x554C103Au, 0x560A103Au, 0x572815BAu, 0x7C8B642Eu, 0x114A582Au, 0x7CAB442Eu,
    0x13E1402Au, 0x7D86BC2Eu, 0x13A1502Au, 0x7DA5542Eu, 0x1361302Au, 0x1335FCA0u, 0x10442CE0u, 0x7D29BC2Eu,
    0x118C682Au, 0x7CE7542Eu, 0x12FDDC20u, 0x13C2482Au, 0x1382602Au, 0x1342382Au, 0x1315F4A0u, 0x13F5FCE0u,
    0x12DCD420u, 0x13D5F4E0u, 0x137DDCE0u, 0x135CD4E0u, 0xF33F4008u, 0xF3FF400Au, 0xF31F400Cu, 0xF3DF400Eu,
    0xF2FE4008u, 0xF37E400Au, 0xF2DE400Cu, 0xF35E400Eu, 0x7F9C1A14u, 0x833C0000u, 0xA3130000u, 0xA2F20000u,
    0x573155BAu, 0x570CD5BAu, 0x570815BAu, 0x56F8D5BAu, 0x56EA15BAu, 0x573795BAu, 0x5730D5BAu, 0x572F15BAu,
    0x7C0B8C2Eu, 0x7C6BBC2Eu, 0x7D09C42Eu, 0x10201CE0u, 0x7CC7642Eu, 0x7D46C42Eu, 0x7D65642Eu, 0x13E1402Au,
    0x7C8B842Eu, 0x7CAB7C2Eu, 0x114A582Au, 0x7D86542Eu, 0x1361302Au, 0x7DA5442Eu, 0x13A1502Au, 0x1335FCA0u,
    0x7D29542Eu, 0x10442CE0u, 0x7CE7442Eu, 0x118C682Au, 0x12FDDC20u, 0x13C2482Au, 0x1382602Au, 0x1342382Au,
    0x1315F4A0u, 0x13F5FCE0u, 0x12DCD420u, 0x13D5F4E0u, 0x137DDCE0u, 0x135CD4E0u, 0xF33F4010u, 0xF3FF4012u,
    0xF31F4014u, 0xF3DF4016u, 0xF2FE4010u, 0xF37E4012u, 0xF2DE4014u, 0xF35E4016u, 0x7F3C202Eu, 0x7D09C42Eu,
    0x573055BAu, 0x572F95BAu, 0x7C0B842Eu, 0x5730D5BAu, 0x7C6B7C2Eu, 0x572F15BAu, 0x7D46C42Eu, 0x10201CE0u,
    0x7D65642Eu, 0x7C8B842Eu, 0x7CAB7C2Eu, 0x114A582Au, 0x13E1402Au, 0x7CC7642Eu, 0x10442CE0u, 0x7D29542Eu,
    0x13A1502Au, 0x7CE7442Eu, 0x1361302Au, 0x7D86542Eu, 0x7DA5442Eu, 0x13C2482Au, 0x1335FCA0u, 0x118C682Au,
    0x1315F4A0u, 0x12FDDC20u, 0x1382602Au, 0x1342382Au, 0x13F5FCE0u, 0x13D5F4E0u, 0x12DCD420u, 0x137DDCE0u,
    0x135CD4E0u, 0xF33F4018u, 0xF3FF401Au, 0xF31F401Cu, 0xF3DF401Eu, 0xF2FE4018u, 0xF37E401Au, 0xF2DE401Cu,
    0xF35E401Eu, 0x3B9C0004u, 0x7F83E050u, 0x3BFF0040u, 0x3BDE0040u, 0x3B7B0002u, 0x3A730002u, 0x3B5A0002u,
    0x3A520002u, 0x4200FCE8u, 0x81010014u, 0x3AD60001u, 0x7F9C4214u, 0x81010018u, 0x7EB54214u, 0x7E944214u,
    0x8101001Cu, 0x7FFF4214u, 0x7FDE4214u, 0x81010008u, 0x7C164000u, 0x4180FC98u, 0x80610010u, 0x80030000u,
    0x7C14E3A6u, 0xE3E10118u, 0xCBE10110u, 0xE3C10108u, 0xCBC10100u, 0xE3A100F8u, 0xCBA100F0u, 0xE38100E8u,
    0xCB8100E0u, 0xE36100D8u, 0xCB6100D0u, 0xE34100C8u, 0xCB4100C0u, 0xE32100B8u, 0xCB2100B0u, 0xE30100A8u,
    0xCB0100A0u, 0xE2E10098u, 0xCAE10090u, 0xE2C10088u, 0xCAC10080u, 0xE2A10078u, 0xCAA10070u, 0xB9E1002Cu,
    0x38210120u, 0x4E800020u,
};

static const u32 s_criYuv2[312] = {
    0x9421FEE0u, 0xDBE10110u, 0xF3E10118u, 0xDBC10100u, 0xF3C10108u, 0xDBA100F0u, 0xF3A100F8u, 0xDB8100E0u,
    0xF38100E8u, 0xDB6100D0u, 0xF36100D8u, 0xDB4100C0u, 0xF34100C8u, 0xDB2100B0u, 0xF32100B8u, 0xDB0100A0u,
    0xF30100A8u, 0xDAE10090u, 0xF2E10098u, 0xDAC10080u, 0xF2C10088u, 0xDAA10070u, 0xF2A10078u, 0xBDE1002Cu,
    0x38000004u, 0x3CA08009u, 0x3CC0800Cu, 0xC2A5D758u, 0x64000004u, 0x390690A0u, 0x7C14E3A6u, 0x80C3000Cu,
    0x3BA00000u, 0x80E40000u, 0x3AC00000u, 0x7CC01670u, 0x80A4000Cu, 0x7C000194u, 0x82A30004u, 0x9001000Cu,
    0x7CA62850u, 0x80040008u, 0x7CFF3B78u, 0x80830010u, 0x3BC70020u, 0x7C001670u, 0x82830008u, 0x7C000194u,
    0x83830000u, 0x90010008u, 0x54C3F0BEu, 0x548AF87Eu, 0x54AC1036u, 0x1C03000Cu, 0x5464103Au, 0x39681000u,
    0x39280000u, 0x90010010u, 0x38E80800u, 0x38C80400u, 0x38A80C00u, 0x5548103Au, 0x54631838u, 0x91010014u,
    0x5588103Au, 0x5540083Cu, 0x91010018u, 0x48000364u, 0x8101000Cu, 0x7EBBAB78u, 0x7E9AA378u, 0x7E40A214u,
    0x7E60AA14u, 0x7D0903A6u, 0x2C080000u, 0x40810320u, 0x833C0000u, 0xA31B0000u, 0xA2FA0000u, 0x7C1FEFECu,
    0x7C1EEFECu, 0x572C55BAu, 0x56EAD5BAu, 0x5708D5BAu, 0x56F715BAu, 0x571115BAu, 0x572F95BAu, 0x5730D5BAu,
    0x573915BAu, 0x7C0B642Eu, 0x7C6B7C2Eu, 0x7D09542Eu, 0x10201CE0u, 0x7CC7442Eu, 0x7D46542Eu, 0x7D65442Eu,
    0x13E1402Au, 0x7C8B842Eu, 0x7CABCC2Eu, 0x114A582Au, 0x7D86BC2Eu, 0x1361302Au, 0x7DA58C2Eu, 0x13A1502Au,
    0x1335FCA0u, 0x7D29BC2Eu, 0x10442CE0u, 0x7CE78C2Eu, 0x118C682Au, 0x12FDDC20u, 0x13C2482Au, 0x1382602Au,
    0x1342382Au, 0x1315F4A0u, 0x13F5FCE0u, 0x12DCD420u, 0x13D5F4E0u, 0x137DDCE0u, 0x135CD4E0u, 0xF33F4000u,
    0xF3FF4002u, 0xF31F4004u, 0xF3DF4006u, 0xF2FE4000u, 0xF37E4002u, 0xF2DE4004u, 0xF35E4006u, 0x5710063Eu,
    0x7F3C202Eu, 0x7D09542Eu, 0x572F55BAu, 0x572C95BAu, 0x7D46542Eu, 0x572AC63Eu, 0x7C0B7C2Eu, 0x7CC7442Eu,
    0x7D65442Eu, 0x7C6B642Eu, 0x10201CE0u, 0x554C103Au, 0x560A103Au, 0x572815BAu, 0x7C8B642Eu, 0x114A582Au,
    0x7CAB442Eu, 0x13E1402Au, 0x7D86BC2Eu, 0x13A1502Au, 0x7DA5542Eu, 0x1361302Au, 0x1335FCA0u, 0x10442CE0u,
    0x7D29BC2Eu, 0x118C682Au, 0x7CE7542Eu, 0x12FDDC20u, 0x13C2482Au, 0x1382602Au, 0x1342382Au, 0x1315F4A0u,
    0x13F5FCE0u, 0x12DCD420u, 0x13D5F4E0u, 0x137DDCE0u, 0x135CD4E0u, 0xF33F4008u, 0xF3FF400Au, 0xF31F400Cu,
    0xF3DF400Eu, 0xF2FE4008u, 0xF37E400Au, 0xF2DE400Cu, 0xF35E400Eu, 0x7F9C1A14u, 0x833C0000u, 0xA3130000u,
    0xA2F20000u, 0x573155BAu, 0x570CD5BAu, 0x570815BAu, 0x56F8D5BAu, 0x56EA15BAu, 0x573795BAu, 0x5730D5BAu,
    0x572F15BAu, 0x7C0B8C2Eu, 0x7C6BBC2Eu, 0x7D09C42Eu, 0x10201CE0u, 0x7CC7642Eu, 0x7D46C42Eu, 0x7D65642Eu,
    0x13E1402Au, 0x7C8B842Eu, 0x7CAB7C2Eu, 0x114A582Au, 0x7D86542Eu, 0x1361302Au, 0x7DA5442Eu, 0x13A1502Au,
    0x1335FCA0u, 0x7D29542Eu, 0x10442CE0u, 0x7CE7442Eu, 0x118C682Au, 0x12FDDC20u, 0x13C2482Au, 0x1382602Au,
    0x1342382Au, 0x1315F4A0u, 0x13F5FCE0u, 0x12DCD420u, 0x13D5F4E0u, 0x137DDCE0u, 0x135CD4E0u, 0xF33F4010u,
    0xF3FF4012u, 0xF31F4014u, 0xF3DF4016u, 0xF2FE4010u, 0xF37E4012u, 0xF2DE4014u, 0xF35E4016u, 0x7F3C202Eu,
    0x7D09C42Eu, 0x573055BAu, 0x572F95BAu, 0x7C0B842Eu, 0x5730D5BAu, 0x7C6B7C2Eu, 0x572F15BAu, 0x7D46C42Eu,
    0x10201CE0u, 0x7D65642Eu, 0x7C8B842Eu, 0x7CAB7C2Eu, 0x114A582Au, 0x13E1402Au, 0x7CC7642Eu, 0x10442CE0u,
    0x7D29542Eu, 0x13A1502Au, 0x7CE7442Eu, 0x1361302Au, 0x7D86542Eu, 0x7DA5442Eu, 0x13C2482Au, 0x1335FCA0u,
    0x118C682Au, 0x1315F4A0u, 0x12FDDC20u, 0x1382602Au, 0x1342382Au, 0x13F5FCE0u, 0x13D5F4E0u, 0x12DCD420u,
    0x137DDCE0u, 0x135CD4E0u, 0xF33F4018u, 0xF3FF401Au, 0xF31F401Cu, 0xF3DF401Eu, 0xF2FE4018u, 0xF37E401Au,
    0xF2DE401Cu, 0xF35E401Eu, 0x3B9C0004u, 0x7F83E050u, 0x3BFF0040u, 0x3BDE0040u, 0x3B7B0002u, 0x3A730002u,
    0x3B5A0002u, 0x3A520002u, 0x4200FCE8u, 0x81010010u, 0x3AD60001u, 0x7F9C4214u, 0x81010014u, 0x7EB54214u,
    0x7E944214u, 0x81010018u, 0x7FFF4214u, 0x7FDE4214u, 0x81010008u, 0x7C164000u, 0x4180FC98u, 0xE3E10118u,
    0xCBE10110u, 0xE3C10108u, 0xCBC10100u, 0xE3A100F8u, 0xCBA100F0u, 0xE38100E8u, 0xCB8100E0u, 0xE36100D8u,
    0xCB6100D0u, 0xE34100C8u, 0xCB4100C0u, 0xE32100B8u, 0xCB2100B0u, 0xE30100A8u, 0xCB0100A0u, 0xE2E10098u,
    0xCAE10090u, 0xE2C10088u, 0xCAC10080u, 0xE2A10078u, 0xCAA10070u, 0xB9E1002Cu, 0x38210120u, 0x4E800020u,
};

typedef struct { const u32 *w; u32 n, head, check, offY, offUV, offD, yTab, reloc; } CriYuvLayout;
static const CriYuvLayout s_criYuv[2] = {
    { s_g8sYuv, 322, 0x12C, 0x48C, 0x14, 0x18, 0x1C, 0x101C, 0 },
    { s_criYuv2, 312, 0x110, 0x470, 0x10, 0x14, 0x18, 0x1000, (1u << 25) | (1u << 26) | (1u << 27) | (1u << 29) },
};

int cx_jit_criyuv_match(const u8 *code, u32 layout)
{
    const CriYuvLayout *L = &s_criYuv[layout];
    u32 k;
    for (k = 0; k < L->n; k++)
    {
        u32 m = k < 32 && (L->reloc >> k) & 1 ? 0xFFFF0000u : 0xFFFFFFFFu;
        if ((cx_load_be32(code + 4 * k) ^ L->w[k]) & m) return 0;
    }
    return 1;
}

const u32 *cx_jit_loop_g8syuv_words(u32 *count)
{
    *count = (u32)(sizeof(s_g8sYuv) / sizeof(s_g8sYuv[0]));
    return s_g8sYuv;
}

const u32 *cx_jit_loop_criyuv_words(u32 layout, u32 *count, u32 *head)
{
    if (layout >= sizeof(s_criYuv) / sizeof(s_criYuv[0])) return NULL;
    *count = s_criYuv[layout].n;
    *head = s_criYuv[layout].head;
    return s_criYuv[layout].w;
}

static CX_INLINE u8 g8s_q(float f)
{
    if (!(f > 0.0f)) return 0;
    if (f >= 255.0f) return 255;
    return (u8)(int)f;
}

int cx_jit_hle_loop_g8syuv(CxJit *j, u32 pc, u32 index)
{
    enum { CHUNK = 32 };
    const CriYuvLayout *L = NULL;
    u32 TAB, HEAD, CHECK;
    static CX_ALIGN(16) float s_buf[CHUNK * 64];
    static float s_t[5][256];
    CxGekko *c = &j->sys->cpu;
    u8 *ram = j->sys->bus.ram;
    u32 sp = c->gpr[1], ystr, uvs, i, k, x, m, q, row, rows, cols, yAdv, uvAdv, dAdv, done;
    u32 y0, u0, v0, d0;
    float a;
    j->curIndex = index;
    for (k = 0; k < sizeof(s_criYuv) / sizeof(s_criYuv[0]) && !L; k++)
        if (pc - s_criYuv[k].head - 0x80000000u <= (u32)CX_RAM_SIZE - 4 * s_criYuv[k].n &&
            cx_jit_criyuv_match(ram + (pc - s_criYuv[k].head - 0x80000000u), k))
            L = &s_criYuv[k];
    TAB = c->gpr[9];
    if (!L || !(c->msr & CX_MSR_FP) || (c->spr[CX_SPR_HID2] & 0xA0000000u) != 0xA0000000u || c->spr[CX_SPR_GQR0 + 4] != 0x00040004u ||
        !loop_range(j, sp, 0x20, 0) || !loop_range(j, TAB, 0x1000, 0) || !loop_range(j, TAB + L->yTab, 0x400, 0))
    {
        j->stats.nativeLoopRefused++;
        return 0;
    }
    HEAD = L->head;
    CHECK = L->check;
    rows = cx_load_be32(ram + (sp + 8 - 0x80000000u));
    cols = cx_load_be32(ram + (sp + 12 - 0x80000000u));
    yAdv = cx_load_be32(ram + (sp + L->offY - 0x80000000u));
    uvAdv = cx_load_be32(ram + (sp + L->offUV - 0x80000000u));
    dAdv = cx_load_be32(ram + (sp + L->offD - 0x80000000u));
    row = c->gpr[22];
    ystr = c->gpr[4];
    uvs = c->gpr[0];
    y0 = c->gpr[28];
    u0 = c->gpr[21];
    v0 = c->gpr[20];
    d0 = c->gpr[31];
    if (c->gpr[11] != TAB + L->yTab || c->gpr[7] != TAB + 0x800 || c->gpr[6] != TAB + 0x400 || c->gpr[5] != TAB + 0xC00 ||
        c->gpr[3] != 2 * ystr ||
        c->gpr[30] != d0 + 0x20 || (s32)row < 0 || (s32)row >= (s32)rows || (s32)cols <= 0 || cols > 0x4000 || rows > 0x4000 ||
        ystr > 0x10000 || uvs > 0x10000 || yAdv > 0x40000 || uvAdv > 0x40000 || dAdv > 0x100000 || (d0 & 31))
    {
        j->stats.nativeLoopRefused++;
        return 0;
    }
    {
        const u8 *tb = ram + (TAB - 0x80000000u);
        for (k = 0; k < 256; k++)
        {
            s_t[0][k] = g4q_lf(tb + L->yTab + 4 * k);
            s_t[1][k] = g4q_lf(tb + 4 * k);
            s_t[2][k] = g4q_lf(tb + 0x400 + 4 * k);
            s_t[3][k] = g4q_lf(tb + 0xC00 + 4 * k);
            s_t[4][k] = g4q_lf(tb + 0x800 + 4 * k);
        }
    }
    a = (float)*(const double *)&c->ps0[21];
    for (done = 0; row + done < rows;)
    {
        const u8 *yrow, *urow, *vrow;
        u8 *orow;
        if (!loop_range(j, y0, 3 * ystr + 4 * cols, 0) || !loop_range(j, u0, uvs + 2 * cols, 0) || !loop_range(j, v0, uvs + 2 * cols, 0) ||
            !loop_range(j, d0, 64 * cols, 1))
            break;
        yrow = ram + (y0 - 0x80000000u);
        urow = ram + (u0 - 0x80000000u);
        vrow = ram + (v0 - 0x80000000u);
        orow = ram + (d0 - 0x80000000u);
        for (i = 0; i < cols;)
        {
            u32 n = cols - i < CHUNK ? cols - i : CHUNK;
            for (m = 0; m < n; m++)
            {
                float *o = s_buf + 64 * m;
                for (k = 0; k < 4; k++)
                {
                    u32 yw = cx_load_be32(yrow + k * ystr + 4 * (i + m));
                    const u8 *ub = urow + (k >> 1) * uvs + 2 * (i + m), *vb = vrow + (k >> 1) * uvs + 2 * (i + m);
                    for (x = 0; x < 4; x++)
                    {
                        u32 u = ub[x >> 1], v = vb[x >> 1];
                        float y = s_t[0][(yw >> (24 - 8 * x)) & 0xFF];
                        float g = s_t[2][v] + s_t[3][u];
                        o[8 * k + 2 * x] = a;
                        o[8 * k + 2 * x + 1] = y + s_t[1][v];
                        o[32 + 8 * k + 2 * x] = y + g;
                        o[32 + 8 * k + 2 * x + 1] = y + s_t[4][u];
                    }
                }
            }
            {
                u8 *out = orow + 64 * i;
#if defined(_XBOX)
                for (q = 0; q < 64 * n; q += 16)
                {
                    __vector4 v0v = __vctuxs(__lvx(s_buf + q, 0), 0), v1 = __vctuxs(__lvx(s_buf + q + 4, 0), 0);
                    __vector4 v2 = __vctuxs(__lvx(s_buf + q + 8, 0), 0), v3 = __vctuxs(__lvx(s_buf + q + 12, 0), 0);
                    __stvx(__vpkuhus(__vpkuwus(v0v, v1), __vpkuwus(v2, v3)), out + q, 0);
                }
#else
                for (q = 0; q < 64 * n; q++) out[q] = g8s_q(s_buf[q]);
#endif
                cx_bus_mark(&j->sys->bus, (u32)(out - ram), 64 * n);
            }
            i += n;
        }
        y0 += 4 * cols + yAdv;
        u0 += uvAdv;
        v0 += uvAdv;
        d0 += 64 * cols + dAdv;
        done++;
        c->cycles += (done > 1 ? 3 : 0) + 17 + 199 * (u64)cols;
        if (c->cycles >= c->sched.next) break;
    }
    if (!done)
    {
        j->stats.nativeLoopRefused++;
        return 0;
    }
    c->gpr[22] = row + done;
    c->gpr[28] = y0;
    c->gpr[21] = u0;
    c->gpr[20] = v0;
    c->gpr[31] = d0;
    c->gpr[30] = d0 + 0x20;
    c->ctr = 0;
    c->pc = c->npc = pc - HEAD + CHECK;
    j->stats.nativeLoops++;
    j->stats.nativeLoopIters += (u64)done * cols;
    return 1;
}

static const u32 s_barnFind[36] = {
    0x9421FFE8u, 0x7C0802A6u, 0x93E10014u, 0x9001001Cu, 0x80033878u, 0x7C9F2378u, 0x38633878u, 0x9061000Cu,
    0x48000034u, 0x38630008u, 0x480C1215u, 0x7FE4FB78u, 0x38A0FFFFu, 0x480B5439u, 0x2C030000u, 0x40820010u,
    0x81210008u, 0x80690004u, 0x48000034u, 0x81210008u, 0x80090000u, 0x90010008u, 0x80610008u, 0x39200001u,
    0x8001000Cu, 0x7C030000u, 0x40820008u, 0x39200000u, 0x2C090000u, 0x4082FFB0u, 0x38600000u, 0x8001001Cu,
    0x7C0803A6u, 0x83E10014u, 0x38210018u, 0x4E800020u,
};
static const u32 s_barnGet[2] = { 0x80630000u, 0x4E800020u };
static const u32 s_barnCmp[12] = {
    0x9421FFF8u, 0x7C0802A6u, 0x9001000Cu, 0x2C05FFFFu, 0x4082000Cu, 0x48C69C89u, 0x48000008u, 0x48C6A01Du,
    0x8001000Cu, 0x7C0803A6u, 0x38210008u, 0x4E800020u,
};
static const u32 s_barnCase[37] = {
    0x4800000Cu, 0x38630001u, 0x38840001u, 0x88030000u, 0x89040000u, 0x7C070378u, 0x7C000774u, 0x2C000000u,
    0x4182003Cu, 0x3D208009u, 0x7C0A0378u, 0x39294519u, 0x7C0A48AEu, 0x700B0001u, 0x41820008u, 0x394A0020u,
    0x7D0B0774u, 0x7C0B48AEu, 0x70090001u, 0x41820008u, 0x396B0020u, 0x7C0A5800u, 0x4182FFACu, 0x3D208009u,
    0x54E3063Eu, 0x39294519u, 0x7C0348AEu, 0x700B0001u, 0x41820008u, 0x38630020u, 0x550B063Eu, 0x7C0B48AEu,
    0x70090001u, 0x41820008u, 0x396B0020u, 0x7C6B1850u, 0x4E800020u,
};
enum { BARN_GET = 0x7F3AB9A0, BARN_CMP = 0x7F39FBD0 };

static int s_barnOk;

const u32 *cx_jit_loop_barnfind_words(int which, u32 *count)
{
    static const u32 n[4] = { 36, 2, 12, 37 };
    *count = n[which & 3];
    if (!which) s_barnOk = 0;
    return which == 1 ? s_barnGet : which == 2 ? s_barnCmp : which == 3 ? s_barnCase : s_barnFind;
}

static int barn_code_is(CxJit *j, u32 ea, const u32 *w, u32 n)
{
    u32 k, phys;
    if (cx_gekko_translate(&j->sys->cpu, ea, 0, 0, &phys) || phys > (u32)CX_RAM_SIZE - 4 * n) return 0;
    for (k = 0; k < n; k++)
        if (cx_load_be32(j->sys->bus.ram + phys + 4 * k) != w[k]) return 0;
    return 1;
}

#if defined(_XBOX)
#define BARN_FETCH(p) __dcbt(0, (p))
#else
#define BARN_FETCH(p) ((void)(p))
#endif

int cx_jit_hle_loop_barnfind(CxJit *j, u32 pc, u32 index)
{
    enum { NAME = 64, WALKS = 8, STEPS = 1024, AHEAD = 6 };
    static u32 s_head[WALKS], s_walk[WALKS][STEPS][2];
    CxGekko *c = &j->sys->cpu;
    u8 *ram = j->sys->bus.ram;
    u8 low[NAME], cap[NAME];
    u8 *slot;
    const u8 *p, *wanted;
    u32 cur, head, node, next, n = 0, k, i, room, r10 = c->gpr[10];
    u64 cyc = c->cycles;
    u32 (*walk)[2];
    j->curIndex = index;
    (void)pc;
    slot = g4q_at(j, c->gpr[1] + 8, 4, 1);
    p = g4q_at(j, c->gpr[1] + 12, 4, 0);
    wanted = g4q_at(j, c->gpr[31], 1, 0);
    if (!s_barnOk)
        s_barnOk = barn_code_is(j, BARN_GET, s_barnGet, 2) && barn_code_is(j, BARN_CMP, s_barnCmp, 12) &&
                   barn_code_is(j, 0x8000986Cu, s_barnCase, 37);
    if (!slot || !p || !wanted || !s_barnOk)
    {
        j->stats.nativeLoopRefused++;
        return 0;
    }
    head = cx_load_be32(p);
    cur = cx_load_be32(slot);
    room = 0x1000 - (c->gpr[31] & 0xFFF);
    if (room > NAME) room = NAME;
    for (i = 0; i < room; i++)
    {
        u32 b = wanted[i], up = b - 'A' < 26u;
        if (b & 0x80) { i = room; break; }
        low[i] = (u8)(b + (up << 5));
        cap[i] = (u8)up;
        if (!b) break;
    }
    if (i >= room || !g4q_r32(j, cur, &node))
    {
        j->stats.nativeLoopRefused++;
        return 0;
    }
    k = (head >> 4) & (WALKS - 1);
    walk = s_walk[k];
    if (s_head[k] != head)
    {
        s_head[k] = head;
        memset(walk, 0, sizeof(s_walk[k]));
    }
    while (node != head && cyc < c->sched.next)
    {
        const u8 *np = g4q_at(j, node, 12, 0), *name;
        u32 ea, w = 0, last = r10;
        if (!np) break;
        next = cx_load_be32(np);
        ea = cx_load_be32(np + 8);
        if (next == head) break;
        name = g4q_at(j, ea, 1, 0);
        if (!name) break;
        if (n < STEPS - AHEAD)
        {
            BARN_FETCH(ram + walk[n + AHEAD][0]);
            BARN_FETCH(ram + walk[n + AHEAD][1]);
            if (walk[n][0] != (u32)(np - ram)) walk[n][0] = (u32)(np - ram);
            if (walk[n][1] != (u32)(name - ram)) walk[n][1] = (u32)(name - ram);
        }
        room = 0x1000 - (ea & 0xFFF);
        for (i = 0, k = 1; i < room; i++)
        {
            u32 b = name[i], up = b - 'A' < 26u;
            if (b & 0x80) break;
            k += 6;
            if (!b)
            {
                if (low[i]) w = k + 12 + cap[i];
                break;
            }
            k += 12 + up + cap[i];
            last = b + (up << 5);
            if (last != low[i])
            {
                w = k + 12 + up + cap[i];
                break;
            }
            k += 2;
        }
        if (!w) break;
        cyc += 30 + w;
        r10 = last;
        cur = node;
        node = next;
        n++;
    }
    if (n)
    {
        cx_store_be32(slot, cur);
        c->gpr[10] = r10;
        cx_bus_mark(&j->sys->bus, (u32)(slot - ram), 4);
        c->cycles = cyc;
        j->stats.nativeLoops++;
        j->stats.nativeLoopIters += n;
    }
    return 0;
}
