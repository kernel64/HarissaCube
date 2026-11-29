// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#ifndef CX_TYPES_H
#define CX_TYPES_H

#include <stddef.h>
#include <stdint.h>

typedef uint8_t  u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int8_t   s8;
typedef int16_t  s16;
typedef int32_t  s32;
typedef int64_t  s64;

#if defined(_XBOX) || defined(__BIG_ENDIAN__) || \
    (defined(__BYTE_ORDER__) && defined(__ORDER_BIG_ENDIAN__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__)
#define CX_HOST_BIG_ENDIAN 1
#else
#define CX_HOST_BIG_ENDIAN 0
#endif

#if defined(_MSC_VER)
#define CX_INLINE __forceinline
#define CX_NOINLINE __declspec(noinline)
#define CX_ALIGN(n) __declspec(align(n))
#else
#define CX_INLINE inline __attribute__((always_inline))
#define CX_NOINLINE __attribute__((noinline))
#define CX_ALIGN(n) __attribute__((aligned(n)))
#endif

#define CX_ARRAY_COUNT(a) (sizeof(a) / sizeof((a)[0]))

int cx_same_words(const void *a, const void *b, unsigned bytes);

#endif
