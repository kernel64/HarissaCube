// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#ifndef CX_WII_INTERNAL_H
#define CX_WII_INTERNAL_H

#include "../common/cx_types.h"
#include "../disc/cx_wii_disc.h"

#if !defined(_MSC_VER)
#define _snprintf snprintf
#endif

struct CxSystem;

struct CxWiiState
{
    CxDisc *disc;
    CxDisc *part;
    CxWiiPart partInfo;
    u64 titleId;
    u32 iosVersion;
    int partOpen;
};
extern CxWiiState g_wii;

void cx_wii_ipc_reset(CxSystem *s);
void cx_wii_ipc_boot_done(CxSystem *s);
void cx_wii_ipc_reply(CxSystem *s, u32 addr, s32 result, u32 delay);

s32 cx_wii_ios_execute(CxSystem *s, u32 addr, u32 *delay);
void cx_wii_ipc_disc_read(CxSystem *s, u32 addr, u32 bytes);
void cx_wii_ios_reset(void);
void cx_wii_es_set_tmd(const u8 *tmd, u32 size);
void cx_wii_es_set_ticket(const u8 *tik);

u32 cx_wii_ipc_parts(CxWiiStatePart *out);
u32 cx_wii_ios_parts(CxWiiStatePart *out);
u32 cx_wii_bt_parts(CxWiiStatePart *out, int version);
void cx_wii_bt_from_v1(void);
void cx_wii_bt_mp_clear(void);
u64 cx_wii_bt_next(void);
void cx_wii_bt_tick(CxSystem *s);
void cx_wii_ipc_schedule(CxSystem *s);
u32 cx_ax_wii_parts(CxWiiStatePart *out);
void cx_wii_ios_before_save(void);
void cx_wii_ios_before_load(void);
void cx_wii_ios_after_load(void);

void cx_wii_bt_reset(void);
s32 cx_wii_bt_ioctlv(CxSystem *s, u32 addr, u32 req, u32 nIn, u32 nIo, u32 vec);

int cx_wii_disc_to_ram(CxSystem *s, u64 offset, u32 ramAddr, u32 len);

int cx_wii_nand_put(const char *path, const void *data, u32 size, int keep);
void cx_wii_nand_defaults(int ntsc);
int cx_wii_nand_host(const char *path, char *out, u32 outSize);
int cx_wii_nand_mkdirs(const char *hostPath);
enum { CX_NAND_NONE = 0, CX_NAND_FILE = 1, CX_NAND_DIR = 2 };
int cx_wii_nand_kind(const char *host);
typedef void (*CxNandEntryFn)(void *ctx, const char *name, int isDir, u32 size);
u32 cx_wii_nand_list(const char *host, CxNandEntryFn fn, void *ctx);
int cx_wii_nand_remove(const char *host);

#endif
