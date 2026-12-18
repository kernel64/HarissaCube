// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_disc_internal.h"

#include <stdlib.h>
#include <string.h>

#include "../common/cx_endian.h"

static const u64 WII_DISC_BYTES = 143432ull * 2 * 0x8000;

struct CxWbfs : CxDisc
{
    u32 wbfsShift;
    u64 blocks;
    u16 *wlba;

    CxWbfs() : wbfsShift(0), blocks(0), wlba(NULL) {}
    ~CxWbfs() { free(wlba); }

    int Read(u64 offset, u8 *out, u32 len)
    {
        const u64 bs = 1ull << wbfsShift;
        while (len)
        {
            u64 block = offset >> wbfsShift;
            u64 in = offset & (bs - 1);
            u32 n = bs - in < len ? (u32)(bs - in) : len;
            if (block < blocks && wlba[block])
            {
                if (cx_file_read(file, ((u64)wlba[block] << wbfsShift) + in, out, n)) return -1;
            }
            else
                memset(out, 0, n);
            offset += n;
            out += n;
            len -= n;
        }
        return 0;
    }
};

CxDisc *cx_wbfs_open(CxFile *file, const u8 *head, u32 headLen, char *err, size_t errSize)
{
    CxWbfs *d;
    u32 hdShift, wbfsShift, i;
    u64 hdCount, blocks, last = 0;
    u8 *table;
    if (headLen < 13)
    {
        cx_disc_set_error(err, errSize, "WBFS header truncated");
        return NULL;
    }
    hdCount = cx_load_be32(head + 4);
    hdShift = head[8];
    wbfsShift = head[9];
    if (hdShift < 9 || hdShift > 20 || wbfsShift < 15 || wbfsShift > 30 || head[12] == 0)
    {
        cx_disc_set_error(err, errSize, "WBFS header invalid (or no disc in slot 0)");
        return NULL;
    }
    (void)hdCount;
    blocks = (WII_DISC_BYTES + (1ull << wbfsShift) - 1) >> wbfsShift;
    table = (u8 *)malloc((size_t)blocks * 2);
    d = new CxWbfs();
    d->wlba = (u16 *)malloc((size_t)blocks * 2);
    if (!table || !d->wlba || cx_file_read(file, (1ull << hdShift) + 0x100, table, (u32)blocks * 2))
    {
        free(table);
        delete d;
        cx_disc_set_error(err, errSize, "WBFS disc table unreadable");
        return NULL;
    }
    for (i = 0; i < blocks; i++)
    {
        d->wlba[i] = (u16)((table[i * 2] << 8) | table[i * 2 + 1]);
        if (d->wlba[i]) last = i + 1;
        if (d->wlba[i] && ((u64)d->wlba[i] << wbfsShift) >= cx_file_size(file))
        {
            free(table);
            delete d;
            cx_disc_set_error(err, errSize, "WBFS image incomplete (missing .wbf1/.wbf2 part?)");
            return NULL;
        }
    }
    free(table);
    d->wbfsShift = wbfsShift;
    d->blocks = blocks;
    d->format = CX_DISC_WBFS;
    d->file = file;
    d->size = last << wbfsShift;
    if (d->size < 0x118240000ull) d->size = 0x118240000ull;
    if (d->size > WII_DISC_BYTES) d->size = WII_DISC_BYTES;
    return d;
}
