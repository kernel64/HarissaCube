// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#ifndef CX_GX_DFF_H
#define CX_GX_DFF_H

#include "../common/cx_types.h"

struct CxSystem;

enum
{
    CX_DFF_BP = 256, CX_DFF_CP = 256, CX_DFF_XF = 4096, CX_DFF_XFREGS = 88, CX_DFF_TMEM = 0x100000,
    CX_DFF_FLAG_WII = 1,
    CX_DFF_MEM_TEXTURE = 1, CX_DFF_MEM_XF = 2, CX_DFF_MEM_VERTEX = 4, CX_DFF_MEM_TMEM = 8,
    CX_DFF_CP_MATIDX_A = 0x30, CX_DFF_CP_MATIDX_B = 0x40, CX_DFF_CP_VCD_LO = 0x50, CX_DFF_CP_VCD_HI = 0x60,
    CX_DFF_CP_VAT_A = 0x70, CX_DFF_CP_VAT_B = 0x80, CX_DFF_CP_VAT_C = 0x90, CX_DFF_CP_ARRAY_BASE = 0xA0,
    CX_DFF_CP_ARRAY_STRIDE = 0xB0
};

struct CxDffUpdate
{
    u32 fifoPos;
    u32 addr;
    u32 size;
    u32 type;
    u8 *data;
};

struct CxDffFrame
{
    u8 *fifo;
    u32 fifoSize, fifoCap;
    u32 fifoStart, fifoEnd;
    CxDffUpdate *updates;
    u32 numUpdates, capUpdates;
};

struct CxDff
{
    u32 version, flags, mem1, mem2;
    char gameId[9];
    u32 bp[CX_DFF_BP], cp[CX_DFF_CP], xf[CX_DFF_XF], xfRegs[CX_DFF_XFREGS];
    u8 *tmem;
    CxDffFrame *frames;
    u32 numFrames, capFrames;
};

int cx_dff_init(struct CxDff *d);
void cx_dff_free(struct CxDff *d);
int cx_dff_load(struct CxDff *d, const char *path, char *err, u32 errSize);
int cx_dff_save(const struct CxDff *d, const char *path);
int cx_dff_peek_flags(const char *path, u32 *flags);

struct CxDffFrame *cx_dff_add_frame(struct CxDff *d, u32 fifoStart, u32 fifoEnd);
int cx_dff_frame_bytes(struct CxDffFrame *f, const void *p, u32 n);
int cx_dff_frame_update(struct CxDffFrame *f, u32 addr, const void *p, u32 n, u32 type);

struct CxDffPlayHooks
{
    void (*onFrame)(void *user, struct CxSystem *s, u32 frame);
    void *user;
};
int cx_dff_play(struct CxSystem *s, const struct CxDff *d, u32 frames, const struct CxDffPlayHooks *hooks);
extern int g_cxDffEarly;

int cx_dff_rec_begin(struct CxSystem *s, const char *path, u32 frames);
void cx_dff_rec_command(struct CxSystem *s, const u8 *p, u32 n);
int cx_dff_rec_end(void);
extern volatile int g_cxDffRecOn;

extern void (*g_cxGxCopyHook)(struct CxSystem *s, int after);

#endif
