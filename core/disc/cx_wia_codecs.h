// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#ifndef CX_WIA_CODECS_H
#define CX_WIA_CODECS_H

#include "../common/cx_types.h"

int cx_bz2_decode(const u8 *in, u32 inSize, u8 *out, u32 cap, u32 *outLen);

struct CxLzma;
CxLzma *cx_lzma_new(void);
void cx_lzma_free(CxLzma *s);
int cx_lzma_init(CxLzma *s, u8 props);
int cx_lzma_begin(CxLzma *s, const u8 *in, u32 inSize);
int cx_lzma_run(CxLzma *s, u8 *out, u32 *pos, u32 end);

int cx_lzma2_decode(const u8 *in, u32 inSize, u8 *out, u32 cap, u32 *outLen);

int cx_purge_decode(const u8 *in, u32 inSize, u8 *out, u32 outSize);

#endif
