// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#ifndef CX_TEST_H
#define CX_TEST_H

#include "cx_types.h"

struct CxTestContext
{
    int checks;
    int failures;
    const char *current;
};

typedef void (*CxTestFn)(CxTestContext *ctx);

struct CxTestCase
{
    const char *name;
    CxTestFn fn;
};

void cx_test_fail(CxTestContext *ctx, const char *file, int line, const char *expr);
void cx_test_fail_u64(CxTestContext *ctx, const char *file, int line, const char *expr, u64 got, u64 expected);

#define CX_CHECK(ctx, cond) \
    do { (ctx)->checks++; if (!(cond)) cx_test_fail((ctx), __FILE__, __LINE__, #cond); } while (0)

#define CX_CHECK_EQ(ctx, got, expected) \
    do { u64 cx_g_ = (u64)(got), cx_e_ = (u64)(expected); (ctx)->checks++; \
         if (cx_g_ != cx_e_) cx_test_fail_u64((ctx), __FILE__, __LINE__, #got " == " #expected, cx_g_, cx_e_); } while (0)

int cx_run_unit_tests(const CxTestCase *tests, int count, int *checksOut);

#endif
