// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_mem.h"

#include <stdlib.h>

#if defined(_XBOX)
#include <xtl.h>
#include <string.h>

static void *s_physical[16];

static void remember(void *p)
{
    int i;
    for (i = 0; i < 16; i++)
        if (!s_physical[i]) { s_physical[i] = p; return; }
}

void *cx_big_alloc(size_t bytes)
{
    const size_t mb16 = 16u << 20, kb64 = 64u << 10;
    void *p = 0;
    int i;
    for (i = 0; i < 16 && s_physical[i]; i++) {}
    if (i < 16)
    {
        if (bytes >= (8u << 20))
            p = XPhysicalAlloc((bytes + mb16 - 1) & ~(mb16 - 1), MAXULONG_PTR, mb16, PAGE_READWRITE | MEM_16MB_PAGES);
        if (!p) p = XPhysicalAlloc((bytes + kb64 - 1) & ~(kb64 - 1), MAXULONG_PTR, kb64, PAGE_READWRITE | MEM_LARGE_PAGES);
        if (p)
        {
            remember(p);
            return p;
        }
    }
    return malloc(bytes);
}

void cx_big_free(void *p)
{
    int i;
    if (!p) return;
    for (i = 0; i < 16; i++)
        if (s_physical[i] == p)
        {
            s_physical[i] = 0;
            XPhysicalFree(p);
            return;
        }
    free(p);
}

void cx_copy(void *dst, const void *src, size_t n) { XMemCpy(dst, src, n); }

static DWORD s_windowFlags;

u8 *cx_window_reserve(size_t bytes, u32 *pageKb)
{
    static const DWORD flags[2] = { MEM_LARGE_PAGES, 0 };
    int i;
    for (i = 0; i < 2; i++)
    {
        void *p = VirtualAlloc(NULL, bytes, MEM_RESERVE | flags[i], PAGE_READWRITE);
        if (p)
        {
            s_windowFlags = flags[i];
            *pageKb = flags[i] ? 64 : 4;
            return (u8 *)p;
        }
    }
    *pageKb = 0;
    return 0;
}

int cx_window_commit(u8 *at, size_t bytes)
{
    void *p = VirtualAlloc(at, bytes, MEM_COMMIT | s_windowFlags, PAGE_READWRITE);
    if (!p) return -1;
    memset(p, 0, bytes);
    return 0;
}

void cx_window_free(u8 *base, size_t) { VirtualFree(base, 0, MEM_RELEASE); }

#elif defined(_WIN32)

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string.h>

void *cx_big_alloc(size_t bytes) { return malloc(bytes); }
void cx_big_free(void *p) { free(p); }
void cx_copy(void *dst, const void *src, size_t n) { memcpy(dst, src, n); }

u8 *cx_window_reserve(size_t bytes, u32 *pageKb)
{
    void *p = VirtualAlloc(NULL, bytes, MEM_RESERVE, PAGE_READWRITE);
    *pageKb = p ? 4 : 0;
    return (u8 *)p;
}

int cx_window_commit(u8 *at, size_t bytes)
{
    void *p = VirtualAlloc(at, bytes, MEM_COMMIT, PAGE_READWRITE);
    if (!p) return -1;
    memset(p, 0, bytes);
    return 0;
}

void cx_window_free(u8 *base, size_t) { VirtualFree(base, 0, MEM_RELEASE); }

#elif defined(__linux__)

#include <string.h>
#include <sys/mman.h>

void *cx_big_alloc(size_t bytes) { return malloc(bytes); }
void cx_big_free(void *p) { free(p); }
void cx_copy(void *dst, const void *src, size_t n) { memcpy(dst, src, n); }

u8 *cx_window_reserve(size_t bytes, u32 *pageKb)
{
    void *p = mmap(0, bytes, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (p == MAP_FAILED)
    {
        *pageKb = 0;
        return 0;
    }
    *pageKb = 4;
    return (u8 *)p;
}

int cx_window_commit(u8 *at, size_t bytes)
{
    if (mprotect(at, bytes, PROT_READ | PROT_WRITE)) return -1;
    memset(at, 0, bytes);
    return 0;
}

void cx_window_free(u8 *base, size_t bytes) { munmap(base, bytes); }

#else

#include <string.h>

void *cx_big_alloc(size_t bytes) { return malloc(bytes); }
void cx_big_free(void *p) { free(p); }
void cx_copy(void *dst, const void *src, size_t n) { memcpy(dst, src, n); }

u8 *cx_window_reserve(size_t, u32 *pageKb)
{
    *pageKb = 0;
    return 0;
}
int cx_window_commit(u8 *, size_t) { return -1; }
void cx_window_free(u8 *, size_t) {}

#endif

int cx_same_words(const void *a, const void *b, unsigned bytes)
{
    const unsigned *x = (const unsigned *)a, *y = (const unsigned *)b;
    unsigned i, d = 0;
    for (i = 0; i < bytes / 4; i++) d |= x[i] ^ y[i];
    return d == 0;
}
