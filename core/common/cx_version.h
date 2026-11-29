// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#ifndef CX_VERSION_H
#define CX_VERSION_H

#define CX_STRINGIFY2(x) #x
#define CX_STRINGIFY(x) CX_STRINGIFY2(x)

#ifdef CX_VERSION
#define CX_VERSION_STRING CX_STRINGIFY(CX_VERSION)
#else
#define CX_VERSION_STRING "unknown"
#endif

#endif
