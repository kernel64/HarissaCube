// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#ifndef CX_ZIP_H
#define CX_ZIP_H

#include "../common/cx_types.h"

struct CxZipReader
{
    void *user;
    u64 size;
    u32 (*read)(void *user, u64 offset, void *buf, u32 len);
};

struct CxZipEntry
{
    char name[256];
    u32 method;
    u64 compSize, size;
    u32 crc;
    u64 localOffset;
};

int cx_zip_find_rom(const CxZipReader *r, CxZipEntry *e);
int cx_zip_find_disc(const CxZipReader *r, CxZipEntry *e);
int cx_zip_extract_stream(const CxZipReader *r, const CxZipEntry *e, int (*write)(void *user, const u8 *p, u32 n),
                          int (*progress)(void *user, u64 done, u64 total), void *user);
int cx_zip_extract(const CxZipReader *r, const CxZipEntry *e, u8 *out, u32 len);

struct CxZipMem { const u8 *data; u32 size; };
u32 cx_zip_mem_read(void *user, u64 offset, void *buf, u32 len);

#endif
