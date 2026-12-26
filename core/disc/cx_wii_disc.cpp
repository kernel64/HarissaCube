// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_wii_disc.h"
#include "cx_disc_internal.h"

#include <string.h>

#include "../common/cx_endian.h"

int cx_wii_partitions(CxDisc *d, CxWiiPart *out, int max)
{
    u8 groups[32], e[8], hdr[0x2C0];
    int n = 0, g;
    u32 i;
    if (!cx_disc_is_wii(d) || cx_disc_read(d, 0x40000, groups, sizeof(groups))) return -1;
    for (g = 0; g < 4; g++)
    {
        u32 count = cx_load_be32(groups + g * 8);
        u64 table = (u64)cx_load_be32(groups + g * 8 + 4) << 2;
        if (count > 64) return -1;
        for (i = 0; i < count && n < max; i++)
        {
            CxWiiPart *p = &out[n];
            if (cx_disc_read(d, table + i * 8, e, sizeof(e))) return -1;
            memset(p, 0, sizeof(*p));
            p->offset = (u64)cx_load_be32(e) << 2;
            p->type = cx_load_be32(e + 4);
            if (cx_disc_read(d, p->offset, hdr, sizeof(hdr))) return -1;
            memcpy(p->titleId, hdr + 0x1DC, 8);
            p->tmdSize = cx_load_be32(hdr + 0x2A4);
            p->tmdOffset = p->offset + ((u64)cx_load_be32(hdr + 0x2A8) << 2);
            p->dataOffset = p->offset + ((u64)cx_load_be32(hdr + 0x2B8) << 2);
            p->dataSize = (u64)cx_load_be32(hdr + 0x2BC) << 2;
            n++;
        }
    }
    return n;
}

struct CxWiiView : CxDisc
{
    CxDisc *base;
    u64 partData;
    int Read(u64 offset, u8 *out, u32 len) { return cx_disc_read_wii(base, partData, offset, out, len); }
};

CxDisc *cx_wii_open_partition(CxDisc *d, const CxWiiPart *p)
{
    CxWiiView *v;
    u8 probe[4];
    if (!cx_disc_is_wii(d) || !p->dataSize) return NULL;
    if (cx_disc_read_wii(d, p->dataOffset, 0, probe, sizeof(probe))) return NULL;
    v = new CxWiiView();
    v->base = d;
    v->partData = p->dataOffset;
    v->format = cx_disc_format(d);
    v->size = cx_disc_wii_no_hashes(d) ? p->dataSize : p->dataSize / 0x8000 * 0x7C00;
    v->file = NULL;
    return v;
}

int cx_wii_parse_header(const u8 *boot, u32 len, CxWiiHeader *h)
{
    int i;
    memset(h, 0, sizeof(*h));
    if (len < 0x440 || cx_load_be32(boot + 0x18) != 0x5D1C9EA3u) return -1;
    for (i = 0; i < 6; i++) h->id[i] = boot[i] >= 0x20 && boot[i] < 0x7F ? (char)boot[i] : '?';
    h->discNumber = boot[6];
    h->version = boot[7];
    for (i = 0; i < (int)sizeof(h->title) - 1 && boot[0x20 + i]; i++) h->title[i] = (char)boot[0x20 + i];
    while (i > 0 && h->title[i - 1] == ' ') i--;
    h->title[i] = 0;
    h->dolOffset = (u64)cx_load_be32(boot + 0x420) << 2;
    h->fstOffset = (u64)cx_load_be32(boot + 0x424) << 2;
    h->fstSize = (u64)cx_load_be32(boot + 0x428) << 2;
    h->fstMaxSize = (u64)cx_load_be32(boot + 0x42C) << 2;
    return 0;
}

int cx_wii_read_header(CxDisc *part, CxWiiHeader *h)
{
    u8 boot[0x440];
    if (cx_disc_read(part, 0, boot, sizeof(boot))) return -1;
    return cx_wii_parse_header(boot, sizeof(boot), h);
}

int cx_wii_fst_load(CxDisc *part, const CxWiiHeader *h, CxGcFst *fst)
{
    CxGcHeader g;
    memset(&g, 0, sizeof(g));
    memset(fst, 0, sizeof(*fst));
    if (h->fstOffset > 0xFFFFFFFFull || h->fstSize > 0xFFFFFFFFull) return -1;
    g.fstOffset = (u32)h->fstOffset;
    g.fstSize = (u32)h->fstSize;
    return cx_gc_fst_load(part, &g, fst);
}

int cx_wii_fst_entry(const CxGcFst *fst, u32 i, const char **name, u64 *offset, u32 *size, int *isDir)
{
    CxGcFile f;
    if (cx_gc_fst_entry(fst, i, name, &f)) return -1;
    if (isDir) *isDir = f.isDir;
    if (offset) *offset = f.isDir ? f.offset : (u64)f.offset << 2;
    if (size) *size = f.size;
    return 0;
}

int cx_wii_fst_find(const CxGcFst *fst, const char *path, u64 *offset, u32 *size)
{
    CxGcFile f;
    int i = cx_gc_fst_find(fst, path, &f);
    if (i < 0) return -1;
    if (offset) *offset = f.isDir ? f.offset : (u64)f.offset << 2;
    if (size) *size = f.size;
    return i;
}
