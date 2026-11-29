// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#ifndef CX_FPU_H
#define CX_FPU_H

#include <string.h>

#include "../common/cx_types.h"

static const u32 CX_FPSCR_FX = 1u << 31;
static const u32 CX_FPSCR_FEX = 1u << 30;
static const u32 CX_FPSCR_VX = 1u << 29;
static const u32 CX_FPSCR_OX = 1u << 28;
static const u32 CX_FPSCR_UX = 1u << 27;
static const u32 CX_FPSCR_ZX = 1u << 26;
static const u32 CX_FPSCR_XX = 1u << 25;
static const u32 CX_FPSCR_VXSNAN = 1u << 24;
static const u32 CX_FPSCR_VXISI = 1u << 23;
static const u32 CX_FPSCR_VXIDI = 1u << 22;
static const u32 CX_FPSCR_VXZDZ = 1u << 21;
static const u32 CX_FPSCR_VXIMZ = 1u << 20;
static const u32 CX_FPSCR_VXVC = 1u << 19;
static const u32 CX_FPSCR_FR = 1u << 18;
static const u32 CX_FPSCR_FI = 1u << 17;
static const u32 CX_FPSCR_FPRF_SHIFT = 12;
static const u32 CX_FPSCR_FPRF_MASK = 0x1Fu << 12;
static const u32 CX_FPSCR_VXSOFT = 1u << 10;
static const u32 CX_FPSCR_VXSQRT = 1u << 9;
static const u32 CX_FPSCR_VXCVI = 1u << 8;
static const u32 CX_FPSCR_VE = 1u << 7;
static const u32 CX_FPSCR_OE = 1u << 6;
static const u32 CX_FPSCR_UE = 1u << 5;
static const u32 CX_FPSCR_ZE = 1u << 4;
static const u32 CX_FPSCR_XE = 1u << 3;
static const u32 CX_FPSCR_NI = 1u << 2;
static const u32 CX_FPSCR_RN_MASK = 3u;
static const u32 CX_FPSCR_VX_ANY = CX_FPSCR_VXSNAN | CX_FPSCR_VXISI | CX_FPSCR_VXIDI | CX_FPSCR_VXZDZ |
                                   CX_FPSCR_VXIMZ | CX_FPSCR_VXVC | CX_FPSCR_VXSOFT | CX_FPSCR_VXSQRT | CX_FPSCR_VXCVI;
static const u32 CX_FPSCR_ANY_E = CX_FPSCR_VE | CX_FPSCR_OE | CX_FPSCR_UE | CX_FPSCR_ZE | CX_FPSCR_XE;

enum
{
    CX_FPC_QNAN = 0x11, CX_FPC_NINF = 0x09, CX_FPC_NN = 0x08, CX_FPC_ND = 0x18, CX_FPC_NZ = 0x12,
    CX_FPC_PZ = 0x02, CX_FPC_PD = 0x14, CX_FPC_PN = 0x04, CX_FPC_PINF = 0x05
};

#define CX_DOUBLE_SIGN 0x8000000000000000ull
#define CX_DOUBLE_EXP 0x7FF0000000000000ull
#define CX_DOUBLE_FRAC 0x000FFFFFFFFFFFFFull
#define CX_PPC_NAN_BITS 0x7FF8000000000000ull

static CX_INLINE u64 cx_d2u(double d) { u64 u; memcpy(&u, &d, 8); return u; }
static CX_INLINE double cx_u2d(u64 u) { double d; memcpy(&d, &u, 8); return d; }
static CX_INLINE u32 cx_f2u(float f) { u32 u; memcpy(&u, &f, 4); return u; }
static CX_INLINE float cx_u2f(u32 u) { float f; memcpy(&f, &u, 4); return f; }

static CX_INLINE int cx_isnan(double d) { u64 u = cx_d2u(d); return (u & CX_DOUBLE_EXP) == CX_DOUBLE_EXP && (u & CX_DOUBLE_FRAC); }
static CX_INLINE int cx_isinf(double d) { return (cx_d2u(d) & ~CX_DOUBLE_SIGN) == CX_DOUBLE_EXP; }
static CX_INLINE int cx_issnan(double d) { return cx_isnan(d) && !(cx_d2u(d) & 0x0008000000000000ull); }
static CX_INLINE int cx_isnanf(float f) { u32 u = cx_f2u(f); return (u & 0x7F800000u) == 0x7F800000u && (u & 0x007FFFFFu); }
static CX_INLINE double cx_make_quiet(double d) { return cx_u2d(cx_d2u(d) | 0x0008000000000000ull); }
static CX_INLINE double cx_fabs(double d) { return cx_u2d(cx_d2u(d) & ~CX_DOUBLE_SIGN); }
static CX_INLINE int cx_signbit(double d) { return (cx_d2u(d) >> 63) != 0; }

u32 cx_fp_classify_double(double d);
u32 cx_fp_classify_float(float f);

double cx_fma(double a, double b, double c);
double cx_force25(double d);
double cx_force25_fast(double d);
float cx_force_single(u32 fpscr, double d);
float cx_force_single_fast(u32 fpscr, double d);
double cx_force_double(u32 fpscr, double d);
u32 cx_convert_to_single(u64 x);
u32 cx_convert_to_single_ftz(u64 x);
u64 cx_convert_to_double(u32 x);
double cx_approx_recip(double d);
double cx_approx_rsqrt(double d);
void cx_fpu_est_tables(s32 *out);

void cx_fp_set_exception(u32 *fpscr, u32 mask);
static CX_INLINE void cx_fp_clear_fifr(u32 *fpscr) { *fpscr &= ~(CX_FPSCR_FI | CX_FPSCR_FR); }
void cx_fp_update_summary(u32 *fpscr);

struct CxFpResult
{
    double value;
    u32 exception;
};

CxFpResult cx_fp_add(u32 *fpscr, double a, double b);
CxFpResult cx_fp_sub(u32 *fpscr, double a, double b);
CxFpResult cx_fp_mul(u32 *fpscr, double a, double b);
CxFpResult cx_fp_div(u32 *fpscr, double a, double b);
CxFpResult cx_fp_add_s(u32 *fpscr, double a, double b);
CxFpResult cx_fp_sub_s(u32 *fpscr, double a, double b);
CxFpResult cx_fp_mul_s(u32 *fpscr, double a, double b);
CxFpResult cx_fp_div_s(u32 *fpscr, double a, double b);
CxFpResult cx_fp_madd(u32 *fpscr, double a, double c, double b, int sub, int single);

static CX_INLINE int cx_fp_no_invalid(const CxFpResult *r) { return (r->exception & CX_FPSCR_VX_ANY) == 0; }

#endif
