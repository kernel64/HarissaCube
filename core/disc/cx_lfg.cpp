// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_lfg.h"

#include <string.h>

#include "../common/cx_endian.h"

void CxLfg::SetSeed(const u8 *seed)
{
    u32 w[K];
    int i;
    for (i = 0; i < SEED_WORDS; i++) w[i] = cx_load_be32(seed + i * 4);
    for (i = SEED_WORDS; i < K; i++) w[i] = (w[i - 17] << 23) ^ (w[i - 16] >> 9) ^ w[i - 1];
    for (i = 0; i < K; i++) cx_store_be32((u8 *)&buf[i], (w[i] & 0xFF00FFFFu) | ((w[i] >> 2) & 0x00FF0000u));
    for (i = 0; i < 4; i++) Forward();
    pos = 0;
}

void CxLfg::Forward()
{
    int i;
    for (i = 0; i < J; i++) buf[i] ^= buf[i + K - J];
    for (i = J; i < K; i++) buf[i] ^= buf[i - J];
}

void CxLfg::Skip(u32 bytes)
{
    pos += bytes;
    while (pos >= K * 4)
    {
        Forward();
        pos -= K * 4;
    }
}

void CxLfg::Get(u8 *out, u32 bytes)
{
    while (bytes)
    {
        u32 n = K * 4 - pos < bytes ? K * 4 - pos : bytes;
        memcpy(out, (const u8 *)buf + pos, n);
        out += n;
        bytes -= n;
        pos += n;
        if (pos == K * 4)
        {
            Forward();
            pos = 0;
        }
    }
}
