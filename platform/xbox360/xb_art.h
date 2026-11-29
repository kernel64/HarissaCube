// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#ifndef XB_ART_H
#define XB_ART_H

#include "../../core/common/cx_types.h"

#define ART_COVER_W 216
#define ART_COVER_H 302
#define ART_GLOW_W 10
#define ART_GLOW_H 14

struct ArtGame
{
    char key[64];
    char id[8];
};

struct ArtResult
{
    char key[64];
    u8 *cover;
    int w, h;
    u8 *glow;
};

struct ArtStatus
{
    int bulk;
    int done, total;
    int found;
    int offline;
    char busyKey[64];
};

void ArtStart(const char *drive);
void ArtSetNetwork(int allowed);
void ArtPause(int paused);
void ArtWant(const ArtGame *games, int count);
int ArtTake(ArtResult *r);
void ArtResultFree(ArtResult *r);
void ArtForget(const char *key);
void ArtForgetAll(void);
void ArtBulkStart(const ArtGame *games, int count);
void ArtGetStatus(ArtStatus *s);
int ArtTakeNote(int *a, int *b);

#endif
