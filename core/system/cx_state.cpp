// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_hle_thp.h"
#include "cx_state.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../gx/cx_gx.h"
#include "../hw/cx_hw.h"
#include "../jit/cx_jit.h"
#include "../mem/cx_bus.h"
#include "../wii/cx_wii.h"
#include "../common/cx_log.h"

static const char s_magic[8] = { 'C', 'X', 'S', 'T', 'A', 'T', 'E', '1' };

struct Header
{
    char magic[8];
    u32 size;
    u32 gxSize;
    char gameId[8];
};

static int put(FILE *f, const void *p, size_t n) { return fwrite(p, 1, n, f) == n ? 0 : -1; }
static int get(FILE *f, void *p, size_t n) { return fread(p, 1, n, f) == n ? 0 : -1; }

int cx_state_save(CxSystem *s, const char *path)
{
    Header h;
    FILE *f;
    int r = 0;
    f = fopen(path, "wb");
    if (!f) return -1;
    cx_gpu_ring_sync(s);
    cx_thp_flush();
    cx_dsp_worker_sync(s);
    memset(&h, 0, sizeof(h));
    memcpy(h.magic, s_magic, 8);
    h.size = (u32)sizeof(CxSystem);
    h.gxSize = (u32)sizeof(CxGx);
    memcpy(h.gameId, s->gameId, 8);
    r |= put(f, &h, sizeof(h));
    r |= put(f, s, sizeof(*s));
    r |= put(f, s->bus.ram, CX_RAM_ALLOC);
    r |= put(f, s->bus.l1, CX_L1_SIZE);
    r |= put(f, s->dsp.aram, 16 * 1024 * 1024);
    r |= put(f, &s->gpu.pendingLen, sizeof(s->gpu.pendingLen));
    if (s->gpu.pendingLen) r |= put(f, s->gpu.pending, s->gpu.pendingLen);
    r |= put(f, s->gx, sizeof(CxGx));
    r |= put(f, s->gx->tmem, CX_TMEM_SIZE);
    r |= put(f, s->gx->color, CX_EFB_W * CX_EFB_H * 4);
    r |= put(f, s->gx->depth, CX_EFB_W * CX_EFB_H * 4);
    if (g_cxWii)
    {
        CxWiiStatePart parts[64];
        u32 n = cx_wii_state_parts(parts, 64, CX_WII_STATE_VERSION), k;
        cx_wii_state_before_save();
        r |= put(f, s->bus.ram + CX_MEM2_BASE, CX_MEM2_SIZE);
        for (k = 0; k < n; k++) r |= put(f, parts[k].p, parts[k].size);
    }
    else if (cx_di_disc_count() > 1)
    {
        char t[8] = { 'C', 'X', 'D', 'I', 'S', 'C', 0, 0 };
        t[6] = (char)cx_di_disc_index();
        r |= put(f, t, sizeof(t));
    }
    if (fclose(f)) r = -1;
    return r ? -1 : 0;
}

int cx_state_load(CxSystem *s, const char *path)
{
    static CxSystem saved;
    static CxGx gx;
    Header h;
    FILE *f = fopen(path, "rb");
    u32 pendingLen = 0;
    int r = 0;
    CxWiiStatePart parts[64];
    u32 wiiParts = 0, wiiBytes = 0, k;
    int wiiVersion = CX_WII_STATE_VERSION;
    int discAt = -1;
    u8 *wiiBuf = NULL;
    if (!f) return -1;
    cx_gpu_ring_sync(s);
    cx_thp_flush();
    cx_dsp_worker_sync(s);
    g_cxDlcEpoch++;
    if (get(f, &h, sizeof(h)) || memcmp(h.magic, s_magic, 8) || h.size != sizeof(CxSystem) || h.gxSize != sizeof(CxGx) ||
        memcmp(h.gameId, s->gameId, 8) || get(f, &saved, sizeof(saved)))
    {
        CX_WARN("[state] %s: not a state of this game and build (system %u/%u, gx %u/%u bytes)", path, h.size,
                (u32)sizeof(CxSystem), h.gxSize, (u32)sizeof(CxGx));
        fclose(f);
        return -1;
    }
    {
        long at = ftell(f), size, rest;
        u32 pend = 0, want;
        fseek(f, 0, SEEK_END);
        size = ftell(f);
        fseek(f, at + (long)CX_RAM_ALLOC + CX_L1_SIZE + 16 * 1024 * 1024, SEEK_SET);
        if (get(f, &pend, sizeof(pend))) pend = 0xFFFFFFFFu;
        want = (u32)sizeof(pend) + pend + (u32)sizeof(CxGx) + CX_TMEM_SIZE + 2u * CX_EFB_W * CX_EFB_H * 4;
        rest = size - (at + (long)CX_RAM_ALLOC + CX_L1_SIZE + 16 * 1024 * 1024) - (long)want;
        if (pend == 0xFFFFFFFFu || rest < 0)
        {
            CX_WARN("[state] %s: file too short", path);
            fclose(f);
            return -1;
        }
        if (g_cxWii)
        {
            int v;
            rest -= CX_MEM2_SIZE;
            for (v = CX_WII_STATE_VERSION; v >= 1; v--)
            {
                u32 n = cx_wii_state_parts(parts, 64, v), b = 0;
                for (k = 0; k < n; k++) b += parts[k].size;
                if ((long)b == rest) break;
            }
            if (v < 1)
            {
                CX_WARN("[state] %s: Wii parts of %ld bytes, not a layout this build knows (another build?)", path, rest);
                fclose(f);
                return -1;
            }
            if (v != CX_WII_STATE_VERSION) CX_INFO("[state] %s: Wii parts of version %d (an older build): converted", path, v);
            wiiVersion = v;
        }
        else if (rest == 8)
        {
            char t[8];
            fseek(f, size - 8, SEEK_SET);
            if (get(f, t, 8) || memcmp(t, "CXDISC", 6) || t[6] < 0 || t[6] >= CX_DISC_MAX)
            {
                CX_WARN("[state] %s: 8 bytes more than this build writes", path);
                fclose(f);
                return -1;
            }
            discAt = t[6];
        }
        else if (rest != 0)
        {
            CX_WARN("[state] %s: %ld bytes more than this build writes", path, rest);
            fclose(f);
            return -1;
        }
        fseek(f, at, SEEK_SET);
    }
    r |= get(f, s->bus.ram, CX_RAM_ALLOC);
    r |= get(f, s->bus.l1, CX_L1_SIZE);
    r |= get(f, s->dsp.aram, 16 * 1024 * 1024);
    r |= get(f, &pendingLen, sizeof(pendingLen));
    if (!r && pendingLen > s->gpu.pendingCap)
    {
        u32 cap = pendingLen + 65536;
        u8 *b = (u8 *)realloc(s->gpu.pending, cap);
        if (b)
        {
            s->gpu.pending = b;
            s->gpu.pendingCap = cap;
        }
        else r = -1;
    }
    if (!r && pendingLen) r |= get(f, s->gpu.pending, pendingLen);
    r |= get(f, &gx, sizeof(gx));
    r |= get(f, s->gx->tmem, CX_TMEM_SIZE);
    r |= get(f, s->gx->color, CX_EFB_W * CX_EFB_H * 4);
    r |= get(f, s->gx->depth, CX_EFB_W * CX_EFB_H * 4);
    if (!r && g_cxWii)
    {
        wiiParts = cx_wii_state_parts(parts, 64, wiiVersion);
        for (k = 0; k < wiiParts; k++) wiiBytes += parts[k].size;
        wiiBuf = (u8 *)malloc(wiiBytes);
        r |= get(f, s->bus.ram + CX_MEM2_BASE, CX_MEM2_SIZE);
        if (!wiiBuf) r = -1;
        else r |= get(f, wiiBuf, wiiBytes);
    }
    fclose(f);
    if (r)
    {
        free(wiiBuf);
        return -1;
    }
    if (wiiBuf)
    {
        u32 o = 0;
        cx_wii_state_before_load();
        for (k = 0; k < wiiParts; k++)
        {
            memcpy(parts[k].p, wiiBuf + o, parts[k].size);
            o += parts[k].size;
        }
        free(wiiBuf);
        cx_wii_state_after_load(s, wiiVersion);
    }
    {
        CxGekko cpu = s->cpu;
        s->cpu = saved.cpu;
        s->cpu.bus = cpu.bus;
        s->cpu.onEvent = cpu.onEvent;
        s->cpu.eventCtx = cpu.eventCtx;
        s->cpu.ibat = cpu.ibat;
        s->cpu.dbat = cpu.dbat;
        s->cpu.stop = 0;
        s->cpu.lastFpRound = 0xFFFFFFFFu;
        s->cpu.fastFpu = cpu.fastFpu;
        cx_gekko_update_bats(&s->cpu);
        cx_gekko_vm_flush(&s->cpu, 1, 0);
    }
    s->pi = saved.pi;
    s->vi = saved.vi;
    s->si = saved.si;
    {
        u8 *rom = s->exi.rom;
        CxMemcard cards[2];
        memcpy(cards, s->exi.card, sizeof(cards));
        s->exi = saved.exi;
        s->exi.rom = rom;
        memcpy(s->exi.card, cards, sizeof(cards));
    }
    s->di = saved.di;
    s->ai = saved.ai;
    cx_vi_retime(s);
    cx_ai_retime(s);
    {
        u8 *aram = s->dsp.aram;
        s->dsp = saved.dsp;
        s->dsp.aram = aram;
    }
    if (g_cxWii && s->dsp.ucode == CX_UCODE_ZELDA && (s->dsp.zelda.flags & CX_ZELDA_NO_ARAM))
    {
        if (!s->dsp.ax.compressorPos)
        {
            s->dsp.ax.compressorPos = 0x90000800u;
            CX_WARN("[state] no Zelda sample base in this state (older build): %08X assumed", s->dsp.ax.compressorPos);
        }
        else
            CX_INFO("[state] Zelda sample base %08X", s->dsp.ax.compressorPos);
    }
    s->mi = saved.mi;
    {
        u8 *pending = s->gpu.pending;
        u32 cap = s->gpu.pendingCap;
        u64 (*clock)(void) = s->gpu.clock;
        CxGpuRing *ring = s->gpu.ring;
        int mode = s->gpu.mode;
        s->gpu = saved.gpu;
        s->gpu.ring = ring;
        s->gpu.mode = mode;
        s->gpu.pending = pending;
        s->gpu.pendingCap = cap;
        s->gpu.pendingLen = pendingLen;
        s->gpu.clock = clock;
        s->gpu.bpGen += 0x10000;
        s->gpu.cpGen += 0x10000;
    }
    memcpy(s->pads, saved.pads, sizeof(s->pads));
    s->rtcBase = saved.rtcBase;
    s->fixedRtc = saved.fixedRtc;
    s->frames = saved.frames;
    s->ntsc = saved.ntsc;
    {
        u32 *color = s->gx->color, *depth = s->gx->depth;
        u8 *tmem = s->gx->tmem;
        *s->gx = gx;
        s->gx->color = color;
        s->gx->depth = depth;
        s->gx->tmem = tmem;
        cx_gx_preload_reset();
        s->gx->xfRegGen += 0x10000;
        s->gx->vsDirtyMtx = ~0ull;
        s->gx->vsDirtyNrm = ~0u;
        s->gx->vsDirtyMisc = ~0u;
    }
    if (s->jit) cx_jit_reset(s->jit);
    if (discAt >= 0 && cx_di_disc_count() > 1 && discAt != cx_di_disc_index())
    {
        if (cx_di_put_disc(s, discAt)) CX_WARN("[state] made on disc %d, which cannot be opened", discAt + 1);
        else CX_INFO("[state] made on disc %d: that disc is in the drive", discAt + 1);
    }
    else if (discAt >= 0 && cx_di_disc_count() < 2)
        CX_WARN("[state] made on disc %d of this game, started here without its other discs", discAt + 1);
    cx_gpu_split_resync(s);
    cx_dsp_worker_loaded(s);
    return 0;
}
