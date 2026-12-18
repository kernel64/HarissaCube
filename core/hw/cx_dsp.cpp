// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_hw.h"
#include "../wii/cx_wii.h"
#include "../system/cx_split.h"

#include <string.h>

#include "../common/cx_atomic.h"
#include "../common/cx_log.h"

enum
{
    C_RESET = 1u << 0, C_ASSERT_INT = 1u << 1, C_HALT = 1u << 2, C_AID = 1u << 3, C_AID_MASK = 1u << 4,
    C_ARAM = 1u << 5, C_ARAM_MASK = 1u << 6, C_DSP = 1u << 7, C_DSP_MASK = 1u << 8, C_DMA_STATE = 1u << 9,
    C_INIT_CODE = 1u << 10, C_INIT = 1u << 11,
    C_EMU_MASK = 0x0C07
};

static const u32 DSP_INIT_MAIL = 0xDCD10000u, DSP_RESUME = 0xDCD10001u, DSP_YIELD = 0xDCD10002u,
                 DSP_DONE = 0xDCD10003u;

static void update_interrupts(CxSystem *s)
{
    u16 c = s->dsp.control;
    cx_pi_set_interrupt(s, CX_INT_DSP, ((c >> 1) & c & (C_DSP | C_ARAM | C_AID)) != 0);
}

static void raise_now(CxSystem *s, u16 bits)
{
    s->dsp.control |= bits & (C_DSP | C_ARAM | C_AID);
    update_interrupts(s);
}

static CxDspWorker *s_w;

static int worker_on(const CxSystem *s) { return s_w && s_w->sys == s; }
int g_cxAxLatency = 500000;
int g_cxDspLog;
int g_cxAxWorker = 1;

static void raise_later(CxSystem *s, u16 bits, u64 cycles)
{
    u64 when = s->cpu.cycles + cycles;
    if (worker_on(s) && (!s->dsp.pendingIntBits || when < s_w->intWhen)) s_w->intWhen = when;
    s->dsp.pendingIntBits |= bits;
    if (s->cpu.sched.when[CX_EV_DSP_INT] > when) cx_sched_set(&s->cpu.sched, CX_EV_DSP_INT, when);
}

enum { WOUT_MAIL, WOUT_RAISE, WOUT_ROM };

static void worker_out(CxDspWorker *w, u32 kind, u32 val, u32 irq)
{
    u32 i = w->outWr % CX_DSPW_OUT;
    while (w->outWr - w->outRd >= CX_DSPW_OUT - 1) w->yield(w->user);
    w->outKind[i] = kind;
    w->outVal[i] = val;
    w->outInt[i] = irq;
    w->outWr++;
}

static void push_mail(CxSystem *s, u32 mail, int interrupt, u64 cyclesLater);

void cx_dsp_push_mail(CxSystem *s, u32 mail, int interrupt, u64 cyclesLater)
{
    if (worker_on(s) && s_w->capturing)
    {
        worker_out(s_w, WOUT_MAIL, mail, (u32)interrupt);
        return;
    }
    push_mail(s, mail, interrupt, cyclesLater);
}

void cx_dsp_raise(CxSystem *s, u16 bits)
{
    if (worker_on(s) && s_w->capturing)
    {
        worker_out(s_w, WOUT_RAISE, bits, 0);
        return;
    }
    raise_now(s, bits);
}

static void push_mail(CxSystem *s, u32 mail, int interrupt, u64 cyclesLater)
{
    CxDSP *d = &s->dsp;
    if (d->mailCount == 32)
    {
        CX_WARN("[dsp] mail queue full, %08X dropped", mail);
        return;
    }
    if (interrupt)
    {
        if (d->mailCount == 0) raise_later(s, C_DSP, cyclesLater);
        else d->mailInt[d->mailHead] = 1;
    }
    d->mail[(d->mailHead + d->mailCount) & 31] = mail;
    d->mailInt[(d->mailHead + d->mailCount) & 31] = 0;
    d->mailCount++;
}

static u16 read_mail_hi(CxSystem *s)
{
    CxDSP *d = &s->dsp;
    if (!d->halted && d->mailCount) d->lastMail = d->mail[d->mailHead];
    return (u16)(d->lastMail >> 16);
}

static u16 read_mail_lo(CxSystem *s)
{
    CxDSP *d = &s->dsp;
    if (!d->halted && d->mailCount)
    {
        int irq = d->mailInt[d->mailHead];
        d->lastMail = d->mail[d->mailHead];
        d->mailHead = (d->mailHead + 1) & 31;
        d->mailCount--;
        if (irq) raise_now(s, C_DSP);
    }
    d->lastMail &= ~0x80000000u;
    return (u16)d->lastMail;
}

static u32 hash_ector(const u8 *p, u32 len)
{
    u32 crc = 0, i;
    for (i = 0; i < len; i++)
    {
        crc ^= p[i];
        crc = (crc << 3) | (crc >> 29);
    }
    return crc;
}

static void worker_deliver(CxSystem *s, int all);
static int s_delivering;

static void set_ucode(CxSystem *s, int kind, u32 crc)
{
    CxDSP *d = &s->dsp;
    if (g_cxDspLog > 0)
    {
        g_cxDspLog--;
        CX_INFO("[dsp] microcode %d -> %d frame %llu", s->dsp.ucode, kind, (unsigned long long)s->frames);
    }
    if (worker_on(s) && !s_delivering)
    {
        s_w->syncs++;
        worker_deliver(s, 1);
    }
    d->mailCount = 0;
    d->pendingIntBits &= (u16)~C_DSP;
    d->ucode = kind;
    d->ucodeCrc = crc;
    d->romNextParam = 0;
    d->axState = 0;
    d->axUploadSetup = 0;
    d->axUploadSteps = 0;
    switch (kind)
    {
    case CX_UCODE_ROM: push_mail(s, 0x8071FEEDu, 0, 0); break;
    case CX_UCODE_INIT: push_mail(s, 0x80544348u, 0, 0); break;
    case CX_UCODE_CARD: push_mail(s, DSP_INIT_MAIL, 0, 0); break;
    case CX_UCODE_ZELDA: cx_zelda_init(s, crc); break;
    default: push_mail(s, DSP_INIT_MAIL, 1, 0); break;
    }
}

static int ucode_kind(u32 crc)
{
    switch (crc)
    {
    case 0x65D6CC6F: return CX_UCODE_CARD;
    case 0xDD7E72D5: return CX_UCODE_GBA;
    case 0x86840740: case 0x6CA33A6D: case 0x6BA3B3EA: case 0x24B22038: case 0x2FCDF1EC: case 0xDF059F68:
    case 0x4BE6A5CB: case 0x267FD05A: case 0x42F64AC4: case 0x56D36052:
    case 0xD643001F: case 0x6C3F6F94:
        return CX_UCODE_ZELDA;
    case 0x3AD3B7AC: case 0x3DAF59B9: case 0x4E8A8B21: case 0x07F88145: case 0xE2136399:
    case 0x4CC52064: case 0x347112BA: case 0xD9C4BF34: case 0xADBC06BD: case 0xFA450138: case 0x7699AF32:
        return CX_UCODE_AX;
    }
    return CX_UCODE_UNKNOWN;
}

void cx_dsp_set_rom_ucode(CxSystem *s)
{
    if (worker_on(s) && s_w->capturing)
    {
        worker_out(s_w, WOUT_ROM, 0, 0);
        return;
    }
    set_ucode(s, CX_UCODE_ROM, 0);
}

static void worker_deliver(CxSystem *s, int all)
{
    CxDspWorker *w = s_w;
    s_delivering = 1;
    while (w->delivered != w->inWr && (all || w->inWhen[w->delivered % CX_DSPW_QUEUE] <= s->cpu.cycles))
    {
        u32 i = w->delivered, end, k;
        if ((s32)(w->done - (i + 1)) < 0)
        {
            u64 t0 = w->clock ? w->clock() : 0;
            w->waits++;
            while ((s32)(w->done - (i + 1)) < 0)
            {
                if (w->sleeping) w->kick(w->user);
                w->yield(w->user);
            }
            if (w->clock) w->waitTicks += w->clock() - t0;
        }
        cx_lwsync();
        end = w->outEnd[i % CX_DSPW_QUEUE];
        for (k = w->outRd; k != end; k++)
        {
            u32 o = k % CX_DSPW_OUT;
            switch (w->outKind[o])
            {
            case WOUT_MAIL: push_mail(s, w->outVal[o], (int)w->outInt[o], 0); break;
            case WOUT_RAISE: raise_now(s, (u16)w->outVal[o]); break;
            case WOUT_ROM: set_ucode(s, CX_UCODE_ROM, 0); break;
            }
        }
        cx_lwsync();
        w->outRd = end;
        w->delivered = i + 1;
    }
    s_delivering = 0;
}

static void worker_schedule(CxSystem *s)
{
    CxDspWorker *w = s_w;
    u64 next = ~0ull;
    if (w->delivered != w->inWr) next = w->inWhen[w->delivered % CX_DSPW_QUEUE];
    if (s->dsp.pendingIntBits && w->intWhen < next) next = w->intWhen;
    if (next != ~0ull) cx_sched_set(&s->cpu.sched, CX_EV_DSP_INT, next);
}

static void worker_queue2(CxSystem *s, u32 kind, u32 mail, u32 arg)
{
    CxDspWorker *w = s_w;
    u64 when = ((s->cpu.cycles + (kind == 1 ? (u64)g_cxAxLatency : (u64)w->latency)) | (u64)(w->window - 1)) + 1;
    u32 i = w->inWr;
    if (i - w->delivered >= CX_DSPW_QUEUE)
    {
        w->inWhen[w->delivered % CX_DSPW_QUEUE] = 0;
        worker_deliver(s, 0);
    }
    w->inMail[i % CX_DSPW_QUEUE] = mail;
    w->inArg[i % CX_DSPW_QUEUE] = arg;
    w->inKind[i % CX_DSPW_QUEUE] = (u8)kind;
    w->inWhen[i % CX_DSPW_QUEUE] = when;
    cx_lwsync();
    w->inWr = i + 1;
    cx_sync();
    if (w->sleeping)
    {
        w->kicks++;
        w->kick(w->user);
    }
    w->mails++;
    if (s->cpu.sched.when[CX_EV_DSP_INT] > when) cx_sched_set(&s->cpu.sched, CX_EV_DSP_INT, when);
}

u32 cx_dsp_worker_run(CxDspWorker *w)
{
    u32 n = 0;
    u64 t0 = w->clock ? w->clock() : 0;
    while (w->done != w->inWr)
    {
        u32 i = w->done;
        cx_lwsync();
        w->capturing = 1;
        if (w->inKind[i % CX_DSPW_QUEUE] == 1)
        {
            cx_ax_command_list(w->sys, w->inMail[i % CX_DSPW_QUEUE], w->inArg[i % CX_DSPW_QUEUE]);
            cx_dsp_push_mail(w->sys, DSP_YIELD, 1, 2500);
        }
        else
            cx_zelda_mail(w->sys, w->inMail[i % CX_DSPW_QUEUE]);
        w->capturing = 0;
        w->outEnd[i % CX_DSPW_QUEUE] = w->outWr;
        cx_lwsync();
        w->done = i + 1;
        n++;
    }
    if (n && w->clock) w->ticks += w->clock() - t0;
    return n;
}

void cx_dsp_worker_sync(CxSystem *s)
{
    if (!worker_on(s)) return;
    s_w->syncs++;
    if (s_w->delivered != s_w->inWr) s_w->syncWaits++;
    worker_deliver(s, 1);
    worker_schedule(s);
}

void cx_dsp_worker_loaded(CxSystem *s)
{
    if (!worker_on(s)) return;
    s_w->intWhen = s->cpu.sched.when[CX_EV_DSP_INT];
}

int cx_dsp_worker_begin(CxSystem *s, CxDspWorker *w, u32 latency, u32 window)
{
    if (s_w || !w->kick || !w->yield) return -1;
    w->sys = s;
    w->inWr = w->done = w->delivered = 0;
    w->outWr = w->outRd = 0;
    w->latency = latency ? latency : 40000;
    w->window = window && !(window & (window - 1)) ? window : 16384;
    w->intWhen = s->cpu.sched.when[CX_EV_DSP_INT];
    w->capturing = 0;
    w->sleeping = 0;
    w->ticks = w->mails = w->waits = 0;
    s_w = w;
    return 0;
}

void cx_dsp_worker_end(CxSystem *s)
{
    if (!worker_on(s)) return;
    cx_dsp_worker_sync(s);
    s_w = NULL;
}

static void boot_hashed(CxSystem *s, u32 ramAddr, u32 len, const char *how)
{
    u32 crc = hash_ector(cx_ram(s, ramAddr), len);
    int kind = ucode_kind(crc);
    static const char *names[] = { "ROM", "INIT", "AX", "CARD", "Zelda", "GBA", "unknown (as AX)" };
    CX_INFO("[dsp] %s microcode %08X: %s", how, crc, names[kind]);
    if (kind == CX_UCODE_GBA) CX_WARN("[dsp] %s microcode not emulated yet: handled as AX", names[kind]);
    set_ucode(s, kind, crc);
}

static void rom_mail(CxSystem *s, u32 mail)
{
    CxDSP *d = &s->dsp;
    if (d->romNextParam == 0)
    {
        if ((mail & 0xFFFF0000u) != 0x80F30000u) push_mail(s, 0xFEEE0000u | (mail & 0xFFFF), 0, 0);
        else d->romNextParam = mail;
        return;
    }
    switch (d->romNextParam)
    {
    case 0x80F3A001: d->romRamAddr = mail; break;
    case 0x80F3A002: d->romLength = mail & 0xFFFF; break;
    case 0x80F3D001:
        boot_hashed(s, d->romRamAddr, d->romLength, "boots");
        return;
    }
    d->romNextParam = 0;
}

static void prepare_boot(CxSystem *s, u32 mail)
{
    CxDSP *d = &s->dsp;
    if (d->axUploadSteps == 3) d->axUploadIramAddr = mail;
    if (d->axUploadSteps == 4) d->axUploadIramSize = mail & 0xFFFF;
    if (++d->axUploadSteps == 10)
    {
        d->axUploadSteps = 0;
        d->axUploadSetup = 0;
        boot_hashed(s, d->axUploadIramAddr, d->axUploadIramSize, "switches to");
    }
}

static void ax_mail(CxSystem *s, u32 mail)
{
    CxDSP *d = &s->dsp;
    if (worker_on(s) && s_w->delivered != s_w->inWr) cx_dsp_worker_sync(s);
    switch (d->axState)
    {
    case 0:
        if ((mail & 0xFFFF0000u) == 0xBABE0000u)
        {
            d->axCmdlistSize = (int)(mail & 0xFFFF);
            d->axState = 1;
        }
        else
            CX_WARN("[dsp] AX: unexpected mail %08X", mail);
        break;
    case 1:
        d->axState = 2;
        if ((d->ucode == CX_UCODE_AX || d->ucode == CX_UCODE_UNKNOWN) && worker_on(s) && g_cxAxWorker)
        {
            worker_queue2(s, 1, mail & (g_cxWii ? 0x1FFFFFFFu : 0x01FFFFFFu), (u32)d->axCmdlistSize);
            break;
        }
        if (d->ucode == CX_UCODE_AX || d->ucode == CX_UCODE_UNKNOWN) cx_ax_command_list(s, mail & (g_cxWii ? 0x1FFFFFFFu : 0x01FFFFFFu), (u32)d->axCmdlistSize);
        push_mail(s, DSP_YIELD, 1, 2500);
        break;
    case 2:
        if ((mail & 0xFFFF0000u) != 0xCDD10000u) mail = 0xCDD10000u | (mail & 0xFFFF);
        switch (mail & 0xFFFF)
        {
        case 0:
            push_mail(s, DSP_RESUME, 1, 0);
            d->axState = 0;
            break;
        case 1:
            d->axUploadSetup = 1;
            d->axState = 0;
            break;
        case 2:
            set_ucode(s, CX_UCODE_ROM, 0);
            break;
        case 3:
            d->axState = 0;
            break;
        default:
            CX_WARN("[dsp] AX: unknown task mail %08X", mail);
            break;
        }
        break;
    }
}

static void mail_to_dsp(CxSystem *s, u32 mail)
{
    if (g_cxDspLog > 0)
    {
        g_cxDspLog--;
        CX_INFO("[dsp] mail %08X ucode %d frame %llu cycle %llu", mail, s->dsp.ucode, (unsigned long long)s->frames,
                (unsigned long long)s->cpu.cycles);
    }
    if (s->dsp.axUploadSetup && s->dsp.ucode != CX_UCODE_ROM)
    {
        prepare_boot(s, mail);
        return;
    }
    switch (s->dsp.ucode)
    {
    case CX_UCODE_ROM: rom_mail(s, mail); break;
    case CX_UCODE_INIT: break;
    case CX_UCODE_ZELDA:
        if (!worker_on(s)) cx_zelda_mail(s, mail);
        else if ((mail >> 16) == 0xCDD1u && ((mail & 0xFFFF) == 1 || (mail & 0xFFFF) == 2))
        {
            cx_dsp_worker_sync(s);
            cx_zelda_mail(s, mail);
        }
        else
            worker_queue2(s, 0, mail, 0);
        break;
    case CX_UCODE_CARD:
        push_mail(s, DSP_DONE, 0, 0);
        set_ucode(s, CX_UCODE_ROM, 0);
        raise_later(s, C_DSP, 100);
        break;
    default: ax_mail(s, mail); break;
    }
}

static void aram_dma(CxSystem *s)
{
    CxDSP *d = &s->dsp;
    u32 count = d->aramCount & 0x03FFFFE0, toRam = (d->aramCount >> 31) & 1;
    u32 mm = d->aramMMAddr & 0x03FFFFE0, ar = d->aramARAddr & 0x03FFFFE0, i;
    d->control |= C_DMA_STATE;
    if (toRam)
    {
        g_cxCodeSrc = CX_CODE_SRC_ARAM;
        cx_bus_code_written(&s->bus, mm, count);
        g_cxCodeSrc = 0;
    }
    if (g_cxWii)
    {
        static int told;
        if (!told) { told = 1; CX_INFO("[dsp] ARAM DMA in Wii mode (MEM2 side): %u bytes, %s, ARAM %08X, RAM %08X", count, toRam ? "to RAM" : "from RAM", ar, mm); }
        if (!toRam)
        {
            g_cxCodeSrc = CX_CODE_SRC_ARAM;
            cx_bus_code_written(&s->bus, 0x10000000u + (ar & 0x03FFFFE0), count);
            g_cxCodeSrc = 0;
        }
        for (i = 0; i < count; i++)
        {
            u8 *m2 = cx_ram(s, 0x10000000u + ((ar + i) & 0x03FFFFFF));
            if (toRam) *cx_ram(s, mm + i) = *m2;
            else *m2 = *cx_ram(s, mm + i);
        }
    }
    else
    for (i = 0; i < count; i++)
    {
        u32 a = (ar + i) & 0x03FFFFFF;
        if (a >= 0x01000000) continue;
        if (toRam) *cx_ram(s, mm + i) = d->aram[a];
        else d->aram[a] = *cx_ram(s, mm + i);
    }
    if (toRam) cx_bus_mark(&s->bus, mm & 0x01FFFFE0, count);
    if (toRam && g_cxSplitOn) cx_split_bulk(s, mm & 0x01FFFFE0, count);
    d->aramMMAddr = mm + count;
    d->aramARAddr = ar + count;
    d->aramCount &= 0x80000000u;
    cx_sched_set(&s->cpu.sched, CX_EV_ARAM, s->cpu.cycles + (u64)(count / 32) * 246 + 1);
}

int cx_dsp_aram_busy(const CxSystem *s) { return (s->dsp.control & C_DMA_STATE) != 0; }
int cx_dsp_no_mail(const CxSystem *s) { return s->dsp.halted || !s->dsp.mailCount; }

static u64 audio_block_cycles(CxSystem *s)
{
    return cx_hz() * 8 / ((s->ai.control & (1u << 6)) ? 32000 : 48000);
}

static void audio_block(CxSystem *s)
{
    CxDSP *d = &s->dsp;
    if (s->audioSink && ((d->audioControl & 0x8000) || s->di.stream))
    {
        u32 rate = (s->ai.control & (1u << 6)) ? 32000 : 48000;
        s32 lr[16];
        u8 *o = s->audioStage + s->audioStageLen;
        int k;
        memset(lr, 0, sizeof(lr));
        if ((d->audioControl & 0x8000) &&
            (!g_cxWii || (d->audioCurrent & 0x1FFFFFFFu) < 0x01800000u ||
             ((d->audioCurrent & 0x1FFFFFFFu) >= 0x10000000u && (d->audioCurrent & 0x1FFFFFFFu) < 0x14000000u)))
        {
            const u8 *b = cx_ram(s, d->audioCurrent & (g_cxWii ? 0x1FFFFFE0u : 0x01FFFFE0u));
            for (k = 0; k < 8; k++)
            {
                lr[2 * k] = (s16)cx_load_be16(b + 4 * k + 2);
                lr[2 * k + 1] = (s16)cx_load_be16(b + 4 * k);
            }
        }
        cx_di_stream_mix(s, lr, 8, rate);
        if (g_cxWii) cx_wii_speaker_mix(lr, 8, rate);
        for (k = 0; k < 16; k++)
        {
            s32 v = lr[k] < -0x8000 ? -0x8000 : lr[k] > 0x7FFF ? 0x7FFF : lr[k];
            cx_store_be16(o + 2 * k, (u16)v);
        }
        s->audioStageLen += 32;
        if (s->audioStageLen == sizeof(s->audioStage))
        {
            s->audioSink(s->audioUser, s->audioStage, s->audioStageLen, rate);
            s->audioStageLen = 0;
        }
    }
    if (d->audioControl & 0x8000)
    {
        if (d->audioBlocksLeft) d->audioBlocksLeft--;
        if (d->audioBlocksLeft == 0)
        {
            d->audioCurrent = d->audioSource;
            d->audioBlocksLeft = d->audioControl & 0x7FFF;
            raise_now(s, C_AID);
        }
        else
            d->audioCurrent += 32;
    }
}

static u32 audio_batch(const CxSystem *s)
{
    const CxDSP *d = &s->dsp;
    if (!(d->audioControl & 0x8000)) return 16;
    if (d->audioBlocksLeft <= 1) return 1;
    return d->audioBlocksLeft < 16 ? d->audioBlocksLeft : 16;
}

void cx_dsp_audio_catch_up(CxSystem *s)
{
    u64 t = audio_block_cycles(s), when = s->cpu.sched.when[CX_EV_AUDIO_DMA], last, done, n;
    u32 k = audio_batch(s);
    if (when == CX_NEVER || when < (u64)k * t) return;
    last = when - (u64)k * t;
    if (s->cpu.cycles <= last) return;
    done = (s->cpu.cycles - last) / t;
    if (done >= k) return;
    if (!done) return;
    for (n = 0; n < done; n++) audio_block(s);
    last += done * t;
    cx_sched_set(&s->cpu.sched, CX_EV_AUDIO_DMA, last + (u64)audio_batch(s) * t);
}

void cx_dsp_audio_rate_changed(CxSystem *s)
{
    cx_sched_set(&s->cpu.sched, CX_EV_AUDIO_DMA, s->cpu.cycles + (u64)audio_batch(s) * audio_block_cycles(s));
}

void cx_dsp_event(CxSystem *s, int ev)
{
    CxDSP *d = &s->dsp;
    switch (ev)
    {
    case CX_EV_DSP_INT:
    {
        u16 bits = d->pendingIntBits;
        if (worker_on(s))
        {
            worker_deliver(s, 0);
            bits = d->pendingIntBits;
            if (bits && s_w->intWhen <= s->cpu.cycles)
            {
                d->pendingIntBits = 0;
                raise_now(s, bits);
            }
            worker_schedule(s);
            break;
        }
        d->pendingIntBits = 0;
        raise_now(s, bits);
        break;
    }
    case CX_EV_ARAM:
        d->control &= ~C_DMA_STATE;
        raise_now(s, C_ARAM);
        break;
    case CX_EV_AUDIO_DMA:
    {
        u32 k = audio_batch(s), n;
        for (n = 0; n < k; n++) audio_block(s);
        cx_sched_set(&s->cpu.sched, CX_EV_AUDIO_DMA, s->cpu.cycles + (u64)audio_batch(s) * audio_block_cycles(s));
        break;
    }
    }
}

void cx_dsp_reset(CxSystem *s)
{
    CxDSP *d = &s->dsp;
    cx_dsp_worker_sync(s);
    u8 *aram = d->aram;
    memset(d, 0, sizeof(*d));
    d->aram = aram;
    if (aram) memset(aram, 0, 16 << 20);
    d->aramMode = 1;
    d->aramRefresh = 156;
    d->control = C_HALT | C_INIT;
    d->halted = 1;
    set_ucode(s, CX_UCODE_ROM, 0);
    cx_sched_set(&s->cpu.sched, CX_EV_AUDIO_DMA, s->cpu.cycles + (u64)audio_batch(s) * audio_block_cycles(s));
}

static u16 dsp_read(CxSystem *s, u32 off)
{
    CxDSP *d = &s->dsp;
    switch (off)
    {
    case 0x00: return (u16)(d->cpuMailbox >> 16);
    case 0x02: return (u16)d->cpuMailbox;
    case 0x04: return read_mail_hi(s);
    case 0x06: return read_mail_lo(s);
    case 0x0A:
        if ((d->control & C_INIT_CODE) && cx_gekko_tb(&s->cpu) >= d->initCodeClearTb) d->control &= ~C_INIT_CODE;
        return d->control;
    case 0x12: return d->aramInfo;
    case 0x16: return d->aramMode;
    case 0x1A: return d->aramRefresh;
    case 0x20: return (u16)(d->aramMMAddr >> 16);
    case 0x22: return (u16)d->aramMMAddr;
    case 0x24: return (u16)(d->aramARAddr >> 16);
    case 0x26: return (u16)d->aramARAddr;
    case 0x28: return (u16)(d->aramCount >> 16);
    case 0x2A: return (u16)d->aramCount;
    case 0x30: return (u16)(d->audioSource >> 16);
    case 0x32: return (u16)d->audioSource;
    case 0x36: return d->audioControl;
    case 0x3A:
        cx_dsp_audio_catch_up(s);
        return (u16)(d->audioBlocksLeft > 0 ? d->audioBlocksLeft - 1 : 0);
    }
    return 0;
}

static void dsp_write(CxSystem *s, u32 off, u16 v)
{
    CxDSP *d = &s->dsp;
    switch (off)
    {
    case 0x00: d->cpuMailbox = (d->cpuMailbox & 0xFFFF) | ((u32)v << 16); break;
    case 0x02:
        d->cpuMailbox = (d->cpuMailbox & 0xFFFF0000u) | v;
        mail_to_dsp(s, d->cpuMailbox);
        d->cpuMailbox &= 0x7FFFFFFFu;
        break;
    case 0x0A:
    {
        u16 emu = (u16)(v & C_EMU_MASK);
        if ((d->control & C_HALT) != (emu & C_HALT)) d->halted = (emu & C_HALT) != 0;
        if (emu & C_RESET)
        {
            set_ucode(s, CX_UCODE_ROM, 0);
            emu &= ~C_RESET;
            d->audioControl = 0;
        }
        if ((d->control & C_INIT) && !(emu & C_INIT))
        {
            set_ucode(s, CX_UCODE_INIT, 0);
            emu |= C_INIT_CODE;
            d->initCodeClearTb = cx_gekko_tb(&s->cpu) + 130;
        }
        d->control = (u16)((d->control & ~C_EMU_MASK & (C_AID | C_ARAM | C_DSP | C_DMA_STATE)) | emu |
                           (v & (C_AID_MASK | C_ARAM_MASK | C_DSP_MASK)));
        if (v & C_AID) d->control &= ~C_AID;
        if (v & C_ARAM) d->control &= ~C_ARAM;
        if (v & C_DSP) d->control &= ~C_DSP;
        update_interrupts(s);
        break;
    }
    case 0x12: d->aramInfo = (u16)(v & 0x7F); break;
    case 0x1A: d->aramRefresh = (u16)(v & 0x7FF); break;
    case 0x20: d->aramMMAddr = (d->aramMMAddr & 0xFFFF) | ((u32)(v & 0x3FF) << 16); break;
    case 0x22: d->aramMMAddr = (d->aramMMAddr & 0xFFFF0000u) | (v & 0xFFE0); break;
    case 0x24: d->aramARAddr = (d->aramARAddr & 0xFFFF) | ((u32)(v & 0x3FF) << 16); break;
    case 0x26: d->aramARAddr = (d->aramARAddr & 0xFFFF0000u) | (v & 0xFFE0); break;
    case 0x28: d->aramCount = (d->aramCount & 0xFFFF) | ((u32)(v & 0x83FF) << 16); break;
    case 0x2A:
        d->aramCount = (d->aramCount & 0xFFFF0000u) | (v & 0xFFE0);
        aram_dma(s);
        break;
    case 0x30: d->audioSource = (d->audioSource & 0xFFFF) | ((u32)(v & (g_cxWii ? 0x1FFF : 0x3FF)) << 16); break;
    case 0x32: d->audioSource = (d->audioSource & 0xFFFF0000u) | (v & 0xFFE0); break;
    case 0x36:
    {
        int wasOn;
        u64 t = audio_block_cycles(s), when;
        cx_dsp_audio_catch_up(s);
        when = s->cpu.sched.when[CX_EV_AUDIO_DMA];
        wasOn = (d->audioControl & 0x8000) != 0;
        if (when != CX_NEVER && when >= (u64)audio_batch(s) * t)
        {
            u64 last = when - (u64)audio_batch(s) * t;
            d->audioControl = v;
            if (!wasOn && (v & 0x8000))
            {
                d->audioCurrent = d->audioSource;
                d->audioBlocksLeft = v & 0x7FFF;
                raise_later(s, C_AID, 200);
            }
            when = last + (u64)audio_batch(s) * t;
            if (when <= s->cpu.cycles) when = s->cpu.cycles + 1;
            cx_sched_set(&s->cpu.sched, CX_EV_AUDIO_DMA, when);
            break;
        }
        d->audioControl = v;
        if (!wasOn && (v & 0x8000))
        {
            d->audioCurrent = d->audioSource;
            d->audioBlocksLeft = v & 0x7FFF;
            raise_later(s, C_AID, 200);
        }
        break;
    }
    }
}

static u32 dsp_mmio_read(void *ctx, u32 addr, int size)
{
    return cx_mmio16_read((CxSystem *)ctx, addr, size, dsp_read);
}

static void dsp_mmio_write(void *ctx, u32 addr, u32 value, int size)
{
    cx_mmio16_write((CxSystem *)ctx, addr, value, size, dsp_read, dsp_write);
}

void cx_dsp_map(CxSystem *s)
{
    cx_bus_map_mmio(&s->bus, 0x0C005000, 0x400, dsp_mmio_read, dsp_mmio_write, s);
}
