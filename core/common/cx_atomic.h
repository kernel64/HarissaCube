// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#ifndef CX_ATOMIC_H
#define CX_ATOMIC_H

#if defined(_XBOX)
#include <ppcintrinsics.h>
#define cx_lwsync() __lwsync()
#define cx_sync() __sync()
#elif defined(_MSC_VER)
#include <intrin.h>
#define cx_lwsync() _ReadWriteBarrier()
#define cx_sync() _mm_mfence()
#else
#define cx_lwsync() __sync_synchronize()
#define cx_sync() __sync_synchronize()
#endif

#if defined(_XBOX)
#define cx_zero_line128(p) __dcbz128(0, (void *)(p))
#else
#include <string.h>
#define cx_zero_line128(p) memset((void *)(p), 0, 128)
#endif

#endif
