// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#ifndef CX_GC_DISC_H
#define CX_GC_DISC_H

#include "../common/cx_types.h"
#include "cx_disc.h"

struct CxGcHeader
{
    char id[7];
    u8 discNumber;
    u8 version;
    char title[64];
    u32 dolOffset;
    u32 fstOffset, fstSize, fstMaxSize;
};

int cx_gc_parse_header(const u8 *boot, u32 len, CxGcHeader *h);
int cx_gc_read_header(CxDisc *d, CxGcHeader *h);

struct CxGcFst
{
    u8 *raw;
    u32 size;
    u32 count;
    const char *names;
};

struct CxGcFile
{
    u32 offset, size;
    int isDir;
};

int cx_gc_files_cut(CxDisc *d, u64 *have, u64 *need);

int cx_gc_fst_load(CxDisc *d, const CxGcHeader *h, CxGcFst *fst);
void cx_gc_fst_free(CxGcFst *fst);
int cx_gc_fst_find(const CxGcFst *fst, const char *path, CxGcFile *out);
int cx_gc_fst_entry(const CxGcFst *fst, u32 i, const char **name, CxGcFile *out);

struct CxDol
{
    enum { SECTIONS = 18 };
    u32 offset[SECTIONS], address[SECTIONS], size[SECTIONS];
    u32 bssAddress, bssSize, entry;
};

int cx_dol_parse(const u8 *header, u32 fileSize, CxDol *dol);
u32 cx_dol_file_size(const CxDol *dol);

#endif
