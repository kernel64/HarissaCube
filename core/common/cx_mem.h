// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#ifndef CX_MEM_H
#define CX_MEM_H

#include "cx_types.h"

void *cx_big_alloc(size_t bytes);
void cx_big_free(void *p);
void cx_copy(void *dst, const void *src, size_t n);

u8 *cx_window_reserve(size_t bytes, u32 *pageKb);
int cx_window_commit(u8 *at, size_t bytes);
void cx_window_free(u8 *base, size_t bytes);

#endif
