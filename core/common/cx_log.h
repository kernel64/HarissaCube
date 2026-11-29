// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#ifndef CX_LOG_H
#define CX_LOG_H

#include "cx_types.h"

enum CxLogLevel
{
    CX_LOG_ERROR = 0,
    CX_LOG_WARN = 1,
    CX_LOG_INFO = 2,
    CX_LOG_DEBUG = 3
};

typedef void (*CxLogSink)(int level, const char *line);

void cx_log_set_sink(CxLogSink sink);
void cx_log_set_level(int maxLevel);
void cx_log(int level, const char *fmt, ...);

#define CX_ERROR(...) cx_log(CX_LOG_ERROR, __VA_ARGS__)
#define CX_WARN(...)  cx_log(CX_LOG_WARN, __VA_ARGS__)
#define CX_INFO(...)  cx_log(CX_LOG_INFO, __VA_ARGS__)
#define CX_DEBUG(...) cx_log(CX_LOG_DEBUG, __VA_ARGS__)

#endif
