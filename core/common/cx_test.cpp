// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_test.h"
#include "cx_log.h"

void cx_test_fail(CxTestContext *ctx, const char *file, int line, const char *expr)
{
    ctx->failures++;
    CX_ERROR("[test] FAIL %s: %s:%d: %s", ctx->current, file, line, expr);
}

void cx_test_fail_u64(CxTestContext *ctx, const char *file, int line, const char *expr, u64 got, u64 expected)
{
    ctx->failures++;
    CX_ERROR("[test] FAIL %s: %s:%d: %s (got %08X%08X, expected %08X%08X)", ctx->current, file, line, expr,
              (u32)(got >> 32), (u32)got, (u32)(expected >> 32), (u32)expected);
}

int cx_run_unit_tests(const CxTestCase *tests, int count, int *checksOut)
{
    CxTestContext ctx;
    int i, failedTests = 0;
    ctx.checks = 0;
    ctx.failures = 0;
    for (i = 0; i < count; i++)
    {
        int before = ctx.failures;
        ctx.current = tests[i].name;
        tests[i].fn(&ctx);
        if (ctx.failures != before)
            failedTests++;
        CX_INFO("[test] %-28s %s", tests[i].name, ctx.failures != before ? "FAIL" : "ok");
    }
    CX_INFO("[test] %d tests, %d checks, %d failed checks, %d failed tests", count, ctx.checks, ctx.failures,
             failedTests);
    if (checksOut)
        *checksOut = ctx.checks;
    return ctx.failures;
}
