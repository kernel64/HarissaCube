// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#ifndef CX_STATE_H
#define CX_STATE_H

struct CxSystem;

int cx_state_save(CxSystem *s, const char *path);
int cx_state_load(CxSystem *s, const char *path);

#endif
