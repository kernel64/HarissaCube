// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_profile.h"

#include <string.h>

static const CxWaitLoop s_meleeWait[] = {
    { 0x801A4DA8u, { 0x4BE74829u, 0x4BE74AE9u, 0x547B063Fu, 0x4182FFF4u }, 0x804C1F7Bu, 1, 0 },
    { 0 },
};

static const CxWaitLoop s_simpsonsWait[] = {
    { 0x800A9DACu, { 0x4821B69Du, 0x48214111u, 0x81830000u, 0x818C0034u }, 0, 0, 0, 12000, 243000 },
    { 0x80069BF0u, { 0x4825B859u, 0x4828F585u, 0x480C0645u, 0x480C068Du }, 0, 0, 0, 12000, 243000 },
    { 0x800A97F8u, { 0x4821BC51u, 0x4824F97Du, 0x48080A3Du, 0x48080A85u }, 0, 0, 0, 12000, 243000 },
    { 0x800A98ECu, { 0x4821BB5Du, 0x4824F889u, 0x48080949u, 0x48080991u }, 0, 0, 0, 12000, 243000 },
    { 0x800AA064u, { 0x4821B3E5u, 0x4824F111u, 0x480801D1u, 0x48080219u }, 0, 0, 0, 12000, 243000 },
    { 0 },
};

static const CxWaitLoop s_xenobladeWait[] = {
    { 0x8044B6C8u, { 0x83EDBDC8u, 0x4BF1DA65u, 0x801F02A4u, 0x809F02A8u }, 0, 0, 0, 2000, 0 },
    { 0 },
};

static const u32 s_fps30Mkdd[] = { 0x0448C388u, 2, 0 };
static const u32 s_fps30MkddPal[] = { 0x044961C8u, 2, 0 };
static const u32 s_fps30MkwUsa[] = { 0x004250D4u, 2, 0x0029FD69u, 2, 0 };
static const u32 s_fps30MkwJpn[] = { 0x00428DD4u, 2, 0x002A3A69u, 2, 0 };
static const u32 s_fps30MkwKor[] = { 0x00417474u, 2, 0x002920E9u, 2, 0 };
static const u32 s_fps30MkwPal[] = { 0x00429454u, 2, 0x002A40E9u, 2, 0 };

static const CxGameProfile s_profiles[] = {
    { "GALE01", 0, 0, 0, 0, 0, s_meleeWait, 0, 0, 0, 1 },
    { "GFZ", 1, 0, 0 },
    { "GHQE7D", 0, 0, 0, 0, 0, s_simpsonsWait },
    { "GZL", 0, 0, 0, 0, 0, NULL, 0, 1, 1 },
    { "GZ2", 0, 1, 0, 0, 1 },
    { "G8M", 0, 0, 1, 1 },
    { "GXX", 0, 0, 1, 0, 0, NULL, 0, 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 256 },
    { "GFT", 0, 0, 0, 0, 1 },
    { "GPT", 0, 1, 0, 0, 0, NULL, 0, 0, 0, 0, 1, 1 },
    { "SB4", 0, 0, 0, 0, 0, NULL, 1 },
    { "RMG", 0, 0, 0, 0, 0, NULL, 1 },
    { "RZD", 0, 0, 0, 0, 0, NULL, 1 },
    { "SOU", 0, 0, 0, 0, 0, NULL, 1, 0, 0, 0, 0, 0, NULL, 1 },
    { "RZT", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, NULL, 1, 0, 40 },
    { "SF8", 0, 0, 1, 0, 0, NULL, 1, 0, 0, 0, 0, 0, NULL, 0, 2, 0, 300000 },
    { "SX4", 0, 0, 0, 0, 0, s_xenobladeWait, 2, 0, 0, 0, 0, 0, NULL, 0, 0, 40 },
    { "GSW", 0, 1, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 1 },
    { "GM4E01", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, s_fps30Mkdd },
    { "GM4P01", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, s_fps30MkddPal },
    { "RMCE01", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, s_fps30MkwUsa },
    { "RMCJ01", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, s_fps30MkwJpn },
    { "RMCK01", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, s_fps30MkwKor },
    { "RMCP01", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, s_fps30MkwPal },
    { "G4Q", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 1, NULL, 0, 4 },
};

static const CxGameProfile s_default = { "", 0, 0, 0 };

const CxGameProfile *cx_game_profile(const char *gameId)
{
    u32 k;
    for (k = 0; k < sizeof(s_profiles) / sizeof(s_profiles[0]); k++)
        if (!strncmp(gameId, s_profiles[k].id, strlen(s_profiles[k].id))) return &s_profiles[k];
    return &s_default;
}
