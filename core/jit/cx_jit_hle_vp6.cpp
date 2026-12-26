// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_jit_internal.h"

#include <string.h>

#include "../common/cx_endian.h"
#include "../common/cx_log.h"
#include "../hw/cx_hw.h"
#if defined(_XBOX)
#include <ppcintrinsics.h>
#include <vectorintrinsics.h>
#else
#include <math.h>
#endif

static const u32 s_wIntra[21] = {
    0x392DA280u, 0x38000008u, 0xE0898000u, 0x7C0903A6u, 0x10842420u, 0xE0055000u, 0xE0255004u, 0xE0455008u,
    0xE065500Cu, 0x38A50010u, 0x1000202Au, 0x1021202Au, 0x1042202Au, 0x1063202Au, 0xF0042000u, 0xF0242002u,
    0xF0442004u, 0xF0642006u, 0x7C843214u, 0x4200FFC8u, 0x4E800020u
};
static const u32 s_wInter[23] = {
    0x38000008u, 0x7C0903A6u, 0xE0052000u, 0xE0252002u, 0xE0452004u, 0xE0652006u, 0x7CA53A14u, 0xE0865000u,
    0xE0A65004u, 0xE0C65008u, 0xE0E6500Cu, 0x38C60010u, 0x1000202Au, 0x1021282Au, 0x1042302Au, 0x1063382Au,
    0xF0042000u, 0xF0242002u, 0xF0442004u, 0xF0642006u, 0x7C843A14u, 0x4200FFB4u, 0x4E800020u
};
static const u32 s_wSum[23] = {
    0x38000008u, 0x7C0903A6u, 0xE0035000u, 0xE0235004u, 0xE0435008u, 0xE063500Cu, 0x38630010u, 0xE0845000u,
    0xE0A45004u, 0xE0C45008u, 0xE0E4500Cu, 0x38840010u, 0x1000202Au, 0x1021282Au, 0x1042302Au, 0x1063382Au,
    0xF0052000u, 0xF0252002u, 0xF0452004u, 0xF0652006u, 0x7CA53214u, 0x4200FFB4u, 0x4E800020u
};
static const u32 s_wIdct[435] = {
    0x9421FF68u, 0xD9C10008u, 0xD9E10010u, 0xDA010018u, 0xDA210020u, 0xDA410028u, 0xDA610030u, 0xDA810038u,
    0xDAA10040u, 0xDAC10048u, 0xDAE10050u, 0xDB010058u, 0xDB210060u, 0xDB410068u, 0xDB610070u, 0xDB810078u,
    0xDBA10080u, 0xDBC10088u, 0xDBE10090u, 0x3D608059u, 0x396B7028u, 0x7CC802A6u, 0xE00B8000u, 0xE02B8004u,
    0xE04B8008u, 0xE06B800Cu, 0xE08B8010u, 0xE0AB8014u, 0xE0CB8018u, 0xE0EB801Cu, 0x10000420u, 0x10210C20u,
    0x10421420u, 0x10631C20u, 0x10842420u, 0x10A52C20u, 0x10C63420u, 0x10E73C20u, 0xE203D000u, 0xE223D002u,
    0xE243D004u, 0xE263D008u, 0xE284D000u, 0xE2A4D002u, 0xE2C4D004u, 0xE2E4D008u, 0x12109420u, 0x12319C20u,
    0x1294B420u, 0x12B5BC20u, 0x11100532u, 0x11310572u, 0xE203D00Au, 0xE223D00Cu, 0xE243D00Eu, 0xE263D01Au,
    0xE284D00Au, 0xE2A4D00Cu, 0xE2C4D00Eu, 0xE2E4D01Au, 0x12109420u, 0x12319C20u, 0x1294B420u, 0x12B5BC20u,
    0x11500532u, 0x11710572u, 0xE203D01Cu, 0xE223D01Eu, 0xE243D020u, 0xE263D034u, 0xE284D01Cu, 0xE2A4D01Eu,
    0xE2C4D020u, 0xE2E4D034u, 0x12109420u, 0x12319C20u, 0x1294B420u, 0x12B5BC20u, 0x11900532u, 0x11B10572u,
    0xE203D036u, 0xE223D038u, 0xE243D03Au, 0xE263D054u, 0xE284D036u, 0xE2A4D038u, 0xE2C4D03Au, 0xE2E4D054u,
    0x12109420u, 0x12319C20u, 0x1294B420u, 0x12B5BC20u, 0x11D00532u, 0x11F10572u, 0x48000009u, 0x48000098u,
    0x12010272u, 0x122302F2u, 0x12470272u, 0x12630372u, 0x120783FAu, 0x12258B7Au, 0x124193FCu, 0x12659AFCu,
    0x12908828u, 0x1230882Au, 0x12B29828u, 0x1273982Au, 0x12040532u, 0x12440572u, 0x1288602Au, 0x12A202B2u,
    0x12C86028u, 0x12E602B2u, 0x12840532u, 0x12A6ABBAu, 0x12C405B2u, 0x12E2BBBCu, 0x1314A828u, 0x12B4A82Au,
    0x1336802Au, 0x1352B828u, 0x12D68028u, 0x12F2B82Au, 0x1115882Au, 0x11F58828u, 0x1139B82Au, 0x1159B828u,
    0x1178982Au, 0x11989828u, 0x11B6D02Au, 0x11D6D028u, 0x4E800020u, 0x12084C20u, 0x122A5C20u, 0x124C6C20u,
    0x126E7C20u, 0x12884CE0u, 0x12AA5CE0u, 0x12CC6CE0u, 0x12EE7CE0u, 0xF2055000u, 0xF2255004u, 0xF2455008u,
    0xF265500Cu, 0xF2855010u, 0xF2A55014u, 0xF2C55018u, 0xF2E5501Cu, 0xE203D006u, 0xE223D010u, 0xE243D012u,
    0xE263D016u, 0xE284D006u, 0xE2A4D010u, 0xE2C4D012u, 0xE2E4D016u, 0x12109420u, 0x12319C20u, 0x1294B420u,
    0x12B5BC20u, 0x11100532u, 0x11310572u, 0xE203D018u, 0xE223D022u, 0xE243D024u, 0xE263D030u, 0xE284D018u,
    0xE2A4D022u, 0xE2C4D024u, 0xE2E4D030u, 0x12109420u, 0x12319C20u, 0x1294B420u, 0x12B5BC20u, 0x11500532u,
    0x11710572u, 0xE203D032u, 0xE223D03Cu, 0xE243D03Eu, 0xE263D050u, 0xE284D032u, 0xE2A4D03Cu, 0xE2C4D03Eu,
    0xE2E4D050u, 0x12109420u, 0x12319C20u, 0x1294B420u, 0x12B5BC20u, 0x11900532u, 0x11B10572u, 0xE203D052u,
    0xE223D056u, 0xE243D058u, 0xE263D06Au, 0xE284D052u, 0xE2A4D056u, 0xE2C4D058u, 0xE2E4D06Au, 0x12109420u,
    0x12319C20u, 0x1294B420u, 0x12B5BC20u, 0x11D00532u, 0x11F10572u, 0x4BFFFE4Du, 0x12084C20u, 0x122A5C20u,
    0x124C6C20u, 0x126E7C20u, 0x12884CE0u, 0x12AA5CE0u, 0x12CC6CE0u, 0x12EE7CE0u, 0xF2055020u, 0xF2255024u,
    0xF2455028u, 0xF265502Cu, 0xF2855030u, 0xF2A55034u, 0xF2C55038u, 0xF2E5503Cu, 0xE203D014u, 0xE223D026u,
    0xE243D028u, 0xE263D02Cu, 0xE284D014u, 0xE2A4D026u, 0xE2C4D028u, 0xE2E4D02Cu, 0x12109420u, 0x12319C20u,
    0x1294B420u, 0x12B5BC20u, 0x11100532u, 0x11310572u, 0xE203D02Eu, 0xE223D040u, 0xE243D042u, 0xE263D04Cu,
    0xE284D02Eu, 0xE2A4D040u, 0xE2C4D042u, 0xE2E4D04Cu, 0x12109420u, 0x12319C20u, 0x1294B420u, 0x12B5BC20u,
    0x11500532u, 0x11710572u, 0xE203D04Eu, 0xE223D05Au, 0xE243D05Cu, 0xE263D066u, 0xE284D04Eu, 0xE2A4D05Au,
    0xE2C4D05Cu, 0xE2E4D066u, 0x12109420u, 0x12319C20u, 0x1294B420u, 0x12B5BC20u, 0x11900532u, 0x11B10572u,
    0xE203D068u, 0xE223D06Cu, 0xE243D06Eu, 0xE263D078u, 0xE284D068u, 0xE2A4D06Cu, 0xE2C4D06Eu, 0xE2E4D078u,
    0x12109420u, 0x12319C20u, 0x1294B420u, 0x12B5BC20u, 0x11D00532u, 0x11F10572u, 0x4BFFFD29u, 0x12084C20u,
    0x122A5C20u, 0x124C6C20u, 0x126E7C20u, 0x12884CE0u, 0x12AA5CE0u, 0x12CC6CE0u, 0x12EE7CE0u, 0xF2055040u,
    0xF2255044u, 0xF2455048u, 0xF265504Cu, 0xF2855050u, 0xF2A55054u, 0xF2C55058u, 0xF2E5505Cu, 0xE203D02Au,
    0xE223D044u, 0xE243D046u, 0xE263D048u, 0xE284D02Au, 0xE2A4D044u, 0xE2C4D046u, 0xE2E4D048u, 0x12109420u,
    0x12319C20u, 0x1294B420u, 0x12B5BC20u, 0x11100532u, 0x11310572u, 0xE203D04Au, 0xE223D05Eu, 0xE243D060u,
    0xE263D062u, 0xE284D04Au, 0xE2A4D05Eu, 0xE2C4D060u, 0xE2E4D062u, 0x12109420u, 0x12319C20u, 0x1294B420u,
    0x12B5BC20u, 0x11500532u, 0x11710572u, 0xE203D064u, 0xE223D070u, 0xE243D072u, 0xE263D074u, 0xE284D064u,
    0xE2A4D070u, 0xE2C4D072u, 0xE2E4D074u, 0x12109420u, 0x12319C20u, 0x1294B420u, 0x12B5BC20u, 0x11900532u,
    0x11B10572u, 0xE203D076u, 0xE223D07Au, 0xE243D07Cu, 0xE263D07Eu, 0xE284D076u, 0xE2A4D07Au, 0xE2C4D07Cu,
    0xE2E4D07Eu, 0x12109420u, 0x12319C20u, 0x1294B420u, 0x12B5BC20u, 0x11D00532u, 0x11F10572u, 0x4BFFFC05u,
    0x12084C20u, 0x122A5C20u, 0x124C6C20u, 0x126E7C20u, 0x12884CE0u, 0x12AA5CE0u, 0x12CC6CE0u, 0x12EE7CE0u,
    0xF2055060u, 0xF2255064u, 0xF2455068u, 0xF265506Cu, 0xF2855070u, 0xF2A55074u, 0xF2C55078u, 0xF2E5507Cu,
    0x38000004u, 0x7C0903A6u, 0xE1055000u, 0xE1255010u, 0xE1455020u, 0xE1655030u, 0xE1855040u, 0xE1A55050u,
    0xE1C55060u, 0xE1E55070u, 0x4BFFFB99u, 0x1108002Au, 0x1129002Au, 0x114A002Au, 0x116B002Au, 0x118C002Au,
    0x11AD002Au, 0x11CE002Au, 0x11EF002Au, 0xF1055000u, 0xF1255010u, 0xF1455020u, 0xF1655030u, 0xF1855040u,
    0xF1A55050u, 0xF1C55060u, 0xF1E55070u, 0x38A50004u, 0x4200FF98u, 0x38000010u, 0x38A5FFF0u, 0x7C0903A6u,
    0xA8E50000u, 0xA9050002u, 0xA9250004u, 0xA9450006u, 0x7CE72670u, 0x7D082670u, 0x7D292670u, 0x7D4A2670u,
    0xB0E50000u, 0xB1050002u, 0xB1250004u, 0xB1450006u, 0x38A50008u, 0x4200FFCCu, 0x7CC803A6u, 0xC9C10008u,
    0xC9E10010u, 0xCA010018u, 0xCA210020u, 0xCA410028u, 0xCA610030u, 0xCA810038u, 0xCAA10040u, 0xCAC10048u,
    0xCAE10050u, 0xCB010058u, 0xCB210060u, 0xCB410068u, 0xCB610070u, 0xCB810078u, 0xCBA10080u, 0xCBC10088u,
    0xCBE10090u, 0x38210098u, 0x4E800020u
};
static const u32 s_wIdct10[221] = {
    0x9421FF68u, 0xD9C10008u, 0xD9E10010u, 0xDA010018u, 0xDA210020u, 0xDA410028u, 0xDA610030u, 0xDA810038u,
    0xDAA10040u, 0xDAC10048u, 0xDAE10050u, 0xDB010058u, 0xDB210060u, 0xDB410068u, 0xDB610070u, 0xDB810078u,
    0xDBA10080u, 0xDBC10088u, 0xDBE10090u, 0x3D608059u, 0x396B7028u, 0x7CC802A6u, 0xE00B8000u, 0xE02B8004u,
    0xE04B8008u, 0xE06B800Cu, 0xE08B8010u, 0xE0AB8014u, 0xE0CB8018u, 0xE0EB801Cu, 0x10000420u, 0x10210C20u,
    0x10421420u, 0x10631C20u, 0x10842420u, 0x10A52C20u, 0x10C63420u, 0x10E73C20u, 0xE203D000u, 0xE223D002u,
    0xE243D004u, 0xE263D008u, 0xE284D000u, 0xE2A4D002u, 0xE2C4D004u, 0xE2E4D008u, 0x12109420u, 0x12319C20u,
    0x1294B420u, 0x12B5BC20u, 0x11100532u, 0x11310572u, 0xE203D00Au, 0xE223D00Cu, 0xE243D00Eu, 0xE263D01Au,
    0xE284D00Au, 0xE2A4D00Cu, 0xE2C4D00Eu, 0xE2E4D01Au, 0x12109420u, 0x12319C20u, 0x1294B420u, 0x12B5BC20u,
    0x11500532u, 0x11710572u, 0x48000009u, 0x48000078u, 0x12605850u, 0x12010272u, 0x122302F2u, 0x12470272u,
    0x126504F2u, 0x12908828u, 0x1230882Au, 0x12B29828u, 0x1273982Au, 0x12040532u, 0x12440572u, 0x12840232u,
    0x12A202B2u, 0x12E602B2u, 0x1314A828u, 0x12B4A82Au, 0x1334802Au, 0x1352B828u, 0x12D48028u, 0x12F2B82Au,
    0x1115882Au, 0x11F58828u, 0x1139B82Au, 0x1159B828u, 0x1178982Au, 0x11989828u, 0x11B6D02Au, 0x11D6D028u,
    0x4E800020u, 0x12084C20u, 0x122A5C20u, 0x124C6C20u, 0x126E7C20u, 0x12884CE0u, 0x12AA5CE0u, 0x12CC6CE0u,
    0x12EE7CE0u, 0xF2055000u, 0xF2255004u, 0xF2455008u, 0xF265500Cu, 0xF2855010u, 0xF2A55014u, 0xF2C55018u,
    0xF2E5501Cu, 0xE203D006u, 0xE223D010u, 0xE243D012u, 0xE263D016u, 0xE284D006u, 0xE2A4D010u, 0xE2C4D012u,
    0xE2E4D016u, 0x12109420u, 0x12319C20u, 0x1294B420u, 0x12B5BC20u, 0x11100532u, 0x11310572u, 0xE203D018u,
    0xE223D022u, 0xE243D024u, 0xE263D030u, 0xE284D018u, 0xE2A4D022u, 0xE2C4D024u, 0xE2E4D030u, 0x12109420u,
    0x12319C20u, 0x1294B420u, 0x12B5BC20u, 0x11500532u, 0x11710572u, 0x4BFFFEDDu, 0x12084C20u, 0x122A5C20u,
    0x124C6C20u, 0x126E7C20u, 0x12884CE0u, 0x12AA5CE0u, 0x12CC6CE0u, 0x12EE7CE0u, 0xF2055020u, 0xF2255024u,
    0xF2455028u, 0xF265502Cu, 0xF2855030u, 0xF2A55034u, 0xF2C55038u, 0xF2E5503Cu, 0x38000004u, 0x7C0903A6u,
    0xE1055000u, 0xE1255010u, 0xE1455020u, 0xE1655030u, 0x4BFFFE81u, 0x1108002Au, 0x1129002Au, 0x114A002Au,
    0x116B002Au, 0x118C002Au, 0x11AD002Au, 0x11CE002Au, 0x11EF002Au, 0xF1055000u, 0xF1255010u, 0xF1455020u,
    0xF1655030u, 0xF1855040u, 0xF1A55050u, 0xF1C55060u, 0xF1E55070u, 0x38A50004u, 0x4200FFA8u, 0x38000010u,
    0x38A5FFF0u, 0x7C0903A6u, 0xA8E50000u, 0xA9050002u, 0xA9250004u, 0xA9450006u, 0x7CE72670u, 0x7D082670u,
    0x7D292670u, 0x7D4A2670u, 0xB0E50000u, 0xB1050002u, 0xB1250004u, 0xB1450006u, 0x38A50008u, 0x4200FFCCu,
    0x7CC803A6u, 0xC9C10008u, 0xC9E10010u, 0xCA010018u, 0xCA210020u, 0xCA410028u, 0xCA610030u, 0xCA810038u,
    0xCAA10040u, 0xCAC10048u, 0xCAE10050u, 0xCB010058u, 0xCB210060u, 0xCB410068u, 0xCB610070u, 0xCB810078u,
    0xCBA10080u, 0xCBC10088u, 0xCBE10090u, 0x38210098u, 0x4E800020u
};
static const u32 s_wDc[16] = {
    0xA8040000u, 0x39600008u, 0xA9230000u, 0x7D6903A6u, 0x7D2901D6u, 0x3929000Fu, 0x7D292E70u, 0x5520801Eu,
    0x5009001Eu, 0x91250000u, 0x91250004u, 0x91250008u, 0x9125000Cu, 0x38A50010u, 0x4200FFECu, 0x4E800020u
};
static const u32 s_wCopy[14] = {
    0x38000008u, 0x7C0903A6u, 0xE0032000u, 0xE0232002u, 0xE0432004u, 0xE0632006u, 0x7C632A14u, 0xF0045000u,
    0xF0245004u, 0xF0445008u, 0xF064500Cu, 0x38840010u, 0x4200FFD8u, 0x4E800020u
};
static const u32 s_wBil1[33] = {
    0x392DA284u, 0x38000008u, 0xE107A003u, 0xE127A007u, 0xE1498000u, 0x7C0903A6u, 0x7CC33214u, 0x114A5420u,
    0xE0032000u, 0xE0232002u, 0xE0432004u, 0xE0632006u, 0x7C632A14u, 0xE0862000u, 0xE0A62002u, 0xE0C62004u,
    0xE0E62006u, 0x7CC62A14u, 0x1000521Cu, 0x1021521Cu, 0x1042521Cu, 0x1063521Cu, 0x1004025Cu, 0x10250A5Cu,
    0x1046125Cu, 0x10671A5Cu, 0xF0046000u, 0xF0246004u, 0xF0446008u, 0xF064600Cu, 0x38840010u, 0x4200FFA4u,
    0x4E800020u
};
static const u32 s_wBil2[65] = {
    0x3D208063u, 0x396DA284u, 0x39294D94u, 0x38000009u, 0xE106A003u, 0xE126A007u, 0xE14B8000u, 0x7C0903A6u,
    0x38C30001u, 0x114A5420u, 0xE0032000u, 0xE0232002u, 0xE0432004u, 0xE0632006u, 0x7C632A14u, 0xE0862000u,
    0xE0A62002u, 0xE0C62004u, 0xE0E62006u, 0x7CC62A14u, 0x1000521Cu, 0x1021521Cu, 0x1042521Cu, 0x1063521Cu,
    0x1004025Cu, 0x10250A5Cu, 0x1046125Cu, 0x10671A5Cu, 0xF0096000u, 0xF0296004u, 0xF0496008u, 0xF069600Cu,
    0x39290010u, 0x4200FFA4u, 0x38000008u, 0x3869FF70u, 0xE107A003u, 0xE127A007u, 0x7C0903A6u, 0x38C30010u,
    0xE0033000u, 0xE0233004u, 0xE0433008u, 0xE063300Cu, 0x38630010u, 0xE0863000u, 0xE0A63004u, 0xE0C63008u,
    0xE0E6300Cu, 0x38C60010u, 0x1000521Cu, 0x1021521Cu, 0x1042521Cu, 0x1063521Cu, 0x1004025Cu, 0x10250A5Cu,
    0x1046125Cu, 0x10671A5Cu, 0xF0046000u, 0xF0246004u, 0xF0446008u, 0xF064600Cu, 0x38840010u, 0x4200FFA4u,
    0x4E800020u
};
static const u8 s_zz[64] = {
    0, 2, 3, 9, 10, 20, 21, 35,
    1, 4, 8, 11, 19, 22, 34, 36,
    5, 7, 12, 18, 23, 33, 37, 48,
    6, 13, 17, 24, 32, 38, 47, 49,
    14, 16, 25, 31, 39, 46, 50, 57,
    15, 26, 30, 40, 45, 51, 56, 58,
    27, 29, 41, 44, 52, 55, 59, 62,
    28, 42, 43, 53, 54, 60, 61, 63,
};

enum { VP6_KINDS = 9, VP6_INTRA = 0, VP6_INTER, VP6_SUM, VP6_IDCT, VP6_IDCT10, VP6_DC, VP6_COPY, VP6_BIL1, VP6_BIL2 };
static const struct { const u32 *w; u32 n, cycles; const char *name; } s_kind[VP6_KINDS] = {
    { s_wIntra, 21, 126, "intra" },  { s_wInter, 23, 163, "inter" },   { s_wSum, 23, 163, "sum" },
    { s_wIdct, 435, 985, "idct" },   { s_wIdct10, 221, 645, "idct10" }, { s_wDc, 16, 58, "dc" },
    { s_wCopy, 14, 91, "copy" },     { s_wBil1, 33, 201, "bilinear" }, { s_wBil2, 65, 425, "bilinear2" },
};

u32 g_cxVp6Check;

const u32 *cx_jit_vp6_words(u32 kind, u32 *count)
{
    if (kind >= VP6_KINDS) return NULL;
    *count = s_kind[kind].n;
    return s_kind[kind].w;
}

int cx_jit_vp6_match(const u8 *code, u32 avail)
{
    u32 w0 = cx_load_be32(code), k, i;
    for (k = 0; k < VP6_KINDS; k++)
    {
        const u32 *w = s_kind[k].w;
        if ((w0 ^ w[0]) & 0xFFFF0000u || s_kind[k].n > avail) continue;
        for (i = 0; i < s_kind[k].n; i++)
        {
            u32 d = cx_load_be32(code + 4 * i) ^ w[i], addr = 0;
            if (!d) continue;
            switch (k)
            {
            case VP6_INTRA: case VP6_BIL1: addr = i == 0; break;
            case VP6_IDCT: case VP6_IDCT10: addr = i == 19 || i == 20; break;
            case VP6_BIL2: addr = i <= 2; break;
            }
            if (!addr || (d & 0xFFFF0000u)) break;
        }
        if (i == s_kind[k].n) return (int)k;
    }
    return -1;
}

static CX_INLINE int cx_jit_vp6_kind(const u8 *code)
{
    u32 w2 = cx_load_be32(code + 8), w5 = cx_load_be32(code + 20), k;
    if (w2 == 0xD9E10010u)
        return cx_load_be32(code + 4 * 68) == s_wIdct[68] ? VP6_IDCT : cx_load_be32(code + 4 * 68) == s_wIdct10[68] ? VP6_IDCT10 : -1;
    for (k = 0; k < VP6_KINDS; k++)
        if ((w2 == s_kind[k].w[2] || k == VP6_BIL2) && w5 == s_kind[k].w[5]) return (int)k;
    return -1;
}

#if defined(_XBOX)
typedef __vector4 VI;
typedef __vector4 VF;
#define VI_LOAD(p) __vor(__lvlx((p), 0), __lvrx((p), 16))
static CX_INLINE void vi_store(u8 *p, VI v) { __stvlx(v, p, 0); __stvrx(v, p, 16); }
static CX_INLINE VI vi_bytes(const u8 *p) { return __vmrghb(__vzero(), VI_LOAD(p)); }
static CX_INLINE void vi_put8(u8 *p, VI v)
{
    VI b = __vpkshus(v, v);
    __stvewx(b, p, 0);
    __stvewx(b, p, 4);
}
#define VI_ADDS(a, b) __vaddshs((a), (b))
#define VI_ADD(a, b) __vadduhm((a), (b))
#define VI_SUB(a, b) __vsubuhm((a), (b))
#define VI_AND(a, b) __vand((a), (b))
#define VI_SHL(a, s) __vslh((a), (s))
#define VI_SAR(a, s) __vsrah((a), (s))
static CX_INLINE VI vi_set(s32 v)
{
    CX_ALIGN(16) u32 w[4];
    w[0] = w[1] = w[2] = w[3] = ((u32)v << 16) | ((u32)v & 0xFFFFu);
    return __lvx(w, 0);
}
#define VF_ADD(a, b) __vaddfp((a), (b))
#define VF_SUB(a, b) __vsubfp((a), (b))
#define VF_MUL(a, b) __vmulfp((a), (b))
#define VF_MADD(a, c, b) __vmaddfp((a), (c), (b))
#define VF_NMSUB(a, c, b) __vnmsubfp((a), (c), (b))
#define VF_HI(v) __vcfsx(__vupkhsh(v), 0)
#define VF_LO(v) __vcfsx(__vupklsh(v), 0)
#define VI_CUT(h, l) __vpkswss(__vctsxs((h), 0), __vctsxs((l), 0))
static CX_INLINE VF vf_set(u32 bits)
{
    CX_ALIGN(16) u32 w[4];
    w[0] = w[1] = w[2] = w[3] = bits;
    return __lvx(w, 0);
}
static CX_INLINE void vi_transpose(VI *v)
{
    VI a0 = __vmrghh(v[0], v[4]), a1 = __vmrglh(v[0], v[4]), a2 = __vmrghh(v[1], v[5]), a3 = __vmrglh(v[1], v[5]);
    VI a4 = __vmrghh(v[2], v[6]), a5 = __vmrglh(v[2], v[6]), a6 = __vmrghh(v[3], v[7]), a7 = __vmrglh(v[3], v[7]);
    VI b0 = __vmrghh(a0, a4), b1 = __vmrglh(a0, a4), b2 = __vmrghh(a1, a5), b3 = __vmrglh(a1, a5);
    VI b4 = __vmrghh(a2, a6), b5 = __vmrglh(a2, a6), b6 = __vmrghh(a3, a7), b7 = __vmrglh(a3, a7);
    v[0] = __vmrghh(b0, b4), v[1] = __vmrglh(b0, b4), v[2] = __vmrghh(b1, b5), v[3] = __vmrglh(b1, b5);
    v[4] = __vmrghh(b2, b6), v[5] = __vmrglh(b2, b6), v[6] = __vmrghh(b3, b7), v[7] = __vmrglh(b3, b7);
}
#else
struct VI { s16 v[8]; };
struct VF { float v[4]; };
static VI vi_load(const u8 *p) { VI r; int i; for (i = 0; i < 8; i++) r.v[i] = (s16)cx_load_be16(p + 2 * i); return r; }
#define VI_LOAD(p) vi_load(p)
static void vi_store(u8 *p, VI v) { int i; for (i = 0; i < 8; i++) cx_store_be16(p + 2 * i, (u16)v.v[i]); }
static VI vi_bytes(const u8 *p) { VI r; int i; for (i = 0; i < 8; i++) r.v[i] = p[i]; return r; }
static void vi_put8(u8 *p, VI v) { int i; for (i = 0; i < 8; i++) p[i] = (u8)(v.v[i] < 0 ? 0 : v.v[i] > 255 ? 255 : v.v[i]); }
static s16 sat16(s32 v) { return (s16)(v < -32768 ? -32768 : v > 32767 ? 32767 : v); }
static VI VI_ADDS(VI a, VI b) { int i; for (i = 0; i < 8; i++) a.v[i] = sat16((s32)a.v[i] + b.v[i]); return a; }
static VI VI_ADD(VI a, VI b) { int i; for (i = 0; i < 8; i++) a.v[i] = (s16)(a.v[i] + b.v[i]); return a; }
static VI VI_SUB(VI a, VI b) { int i; for (i = 0; i < 8; i++) a.v[i] = (s16)(a.v[i] - b.v[i]); return a; }
static VI VI_AND(VI a, VI b) { int i; for (i = 0; i < 8; i++) a.v[i] = (s16)(a.v[i] & b.v[i]); return a; }
static VI VI_SHL(VI a, VI s) { int i; for (i = 0; i < 8; i++) a.v[i] = (s16)((u16)a.v[i] << (s.v[i] & 15)); return a; }
static VI VI_SAR(VI a, VI s) { int i; for (i = 0; i < 8; i++) a.v[i] = (s16)(a.v[i] >> (s.v[i] & 15)); return a; }
static VI vi_set(s32 v) { VI r; int i; for (i = 0; i < 8; i++) r.v[i] = (s16)v; return r; }
static VF VF_ADD(VF a, VF b) { int i; for (i = 0; i < 4; i++) a.v[i] = a.v[i] + b.v[i]; return a; }
static VF VF_SUB(VF a, VF b) { int i; for (i = 0; i < 4; i++) a.v[i] = a.v[i] - b.v[i]; return a; }
static VF VF_MUL(VF a, VF b) { int i; for (i = 0; i < 4; i++) a.v[i] = a.v[i] * b.v[i]; return a; }
static VF VF_MADD(VF a, VF c, VF b) { int i; for (i = 0; i < 4; i++) a.v[i] = fmaf(a.v[i], c.v[i], b.v[i]); return a; }
static VF VF_NMSUB(VF a, VF c, VF b) { int i; for (i = 0; i < 4; i++) a.v[i] = -fmaf(a.v[i], c.v[i], -b.v[i]); return a; }
static VF VF_HI(VI v) { VF r; int i; for (i = 0; i < 4; i++) r.v[i] = v.v[i]; return r; }
static VF VF_LO(VI v) { VF r; int i; for (i = 0; i < 4; i++) r.v[i] = v.v[4 + i]; return r; }
static s16 cut16(float f) { return f != f ? 0 : f <= -32768.0f ? -32768 : f >= 32767.0f ? 32767 : (s16)(s32)f; }
static VI VI_CUT(VF h, VF l) { VI r; int i; for (i = 0; i < 4; i++) r.v[i] = cut16(h.v[i]), r.v[4 + i] = cut16(l.v[i]); return r; }
static VF vf_set(u32 bits) { VF r; float f; int i; memcpy(&f, &bits, 4); for (i = 0; i < 4; i++) r.v[i] = f; return r; }
static void vi_transpose(VI *v)
{
    VI t[8];
    int i, k;
    memcpy(t, v, sizeof(t));
    for (i = 0; i < 8; i++)
        for (k = 0; k < 8; k++) v[i].v[k] = t[k].v[i];
}
#endif

struct Bil { VI m1, m2, m4; };
struct Consts { VI c128, one, two, three, four; Bil bil[8]; };
static CX_ALIGN(16) Consts s_c;
static void consts_init(void)
{
    s32 n;
    s_c.c128 = vi_set(128), s_c.one = vi_set(1), s_c.two = vi_set(2), s_c.three = vi_set(3), s_c.four = vi_set(4);
    for (n = 0; n < 8; n++) s_c.bil[n].m1 = vi_set(-(n & 1)), s_c.bil[n].m2 = vi_set(-((n >> 1) & 1)), s_c.bil[n].m4 = vi_set(-(n >> 2));
}

static CX_INLINE int in_ram(u32 a, u32 n) { return a - 0x80000000u <= (u32)CX_RAM_SIZE - n; }
static CX_INLINE int no_code(CxJit *j, u32 a, u32 n)
{
    u32 k, e = (a - 0x80000000u + n - 1) >> 5;
    if (j->codeMap)
        for (k = (a - 0x80000000u) >> 5; k <= e; k++)
            if (j->codeMap[k]) return 0;
    return 1;
}
static CX_INLINE int apart(u32 a, u32 an, u32 b, u32 bn) { return a + an <= b || b + bn <= a; }
static int rows_ok(CxJit *j, u32 a, u32 stride)
{
    u32 k;
    if (((a | stride) & 7) || stride > 0x4000 || !in_ram(a, 7 * stride + 8)) return 0;
    for (k = 0; k < 8; k++)
        if (!no_code(j, a + k * stride, 8)) return 0;
    return 1;
}
static void rows_mark(CxJit *j, u32 a, u32 stride)
{
    if (j->sys->bus.cardsOn) cx_bus_mark(&j->sys->bus, a - 0x80000000u, 7 * stride + 8);
}

#define VP6_ENDS(y, p3, p4) \
    (y)[0] = VF_ADD(f21, f17), (y)[7] = VF_SUB(f21, f17), (y)[1] = VF_ADD(f25, f23), (y)[2] = VF_SUB(f25, f23), \
    (y)[p3] = VF_ADD(f24, f19), (y)[p4] = VF_SUB(f24, f19), (y)[5] = VF_ADD(f22, f26), (y)[6] = VF_SUB(f22, f26)
static CX_INLINE void pass8(const VF *x, VF *y, const VF *F)
{
    VF f16 = VF_MUL(F[1], x[1]), f17 = VF_MUL(F[3], x[3]), f18 = VF_MUL(F[7], x[1]), f19 = VF_MUL(F[3], x[5]);
    VF f20, f21, f22, f23, f24, f25, f26;
    f16 = VF_MADD(F[7], x[7], f16);
    f17 = VF_MADD(F[5], x[5], f17);
    f18 = VF_NMSUB(F[1], x[7], f18);
    f19 = VF_NMSUB(F[5], x[3], f19);
    f20 = VF_SUB(f16, f17);
    f17 = VF_ADD(f16, f17);
    f21 = VF_SUB(f18, f19);
    f19 = VF_ADD(f19, f19);
    f16 = VF_MUL(F[4], f20);
    f18 = VF_MUL(F[4], f21);
    f20 = VF_ADD(x[0], x[4]);
    f21 = VF_MUL(F[2], x[2]);
    f22 = VF_SUB(x[0], x[4]);
    f23 = VF_MUL(F[6], x[2]);
    f20 = VF_MUL(F[4], f20);
    f21 = VF_MADD(F[6], x[6], f21);
    f22 = VF_MUL(F[4], f22);
    f23 = VF_NMSUB(F[2], x[6], f23);
    f24 = VF_SUB(f20, f21);
    f21 = VF_ADD(f20, f21);
    f25 = VF_ADD(f22, f16);
    f26 = VF_SUB(f18, f23);
    f22 = VF_SUB(f22, f16);
    f23 = VF_ADD(f18, f23);
    VP6_ENDS(y, 3, 4);
}
static CX_INLINE void pass4(const VF *x, VF *y, const VF *F)
{
    VF f16 = VF_MUL(F[1], x[1]), f17 = VF_MUL(F[3], x[3]), f18 = VF_MUL(F[7], x[1]), f19 = VF_MUL(F[5], x[3]);
    VF f20, f21, f22, f23, f24, f25, f26;
    f20 = VF_SUB(f16, f17);
    f17 = VF_ADD(f16, f17);
    f21 = VF_ADD(f18, f19);
    f19 = VF_ADD(f19, f19);
    f16 = VF_MUL(F[4], f20);
    f18 = VF_MUL(F[4], f21);
    f20 = VF_MUL(F[4], x[0]);
    f21 = VF_MUL(F[2], x[2]);
    f23 = VF_MUL(F[6], x[2]);
    f24 = VF_SUB(f20, f21);
    f21 = VF_ADD(f20, f21);
    f25 = VF_ADD(f20, f16);
    f26 = VF_SUB(f18, f23);
    f22 = VF_SUB(f20, f16);
    f23 = VF_ADD(f18, f23);
    VP6_ENDS(y, 4, 3);
}

struct Quant { u64 key[16]; VF f[16]; int set; };
static CX_ALIGN(16) Quant s_quant[2];
static u32 s_quantLru;

static const VF *quant_get(const u8 *q)
{
    const u64 *w = (const u64 *)q;
    u32 e, i, k;
    for (e = 0; e < 2; e++)
    {
        Quant *t = &s_quant[e];
        u64 d = !t->set;
        for (i = 0; i < 16; i += 4) d |= (t->key[i] ^ w[i]) | (t->key[i + 1] ^ w[i + 1]) | (t->key[i + 2] ^ w[i + 2]) | (t->key[i + 3] ^ w[i + 3]);
        if (!d) { s_quantLru = e; return t->f; }
    }
    {
        Quant *t = &s_quant[s_quantLru ^= 1];
        CX_ALIGN(16) u8 b[128];
        for (i = 0; i < 64; i++) memcpy(b + 2 * i, q + 2 * s_zz[i], 2);
        for (k = 0; k < 8; k++)
        {
            VI v = VI_LOAD(b + 16 * k);
            t->f[2 * k] = VF_HI(v);
            t->f[2 * k + 1] = VF_LO(v);
        }
        memcpy(t->key, q, 128);
        t->set = 1;
        return t->f;
    }
}

static void idct(const u8 *coef, const u8 *quant, u8 *out, const u8 *cosines, int only10)
{
    static u32 s_bits[8];
    static CX_ALIGN(16) VF s_F[8];
    static CX_ALIGN(16) u16 s_in[64];
    const VF *q = quant_get(quant);
    VF x[8], h[8], l[8], *F = s_F;
    VI v[8];
    u32 i, k;
    for (i = k = 0; i < 8; i++) k |= s_bits[i] ^ cx_load_be32(cosines + 4 * i);
    if (k)
        for (i = 0; i < 8; i++) F[i] = vf_set(s_bits[i] = cx_load_be32(cosines + 4 * i));
    if (only10)
    {
        const u16 *c = (const u16 *)coef;
        for (k = 0; k < 4; k++)
            for (i = 0; i < 4; i++) s_in[8 * k + i] = c[s_zz[8 * k + i]];
        for (k = 0; k < 4; k++) x[k] = VF_MUL(VF_HI(VI_LOAD((const u8 *)(s_in + 8 * k))), q[2 * k]);
        pass4(x, h, F);
        for (k = 0; k < 8; k++) v[k] = VI_CUT(h[k], h[k]);
        vi_transpose(v);
        for (k = 0; k < 4; k++) x[k] = VF_HI(v[k]);
        pass4(x, h, F);
        for (k = 0; k < 4; k++) x[k] = VF_LO(v[k]);
        pass4(x, l, F);
    }
    else
    {
        const u16 *c = (const u16 *)coef;
        for (i = 0; i < 64; i += 8)
        {
            const u8 *z = s_zz + i;
            u32 a0 = c[z[0]], a1 = c[z[1]], a2 = c[z[2]], a3 = c[z[3]], a4 = c[z[4]], a5 = c[z[5]], a6 = c[z[6]], a7 = c[z[7]];
            u16 *d = s_in + i;
            d[0] = (u16)a0, d[1] = (u16)a1, d[2] = (u16)a2, d[3] = (u16)a3, d[4] = (u16)a4, d[5] = (u16)a5, d[6] = (u16)a6, d[7] = (u16)a7;
        }
        for (k = 0; k < 8; k++)
        {
            v[k] = VI_LOAD((const u8 *)(s_in + 8 * k));
            x[k] = VF_MUL(VF_HI(v[k]), q[2 * k]);
        }
        pass8(x, h, F);
        for (k = 0; k < 8; k++) x[k] = VF_MUL(VF_LO(v[k]), q[2 * k + 1]);
        pass8(x, l, F);
        for (k = 0; k < 8; k++) v[k] = VI_CUT(h[k], l[k]);
        vi_transpose(v);
        for (k = 0; k < 8; k++) x[k] = VF_HI(v[k]);
        pass8(x, h, F);
        for (k = 0; k < 8; k++) x[k] = VF_LO(v[k]);
        pass8(x, l, F);
    }
    for (k = 0; k < 8; k++) vi_store(out + 16 * k, VI_SAR(VI_CUT(VF_ADD(h[k], F[0]), VF_ADD(l[k], F[0])), s_c.four));
}

static CX_INLINE VI bil_mix(const Bil &b, VI one, VI two, VI three, VI four, VI p, VI q)
{
    VI d = VI_SUB(q, p), s = VI_ADD(VI_SHL(p, three), four);
    s = VI_ADD(s, VI_ADD(VI_AND(d, b.m1), VI_AND(VI_SHL(d, one), b.m2)));
    return VI_SAR(VI_ADD(s, VI_AND(VI_SHL(d, two), b.m4)), three);
}
static u32 bil_weight(const u8 *p)
{
    u32 t0 = p[3], t1 = p[7];
    return t0 + t1 == 128 && !(t1 & 15) ? t1 >> 4 : 99;
}

static int vp6_run(CxJit *j, const u8 *code, int kind)
{
    CxGekko *c = &j->sys->cpu;
    u8 *ram = j->sys->bus.ram;
    const u32 *r = c->gpr;
    u32 r3 = r[3], r4 = r[4], r5 = r[5], r6 = r[6], r7 = r[7], i;
#define P(a) (ram + ((a) - 0x80000000u))
    switch (kind)
    {
    case VP6_INTRA:
    {
        u32 k128 = r[13] + (u32)(s32)(s16)cx_load_be32(code);
        VI c128 = s_c.c128;
        if (!rows_ok(j, r4, r6) || !in_ram(r5, 128) || (r5 & 1) || !in_ram(k128, 4) || cx_load_be32(P(k128)) != 0x43000000u) return 0;
        for (i = 0; i < 8; i++) vi_put8(P(r4 + i * r6), VI_ADDS(VI_LOAD(P(r5 + 16 * i)), c128));
        rows_mark(j, r4, r6);
        c->gpr[4] = r4 + 8 * r6, c->gpr[5] = r5 + 128;
        break;
    }
    case VP6_INTER:
        if (!rows_ok(j, r4, r7) || !in_ram(r5, 7 * r7 + 16) || !in_ram(r6, 128) || (r6 & 1)) return 0;
        for (i = 0; i < 8; i++) vi_put8(P(r4 + i * r7), VI_ADDS(vi_bytes(P(r5 + i * r7)), VI_LOAD(P(r6 + 16 * i))));
        rows_mark(j, r4, r7);
        c->gpr[4] = r4 + 8 * r7, c->gpr[5] = r5 + 8 * r7, c->gpr[6] = r6 + 128;
        break;
    case VP6_SUM:
        if (!rows_ok(j, r5, r6) || !in_ram(r3, 128) || !in_ram(r4, 128) || ((r3 | r4) & 1)) return 0;
        for (i = 0; i < 8; i++) vi_put8(P(r5 + i * r6), VI_ADDS(VI_LOAD(P(r3 + 16 * i)), VI_LOAD(P(r4 + 16 * i))));
        rows_mark(j, r5, r6);
        c->gpr[3] = r3 + 128, c->gpr[4] = r4 + 128, c->gpr[5] = r5 + 8 * r6;
        break;
    case VP6_IDCT: case VP6_IDCT10:
    {
        u32 tab = (cx_load_be32(code + 4 * 19) << 16) + (u32)(s32)(s16)cx_load_be32(code + 4 * 20);
        if (!in_ram(r3, 128) || !in_ram(r4, 128) || !in_ram(r5, 128) || ((r3 | r4 | r5) & 7) || !in_ram(tab, 32) || !no_code(j, r5, 128) ||
            !apart(r5, 128, r3, 128) || !apart(r5, 128, r4, 128) || !apart(r5, 128, tab, 32))
            return 0;
        idct(P(r3), P(r4), P(r5), P(tab), kind == VP6_IDCT10);
        cx_bus_mark(&j->sys->bus, r5 - 0x80000000u, 128);
        c->gpr[5] = r5 + 128, c->gpr[6] = c->lr;
        break;
    }
    case VP6_DC:
    {
        u32 v;
        if (!in_ram(r3, 2) || !in_ram(r4, 2) || !in_ram(r5, 128) || ((r3 | r4) & 1) || (r5 & 7) || !no_code(j, r5, 128)) return 0;
        v = (u32)(((s32)(s16)cx_load_be16(P(r3)) * (s32)(s16)cx_load_be16(P(r4)) + 15) >> 5) & 0xFFFFu;
        v |= v << 16;
        for (i = 0; i < 128; i += 16)
        {
            u8 *p = P(r5 + i);
            cx_store_be32(p, v), cx_store_be32(p + 4, v), cx_store_be32(p + 8, v), cx_store_be32(p + 12, v);
        }
        cx_bus_mark(&j->sys->bus, r5 - 0x80000000u, 128);
        c->gpr[5] = r5 + 128;
        break;
    }
    case VP6_COPY:
        if (r5 > 0x4000 || !in_ram(r3, 7 * r5 + 16) || !in_ram(r4, 128) || (r4 & 1) || !no_code(j, r4, 128) || !apart(r3, 7 * r5 + 8, r4, 128)) return 0;
        for (i = 0; i < 8; i++) vi_store(P(r4 + 16 * i), vi_bytes(P(r3 + i * r5)));
        cx_bus_mark(&j->sys->bus, r4 - 0x80000000u, 128);
        c->gpr[3] = r3 + 8 * r5, c->gpr[4] = r4 + 128;
        break;
    case VP6_BIL1:
    {
        u32 k64 = r[13] + (u32)(s32)(s16)cx_load_be32(code), o = r3 + r6, n;
        VI one, two, three, four;
        Bil b;
        if (r5 > 0x4000 || r6 > 0x4000 || !in_ram(r3, 7 * r5 + 16) || !in_ram(o, 7 * r5 + 16) || !in_ram(r4, 128) || (r4 & 1) ||
            !in_ram(r7, 8) || !in_ram(k64, 4) || cx_load_be32(P(k64)) != 0x42800000u || (n = bil_weight(P(r7))) > 7 ||
            !no_code(j, r4, 128) || !apart(r3, r6 + 7 * r5 + 8, r4, 128))
            return 0;
        b = s_c.bil[n];
        one = s_c.one, two = s_c.two, three = s_c.three, four = s_c.four;
        for (i = 0; i < 8; i++) vi_store(P(r4 + 16 * i), bil_mix(b, one, two, three, four, vi_bytes(P(r3 + i * r5)), vi_bytes(P(o + i * r5))));
        cx_bus_mark(&j->sys->bus, r4 - 0x80000000u, 128);
        c->gpr[3] = r3 + 8 * r5, c->gpr[4] = r4 + 128, c->gpr[6] = o + 8 * r5;
        break;
    }
    default:
    {
        u32 k64 = r[13] + (u32)(s32)(s16)cx_load_be32(code + 4), nx, ny;
        u32 tmp = (cx_load_be32(code) << 16) + (u32)(s32)(s16)cx_load_be32(code + 8);
        Bil bx, by;
        VI last, t, one, two, three, four;
        if (r5 > 0x4000 || !in_ram(r3, 8 * r5 + 17) || !in_ram(r4, 128) || ((r4 | tmp) & 1) || !in_ram(r6, 8) || !in_ram(r7, 8) ||
            !in_ram(k64, 4) || cx_load_be32(P(k64)) != 0x42800000u || (nx = bil_weight(P(r6))) > 7 || (ny = bil_weight(P(r7))) > 7 ||
            !in_ram(tmp, 144) || !no_code(j, r4, 128) || !no_code(j, tmp, 144) || !apart(r3, 8 * r5 + 9, r4, 128) ||
            !apart(r3, 8 * r5 + 9, tmp, 144) || !apart(r4, 128, tmp, 144) || !apart(r7, 8, tmp, 144) || !apart(r7, 8, r4, 128))
            return 0;
        bx = s_c.bil[nx], by = s_c.bil[ny];
        one = s_c.one, two = s_c.two, three = s_c.three, four = s_c.four;
        last = bil_mix(bx, one, two, three, four, vi_bytes(P(r3)), vi_bytes(P(r3 + 1)));
        vi_store(P(tmp), last);
        for (i = 0; i < 8; i++)
        {
            const u8 *p = P(r3 + (i + 1) * r5);
            t = bil_mix(bx, one, two, three, four, vi_bytes(p), vi_bytes(p + 1));
            vi_store(P(tmp + 16 * (i + 1)), t);
            vi_store(P(r4 + 16 * i), bil_mix(by, one, two, three, four, last, t));
            last = t;
        }
        cx_bus_mark(&j->sys->bus, r4 - 0x80000000u, 128);
        cx_bus_mark(&j->sys->bus, tmp - 0x80000000u, 144);
        c->gpr[3] = tmp + 128, c->gpr[4] = r4 + 128, c->gpr[6] = tmp + 144;
        break;
    }
    }
#undef P
    c->ctr = 0;
    return 1;
}

static void vp6_out(const CxGekko *c, int kind, u32 *a, u32 *stride, u32 *n)
{
    *stride = 16, *n = 16;
    if (kind == VP6_INTRA) *a = c->gpr[4], *stride = c->gpr[6], *n = 8;
    else if (kind == VP6_INTER) *a = c->gpr[4], *stride = c->gpr[7], *n = 8;
    else if (kind == VP6_SUM) *a = c->gpr[5], *stride = c->gpr[6], *n = 8;
    else *a = kind <= VP6_DC ? c->gpr[5] : c->gpr[4];
}

int cx_jit_hle_vp6(CxJit *j, u32 pc, u32 index)
{
    static u32 s_checked[VP6_KINDS], s_bad[VP6_KINDS], s_refused[VP6_KINDS];
    static int s_ready;
    CxGekko *c = &j->sys->cpu;
    u8 *ram = j->sys->bus.ram;
    const u8 *code;
    int kind;
    if (!s_ready) consts_init(), s_ready = 1;
    j->curIndex = index;
    if (pc - 0x80000000u > (u32)CX_RAM_SIZE - 4 * 435) return 0;
    code = ram + (pc - 0x80000000u);
    kind = cx_jit_vp6_kind(code);
    if (kind < 0 || s_bad[kind] || !(c->msr & CX_MSR_FP) || (c->spr[CX_SPR_HID2] & 0xA0000000u) != 0xA0000000u ||
        c->spr[CX_SPR_GQR0] != 0 || c->spr[CX_SPR_GQR0 + 2] != 0x00040004u || c->spr[CX_SPR_GQR0 + 5] != 0x00070007u ||
        (kind >= VP6_BIL1 && (c->spr[CX_SPR_GQR0 + 6] != 0x39053905u || c->spr[CX_SPR_GQR0 + 3] != 0x00050005u)))
        goto refuse;
    if (s_checked[kind] < g_cxVp6Check)
    {
        u8 before[8][16], mine[8][16];
        u32 a, st, n, i, k, gpr[32], back = c->lr;
        u64 cyc = c->cycles;
        vp6_out(c, kind, &a, &st, &n);
        if (!in_ram(a, 7 * st + 16)) goto refuse;
        for (i = 0; i < 8; i++) memcpy(before[i], ram + (a - 0x80000000u) + i * st, n);
        memcpy(gpr, c->gpr, sizeof(gpr));
        if (!vp6_run(j, code, kind)) goto refuse;
        for (i = 0; i < 8; i++)
        {
            memcpy(mine[i], ram + (a - 0x80000000u) + i * st, n);
            memcpy(ram + (a - 0x80000000u) + i * st, before[i], n);
        }
        memcpy(c->gpr, gpr, sizeof(gpr));
        c->pc = c->npc = pc;
        for (k = 0; k < 20000 && (c->pc != back || c->lr != back); k++)
            cx_gekko_step(c);
        s_checked[kind]++;
        for (i = 0; i < 8; i++)
            if (memcmp(mine[i], ram + (a - 0x80000000u) + i * st, n))
            {
                CX_WARN("[hle] VP6 %s: call %u differs from the guest's at row %u: not used any more", s_kind[kind].name, s_checked[kind], i);
                s_bad[kind] = 1;
                break;
            }
        if (s_checked[kind] == g_cxVp6Check)
            CX_INFO("[hle] VP6 %s: %u calls checked against the interpreter, %s; %u cycles a call", s_kind[kind].name, s_checked[kind],
                    s_bad[kind] ? "DIFFERENT" : "the same", (u32)(c->cycles - cyc));
        return 1;
    }
    if (!vp6_run(j, code, kind)) goto refuse;
    c->cycles += s_kind[kind].cycles;
    c->pc = c->npc = c->lr;
    j->stats.nativeLoops++;
    j->stats.nativeLoopIters += 8;
    g_cxJitMovieRows++;
    return 1;
refuse:
    if (kind >= 0 && (c->msr & CX_MSR_FP) && s_refused[kind]++ == 0)
        CX_INFO("[hle] VP6 %s at %08X not run natively: r3-r7 %08X %08X %08X %08X %08X, GQR2/3/5/6 %08X %08X %08X %08X", s_kind[kind].name, pc,
                c->gpr[3], c->gpr[4], c->gpr[5], c->gpr[6], c->gpr[7], c->spr[CX_SPR_GQR0 + 2], c->spr[CX_SPR_GQR0 + 3],
                c->spr[CX_SPR_GQR0 + 5], c->spr[CX_SPR_GQR0 + 6]);
    j->stats.nativeLoopRefused++;
    return 0;
}
