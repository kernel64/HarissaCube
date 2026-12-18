// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#ifndef CX_GAME_NAMES_H
#define CX_GAME_NAMES_H

#include <stddef.h>

void cx_fatx_name(const char *in, char *out, size_t size, size_t reserve);

void cx_fatx_name_v1(const char *in, char *out, size_t size, size_t reserve);

int cx_name_disc(const char *name, char *stem, size_t stemSize);

#endif
