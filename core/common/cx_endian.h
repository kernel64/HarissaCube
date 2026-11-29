// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#ifndef CX_ENDIAN_H
#define CX_ENDIAN_H

#include <string.h>
#include "cx_types.h"

static CX_INLINE u16 cx_bswap16(u16 v) { return (u16)((v >> 8) | (v << 8)); }
static CX_INLINE u32 cx_bswap32(u32 v)
{
    return (v >> 24) | ((v >> 8) & 0x0000FF00u) | ((v << 8) & 0x00FF0000u) | (v << 24);
}
static CX_INLINE u64 cx_bswap64(u64 v)
{
    return ((u64)cx_bswap32((u32)v) << 32) | cx_bswap32((u32)(v >> 32));
}

static CX_INLINE u16 cx_ref_load_be16(const u8 *p) { return (u16)((p[0] << 8) | p[1]); }
static CX_INLINE u32 cx_ref_load_be32(const u8 *p)
{
    return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | (u32)p[3];
}
static CX_INLINE u64 cx_ref_load_be64(const u8 *p)
{
    return ((u64)cx_ref_load_be32(p) << 32) | cx_ref_load_be32(p + 4);
}
static CX_INLINE void cx_ref_store_be16(u8 *p, u16 v) { p[0] = (u8)(v >> 8); p[1] = (u8)v; }
static CX_INLINE void cx_ref_store_be32(u8 *p, u32 v)
{
    p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v;
}
static CX_INLINE void cx_ref_store_be64(u8 *p, u64 v)
{
    cx_ref_store_be32(p, (u32)(v >> 32));
    cx_ref_store_be32(p + 4, (u32)v);
}

static CX_INLINE u16 cx_load_be16(const u8 *p)
{
    u16 v; memcpy(&v, p, 2);
#if CX_HOST_BIG_ENDIAN
    return v;
#else
    return cx_bswap16(v);
#endif
}
static CX_INLINE u32 cx_load_be32(const u8 *p)
{
    u32 v; memcpy(&v, p, 4);
#if CX_HOST_BIG_ENDIAN
    return v;
#else
    return cx_bswap32(v);
#endif
}
static CX_INLINE u64 cx_load_be64(const u8 *p)
{
    u64 v; memcpy(&v, p, 8);
#if CX_HOST_BIG_ENDIAN
    return v;
#else
    return cx_bswap64(v);
#endif
}
static CX_INLINE void cx_store_be16(u8 *p, u16 v)
{
#if !CX_HOST_BIG_ENDIAN
    v = cx_bswap16(v);
#endif
    memcpy(p, &v, 2);
}
static CX_INLINE void cx_store_be32(u8 *p, u32 v)
{
#if !CX_HOST_BIG_ENDIAN
    v = cx_bswap32(v);
#endif
    memcpy(p, &v, 4);
}
static CX_INLINE void cx_store_be64(u8 *p, u64 v)
{
#if !CX_HOST_BIG_ENDIAN
    v = cx_bswap64(v);
#endif
    memcpy(p, &v, 8);
}

#endif
