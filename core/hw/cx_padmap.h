// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#ifndef CX_PADMAP_H
#define CX_PADMAP_H

#include "../common/cx_types.h"

struct CxPadState;

#define CX_XB_DPAD_UP        0x0001
#define CX_XB_DPAD_DOWN      0x0002
#define CX_XB_DPAD_LEFT      0x0004
#define CX_XB_DPAD_RIGHT     0x0008
#define CX_XB_START          0x0010
#define CX_XB_BACK           0x0020
#define CX_XB_LEFT_THUMB     0x0040
#define CX_XB_RIGHT_THUMB    0x0080
#define CX_XB_LEFT_SHOULDER  0x0100
#define CX_XB_RIGHT_SHOULDER 0x0200
#define CX_XB_A              0x1000
#define CX_XB_B              0x2000
#define CX_XB_X              0x4000
#define CX_XB_Y              0x8000

struct CxPadInput
{
    u16 buttons;
    u8 lt, rt;
    s16 lx, ly, rx, ry;
};

enum
{
    CX_SRC_A = 0, CX_SRC_B, CX_SRC_X, CX_SRC_Y, CX_SRC_LB, CX_SRC_RB, CX_SRC_LT, CX_SRC_RT, CX_SRC_START,
    CX_SRC_DUP, CX_SRC_DDOWN, CX_SRC_DLEFT, CX_SRC_DRIGHT, CX_SRC_LTHUMB, CX_SRC_RTHUMB,
    CX_SRC_LUP, CX_SRC_LDOWN, CX_SRC_LLEFT, CX_SRC_LRIGHT, CX_SRC_RUP, CX_SRC_RDOWN, CX_SRC_RLEFT, CX_SRC_RRIGHT,
    CX_SRC_COUNT
};

enum
{
    CX_GC_A = 0, CX_GC_B, CX_GC_X, CX_GC_Y, CX_GC_Z, CX_GC_START, CX_GC_L, CX_GC_R,
    CX_GC_DUP, CX_GC_DDOWN, CX_GC_DLEFT, CX_GC_DRIGHT,
    CX_GC_COUNT
};

enum { CX_STICK_LEFT = 0, CX_STICK_RIGHT, CX_STICK_DPAD, CX_STICK_NONE, CX_STICK_COUNT };
enum { CX_INVERT_X = 1, CX_INVERT_Y = 2 };

#define CX_PAD_DEADZONE_DEFAULT 5000
#define CX_PAD_RANGE_DEFAULT 100
#define CX_PAD_TRIGGER_THRESHOLD 64
#define CX_PAD_STICK_THRESHOLD 16000
#define CX_PAD_CLICK 230

struct CxPadMap
{
    u32 src[32];
    int stick;
    int cstick;
    int deadzone;
    int range;
    int invert;
    int ptrAbs;
    int tilt;
};

void cx_padmap_default(CxPadMap *m);
int cx_padmap_is_default(const CxPadMap *m);
u32 cx_padmap_sources(const CxPadInput *in);
void cx_padmap_apply(const CxPadMap *m, const CxPadInput *in, CxPadState *out);

const char *cx_padmap_source_name(int src);
const char *cx_padmap_source_label(int src);
const char *cx_padmap_gc_name(int gc);
const char *cx_padmap_gc_label(int gc);
int cx_padmap_parse_sources(const char *text, u32 *mask);
void cx_padmap_format_sources(u32 mask, char *out, int size);
int cx_padmap_parse_key(CxPadMap *m, const char *key, const char *value);

enum
{
    CX_WII_A = 0, CX_WII_B, CX_WII_1, CX_WII_2, CX_WII_PLUS, CX_WII_MINUS, CX_WII_HOME,
    CX_WII_UP, CX_WII_DOWN, CX_WII_LEFT, CX_WII_RIGHT, CX_WII_SHAKE,
    CX_WII_COUNT,
    CX_WII_NC = CX_WII_COUNT, CX_WII_NZ, CX_WII_NSHAKE,
    CX_WII_CC_A, CX_WII_CC_B, CX_WII_CC_X, CX_WII_CC_Y, CX_WII_CC_L, CX_WII_CC_R, CX_WII_CC_ZL, CX_WII_CC_ZR,
    CX_WII_CC_PLUS, CX_WII_CC_MINUS, CX_WII_CC_HOME, CX_WII_CC_UP, CX_WII_CC_DOWN, CX_WII_CC_LEFT, CX_WII_CC_RIGHT,
    CX_WII_SLOTS
};
enum { CX_WII_EXT_NONE = 0, CX_WII_EXT_NUNCHUK, CX_WII_EXT_CLASSIC, CX_WII_EXT_COUNT };

struct CxWiiInput
{
    u32 valid;
    u32 buttons;
    int ext;
    s16 px, py;
    u8 nx, ny;
    u8 lx, ly, rx, ry;
    u8 lt, rt;
    u8 ptrAbs;
    s16 tx, ty;
};

void cx_wiimap_default(CxPadMap *m, int sideways);
int cx_wiimap_is_default(const CxPadMap *m, int sideways);
void cx_wiimap_apply(const CxPadMap *m, const CxPadInput *in, int ext, CxWiiInput *out);
const char *cx_wiimap_name(int b);
const char *cx_wiimap_label(int b);
const char *cx_wiimap_ext_name(int ext);
int cx_wiimap_ext_parse(const char *value);
int cx_wiimap_parse_key(CxPadMap *m, const char *key, const char *value, int sideways);

#endif
