// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#ifndef CX_WII_H
#define CX_WII_H

#include "../common/cx_types.h"

struct CxSystem;
struct CxDisc;

void cx_wii_set_mode(int on);
void cx_wii_init(CxSystem *s);
int cx_wii_boot(CxSystem *s, CxDisc *disc);
void cx_wii_event(CxSystem *s);
void cx_wii_bt_field(CxSystem *s);
extern int g_cxWiimoteSideways;
extern int g_cxWiiBtReports;
extern int g_cxWiiMplus;
extern int g_cxWiiPtrWide;
extern int g_cxWiiShake;
void cx_wii_shake_test(const u8 *held, u8 *acc, u32 n);
extern int g_cxWiiTiltDeg;
extern int g_cxWiiTiltPad[4];
void cx_wii_tilt_test(int sideways, const s16 *tx, const s16 *ty, u16 *acc, u32 n);
extern int g_cxWiiGyroMap;
struct CxWiiInput;
extern CxWiiInput g_cxWiiIn[4];
extern int g_cxWiiExt[4];
extern int g_cxWiiPtrAbs[4];
void cx_wii_speaker_mix(s32 *lr, int frames, u32 rate);
extern int g_cxWiiWidescreen, g_cxWiiLanguage;
extern int g_cxWiiE60;
struct CxWiiStatePart
{
    void *p;
    u32 size;
};
enum { CX_WII_STATE_VERSION = 3 };
u32 cx_wii_state_parts(CxWiiStatePart *out, u32 max, int version);
void cx_wii_state_before_save(void);
void cx_wii_state_before_load(void);
void cx_wii_state_after_load(CxSystem *s, int version);
extern char g_cxNandRoot[260];
extern int g_cxIosLog;

#endif
