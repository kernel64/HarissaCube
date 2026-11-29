// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#ifndef CX_RECOMP_RT_H
#define CX_RECOMP_RT_H

#include <string.h>
#include <math.h>
#include "../common/cx_types.h"
#include "../common/cx_endian.h"
#include "../cpu/cx_gekko.h"
#include "../cpu/cx_fpu.h"
#include "../mem/cx_bus.h"
#include "cx_jit.h"
#include "cx_recomp.h"
#if defined(_XBOX)
#include <ppcintrinsics.h>
#endif

struct CxSystem;
struct CxRcCtx
{
    CxGekko *c;
    CxJit *j;
    CxSystem *sys;
    u8 *ram;
    u32 cyc;
    u32 *glen;
    u8 *gbuf;
    u32 glim;
    u32 pc;
    u32 lr0;
    u32 io;
    float f0, f1;
    int trace;
    u64 t0;
    int check;
};

struct CxRcRange { u32 pc, words, crc; };
typedef int (*CxRcRootFn)(CxJit *j, u32 pc, u32 index);
struct CxRcRoot { u32 pc; CxRcRootFn fn; u32 nRanges; const CxRcRange *ranges; };
struct CxRcGame { const char *id; const CxRcRoot *roots; u32 nRoots; };
extern const CxRcGame *const g_cxRcGames[];

int cx_rc_begin(CxRcCtx *x, CxJit *j, u32 pc, u32 index, int needGqr0);
int cx_rc_end(CxRcCtx *x, u32 gprMask, u32 fprMask);

u32 cx_rc_load(CxRcCtx *x, u32 ea, u32 size, u32 pc);
void cx_rc_store(CxRcCtx *x, u32 ea, u32 v, u32 size, u32 pc);
float cx_rc_loadf(CxRcCtx *x, u32 ea, u32 pc);
double cx_rc_loadd(CxRcCtx *x, u32 ea, u32 pc);
void cx_rc_storef(CxRcCtx *x, u32 ea, float v, u32 pc);
void cx_rc_stored(CxRcCtx *x, u32 ea, double v, u32 pc);
void cx_rc_psq_l(CxRcCtx *x, u32 ea, u32 w, u32 q, u32 pc);
void cx_rc_psq_st(CxRcCtx *x, u32 ea, float a, float b, u32 w, u32 q, u32 pc);
void cx_rc_dcbz(CxRcCtx *x, u32 ea, u32 pc);
void cx_rc_gp_full(CxRcCtx *x);

#define RC_RAM(ea) ((((u32)(ea)) ^ 0x80000000u) < (u32)CX_RAM_SIZE)

#if defined(_XBOX)
#define RC_LD32(p) (*(const u32 *)(p))
#define RC_LD16(p) ((u32)*(const u16 *)(p))
#define RC_LD8(p) ((u32)*(const u8 *)(p))
#define RC_ST32(p, v) (*(u32 *)(p) = (u32)(v))
#define RC_ST16(p, v) (*(u16 *)(p) = (u16)(v))
#define RC_ST8(p, v) (*(u8 *)(p) = (u8)(v))
static __forceinline float rc_ldf_x(const u8 *p)
{
    u32 v;
    float f;
    if (!((uintptr_t)p & 3)) return *(const float *)p;
    v = ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3];
    memcpy(&f, &v, 4);
    return f;
}
static __forceinline double rc_ldd_x(const u8 *p)
{
    u64 v;
    double d;
    if (!((uintptr_t)p & 7)) return *(const double *)p;
    v = ((u64)(((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3]) << 32) |
        (((u32)p[4] << 24) | ((u32)p[5] << 16) | ((u32)p[6] << 8) | p[7]);
    memcpy(&d, &v, 8);
    return d;
}
static __forceinline void rc_stf_x(u8 *p, float f)
{
    u32 v;
    if (!((uintptr_t)p & 3)) { *(float *)p = f; return; }
    memcpy(&v, &f, 4);
    p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v;
}
static __forceinline void rc_std_x(u8 *p, double d)
{
    u64 v;
    int k;
    if (!((uintptr_t)p & 7)) { *(double *)p = d; return; }
    memcpy(&v, &d, 8);
    for (k = 0; k < 8; k++) p[k] = (u8)(v >> (56 - 8 * k));
}
#define RC_LDFA(p) (*(const float *)(p))
#define RC_LDDA(p) (*(const double *)(p))
#define RC_STFA(p, v) (*(float *)(p) = (v))
#define RC_STDA(p, v) (*(double *)(p) = (v))
#define RC_LDF(p) rc_ldf_x(p)
#define RC_LDD(p) rc_ldd_x(p)
#define RC_STF(p, v) rc_stf_x((p), (v))
#define RC_STD(p, v) rc_std_x((p), (v))
#define RC_FLD(p) (*(const double *)(p))
#define RC_FST(p, v) (*(double *)(p) = (v))
#else
#define RC_LD32(p) cx_load_be32(p)
#define RC_LD16(p) ((u32)cx_load_be16(p))
#define RC_LD8(p) ((u32)*(const u8 *)(p))
#define RC_ST32(p, v) cx_store_be32((p), (u32)(v))
#define RC_ST16(p, v) cx_store_be16((p), (u16)(v))
#define RC_ST8(p, v) (*(u8 *)(p) = (u8)(v))
extern u64 g_cxRcMisaligned;
static CX_INLINE float rc_ldf(const u8 *p) { u32 v = cx_load_be32(p); float f; if ((uintptr_t)p & 3) g_cxRcMisaligned++; memcpy(&f, &v, 4); return f; }
static CX_INLINE double rc_ldd(const u8 *p) { u64 v = cx_load_be64(p); double d; if ((uintptr_t)p & 7) g_cxRcMisaligned++; memcpy(&d, &v, 8); return d; }
static CX_INLINE void rc_stf(u8 *p, float f) { u32 v; if ((uintptr_t)p & 3) g_cxRcMisaligned++; memcpy(&v, &f, 4); cx_store_be32(p, v); }
static CX_INLINE void rc_std(u8 *p, double d) { u64 v; if ((uintptr_t)p & 7) g_cxRcMisaligned++; memcpy(&v, &d, 8); cx_store_be64(p, v); }
static CX_INLINE double rc_fld(const u64 *p) { double d; memcpy(&d, p, 8); return d; }
static CX_INLINE void rc_fst(u64 *p, double d) { memcpy(p, &d, 8); }
#define RC_LDF(p) rc_ldf(p)
#define RC_LDFA(p) rc_ldf(p)
#define RC_LDDA(p) rc_ldd(p)
#define RC_STFA(p, v) rc_stf((p), (v))
#define RC_STDA(p, v) rc_std((p), (v))
#define RC_LDD(p) rc_ldd(p)
#define RC_STF(p, v) rc_stf((p), (v))
#define RC_STD(p, v) rc_std((p), (v))
#define RC_FLD(p) rc_fld(p)
#define RC_FST(p, v) rc_fst((p), (v))
#endif

static CX_INLINE u64 rc_bits(double d) { u64 v; memcpy(&v, &d, 8); return v; }
static CX_INLINE double rc_dbl(u64 v) { double d; memcpy(&d, &v, 8); return d; }
#define RC_LOW32(d) ((u32)rc_bits(d))
static CX_INLINE void rc_stfiw(u8 *p, double d)
{
    u32 v = RC_LOW32(d);
    if (!((uintptr_t)p & 3)) { RC_ST32(p, v); return; }
    p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v;
}
#define RC_STFIW(p, d) rc_stfiw((p), (d))

#if defined(_XBOX)
#define RC_FMA(a, c, b) ((a) * (c) + (b))
#define RC_FMS(a, c, b) ((a) * (c) - (b))
#define RC_FMAF(a, c, b) ((a) * (c) + (b))
#define RC_FMSF(a, c, b) ((a) * (c) - (b))
#define RC_FSEL(a, c, b) __fsel((a), (c), (b))
#define RC_FABS(v) fabs(v)
#define RC_FABSF(v) ((float)fabs((double)(v)))
#define RC_CNTLZW(v) ((u32)_CountLeadingZeros(v))
#define RC_FCTIWZ(v) __fctiwz(v)
#define RC_FCTIW(v) __fctiw(v)
#else
#define RC_FMA(a, c, b) cx_fma((a), (c), (b))
#define RC_FMS(a, c, b) cx_fma((a), (c), -(b))
#define RC_FMAF(a, c, b) ((float)cx_fma((double)(a), (double)(c), (double)(b)))
#define RC_FMSF(a, c, b) ((float)cx_fma((double)(a), (double)(c), -(double)(b)))
static CX_INLINE double rc_fsel(double a, double c, double b) { return a >= 0.0 ? c : b; }
#define RC_FSEL(a, c, b) rc_fsel((a), (c), (b))
#define RC_FABS(v) rc_dbl(rc_bits(v) & ~0x8000000000000000ull)
static CX_INLINE float rc_fabsf(float f) { u32 v; memcpy(&v, &f, 4); v &= 0x7FFFFFFFu; memcpy(&f, &v, 4); return f; }
#define RC_FABSF(v) rc_fabsf(v)
static CX_INLINE u32 rc_cntlzw(u32 v) { u32 n = 0; if (!v) return 32; while (!(v & 0x80000000u)) { v <<= 1; n++; } return n; }
#define RC_CNTLZW(v) rc_cntlzw(v)
static CX_INLINE double rc_fctiw_mode(double b, int mode)
{
    double r;
    u32 v;
    u64 res;
    if (mode == 0)
    {
        double big = (rc_bits(b) >> 63) ? -4503599627370496.0 : 4503599627370496.0;
        r = fabs(b) >= 4503599627370496.0 ? b : (b + big) - big;
    }
    else if (mode == 1) r = b < 0 ? ceil(b) : floor(b);
    else if (mode == 2) r = ceil(b);
    else r = floor(b);
    if (b != b) v = 0x80000000u;
    else if (r >= 2147483648.0) v = 0x7FFFFFFFu;
    else if (r < -2147483648.0) v = 0x80000000u;
    else v = (u32)(s32)r;
    res = 0xFFF8000000000000ull | v;
    if (v == 0 && (rc_bits(b) >> 63)) res |= 0x100000000ull;
    return rc_dbl(res);
}
#define RC_FCTIWZ(v) rc_fctiw_mode((v), 1)
#define RC_FCTIW(v) rc_fctiw_mode((v), (int)(c->fpscr & 3))
#endif

#if defined(_XBOX)
static __forceinline double rc_r25(double d)
{
    double t = d * 268435457.0, r = t - (t - d), ax = fabs(d);
    r = __fsel(ax - 1.0261342003245941e-289, r, d);
    r = __fsel(1.0715086071862673e+301 - ax, r, d);
    return r;
}
#else
static CX_INLINE double rc_r25(double d) { return cx_force25_fast(d); }
#endif

static CX_INLINE u32 rc_divw(u32 a, u32 b)
{
    if (b == 0 || (a == 0x80000000u && b == 0xFFFFFFFFu)) return (s32)a < 0 ? 0xFFFFFFFFu : 0u;
    return (u32)((s32)a / (s32)b);
}
#define RC_DIVW(a, b) rc_divw((a), (b))

#define RC_GP32(v) do { RC_ST32(GB + gl, (v)); gl += 4; if (gl >= GLIM) { x->glen[0] = gl; cx_rc_gp_full(x); gl = x->glen[0]; } } while (0)
#define RC_GP16(v) do { RC_ST16(GB + gl, (v)); gl += 2; if (gl >= GLIM) { x->glen[0] = gl; cx_rc_gp_full(x); gl = x->glen[0]; } } while (0)
#define RC_GP8(v) do { RC_ST8(GB + gl, (v)); gl += 1; if (gl >= GLIM) { x->glen[0] = gl; cx_rc_gp_full(x); gl = x->glen[0]; } } while (0)
#define RC_GPF(f) do { RC_STF(GB + gl, (f)); gl += 4; if (gl >= GLIM) { x->glen[0] = gl; cx_rc_gp_full(x); gl = x->glen[0]; } } while (0)

#endif
