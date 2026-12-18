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

static const CxWaitLoop s_sc2Wait[] = {
    { 0x8001C0E8u, { 0x4BFF010Du, 0x881D0711u, 0x98010008u, 0x88010008u }, 0x802C9FA1u, 1, 0xFF, 0, 0, 1 },
    { 0 },
};

static const CxWaitLoop s_batmanWait[] = {
    { 0x8029A9ECu, { 0x387D23E8u, 0x48171BA1u, 0x7C0300D0u, 0x7C001B78u }, 0, 0, 0, 2000, 0 },
    { 0 },
};

static const u32 s_fps30Mkdd[] = { 0x0448C388u, 2, 0 };
static const u32 s_fps30MkddPal[] = { 0x044961C8u, 2, 0 };
static const u32 s_fps30MkwUsa[] = { 0x004250D4u, 2, 0x0029FD69u, 2, 0 };
static const u32 s_fps30MkwJpn[] = { 0x00428DD4u, 2, 0x002A3A69u, 2, 0 };
static const u32 s_fps30MkwKor[] = { 0x00417474u, 2, 0x002920E9u, 2, 0 };
static const u32 s_fps30MkwPal[] = { 0x00429454u, 2, 0x002A40E9u, 2, 0 };

static const u32 s_patchEdPal[] = { 0x801E3BC4u, 0x48036E7Du, 0x48036F15u, 0 };
static const u32 s_patchEdUsa[] = { 0x801EF444u, 0x48037155u, 0x480371EDu, 0 };
static const u32 s_patchEdJpn[] = { 0x801E4588u, 0x48036DD9u, 0x48036E71u, 0 };
static const u32 s_patchNfsu2[] = { 0x8046E2B0u, 0x40400000u, 0x41000000u, 0 };
static const u32 s_patchMp1[] = { 0x805AAE1Cu, 0x3D0F5C29u, 0x3DCCCCCDu, 0 };

const u32 *g_cxPatches;
int g_cxPatchesOff;
int g_cxPatchSeen;
u32 g_cxDolphinFlags;
const u32 *g_cxDbPatches[4];
u32 g_cxDbPatchCount;

static const u32 s_mhCodeSites[] = { 0x8000DB38, 0 };

static const u32 s_smg2Draw[] = {
    46,
    0x9421FFF0u, 0x7C0802A6u, 0x90010014u, 0x93E1000Cu, 0x7C7F1B78u, 0x80630024u, 0x48003C89u, 0x807F000Cu,
    0x4801EE81u, 0x807F0020u, 0x48002559u, 0x807F0020u, 0x48002561u, 0x807F0030u, 0x2C030000u, 0x41820014u,
    0x81830000u, 0x818C0018u, 0x7D8903A6u, 0x4E800421u, 0x48022701u, 0x807F0024u, 0x8063013Cu, 0x2C030000u,
    0x41820014u, 0x81830000u, 0x818C0018u, 0x7D8903A6u, 0x4E800421u, 0x807F0014u, 0x480009F9u, 0x807F002Cu,
    0x81830000u, 0x818C0018u, 0x7D8903A6u, 0x4E800421u, 0x806DE944u, 0x81830000u, 0x818C0018u, 0x7D8903A6u,
    0x4E800421u, 0x80010014u, 0x83E1000Cu, 0x7C0803A6u, 0x38210010u, 0x4E800020u,
};
static const u32 s_dkcrDraw[] = {
    48,
    0x9421FFA0u, 0x7C0802A6u, 0x90010064u, 0x39610060u, 0x4816F329u, 0x83230000u, 0x7C781B78u, 0x3BC10030u,
    0x3BA10028u, 0x3B810020u, 0x3B400001u, 0x480000FCu, 0x2C1A0000u, 0x3BE00000u, 0x3B600001u, 0x40820034u,
    0x7F24CB78u, 0x38610030u, 0x4BFFF789u, 0x80610030u, 0x3BE00001u, 0x81830000u, 0x818C0014u, 0x7D8903A6u,
    0x4E800421u, 0x2C030000u, 0x40820008u, 0x3B600000u, 0x2C1F0000u, 0x41820014u, 0x2C1E0000u, 0x4182000Cu,
    0x7FC3F378u, 0x4BFF8B9Du, 0x2C1B0000u, 0x41820034u, 0x7F24CB78u, 0x38610028u, 0x4BFFF739u, 0x80610028u,
    0x81830000u, 0x818C001Cu, 0x7D8903A6u, 0x4E800421u, 0x2C1D0000u, 0x4182000Cu, 0x7FA3EB78u, 0x4BFF8B65u,
};

static const CxGameProfile s_profiles[] = {
    { "GALE01", 0, 0, 0, 0, 0, s_meleeWait, 0, 0, 0, 1 },
    { "S3BPWR", 0, 0, 0, 0, 0, s_batmanWait, 1 },
    { "S3B", 0, 0, 0, 0, 0, NULL, 1 },
    { "GRSPAF", 0, 0, 0, 0, 0, s_sc2Wait },
    { "GFZ", 1, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 2 },
    { "GYAP78", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 1, NULL, 0, 0, -20 },
    { "GUGE69", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, NULL, 0, 0, -12, 0, 0, 0, 0, s_patchNfsu2 },
    { "GHQE7D", 0, 0, 0, 0, 0, s_simpsonsWait, 0, 0, 0, 0, 0, 0, NULL, 0, 0, -20 },
    { "GZL", 0, 0, 0, 0, 0, NULL, 0, 1, 1 },
    { "GZ2", 0, 1, 0, 0, 1 },
    { "G8M", 0, 0, 1, 1, 0, NULL, 0, 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, 0, NULL, 0, 0, 0, 1, 0, 0, NULL, 0, 4000000 },
    { "GXX", 0, 0, 1, 0, 0, NULL, 0, 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 256 },
    { "GC6", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 256 },
    { "GFT", 0, 0, 0, 0, 1 },
    { "GPT", 0, 1, 0, 0, 0, NULL, 0, 0, 0, 0, 1, 1 },
    { "GTW", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 1 },
    { "SB4", 0, 0, 0, 0, 0, NULL, 1, 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, NULL, 0, 0, s_smg2Draw },
    { "RMG", 0, 0, 0, 0, 0, NULL, 1 },
    { "RZD", 0, 0, 0, 0, 0, NULL, 1 },
    { "SOU", 0, 0, 0, 0, 0, NULL, 1, 0, 0, 0, 0, 0, NULL, 1 },
    { "RZT", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, NULL, 1, 0, 40 },
    { "RML", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, NULL, 0, 2, 0, 8000 },
    { "SF8", 0, 0, 1, 0, 0, NULL, 1, 0, 0, 0, 0, 0, NULL, 0, 2, 0, 300000, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, NULL, 64, 16000000, s_dkcrDraw },
    { "SX3", 0, 0, 0, 0, 0, NULL, 1, 0, 0, 0, 0, 0, NULL, 0, 0, -12, 0, 0, 256, 0, NULL, 0, 0, 0, 0, 1, 1u << 1 },
    { "SX4", 0, 0, 0, 0, 0, s_xenobladeWait, 2, 0, 0, 0, 0, 0, NULL, 0, 0, 40, 2000000 },
    { "GSW", 0, 1, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 3, NULL, 0, 0, -20, 2000000, 1 },
    { "G8S", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 1 },
    { "GM4E01", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, s_fps30Mkdd },
    { "GM4P01", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, s_fps30MkddPal },
    { "RMCE01", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, s_fps30MkwUsa },
    { "RMCJ01", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, s_fps30MkwJpn },
    { "RMCK01", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, s_fps30MkwKor },
    { "RMCP01", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, s_fps30MkwPal },
    { "GK5P78", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, NULL, 0, 0, -20, 0, 0, 0, 2, NULL, 0, 0, 0, 0, 0, 0, s_mhCodeSites },
    { "GK5", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, 1 },
    { "GMS", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, 0, NULL, 1, 0, 1u << 8 },
    { "GGS", 0, 0, 1 },
    { "GM8", 0, 0, 1, 0, 0, NULL, 0, 0, 0, 0, 0, 0, NULL, 0, 2, -20, 0, 0, 0, 0, s_patchMp1, 0, 1, 0, 0, 0, 0, NULL, 0, 4000000 },
    { "RSA", 0, 0, 1 },
    { "GEDP01", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 1, 0, 0, s_patchEdPal },
    { "GEDE01", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 1, 0, 0, s_patchEdUsa },
    { "GEDJ01", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 1, 0, 0, s_patchEdJpn },
    { "G4B", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, NULL, 0, 1 },
    { "G4Q", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 1, NULL, 0, 4, -20 },
    { "GWR", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, NULL, 0, 0, 0, 2000000 },
};

static const CxGameProfile s_default = { "", 0, 0, 0 };

const CxGameProfile *cx_game_profile(const char *gameId)
{
    u32 k;
    for (k = 0; k < sizeof(s_profiles) / sizeof(s_profiles[0]); k++)
        if (!strncmp(gameId, s_profiles[k].id, strlen(s_profiles[k].id))) return &s_profiles[k];
    return &s_default;
}
