// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#ifndef CX_CRC32_H
#define CX_CRC32_H

#include "cx_types.h"

u32 cx_crc32(u32 crc, const u8 *data, size_t size);

#endif
