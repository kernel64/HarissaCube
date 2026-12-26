// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#ifndef CX_DISC_H
#define CX_DISC_H

#include "../common/cx_types.h"

enum CxDiscFormat
{
    CX_DISC_ISO = 0,
    CX_DISC_CISO,
    CX_DISC_GCZ,
    CX_DISC_RVZ,
    CX_DISC_WBFS,
    CX_DISC_WIA
};

struct CxDisc;

CxDisc *cx_disc_open(const char *path, char *err, size_t errSize);
int cx_disc_error_is_cut(const char *err);
void cx_disc_close(CxDisc *d);
int cx_disc_format(const CxDisc *d);
const char *cx_disc_format_name(int format);
u64 cx_disc_size(const CxDisc *d);
int cx_disc_read(CxDisc *d, u64 offset, void *out, u32 len);
extern u64 g_cxDiscHostTicks, g_cxDiscHostBytes, g_cxDiscHostCalls;

int cx_disc_is_wii(const CxDisc *d);
int cx_disc_read_wii(CxDisc *d, u64 partDataOffset, u64 offset, void *out, u32 len);
int cx_disc_wii_no_hashes(const CxDisc *d);

#endif
