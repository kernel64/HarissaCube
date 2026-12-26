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

static const u32 s_fps30MkddAny[] = { 0x443CAE08u, (0x38u << 16) | 2, 0 };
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
static const u32 s_patchMp1[] = { 0x805AAE1Cu, 0x3D0F5C29u, 0x3DCCCCCDu, 0x805AAE1Cu, 0x3D2C0830u, 0x3DCCCCCDu, 0 };

const u32 *g_cxPatches;
int g_cxPatchesOff;
int g_cxPatchSeen;
u32 g_cxDolphinFlags;
const u32 *g_cxDbPatches[4];
u32 g_cxDbPatchCount;

static const u32 s_mhCodeSites[] = { 0x8000DB38, 0 };

static const u32 s_accfSpan[5] = { 0x802AD0ECu, 0x802AD108u, 0, 0x8016C23Cu, 0x8016C240u };
static const u32 s_wwSpan[5] = { 0x80234F34u, 0x80234FB4u, 1, 0x8000B0E0u, 0x8000B748u };
static const u32 s_smg2Draw[] = {
    46,
    0x9421FFF0u, 0x7C0802A6u, 0x90010014u, 0x93E1000Cu, 0x7C7F1B78u, 0x80630024u, 0x48003C89u, 0x807F000Cu,
    0x4801EE81u, 0x807F0020u, 0x48002559u, 0x807F0020u, 0x48002561u, 0x807F0030u, 0x2C030000u, 0x41820014u,
    0x81830000u, 0x818C0018u, 0x7D8903A6u, 0x4E800421u, 0x48022701u, 0x807F0024u, 0x8063013Cu, 0x2C030000u,
    0x41820014u, 0x81830000u, 0x818C0018u, 0x7D8903A6u, 0x4E800421u, 0x807F0014u, 0x480009F9u, 0x807F002Cu,
    0x81830000u, 0x818C0018u, 0x7D8903A6u, 0x4E800421u, 0x806DE944u, 0x81830000u, 0x818C0018u, 0x7D8903A6u,
    0x4E800421u, 0x80010014u, 0x83E1000Cu, 0x7C0803A6u, 0x38210010u, 0x4E800020u,
};
static const u32 s_smg2PrepScene[] = {
    48,
    0x9421FFF0u, 0x7C0802A6u, 0x90010014u, 0x93E1000Cu, 0x93C10008u, 0x7C7E1B78u, 0x4BC050E9u, 0x2C030000u,
    0x41820024u, 0x4800670Du, 0x48009019u, 0x38800033u, 0x480080A1u, 0x480968EDu, 0x2C030000u, 0x41820008u,
    0x480965E1u, 0x3BE00000u, 0x38600034u, 0x48009005u, 0x2C030000u, 0x41820020u, 0x48008FE9u, 0x38800034u,
    0x48008071u, 0x4809D88Du, 0x2C030000u, 0x41820008u, 0x3BE00001u, 0x2C1F0000u, 0x4182001Cu, 0x48008FC5u,
    0x38800034u, 0x4800804Du, 0x4809D809u, 0x48006705u, 0x48000008u, 0x480065FDu, 0x38600013u, 0x48007425u,
    0x7FC3F378u, 0x4800067Du, 0x80010014u, 0x83E1000Cu, 0x83C10008u, 0x7C0803A6u, 0x38210010u, 0x4E800020u,
};
static const u32 s_smg2PrepEntry[] = {
    40,
    0x9421FFF0u, 0x7C0802A6u, 0x90010014u, 0x93E1000Cu, 0x4BC049D1u, 0x2C030000u, 0x41820024u, 0x48006175u,
    0x48008901u, 0x38800033u, 0x48007989u, 0x480961D5u, 0x2C030000u, 0x41820008u, 0x48095F99u, 0x3BE00000u,
    0x38600034u, 0x480088EDu, 0x2C030000u, 0x41820020u, 0x480088D1u, 0x38800034u, 0x48007959u, 0x4809D175u,
    0x2C030000u, 0x41820008u, 0x3BE00001u, 0x2C1F0000u, 0x41820018u, 0x480088ADu, 0x38800034u, 0x48007935u,
    0x4809D111u, 0x48000008u, 0x48006089u, 0x80010014u, 0x83E1000Cu, 0x7C0803A6u, 0x38210010u, 0x4E800020u,
};
static const u32 s_smg2PrepPose[] = {
    40,
    0x9421FFF0u, 0x7C0802A6u, 0x90010014u, 0x93E1000Cu, 0x7C7F1B78u, 0x48000D7Du, 0x7FE3FB78u, 0x38800001u,
    0x480000F1u, 0x807F0018u, 0x2C030000u, 0x41820010u, 0x38000000u, 0x98030088u, 0x98030089u, 0x807F0000u,
    0x2C030000u, 0x41820008u, 0x4BE2DD39u, 0x807F0004u, 0x2C030000u, 0x41820008u, 0x4BE2DD29u, 0x807F0008u,
    0x2C030000u, 0x41820008u, 0x4BE2DD19u, 0x807F000Cu, 0x2C030000u, 0x41820008u, 0x4BE2DD09u, 0x807F0010u,
    0x2C030000u, 0x41820008u, 0x4BE2DCF9u, 0x80010014u, 0x83E1000Cu, 0x7C0803A6u, 0x38210010u, 0x4E800020u,
};
static const u32 s_smg2PrepPanes[] = {
    15,
    0x9421FFF0u, 0x7C0802A6u, 0x90010014u, 0x93E1000Cu, 0x7C7F1B78u, 0x4BBB65EDu, 0x2C030000u, 0x4182000Cu,
    0x807F0014u, 0x480017CDu, 0x80010014u, 0x83E1000Cu, 0x7C0803A6u, 0x38210010u, 0x4E800020u,
};
static const u32 s_smg2PrepParticle[] = {
    31,
    0x9421FFE0u, 0x7C0802A6u, 0x90010024u, 0x39610020u, 0x480F0DA5u, 0x8003000Cu, 0x7C7B1B78u, 0x7C9C2378u,
    0x7CBD2B78u, 0x2C000000u, 0x4182003Cu, 0x88630044u, 0x3BC3FFFFu, 0x57DF103Au, 0x48000024u, 0x80BB000Cu,
    0x7F83E378u, 0x7FA4EB78u, 0x7D85F82Eu, 0x7D8903A6u, 0x4E800421u, 0x3BDEFFFFu, 0x3BFFFFFCu, 0x2C1E0000u,
    0x4080FFDCu, 0x39610020u, 0x480F0D99u, 0x80010024u, 0x7C0803A6u, 0x38210020u, 0x4E800020u,
};
static const u32 s_smg2PrepAt[] = { 0x54, 0x80, 0x5C, 0x1C, 1 };
static const u32 *const s_smg2Prep[6] = { s_smg2PrepScene, s_smg2PrepEntry, s_smg2PrepPose, s_smg2PrepPanes, s_smg2PrepParticle, s_smg2PrepAt };
static const u32 s_smg2Quarters[] = {
    49,
    0x80030030u, 0x2C000000u, 0x40820058u, 0x88030034u, 0x2C000000u, 0x4D820020u, 0x8883001Cu, 0x2C040000u,
    0x4182002Cu, 0x2C040023u, 0x40810010u, 0x3804FFDDu, 0x9803001Cu, 0x4E800020u, 0x38000000u, 0x9803001Cu,
    0x90030020u, 0x98030034u, 0x4E800020u, 0x38000000u, 0x9803001Cu, 0x90030020u, 0x98030034u, 0x4E800020u,
    0x88030034u, 0x2C000000u, 0x4082000Cu, 0x38000001u, 0x98030034u, 0x8083002Cu, 0x80A30020u, 0x38040001u,
    0x7C050000u, 0x40800010u, 0x38050001u, 0x90030020u, 0x4E800020u, 0x8883001Cu, 0x280400FFu, 0x4C800020u,
    0x200400FFu, 0x2C000023u, 0x40800010u, 0x380000FFu, 0x9803001Cu, 0x4E800020u, 0x38040023u, 0x9803001Cu,
    0x4E800020u,
};
static const u32 s_smg2Fill[] = {
    13,
    0x80A4002Cu, 0x38000000u, 0x90040004u, 0x90040008u, 0x90050004u, 0x90050008u, 0x80A30000u, 0x80050000u,
    0x90040004u, 0x80A30000u, 0x38600001u, 0x90850000u, 0x4E800020u,
};
static const u32 s_smg2Page1[] = {
    0xA4u << 16 | 24,
    0x9421FFF0u, 0x7C0802A6u, 0x90010014u, 0x93E1000Cu, 0x7C7F1B78u, 0x4BEEC30Du, 0x2C030000u, 0x41820030u,
    0x4BFF18F1u, 0x4BFEFD0Du, 0x4BF1AFB9u, 0x4BF0AD25u, 0x4BF194D1u, 0x3C808068u, 0x7FE3FB78u, 0x38841170u,
    0x4BEC1FD1u, 0x38000001u, 0x981F00A4u, 0x7FE3FB78u, 0x38800001u, 0x4BEEC28Du, 0x2C030000u, 0x41820024u,
};
static const u32 s_smg2Page2[] = {
    0xA4u << 16 | 24,
    0x9421FFF0u, 0x7C0802A6u, 0x90010014u, 0x93E1000Cu, 0x7C7F1B78u, 0x4BEEC1CDu, 0x2C030000u, 0x41820008u,
    0x4BED68C1u, 0x7FE3FB78u, 0x38800004u, 0x4BEEC175u, 0x2C030000u, 0x41820010u, 0x38000001u, 0x981F00A4u,
    0x4BEDC1A1u, 0x7FE3FB78u, 0x38800005u, 0x4BEEC155u, 0x2C030000u, 0x41820024u, 0x80BF009Cu, 0x7FE3FB78u,
};
static const u32 s_smg2Page3[] = {
    0xA4u << 16 | 24,
    0x9421FFF0u, 0x7C0802A6u, 0x90010014u, 0x93E1000Cu, 0x3FE08068u, 0x3BFF1068u, 0x93C10008u, 0x7C7E1B78u,
    0x4BEEBD81u, 0x2C030000u, 0x418200B0u, 0x4BFF1365u, 0x4BFEF781u, 0x4BF1AA2Du, 0x4BF0A799u, 0x4BF18F45u,
    0x387F0098u, 0x4BF0F7ADu, 0x2C030000u, 0x41820014u, 0x7FC3F378u, 0x389F0140u, 0x4BEC1A39u, 0x48000074u,
};
static const u32 *const s_smg2Fills[5] = { s_smg2Fill, s_smg2Page1, s_smg2Page2, s_smg2Page3, NULL };
static const u32 s_smg1Draw[] = {
    37,
    0x9421FFF0u, 0x7C0802A6u, 0x90010014u, 0x93E1000Cu, 0x7C7F1B78u, 0x80630024u, 0x48003865u, 0x807F000Cu,
    0x4801AAB5u, 0x807F0020u, 0x48001E31u, 0x807F0020u, 0x48001E31u, 0x807F0030u, 0x2C030000u, 0x41820014u,
    0x81830000u, 0x818C0018u, 0x7D8903A6u, 0x4E800421u, 0x807F0014u, 0x480006DDu, 0x807F002Cu, 0x81830000u,
    0x818C0018u, 0x7D8903A6u, 0x4E800421u, 0x806DD7C0u, 0x81830000u, 0x818C0018u, 0x7D8903A6u, 0x4E800421u,
    0x80010014u, 0x83E1000Cu, 0x7C0803A6u, 0x38210010u, 0x4E800020u,
};
static const u32 s_smg1PrepScene[] = {
    38,
    0x9421FFF0u, 0x7C0802A6u, 0x90010014u, 0x93E1000Cu, 0x3BE00000u, 0x93C10008u, 0x7C7E1B78u, 0x480B95E1u,
    0x2C030000u, 0x40820024u, 0x48032909u, 0x2C030000u, 0x40820018u, 0x7FC3F378u, 0x388DCF4Cu, 0x48064139u,
    0x2C030000u, 0x41820008u, 0x3BE00001u, 0x2C1F0000u, 0x4182000Cu, 0x4800552Du, 0x48000008u, 0x4800548Du,
    0x7FC3F378u, 0x388DCF50u, 0x4806410Du, 0x2C030000u, 0x4082000Cu, 0x38600014u, 0x48005F9Du, 0x4800550Du,
    0x80010014u, 0x83E1000Cu, 0x83C10008u, 0x7C0803A6u, 0x38210010u, 0x4E800020u,
};
static const u32 s_smg1PrepEntry[] = {
    16,
    0x9421FFC0u, 0x7C0802A6u, 0x90010044u, 0x38610008u, 0x4BCD27B9u, 0x3C808060u, 0x38610008u, 0x38848B80u,
    0x48172101u, 0x48000AE1u, 0x480835A1u, 0x48000B05u, 0x80010044u, 0x7C0803A6u, 0x38210040u, 0x4E800020u,
};
static const u32 s_smg1PrepPose[] = {
    28,
    0x9421FFF0u, 0x7C0802A6u, 0x90010014u, 0x93E1000Cu, 0x7C7F1B78u, 0x48000991u, 0x7FE3FB78u, 0x38800001u,
    0x48000081u, 0x80010014u, 0x83E1000Cu, 0x7C0803A6u, 0x38210010u, 0x4E800020u, 0x9421FFF0u, 0x7C0802A6u,
    0x90010014u, 0x480006D9u, 0x81830000u, 0x818C001Cu, 0x7D8903A6u, 0x4E800421u, 0x80010014u, 0x7C0803A6u,
    0x38210010u, 0x4E800020u, 0x9421FFF0u, 0x7C0802A6u,
};
static const u32 s_smg1PrepPanes[] = {
    15,
    0x9421FFF0u, 0x7C0802A6u, 0x90010014u, 0x93E1000Cu, 0x7C7F1B78u, 0x48072029u, 0x2C030000u, 0x4182000Cu,
    0x807F000Cu, 0x48000F71u, 0x80010014u, 0x83E1000Cu, 0x7C0803A6u, 0x38210010u, 0x4E800020u,
};
static const u32 s_smg1PrepParticle[] = {
    31,
    0x9421FFE0u, 0x7C0802A6u, 0x90010024u, 0x39610020u, 0x480D3C7Du, 0x8003000Cu, 0x7C7B1B78u, 0x7C9C2378u,
    0x7CBD2B78u, 0x2C000000u, 0x4182003Cu, 0x88630044u, 0x3BC3FFFFu, 0x57DF103Au, 0x48000024u, 0x80BB000Cu,
    0x7F83E378u, 0x7FA4EB78u, 0x7D85F82Eu, 0x7D8903A6u, 0x4E800421u, 0x3BDEFFFFu, 0x3BFFFFFCu, 0x2C1E0000u,
    0x4080FFDCu, 0x39610020u, 0x480D3C71u, 0x80010024u, 0x7C0803A6u, 0x38210020u, 0x4E800020u,
};
static const u32 s_smg1PrepAt[] = { 0x48, 0x78, 0x54, 0x18, 0 };
static const u32 *const s_smg1Prep[6] = { s_smg1PrepScene, s_smg1PrepEntry, s_smg1PrepPose, s_smg1PrepPanes, s_smg1PrepParticle, s_smg1PrepAt };
static const u32 *const s_smg1Fills[2] = { s_smg2Fill, NULL };
static const u32 s_mp9Draw[] = {
    19,
    0x9421FFF0u, 0x7C0802A6u, 0x90010014u, 0x93E1000Cu, 0x3BE00000u, 0x806D8C50u, 0x2C030000u, 0x41820018u,
    0x38630094u, 0x4BF9FEBDu, 0x2C030000u, 0x41820008u, 0x3BE00001u, 0x7FE3FB78u, 0x83E1000Cu, 0x80010014u,
    0x7C0803A6u, 0x38210010u, 0x4E800020u,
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

static const u32 s_tvcWait[] = {
    33,
    0x9421FFF0u, 0x7C0802A6u, 0x90010014u, 0x93E1000Cu, 0x4BFFF68Du, 0x2C030000u, 0x418200B0u, 0x3FE08048u,
    0x3BFF8DF0u, 0x881F0058u, 0x28000001u, 0x40820014u, 0x4BFFF719u, 0x4BFFF9E1u, 0x4BFEBE55u, 0x4800011Cu,
    0x801F0040u, 0x5400103Au, 0x7C7F0214u, 0x80630038u, 0x481140CDu, 0x881F0020u, 0x28000001u, 0x40820014u,
    0x38600000u, 0x48114125u, 0x38000000u, 0x981F0020u, 0x806D9808u, 0x38630001u, 0x4BFFFF11u, 0x2C030000u,
    0x4182000Cu,
};

static const u32 s_patchSonicColors[] = {
    0x800115D8u, 0x807F0008u, 0x48001168u, 0x80012700u, 0x8803000Cu, 0x48331BB1u,
    0x80012704u, 0x2C000000u, 0x80FF0084u, 0x80012708u, 0x40820074u, 0x7C872050u,
    0x8001270Cu, 0x48331BA5u, 0x3CA0000Fu, 0x80012710u, 0x3CA08000u, 0x60A57309u,
    0x80012714u, 0x3C600002u, 0x7C642B96u, 0x80012718u, 0x80C500F8u, 0x38630001u,
    0x8001271Cu, 0x3803E848u, 0x2C030004u, 0x80012720u, 0x80FF0084u, 0x40810008u,
    0x80012724u, 0x38A00000u, 0x38600004u, 0x80012728u, 0x54C3F0BEu, 0x987F000Du,
    0x8001272Cu, 0x7CC30396u, 0x881F000Cu, 0x80012730u, 0x7CE72050u, 0x2C000000u,
    0x80012734u, 0x7CE0FE70u, 0x40820048u, 0x80012738u, 0x54E41838u, 0x907F0008u,
    0x8001273Cu, 0x54031838u, 0x48000040u, 0x80012740u, 0x50E31F7Eu, 0x807F0008u,
    0x80012744u, 0x4835DF69u, 0x881F000Du, 0x80012748u, 0x38A00000u, 0x28000004u,
    0x8001274Cu, 0x38C0411Au, 0x41810010u, 0x80012750u, 0x6C608000u, 0x7C001800u,
    0x80012754u, 0x6CA58000u, 0x40810008u, 0x80012758u, 0x7C662010u, 0x7C030378u,
    0x8001275Cu, 0x7CA50110u, 0x4BFFEE80u,
    0,
};

static const CxGameProfile s_profiles[] = {
    { "SNCE8P", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, NULL, 0, 0, -15, 0, 0, 0, 0, s_patchSonicColors },
    { "STK", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, NULL, 0, 0, s_tvcWait, 0, 0x15C },
    { "GAL", 0, 0, 0, 0, 0, s_meleeWait, 0, 0, 0, 1, 0, 0, NULL, 0, 0, -15 },
    { "S3B", 0, 0, 0, 0, 0, s_batmanWait, 1 },
    { "GRS", 0, 0, 0, 0, 0, s_sc2Wait },
    { "GFZ", 1, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 2 },
    { "GYA", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 1, NULL, 0, 0, -20 },
    { "GUG", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, NULL, 0, 0, -12, 0, 0, 0, 0, s_patchNfsu2 },
    { "GHQ", 0, 0, 0, 0, 0, s_simpsonsWait, 0, 0, 0, 0, 0, 0, NULL, 0, 0, -20 },
    { "GF7", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, NULL, 0, 0, -(CX_SLOWCPU_MOVIE + 20) },
    { "GSA", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, NULL, 0, 0, -20 },
    { "GLZ", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, NULL, 0, 0, -35 },
    { "RUU", 0, 0, 0, 0, 0, NULL, 1, 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, NULL, 0, 0, NULL, 0, 0, s_accfSpan },
    { "GZL", 0, 0, 0, 0, 0, NULL, 0, 1, 1, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, NULL, 0, 0, NULL, 0, 0, s_wwSpan },
    { "GZ2", 0, 1, 0, 0, 1 },
    { "G8M", 0, 0, 1, 1, 0, NULL, 0, 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, 0, NULL, 0, 0, 0, 1, 0, 0, NULL, 0, 4000000 },
    { "GXX", 0, 0, 1, 0, 0, NULL, 0, 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 256 },
    { "GC6", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 256 },
    { "GFT", 0, 0, 0, 0, 1 },
    { "GPT", 0, 1, 0, 0, 0, NULL, 0, 0, 0, 0, 1, 1 },
    { "GTW", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 1, 0, NULL, 0, 0, -20, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, NULL, 0, 0, NULL, 1 },
    { "SB4", 0, 0, 0, 0, 0, NULL, 1, 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, NULL, 0, 0, s_smg2Draw, 0, 0, NULL, s_smg2Quarters, s_smg2Fills, s_smg2Prep },
    { "RMG", 0, 0, 0, 0, 0, NULL, 1, 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, NULL, 0, 0, s_smg1Draw, 0, 0, NULL, NULL, s_smg1Fills, s_smg1Prep },
    { "RZD", 0, 0, 0, 0, 0, NULL, 1 },
    { "SOU", 0, 0, 0, 0, 0, NULL, 1, 0, 0, 0, 0, 0, NULL, 2 },
    { "RZT", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, NULL, 1, 0, 40 },
    { "RML", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, NULL, 0, 2, 0, 8000 },
    { "SSQ", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, NULL, 0, 0, s_mp9Draw },
    { "SF8", 0, 0, 1, 0, 0, NULL, 1, 0, 0, 0, 0, 0, NULL, 0, 2, 0, 300000, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, NULL, 64, 16000000, s_dkcrDraw },
    { "SX3", 0, 0, 0, 0, 0, NULL, 1, 0, 0, 0, 0, 0, NULL, 0, 0, -12, 0, 0, 256, 0, NULL, 0, 0, 0, 0, 1, 1u << 1 },
    { "SX4", 0, 0, 0, 0, 0, s_xenobladeWait, 2, 0, 0, 0, 0, 0, NULL, 0, 0, 40, 2000000 },
    { "GSW", 0, 1, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 3, NULL, 0, 0, -20, 2000000, 1 },
    { "G8S", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 1 },
    { "GM4", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, s_fps30MkddAny },
    { "GM4E01", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, s_fps30Mkdd },
    { "GM4P01", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, s_fps30MkddPal },
    { "RMCE01", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, s_fps30MkwUsa },
    { "RMCJ01", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, s_fps30MkwJpn },
    { "RMCK01", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, s_fps30MkwKor },
    { "RMCP01", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, s_fps30MkwPal },
    { "GK5", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, NULL, 0, 0, -20, 0, 0, 0, 2, NULL, 0, 0, 0, 0, 0, 0, s_mhCodeSites },
    { "GMS", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, 0, NULL, 1, 0, 1u << 8 },
    { "GGS", 0, 0, 1 },
    { "GM8", 0, 0, 1, 0, 0, NULL, 0, 0, 0, 0, 0, 0, NULL, 0, 2, -20, 0, 0, 0, 0, s_patchMp1, 0, 1, 0, 0, 0, 0, NULL, 0, 4000000 },
    { "RSA", 0, 0, 1 },
    { "GED", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 1 },
    { "GEDP01", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, 0, s_patchEdPal },
    { "GEDE01", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, 0, s_patchEdUsa },
    { "GEDJ01", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, 0, s_patchEdJpn },
    { "G4B", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, NULL, 0, 1 },
    { "G4Q", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 1, NULL, 0, 4, -20 },
    { "GWR", 0, 0, 0, 0, 0, NULL, 0, 0, 0, 0, 0, 0, NULL, 0, 0, 0, 2000000 },
};

static const CxGameProfile s_default = { "", 0, 0, 0 };

#define PROFILE_FIELDS(X) \
    X(fprf) X(noFastmem) X(yieldIdle) X(bbox) X(vbRing) X(wait) \
    X(wiiExt) X(searchNone) X(drawSkip) X(polyIC) X(ramXfb) X(vmFastmem) \
    X(fps30) X(wiiMplus) X(peSync) X(slowCpu) X(gpuLatency) X(gpuSnap) \
    X(texFullKb) X(codeCheck) X(patches) X(dspBeside) X(decMerge) X(copyRam) \
    X(vtxParse) X(wiiWide) X(texFullFmt) X(codeSites) X(dlCheck) X(gpuLate) \
    X(drawFn) X(keepPipe) X(drawStep) X(drawSpan) X(drawHold) X(drawFill) X(drawPrep)
#define PROFILE_COUNT(f) + 1
static_assert(sizeof(void *) != 4 || sizeof(CxGameProfile) == 4 * (1 PROFILE_FIELDS(PROFILE_COUNT)), "PROFILE_FIELDS misses a field");

static const char *const s_sameGame[][2] = {
    { "G2N", "GUG" },
};

const char *cx_game_letters(const char *gameId)
{
    u32 k;
    for (k = 0; k < sizeof(s_sameGame) / sizeof(s_sameGame[0]); k++)
        if (!strncmp(gameId, s_sameGame[k][0], 3)) return s_sameGame[k][1];
    return gameId;
}

static int line_matches(const CxGameProfile *p, const char *gameId, size_t len)
{
    return strlen(p->id) == len && !strncmp(len == 3 ? cx_game_letters(gameId) : gameId, p->id, len);
}

const CxGameProfile *cx_game_profile(const char *gameId)
{
    static CxGameProfile s_game;
    static char s_gameId[7];
    CxGameProfile g = s_default;
    size_t len;
    u32 k;
    if (s_game.id && !strncmp(gameId, s_gameId, 6)) return &s_game;
    for (len = 3; len <= 6; len++)
        for (k = 0; k < sizeof(s_profiles) / sizeof(s_profiles[0]); k++)
        {
            const CxGameProfile *p = &s_profiles[k];
            if (!line_matches(p, gameId, len)) continue;
            g.id = p->id;
#define PROFILE_TAKE(f) if (p->f) g.f = p->f;
            PROFILE_FIELDS(PROFILE_TAKE)
#undef PROFILE_TAKE
        }
    strncpy(s_gameId, gameId, 6);
    s_game = g;
    return &s_game;
}

void cx_game_profile_lines(const char *gameId, char *out, u32 size)
{
    u32 k, n = 0, pass, some;
    out[0] = 0;
    for (pass = 0; pass < 2; pass++)
    {
        some = 0;
        for (k = 0; k < sizeof(s_profiles) / sizeof(s_profiles[0]); k++)
        {
            const char *id = s_profiles[k].id;
            size_t len = strlen(id);
            int used = line_matches(&s_profiles[k], gameId, len);
            if (pass ? used || strncmp(cx_game_letters(gameId), id, 3) : !used) continue;
            if (n + len + 20 > size) return;
            if (pass && !some) { strcpy(out + n, n ? "; not used: " : "none; not used: "); n += (u32)strlen(out + n); }
            else if (some) out[n++] = ' ';
            strcpy(out + n, id);
            n += (u32)len;
            some = 1;
        }
    }
    if (!n) strcpy(out, "none");
}
