// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_fpu.h"

#include <math.h>

#if defined(_XBOX)
#include <ppcintrinsics.h>
#else
#include <cmath>
#endif

u32 cx_fp_classify_double(double d)
{
    u64 u = cx_d2u(d), sign = u & CX_DOUBLE_SIGN, exp = u & CX_DOUBLE_EXP;
    if (exp != 0 && exp != CX_DOUBLE_EXP) return sign ? CX_FPC_NN : CX_FPC_PN;
    if (u & CX_DOUBLE_FRAC)
    {
        if (exp) return CX_FPC_QNAN;
        return sign ? CX_FPC_ND : CX_FPC_PD;
    }
    if (exp) return sign ? CX_FPC_NINF : CX_FPC_PINF;
    return sign ? CX_FPC_NZ : CX_FPC_PZ;
}

u32 cx_fp_classify_float(float f)
{
    u32 u = cx_f2u(f), sign = u & 0x80000000u, exp = u & 0x7F800000u;
    if (exp != 0 && exp != 0x7F800000u) return sign ? CX_FPC_NN : CX_FPC_PN;
    if (u & 0x007FFFFFu)
    {
        if (exp) return CX_FPC_QNAN;
        return sign ? CX_FPC_ND : CX_FPC_PD;
    }
    if (exp) return sign ? CX_FPC_NINF : CX_FPC_PINF;
    return sign ? CX_FPC_NZ : CX_FPC_PZ;
}

#if defined(_XBOX)
__declspec(noinline) static void fmadd_words(const double *a, const double *b, const double *c, double *out)
{
    __emit(0xC8230000);
    __emit(0xC8440000);
    __emit(0xC8650000);
    __emit(0xFC2118BA);
    __emit(0xD8260000);
}
static void (*volatile s_fmadd)(const double *, const double *, const double *, double *) = fmadd_words;
#endif

double cx_fma(double a, double b, double c)
{
#if defined(_XBOX)
    double r;
    s_fmadd(&a, &b, &c, &r);
    return r;
#else
    return std::fma(a, b, c);
#endif
}

double cx_force25(double d)
{
    u64 u = cx_d2u(d), exp = u & CX_DOUBLE_EXP, frac = u & CX_DOUBLE_FRAC;
    if (exp == 0 && frac != 0)
    {
        s64 keep = (s64)0xFFFFFFFFF8000000ull;
        u64 round = 0x8000000ull;
        u32 shift = 0;
        u64 f = frac;
        while (!(f & (1ull << 51)))
        {
            f <<= 1;
            shift++;
        }
        shift++;
        keep >>= shift;
        round >>= shift;
        u = (u & (u64)keep) + (u & round);
    }
    else
        u = (u & 0xFFFFFFFFF8000000ull) + (u & 0x8000000ull);
    return cx_u2d(u);
}

double cx_force25_fast(double d)
{
    double ax = cx_fabs(d), d2;
    volatile double t;
    if (!(ax >= cx_u2d(0x03F0000000000000ull) && ax <= cx_u2d(0x7E70000000000000ull))) return d;
    t = d * 268435457.0;
    d2 = t - d;
    return t - d2;
}

static float flush_float(float f)
{
    u32 u = cx_f2u(f);
    if ((u & 0x7F800000u) == 0) u &= 0x80000000u;
    return cx_u2f(u);
}

static double flush_double(double d)
{
    u64 u = cx_d2u(d);
    if ((u & CX_DOUBLE_EXP) == 0) u &= CX_DOUBLE_SIGN;
    return cx_u2d(u);
}

float cx_force_single(u32 fpscr, double d)
{
    if (fpscr & CX_FPSCR_NI)
    {
        if ((cx_d2u(d) & ~CX_DOUBLE_SIGN) < 0x3810000000000000ull)
            return cx_u2f((u32)((cx_d2u(d) & CX_DOUBLE_SIGN) >> 32));
        return flush_float((float)d);
    }
    return (float)d;
}

float cx_force_single_fast(u32 fpscr, double d)
{
    return (fpscr & CX_FPSCR_NI) ? flush_float((float)d) : (float)d;
}

double cx_force_double(u32 fpscr, double d)
{
    return (fpscr & CX_FPSCR_NI) ? flush_double(d) : d;
}

u32 cx_convert_to_single(u64 x)
{
    u32 exp = (u32)((x >> 52) & 0x7FF);
    if (exp > 896 || (x & ~CX_DOUBLE_SIGN) == 0)
        return (u32)(((x >> 32) & 0xC0000000u) | ((x >> 29) & 0x3FFFFFFFu));
    if (exp >= 874)
    {
        u32 t = (u32)(0x80000000u | ((x & CX_DOUBLE_FRAC) >> 21));
        t >>= (905 - exp);
        t |= (u32)((x >> 32) & 0x80000000u);
        return t;
    }
    return (u32)(((x >> 32) & 0xC0000000u) | ((x >> 29) & 0x3FFFFFFFu));
}

u32 cx_convert_to_single_ftz(u64 x)
{
    u32 exp = (u32)((x >> 52) & 0x7FF);
    if (exp > 896 || (x & ~CX_DOUBLE_SIGN) == 0)
        return (u32)(((x >> 32) & 0xC0000000u) | ((x >> 29) & 0x3FFFFFFFu));
    return (u32)((x >> 32) & 0x80000000u);
}

u64 cx_convert_to_double(u32 value)
{
    u64 x = value, exp = (x >> 23) & 0xFF, frac = x & 0x007FFFFF;
    if (exp > 0 && exp < 255)
    {
        u64 y = !(exp >> 7);
        u64 z = (y << 61) | (y << 60) | (y << 59);
        return ((x & 0xC0000000u) << 32) | z | ((x & 0x3FFFFFFFu) << 29);
    }
    if (exp == 0 && frac != 0)
    {
        exp = 1023 - 126;
        do
        {
            frac <<= 1;
            exp -= 1;
        } while ((frac & 0x00800000) == 0);
        return ((x & 0x80000000u) << 32) | (exp << 52) | ((frac & 0x007FFFFF) << 29);
    }
    {
        u64 y = exp >> 7;
        u64 z = (y << 61) | (y << 60) | (y << 59);
        return ((x & 0xC0000000u) << 32) | z | ((x & 0x3FFFFFFFu) << 29);
    }
}

struct BaseDec
{
    s32 base, dec;
};

static const BaseDec s_frsqrte[32] = {
    { 0x1a7e800, -0x568 }, { 0x17cb800, -0x4f3 }, { 0x1552800, -0x48d }, { 0x130c000, -0x435 },
    { 0x10f2000, -0x3e7 }, { 0x0eff000, -0x3a2 }, { 0x0d2e000, -0x365 }, { 0x0b7c000, -0x32e },
    { 0x09e5000, -0x2fc }, { 0x0867000, -0x2d0 }, { 0x06ff000, -0x2a8 }, { 0x05ab800, -0x283 },
    { 0x046a000, -0x261 }, { 0x0339800, -0x243 }, { 0x0218800, -0x226 }, { 0x0105800, -0x20b },
    { 0x3ffa000, -0x7a4 }, { 0x3c29000, -0x700 }, { 0x38aa000, -0x670 }, { 0x3572000, -0x5f2 },
    { 0x3279000, -0x584 }, { 0x2fb7000, -0x524 }, { 0x2d26000, -0x4cc }, { 0x2ac0000, -0x47e },
    { 0x2881000, -0x43a }, { 0x2665000, -0x3fa }, { 0x2468000, -0x3c2 }, { 0x2287000, -0x38e },
    { 0x20c1000, -0x35e }, { 0x1f12000, -0x332 }, { 0x1d79000, -0x30a }, { 0x1bf4000, -0x2e6 },
};

static const BaseDec s_fres[32] = {
    { 0x7ff800, 0x3e1 }, { 0x783800, 0x3a7 }, { 0x70ea00, 0x371 }, { 0x6a0800, 0x340 }, { 0x638800, 0x313 },
    { 0x5d6200, 0x2ea }, { 0x579000, 0x2c4 }, { 0x520800, 0x2a0 }, { 0x4cc800, 0x27f }, { 0x47ca00, 0x261 },
    { 0x430800, 0x245 }, { 0x3e8000, 0x22a }, { 0x3a2c00, 0x212 }, { 0x360800, 0x1fb }, { 0x321400, 0x1e5 },
    { 0x2e4a00, 0x1d1 }, { 0x2aa800, 0x1be }, { 0x272c00, 0x1ac }, { 0x23d600, 0x19b }, { 0x209e00, 0x18b },
    { 0x1d8800, 0x17c }, { 0x1a9000, 0x16e }, { 0x17ae00, 0x15b }, { 0x14f800, 0x15b }, { 0x124400, 0x143 },
    { 0x0fbe00, 0x143 }, { 0x0d3800, 0x12d }, { 0x0ade00, 0x12d }, { 0x088400, 0x11a }, { 0x065000, 0x11a },
    { 0x041c00, 0x108 }, { 0x020c00, 0x106 },
};

void cx_fpu_est_tables(s32 *out)
{
    int k;
    for (k = 0; k < 32; k++)
    {
        out[2 * k] = s_frsqrte[k].base;
        out[2 * k + 1] = s_frsqrte[k].dec;
        out[64 + 2 * k] = s_fres[k].base;
        out[64 + 2 * k + 1] = s_fres[k].dec;
    }
}

double cx_approx_rsqrt(double val)
{
    s64 integral = (s64)cx_d2u(val);
    s64 mantissa = integral & ((1LL << 52) - 1);
    s64 sign = integral & (s64)CX_DOUBLE_SIGN;
    s64 exponent = integral & (0x7FFLL << 52);
    s64 exponentLsb;
    int i;
    const BaseDec *e;
    if (mantissa == 0 && exponent == 0) return cx_u2d((u64)sign | CX_DOUBLE_EXP);
    if (exponent == (0x7FFLL << 52))
    {
        if (mantissa == 0) return sign ? cx_u2d(CX_PPC_NAN_BITS) : 0.0;
        return cx_make_quiet(val);
    }
    if (sign) return cx_u2d(CX_PPC_NAN_BITS);
    if (!exponent)
    {
        do
        {
            exponent -= 1LL << 52;
            mantissa <<= 1;
        } while (!(mantissa & (1LL << 52)));
        mantissa &= (1LL << 52) - 1;
        exponent += 1LL << 52;
    }
    exponentLsb = exponent & (1LL << 52);
    exponent = ((0x3FFLL << 52) - ((exponent - (0x3FELL << 52)) / 2)) & (0x7FFLL << 52);
    integral = sign | exponent;
    i = (int)((exponentLsb | mantissa) >> 37);
    e = &s_frsqrte[i / 2048];
    integral |= (s64)(e->base + e->dec * (i % 2048)) << 26;
    return cx_u2d((u64)integral);
}

double cx_approx_recip(double val)
{
    s64 integral = (s64)cx_d2u(val);
    s64 mantissa = integral & ((1LL << 52) - 1);
    u64 sign = (u64)integral & CX_DOUBLE_SIGN;
    s64 exponent = integral & (0x7FFLL << 52);
    int i;
    const BaseDec *e;
    if (mantissa == 0 && exponent == 0) return cx_u2d(sign | CX_DOUBLE_EXP);
    if (exponent == (0x7FFLL << 52))
    {
        if (mantissa == 0) return cx_u2d(sign);
        return cx_make_quiet(val);
    }
    if (exponent < (895LL << 52)) return cx_u2d(sign | 0x47EFFFFFE0000000ull);
    if (exponent >= (1149LL << 52)) return cx_u2d(sign);
    exponent = (0x7FDLL << 52) - exponent;
    i = (int)(mantissa >> 37);
    e = &s_fres[i / 1024];
    integral = (s64)sign | exponent;
    integral |= (s64)(e->base - (e->dec * (i % 1024) + 1) / 2) << 29;
    return cx_u2d((u64)integral);
}

void cx_fp_update_summary(u32 *fpscr)
{
    u32 f = *fpscr;
    f = (f & CX_FPSCR_VX_ANY) ? (f | CX_FPSCR_VX) : (f & ~CX_FPSCR_VX);
    f = ((f >> 22) & (f & CX_FPSCR_ANY_E)) ? (f | CX_FPSCR_FEX) : (f & ~CX_FPSCR_FEX);
    *fpscr = f;
}

void cx_fp_set_exception(u32 *fpscr, u32 mask)
{
    if ((*fpscr & mask) != mask) *fpscr |= CX_FPSCR_FX;
    *fpscr |= mask;
    cx_fp_update_summary(fpscr);
}

static CxFpResult result(double v)
{
    CxFpResult r;
    r.value = v;
    r.exception = 0;
    return r;
}

static void raise(u32 *fpscr, CxFpResult *r, u32 flag)
{
    r->exception = flag;
    cx_fp_set_exception(fpscr, flag);
}

static int nan_operand(u32 *fpscr, CxFpResult *r, double a, double b)
{
    if (cx_issnan(a) || cx_issnan(b)) raise(fpscr, r, CX_FPSCR_VXSNAN);
    cx_fp_clear_fifr(fpscr);
    if (cx_isnan(a))
    {
        r->value = cx_make_quiet(a);
        return 1;
    }
    if (cx_isnan(b))
    {
        r->value = cx_make_quiet(b);
        return 1;
    }
    return 0;
}

static int single_tie(u64 bits)
{
    u32 exp = (u32)((bits >> 52) & 0x7FF), drop;
    u64 sig = (bits & CX_DOUBLE_FRAC) | (1ull << 52);
    if (exp == 0 || exp == 0x7FF) return 0;
    drop = exp >= 897 ? 29 : 926 - exp;
    if (drop > 53) return 0;
    return (sig & ((1ull << drop) - 1)) == 1ull << (drop - 1);
}

static double single_once(double v, double err)
{
    u64 bits = cx_d2u(v);
    if (single_tie(bits) && err != 0.0 && !cx_isnan(err))
        return (err > 0.0) == (v > 0.0) ? cx_u2d(bits + 1) : cx_u2d(bits - 1);
    return v;
}

static double sum_error(double a, double b, double s)
{
    double bb = s - a;
    return (a - (s - bb)) + (b - bb);
}

CxFpResult cx_fp_add_s(u32 *fpscr, double a, double b)
{
    CxFpResult r = cx_fp_add(fpscr, a, b);
    if (!cx_isnan(r.value) && !cx_isinf(r.value)) r.value = single_once(r.value, sum_error(a, b, r.value));
    return r;
}

CxFpResult cx_fp_sub_s(u32 *fpscr, double a, double b)
{
    CxFpResult r = cx_fp_sub(fpscr, a, b);
    if (!cx_isnan(r.value) && !cx_isinf(r.value)) r.value = single_once(r.value, sum_error(a, -b, r.value));
    return r;
}

CxFpResult cx_fp_mul_s(u32 *fpscr, double a, double b)
{
    CxFpResult r = cx_fp_mul(fpscr, a, b);
    if (!cx_isnan(r.value) && !cx_isinf(r.value)) r.value = single_once(r.value, cx_fma(a, b, -r.value));
    return r;
}

CxFpResult cx_fp_div_s(u32 *fpscr, double a, double b)
{
    CxFpResult r = cx_fp_div(fpscr, a, b);
    if (!cx_isnan(r.value) && !cx_isinf(r.value) && r.value != 0.0)
    {
        double rem = cx_fma(-r.value, b, a);
        r.value = single_once(r.value, rem / b);
    }
    return r;
}

CxFpResult cx_fp_add(u32 *fpscr, double a, double b)
{
    CxFpResult r = result(a + b);
    if (cx_isnan(r.value))
    {
        if (nan_operand(fpscr, &r, a, b)) return r;
        raise(fpscr, &r, CX_FPSCR_VXISI);
        r.value = cx_u2d(CX_PPC_NAN_BITS);
        return r;
    }
    if (cx_isinf(a) || cx_isinf(b)) cx_fp_clear_fifr(fpscr);
    return r;
}

CxFpResult cx_fp_sub(u32 *fpscr, double a, double b)
{
    CxFpResult r = result(a - b);
    if (cx_isnan(r.value))
    {
        if (nan_operand(fpscr, &r, a, b)) return r;
        raise(fpscr, &r, CX_FPSCR_VXISI);
        r.value = cx_u2d(CX_PPC_NAN_BITS);
        return r;
    }
    if (cx_isinf(a) || cx_isinf(b)) cx_fp_clear_fifr(fpscr);
    return r;
}

CxFpResult cx_fp_mul(u32 *fpscr, double a, double b)
{
    CxFpResult r = result(a * b);
    if (cx_isnan(r.value))
    {
        if (nan_operand(fpscr, &r, a, b)) return r;
        r.value = cx_u2d(CX_PPC_NAN_BITS);
        raise(fpscr, &r, CX_FPSCR_VXIMZ);
    }
    return r;
}

CxFpResult cx_fp_div(u32 *fpscr, double a, double b)
{
    CxFpResult r = result(a / b);
    if (cx_isinf(r.value))
    {
        if (b == 0.0 && !cx_isinf(a)) raise(fpscr, &r, CX_FPSCR_ZX);
    }
    else if (cx_isnan(r.value))
    {
        if (nan_operand(fpscr, &r, a, b)) return r;
        if (b == 0.0) raise(fpscr, &r, CX_FPSCR_VXZDZ);
        else if (cx_isinf(a) && cx_isinf(b)) raise(fpscr, &r, CX_FPSCR_VXIDI);
        r.value = cx_u2d(CX_PPC_NAN_BITS);
    }
    return r;
}

CxFpResult cx_fp_madd(u32 *fpscr, double a, double c, double b, int sub, int single)
{
    CxFpResult r;
    double bs = sub ? -b : b;
    r.exception = 0;
    if (!single)
        r.value = cx_fma(a, c, bs);
    else
    {
        double cr = single == 2 ? cx_force25_fast(c) : cx_force25(c);
        u64 bits;
        r.value = cx_fma(a, cr, bs);
        bits = cx_d2u(r.value);
        if (single_tie(bits))
        {
            double aPrime = bs - r.value;
            double bPrime = r.value + aPrime;
            double deltaA = cx_fma(a, cr, aPrime);
            double deltaB = bs - bPrime;
            double error = deltaA + deltaB;
            if (error == 0.0 && aPrime == 0.0 && deltaB == 0.0 && a != 0.0 && cr != 0.0 && !cx_isnan(a * cr))
                error = ((cx_d2u(a) ^ cx_d2u(cr)) & CX_DOUBLE_SIGN) ? -1.0 : 1.0;
            if (error != 0.0)
            {
                if ((error > 0.0) == (r.value > 0.0)) r.value = cx_u2d(bits + 1);
                else r.value = cx_u2d(bits - 1);
            }
        }
    }
    if (cx_isnan(r.value))
    {
        if (cx_issnan(a) || cx_issnan(b) || cx_issnan(c)) raise(fpscr, &r, CX_FPSCR_VXSNAN);
        cx_fp_clear_fifr(fpscr);
        if (cx_isnan(a)) { r.value = cx_make_quiet(a); return r; }
        if (cx_isnan(b)) { r.value = cx_make_quiet(b); return r; }
        if (cx_isnan(c)) { r.value = cx_make_quiet(c); return r; }
        raise(fpscr, &r, cx_isnan(a * c) ? CX_FPSCR_VXIMZ : CX_FPSCR_VXISI);
        r.value = cx_u2d(CX_PPC_NAN_BITS);
        return r;
    }
    if (cx_isinf(a) || cx_isinf(b) || cx_isinf(c)) cx_fp_clear_fifr(fpscr);
    return r;
}
