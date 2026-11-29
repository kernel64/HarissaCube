// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#ifndef XB_SHADER_STORE_H
#define XB_SHADER_STORE_H

#include "../../core/common/cx_types.h"

struct XbShaderStore;

XbShaderStore *xb_ss_create(int async);
extern int g_xbShaderThread;
extern int g_xbShaderThread2;
extern u32 g_xbShaderFlags;
void xb_ss_free(XbShaderStore *ss);
void xb_ss_open(XbShaderStore *ss, const char *path);

u64 xb_ss_key(const char *src, int vs);
int xb_ss_get(XbShaderStore *ss, u64 key, int vs, const char *src, const void **code, u32 *size);

struct XbShaderStats
{
    u32 loaded, compiled, failed, pending;
    u64 tCompile;
};
void xb_ss_stats(XbShaderStore *ss, XbShaderStats *out);

#endif
