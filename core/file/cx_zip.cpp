// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_zip.h"

#include <stdlib.h>
#include <string.h>

#include "../../third_party/zlib/zlib.h"

static u32 le16(const u8 *p) { return (u32)p[0] | ((u32)p[1] << 8); }
static u32 le32(const u8 *p) { return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24); }

static u64 le64(const u8 *p) { return (u64)le32(p) | ((u64)le32(p + 4) << 32); }

u32 cx_zip_mem_read(void *user, u64 offset, void *buf, u32 len)
{
    const CxZipMem *m = (const CxZipMem *)user;
    if (offset >= m->size) return 0;
    if (len > m->size - offset) len = (u32)(m->size - offset);
    memcpy(buf, m->data + offset, len);
    return len;
}

static int is_rom_word(const u8 *p)
{
    u32 w = ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3];
    return w == 0x80371240u || w == 0x37804012u || w == 0x40123780u;
}

static int has_rom_extension(const char *name)
{
    const char *dot = strrchr(name, '.');
    static const char *exts[] = { ".z64", ".n64", ".v64", ".rom", ".u64" };
    unsigned i;
    if (!dot) return 0;
    for (i = 0; i < sizeof(exts) / sizeof(exts[0]); i++)
    {
        const char *a = dot, *b = exts[i];
        while (*a && *b && (*a | 0x20) == (*b | 0x20)) { a++; b++; }
        if (!*a && !*b) return 1;
    }
    return 0;
}

static voidpf zalloc_fn(voidpf, uInt items, uInt size) { return malloc((size_t)items * size); }
static void zfree_fn(voidpf, voidpf p) { free(p); }

int cx_zip_extract(const CxZipReader *r, const CxZipEntry *e, u8 *out, u32 len)
{
    u8 lh[30];
    u64 data;
    if (len > e->size) return -1;
    if (r->read(r->user, e->localOffset, lh, 30) != 30 || le32(lh) != 0x04034B50u) return -1;
    data = e->localOffset + 30 + le16(lh + 26) + le16(lh + 28);
    if (e->method == 0)
    {
        if (r->read(r->user, data, out, len) != len) return -1;
    }
    else if (e->method == 8)
    {
        const u32 chunk = 256 * 1024;
        u8 *in = (u8 *)malloc(chunk);
        z_stream z;
        u64 inPos = 0;
        int ret = Z_OK;
        if (!in) return -1;
        memset(&z, 0, sizeof(z));
        z.zalloc = zalloc_fn;
        z.zfree = zfree_fn;
        if (inflateInit2(&z, -MAX_WBITS) != Z_OK) { free(in); return -1; }
        z.next_out = out;
        z.avail_out = len;
        while (z.avail_out > 0 && ret != Z_STREAM_END)
        {
            if (z.avail_in == 0)
            {
                u32 n = e->compSize - inPos < chunk ? (u32)(e->compSize - inPos) : chunk;
                if (n == 0 || r->read(r->user, data + inPos, in, n) != n) break;
                inPos += n;
                z.next_in = in;
                z.avail_in = n;
            }
            ret = inflate(&z, Z_NO_FLUSH);
            if (ret != Z_OK && ret != Z_STREAM_END) break;
        }
        inflateEnd(&z);
        free(in);
        if (z.avail_out != 0) return -1;
    }
    else
        return -1;
    if (len == e->size && crc32(0L, out, len) != e->crc) return -1;
    return 0;
}

static int has_disc_extension(const char *name)
{
    const char *dot = strrchr(name, '.');
    static const char *exts[] = { ".iso", ".gcm", ".rvz", ".ciso", ".gcz", ".wbfs", ".wia" };
    unsigned i;
    if (!dot) return 0;
    for (i = 0; i < sizeof(exts) / sizeof(exts[0]); i++)
    {
        const char *a = dot, *b = exts[i];
        while (*a && *b && (*a | 0x20) == (*b | 0x20)) { a++; b++; }
        if (!*a && !*b) return 1;
    }
    return 0;
}

static int find_entry(const CxZipReader *r, CxZipEntry *e, int disc);

int cx_zip_find_rom(const CxZipReader *r, CxZipEntry *e) { return find_entry(r, e, 0); }
int cx_zip_find_disc(const CxZipReader *r, CxZipEntry *e) { return find_entry(r, e, 1); }

int cx_zip_extract_stream(const CxZipReader *r, const CxZipEntry *e, int (*write)(void *user, const u8 *p, u32 n),
                          int (*progress)(void *user, u64 done, u64 total), void *user)
{
    const u32 chunk = 256 * 1024;
    u8 lh[30], *in, *out;
    u64 data, inPos = 0, done = 0;
    u32 crc = 0;
    int ok = 0;
    if (r->read(r->user, e->localOffset, lh, 30) != 30 || le32(lh) != 0x04034B50u) return -1;
    if (e->method != 0 && e->method != 8) return -1;
    data = e->localOffset + 30 + le16(lh + 26) + le16(lh + 28);
    in = (u8 *)malloc(chunk);
    out = (u8 *)malloc(chunk);
    if (!in || !out)
    {
        free(in);
        free(out);
        return -1;
    }
    if (e->method == 0)
    {
        while (done < e->size)
        {
            u32 n = e->size - done < chunk ? (u32)(e->size - done) : chunk;
            if (r->read(r->user, data + done, out, n) != n || write(user, out, n)) break;
            crc = crc32(crc, out, n);
            done += n;
            if (progress && progress(user, done, e->size)) break;
        }
        ok = done == e->size;
    }
    else
    {
        z_stream z;
        int ret = Z_OK;
        memset(&z, 0, sizeof(z));
        z.zalloc = zalloc_fn;
        z.zfree = zfree_fn;
        if (inflateInit2(&z, -MAX_WBITS) == Z_OK)
        {
            while (ret != Z_STREAM_END)
            {
                u32 n;
                if (z.avail_in == 0)
                {
                    u32 k = e->compSize - inPos < chunk ? (u32)(e->compSize - inPos) : chunk;
                    if (k == 0 || r->read(r->user, data + inPos, in, k) != k) break;
                    inPos += k;
                    z.next_in = in;
                    z.avail_in = k;
                }
                z.next_out = out;
                z.avail_out = chunk;
                ret = inflate(&z, Z_NO_FLUSH);
                if (ret != Z_OK && ret != Z_STREAM_END) break;
                n = chunk - z.avail_out;
                if (n && write(user, out, n)) break;
                crc = crc32(crc, out, n);
                done += n;
                if (progress && progress(user, done, e->size)) break;
            }
            ok = ret == Z_STREAM_END && done == e->size;
            inflateEnd(&z);
        }
    }
    free(in);
    free(out);
    return ok && crc == e->crc ? 0 : -1;
}

static void zip64_fields(const u8 *extra, u32 len, CxZipEntry *c, u32 size32, u32 comp32, u32 off32)
{
    u32 p = 0;
    while (p + 4 <= len)
    {
        u32 id = le16(extra + p), n = le16(extra + p + 2), q = p + 4;
        if (p + 4 + n > len) return;
        if (id == 1)
        {
            if (size32 == 0xFFFFFFFFu && q + 8 <= p + 4 + n) { c->size = le64(extra + q); q += 8; }
            if (comp32 == 0xFFFFFFFFu && q + 8 <= p + 4 + n) { c->compSize = le64(extra + q); q += 8; }
            if (off32 == 0xFFFFFFFFu && q + 8 <= p + 4 + n) { c->localOffset = le64(extra + q); q += 8; }
            return;
        }
        p += 4 + n;
    }
}

static int find_entry(const CxZipReader *r, CxZipEntry *e, int disc)
{
    u8 *tail, *cd;
    u32 tailLen = r->size < 65557 ? (u32)r->size : 65557, i, eocd = 0, found = 0;
    u64 tailOff = r->size - tailLen, count, cdSize, cdOff, pos;
    u32 pass;
    if (r->size < 22) return -1;
    tail = (u8 *)malloc(tailLen);
    if (!tail) return -1;
    if (r->read(r->user, tailOff, tail, tailLen) != tailLen) { free(tail); return -1; }
    for (i = tailLen - 22 + 1; i-- > 0;)
        if (le32(tail + i) == 0x06054B50u) { eocd = i; found = 1; break; }
    if (!found) { free(tail); return -1; }
    count = le16(tail + eocd + 10);
    cdSize = le32(tail + eocd + 12);
    cdOff = le32(tail + eocd + 16);
    if (eocd >= 20 && le32(tail + eocd - 20) == 0x07064B50u)
    {
        u8 z[56];
        u64 at = le64(tail + eocd - 20 + 8);
        if (r->read(r->user, at, z, sizeof(z)) == sizeof(z) && le32(z) == 0x06064B50u)
        {
            count = le64(z + 32);
            cdSize = le64(z + 40);
            cdOff = le64(z + 48);
        }
    }
    free(tail);
    if (cdOff > r->size || cdSize > r->size - cdOff || cdSize > 16u * 1024 * 1024) return -1;
    cd = (u8 *)malloc(cdSize ? (size_t)cdSize : 1);
    if (!cd) return -1;
    if (r->read(r->user, cdOff, cd, (u32)cdSize) != cdSize) { free(cd); return -1; }
    for (pass = 0; pass < 2; pass++)
    {
        pos = 0;
        for (i = 0; i < count && pos + 46 <= cdSize && le32(cd + pos) == 0x02014B50u; i++)
        {
            u32 nameLen = le16(cd + pos + 28), extraLen = le16(cd + pos + 30), commentLen = le16(cd + pos + 32);
            u32 flags = le16(cd + pos + 8);
            CxZipEntry c;
            u8 head[4];
            if (pos + 46 + nameLen + extraLen > cdSize) break;
            memset(&c, 0, sizeof(c));
            memcpy(c.name, cd + pos + 46, nameLen < sizeof(c.name) - 1 ? nameLen : sizeof(c.name) - 1);
            c.method = le16(cd + pos + 10);
            c.crc = le32(cd + pos + 16);
            c.compSize = le32(cd + pos + 20);
            c.size = le32(cd + pos + 24);
            c.localOffset = le32(cd + pos + 42);
            zip64_fields(cd + pos + 46 + nameLen, extraLen, &c, le32(cd + pos + 24), le32(cd + pos + 20), le32(cd + pos + 42));
            pos += 46 + nameLen + extraLen + commentLen;
            if ((flags & 1) || c.size < 0x1000 || (c.method != 0 && c.method != 8)) continue;
            if (disc)
            {
                u8 h[32];
                if (pass == 0 ? has_disc_extension(c.name)
                              : (cx_zip_extract(r, &c, h, 32) == 0 &&
                                 (le32(h + 0x1C) == 0x3D9F33C2u || le32(h + 0x18) == 0xA39E1C5Du)))
                {
                    *e = c;
                    free(cd);
                    return 0;
                }
                continue;
            }
            if (pass == 0 && !has_rom_extension(c.name)) continue;
            if (cx_zip_extract(r, &c, head, 4) == 0 && is_rom_word(head))
            {
                *e = c;
                free(cd);
                return 0;
            }
        }
    }
    free(cd);
    return -1;
}
