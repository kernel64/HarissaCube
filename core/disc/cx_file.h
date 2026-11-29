// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#ifndef CX_FILE_H
#define CX_FILE_H

#include "../common/cx_types.h"

struct CxFile;

CxFile *cx_file_open(const char *path);
void cx_file_close(CxFile *f);
u64 cx_file_size(const CxFile *f);
int cx_file_read(CxFile *f, u64 offset, void *buf, u32 len);
int cx_file_parts(const CxFile *f);

#endif
