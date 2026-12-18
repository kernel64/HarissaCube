// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_disc_internal.h"

#include <stdlib.h>
#include <string.h>

#include "../../third_party/zlib/zlib.h"

static u32 le32(const u8 *p) { return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24); }
static u64 le64(const u8 *p) { return (u64)le32(p) | ((u64)le32(p + 4) << 32); }

static voidpf zalloc_fn(voidpf, uInt items, uInt size) { return malloc((size_t)items * size); }
static void zfree_fn(voidpf, voidpf p) { free(p); }

struct CxGcz : CxDisc
{
    u32 blockSize, numBlocks;
    u64 dataOffset, compressedSize;
    u64 *pointers;
    u32 *hashes;
    u8 *packed;
    CxBlockCache cache;

    CxGcz() : blockSize(0), numBlocks(0), dataOffset(0), compressedSize(0), pointers(NULL), hashes(NULL), packed(NULL) {}
    ~CxGcz()
    {
        free(pointers);
        free(hashes);
        free(packed);
    }

    int Decode(u32 block, u8 *out)
    {
        const u64 stored = (u64)1 << 63;
        u64 start = pointers[block] & ~stored;
        u64 end = block + 1 < numBlocks ? pointers[block + 1] & ~stored : compressedSize;
        u32 n;
        z_stream z;
        int ret;
        if (end < start || end - start > blockSize) return -1;
        n = (u32)(end - start);
        if (cx_file_read(file, dataOffset + start, packed, n)) return -1;
        if (adler32(1, packed, n) != hashes[block]) return -1;
        if (pointers[block] & stored)
        {
            if (n != blockSize) return -1;
            memcpy(out, packed, blockSize);
            return 0;
        }
        memset(&z, 0, sizeof(z));
        z.zalloc = zalloc_fn;
        z.zfree = zfree_fn;
        if (inflateInit(&z) != Z_OK) return -1;
        z.next_in = packed;
        z.avail_in = n;
        z.next_out = out;
        z.avail_out = blockSize;
        ret = inflate(&z, Z_FINISH);
        inflateEnd(&z);
        return ret == Z_STREAM_END && z.avail_out == 0 ? 0 : -1;
    }

    int Read(u64 offset, u8 *out, u32 len)
    {
        while (len)
        {
            u32 block = (u32)(offset / blockSize), in = (u32)(offset % blockSize);
            u32 n = blockSize - in < len ? blockSize - in : len;
            u8 *b = cache.Find(block);
            if (block >= numBlocks) return -1;
            if (!b)
            {
                b = cache.Claim(block);
                if (Decode(block, b))
                {
                    cache.Drop(block);
                    return -1;
                }
            }
            memcpy(out, b + in, n);
            offset += n;
            out += n;
            len -= n;
        }
        return 0;
    }
};

CxDisc *cx_gcz_open(CxFile *file, const u8 *head, u32 headLen, char *err, size_t errSize)
{
    CxGcz *d;
    u8 *tables;
    u64 tableSize, i;
    if (headLen < 32)
    {
        cx_disc_set_error(err, errSize, "GCZ header truncated");
        return NULL;
    }
    d = new CxGcz();
    d->size = le64(head + 16);
    d->compressedSize = le64(head + 8);
    d->blockSize = le32(head + 24);
    d->numBlocks = le32(head + 28);
    tableSize = (u64)d->numBlocks * 12;
    d->dataOffset = 32 + tableSize;
    if (d->blockSize == 0 || d->blockSize > 0x1000000 || d->numBlocks == 0 ||
        (u64)d->numBlocks * d->blockSize < d->size || d->dataOffset + d->compressedSize > cx_file_size(file))
    {
        int cut = d->blockSize && d->blockSize <= 0x1000000 && d->numBlocks && (u64)d->numBlocks * d->blockSize >= d->size;
        delete d;
        cx_disc_set_error(err, errSize, cut ? "GCZ file truncated" : "GCZ header invalid");
        return NULL;
    }
    tables = (u8 *)malloc((size_t)tableSize);
    d->pointers = (u64 *)malloc((size_t)d->numBlocks * 8);
    d->hashes = (u32 *)malloc((size_t)d->numBlocks * 4);
    d->packed = (u8 *)malloc(d->blockSize);
    if (!tables || !d->pointers || !d->hashes || !d->packed || d->cache.Init(d->blockSize) ||
        cx_file_read(file, 32, tables, (u32)tableSize))
    {
        free(tables);
        delete d;
        cx_disc_set_error(err, errSize, "GCZ tables unreadable");
        return NULL;
    }
    for (i = 0; i < d->numBlocks; i++)
    {
        d->pointers[i] = le64(tables + i * 8);
        d->hashes[i] = le32(tables + (u64)d->numBlocks * 8 + i * 4);
    }
    free(tables);
    d->format = CX_DISC_GCZ;
    d->file = file;
    return d;
}
