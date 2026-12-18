// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_file.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_XBOX)
#include <xtl.h>
#define CX_FILE_WIN32 1
#elif defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#define CX_FILE_WIN32 1
#else
#include <stdio.h>
#include <sys/types.h>
#endif

#if CX_FILE_WIN32

struct CxPart
{
    HANDLE h;
    u64 size;
    u64 pos;
};

static CxPart *part_open(const char *path)
{
    CxPart *f;
    DWORD hi = 0, lo;
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    lo = GetFileSize(h, &hi);
    if (lo == INVALID_FILE_SIZE && GetLastError() != NO_ERROR)
    {
        CloseHandle(h);
        return NULL;
    }
    f = (CxPart *)malloc(sizeof(CxPart));
    if (!f)
    {
        CloseHandle(h);
        return NULL;
    }
    f->h = h;
    f->size = ((u64)hi << 32) | lo;
    f->pos = 0;
    return f;
}

static void part_close(CxPart *f)
{
    if (!f) return;
    CloseHandle(f->h);
    free(f);
}

static int part_read(CxPart *f, u64 offset, void *buf, u32 len)
{
    DWORD got = 0;
    if (offset > f->size || len > f->size - offset) return -1;
    if (offset != f->pos)
    {
        LONG hi = (LONG)(offset >> 32);
        if (SetFilePointer(f->h, (LONG)(u32)offset, &hi, FILE_BEGIN) == INVALID_SET_FILE_POINTER &&
            GetLastError() != NO_ERROR)
        {
            f->pos = ~(u64)0;
            return -1;
        }
    }
    if (!ReadFile(f->h, buf, len, &got, NULL) || got != len)
    {
        f->pos = ~(u64)0;
        return -1;
    }
    f->pos = offset + len;
    return 0;
}

#else

struct CxPart
{
    FILE *fp;
    u64 size;
};

static CxPart *part_open(const char *path)
{
    CxPart *f;
    FILE *fp = fopen(path, "rb");
    if (!fp) return NULL;
    if (fseeko(fp, 0, SEEK_END) != 0)
    {
        fclose(fp);
        return NULL;
    }
    f = (CxPart *)malloc(sizeof(CxPart));
    if (!f)
    {
        fclose(fp);
        return NULL;
    }
    f->fp = fp;
    f->size = (u64)ftello(fp);
    return f;
}

static void part_close(CxPart *f)
{
    if (!f) return;
    fclose(f->fp);
    free(f);
}

static int part_read(CxPart *f, u64 offset, void *buf, u32 len)
{
    if (offset > f->size || len > f->size - offset) return -1;
    if (fseeko(f->fp, (off_t)offset, SEEK_SET) != 0) return -1;
    return fread(buf, 1, len, f->fp) == len ? 0 : -1;
}

#endif

#define CX_FILE_MAX_PARTS 16

struct CxFile
{
    CxPart *part[CX_FILE_MAX_PARTS];
    u64 start[CX_FILE_MAX_PARTS + 1];
    int n;
    u64 size;
};

CxFile *cx_file_open(const char *path)
{
    CxFile *f;
    CxPart *p = part_open(path);
    if (!p) return NULL;
    f = (CxFile *)malloc(sizeof(CxFile));
    if (!f)
    {
        part_close(p);
        return NULL;
    }
    f->part[0] = p;
    f->start[0] = 0;
    f->n = 1;
    f->size = p->size;
    for (;;)
    {
        char name[600];
        size_t len = strlen(path);
        int wbfs = len > 5 && (path[len - 5] == '.') && (path[len - 4] | 0x20) == 'w' && (path[len - 3] | 0x20) == 'b' &&
                   (path[len - 2] | 0x20) == 'f' && (path[len - 1] | 0x20) == 's';
        if (f->n >= CX_FILE_MAX_PARTS || len + 8 > sizeof(name) || (wbfs && f->n > 9)) break;
        memcpy(name, path, len);
        if (wbfs)
        {
            name[len - 1] = (char)('0' + f->n);
            name[len] = 0;
        }
        else
            sprintf(name + len, ".%d", f->n);
        p = part_open(name);
        if (!p) break;
        f->part[f->n] = p;
        f->start[f->n] = f->size;
        f->size += p->size;
        f->n++;
    }
    f->start[f->n] = f->size;
    return f;
}

void cx_file_close(CxFile *f)
{
    int i;
    if (!f) return;
    for (i = 0; i < f->n; i++) part_close(f->part[i]);
    free(f);
}

int cx_file_read(CxFile *f, u64 offset, void *buf, u32 len)
{
    u8 *out = (u8 *)buf;
    int i = 0;
    if (offset > f->size || len > f->size - offset) return -1;
    if (f->n == 1) return part_read(f->part[0], offset, buf, len);
    while (i + 1 < f->n && offset >= f->start[i + 1]) i++;
    while (len)
    {
        u64 room = f->start[i + 1] - offset;
        u32 n = len < room ? len : (u32)room;
        if (part_read(f->part[i], offset - f->start[i], out, n)) return -1;
        out += n;
        offset += n;
        len -= n;
        i++;
    }
    return 0;
}

u64 cx_file_size(const CxFile *f)
{
    return f->size;
}

int cx_file_parts(const CxFile *f)
{
    return f->n;
}
