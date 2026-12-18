// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_hw.h"

#include <string.h>

#include "../common/cx_log.h"

enum { WAITING = 0, RENDERING, WRITING_CMD, HALTED };

enum
{
    LIGHT_PROTOCOL = 0x04, SYNC_PER_FRAME = 0x40, NO_CMD_0D = 0x100, SUPPORTS_GBA_CRYPTO = 0x200,
    WEIRD_CMD_0C = 0x400, COMBINED_CMD_0D = 0x800
};

static const u32 DSP_INIT = 0xDCD10000u, DSP_SYNC = 0xDCD10004u, DSP_FRAME_END = 0xDCD10005u;

static u32 flags_for(u32 crc)
{
    switch (crc)
    {
    case 0x24B22038:
        return LIGHT_PROTOCOL | NO_CMD_0D | WEIRD_CMD_0C | CX_ZELDA_FOUR_MIXING_DESTS | CX_ZELDA_TINY_VPB |
               CX_ZELDA_VOLUME_EXPLICIT_STEP;
    case 0x6BA3B3EA: return LIGHT_PROTOCOL | NO_CMD_0D | CX_ZELDA_FOUR_MIXING_DESTS;
    case 0xDF059F68: case 0x4BE6A5CB: return LIGHT_PROTOCOL | NO_CMD_0D | SUPPORTS_GBA_CRYPTO;
    case 0x42F64AC4: return LIGHT_PROTOCOL | NO_CMD_0D | WEIRD_CMD_0C;
    case 0x267FD05A: case 0x56D36052: return SYNC_PER_FRAME | NO_CMD_0D;
    case 0x2FCDF1EC: return CX_ZELDA_MAKE_DOLBY_LOUDER;
    case 0x6CA33A6D: return CX_ZELDA_MAKE_DOLBY_LOUDER | COMBINED_CMD_0D;
    case 0xD643001F: case 0x6C3F6F94:
        return CX_ZELDA_NO_ARAM | CX_ZELDA_MAKE_DOLBY_LOUDER | COMBINED_CMD_0D;
    }
    return 0;
}

static void write32(CxZelda *z, u32 v)
{
    z->buf[z->wr] = v;
    z->wr = (z->wr + 1) & 63;
}

static u32 read32(CxZelda *z)
{
    u32 v;
    if (z->rd == z->wr) return 0;
    v = z->buf[z->rd];
    z->rd = (z->rd + 1) & 63;
    return v;
}

static int rendering(const CxZelda *z) { return z->curFrame != z->reqFrames; }

static void send_ack(CxSystem *s, int doneRendering, u16 sync)
{
    CxZelda *z = &s->dsp.zelda;
    if (z->flags & LIGHT_PROTOCOL)
    {
        cx_dsp_push_mail(s, 0x80000000u | (u32)(2 * ((sync >> 8) & 0x7F) + 0x62), 0, 0);
        return;
    }
    cx_dsp_push_mail(s, doneRendering ? DSP_FRAME_END : DSP_SYNC, 1, 0);
    if (!doneRendering) cx_dsp_push_mail(s, 0xF3550000u | sync, 0, 0);
}

static void render_audio(CxSystem *s)
{
    CxZelda *z = &s->dsp.zelda;
    if (!rendering(z)) return;
    cx_zelda_render_check(s);
    while (z->curFrame < z->reqFrames)
    {
        u32 voices = z->voicesPerFrame < 256 * 16 ? z->voicesPerFrame : 256 * 16;
        if (z->curVoice == 0) cx_zelda_prepare_frame(s);
        while (z->curVoice < voices)
        {
            if (z->curVoice >= z->syncMaxVoice) return;
            if (z->skip[z->curVoice >> 4] & (1u << (0xF - (z->curVoice & 0xF)))) cx_zelda_add_voice(s, (u16)z->curVoice);
            z->curVoice++;
        }
        if (!(z->flags & LIGHT_PROTOCOL)) send_ack(s, 0, (u16)(0xFF00 | z->curFrame));
        cx_zelda_finalize_frame(s);
        z->curVoice = 0;
        z->syncMaxVoice = 0;
        z->curFrame++;
    }
    if (!(z->flags & LIGHT_PROTOCOL))
    {
        send_ack(s, 1, 0);
        z->canExec = 0;
    }
    else
        z->state = WAITING;
}

static void run_pending(CxSystem *s)
{
    CxZelda *z = &s->dsp.zelda;
    if (rendering(z) || !z->canExec) return;
    while (z->pending)
    {
        u32 mail = read32(z), cmd, sync;
        if (!(mail & 0x80000000u)) continue;
        cmd = (mail >> 24) & 0x7F;
        sync = mail >> 16;
        z->pending--;
        switch (cmd)
        {
        case 0x00: case 0x0A: case 0x0B: case 0x0F:
            send_ack(s, 0, (u16)sync);
            break;
        case 0x03:
            if (!(z->flags & LIGHT_PROTOCOL)) send_ack(s, 0, (u16)sync);
            break;
        case 0x04: case 0x05: case 0x06: case 0x07: case 0x08: case 0x09:
            z->state = HALTED;
            return;
        case 0x01:
        {
            u32 vpb, tables, afc, reverb;
            z->voicesPerFrame = (u16)(mail & 0xFFFF);
            vpb = read32(z);
            tables = read32(z);
            afc = read32(z);
            reverb = read32(z);
            cx_zelda_setup(s, vpb, tables, afc, reverb);
            send_ack(s, 0, (u16)sync);
            break;
        }
        case 0x02:
            z->reqFrames = (mail >> 16) & 0xFF;
            z->r.outVolume = (u16)(mail & 0xFFFF);
            z->r.outL = read32(z);
            z->r.outR = read32(z);
            if (z->flags & COMBINED_CMD_0D)
            {
                read32(z);
                read32(z);
            }
            z->curFrame = 0;
            z->curVoice = 0;
            if (z->flags & LIGHT_PROTOCOL)
            {
                send_ack(s, 0, (u16)z->reqFrames);
                z->state = RENDERING;
            }
            else
                render_audio(s);
            return;
        case 0x0C:
            if (z->flags & (SUPPORTS_GBA_CRYPTO | WEIRD_CMD_0C)) read32(z);
            send_ack(s, 0, (u16)sync);
            break;
        case 0x0D:
            if (!(z->flags & NO_CMD_0D)) read32(z);
            send_ack(s, 0, (u16)sync);
            break;
        case 0x0E:
        {
            u32 v = read32(z);
            if (z->flags & CX_ZELDA_NO_ARAM)
            {
                if (s->dsp.ax.compressorPos != v) CX_INFO("[dsp] Zelda: sample base %08X", v);
                s->dsp.ax.compressorPos = v;
            }
            send_ack(s, 0, (u16)sync);
            break;
        }
        default:
            CX_WARN("[dsp] Zelda: unknown command %08X, halting", mail);
            z->state = HALTED;
            return;
        }
    }
}

void cx_zelda_init(CxSystem *s, u32 crc)
{
    CxZelda *z = &s->dsp.zelda;
    memset(z, 0, sizeof(*z));
    z->flags = flags_for(crc);
    z->canExec = 1;
    if (z->flags & LIGHT_PROTOCOL)
        cx_dsp_push_mail(s, 0x88881111u, 0, 0);
    else
    {
        cx_dsp_push_mail(s, DSP_INIT, 1, 0);
        cx_dsp_push_mail(s, 0xF3551111u, 0, 0);
    }
}

static void mail_default(CxSystem *s, u32 mail)
{
    CxZelda *z = &s->dsp.zelda;
    switch (z->state)
    {
    case WAITING:
        if (mail & 0x80000000u)
        {
            switch (mail & 0xFFFF)
            {
            case 1:
                z->canExec = 1;
                run_pending(s);
                s->dsp.axUploadSetup = 1;
                break;
            case 2:
                z->state = HALTED;
                cx_dsp_set_rom_ucode(s);
                break;
            case 3:
                z->canExec = 1;
                run_pending(s);
                break;
            default:
                z->state = HALTED;
                break;
            }
        }
        else if (!(mail & 0xFFFF))
            z->state = rendering(z) ? RENDERING : HALTED;
        else
        {
            z->state = WRITING_CMD;
            z->expected = mail & 0xFFFF;
        }
        break;
    case RENDERING:
        if (z->flags & SYNC_PER_FRAME)
        {
            int base = z->secondHalf ? 2 : 0;
            z->skip[base] = (u16)(mail >> 16);
            z->skip[base + 1] = (u16)mail;
            if (z->secondHalf) z->syncMaxVoice = 0xFFFF;
            render_audio(s);
            if (z->secondHalf) z->state = WAITING;
            z->secondHalf = !z->secondHalf;
        }
        else
        {
            z->syncMaxVoice = (((mail >> 16) & 0xF) + 1) << 4;
            z->skip[(mail >> 16) & 0xFF] = (u16)mail;
            render_audio(s);
            z->state = WAITING;
        }
        break;
    case WRITING_CMD:
        write32(z, mail);
        if (--z->expected == 0)
        {
            z->pending++;
            z->state = WAITING;
            run_pending(s);
        }
        break;
    case HALTED:
        break;
    }
}

static void mail_light(CxSystem *s, u32 mail)
{
    CxZelda *z = &s->dsp.zelda;
    int add = 1;
    switch (z->state)
    {
    case WAITING:
        write32(z, mail);
        switch ((mail >> 24) & 0x7F)
        {
        case 0x00: z->expected = 0; break;
        case 0x01: z->expected = 4; break;
        case 0x02: z->expected = 2; break;
        case 0x03: add = 0; break;
        case 0x0C:
            z->expected = (z->flags & SUPPORTS_GBA_CRYPTO) ? 1 : (z->flags & WEIRD_CMD_0C) ? 2 : 0;
            break;
        default:
            CX_WARN("[dsp] Zelda light: unknown command %08X", mail);
            break;
        }
        if (z->expected)
            z->state = WRITING_CMD;
        else if (add)
        {
            z->pending++;
            run_pending(s);
        }
        break;
    case WRITING_CMD:
        write32(z, mail);
        if (--z->expected == 0)
        {
            z->pending++;
            z->state = WAITING;
            run_pending(s);
        }
        break;
    case RENDERING:
        z->syncMaxVoice = 0xFFFFFFFFu;
        memset(z->skip, 0xFF, sizeof(z->skip));
        render_audio(s);
        cx_dsp_raise(s, 1u << 7);
        break;
    case HALTED:
        break;
    }
}

void cx_zelda_mail(CxSystem *s, u32 mail)
{
    if (s->dsp.zelda.flags & LIGHT_PROTOCOL) mail_light(s, mail);
    else mail_default(s, mail);
}
