// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_jit_internal.h"

#include <stdlib.h>
#include <string.h>

#include "../common/cx_endian.h"
#include "../common/cx_log.h"
#include "../cpu/cx_fpu.h"
#include "../hw/cx_hw.h"
#if defined(_XBOX)
#include <ppcintrinsics.h>
#include <vectorintrinsics.h>
#else
#include <math.h>
#endif

u32 cx_jit_taz_sum(const u8 *ram, u32 ea, u32 n)
{
    u32 h = 2166136261u, k, high = 0;
    if (ea - 0x80000000u > (u32)CX_RAM_SIZE - 4 * n) return 0;
    for (k = 0; k < n; k++)
    {
        u32 w = cx_load_be32(ram + (ea - 0x80000000u) + 4 * k), op = w >> 26, d = (w >> 21) & 31, a = (w >> 16) & 31;
        if (op == 18 && (w & 1)) w &= 0xFC000003u;
        else if (op == 15 && a == 0 && (w & 0xFFFF) >= 0x8000 && (w & 0xFFFF) < 0x8180)
        {
            w &= 0xFFFF0000u;
            high |= 1u << d;
        }
        else if (op == 14 || (op >= 32 && op < 56))
        {
            u32 addr = a == 13 || (a && (high >> a & 1));
            if (addr) w &= 0xFFFF0000u;
            if (op == 14 || op == 32 || op == 34 || op == 40 || op == 42) high &= ~(1u << d);
        }
        h = (h ^ w) * 16777619u;
        h ^= h >> 13;
    }
    return h;
}

static CX_INLINE u32 code_at(const u8 *ram, u32 ea) { return ea - 0x80000000u <= (u32)CX_RAM_SIZE - 4 ? cx_load_be32(ram + (ea - 0x80000000u)) : 0; }
static CX_INLINE u32 call_target(const u8 *ram, u32 ea)
{
    u32 w = code_at(ram, ea);
    return (w >> 26) == 18 && (w & 1) ? ea + (u32)((s32)(w << 6) >> 6 & ~3) : 0;
}

struct TazCode
{
    u32 n, sum;
};
enum { TC_SKIN, TC_PLAIN8, TC_MOVED8, TC_PLAIN0, TC_SMALL, TC_DIRECT, TC_OUTLINE, TC_REM, TC_CLEAR, TC_DESC, TC_ARRAY, TC_BEGIN, TC_VCD, TC_XFCOUNT,
       TC_SCALB, TC_FLOOR, TC_RESTORE, TC_COUNT };
static const TazCode s_code[TC_COUNT] = {
    { 182, 0x13724BE3u },
    { 38, 0xD4E9C977u },
    { 47, 0x8BCE87E2u },
    { 36, 0x8CCC0A0Au },
    { 268, 0xFC1EC025u },
    { 693, 0xFA8B8236u },
    { 562, 0x6B1F8151u },
    { 547, 0x6998B135u },
    { 19, 0x231BF2ABu },
    { 216, 0x55DDD6C4u },
    { 35, 0xFDADECE0u },
    { 55, 0x41687405u },
    { 90, 0x8BDC1C7Au },
    { 86, 0x7E4390F9u },
    { 71, 0x22C08A6Fu },
    { 54, 0x28890E8Cu },
    { 21, 0x8F9EB66Bu },
};
static int code_is(const u8 *ram, u32 ea, int c) { return cx_jit_taz_sum(ram, ea, s_code[c].n) == s_code[c].sum; }

static CX_INLINE int in_ram(u32 a, u32 n) { return a - 0x80000000u <= (u32)CX_RAM_SIZE - n; }
static int no_code(CxJit *j, u32 a, u32 n)
{
    u32 k, e = (a - 0x80000000u + n - 1) >> 5;
    if (j->codeMap)
        for (k = (a - 0x80000000u) >> 5; k <= e; k++)
            if (j->codeMap[k]) return 0;
    return 1;
}
static CX_INLINE int apart(u32 a, u32 n, u32 b, u32 m) { return a + n <= b || b + m <= a; }

#if defined(_XBOX)
typedef __vector4 V;
#define V_LOAD(p) __vor(__lvlx((p), 0), __lvrx((p), 16))
static CX_INLINE void v_store(u8 *p, V v) { __stvlx(v, p, 0); __stvrx(v, p, 16); }
#define V_X(v) __vspltw((v), 0)
#define V_Y(v) __vspltw((v), 1)
#define V_Z(v) __vspltw((v), 2)
#define V_W(v) __vspltw((v), 3)
#define V_ADD(a, b) __vaddfp((a), (b))
#define V_MUL(a, b) __vmulfp((a), (b))
#define V_MADD(a, c, b) __vmaddfp((a), (c), (b))
#define V_ZW(v) __vsldoi((v), (v), 8)
static CX_INLINE V v_keepw(V v, V old, V mask) { return __vsel(v, old, mask); }
static CX_INLINE V v_bits(const u32 *p) { return __lvx(p, 0); }
static CX_INLINE V v_splat(const u32 *p) { return __vspltw(__lvlx(p, 0), 0); }
static CX_INLINE void v_put1(u32 *p, V v) { __stvewx(v, p, 0); }
static CX_INLINE void v_columns(V r0, V r1, V r2, V r3, V *c)
{
    V a = __vmrghw(r0, r2), b = __vmrghw(r1, r3), d = __vmrglw(r0, r2), e = __vmrglw(r1, r3);
    c[0] = __vmrghw(a, b), c[1] = __vmrglw(a, b), c[2] = __vmrghw(d, e), c[3] = __vmrglw(d, e);
}
static CX_INLINE void copy16(u8 *d, const u8 *s) { v_store(d, V_LOAD(s)); }
#else
struct V { float v[4]; };
static float bits_f(u32 u) { float f; memcpy(&f, &u, 4); return f; }
static u32 f_bits(float f) { u32 u; memcpy(&u, &f, 4); return u; }
static V V_LOAD(const u8 *p) { V r; int i; for (i = 0; i < 4; i++) r.v[i] = bits_f(cx_load_be32(p + 4 * i)); return r; }
static void v_store(u8 *p, V v) { int i; for (i = 0; i < 4; i++) cx_store_be32(p + 4 * i, f_bits(v.v[i])); }
static V v_all(float f) { V r; int i; for (i = 0; i < 4; i++) r.v[i] = f; return r; }
#define V_X(a) v_all((a).v[0])
#define V_Y(a) v_all((a).v[1])
#define V_Z(a) v_all((a).v[2])
#define V_W(a) v_all((a).v[3])
static V V_ADD(V a, V b) { int i; for (i = 0; i < 4; i++) a.v[i] = a.v[i] + b.v[i]; return a; }
static float a_nan(float f) { return f != f ? bits_f(0x7FC00000u) : f; }
static V V_MUL(V a, V b) { int i; for (i = 0; i < 4; i++) a.v[i] = a_nan(a.v[i] * b.v[i]); return a; }
static V V_MADD(V a, V c, V b) { int i; for (i = 0; i < 4; i++) a.v[i] = fmaf(a.v[i], c.v[i], b.v[i]); return a; }
static V V_ZW(V a) { V r; r.v[0] = a.v[2], r.v[1] = a.v[3], r.v[2] = a.v[0], r.v[3] = a.v[1]; return r; }
static V v_keepw(V v, V old, V) { v.v[3] = old.v[3]; return v; }
static V v_bits(const u32 *p) { V r; int i; for (i = 0; i < 4; i++) r.v[i] = bits_f(p[i]); return r; }
static V v_splat(const u32 *p) { return v_all(bits_f(*p)); }
static void v_put1(u32 *p, V v) { *p = f_bits(v.v[0]); }
static void v_columns(V r0, V r1, V r2, V r3, V *c)
{
    int i;
    for (i = 0; i < 4; i++) c[i].v[0] = r0.v[i], c[i].v[1] = r1.v[i], c[i].v[2] = r2.v[i], c[i].v[3] = r3.v[i];
}
static void copy16(u8 *d, const u8 *s) { u8 t[16]; memcpy(t, s, 16); memcpy(d, t, 16); }
#endif

static s32 s_est[128];
static u8 s_third[256];
static CX_ALIGN(16) u32 s_row3[4] = { 0, 0, 0, 0x3F800000u };
static CX_ALIGN(16) u32 s_maskW[4] = { 0, 0, 0, 0xFFFFFFFFu };

static CX_INLINE u32 rsqrt_bits(u32 b)
{
    s32 e = (s32)(b >> 23) + 896;
    u32 i = ((u32)(e & 1) << 15) | ((b & 0x7FFFFFu) >> 8);
    u32 frac = (u32)(s_est[2 * (i >> 11)] + s_est[2 * (i >> 11) + 1] * (s32)(i & 2047));
    u32 r = ((u32)(((0x3FF * 2 - (e - 0x3FE)) >> 1) - 896) << 23) + (frac >> 3);
    u32 low = frac & 7;
    return r + (low > 4 || (low == 4 && (r & 1)));
}

static int taz_skin(CxJit *j, u32 index)
{
    enum { CHUNK = 32, BONES = 16 };
    CxGekko *c = &j->sys->cpu;
    u8 *ram = j->sys->bus.ram;
    const u32 r1 = c->gpr[1], r3 = c->gpr[3], r4 = c->gpr[4], r27 = c->gpr[27], r28 = c->gpr[28], r29 = c->gpr[29], st = c->gpr[30];
    const int normals = !(c->cr & 2);
    static CX_ALIGN(16) V col[BONES][4];
    static CX_ALIGN(16) V nrm[CHUNK], old[CHUNK];
    static CX_ALIGN(16) u32 len[CHUNK], est[CHUNK];
    static int ready;
    u32 count, n, mats, done, have = 0, k;
    u8 *v, *o;
    V wn, one, mask;
    j->curIndex = index;
    if (!ready)
    {
        cx_fpu_est_tables(s_est);
        for (k = 0; k < 256; k++) s_third[k] = (u8)(k / 3);
        ready = 1;
    }
    if (!(c->msr & CX_MSR_FP) || c->spr[CX_SPR_GQR0] != 0 || (c->spr[CX_SPR_HID2] & 0xA0000000u) != 0xA0000000u || (c->fpscr & 3) || (r3 & 3) ||
        (r29 & 3) || c->gpr[5] != 0xAAAAAAABu || c->gpr[6] != r3 + 0x1C || r4 != r28 + 8 || c->gpr[20] != r1 + 8 || c->gpr[21] != r1 + 0xC ||
        c->gpr[22] != r1 + 0x10 || c->gpr[12] != r1 + 0x14 || c->gpr[25] != r1 + 0x18 || c->gpr[31] != r1 + 0x1C || st != (normals ? 24u : 12u) ||
        !in_ram(r28, 0x20) || !in_ram(r1, 0x40))
        goto refuse;
    count = cx_load_be16(ram + (r28 - 0x80000000u) + 2);
    if ((s32)r27 < 0 || r27 + 1 >= count) return 0;
    n = count - 1 - r27;
    k = cx_load_be32(ram + (r1 - 0x80000000u) + 0x30);
    if (!in_ram(k, 0x164)) goto refuse;
    mats = cx_load_be32(ram + (k - 0x80000000u) + 0x160);
    if (!in_ram(mats, 256 * 0x30) || !in_ram(r3, 0x34 * n + 16) || !in_ram(r29, st * n + 16) || !no_code(j, r3, 0x34 * n) ||
        !no_code(j, r29, st * n + 4) || !apart(r3, 0x34 * n, r29, st * n + 4) || !apart(r3, 0x34 * n, mats, 256 * 0x30) ||
        !apart(r29, st * n + 4, mats, 256 * 0x30) || !apart(r3, 0x34 * n, r28, 0x20) || !apart(r29, st * n + 4, r28, 0x20) ||
        !apart(r3, 0x34 * n, r1, 0x40) || !apart(r29, st * n + 4, r1, 0x40))
        goto refuse;
    v = ram + (r3 - 0x80000000u), o = ram + (r29 - 0x80000000u);
    {
        CX_ALIGN(16) u32 w[4];
        float f = (float)*(const double *)&c->ps0[31];
        memcpy(&w[0], &f, 4);
        w[1] = w[2] = w[3] = w[0];
        wn = v_bits(w);
        mask = v_bits(s_maskW);
        one = V_W(v_bits(s_row3));
    }
    for (done = 0; done < n;)
    {
        u32 m = n - done < CHUNK ? n - done : CHUNK, i;
        for (i = 0; i < m; i++, v += 0x34, o += st)
        {
            u32 b = cx_load_be32(v + 0x18), q;
            u32 bone[3];
            V p, w, r, s, wq;
            bone[0] = s_third[b >> 24], bone[1] = s_third[(b >> 16) & 255], bone[2] = s_third[(b >> 8) & 255];
            for (q = 0; q < 3; q++)
                if (bone[q] >= BONES) break;
                else if (!(have >> bone[q] & 1))
                {
                    const u8 *mp = ram + (mats - 0x80000000u) + 0x30 * ram[(r4 - 0x80000000u) + bone[q]];
                    v_columns(V_LOAD(mp), V_LOAD(mp + 16), V_LOAD(mp + 32), v_bits(s_row3), col[bone[q]]);
                    have |= 1u << bone[q];
                }
            if (q < 3) break;
            p = V_LOAD(v);
            w = V_LOAD(v + 0xC);
            wq = V_X(w);
            {
                const V *m0 = col[bone[0]], *m1 = col[bone[1]], *m2 = col[bone[2]];
                V x = V_X(p), y = V_Y(p), z = V_Z(p), w1 = V_Y(w), w2 = V_Z(w);
                V a0 = V_MUL(m0[0], x), a1 = V_MUL(m1[0], x), a2 = V_MUL(m2[0], x);
                V b0 = V_MUL(m0[1], y), b1 = V_MUL(m1[1], y), b2 = V_MUL(m2[1], y);
                a0 = V_MADD(m0[2], z, a0), a1 = V_MADD(m1[2], z, a1), a2 = V_MADD(m2[2], z, a2);
                b0 = V_MADD(m0[3], one, b0), b1 = V_MADD(m1[3], one, b1), b2 = V_MADD(m2[3], one, b2);
                a0 = V_ADD(a0, b0), a1 = V_ADD(a1, b1), a2 = V_ADD(a2, b2);
                s = V_MUL(a0, wq);
                s = V_MADD(a1, w1, s);
                s = V_MADD(a2, w2, s);
                copy16(o, v);
                if (normals)
                {
                    r = V_LOAD(v + 0x1C);
                    old[i] = r;
                    copy16(o + 12, v + 0x1C);
                    x = V_X(r), y = V_Y(r), z = V_Z(r);
                    a0 = V_MUL(m0[0], x), a1 = V_MUL(m1[0], x), a2 = V_MUL(m2[0], x);
                    b0 = V_MUL(m0[1], y), b1 = V_MUL(m1[1], y), b2 = V_MUL(m2[1], y);
                    a0 = V_MADD(m0[2], z, a0), a1 = V_MADD(m1[2], z, a1), a2 = V_MADD(m2[2], z, a2);
                    b0 = V_MADD(m0[3], wn, b0), b1 = V_MADD(m1[3], wn, b1), b2 = V_MADD(m2[3], wn, b2);
                    a0 = V_ADD(a0, b0), a1 = V_ADD(a1, b1), a2 = V_ADD(a2, b2);
                    r = V_MUL(a0, wq);
                    r = V_MADD(a1, w1, r);
                    r = V_MADD(a2, w2, r);
                    nrm[i] = r;
                    x = V_ZW(r);
                    x = V_MADD(x, x, V_MUL(r, r));
                    v_put1(&len[i], V_ADD(V_X(x), V_Y(x)));
                }
            }
            v_store(v, v_keepw(s, p, mask));
            cx_store_be32(v + 0x18, (b & 0x00FFFF00u) | (c->gpr[16] << 24) | (b >> 24));
        }
        if (normals)
        {
            u8 *d = v - 0x34 * i + 0x1C;
            u32 q;
            for (q = 0; q < i; q++)
            {
                u32 b = len[q];
                if (b - 0x00800000u < 0x7F000000u) est[q] = rsqrt_bits(b);
                else
                {
                    float f;
                    memcpy(&f, &b, 4);
                    f = (float)cx_approx_rsqrt(f);
                    memcpy(&est[q], &f, 4);
                }
            }
            for (q = 0; q < i; q++, d += 0x34) v_store(d, v_keepw(V_MUL(nrm[q], v_splat(&est[q])), old[q], mask));
        }
        done += i;
        if (i < m) break;
    }
    c->gpr[3] = r3 + 0x34 * done;
    c->gpr[6] = r3 + 0x1C + 0x34 * done;
    c->gpr[29] = r29 + st * done;
    c->gpr[27] = r27 + done;
    c->cycles += (normals ? 182 : 102) * (u64)done;
    cx_bus_mark(&j->sys->bus, r3 - 0x80000000u, 0x34 * n);
    cx_bus_mark(&j->sys->bus, r29 - 0x80000000u, st * n);
    j->stats.nativeLoops++;
    j->stats.nativeLoopIters += done;
    return 0;
refuse:
    j->stats.nativeLoopRefused++;
    return 0;
}

u32 g_cxTazCheck;
static void check_note(const char *what, u32 calls, u32 bad, u32 at, u32 got, u32 want)
{
    if (bad) CX_WARN("[hle] Taz %s: call %u differs from the guest's at %08X: %08X for %08X", what, calls, at, got, want);
    else if (calls == g_cxTazCheck) CX_INFO("[hle] Taz %s: %u calls checked against the interpreter, no other difference", what, calls);
}

int cx_jit_hle_taz_skin(CxJit *j, u32 pc, u32 index)
{
    static u32 calls;
    enum { MOST = 0x34 * 400 };
    static u8 before[2][MOST], mine[2][MOST];
    CxGekko *c = &j->sys->cpu;
    u8 *ram = j->sys->bus.ram;
    CxGekko *was;
    u32 a[2], n[2], done, k, at = 0, got = 0;
    if (calls >= g_cxTazCheck) return taz_skin(j, index);
    n[0] = n[1] = 0;
    a[0] = c->gpr[3], a[1] = c->gpr[29];
    if (in_ram(c->gpr[28], 4))
    {
        n[0] = 0x34 * cx_load_be16(ram + (c->gpr[28] - 0x80000000u) + 2);
        n[1] = c->gpr[30] * (n[0] / 0x34) + 4;
    }
    if (!n[0] || n[0] > MOST || n[1] > MOST || !in_ram(a[0], MOST) || !in_ram(a[1], MOST)) return taz_skin(j, index);
    was = (CxGekko *)malloc(sizeof(CxGekko));
    if (!was) return taz_skin(j, index);
    memcpy(was, c, sizeof(*c));
    for (k = 0; k < 2; k++) memcpy(before[k], ram + (a[k] - 0x80000000u), n[k]);
    taz_skin(j, index);
    done = c->gpr[27];
    for (k = 0; k < 2; k++)
    {
        memcpy(mine[k], ram + (a[k] - 0x80000000u), n[k]);
        memcpy(ram + (a[k] - 0x80000000u), before[k], n[k]);
    }
    memcpy(c, was, sizeof(*c));
    free(was);
    c->pc = c->npc = pc;
    for (k = 0; k < 200000 && !(c->pc == pc && c->gpr[27] == done); k++) cx_gekko_step(c);
    calls++;
    n[0] = c->gpr[3] - a[0], n[1] = c->gpr[29] - a[1];
    for (k = 0; k < n[0] && !at; k += 4)
        if (memcmp(mine[0] + k, ram + (a[0] - 0x80000000u) + k, 4)) at = a[0] + k, got = cx_load_be32(mine[0] + k);
    for (k = 0; k < n[1] && !at; k += 4)
        if (memcmp(mine[1] + k, ram + (a[1] - 0x80000000u) + k, 4)) at = a[1] + k, got = cx_load_be32(mine[1] + k);
    check_note("skinning", calls, at != 0, at, got, at ? cx_load_be32(ram + (at - 0x80000000u)) : 0);
    return 0;
}

int cx_jit_hle_taz_restore(CxJit *j, u32 pc, u32 index)
{
    CxGekko *c = &j->sys->cpu;
    u8 *ram = j->sys->bus.ram, *v;
    const u8 *o;
    const u32 r3 = c->gpr[3], r27 = c->gpr[27], r28 = c->gpr[28], r29 = c->gpr[29], st = c->gpr[9];
    const int normals = !(c->cr & 2);
    u32 count, n, k, m;
    (void)pc;
    j->curIndex = index;
    if (!in_ram(r28, 4)) return 0;
    count = cx_load_be16(ram + (r28 - 0x80000000u) + 2);
    if ((s32)r27 < 0 || r27 + 1 >= count) return 0;
    n = count - 1 - r27;
    if (!(c->msr & CX_MSR_FP) || st != (normals ? 24u : 12u) || (r3 & 3) || (r29 & 3) || !in_ram(r3, 0x34 * n) || !in_ram(r29, st * n) ||
        !no_code(j, r3, 0x34 * n) || !apart(r3, 0x34 * n, r29, st * n) || !apart(r3, 0x34 * n, r28, 4))
    {
        j->stats.nativeLoopRefused++;
        return 0;
    }
    v = ram + (r3 - 0x80000000u), o = ram + (r29 - 0x80000000u);
    for (k = 0; k < n; k++, v += 0x34, o += st)
    {
        for (m = 0; m < 3; m++) *(u32 *)(v + 4 * m) = *(const u32 *)(o + 4 * m);
        if (normals)
            for (m = 0; m < 3; m++) *(u32 *)(v + 0x1C + 4 * m) = *(const u32 *)(o + 12 + 4 * m);
        v[0x18] = v[0x1B];
    }
    c->gpr[3] = r3 + 0x34 * n;
    c->gpr[29] = r29 + st * n;
    c->gpr[27] = r27 + n;
    c->cycles += (normals ? 21 : 15) * (u64)n;
    cx_bus_mark(&j->sys->bus, r3 - 0x80000000u, 0x34 * n);
    j->stats.nativeLoops++;
    j->stats.nativeLoopIters += n;
    return 0;
}

static CX_INLINE u32 vertex_size(int kind, int twice) { return (kind == TC_PLAIN0 ? 36u : 37u) + (twice ? 4 : 0); }
static CX_INLINE u32 vertex_cycles(int kind, int twice) { return (kind == TC_PLAIN8 ? 30u : kind == TC_MOVED8 ? 39u : 28u) + (twice ? 8 : 0); }
static void put_vertices(u8 *d, const u8 *v, u32 n, int kind, int twice, const u8 *scale)
{
    u32 size = vertex_size(kind, twice);
    if (kind == TC_PLAIN0)
        for (; n; n--, v += 0x24, d += size)
        {
            copy16(d, v);
            copy16(d + 12, v + 12);
            copy16(d + 28, twice ? v + 0x18 : v + 0x1C);
        }
    else if (kind == TC_PLAIN8)
        for (; n; n--, v += 0x34, d += size)
        {
            d[0] = v[0x18];
            copy16(d + 1, v);
            copy16(d + 13, v + 0x1C);
            copy16(d + 29, twice ? v + 0x28 : v + 0x2C);
        }
    else
    {
        V s = V_LOAD(scale);
        for (; n; n--, v += 0x34, d += size)
        {
            V nr = V_LOAD(v + 0x1C);
            d[0] = v[0x18];
            v_store(d + 1, V_MADD(nr, s, V_LOAD(v)));
            v_store(d + 13, nr);
            copy16(d + 29, twice ? v + 0x28 : v + 0x2C);
        }
    }
}

static void check_vertices(const u8 *d, const u8 *v, u32 n, int kind, int twice, const u8 *scale)
{
    static u32 calls[TC_COUNT];
    u32 i, k, stride = kind == TC_PLAIN0 ? 0x24 : 0x34, bad = 0;
    if (calls[kind] >= g_cxTazCheck) return;
    calls[kind]++;
    for (i = 0; i < n && !bad; i++, v += stride, d += vertex_size(kind, twice))
    {
        u8 want[48], *w = want;
        if (kind != TC_PLAIN0) *w++ = v[0x18];
        memcpy(w, v, 12);
        if (kind == TC_MOVED8)
            for (k = 0; k < 3; k++)
            {
                float f[3], r;
                u32 b[3], q;
                b[0] = cx_load_be32(v + 0x1C + 4 * k), b[1] = cx_load_be32(scale + 4 * k), b[2] = cx_load_be32(v + 4 * k);
                for (q = 0; q < 3; q++) memcpy(&f[q], &b[q], 4);
                r = (float)cx_fma(f[0], f[1], f[2]);
                memcpy(&q, &r, 4);
                cx_store_be32(w + 4 * k, q);
            }
        w += 12;
        memcpy(w, v + (kind == TC_PLAIN0 ? 0xC : 0x1C), 16), w += 16;
        if (twice) memcpy(w, v + (kind == TC_PLAIN0 ? 0x18 : 0x28), 4), w += 4;
        memcpy(w, v + (kind == TC_PLAIN0 ? 0x1C : 0x2C), 8);
        if (memcmp(want, d, vertex_size(kind, twice))) bad = 1;
    }
    check_note(kind == TC_PLAIN0 ? "vertices" : kind == TC_PLAIN8 ? "vertices with an index" : "vertices moved", calls[kind], bad, i, 0, 0);
}

static CX_INLINE u32 pipe_room(CxJit *j)
{
    u32 used = j->gatherLen + j->sys->gpu.gatherCount + 32;
    return used < j->gatherLimit ? j->gatherLimit - used : 0;
}

static int vertex_loop(CxJit *j, u32 index, int kind)
{
    CxGekko *c = &j->sys->cpu;
    u8 *ram = j->sys->bus.ram;
    const u32 r7 = c->gpr[7], r30 = c->gpr[30], r31 = c->gpr[31], stride = kind == TC_PLAIN0 ? 0x24 : 0x34;
    const int twice = !(c->cr & 2);
    u32 n = pipe_room(j) / vertex_size(kind, twice);
    j->curIndex = index;
    if (r7 < 2 || (s32)r7 < 0 || !n) return 0;
    if (n > r7 - 1) n = r7 - 1;
    if (c->gpr[8] != 0xCC010000u || !(c->msr & CX_MSR_FP) || !in_ram(r30, n * stride + 16) || (r30 & 3) || (c->fpscr & 3) ||
        (kind == TC_MOVED8 && (!in_ram(r31, 16) || (r31 & 3))))
    {
        j->stats.nativeLoopRefused++;
        return 0;
    }
    {
        const u8 *scale = kind == TC_MOVED8 ? ram + (r31 - 0x80000000u) : NULL;
        put_vertices(j->gatherPtr + j->gatherLen, ram + (r30 - 0x80000000u), n, kind, twice, scale);
        if (g_cxTazCheck) check_vertices(j->gatherPtr + j->gatherLen, ram + (r30 - 0x80000000u), n, kind, twice, scale);
    }
    j->gatherLen += n * vertex_size(kind, twice);
    c->gpr[7] = r7 - n;
    c->gpr[30] = r30 + n * stride;
    c->cycles += (u64)n * vertex_cycles(kind, twice);
    j->stats.nativeLoops++;
    j->stats.nativeLoopIters += n;
    return 0;
}
int cx_jit_hle_taz_plain8(CxJit *j, u32 pc, u32 index) { (void)pc; return vertex_loop(j, index, TC_PLAIN8); }
int cx_jit_hle_taz_moved8(CxJit *j, u32 pc, u32 index) { (void)pc; return vertex_loop(j, index, TC_MOVED8); }
int cx_jit_hle_taz_plain0(CxJit *j, u32 pc, u32 index) { (void)pc; return vertex_loop(j, index, TC_PLAIN0); }

struct TazGx
{
    u32 pointer;
    u32 twoColours;
    u8 size[2][2][2];
};
static TazGx s_gx;

static u32 load_offset(u32 w) { return (u32)(s32)(s16)w; }

static int find_gx(CxJit *j, u32 clear, u32 desc, u32 array, u32 begin, u32 twoWord)
{
    const u8 *ram = j->sys->bus.ram;
    u32 r13 = j->sys->cpu.gpr[13], vcd, k, f, t, x;
    static const u32 want[3] = { 0x00040102u, 0x00080102u, 0x000C0102u };
    if (!code_is(ram, clear, TC_CLEAR) || !code_is(ram, desc, TC_DESC) || (array && !code_is(ram, array, TC_ARRAY)) || !code_is(ram, begin, TC_BEGIN))
        return 0;
    vcd = call_target(ram, begin + 4 * 30);
    if (!vcd || !code_is(ram, vcd, TC_VCD) || !code_is(ram, call_target(ram, vcd + 4 * 17), TC_XFCOUNT)) return 0;
    for (k = 0; k < 3; k++)
    {
        static const u8 at[3] = { 25, 59, 23 };
        u32 a = r13 + load_offset(code_at(ram, vcd + 4 * at[k]));
        if (!in_ram(a, 4) || cx_load_be32(ram + (a - 0x80000000u)) != want[k]) return 0;
    }
    s_gx.pointer = r13 + load_offset(code_at(ram, clear));
    s_gx.twoColours = r13 + load_offset(twoWord);
    if (!in_ram(s_gx.pointer, 4) || !in_ram(s_gx.twoColours, 4)) return 0;
    for (f = 0; f < 2; f++)
        for (t = 0; t < 2; t++)
            for (x = 0; x < 2; x++) s_gx.size[f][t][x] = (u8)(f + (x ? 2 * (4 + t) : 12 + 12 + 4 * (1 + t) + 8));
    return 1;
}

static CX_INLINE void put32(u8 *d, u32 v) { cx_store_be32(d, v); }
static CX_INLINE void put16(u8 *d, u32 v) { cx_store_be16(d, (u16)v); }

static u8 *put_begin(u8 *d, u8 *gx, int fmt8, int two, u32 type, u32 prim, u32 count)
{
    u32 lo = (type << 9) | (type << 11) | (type << 13) | (two ? type << 15 : 0) | (fmt8 ? (type == 1 ? 1 : 2) : 0);
    cx_store_be32(gx + 0x14, lo);
    cx_store_be32(gx + 0x18, type);
    gx[0x41C] = 1;
    gx[0x41D] = 0;
    cx_store_be32(gx + 0x418, type);
    cx_store_be32(gx + 0x4F4, 0);
    cx_store_be16(gx + 2, 1);
    if (cx_load_be16(gx + 4)) cx_store_be16(gx + 6, s_gx.size[fmt8][two][type == 3]);
    d[0] = 0x08, d[1] = 0x50;
    put32(d + 2, lo);
    d[6] = 0x08, d[7] = 0x60;
    put32(d + 8, type);
    d[12] = 0x10;
    put32(d + 13, 0x1008);
    put32(d + 17, (two ? 2 : 1) | 4 | 16);
    d[21] = (u8)(prim | (two ? 1 : 0));
    put16(d + 22, count);
    return d + 24;
}

static CX_INLINE u8 *draw_state(CxJit *j)
{
    u8 *ram = j->sys->bus.ram;
    u32 p = cx_load_be32(ram + (s_gx.pointer - 0x80000000u));
    if (!in_ram(p, 0x4F8) || (p & 3) || (cx_load_be32(ram + (p - 0x80000000u) + 0x4F4) & ~9u)) return NULL;
    return ram + (p - 0x80000000u);
}

enum { SU_MOST = 20, SU_BYTES = 10 * SU_MOST };
struct TazSu
{
    u32 n, cycles;
    u8 map[SU_MOST], coord[SU_MOST];
};
static int su_plan(const u8 *gx, TazSu *u)
{
    const u32 manual = cx_load_be32(gx + 0x4DC), mode = cx_load_be32(gx + 0x204), used = cx_load_be32(gx + 0x4E0), iref = cx_load_be32(gx + 0x120);
    const u32 ni = (mode >> 16) & 7, nt = ((mode >> 10) & 15) + 1;
    static const u8 cost[4] = { 10, 11, 7, 10 };
    u32 i, cyc;
    u->n = 0;
    if (manual == 0xFF) return u->cycles = 14, 1;
    if (ni > 4) return 0;
    cyc = 1 + 14 + 2 * (ni + 1) + 3 + 2 * (nt + 1) + 5;
    for (i = 0; i < ni; i++)
    {
        u32 map = (iref >> (6 * i)) & 7, coord = (iref >> (6 * i + 3)) & 7;
        cyc += cost[i] + 6 + 1;
        if (manual >> coord & 1) continue;
        cyc += 3 + 51;
        u->map[u->n] = (u8)map, u->coord[u->n++] = (u8)coord;
    }
    for (i = 0; i < nt; i++)
    {
        u32 map = cx_load_be32(gx + 0x49C + 4 * i) & ~0x100u, coord = (cx_load_be32(gx + 0x100 + 4 * (i >> 1)) >> (i & 1 ? 15 : 3)) & 7;
        cyc += 9 + (i & 1 ? 3 : 2) + 2 + 2;
        if (map == 0xFF) continue;
        cyc += 5;
        if (manual >> coord & 1) continue;
        cyc += 4;
        if (!(used >> i & 1)) continue;
        if (map > 7) return 0;
        cyc += 3 + 51;
        u->map[u->n] = (u8)map, u->coord[u->n++] = (u8)coord;
    }
    u->cycles = cyc;
    return 1;
}
static u8 *put_su(u8 *d, u8 *gx, const TazSu *u)
{
    u32 i;
    for (i = 0; i < u->n; i++, d += 10)
    {
        u8 *ps = gx + 0xB8 + 4 * u->coord[i], *pt = gx + 0xD8 + 4 * u->coord[i];
        u32 image = cx_load_be32(gx + 0x45C + 4 * u->map[i]), wrap = cx_load_be32(gx + 0x47C + 4 * u->map[i]);
        u32 sreg = (cx_load_be32(ps) & 0xFFFE0000u) | (image & 0x3FF) | ((wrap & 3) == 1 ? 0x10000u : 0);
        u32 treg = (cx_load_be32(pt) & 0xFFFE0000u) | ((image >> 10) & 0x3FF) | ((wrap >> 2 & 3) == 1 ? 0x10000u : 0);
        cx_store_be32(ps, sreg);
        cx_store_be32(pt, treg);
        d[0] = 0x61;
        put32(d + 1, sreg);
        d[5] = 0x61;
        put32(d + 6, treg);
    }
    return d;
}
static CX_INLINE u8 *draw_begin(CxJit *j, TazSu *u, u32 *need)
{
    u8 *gx = draw_state(j);
    u->n = u->cycles = 0;
    if (!gx) return NULL;
    if (cx_load_be32(gx + 0x4F4) & 1)
    {
        if (!su_plan(gx, u)) return NULL;
        *need += 10 * u->n;
    }
    return gx;
}

static u32 dirty_bits(CxJit *j)
{
    u32 p = cx_load_be32(j->sys->bus.ram + (s_gx.pointer - 0x80000000u));
    return in_ram(p, 0x4F8) ? cx_load_be32(j->sys->bus.ram + (p - 0x80000000u) + 0x4F4) : 0xFFFFFFFFu;
}

static CX_INLINE void leave(CxGekko *c, const u8 *frame, u32 first, u32 saves, u32 lr, u32 size)
{
    u32 k;
    for (k = first; k < 32; k++) c->gpr[k] = cx_load_be32(frame + saves + 4 * (k - first));
    c->lr = cx_load_be32(frame + lr);
    c->gpr[1] += size;
    c->pc = c->npc = c->lr;
}

static CX_INLINE u32 small_cycles(int fmt8, int two, int quads, int sizes, u32 count)
{
    u32 all = 445 + (two ? 63 : 0) + (fmt8 ? 70 + quads : 0) + (sizes ? 63 : 0);
    if (quads) return all + (count >> 2) * ((fmt8 ? 41 : 33) + (two ? 4 : 0));
    return all + count * ((fmt8 ? 11 : 9) + (two ? 1 : 0));
}
static CX_INLINE u32 direct_cycles(int fmt8, int two, int outline, int sizes)
{
    return 349 + (two ? 38 : 0) + (fmt8 ? 30 : 0) - (outline ? 4 : 0) + (sizes ? 63 : 0);
}

static u32 s_left[8];
static void left_to_guest(int why, u32 detail)
{
    static u32 seen[8][4];
    if (!g_cxTazCheck) return;
    if ((s_left[why]++ & 0xFFFF) == 0 || seen[why][0]++ < 6) CX_INFO("[hle] Taz draw left to the guest: cause %d, %u times, detail %08X", why, s_left[why], detail);
}

int cx_jit_hle_taz_small(CxJit *j, u32 pc, u32 index)
{
    CxGekko *c = &j->sys->cpu;
    u8 *ram = j->sys->bus.ram, *gx, *d, *frame;
    const u32 r1 = c->gpr[1], type = c->gpr[25], count = c->gpr[26], verts = c->gpr[27], fmt = c->gpr[31];
    u32 two, need, prim, i, a;
    TazSu su;
    (void)pc;
    j->curIndex = index;
    if ((fmt && fmt != 8) || type > 6 || count - 1 > 0xFFFE || !in_ram(r1, 0x50)) { left_to_guest(0, fmt << 16 | type); goto refuse; }
    two = (s32)cx_load_be32(ram + (s_gx.twoColours - 0x80000000u)) > 1;
    need = 12 * (4 + two) + 24 + count * 2 * (4 + two) + (fmt ? 12 + count : 0);
    if (need + SU_BYTES > pipe_room(j)) { left_to_guest(1, need); return 0; }
    if (type == 6 && (count & 3)) goto refuse;
    if (!(gx = draw_begin(j, &su, &need))) { left_to_guest(2, dirty_bits(j)); goto refuse; }
    frame = ram + (r1 - 0x80000000u);
    prim = cx_load_be32(frame + 8 + 4 * type) & 0xFF;
    d = j->gatherPtr + j->gatherLen;
    j->gatherLen += need;
#define ARRAY(attr, offset, stride)                 \
    do                                              \
    {                                               \
        a = (verts + (offset)) & 0x3FFFFFFFu;       \
        d[0] = 0x08, d[1] = (u8)(0xA0 | (attr));    \
        put32(d + 2, a);                            \
        d[6] = 0x08, d[7] = (u8)(0xB0 | (attr));    \
        put32(d + 8, (stride));                     \
        d += 12;                                    \
    } while (0)
    if (fmt)
    {
        ARRAY(12, 0x18, 0x34);
        cx_store_be32(gx + 0x88, a);
        cx_store_be32(gx + 0x98, 0x34);
        ARRAY(0, 0, 0x34);
        ARRAY(1, 0x1C, 0x34);
        ARRAY(2, 0x28, 0x34);
        if (two) ARRAY(3, 0x28, 0x34);
        ARRAY(4, 0x2C, 0x34);
    }
    else
    {
        ARRAY(0, 0, 0x24);
        ARRAY(1, 0xC, 0x24);
        ARRAY(2, 0x18, 0x24);
        if (two) ARRAY(3, 0x18, 0x24);
        ARRAY(4, 0x1C, 0x24);
    }
#undef ARRAY
    d = put_su(d, gx, &su);
    d = put_begin(d, gx, fmt != 0, (int)two, 3, prim, count);
    for (i = 0; i < count; i++)
    {
        static const u8 quad[4] = { 1, 3, 2, 0 };
        u32 v = type == 6 ? (i & ~3u) + quad[i & 3] : i, vv = v << 16 | v;
        if (fmt) *d++ = (u8)v;
        put32(d, vv);
        put32(d + 4, vv);
        if (two) put16(d + 8, v), d += 2;
        d += 8;
    }
    c->cycles += su.cycles + small_cycles(fmt != 0, two != 0, type == 6, cx_load_be16(gx + 4) != 0, count);
    leave(c, frame, 24, 0x28, 0x4C, 0x48);
    j->stats.nativeLoops++;
    j->stats.nativeLoopIters += count;
    return 1;
refuse:
    j->stats.nativeLoopRefused++;
    return 0;
}

static int direct_draw(CxJit *j, u32 index, int outline)
{
    CxGekko *c = &j->sys->cpu;
    u8 *ram = j->sys->bus.ram, *gx, *d, *frame;
    const u32 r1 = c->gpr[1], type = c->gpr[26];
    const u32 count = outline ? c->gpr[25] : c->gpr[27], verts = outline ? c->gpr[24] : c->gpr[25], fmt = outline ? c->gpr[27] : c->gpr[31];
    const u32 scale = c->gpr[31];
    const int kind = !fmt ? TC_PLAIN0 : outline ? TC_MOVED8 : TC_PLAIN8;
    u32 two, need, prim;
    TazSu su;
    j->curIndex = index;
    if ((fmt && fmt != 8) || (outline && !fmt) || type > 6 || (type == 6 && (count & 3)) || count - 1 > 0xFFFE) { left_to_guest(4, fmt << 16 | type); return 0; }
    two = (s32)cx_load_be32(ram + (s_gx.twoColours - 0x80000000u)) > 1;
    need = 24 + count * vertex_size(kind, (int)two);
    if (need + SU_BYTES > pipe_room(j)) { left_to_guest(5, need); return 0; }
    if (!in_ram(r1, 0x60) || !in_ram(verts, count * 0x34 + 16) || (verts & 3) || !(c->msr & CX_MSR_FP) || (c->fpscr & 3) ||
        (outline && (!in_ram(scale, 16) || (scale & 3))) || !(gx = draw_begin(j, &su, &need)))
    {
        left_to_guest(6, dirty_bits(j));
        j->stats.nativeLoopRefused++;
        return 0;
    }
    frame = ram + (r1 - 0x80000000u);
    prim = cx_load_be32(frame + 8 + 4 * type) & 0xFF;
    d = j->gatherPtr + j->gatherLen;
    j->gatherLen += need;
    d = put_su(d, gx, &su);
    d = put_begin(d, gx, fmt != 0, (int)two, 1, prim, count);
    if (type == 6)
    {
        const u32 stride = fmt ? 0x34 : 0x24, size = vertex_size(kind, (int)two);
        u32 i, k;
        for (i = 0; i < count; i += 4)
            for (k = 0; k < 4; k++, d += size)
            {
                static const u8 quad[4] = { 1, 3, 2, 0 };
                put_vertices(d, ram + (verts - 0x80000000u) + stride * (i + quad[k]), 1, kind, (int)two, outline ? ram + (scale - 0x80000000u) : NULL);
            }
    }
    else put_vertices(d, ram + (verts - 0x80000000u), count, kind, (int)two, outline ? ram + (scale - 0x80000000u) : NULL);
    c->cycles += su.cycles + direct_cycles(fmt != 0, two != 0, outline, cx_load_be16(gx + 4) != 0) + (u64)count * vertex_cycles(kind, (int)two) - (type == 6 ? count + (fmt ? 2 : 3) : 0);
    if (outline) leave(c, frame, 23, 0x2C, 0x54, 0x50);
    else leave(c, frame, 24, 0x28, 0x4C, 0x48);
    j->stats.nativeLoops++;
    j->stats.nativeLoopIters += count;
    return 1;
}
int cx_jit_hle_taz_direct(CxJit *j, u32 pc, u32 index) { (void)pc; return direct_draw(j, index, 0); }
int cx_jit_hle_taz_outline(CxJit *j, u32 pc, u32 index) { (void)pc; return direct_draw(j, index, 1); }

struct TazRem
{
    u32 pio2, start;
};
static TazRem s_rem;
static float s_byte[256], s_pow2[256];

static CX_INLINE u32 scalb_cycles(s32 zero) { return zero ? 17 : 29; }

int cx_jit_hle_taz_rem(CxJit *j, u32 pc, u32 index)
{
    enum { JK = 9, MAXQ = 20 };
    CxGekko *c = &j->sys->cpu;
    u8 *ram = j->sys->bus.ram;
    const u32 xp = c->gpr[3], yp = c->gpr[4], nx = c->gpr[6], tab = c->gpr[8];
    const s32 e0 = (s32)c->gpr[5];
    s32 jx = (s32)nx - 1, jv, q0, jz, i, k, m, n, ih, lead;
    u32 x[3], frac, cyc;
    s32 f[MAXQ + 4], iq[MAXQ];
    u32 q[MAXQ];
    float pio2[JK + 1], fq[MAXQ], fi[MAXQ], y0, y1, fw;
    static int ready;
    (void)pc;
    j->curIndex = index;
    if (!ready)
    {
        for (k = 0; k < 256; k++) s_byte[k] = (float)k;
        for (k = 0; k < 253; k++)
        {
            u32 b = (u32)(k + 1) << 23;
            memcpy(&s_pow2[k], &b, 4);
        }
        ready = 1;
    }
    if (c->gpr[7] != 2 || nx - 1 > 2 || e0 < 0 || e0 > 200 || !(c->msr & CX_MSR_FP) || (c->fpscr & 3) || !in_ram(xp, 12) || !in_ram(yp, 8) ||
        ((xp | yp | tab) & 3) || !no_code(j, yp, 8))
        goto refuse;
    jv = e0 < 3 ? 0 : (e0 - 3) / 8;
    q0 = e0 - 8 * (jv + 1);
    if (!in_ram(tab, 4 * (u32)(jv + MAXQ))) goto refuse;
    for (i = 0; i <= jx; i++)
    {
        u32 b = cx_load_be32(ram + (xp - 0x80000000u) + 4 * i), e = b >> 23;
        if (!b) x[i] = 0;
        else if (e < 127 || e > 134 || (((b & 0x7FFFFFu) | 0x800000u) & ((1u << (150 - e)) - 1))) goto refuse;
        else x[i] = ((b & 0x7FFFFFu) | 0x800000u) >> (150 - e);
    }
    for (k = 0; k <= JK; k++)
    {
#if CX_HOST_BIG_ENDIAN
        pio2[k] = *(const float *)(ram + (s_rem.pio2 - 0x80000000u) + 4 * k);
#else
        u32 b = cx_load_be32(ram + (s_rem.pio2 - 0x80000000u) + 4 * k);
        memcpy(&pio2[k], &b, 4);
#endif
    }
    cyc = 32 + 7 + 5 + 2 + (16 + 6 * nx) * (JK + 1) + 1;
    lead = jv - jx;
    for (i = 0; i <= jx + JK; i++)
    {
        s32 t = lead + i;
        f[i] = t < 0 ? 0 : (s32)cx_load_be32(ram + (tab - 0x80000000u) + 4 * t);
        if ((u32)f[i] > 255) goto refuse;
        cyc += t < 0 ? 11 : 19;
    }
    for (i = 0; i <= JK; i++)
    {
        u32 s = 0;
        for (k = 0; k <= jx; k++) s += x[k] * (u32)f[jx + i - k];
        q[i] = s;
    }
    jz = JK;
    for (;;)
    {
        u32 z = q[jz];
        s32 carry = 0;
        for (i = 0, k = jz; k > 0; i++, k--)
        {
            iq[i] = (s32)(z & 255);
            z = q[k - 1] + (z >> 8);
        }
        cyc += 6 + 7 + 26 * (u32)jz + 3 + scalb_cycles(z == 0) + 4 + 19;
        frac = z << (q0 + 8);
        cyc += frac < 2048 ? 25 : (frac & 2047) ? 30 : 18;
        frac &= 2047;
        n = (s32)(frac >> 8);
        frac &= 255;
        if (q0 > 0)
        {
            i = iq[jz - 1] >> (8 - q0);
            n += i;
            iq[jz - 1] -= i << (8 - q0);
            ih = iq[jz - 1] >> (7 - q0);
            cyc += 12;
        }
        else if (q0 == 0) ih = iq[jz - 1] >> 8, cyc += 6;
        else
        {
            ih = frac >= 128 ? 2 : 0;
            cyc += 5 + (ih != 0);
        }
        cyc += 3;
        if (ih > 0)
        {
            n++;
            cyc += 5 + 3 + 1;
            for (i = 0; i < jz; i++)
                if (carry) iq[i] = 255 - iq[i], cyc += 10;
                else if (iq[i]) carry = 1, iq[i] = 256 - iq[i], cyc += 13;
                else cyc += 9;
            if (q0 > 0)
            {
                cyc += 2;
                if (q0 == 1) iq[jz - 1] &= 0x7F, cyc += 6;
                else if (q0 == 2) iq[jz - 1] &= 0x3F, cyc += 7;
            }
            cyc += 1;
            if (ih == 2)
            {
                frac = 256 - frac;
                cyc += 4;
                if (carry) frac -= 1u << (q0 + 8), cyc += 3 + scalb_cycles(0);
            }
        }
        cyc += 4;
        if (!frac)
        {
            s32 any = 0;
            for (i = jz - 1; i >= JK; i--) any |= iq[i];
            cyc += 5 + (jz > JK ? 2 + 8 * (u32)(jz - JK) : 0) + 3;
            if (!any)
            {
                for (k = 1; k < JK && iq[JK - k] == 0; k++) {}
                if (iq[JK - k] == 0 || jz + k >= MAXQ - 4) goto refuse;
                cyc += 7 + (k > 1 ? 3 + 4 * (u32)(k - 1) : 0) + 5 + 7;
                for (i = jz + 1; i <= jz + k; i++)
                {
                    u32 s = 0;
                    s32 t;
                    f[jx + i] = (s32)cx_load_be32(ram + (tab - 0x80000000u) + 4 * (jv + i));
                    if ((u32)f[jx + i] > 255) goto refuse;
                    for (t = 0; t <= jx; t++) s += x[t] * (u32)f[jx + i - t];
                    q[i] = s;
                    cyc += 25 + 6 * nx;
                }
                cyc += 2;
                jz += k;
                continue;
            }
        }
        break;
    }
    cyc += 2;
    if (!frac)
    {
        cyc += 6;
        jz--;
        q0 -= 8;
        if (!iq[jz])
        {
            cyc += 2;
            while (!iq[jz])
            {
                if (!jz) goto refuse;
                jz--;
                q0 -= 8;
                cyc += 5;
            }
        }
    }
    else
    {
        iq[jz] = (s32)(frac >> (q0 + 8));
        cyc += 3 + scalb_cycles(0) + 5 + 5;
    }
    if (q0 - 8 * jz < -100) goto refuse;
    for (i = jz; i >= 0; i--) fi[i] = s_byte[iq[i]] * s_pow2[q0 - 8 * (jz - i) + 126];
    cyc += 3 + scalb_cycles(0) + 2 + 6 + 13 * (u32)(jz + 1) + 2 + 1;
    for (i = jz; i >= 0; i--)
    {
        s32 last = jz - i < JK ? jz - i : JK;
        float s = 0.0f;
        const float *p = fi + i;
        for (k = 0; k <= last; k++) s = s + pio2[k] * p[k];
        fq[jz - i] = s;
        cyc += 17 + 10 * (u32)(last + 1) - (last == JK ? 2 : 0);
    }
    fw = 0.0f;
    for (i = jz; i >= 0; i--) fw = fw + fq[i];
    y0 = fw;
    fw = fq[0] - fw;
    for (i = 1; i <= jz; i++) fw = fw + fq[i];
    y1 = fw;
    cyc += 1 + 2 + 3 + 3 + 5 * (u32)(jz + 1) + 3 + 4 + (jz > 0 ? 2 + 5 * (u32)jz : 0) + 3 + 9;
    if (ih) y0 = -y0, y1 = -y1, cyc += 2 + 2 + 1;
    {
        u8 *y = ram + (yp - 0x80000000u);
#if CX_HOST_BIG_ENDIAN
        *(float *)y = y0;
        *(float *)(y + 4) = y1;
#else
        u32 b;
        memcpy(&b, &y0, 4);
        cx_store_be32(y, b);
        memcpy(&b, &y1, 4);
        cx_store_be32(y + 4, b);
#endif
    }
    m = n & 7;
    c->gpr[3] = (u32)m;
    c->cycles += cyc;
    c->pc = c->npc = c->lr;
    j->stats.nativeLoops++;
    j->stats.nativeLoopIters++;
    return 1;
refuse:
    j->stats.nativeLoopRefused++;
    return 0;
}

int cx_jit_taz_match(CxJit *j, u32 pc, int *whole)
{
    const u8 *ram = j->sys->bus.ram;
    u32 w0 = code_at(ram, pc), w1 = code_at(ram, pc + 4), w2 = code_at(ram, pc + 8), k;
    *whole = 0;
    if (w0 == 0x8806FFFCu && w1 == 0x7C671B78u) return code_is(ram, pc, TC_SKIN) ? TC_SKIN : -1;
    if (w0 == 0x881E0018u && w1 == 0x98088000u) return code_is(ram, pc, TC_PLAIN8) ? TC_PLAIN8 : code_is(ram, pc, TC_MOVED8) ? TC_MOVED8 : -1;
    if (w0 == 0xC01E0000u && w1 == 0xC1BE0004u) return code_is(ram, pc, TC_PLAIN0) ? TC_PLAIN0 : -1;
    if (w0 == 0xC01D0000u && w1 == 0xD0030000u) return code_is(ram, pc, TC_RESTORE) ? TC_RESTORE : -1;
    *whole = 1;
    if ((w0 >> 16) == 0x800Du && w1 == 0x2C000001u && (w2 >> 16) == 0x4081u)
    {
        if (code_is(ram, pc, TC_SMALL))
            return find_gx(j, call_target(ram, pc + 4 * 15), call_target(ram, pc + 4 * 25), call_target(ram, pc + 4 * 68), call_target(ram, pc + 4 * 91), w0) ? TC_SMALL : -1;
        if (code_is(ram, pc, TC_DIRECT))
            return find_gx(j, call_target(ram, pc + 4 * 21), call_target(ram, pc + 4 * 31), 0, call_target(ram, pc + 4 * 100), w0) ? TC_DIRECT : -1;
        if (code_is(ram, pc, TC_OUTLINE))
            return find_gx(j, call_target(ram, pc + 4 * 15), call_target(ram, pc + 4 * 25), 0, call_target(ram, pc + 4 * 69), w0) ? TC_OUTLINE : -1;
        return -1;
    }
    if (w0 == 0x9421FE60u && w1 == 0x7C0802A6u && code_is(ram, pc, TC_REM) && code_is(ram, call_target(ram, pc + 0x208), TC_SCALB) &&
        code_is(ram, call_target(ram, pc + 0x218), TC_FLOOR))
    {
        static const u32 pieces[10] = { 0x3FC90000u, 0x39F00000u, 0x37DA0000u, 0x33A20000u, 0x2E840000u, 0x2B500000u, 0x27C20000u, 0x22D00000u, 0x1FC40000u, 0x1BC60000u };
        const u32 r13 = j->sys->cpu.gpr[13];
        s_rem.start = r13 + load_offset(code_at(ram, pc + 0x28));
        s_rem.pio2 = r13 + load_offset(code_at(ram, pc + 0x654));
        if (!in_ram(s_rem.start, 12) || cx_load_be32(ram + (s_rem.start - 0x80000000u) + 8) != 9 || !in_ram(s_rem.pio2, 44)) return -1;
        for (k = 0; k < 10; k++)
            if (cx_load_be32(ram + (s_rem.pio2 - 0x80000000u) + 4 * k) != pieces[k]) return -1;
        return TC_REM;
    }
    return -1;
}

CxTazFn cx_jit_taz_fn(int kind)
{
    switch (kind)
    {
    case TC_SKIN: return cx_jit_hle_taz_skin;
    case TC_PLAIN8: return cx_jit_hle_taz_plain8;
    case TC_MOVED8: return cx_jit_hle_taz_moved8;
    case TC_PLAIN0: return cx_jit_hle_taz_plain0;
    case TC_SMALL: return cx_jit_hle_taz_small;
    case TC_DIRECT: return cx_jit_hle_taz_direct;
    case TC_OUTLINE: return cx_jit_hle_taz_outline;
    case TC_REM: return cx_jit_hle_taz_rem;
    case TC_RESTORE: return cx_jit_hle_taz_restore;
    }
    return NULL;
}
