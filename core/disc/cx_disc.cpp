// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_disc_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../common/cx_endian.h"
#if defined(_XBOX)
#include <ppcintrinsics.h>
#endif

void cx_disc_set_error(char *err, size_t errSize, const char *msg)
{
    if (!err || !errSize) return;
    strncpy(err, msg, errSize - 1);
    err[errSize - 1] = 0;
}

CxDisc::~CxDisc()
{
    cx_wii_crypt_free(crypt);
}

int CxDisc::ReadWii(u64 partDataOffset, u64 offset, u8 *out, u32 len)
{
    return cx_wii_crypt_read(this, partDataOffset, offset, out, len);
}

CxBlockCache::CxBlockCache() : clock(0), blockSize(0)
{
    int i;
    for (i = 0; i < SLOTS; i++)
    {
        data[i] = NULL;
        key[i] = ~(u64)0;
        used[i] = 0;
    }
}

CxBlockCache::~CxBlockCache()
{
    int i;
    for (i = 0; i < SLOTS; i++) free(data[i]);
}

int CxBlockCache::Init(u32 size)
{
    int i;
    blockSize = size;
    for (i = 0; i < SLOTS; i++)
    {
        data[i] = (u8 *)malloc(size);
        if (!data[i]) return -1;
    }
    return 0;
}

u8 *CxBlockCache::Find(u64 k)
{
    int i;
    for (i = 0; i < SLOTS; i++)
        if (key[i] == k)
        {
            used[i] = ++clock;
            return data[i];
        }
    return NULL;
}

u8 *CxBlockCache::Claim(u64 k)
{
    int i, best = 0;
    for (i = 1; i < SLOTS; i++)
        if (used[i] < used[best]) best = i;
    key[best] = k;
    used[best] = ++clock;
    return data[best];
}

void CxBlockCache::Drop(u64 k)
{
    int i;
    for (i = 0; i < SLOTS; i++)
        if (key[i] == k)
        {
            key[i] = ~(u64)0;
            used[i] = 0;
        }
}

struct CxIso : CxDisc
{
    int Read(u64 offset, u8 *out, u32 len) { return cx_file_read(file, offset, out, len); }
};

struct CxCiso : CxDisc
{
    enum { HEADER = 0x8000, MAP = 0x8000 - 8 };
    u32 blockSize;
    u16 map[MAP];

    int Read(u64 offset, u8 *out, u32 len)
    {
        while (len)
        {
            u64 block = offset / blockSize;
            u32 in = (u32)(offset % blockSize);
            u32 n = blockSize - in < len ? blockSize - in : len;
            if (block < MAP && map[block] != 0xFFFF)
            {
                if (cx_file_read(file, HEADER + (u64)map[block] * blockSize + in, out, n)) return -1;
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

static CxDisc *ciso_open(CxFile *file, char *err, size_t errSize)
{
    u8 *h = (u8 *)malloc(CxCiso::HEADER);
    CxCiso *d;
    u32 i, count = 0, last = 0;
    if (!h || cx_file_read(file, 0, h, CxCiso::HEADER))
    {
        free(h);
        cx_disc_set_error(err, errSize, "CISO header unreadable");
        return NULL;
    }
    d = new CxCiso();
    d->blockSize = (u32)h[4] | ((u32)h[5] << 8) | ((u32)h[6] << 16) | ((u32)h[7] << 24);
    if (d->blockSize == 0 || d->blockSize > 0x1000000)
    {
        free(h);
        delete d;
        cx_disc_set_error(err, errSize, "CISO block size invalid");
        return NULL;
    }
    for (i = 0; i < CxCiso::MAP; i++)
    {
        d->map[i] = h[8 + i] == 1 ? (u16)count++ : (u16)0xFFFF;
        if (h[8 + i] == 1) last = i + 1;
    }
    free(h);
    if (CxCiso::HEADER + (u64)count * d->blockSize > cx_file_size(file))
    {
        delete d;
        cx_disc_set_error(err, errSize, "CISO file truncated");
        return NULL;
    }
    d->format = CX_DISC_CISO;
    d->file = file;
    d->size = (u64)last * d->blockSize;
    {
        u8 magic[4];
        u64 full = 0x57058000ull;
        if (d->map[0] != 0xFFFF && !cx_file_read(file, CxCiso::HEADER + 0x18, magic, 4) &&
            cx_load_be32(magic) == 0x5D1C9EA3u)
            full = 0x118240000ull;
        if (d->size < full) d->size = full;
    }
    return d;
}

int cx_disc_error_is_cut(const char *err)
{
    return err && (strstr(err, "truncated") || strstr(err, "outside the file") || strstr(err, "incomplete"));
}

CxDisc *cx_disc_open(const char *path, char *err, size_t errSize)
{
    u8 head[0x100];
    u32 headLen;
    CxDisc *d = NULL;
    CxFile *file = cx_file_open(path);
    if (!file)
    {
        cx_disc_set_error(err, errSize, "cannot open the file");
        return NULL;
    }
    headLen = cx_file_size(file) < sizeof(head) ? (u32)cx_file_size(file) : (u32)sizeof(head);
    if (headLen < 0x20 || cx_file_read(file, 0, head, headLen))
    {
        cx_file_close(file);
        cx_disc_set_error(err, errSize, "file too small");
        return NULL;
    }
    if (!memcmp(head, "CISO", 4))
        d = ciso_open(file, err, errSize);
    else if (cx_load_be32(head) == 0x01C00BB1u)
        d = cx_gcz_open(file, head, headLen, err, errSize);
    else if (!memcmp(head, "RVZ\x01", 4))
        d = cx_rvz_open(file, head, headLen, err, errSize);
    else if (!memcmp(head, "WIA\x01", 4))
        d = cx_wia_open(file, head, headLen, err, errSize);
    else if (!memcmp(head, "WBFS", 4))
        d = cx_wbfs_open(file, head, headLen, err, errSize);
    else if (cx_load_be32(head + 0x1C) == 0xC2339F3Du || cx_load_be32(head + 0x18) == 0x5D1C9EA3u)
    {
        d = new CxIso();
        d->format = CX_DISC_ISO;
        d->file = file;
        d->size = cx_file_size(file);
    }
    else
        cx_disc_set_error(err, errSize, "not a GameCube or Wii disc image");
    if (!d)
    {
        cx_file_close(file);
        return NULL;
    }
    if (d->format != CX_DISC_RVZ && d->format != CX_DISC_WIA)
    {
        u8 magic[4];
        if (d->size >= 0x50000 && !d->Read(0x18, magic, 4) && cx_load_be32(magic) == 0x5D1C9EA3u) d->wii = 1;
    }
    if (d->wii)
    {
        u8 flags[2];
        if (!d->Read(0x60, flags, 2))
        {
            d->noHashes = flags[0] != 0;
            d->noCrypt = flags[1] != 0;
        }
    }
    return d;
}

void cx_disc_close(CxDisc *d)
{
    if (!d) return;
    cx_file_close(d->file);
    delete d;
}

int cx_disc_format(const CxDisc *d)
{
    return d->format;
}

const char *cx_disc_format_name(int format)
{
    switch (format)
    {
    case CX_DISC_ISO: return "ISO";
    case CX_DISC_CISO: return "CISO";
    case CX_DISC_GCZ: return "GCZ";
    case CX_DISC_RVZ: return "RVZ";
    case CX_DISC_WBFS: return "WBFS";
    case CX_DISC_WIA: return "WIA";
    }
    return "?";
}

u64 cx_disc_size(const CxDisc *d)
{
    return d->size;
}

u64 g_cxDiscHostTicks, g_cxDiscHostBytes, g_cxDiscHostCalls;
static int s_discDepth;

static u64 host_ticks(void)
{
#if defined(_XBOX)
    return __mftb();
#else
    return 0;
#endif
}

int cx_disc_read(CxDisc *d, u64 offset, void *out, u32 len)
{
    u64 t0;
    int r;
    if (offset > d->size || len > d->size - offset) return -1;
    if (s_discDepth++) { r = d->Read(offset, (u8 *)out, len); s_discDepth--; return r; }
    t0 = host_ticks();
    r = d->Read(offset, (u8 *)out, len);
    g_cxDiscHostTicks += host_ticks() - t0;
    g_cxDiscHostBytes += len;
    g_cxDiscHostCalls++;
    s_discDepth--;
    return r;
}

int cx_disc_is_wii(const CxDisc *d)
{
    return d->wii;
}

static int read_wii(CxDisc *d, u64 partDataOffset, u64 offset, u8 *out, u32 len)
{
    if (d->noHashes)
    {
        u64 at = partDataOffset + offset;
        if (at < offset || at > d->size || len > d->size - at) return -1;
        return d->Read(at, out, len);
    }
    if (d->noCrypt) return cx_wii_crypt_read(d, partDataOffset, offset, out, len);
    return d->ReadWii(partDataOffset, offset, out, len);
}

int cx_disc_wii_no_hashes(const CxDisc *d)
{
    return d->noHashes;
}

int cx_disc_read_wii(CxDisc *d, u64 partDataOffset, u64 offset, void *out, u32 len)
{
    u64 t0;
    int r;
    if (!d->wii || offset + len < offset) return -1;
    if (s_discDepth++) { r = read_wii(d, partDataOffset, offset, (u8 *)out, len); s_discDepth--; return r; }
    t0 = host_ticks();
    r = read_wii(d, partDataOffset, offset, (u8 *)out, len);
    g_cxDiscHostTicks += host_ticks() - t0;
    g_cxDiscHostBytes += len;
    g_cxDiscHostCalls++;
    s_discDepth--;
    return r;
}
