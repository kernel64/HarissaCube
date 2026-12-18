// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_disc_internal.h"
#include "cx_lfg.h"
#include "cx_wia_codecs.h"

#include <stdlib.h>
#include <string.h>

#include "../common/cx_endian.h"

#include "../../third_party/zstd/lib/zstd.h"

enum { RVZ_COMP_NONE = 0, RVZ_COMP_PURGE = 1, RVZ_COMP_BZIP2 = 2, RVZ_COMP_LZMA = 3, RVZ_COMP_LZMA2 = 4, RVZ_COMP_ZSTD = 5 };

struct CxRvzRaw
{
    u64 offset, size;
    u32 group, groups;
};

struct CxRvzPart
{
    u8 key[16];
    u32 firstSector[2], sectors[2], group[2], groups[2];
};

struct CxRvzGroup
{
    u64 fileOffset;
    u32 storedSize;
    u32 packedSize;
    int compressed;
};

int cx_rvz_unpack(const u8 *in, u32 inSize, u8 *out, u32 outSize, u64 dataOffset)
{
    u32 i = 0, o = 0;
    CxLfg lfg;
    while (o < outSize)
    {
        u32 size;
        if (inSize - i < 4) return -1;
        size = cx_load_be32(in + i);
        i += 4;
        if (size & 0x80000000u)
        {
            size &= 0x7FFFFFFFu;
            if (inSize - i < CxLfg::SEED_WORDS * 4 || size > outSize - o) return -1;
            lfg.SetSeed(in + i);
            i += CxLfg::SEED_WORDS * 4;
            lfg.Skip((u32)((dataOffset + o) % 0x8000));
            lfg.Get(out + o, size);
        }
        else
        {
            if (size > inSize - i || size > outSize - o) return -1;
            memcpy(out + o, in + i, size);
            i += size;
        }
        o += size;
    }
    return i == inSize ? 0 : -1;
}

struct CxRvz : CxDisc
{
    u8 dhead[0x80];
    int wia;
    u8 comprData[7];
    CxLzma *lzma;
    int compression;
    u32 chunkSize;
    CxRvzRaw *raws;
    u32 numRaws;
    CxRvzGroup *groups;
    u32 numGroups;
    u8 *stored;
    u32 storedCap;
    u8 *unpacked;
    u32 unpackedCap;
    ZSTD_DCtx *zstd;
    CxBlockCache cache;
    CxRvzPart *parts;
    u32 numParts;
    u8 *wbuf;
    u32 wbufCap;

    CxRvz() : wia(0), lzma(NULL), compression(0), chunkSize(0), raws(NULL), numRaws(0), groups(NULL), numGroups(0), stored(NULL),
              storedCap(0), unpacked(NULL), unpackedCap(0), zstd(NULL), parts(NULL), numParts(0), wbuf(NULL), wbufCap(0)
    {
        memset(dhead, 0, sizeof(dhead));
        memset(comprData, 0, sizeof(comprData));
    }
    ~CxRvz()
    {
        cx_lzma_free(lzma);
        free(parts);
        free(wbuf);
        free(raws);
        free(groups);
        free(stored);
        free(unpacked);
        if (zstd) ZSTD_freeDCtx(zstd);
    }

    static int Grow(u8 **buf, u32 *cap, u32 need)
    {
        u8 *p;
        if (need <= *cap) return 0;
        p = (u8 *)realloc(*buf, need);
        if (!p) return -1;
        *buf = p;
        *cap = need;
        return 0;
    }

    int DecompressStream(const u8 *src, u32 srcSize, u8 *out, u32 cap, u32 *got)
    {
        switch (compression)
        {
        case RVZ_COMP_ZSTD:
        {
            size_t n = ZSTD_decompressDCtx(zstd, out, cap, src, srcSize);
            if (ZSTD_isError(n)) return -1;
            *got = (u32)n;
            return 0;
        }
        case RVZ_COMP_BZIP2: return cx_bz2_decode(src, srcSize, out, cap, got);
        case RVZ_COMP_LZMA2: return cx_lzma2_decode(src, srcSize, out, cap, got);
        }
        return -1;
    }

    int LzmaBegin(const u8 *src, u32 srcSize)
    {
        if (!lzma) lzma = cx_lzma_new();
        return lzma && !cx_lzma_init(lzma, comprData[0]) && !cx_lzma_begin(lzma, src, srcSize) ? 0 : -1;
    }

    int LzmaTo(u8 *out, u32 *pos, u32 end)
    {
        int r = cx_lzma_run(lzma, out, pos, end);
        return r == 0 || (r == 1 && *pos == end) ? 0 : -1;
    }

    int Decompress(const u8 *src, u32 srcSize, int isCompressed, u8 *out, u32 outSize)
    {
        u32 got = 0;
        if (!isCompressed || compression == RVZ_COMP_NONE)
        {
            if (srcSize != outSize) return -1;
            memcpy(out, src, srcSize);
            return 0;
        }
        if (compression == RVZ_COMP_PURGE) return cx_purge_decode(src, srcSize, out, outSize);
        if (compression == RVZ_COMP_LZMA) return LzmaBegin(src, srcSize) || LzmaTo(out, &got, outSize) ? -1 : 0;
        return DecompressStream(src, srcSize, out, outSize, &got) == 0 && got == outSize ? 0 : -1;
    }

    u8 *ReadTable(u64 offset, u32 storedSize, u32 tableSize)
    {
        u8 *src = (u8 *)malloc(storedSize ? storedSize : 1), *out = (u8 *)malloc(tableSize ? tableSize : 1);
        if (!src || !out || cx_file_read(file, offset, src, storedSize) ||
            Decompress(src, storedSize, 1, out, tableSize))
        {
            free(src);
            free(out);
            return NULL;
        }
        free(src);
        return out;
    }

    int DecodeGroup(u32 g, u64 dataOffset, u8 *out, u32 len)
    {
        const CxRvzGroup *gr = &groups[g];
        if (gr->storedSize == 0)
        {
            memset(out, 0, len);
            return 0;
        }
        if (Grow(&stored, &storedCap, gr->storedSize) || cx_file_read(file, gr->fileOffset, stored, gr->storedSize))
            return -1;
        if (!gr->packedSize) return Decompress(stored, gr->storedSize, gr->compressed, out, len);
        if (Grow(&unpacked, &unpackedCap, gr->packedSize) ||
            Decompress(stored, gr->storedSize, gr->compressed, unpacked, gr->packedSize))
            return -1;
        return cx_rvz_unpack(unpacked, gr->packedSize, out, len, dataOffset);
    }

    static int SkipExceptions(const u8 *data, u32 size, u32 lists, int align, u32 *pos)
    {
        while (lists--)
        {
            u32 n;
            if (size - *pos < 2) return -1;
            n = ((u32)data[*pos] << 8) | data[*pos + 1];
            *pos += 2 + n * 22;
            if (*pos > size) return -1;
        }
        if (align) *pos = (*pos + 3) & ~3u;
        return *pos <= size ? 0 : -1;
    }

    int DecodePartGroup(u32 g, u64 dataOffset, u8 *out, u32 len)
    {
        const CxRvzGroup *gr = &groups[g];
        u32 lists = chunkSize / 0x200000 ? chunkSize / 0x200000 : 1, pos = 0, dataSize;
        const u8 *data;
        if (gr->storedSize == 0)
        {
            memset(out, 0, len);
            return 0;
        }
        if (Grow(&stored, &storedCap, gr->storedSize) || cx_file_read(file, gr->fileOffset, stored, gr->storedSize))
            return -1;
        if (!gr->compressed || compression == RVZ_COMP_NONE || compression == RVZ_COMP_PURGE)
        {
            if (SkipExceptions(stored, gr->storedSize, lists, 1, &pos)) return -1;
            if (gr->compressed && compression == RVZ_COMP_PURGE)
            {
                u32 want = gr->packedSize ? gr->packedSize : len;
                if (gr->packedSize && Grow(&unpacked, &unpackedCap, want)) return -1;
                if (cx_purge_decode(stored + pos, gr->storedSize - pos, gr->packedSize ? unpacked : out, want)) return -1;
                if (!gr->packedSize) return 0;
                data = unpacked;
                dataSize = want;
            }
            else
            {
                data = stored + pos;
                dataSize = gr->storedSize - pos;
            }
        }
        else if (compression == RVZ_COMP_LZMA)
        {
            u32 want = gr->packedSize ? gr->packedSize : len, k, o = 0;
            if (Grow(&wbuf, &wbufCap, lists * (2 + 3328 * 22) + want) || LzmaBegin(stored, gr->storedSize)) return -1;
            for (k = 0; k < lists; k++)
            {
                u32 n;
                if (LzmaTo(wbuf, &o, o + 2)) return -1;
                n = ((u32)wbuf[o - 2] << 8) | wbuf[o - 1];
                if (n > 3328 || LzmaTo(wbuf, &o, o + n * 22)) return -1;
            }
            pos = o;
            if (LzmaTo(wbuf, &o, o + want)) return -1;
            data = wbuf + pos;
            dataSize = want;
        }
        else
        {
            u32 got = 0;
            u32 cap = lists * (2 + 3328 * 22) + (gr->packedSize > len ? gr->packedSize : len);
            if (Grow(&wbuf, &wbufCap, cap)) return -1;
            if (DecompressStream(stored, gr->storedSize, wbuf, cap, &got) || SkipExceptions(wbuf, got, lists, 0, &pos))
                return -1;
            data = wbuf + pos;
            dataSize = got - pos;
        }
        if (gr->packedSize)
        {
            if (dataSize != gr->packedSize) return -1;
            return cx_rvz_unpack(data, dataSize, out, len, dataOffset);
        }
        if (dataSize != len) return -1;
        memcpy(out, data, len);
        return 0;
    }

    int ReadWii(u64 partDataOffset, u64 offset, u8 *out, u32 len)
    {
        const u32 chunkData = chunkSize / 0x8000 * 0x7C00;
        const CxRvzPart *p = NULL;
        u32 i, k;
        for (i = 0; i < numParts; i++)
            if ((u64)parts[i].firstSector[0] * 0x8000 == partDataOffset) p = &parts[i];
        if (!p) return -1;
        while (len)
        {
            int done = 0;
            for (k = 0; k < 2 && !done; k++)
            {
                u64 start = (u64)(p->firstSector[k] - p->firstSector[0]) * 0x7C00, rangeSize = (u64)p->sectors[k] * 0x7C00;
                u64 rel, groupStart;
                u32 gi, groupLen, in, n, key;
                u8 *b;
                if (!p->sectors[k] || offset < start || offset - start >= rangeSize) continue;
                rel = offset - start;
                gi = (u32)(rel / chunkData);
                if (gi >= p->groups[k] || p->group[k] + gi >= numGroups) return -1;
                groupStart = (u64)gi * chunkData;
                groupLen = rangeSize - groupStart < chunkData ? (u32)(rangeSize - groupStart) : chunkData;
                in = (u32)(rel - groupStart);
                n = groupLen - in < len ? groupLen - in : len;
                key = p->group[k] + gi;
                b = cache.Find(key);
                if (!b)
                {
                    b = cache.Claim(key);
                    if (DecodePartGroup(key, groupStart, b, groupLen))
                    {
                        cache.Drop(key);
                        return -1;
                    }
                }
                memcpy(out, b + in, n);
                offset += n;
                out += n;
                len -= n;
                done = 1;
            }
            if (!done) return -1;
        }
        return 0;
    }

    int Read(u64 offset, u8 *out, u32 len)
    {
        if (offset < 0x80)
        {
            u32 n = 0x80 - (u32)offset < len ? 0x80 - (u32)offset : len;
            memcpy(out, dhead + offset, n);
            offset += n;
            out += n;
            len -= n;
        }
        while (len)
        {
            const CxRvzRaw *r = NULL;
            u64 rel, groupStart;
            u32 i, gi, groupLen, in, n;
            u8 *b;
            for (i = 0; i < numRaws; i++)
                if (offset >= raws[i].offset && offset - raws[i].offset < raws[i].size)
                {
                    r = &raws[i];
                    break;
                }
            if (!r) return -1;
            rel = offset - r->offset;
            gi = (u32)(rel / chunkSize);
            if (gi >= r->groups || r->group + gi >= numGroups) return -1;
            groupStart = (u64)gi * chunkSize;
            groupLen = r->size - groupStart < chunkSize ? (u32)(r->size - groupStart) : chunkSize;
            in = (u32)(rel - groupStart);
            n = groupLen - in < len ? groupLen - in : len;
            b = cache.Find(r->group + gi);
            if (!b)
            {
                b = cache.Claim(r->group + gi);
                if (DecodeGroup(r->group + gi, r->offset + groupStart, b, groupLen))
                {
                    cache.Drop(r->group + gi);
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

static CxDisc *rvz_open(CxFile *file, int wia, char *err, size_t errSize)
{
    u8 h[0x48 + 0xDC];
    u32 version, compatible, h2Size, i, rawTableStored, groupTableStored, partSize = 0;
    const u32 es = wia ? 8 : 0x0C;
    u64 rawTableOff, groupTableOff, partOff = 0;
    u8 *t;
    CxRvz *d;
    if (cx_file_read(file, 0, h, sizeof(h)))
    {
        cx_disc_set_error(err, errSize, wia ? "WIA header truncated" : "RVZ header truncated");
        return NULL;
    }
    version = cx_load_be32(h + 4);
    compatible = cx_load_be32(h + 8);
    h2Size = cx_load_be32(h + 0x0C);
    if (compatible > 0x01000000u || version < (wia ? 0x00080000u : 0x00030000u))
    {
        cx_disc_set_error(err, errSize, wia ? "WIA version not supported" : "RVZ version not supported");
        return NULL;
    }
    if (cx_load_be64(h + 0x2C) != cx_file_size(file))
    {
        cx_disc_set_error(err, errSize, wia ? "WIA file truncated" : "RVZ file truncated");
        return NULL;
    }
    if (h2Size < 0xDC - 7)
    {
        cx_disc_set_error(err, errSize, "RVZ/WIA disc header too small");
        return NULL;
    }
    {
        const u8 *h2 = h + 0x48;
        u32 discType = cx_load_be32(h2), comp = cx_load_be32(h2 + 4), chunk = cx_load_be32(h2 + 0x0C);
        if (discType != 1 && discType != 2)
        {
            cx_disc_set_error(err, errSize, "RVZ disc type unknown");
            return NULL;
        }
        if (comp > (u32)(wia ? RVZ_COMP_LZMA2 : RVZ_COMP_ZSTD) || (!wia && comp == RVZ_COMP_PURGE))
        {
            cx_disc_set_error(err, errSize, "RVZ/WIA compression method unknown");
            return NULL;
        }
        if (chunk < 0x8000 || ((chunk & (chunk - 1)) && chunk % 0x200000) || chunk > 0x4000000)
        {
            cx_disc_set_error(err, errSize, "RVZ chunk size invalid");
            return NULL;
        }
        if (discType == 1 && cx_load_be32(h2 + 0x90) != 0)
        {
            cx_disc_set_error(err, errSize, "RVZ GameCube image with partitions");
            return NULL;
        }
        d = new CxRvz();
        d->wia = wia;
        memcpy(d->comprData, h2 + 0xD5, 7);
        d->wii = discType == 2;
        d->numParts = d->wii ? cx_load_be32(h2 + 0x90) : 0;
        partSize = cx_load_be32(h2 + 0x94);
        partOff = cx_load_be64(h2 + 0x98);
        memcpy(d->dhead, h2 + 0x10, 0x80);
        d->compression = (int)comp;
        d->chunkSize = chunk;
        d->numRaws = cx_load_be32(h2 + 0xB4);
        rawTableOff = cx_load_be64(h2 + 0xB8);
        rawTableStored = cx_load_be32(h2 + 0xC0);
        d->numGroups = cx_load_be32(h2 + 0xC4);
        groupTableOff = cx_load_be64(h2 + 0xC8);
        groupTableStored = cx_load_be32(h2 + 0xD0);
    }
    d->file = file;
    d->format = wia ? CX_DISC_WIA : CX_DISC_RVZ;
    d->size = cx_load_be64(h + 0x24);
    if (d->compression == RVZ_COMP_ZSTD) d->zstd = ZSTD_createDCtx();
    if ((d->compression == RVZ_COMP_ZSTD && !d->zstd) || d->numRaws == 0 || d->numRaws > 0x10000 ||
        d->numGroups == 0 || d->numGroups > 0x1000000 || d->cache.Init(d->chunkSize))
    {
        d->file = NULL;
        delete d;
        cx_disc_set_error(err, errSize, "RVZ tables invalid");
        return NULL;
    }

    if (d->numParts)
    {
        u8 *pt;
        u32 j;
        if (d->numParts > 64 || partSize < 16 + 32 || partSize > 0x1000)
        {
            d->file = NULL;
            delete d;
            cx_disc_set_error(err, errSize, "RVZ partition table invalid");
            return NULL;
        }
        pt = (u8 *)malloc(d->numParts * partSize);
        d->parts = (CxRvzPart *)malloc(d->numParts * sizeof(CxRvzPart));
        if (!pt || !d->parts || cx_file_read(file, partOff, pt, d->numParts * partSize))
        {
            free(pt);
            d->file = NULL;
            delete d;
            cx_disc_set_error(err, errSize, "RVZ partition table unreadable");
            return NULL;
        }
        for (i = 0; i < d->numParts; i++)
        {
            const u8 *e = pt + i * partSize;
            memcpy(d->parts[i].key, e, 16);
            for (j = 0; j < 2; j++)
            {
                d->parts[i].firstSector[j] = cx_load_be32(e + 16 + j * 16);
                d->parts[i].sectors[j] = cx_load_be32(e + 20 + j * 16);
                d->parts[i].group[j] = cx_load_be32(e + 24 + j * 16);
                d->parts[i].groups[j] = cx_load_be32(e + 28 + j * 16);
            }
        }
        free(pt);
    }

    t = d->ReadTable(rawTableOff, rawTableStored, d->numRaws * 0x18);
    d->raws = (CxRvzRaw *)malloc(d->numRaws * sizeof(CxRvzRaw));
    if (!t || !d->raws)
    {
        free(t);
        d->file = NULL;
        delete d;
        cx_disc_set_error(err, errSize, "RVZ raw data table unreadable");
        return NULL;
    }
    for (i = 0; i < d->numRaws; i++)
    {
        const u8 *e = t + i * 0x18;
        u64 off = cx_load_be64(e), size = cx_load_be64(e + 8), skipped = off % 0x8000;
        d->raws[i].offset = off - skipped;
        d->raws[i].size = size + skipped;
        d->raws[i].group = cx_load_be32(e + 0x10);
        d->raws[i].groups = cx_load_be32(e + 0x14);
    }
    free(t);

    t = d->ReadTable(groupTableOff, groupTableStored, d->numGroups * es);
    d->groups = (CxRvzGroup *)malloc(d->numGroups * sizeof(CxRvzGroup));
    if (!t || !d->groups)
    {
        free(t);
        d->file = NULL;
        delete d;
        cx_disc_set_error(err, errSize, "RVZ group table unreadable");
        return NULL;
    }
    for (i = 0; i < d->numGroups; i++)
    {
        const u8 *e = t + i * es;
        u32 size = cx_load_be32(e + 4);
        d->groups[i].fileOffset = (u64)cx_load_be32(e) << 2;
        d->groups[i].compressed = wia || (size & 0x80000000u) != 0;
        d->groups[i].storedSize = wia ? size : size & 0x7FFFFFFFu;
        d->groups[i].packedSize = wia ? 0 : cx_load_be32(e + 8);
        if (d->groups[i].fileOffset + d->groups[i].storedSize > cx_file_size(file))
        {
            free(t);
            d->file = NULL;
            delete d;
            cx_disc_set_error(err, errSize, "RVZ group outside the file");
            return NULL;
        }
    }
    free(t);
    return d;
}

CxDisc *cx_rvz_open(CxFile *file, const u8 *head, u32 headLen, char *err, size_t errSize)
{
    (void)head;
    (void)headLen;
    return rvz_open(file, 0, err, errSize);
}

CxDisc *cx_wia_open(CxFile *file, const u8 *head, u32 headLen, char *err, size_t errSize)
{
    (void)head;
    (void)headLen;
    return rvz_open(file, 1, err, errSize);
}
