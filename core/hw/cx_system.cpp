// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "../system/cx_hle_thp.h"
#include "../system/cx_profile.h"
#include "../system/cx_region.h"
#include "../system/cx_split.h"
#include "cx_hw.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../common/cx_log.h"
#include "../disc/cx_gc_disc.h"
#include "../jit/cx_jit.h"
#include "../gx/cx_gx.h"
#include "../wii/cx_wii.h"

#if !defined(_MSC_VER)
#define _snprintf snprintf
#endif

u32 cx_mmio16_read(CxSystem *s, u32 addr, int size, CxRead16 rd)
{
    u32 off = addr & 0xFFE;
    if (size == 4) return ((u32)rd(s, off) << 16) | rd(s, off + 2);
    if (size == 2) return rd(s, off);
    return (addr & 1) ? (rd(s, off) & 0xFF) : (rd(s, off) >> 8);
}

void cx_mmio16_write(CxSystem *s, u32 addr, u32 value, int size, CxRead16 rd, CxWrite16 wr)
{
    u32 off = addr & 0xFFE;
    if (size == 4)
    {
        wr(s, off, (u16)(value >> 16));
        wr(s, off + 2, (u16)value);
    }
    else if (size == 2)
        wr(s, off, (u16)value);
    else
    {
        u16 old = rd(s, off);
        wr(s, off, (addr & 1) ? (u16)((old & 0xFF00) | (value & 0xFF)) : (u16)((old & 0x00FF) | ((value & 0xFF) << 8)));
    }
}

u32 cx_mmio32_read(CxSystem *s, u32 addr, int size, CxRead32 rd)
{
    u32 v = rd(s, addr & 0x3FC);
    if (size == 4) return v;
    if (size == 2) return (addr & 2) ? (v & 0xFFFF) : (v >> 16);
    return (v >> (8 * (3 - (addr & 3)))) & 0xFF;
}

void cx_mmio32_write(CxSystem *s, u32 addr, u32 value, int size, CxRead32 rd, CxWrite32 wr)
{
    u32 off = addr & 0x3FC;
    if (size == 4)
    {
        wr(s, off, value);
        return;
    }
    {
        u32 old = rd(s, off), shift = size == 2 ? ((addr & 2) ? 0 : 16) : 8 * (3 - (addr & 3));
        u32 mask = (size == 2 ? 0xFFFFu : 0xFFu) << shift;
        wr(s, off, (old & ~mask) | ((value << shift) & mask));
    }
}

u64 g_cxEventCount[CX_EV_COUNT];
u64 (*g_cxEventClock)(void);
u64 g_cxEventTicks[CX_EV_COUNT];

static void on_event_kind(CxSystem *s, int ev);

static void on_event(void *ctx, CxGekko *cpu, int ev)
{
    CxSystem *s = (CxSystem *)ctx;
    (void)cpu;
    if (ev < 0 || ev >= CX_EV_COUNT) return;
    g_cxEventCount[ev]++;
    if (g_cxEventClock)
    {
        u64 t0 = g_cxEventClock();
        on_event_kind(s, ev);
        g_cxEventTicks[ev] += g_cxEventClock() - t0;
        return;
    }
    on_event_kind(s, ev);
}

static void on_event_kind(CxSystem *s, int ev)
{
    switch (ev)
    {
    case CX_EV_VI: cx_vi_event(s); break;
    case CX_EV_DI: cx_di_event(s); break;
    case CX_EV_SI: cx_si_event(s); break;
    case CX_EV_AI: cx_ai_event(s); break;
    case CX_EV_DSP_INT:
    case CX_EV_ARAM:
    case CX_EV_AUDIO_DMA: cx_dsp_event(s, ev); break;
    case CX_EV_PE: cx_gpu_event(s); break;
    case CX_EV_CARD_A: cx_memcard_event(s, 0); break;
    case CX_EV_CARD_B:
        if (g_cxWii) cx_wii_event(s);
        else cx_memcard_event(s, 1);
        break;
    case CX_EV_STOP: s->cpu.stop = 1; break;
    }
}

int cx_system_init(CxSystem *s)
{
    memset(s, 0, sizeof(*s));
    if (cx_bus_init(&s->bus)) return -1;
    if (cx_gekko_init(&s->cpu, &s->bus))
    {
        cx_bus_free(&s->bus);
        return -1;
    }
    s->dsp.aram = (u8 *)malloc(16 * 1024 * 1024);
    s->exi.rom = (u8 *)malloc(0x200000);
    s->gx = (CxGx *)calloc(1, sizeof(CxGx));
    if (s->gx && cx_gx_init(s->gx))
    {
        free(s->gx);
        s->gx = NULL;
    }
    s->softGpu = 1;
    if (!s->dsp.aram || !s->exi.rom || !s->gx)
    {
        cx_system_free(s);
        return -1;
    }
    memset(s->dsp.aram, 0, 16 * 1024 * 1024);
    memset(s->exi.rom, 0, 0x200000);
    s->cpu.onEvent = on_event;
    s->cpu.eventCtx = s;
    cx_pi_map(s);
    cx_vi_map(s);
    cx_si_map(s);
    cx_exi_map(s);
    cx_di_map(s);
    cx_ai_map(s);
    cx_dsp_map(s);
    cx_mi_map(s);
    if (g_cxWii) cx_wii_init(s);
    cx_gpu_map(s);
    s->pads[0].connected = 1;
    return 0;
}

void cx_system_free(CxSystem *s)
{
    cx_di_discs_free(s);
    cx_disc_close(s->disc);
    s->disc = NULL;
    free(s->dsp.aram);
    s->dsp.aram = NULL;
    cx_memcard_eject(s, 0);
    cx_memcard_eject(s, 1);
    free(s->exi.rom);
    s->exi.rom = NULL;
    cx_gpu_free(s);
    if (s->gx)
    {
        cx_gx_free(s->gx);
        free(s->gx);
        s->gx = NULL;
    }
    cx_gekko_free(&s->cpu);
    cx_bus_free(&s->bus);
}

void cx_system_reset_hardware(CxSystem *s)
{
    int i;
    memset(s->bus.ram, 0, CX_RAM_ALLOC);
    memset(s->bus.l1, 0, CX_L1_SIZE);
    cx_gekko_reset(&s->cpu);
    cx_pi_reset(s);
    cx_vi_reset(s);
    cx_si_reset(s);
    cx_exi_reset(s);
    cx_di_reset(s);
    cx_ai_reset(s);
    cx_dsp_reset(s);
    cx_mi_reset(s);
    cx_gpu_reset(s);
    cx_gx_reset(s->gx);
    s->frames = 0;
    for (i = 0; i < 4; i++)
    {
        CxPadState *p = &s->pads[i];
        p->buttons = 0;
        p->stickX = p->stickY = p->cX = p->cY = 0x80;
        p->trigL = p->trigR = p->analogA = p->analogB = 0;
    }
}

static void guest_printf(CxSystem *s, u32 fmtAddr, int firstArg, char *out, size_t outSize)
{
    CxGekko *c = &s->cpu;
    size_t o = 0;
    int arg = firstArg;
    u32 p = fmtAddr;
    for (;;)
    {
        char ch = (char)cx_gekko_read(c, p++, 1);
        if (!ch || o + 1 >= outSize) break;
        if (ch != '%')
        {
            out[o++] = ch;
            continue;
        }
        {
            char spec[16], buf[64];
            int n = 0;
            spec[n++] = '%';
            for (;;)
            {
                ch = (char)cx_gekko_read(c, p++, 1);
                if (!ch) break;
                if (n < 12 && (strchr("-+ #0123456789.", ch) || ch == 'l' || ch == 'h'))
                {
                    if (ch != 'l' && ch != 'h') spec[n++] = ch;
                    continue;
                }
                break;
            }
            if (!ch) break;
            buf[0] = 0;
            if (ch == '%')
                strcpy(buf, "%");
            else if (ch == 's')
            {
                u32 sp = arg < 11 ? c->gpr[arg++] : 0, k = 0;
                while (k < 60)
                {
                    char sc = (char)cx_gekko_read(c, sp + k, 1);
                    if (!sc) break;
                    buf[k++] = sc;
                }
                buf[k] = 0;
            }
            else if (strchr("diuxXcp", ch))
            {
                u32 v = arg < 11 ? c->gpr[arg++] : 0;
                spec[n++] = ch == 'p' ? 'x' : ch;
                spec[n] = 0;
                if (ch == 'd' || ch == 'i') _snprintf(buf, sizeof(buf), spec, (int)v);
                else _snprintf(buf, sizeof(buf), spec, v);
                buf[sizeof(buf) - 1] = 0;
            }
            else
                strcpy(buf, "?");
            {
                size_t k;
                for (k = 0; buf[k] && o + 1 < outSize; k++) out[o++] = buf[k];
            }
        }
    }
    out[o] = 0;
}

int cx_system_run_function(CxSystem *s, u32 addr)
{
    CxGekko *c = &s->cpu;
    u64 steps = 0;
    c->pc = addr;
    c->lr = 0;
    while (c->pc != 0)
    {
        if (c->pc == 0x81300000u)
        {
            char line[512];
            size_t n;
            guest_printf(s, c->gpr[3], 4, line, sizeof(line));
            n = strlen(line);
            while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
            CX_INFO("[apploader] %s", line);
            c->pc = c->lr;
            continue;
        }
        cx_gekko_step(c);
        if (++steps > 400000000ull)
        {
            CX_ERROR("[boot] apploader function %08X does not return (pc %08X)", addr, c->pc);
            return -1;
        }
    }
    return 0;
}

int cx_di_read_to_ram(CxSystem *s, u64 discOffset, u32 ramAddr, u32 len)
{
    u32 phys = ramAddr & 0x01FFFFFF;
    if (!s->disc || phys + len > CX_RAM_ALLOC) return -1;
    g_cxCodeSrc = CX_CODE_SRC_DISC;
    cx_bus_code_written(&s->bus, phys, len);
    g_cxCodeSrc = 0;
    {
        int r = cx_disc_read(s->disc, discOffset, s->bus.ram + phys, len);
        cx_bus_mark(&s->bus, phys, len);
        if (g_cxSplitOn) cx_split_bulk(s, phys, len);
        return r;
    }
}

static void w32(CxSystem *s, u32 addr, u32 v) { cx_store_be32(cx_ram(s, addr), v); }

static void apply_profile(CxSystem *s, u32 rev)
{
    u32 db = cx_dolphin_db(s->gameId, rev, g_cxDbPatches, sizeof(g_cxDbPatches) / sizeof(g_cxDbPatches[0]), &g_cxDbPatchCount);
    if (g_cxPatchesOff) g_cxDbPatchCount = 0;
    if (db || g_cxDbPatchCount)
        CX_INFO("[db] Dolphin's game database for %.6s (revision %u): %s%s%u patch lists; notes:%s%s%s%s%s%s", s->gameId, rev,
                db & CX_DOLPHIN_FPRF ? "FPRF kept, " : "", db & CX_DOLPHIN_BBOX ? "bounding box on, " : "", g_cxDbPatchCount,
                db & CX_DOLPHIN_XFB_RAM ? " XFB in RAM" : "", db & CX_DOLPHIN_EFB_RAM ? " EFB copies in RAM" : "",
                db & CX_DOLPHIN_MMU ? " MMU" : "", db & CX_DOLPHIN_DSP_LLE ? " DSP low level" : "",
                db & CX_DOLPHIN_SINGLE_CORE ? " single core" : "", db & CX_DOLPHIN_FP_EXACT ? " exact FP" : "");
    g_cxDolphinFlags = db;
    {
        char lines[160];
        cx_game_profile_lines(s->gameId, lines, sizeof(lines));
        CX_INFO("[profile] %.6s: %s", s->gameId, lines);
    }
    g_cxFprf = cx_game_profile(s->gameId)->fprf || (db & CX_DOLPHIN_FPRF);
    g_cxBboxEnable = g_cxBboxForce >= 0 ? g_cxBboxForce : cx_game_profile(s->gameId)->bbox || (db & CX_DOLPHIN_BBOX);
    g_cxTexQuickFull = g_cxTexQuickFullForce >= 0 ? (u32)g_cxTexQuickFullForce << 10 : (u32)cx_game_profile(s->gameId)->texFullKb << 10;
    g_cxTexQuickFmt = g_cxTexQuickFmtForce >= 0 ? (u32)g_cxTexQuickFmtForce : cx_game_profile(s->gameId)->texFullFmt;
    g_cxBboxActive = 0;
    g_cxYieldIdle = g_cxYieldIdleForce >= 0 ? g_cxYieldIdleForce : cx_game_profile(s->gameId)->yieldIdle;
    g_cxPeSync = g_cxPeSyncForce >= 0 ? g_cxPeSyncForce : cx_game_profile(s->gameId)->peSync;
    g_cxSearchNone = g_cxSearchNoneForce >= 0 ? g_cxSearchNoneForce : cx_game_profile(s->gameId)->searchNone;
    g_cxDrawSkip = cx_game_profile(s->gameId)->drawSkip;
    g_cxDrawFn = cx_game_profile(s->gameId)->drawFn;
    g_cxDrawStep = (u32)cx_game_profile(s->gameId)->drawStep;
    g_cxDrawHold = cx_game_profile(s->gameId)->drawHold;
    g_cxDrawFill = cx_game_profile(s->gameId)->drawFill;
    memset(g_cxDrawFillPc, 0, sizeof(g_cxDrawFillPc));
    g_cxDrawPrep = cx_game_profile(s->gameId)->drawPrep;
    g_cxFrameSkip = 0;
    g_cxSkipLate = g_cxSkipMax = g_cxSkipGap = 0;
    g_cxWaitLoops = g_cxWaitLoopForce == 0 ? NULL : cx_game_profile(s->gameId)->wait;
    g_cxGpuLatencyGame = g_cxGpuLatencyForce ? 0 : (u32)cx_game_profile(s->gameId)->gpuLatency;
    g_cxPatches = g_cxPatchesOff ? NULL : cx_game_profile(s->gameId)->patches;
    g_cxPatchSeen = 0;
}

int cx_system_boot_disc(CxSystem *s, CxDisc *disc)
{
    CxGekko *c = &s->cpu;
    CxGcHeader h;
    u8 app[0x20];
    u32 entry, size, trailer, init, mainFn, close;
    u64 rtc;
    if (s->disc && s->disc != disc) cx_disc_close(s->disc);
    s->disc = disc;
    if (cx_disc_is_wii(disc))
    {
        if (!g_cxWii)
        {
            CX_ERROR("[boot] a Wii disc: the system was not set up in Wii mode (cx_wii_set_mode)");
            return -1;
        }
    {
        int r = cx_wii_boot(s, disc);
        if (!r)
        {
            apply_profile(s, s->bus.ram[7]);
            cx_region_boot(s);
            cx_thp_find(s);
            if (g_cxThpPc) CX_INFO("[boot] THPVideoDecode at %08X: movies decoded natively", g_cxThpPc);
        }
        return r;
    }
    }
    if (cx_gc_read_header(disc, &h))
    {
        CX_ERROR("[boot] not a GameCube disc");
        return -1;
    }
    memcpy(s->gameId, h.id, 7);
    apply_profile(s, h.version);
    if (s->jit) cx_jit_reset(s->jit);
    s->ntsc = strchr("PDFSIUXY", h.id[3]) == NULL;
    cx_system_reset_hardware(s);

    c->msr = CX_MSR_FP | CX_MSR_IR | CX_MSR_DR | CX_MSR_RI;
    c->spr[CX_SPR_HID0] = 0x0011C464;
    c->spr[CX_SPR_HID1] = 0x80000000u;
    c->spr[CX_SPR_HID2] = 0xE0000000u;
    c->spr[CX_SPR_IBAT0U] = 0x80001FFFu;
    c->spr[CX_SPR_IBAT0U + 1] = 0x00000002;
    c->spr[CX_SPR_DBAT0U] = 0x80001FFFu;
    c->spr[CX_SPR_DBAT0U + 1] = 0x00000002;
    c->spr[CX_SPR_DBAT0U + 2] = 0xC0001FFFu;
    c->spr[CX_SPR_DBAT0U + 3] = 0x0000002A;
    cx_gekko_update_bats(c);

    w32(s, 0x20, 0x0D15EA5E);
    w32(s, 0x28, CX_RAM_SIZE);
    w32(s, 0x2C, 0x10000006);
    w32(s, 0xCC, s->ntsc ? 0 : 1);
    w32(s, 0xD0, 0x01000000);
    w32(s, 0xF8, 0x09A7EC80);
    w32(s, 0xFC, 0x1CF7C580);
    w32(s, 0x300, 0x4C000064);
    w32(s, 0x800, 0x4C000064);
    w32(s, 0xC00, 0x4C000064);
    s->rtcBase = s->fixedRtc ? s->fixedRtc : (u32)((u64)time(NULL) - 0x386D4380u);
    rtc = s->rtcBase;
    cx_gekko_set_tb(c, rtc * (CX_BUS_HZ / 4));
    cx_store_be64(cx_ram(s, 0x30D8), rtc * (CX_BUS_HZ / 4));

    if (cx_di_read_to_ram(s, 0, 0, 0x20)) return -1;
    s->di.driveState = 1;

    c->gpr[1] = s->ntsc ? 0x81566550u : 0x815EDCA8u;
    c->gpr[2] = s->ntsc ? 0x81465CC0u : 0x814B5B20u;
    c->gpr[13] = s->ntsc ? 0x81465320u : 0x814B4FC0u;

    if (cx_disc_read(disc, 0x2440, app, sizeof(app))) return -1;
    entry = cx_load_be32(app + 0x10);
    size = cx_load_be32(app + 0x14);
    trailer = cx_load_be32(app + 0x18);
    if (entry == 0xFFFFFFFFu || size + trailer > 0x200000)
    {
        CX_ERROR("[boot] invalid apploader");
        return -1;
    }
    CX_INFO("[boot] %s \"%s\": apploader %.10s, entry %08X, %u bytes", h.id, h.title, (const char *)app, entry,
            size + trailer);
    if (cx_di_read_to_ram(s, 0x2460, 0x81200000u, size + trailer)) return -1;

    c->gpr[3] = 0x80003100u;
    c->gpr[4] = 0x80003104u;
    c->gpr[5] = 0x80003108u;
    if (cx_system_run_function(s, entry)) return -1;
    init = cx_load_be32(cx_ram(s, 0x3100));
    mainFn = cx_load_be32(cx_ram(s, 0x3104));
    close = cx_load_be32(cx_ram(s, 0x3108));

    w32(s, 0x01300000, 0x4E800020);
    c->gpr[3] = 0x81300000u;
    if (cx_system_run_function(s, init)) return -1;

    for (;;)
    {
        u32 ram, len, off;
        c->gpr[3] = 0x81300004u;
        c->gpr[4] = 0x81300008u;
        c->gpr[5] = 0x8130000Cu;
        if (cx_system_run_function(s, mainFn)) return -1;
        if (c->gpr[3] == 0) break;
        ram = cx_load_be32(cx_ram(s, 0x01300004));
        len = cx_load_be32(cx_ram(s, 0x01300008));
        off = cx_load_be32(cx_ram(s, 0x0130000C));
        CX_DEBUG("[boot] apploader read: disc %08X -> %08X, %u bytes", off, ram, len);
        if (cx_di_read_to_ram(s, off, ram, len))
        {
            CX_ERROR("[boot] apploader read failed: disc %08X -> %08X, %u bytes", off, ram, len);
            return -1;
        }
    }
    if (cx_system_run_function(s, close)) return -1;
    c->pc = c->npc = c->gpr[3];
    CX_INFO("[boot] game entry %08X, %llu cycles in the apploader", c->pc, (unsigned long long)c->cycles);
    cx_region_boot(s);
    cx_thp_find(s);
    if (g_cxThpPc) CX_INFO("[boot] THPVideoDecode at %08X: movies decoded natively", g_cxThpPc);
    return 0;
}

int cx_system_load_fonts(CxSystem *s, const char *dir)
{
    static const struct
    {
        const char *name;
        u32 offset, max;
    } fonts[2] = { { "font_japanese.bin", 0x1AFF00, 0x4D000 }, { "font_western.bin", 0x1FCF00, 0x3000 } };
    int i, loaded = 0;
    for (i = 0; i < 2; i++)
    {
        char path[512];
        FILE *f;
        size_t n;
        _snprintf(path, sizeof(path), "%s%c%s", dir, strchr(dir, '\\') ? '\\' : '/', fonts[i].name);
        path[sizeof(path) - 1] = 0;
        f = fopen(path, "rb");
        if (!f) continue;
        n = fread(s->exi.rom + fonts[i].offset, 1, fonts[i].max, f);
        fclose(f);
        if (n) loaded++;
    }
    if (loaded < 2) CX_WARN("[boot] %d of 2 IPL fonts found in %s: text drawn with the OS font will be missing", loaded, dir);
    return loaded;
}

void cx_system_run(CxSystem *s, u64 cycles)
{
    if (s->jit) cx_jit_run(s, cycles);
    else cx_gekko_run(&s->cpu, cycles);
}

void cx_system_set_clock(CxSystem *s, u32 pct)
{
    if (pct == g_cxClockPct) return;
    cx_gekko_set_clock(&s->cpu, pct);
    cx_vi_retime(s);
    cx_ai_retime(s);
}
