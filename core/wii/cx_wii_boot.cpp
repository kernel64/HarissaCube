// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_wii.h"
#include "cx_wii_internal.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "../common/cx_log.h"
#include "../disc/cx_wii_disc.h"
#include "../hw/cx_hw.h"

static void w32(CxSystem *s, u32 a, u32 v) { cx_store_be32(cx_ram(s, a), v); }

static const struct
{
    u32 ios, version, date, mem2End;
} s_iosInfo[] = {
    { 4, 0x40003, 0x81006, 0x93400000 },     { 9, 0x9040a, 0x030110, 0x93400000 },
    { 11, 0xb000a, 0x102506, 0x93400000 },   { 12, 0xc020e, 0x030110, 0x93400000 },
    { 13, 0xd0408, 0x030110, 0x93400000 },   { 14, 0xe0408, 0x030110, 0x93400000 },
    { 15, 0xf0408, 0x030110, 0x93400000 },   { 17, 0x110408, 0x030110, 0x93400000 },
    { 20, 0x14000c, 0x102506, 0x93400000 },  { 21, 0x15040f, 0x030110, 0x93400000 },
    { 22, 0x16050e, 0x030110, 0x93400000 },  { 28, 0x1c070f, 0x030110, 0x93800000 },
    { 30, 0x1e0a10, 0x40308, 0x93600000 },   { 31, 0x1f0e18, 0x030110, 0x93600000 },
    { 33, 0x210e18, 0x030110, 0x93600000 },  { 34, 0x220e18, 0x030110, 0x93600000 },
    { 35, 0x230e18, 0x030110, 0x93600000 },  { 36, 0x240e18, 0x030110, 0x93600000 },
    { 37, 0x25161f, 0x030110, 0x93600000 },  { 38, 0x26101c, 0x030110, 0x93600000 },
    { 40, 0x280911, 0x022308, 0x93600000 },  { 41, 0x290e17, 0x030110, 0x93600000 },
    { 43, 0x2b0e17, 0x030110, 0x93600000 },  { 45, 0x2d0e17, 0x030110, 0x93600000 },
    { 46, 0x2e0e17, 0x030110, 0x93600000 },  { 48, 0x30101c, 0x030110, 0x93600000 },
    { 50, 0x321319, 0x101008, 0x93600000 },  { 51, 0x331219, 0x071108, 0x93600000 },
    { 52, 0x34161d, 0x101008, 0x93600000 },  { 53, 0x35161f, 0x030110, 0x93600000 },
    { 55, 0x37161f, 0x030110, 0x93600000 },  { 56, 0x38161e, 0x030110, 0x93600000 },
    { 57, 0x39171f, 0x030110, 0x93600000 },  { 58, 0x3a1820, 0x030110, 0x93600000 },
    { 59, 0x3b2421, 0x101811, 0x93600000 },  { 60, 0x3c181e, 0x112408, 0x93600000 },
    { 61, 0x3d161e, 0x030110, 0x93600000 },  { 62, 0x3e191e, 0x022712, 0x93600000 },
    { 70, 0x461a1f, 0x060309, 0x93600000 },  { 80, 0x501b20, 0x030310, 0x93600000 },
};
static void w16(CxSystem *s, u32 a, u16 v) { cx_store_be16(cx_ram(s, a), v); }

void cx_wii_set_mode(int on)
{
    g_cxWii = on;
    g_cxCpuHz = on ? 729000000u : (u32)CX_GEKKO_HZ;
}

static u32 make_settings(u8 *out, char regionLetter, int ntsc)
{
    const char *area = "USA", *video = "NTSC", *game = "US", *code = "LU";
    if (regionLetter == 'J') { area = "JPN"; game = "JP"; code = "LJH"; }
    else if (regionLetter == 'K') { area = "KOR"; game = "KR"; code = "LKH"; }
    else if (!ntsc) { area = "EUR"; video = "PAL"; game = "EU"; code = "LEH"; }
    char text[256];
    u32 n, i, key = 0x73B5DBFAu;
    _snprintf(text, sizeof(text), "AREA=%s\r\nMODEL=RVL-001(%s)\r\nDVD=0\r\nMPCH=0x7FFE\r\nCODE=%s\r\nSERNO=123456789\r\n"
              "VIDEO=%s\r\nGAME=%s\r\n", area, area, code, video, game);
    text[sizeof(text) - 1] = 0;
    n = (u32)strlen(text);
    memset(out, 0, 256);
    for (i = 0; i < 256; i++)
    {
        out[i] = (u8)((i < n ? (u8)text[i] : 0) ^ (key & 0xFF));
        key = (key << 1) | (key >> 31);
    }
    return 256;
}

int cx_wii_boot(CxSystem *s, CxDisc *disc)
{
    CxGekko *c = &s->cpu;
    CxWiiPart parts[8];
    CxWiiHeader h;
    u8 tmd[0x1E4], app[0x20], settings[256];
    int n = cx_wii_partitions(disc, parts, 8), i;
    const CxWiiPart *game = NULL;
    u32 entry, size, trailer, init, mainFn, close, ios, iosVer, iosDate = 0x030110, mem2End = 0x93600000u, k;
    u64 rtc;
    for (i = 0; i < n; i++)
        if (parts[i].type == CX_WII_PART_GAME && !game) game = &parts[i];
    if (!game)
    {
        CX_ERROR("[wii] no game partition");
        return -1;
    }
    if (g_wii.part) cx_disc_close(g_wii.part);
    g_wii.part = cx_wii_open_partition(disc, game);
    if (!g_wii.part || cx_wii_read_header(g_wii.part, &h))
    {
        CX_ERROR("[wii] the game partition cannot be read");
        return -1;
    }
    g_wii.disc = disc;
    g_wii.partInfo = *game;
    if (game->tmdSize < sizeof(tmd) || cx_disc_read(disc, game->tmdOffset, tmd, sizeof(tmd)))
    {
        CX_ERROR("[wii] TMD unreadable");
        return -1;
    }
    ios = cx_load_be32(tmd + 0x188);
    g_wii.titleId = ((u64)cx_load_be32(tmd + 0x18C) << 32) | cx_load_be32(tmd + 0x190);
    {
        char p[64], host[300];
        _snprintf(p, sizeof(p), "/title/%08x/%08x/data/x", (u32)(g_wii.titleId >> 32), (u32)g_wii.titleId);
        p[sizeof(p) - 1] = 0;
        if (!cx_wii_nand_host(p, host, sizeof(host))) cx_wii_nand_mkdirs(host);
        {
            static const char *const top[] = { "/meta/x", "/ticket/x", "/import/x", "/shared1/x", "/sys/x", "/tmp/x", "/wfs/x" };
            u32 t;
            for (t = 0; t < sizeof(top) / sizeof(top[0]); t++)
                if (!cx_wii_nand_host(top[t], host, sizeof(host))) cx_wii_nand_mkdirs(host);
        }
        {
            u8 tik[0x2A4];
            if (!cx_disc_read(disc, game->offset, tik, sizeof(tik)))
            {
                cx_wii_es_set_ticket(tik);
                _snprintf(p, sizeof(p), "/ticket/%08x/%08x.tik", (u32)(g_wii.titleId >> 32), (u32)g_wii.titleId);
                p[sizeof(p) - 1] = 0;
                cx_wii_nand_put(p, tik, sizeof(tik), 1);
            }
        }
        _snprintf(p, sizeof(p), "/title/%08x/%08x/content/title.tmd", (u32)(g_wii.titleId >> 32), (u32)g_wii.titleId);
        p[sizeof(p) - 1] = 0;
        {
            static u8 full[0x2000];
            if (game->tmdSize <= sizeof(full) && !cx_disc_read(disc, game->tmdOffset, full, game->tmdSize))
            {
                cx_wii_nand_put(p, full, game->tmdSize, 1);
                cx_wii_es_set_tmd(full, game->tmdSize);
            }
        }
    }
    g_wii.iosVersion = ios;
    iosVer = (ios << 16) | 0x161F;
    for (k = 0; k < sizeof(s_iosInfo) / sizeof(s_iosInfo[0]); k++)
        if (s_iosInfo[k].ios == ios)
        {
            iosVer = s_iosInfo[k].version;
            iosDate = s_iosInfo[k].date;
            mem2End = s_iosInfo[k].mem2End;
        }
    memcpy(s->gameId, h.id, 7);
    s->ntsc = strchr("PDFSIUXY", h.id[3]) == NULL;
    CX_INFO("[wii] %s \"%s\": IOS%u, title %08X-%08X", h.id, h.title, ios, (u32)(g_wii.titleId >> 32), (u32)g_wii.titleId);

    cx_system_reset_hardware(s);
    memset(s->bus.ram + CX_MEM2_BASE, 0, CX_MEM2_SIZE);
    cx_wii_ipc_reset(s);

    w32(s, 0x20, 0x0D15EA5E);
    w32(s, 0x24, 1);
    w32(s, 0x28, 0x01800000);
    w32(s, 0x2C, 0x23);
    w32(s, 0x30, 0);
    w32(s, 0x34, 0x817FEC60u);
    w32(s, 0xE4, 0x8008F7B8u);
    w32(s, 0xF0, 0x01800000);
    w32(s, 0xF4, 0x8179B500u);
    w32(s, 0xF8, 0x0E7BE2C0);
    w32(s, 0xFC, 0x2B73A840);
    w32(s, 0xCC, s->ntsc ? 0 : 1);
    w32(s, 0x30C0, 0);
    w32(s, 0x30C4, 0);
    w32(s, 0x30DC, 0);
    w32(s, 0x30D8, 0xFFFFFFFFu);
    w16(s, 0x30E6, 0x8201);
    w32(s, 0x30F0, 0);
    w16(s, 0x30E0, 0);
    w32(s, 0x3184, 0x80000000u);
    s->bus.ram[0x315C] = 0x80;
    w16(s, 0x315E, 0x0113);
    w32(s, 0x3194, 0);
    w32(s, 0x3198, (u32)(game->offset >> 2));
    w32(s, 0x3100, 0x01800000);
    w32(s, 0x3104, 0x01800000);
    w32(s, 0x3108, 0x81800000u);
    w32(s, 0x310C, 0);
    w32(s, 0x3110, 0x81800000u);
    w32(s, 0x3114, 0xDEADBEEFu);
    w32(s, 0x3118, 0x04000000);
    w32(s, 0x311C, 0x04000000);
    w32(s, 0x3120, mem2End);
    w32(s, 0x3124, 0x90000800u);
    w32(s, 0x3128, mem2End - 0x20000);
    w32(s, 0x312C, 0xDEADBEEFu);
    w32(s, 0x3130, mem2End - 0x20000);
    w32(s, 0x3134, mem2End);
    w32(s, 0x3138, 0x11);
    w32(s, 0x313C, 0xDEADBEEFu);
    w32(s, 0x3140, iosVer);
    w32(s, 0x3144, iosDate);
    w32(s, 0x3148, mem2End == 0x93400000u ? 0xDEADBEEFu : mem2End);
    w32(s, 0x314C, mem2End == 0x93400000u ? 0xDEADBEEFu : mem2End + 0x20000);
    w32(s, 0x3150, 0xDEADBEEFu);
    w32(s, 0x3154, 0xDEADBEEFu);
    w32(s, 0x3158, 0x0000FF01);
    w32(s, 0x3160, 0);
    for (i = 0x3000; i <= 0x3038; i += 4) w32(s, (u32)i, 0);

    make_settings(settings, (char)h.id[3], s->ntsc);
    memcpy(cx_ram(s, 0x3800), settings, sizeof(settings));
    cx_wii_nand_put("/title/00000001/00000002/data/setting.txt", settings, sizeof(settings), 0);
    cx_wii_nand_defaults(s->ntsc);

    s->rtcBase = s->fixedRtc ? s->fixedRtc : (u32)((u64)time(NULL) - 0x386D4380u);
    rtc = s->rtcBase;
    cx_gekko_set_tb(c, rtc * (g_cxCpuHz / CX_TB_DIVIDER));

    if (cx_disc_read(g_wii.part, 0, cx_ram(s, 0), 0x20)) return -1;
    memcpy(cx_ram(s, 0x3180), cx_ram(s, 0), 4);

    c->msr = CX_MSR_FP | CX_MSR_IR | CX_MSR_DR | CX_MSR_RI;
    c->spr[CX_SPR_HID0] = 0x0011C664;
    c->spr[CX_SPR_HID1] = 0x80000000u;
    c->spr[CX_SPR_HID2] = 0xE0000000u;
    c->spr[CX_SPR_HID4] = 0x83900000u;
    c->spr[CX_SPR_IBAT0U] = 0x80001FFFu;
    c->spr[CX_SPR_IBAT0U + 1] = 0x00000002;
    c->spr[CX_SPR_DBAT0U] = 0x80001FFFu;
    c->spr[CX_SPR_DBAT0U + 1] = 0x00000002;
    c->spr[CX_SPR_DBAT0U + 2] = 0xC0001FFFu;
    c->spr[CX_SPR_DBAT0U + 3] = 0x0000002A;
    c->spr[CX_SPR_IBAT4U] = 0x90001FFFu;
    c->spr[CX_SPR_IBAT4U + 1] = 0x10000002;
    c->spr[CX_SPR_DBAT4U] = 0x90001FFFu;
    c->spr[CX_SPR_DBAT4U + 1] = 0x10000002;
    c->spr[CX_SPR_DBAT4U + 2] = 0xD0001FFFu;
    c->spr[CX_SPR_DBAT4U + 3] = 0x1000002A;
    cx_gekko_update_bats(c);
    w32(s, 0x300, 0x4C000064);
    w32(s, 0x800, 0x4C000064);
    w32(s, 0xC00, 0x4C000064);
    c->gpr[1] = 0x816FFFF0u;

    if (cx_disc_read(g_wii.part, 0x2440, app, sizeof(app))) return -1;
    entry = cx_load_be32(app + 0x10);
    size = cx_load_be32(app + 0x14);
    trailer = cx_load_be32(app + 0x18);
    if (entry == 0xFFFFFFFFu || size + trailer > 0x200000)
    {
        CX_ERROR("[wii] invalid apploader");
        return -1;
    }
    CX_INFO("[wii] apploader %.10s, entry %08X, %u bytes", (const char *)app, entry, size + trailer);
    if (cx_wii_disc_to_ram(s, 0x2460, 0x81200000u, size + trailer)) return -1;
    c->gpr[3] = 0x80004000u;
    c->gpr[4] = 0x80004004u;
    c->gpr[5] = 0x80004008u;
    if (cx_system_run_function(s, entry)) return -1;
    init = cx_load_be32(cx_ram(s, 0x4000));
    mainFn = cx_load_be32(cx_ram(s, 0x4004));
    close = cx_load_be32(cx_ram(s, 0x4008));
    w32(s, 0x01300000, 0x4E800020);
    c->gpr[3] = 0x81300000u;
    if (cx_system_run_function(s, init)) return -1;
    for (;;)
    {
        u32 ram, len;
        u64 off;
        c->gpr[3] = 0x81300004u;
        c->gpr[4] = 0x81300008u;
        c->gpr[5] = 0x8130000Cu;
        if (cx_system_run_function(s, mainFn)) return -1;
        if (c->gpr[3] == 0) break;
        ram = cx_load_be32(cx_ram(s, 0x01300004));
        len = cx_load_be32(cx_ram(s, 0x01300008));
        off = (u64)cx_load_be32(cx_ram(s, 0x0130000C)) << 2;
        CX_DEBUG("[wii] apploader read: %llX -> %08X, %u bytes", (unsigned long long)off, ram, len);
        if (cx_wii_disc_to_ram(s, off, ram, len))
        {
            CX_ERROR("[wii] apploader read failed: %llX -> %08X, %u bytes", (unsigned long long)off, ram, len);
            return -1;
        }
    }
    if (cx_system_run_function(s, close)) return -1;
    c->pc = c->npc = c->gpr[3];
    s->di.driveState = 1;
    g_wii.partOpen = 1;
    cx_wii_ipc_boot_done(s);
    CX_INFO("[wii] game entry %08X, %llu cycles in the apploader", c->pc, (unsigned long long)c->cycles);
    return 0;
}
