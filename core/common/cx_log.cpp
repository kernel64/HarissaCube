// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_log.h"

#include <stdarg.h>
#include <stdio.h>

static CxLogSink s_sink = 0;
static int s_maxLevel = CX_LOG_INFO;

void cx_log_set_sink(CxLogSink sink) { s_sink = sink; }
void cx_log_set_level(int maxLevel) { s_maxLevel = maxLevel; }

void cx_log(int level, const char *fmt, ...)
{
    char line[1024];
    va_list ap;
    if (!s_sink || level > s_maxLevel)
        return;
    va_start(ap, fmt);
#if defined(_MSC_VER) && _MSC_VER < 1900
    _vsnprintf(line, sizeof(line) - 1, fmt, ap);
#else
    vsnprintf(line, sizeof(line) - 1, fmt, ap);
#endif
    va_end(ap);
    line[sizeof(line) - 1] = 0;
    s_sink(level, line);
}
