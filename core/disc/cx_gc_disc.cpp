// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_gc_disc.h"

#include <stdlib.h>
#include <string.h>

#include "../common/cx_endian.h"

int cx_gc_parse_header(const u8 *boot, u32 len, CxGcHeader *h)
{
    int i;
    memset(h, 0, sizeof(*h));
    if (len < 0x440 || cx_load_be32(boot + 0x1C) != 0xC2339F3Du) return -1;
    for (i = 0; i < 6; i++) h->id[i] = boot[i] >= 0x20 && boot[i] < 0x7F ? (char)boot[i] : '?';
    h->discNumber = boot[6];
    h->version = boot[7];
    for (i = 0; i < (int)sizeof(h->title) - 1 && boot[0x20 + i]; i++) h->title[i] = (char)boot[0x20 + i];
    while (i > 0 && h->title[i - 1] == ' ') i--;
    h->title[i] = 0;
    h->dolOffset = cx_load_be32(boot + 0x420);
    h->fstOffset = cx_load_be32(boot + 0x424);
    h->fstSize = cx_load_be32(boot + 0x428);
    h->fstMaxSize = cx_load_be32(boot + 0x42C);
    return 0;
}

int cx_gc_read_header(CxDisc *d, CxGcHeader *h)
{
    u8 boot[0x440];
    if (cx_disc_read(d, 0, boot, sizeof(boot))) return -1;
    return cx_gc_parse_header(boot, sizeof(boot), h);
}

int cx_gc_fst_load(CxDisc *d, const CxGcHeader *h, CxGcFst *fst)
{
    u32 count;
    memset(fst, 0, sizeof(*fst));
    if (h->fstSize < 12 || h->fstSize > 16u * 1024 * 1024) return -1;
    fst->raw = (u8 *)malloc(h->fstSize + 1);
    if (!fst->raw) return -1;
    if (cx_disc_read(d, h->fstOffset, fst->raw, h->fstSize))
    {
        cx_gc_fst_free(fst);
        return -1;
    }
    fst->raw[h->fstSize] = 0;
    count = cx_load_be32(fst->raw + 8);
    if (!(fst->raw[0] & 1) || count == 0 || count > h->fstSize / 12)
    {
        cx_gc_fst_free(fst);
        return -1;
    }
    fst->size = h->fstSize;
    fst->count = count;
    fst->names = (const char *)fst->raw + count * 12;
    return 0;
}

void cx_gc_fst_free(CxGcFst *fst)
{
    free(fst->raw);
    memset(fst, 0, sizeof(*fst));
}

int cx_gc_files_cut(CxDisc *d, u64 *have, u64 *need)
{
    CxGcHeader h;
    CxGcFst fst;
    u64 size = cx_disc_size(d), end;
    u32 i;
    if (cx_disc_is_wii(d) || cx_gc_read_header(d, &h)) return 0;
    end = (u64)h.fstOffset + h.fstSize;
    if (end <= size && !cx_gc_fst_load(d, &h, &fst))
    {
        for (i = 1; i < fst.count; i++)
        {
            CxGcFile f;
            if (cx_gc_fst_entry(&fst, i, NULL, &f) || f.isDir || !f.size) continue;
            if ((u64)f.offset + f.size > end) end = (u64)f.offset + f.size;
        }
        cx_gc_fst_free(&fst);
    }
    if (have) *have = size;
    if (need) *need = end;
    return end > size;
}

int cx_gc_fst_entry(const CxGcFst *fst, u32 i, const char **name, CxGcFile *out)
{
    const u8 *e;
    u32 nameOff;
    if (i == 0 || i >= fst->count) return -1;
    e = fst->raw + i * 12;
    nameOff = cx_load_be32(e) & 0x00FFFFFFu;
    if ((u32)(fst->names - (const char *)fst->raw) + nameOff >= fst->size) return -1;
    if (name) *name = fst->names + nameOff;
    out->isDir = e[0] != 0;
    out->offset = cx_load_be32(e + 4);
    out->size = cx_load_be32(e + 8);
    return 0;
}

static int name_eq(const char *a, const char *b, size_t blen)
{
    size_t i;
    for (i = 0; i < blen; i++)
    {
        char x = a[i], y = b[i];
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y || !x) return 0;
    }
    return a[blen] == 0;
}

int cx_gc_fst_find(const CxGcFst *fst, const char *path, CxGcFile *out)
{
    u32 i = 1, end = fst->count;
    for (;;)
    {
        const char *slash = strchr(path, '/');
        size_t len = slash ? (size_t)(slash - path) : strlen(path);
        int found = 0;
        while (i < end)
        {
            const char *name;
            CxGcFile f;
            if (cx_gc_fst_entry(fst, i, &name, &f)) return -1;
            if (name_eq(name, path, len))
            {
                if (!slash)
                {
                    *out = f;
                    return (int)i;
                }
                if (!f.isDir || f.size <= i || f.size > end) return -1;
                end = f.size;
                i++;
                found = 1;
                break;
            }
            i = f.isDir ? (f.size > i ? f.size : i + 1) : i + 1;
        }
        if (!found) return -1;
        path = slash + 1;
    }
}

int cx_dol_parse(const u8 *header, u32 fileSize, CxDol *dol)
{
    int i;
    for (i = 0; i < CxDol::SECTIONS; i++)
    {
        dol->offset[i] = cx_load_be32(header + i * 4);
        dol->address[i] = cx_load_be32(header + 0x48 + i * 4);
        dol->size[i] = cx_load_be32(header + 0x90 + i * 4);
        if (!dol->size[i]) continue;
        if (dol->offset[i] < 0x100 || dol->offset[i] > fileSize || dol->size[i] > fileSize - dol->offset[i]) return -1;
        if (dol->address[i] < 0x80000000u || dol->address[i] >= 0x81800000u || dol->size[i] > 0x81800000u - dol->address[i])
            return -1;
    }
    dol->bssAddress = cx_load_be32(header + 0xD8);
    dol->bssSize = cx_load_be32(header + 0xDC);
    dol->entry = cx_load_be32(header + 0xE0);
    return dol->entry >= 0x80000000u && dol->entry < 0x81800000u ? 0 : -1;
}

u32 cx_dol_file_size(const CxDol *dol)
{
    u32 end = 0x100;
    int i;
    for (i = 0; i < CxDol::SECTIONS; i++)
        if (dol->size[i] && dol->offset[i] + dol->size[i] > end) end = dol->offset[i] + dol->size[i];
    return end;
}
