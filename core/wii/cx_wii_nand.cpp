// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_wii.h"
#include "cx_wii_internal.h"

#include <stdio.h>
#include <string.h>

#include "../common/cx_endian.h"
#include "../common/cx_log.h"
#include "cx_wii_wc24_tables.h"

#if defined(_XBOX)
#include <xtl.h>
#define NAND_WIN32 1
#elif defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#define NAND_WIN32 1
#else
#include <dirent.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#endif

int g_cxWiiWidescreen, g_cxWiiLanguage = 1;
int g_cxWiiE60 = 1;

int cx_wii_nand_host(const char *path, char *out, u32 outSize)
{
    char sep = strchr(g_cxNandRoot, '\\') ? '\\' : '/';
    u32 n, i;
    if (!path || path[0] != '/' || strstr(path, "..")) return -1;
    _snprintf(out, outSize, "%s%s", g_cxNandRoot, path);
    out[outSize - 1] = 0;
    n = (u32)strlen(out);
    for (i = (u32)strlen(g_cxNandRoot); i < n; i++)
        if (out[i] == '/') out[i] = sep;
    return n + 1 < outSize ? 0 : -1;
}

static void make_dir(const char *p)
{
#if NAND_WIN32
    CreateDirectoryA(p, NULL);
#else
    mkdir(p, 0755);
#endif
}

int cx_wii_nand_mkdirs(const char *hostPath)
{
    char p[300];
    u32 i, n;
    strncpy(p, hostPath, sizeof(p) - 1);
    p[sizeof(p) - 1] = 0;
    n = (u32)strlen(p);
    make_dir(g_cxNandRoot);
    for (i = (u32)strlen(g_cxNandRoot) + 1; i < n; i++)
        if (p[i] == '/' || p[i] == '\\')
        {
            char c = p[i];
            p[i] = 0;
            make_dir(p);
            p[i] = c;
        }
    return 0;
}

int cx_wii_nand_kind(const char *host)
{
#if NAND_WIN32
    DWORD a = GetFileAttributesA(host);
    if (a == (DWORD)-1) return CX_NAND_NONE;
    return (a & FILE_ATTRIBUTE_DIRECTORY) ? CX_NAND_DIR : CX_NAND_FILE;
#else
    struct stat st;
    if (stat(host, &st)) return CX_NAND_NONE;
    return S_ISDIR(st.st_mode) ? CX_NAND_DIR : CX_NAND_FILE;
#endif
}

u32 cx_wii_nand_list(const char *host, CxNandEntryFn fn, void *ctx)
{
    char sep = strchr(g_cxNandRoot, '\\') ? '\\' : '/';
    u32 n = 0;
#if NAND_WIN32
    char pat[320];
    WIN32_FIND_DATAA d;
    HANDLE h;
    _snprintf(pat, sizeof(pat), "%s%c*", host, sep);
    pat[sizeof(pat) - 1] = 0;
    h = FindFirstFileA(pat, &d);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do
    {
        if (!strcmp(d.cFileName, ".") || !strcmp(d.cFileName, "..")) continue;
        if (fn) fn(ctx, d.cFileName, (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? 1 : 0, d.nFileSizeLow);
        n++;
    } while (FindNextFileA(h, &d));
    FindClose(h);
#else
    DIR *dir = opendir(host);
    struct dirent *e;
    (void)sep;
    if (!dir) return 0;
    while ((e = readdir(dir)) != NULL)
    {
        char p[320];
        struct stat st;
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        _snprintf(p, sizeof(p), "%s/%s", host, e->d_name);
        p[sizeof(p) - 1] = 0;
        if (stat(p, &st)) continue;
        if (fn) fn(ctx, e->d_name, S_ISDIR(st.st_mode) ? 1 : 0, (u32)st.st_size);
        n++;
    }
    closedir(dir);
#endif
    return n;
}

struct NandTree
{
    const char *host;
    int fail;
};

static void remove_entry(void *ctx, const char *name, int isDir, u32 size)
{
    NandTree *t = (NandTree *)ctx;
    char sep = strchr(g_cxNandRoot, '\\') ? '\\' : '/';
    char p[320];
    (void)isDir;
    (void)size;
    _snprintf(p, sizeof(p), "%s%c%s", t->host, sep, name);
    p[sizeof(p) - 1] = 0;
    if (cx_wii_nand_remove(p)) t->fail = 1;
}

int cx_wii_nand_remove(const char *host)
{
    int k = cx_wii_nand_kind(host);
    if (k == CX_NAND_NONE) return -1;
    if (k == CX_NAND_FILE) return remove(host) ? -1 : 0;
    {
        NandTree t;
        t.host = host;
        t.fail = 0;
        cx_wii_nand_list(host, remove_entry, &t);
#if NAND_WIN32
        if (!RemoveDirectoryA(host)) t.fail = 1;
#else
        if (rmdir(host)) t.fail = 1;
#endif
        return t.fail ? -1 : 0;
    }
}

int cx_wii_nand_put(const char *path, const void *data, u32 size, int keep)
{
    char host[300];
    FILE *f;
    if (cx_wii_nand_host(path, host, sizeof(host))) return -1;
    if (keep && (f = fopen(host, "rb")) != NULL)
    {
        fclose(f);
        return 0;
    }
    cx_wii_nand_mkdirs(host);
    f = fopen(host, "wb");
    if (!f)
    {
        CX_WARN("[nand] cannot write %s", host);
        return -1;
    }
    fwrite(data, 1, size, f);
    fclose(f);
    return 0;
}

enum { SC_BIG = 1, SC_SMALL = 2, SC_BYTE = 3, SC_SHORT = 4, SC_LONG = 5, SC_BOOL = 7 };

struct ScBuilder
{
    u8 buf[0x4000];
    u8 ent[0x3000];
    u32 entLen;
    u16 offs[64];
    u32 count;
};

static void sc_add(ScBuilder *b, int type, const char *name, const u8 *data, u32 len)
{
    u32 nl = (u32)strlen(name), o = b->entLen;
    b->offs[b->count++] = (u16)o;
    b->ent[o++] = (u8)((type << 5) | (nl - 1));
    memcpy(b->ent + o, name, nl);
    o += nl;
    if (type == SC_BIG)
    {
        cx_store_be16(b->ent + o, (u16)(len - 1));
        o += 2;
    }
    else if (type == SC_SMALL)
        b->ent[o++] = (u8)(len - 1);
    if (data) memcpy(b->ent + o, data, len);
    else memset(b->ent + o, 0, len);
    b->entLen = o + len;
}

static void sc_byte(ScBuilder *b, int type, const char *name, u8 v) { sc_add(b, type, name, &v, 1); }

static void sc_long(ScBuilder *b, const char *name, u32 v)
{
    u8 d[4];
    cx_store_be32(d, v);
    sc_add(b, SC_LONG, name, d, 4);
}

static void make_sysconf(u8 *out, int ntsc)
{
    static ScBuilder b;
    static u8 sadr[0x1008];
    u8 nick[22], pc[0x4A], idl[2] = { 0, 1 }, dinf[0x461];
    const char *nm = "harissa";
    u32 i, hdr, len;
    memset(&b, 0, sizeof(b));
    memset(dinf, 0, sizeof(dinf));
    dinf[0] = 4;
    for (i = 0; i < 4; i++)
    {
        static const u8 bd[6] = { 0x00, 0x00, 0x79, 0x19, 0x02, 0x11 };
        u8 *reg = dinf + 1 + i * 70, *act = dinf + 1 + 10 * 70 + i * 70;
        memcpy(reg, bd, 6);
        reg[0] = (u8)i;
        strcpy((char *)reg + 6, "Nintendo RVL-CNT-01");
        memcpy(act, reg, 70);
    }
    sc_add(&b, SC_BIG, "BT.DINF", dinf, sizeof(dinf));
    sc_add(&b, SC_BIG, "BT.CDIF", NULL, 0x205);
    sc_long(&b, "BT.SENS", 3);
    sc_byte(&b, SC_BYTE, "BT.BAR", 1);
    sc_byte(&b, SC_BYTE, "BT.SPKV", 0x58);
    sc_byte(&b, SC_BYTE, "BT.MOT", 1);
    memset(nick, 0, sizeof(nick));
    for (i = 0; nm[i]; i++) nick[2 * i + 1] = (u8)nm[i];
    nick[21] = (u8)strlen(nm);
    sc_add(&b, SC_SMALL, "IPL.NIK", nick, sizeof(nick));
    sc_byte(&b, SC_BYTE, "IPL.LNG", (u8)g_cxWiiLanguage);
    memset(sadr, 0, sizeof(sadr));
    sadr[0] = 0x6C;
    sc_add(&b, SC_BIG, "IPL.SADR", sadr, sizeof(sadr));
    memset(pc, 0, sizeof(pc));
    pc[1] = 0x04;
    pc[2] = 0x14;
    sc_add(&b, SC_SMALL, "IPL.PC", pc, sizeof(pc));
    sc_long(&b, "IPL.CB", 0);
    sc_byte(&b, SC_BYTE, "IPL.AR", g_cxWiiWidescreen ? 1 : 0);
    sc_byte(&b, SC_BYTE, "IPL.SSV", 1);
    sc_byte(&b, SC_BOOL, "IPL.CD", 0);
    sc_byte(&b, SC_BOOL, "IPL.CD2", 0);
    sc_byte(&b, SC_BOOL, "IPL.EULA", 1);
    sc_byte(&b, SC_BYTE, "IPL.UPT", 2);
    sc_byte(&b, SC_BYTE, "IPL.PGS", 0);
    sc_byte(&b, SC_BYTE, "IPL.E60", g_cxWiiE60 && !ntsc ? 1 : 0);
    sc_byte(&b, SC_BYTE, "IPL.DH", 0);
    sc_long(&b, "IPL.INC", 8);
    sc_long(&b, "IPL.FRC", 0x28);
    sc_add(&b, SC_SMALL, "IPL.IDL", idl, 2);
    sc_long(&b, "NET.WCFG", 1);
    sc_long(&b, "NET.CTPC", 0);
    sc_byte(&b, SC_BYTE, "WWW.RST", 0);
    sc_byte(&b, SC_BOOL, "MPLS.MOVIE", 1);
    memset(out, 0, 0x4000);
    memcpy(out, "SCv0", 4);
    cx_store_be16(out + 4, (u16)b.count);
    hdr = 6 + 2 * (b.count + 1);
    for (i = 0; i < b.count; i++) cx_store_be16(out + 6 + 2 * i, (u16)(hdr + b.offs[i]));
    cx_store_be16(out + 6 + 2 * b.count, (u16)(hdr + b.entLen));
    len = b.entLen;
    if (hdr + len > 0x4000 - 4) len = 0x4000 - 4 - hdr;
    memcpy(out + hdr, b.ent, len);
    memcpy(out + 0x4000 - 4, "SCed", 4);
}

void cx_wii_nand_defaults(int ntsc)
{
    static u8 sc[0x4000];
    make_sysconf(sc, ntsc);
    cx_wii_nand_put("/shared2/sys/SYSCONF", sc, sizeof(sc), 0);
    {
        static u8 buf[0x10000];
        u32 k;
        for (k = 0; k < sizeof(s_wc24Files) / sizeof(s_wc24Files[0]); k++)
        {
            const CxWc24File *w = &s_wc24Files[k];
            const u8 *r = w->runs;
            if (w->size > sizeof(buf)) continue;
            memset(buf, 0, w->size);
            for (;;)
            {
                u32 off = cx_load_be32(r), len = ((u32)r[4] << 8) | r[5];
                if (!len) break;
                if (off + len <= w->size) memcpy(buf + off, r + 6, len);
                r += 6 + len;
            }
            cx_wii_nand_put(w->path, buf, w->size, 1);
        }
    }
}
