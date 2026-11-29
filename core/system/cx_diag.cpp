// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_diag.h"

#include <stdio.h>
#include <string.h>

#include "../common/cx_endian.h"
#include "../common/cx_log.h"
#include "../hw/cx_hw.h"

#if !defined(_MSC_VER)
#define _snprintf snprintf
#endif

static int ram_ok(u32 ea, u32 n)
{
    return (ea >> 28) >= 8 && cx_bus_ram_range(ea & 0x1FFFFFFFu, n);
}

static u32 rd32(CxSystem *s, u32 ea) { return cx_load_be32(s->bus.ram + (ea & 0x1FFFFFFFu)); }

static int string_at(CxSystem *s, u32 ea, char *out, u32 size)
{
    u32 k;
    if (!ram_ok(ea, 8)) return 0;
    for (k = 0; k + 1 < size && ram_ok(ea + k, 1); k++)
    {
        u8 c = s->bus.ram[(ea + k) & 0x1FFFFFFFu];
        if (!c) break;
        if (c == '\n' || c == '\r' || c == '\t') c = ' ';
        else if (c < 32 || c > 126) return 0;
        out[k] = (char)c;
    }
    out[k] = 0;
    return k >= 6;
}

void cx_diag_halt(CxSystem *s, const char *why)
{
    static u32 s_reports;
    CxGekko *c = &s->cpu;
    char line[200], str[96];
    u32 sp = c->gpr[1], k, n, seen[24], nSeen = 0;
    if (s_reports++ >= 4) return;
    n = (u32)_snprintf(line, sizeof(line), "[halt] %s at pc %08X, lr %08X; callers", why, c->pc, c->lr);
    for (k = 0; k < 10 && n < sizeof(line) - 12; k++)
    {
        u32 back;
        if (!ram_ok(sp, 8)) break;
        back = rd32(s, sp);
        if (!ram_ok(back, 8)) break;
        n += (u32)_snprintf(line + n, sizeof(line) - n, " %08X", rd32(s, back + 4));
        sp = back;
    }
    line[sizeof(line) - 1] = 0;
    CX_WARN("%s", line);
    for (k = 0; k < 8 + 4096 && nSeen < 24; k++)
    {
        u32 p, j;
        if (k < 8) p = c->gpr[3 + k];
        else
        {
            u32 a = c->gpr[1] + 4 * (k - 8);
            if (!ram_ok(a, 4)) break;
            p = rd32(s, a);
        }
        if (!string_at(s, p, str, sizeof(str))) continue;
        for (j = 0; j < nSeen && seen[j] != p; j++) {}
        if (j < nSeen) continue;
        seen[nSeen++] = p;
        CX_WARN("[halt]   %s %08X: \"%s\"", k < 8 ? "register" : "stack", p, str);
    }
}
