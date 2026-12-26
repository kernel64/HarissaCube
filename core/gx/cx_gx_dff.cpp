// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_gx_dff.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../common/cx_endian.h"
#include "../common/cx_log.h"
#include "../hw/cx_hw.h"
#include "cx_gx.h"

void (*g_cxGxCopyHook)(struct CxSystem *s, int after);
int g_cxDffEarly = -1;

enum
{
    DFF_ID = 0x0D01F1F0u, DFF_VERSION = 6, DFF_MIN_LOADER = 1,
    DFF_HEADER = 128, DFF_FRAME = 64, DFF_UPDATE = 24
};

static u32 le32(const u8 *p) { return p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24); }
static u64 le64(const u8 *p) { return le32(p) | ((u64)le32(p + 4) << 32); }
static void put32(u8 *p, u32 v)
{
    p[0] = (u8)v;
    p[1] = (u8)(v >> 8);
    p[2] = (u8)(v >> 16);
    p[3] = (u8)(v >> 24);
}
static void put64(u8 *p, u64 v)
{
    put32(p, (u32)v);
    put32(p + 4, (u32)(v >> 32));
}

static void set_err(char *err, u32 size, const char *msg)
{
    if (!err || !size) return;
    strncpy(err, msg, size - 1);
    err[size - 1] = 0;
}

int cx_dff_init(CxDff *d)
{
    memset(d, 0, sizeof(*d));
    d->version = DFF_VERSION;
    d->mem1 = 0x01800000u;
    d->mem2 = 0x04000000u;
    memcpy(d->gameId, "00000000", 8);
    d->tmem = (u8 *)calloc(1, CX_DFF_TMEM);
    return d->tmem ? 0 : -1;
}

void cx_dff_free(CxDff *d)
{
    u32 i, k;
    for (i = 0; i < d->numFrames; i++)
    {
        CxDffFrame *f = &d->frames[i];
        for (k = 0; k < f->numUpdates; k++) free(f->updates[k].data);
        free(f->updates);
        free(f->fifo);
    }
    free(d->frames);
    free(d->tmem);
    memset(d, 0, sizeof(*d));
}

CxDffFrame *cx_dff_add_frame(CxDff *d, u32 fifoStart, u32 fifoEnd)
{
    CxDffFrame *f;
    if (d->numFrames == d->capFrames)
    {
        u32 cap = d->capFrames ? d->capFrames * 2 : 4;
        CxDffFrame *n = (CxDffFrame *)realloc(d->frames, cap * sizeof(CxDffFrame));
        if (!n) return NULL;
        d->frames = n;
        d->capFrames = cap;
    }
    f = &d->frames[d->numFrames++];
    memset(f, 0, sizeof(*f));
    f->fifoStart = fifoStart;
    f->fifoEnd = fifoEnd;
    return f;
}

int cx_dff_frame_bytes(CxDffFrame *f, const void *p, u32 n)
{
    if (f->fifoSize + n > f->fifoCap)
    {
        u32 cap = f->fifoCap ? f->fifoCap : 4096;
        u8 *b;
        while (cap < f->fifoSize + n) cap *= 2;
        b = (u8 *)realloc(f->fifo, cap);
        if (!b) return -1;
        f->fifo = b;
        f->fifoCap = cap;
    }
    memcpy(f->fifo + f->fifoSize, p, n);
    f->fifoSize += n;
    return 0;
}

static CxDffUpdate *add_update(CxDffFrame *f)
{
    if (f->numUpdates == f->capUpdates)
    {
        u32 cap = f->capUpdates ? f->capUpdates * 2 : 8;
        CxDffUpdate *n = (CxDffUpdate *)realloc(f->updates, cap * sizeof(CxDffUpdate));
        if (!n) return NULL;
        f->updates = n;
        f->capUpdates = cap;
    }
    return &f->updates[f->numUpdates++];
}

int cx_dff_frame_update(CxDffFrame *f, u32 addr, const void *p, u32 n, u32 type)
{
    CxDffUpdate *u = add_update(f);
    if (!u) return -1;
    u->fifoPos = f->fifoSize;
    u->addr = addr;
    u->size = n;
    u->type = type;
    u->data = (u8 *)malloc(n ? n : 1);
    if (!u->data)
    {
        f->numUpdates--;
        return -1;
    }
    memcpy(u->data, p, n);
    return 0;
}

static int read_at(FILE *fp, u64 off, void *dst, u32 n)
{
    if (!n) return 0;
    if (fseek(fp, (long)off, SEEK_SET)) return -1;
    return fread(dst, 1, n, fp) == n ? 0 : -1;
}

static int read_words(FILE *fp, u64 off, u32 count, u32 max, u32 *dst)
{
    u8 *buf;
    u32 i, n = count < max ? count : max;
    if (!n) return 0;
    buf = (u8 *)malloc(n * 4);
    if (!buf) return -1;
    if (read_at(fp, off, buf, n * 4))
    {
        free(buf);
        return -1;
    }
    for (i = 0; i < n; i++) dst[i] = le32(buf + 4 * i);
    free(buf);
    return 0;
}

int cx_dff_peek_flags(const char *path, u32 *flags)
{
    u8 h[DFF_HEADER];
    FILE *fp = fopen(path, "rb");
    int ok;
    if (!fp) return -1;
    ok = fread(h, 1, DFF_HEADER, fp) == DFF_HEADER && le32(h) == DFF_ID;
    fclose(fp);
    if (!ok) return -1;
    *flags = le32(h + 72);
    return 0;
}

int cx_dff_load(CxDff *d, const char *path, char *err, u32 errSize)
{
    u8 h[DFF_HEADER];
    u64 bpOff, cpOff, xfOff, xrOff, flOff, tmOff;
    u32 bpN, cpN, xfN, xrN, frames, tmN, i, k;
    FILE *fp;
    if (cx_dff_init(d))
    {
        set_err(err, errSize, "out of memory");
        return -1;
    }
    fp = fopen(path, "rb");
    if (!fp)
    {
        set_err(err, errSize, "cannot open the file");
        cx_dff_free(d);
        return -1;
    }
    if (fread(h, 1, DFF_HEADER, fp) != DFF_HEADER || le32(h) != DFF_ID)
    {
        set_err(err, errSize, "not a dff (magic)");
        goto fail;
    }
    if (le32(h + 8) > DFF_VERSION)
    {
        set_err(err, errSize, "dff needs a newer loader");
        goto fail;
    }
    d->version = le32(h + 4);
    bpOff = le64(h + 12); bpN = le32(h + 20);
    cpOff = le64(h + 24); cpN = le32(h + 32);
    xfOff = le64(h + 36); xfN = le32(h + 44);
    xrOff = le64(h + 48); xrN = le32(h + 56);
    flOff = le64(h + 60); frames = le32(h + 68);
    d->flags = le32(h + 72);
    tmOff = le64(h + 76); tmN = le32(h + 84);
    d->mem1 = d->version >= 5 ? le32(h + 88) : 0x01800000u;
    d->mem2 = d->version >= 5 ? le32(h + 92) : 0x04000000u;
    if (d->version >= 6) memcpy(d->gameId, h + 96, 8);
    d->gameId[8] = 0;
    if (read_words(fp, bpOff, bpN, CX_DFF_BP, d->bp) || read_words(fp, cpOff, cpN, CX_DFF_CP, d->cp) ||
        read_words(fp, xfOff, xfN, CX_DFF_XF, d->xf) || read_words(fp, xrOff, xrN, CX_DFF_XFREGS, d->xfRegs) ||
        (d->version >= 4 && read_at(fp, tmOff, d->tmem, tmN < CX_DFF_TMEM ? tmN : CX_DFF_TMEM)))
    {
        set_err(err, errSize, "cannot read the registers");
        goto fail;
    }
    for (i = 0; i < frames; i++)
    {
        u8 fh[DFF_FRAME];
        u64 dataOff, updOff;
        u32 dataN, updN;
        CxDffFrame *f;
        if (read_at(fp, flOff + (u64)i * DFF_FRAME, fh, DFF_FRAME))
        {
            set_err(err, errSize, "cannot read a frame header");
            goto fail;
        }
        dataOff = le64(fh);
        dataN = le32(fh + 8);
        f = cx_dff_add_frame(d, le32(fh + 12), le32(fh + 16));
        updOff = le64(fh + 20);
        updN = le32(fh + 28);
        if (!f || (dataN && !(f->fifo = (u8 *)malloc(dataN))))
        {
            set_err(err, errSize, "out of memory");
            goto fail;
        }
        f->fifoSize = f->fifoCap = dataN;
        if (read_at(fp, dataOff, f->fifo, dataN))
        {
            set_err(err, errSize, "cannot read a frame's commands");
            goto fail;
        }
        for (k = 0; k < updN; k++)
        {
            u8 uh[DFF_UPDATE];
            CxDffUpdate *u;
            if (read_at(fp, updOff + (u64)k * DFF_UPDATE, uh, DFF_UPDATE) || !(u = add_update(f)))
            {
                set_err(err, errSize, "cannot read a memory update");
                goto fail;
            }
            u->fifoPos = le32(uh);
            u->addr = le32(uh + 4);
            u->size = le32(uh + 16);
            u->type = uh[20];
            u->data = (u8 *)malloc(u->size ? u->size : 1);
            if (!u->data || read_at(fp, le64(uh + 8), u->data, u->size))
            {
                if (!u->data) f->numUpdates--;
                set_err(err, errSize, "cannot read a memory update's data");
                goto fail;
            }
        }
    }
    fclose(fp);
    return 0;
fail:
    fclose(fp);
    cx_dff_free(d);
    return -1;
}

static int write_words(FILE *fp, const u32 *w, u32 n)
{
    u8 b[4];
    u32 i;
    for (i = 0; i < n; i++)
    {
        put32(b, w[i]);
        if (fwrite(b, 1, 4, fp) != 4) return -1;
    }
    return 0;
}

static int write_zeros(FILE *fp, u32 n)
{
    static const u8 z[64] = { 0 };
    while (n)
    {
        u32 k = n > 64 ? 64 : n;
        if (fwrite(z, 1, k, fp) != k) return -1;
        n -= k;
    }
    return 0;
}

int cx_dff_save(const CxDff *d, const char *path)
{
    u8 h[DFF_HEADER];
    u64 bpOff, cpOff, xfOff, xrOff, tmOff, flOff = DFF_HEADER, pos;
    u32 i, k;
    int bad = 0;
    FILE *fp = fopen(path, "wb");
    if (!fp) return -1;
    bad |= write_zeros(fp, DFF_HEADER + d->numFrames * DFF_FRAME);
    pos = DFF_HEADER + (u64)d->numFrames * DFF_FRAME;
    bpOff = pos; bad |= write_words(fp, d->bp, CX_DFF_BP); pos += CX_DFF_BP * 4;
    cpOff = pos; bad |= write_words(fp, d->cp, CX_DFF_CP); pos += CX_DFF_CP * 4;
    xfOff = pos; bad |= write_words(fp, d->xf, CX_DFF_XF); pos += CX_DFF_XF * 4;
    xrOff = pos; bad |= write_words(fp, d->xfRegs, CX_DFF_XFREGS); pos += CX_DFF_XFREGS * 4;
    tmOff = pos; bad |= fwrite(d->tmem, 1, CX_DFF_TMEM, fp) != CX_DFF_TMEM; pos += CX_DFF_TMEM;
    for (i = 0; i < d->numFrames && !bad; i++)
    {
        const CxDffFrame *f = &d->frames[i];
        u8 fh[DFF_FRAME];
        u64 dataOff = pos, updOff, dataPos;
        bad |= f->fifoSize && fwrite(f->fifo, 1, f->fifoSize, fp) != f->fifoSize;
        pos += f->fifoSize;
        updOff = pos;
        dataPos = pos + (u64)f->numUpdates * DFF_UPDATE;
        for (k = 0; k < f->numUpdates; k++)
        {
            u8 uh[DFF_UPDATE];
            memset(uh, 0, sizeof(uh));
            put32(uh, f->updates[k].fifoPos);
            put32(uh + 4, f->updates[k].addr);
            put64(uh + 8, dataPos);
            put32(uh + 16, f->updates[k].size);
            uh[20] = (u8)f->updates[k].type;
            bad |= fwrite(uh, 1, DFF_UPDATE, fp) != DFF_UPDATE;
            dataPos += f->updates[k].size;
        }
        for (k = 0; k < f->numUpdates; k++)
            bad |= f->updates[k].size && fwrite(f->updates[k].data, 1, f->updates[k].size, fp) != f->updates[k].size;
        pos = dataPos;
        memset(fh, 0, sizeof(fh));
        put64(fh, dataOff);
        put32(fh + 8, f->fifoSize);
        put32(fh + 12, f->fifoStart);
        put32(fh + 16, f->fifoEnd);
        put64(fh + 20, updOff);
        put32(fh + 28, f->numUpdates);
        bad |= fseek(fp, (long)(flOff + (u64)i * DFF_FRAME), SEEK_SET) != 0;
        bad |= fwrite(fh, 1, DFF_FRAME, fp) != DFF_FRAME;
        bad |= fseek(fp, 0, SEEK_END) != 0;
    }
    memset(h, 0, sizeof(h));
    put32(h, DFF_ID);
    put32(h + 4, DFF_VERSION);
    put32(h + 8, DFF_MIN_LOADER);
    put64(h + 12, bpOff); put32(h + 20, CX_DFF_BP);
    put64(h + 24, cpOff); put32(h + 32, CX_DFF_CP);
    put64(h + 36, xfOff); put32(h + 44, CX_DFF_XF);
    put64(h + 48, xrOff); put32(h + 56, CX_DFF_XFREGS);
    put64(h + 60, flOff); put32(h + 68, d->numFrames);
    put32(h + 72, d->flags);
    put64(h + 76, tmOff); put32(h + 84, CX_DFF_TMEM);
    put32(h + 88, d->mem1);
    put32(h + 92, d->mem2);
    memcpy(h + 96, d->gameId, 8);
    bad |= fseek(fp, 0, SEEK_SET) != 0;
    bad |= fwrite(h, 1, DFF_HEADER, fp) != DFF_HEADER;
    bad |= fclose(fp) != 0;
    return bad ? -1 : 0;
}

static void cp16(CxSystem *s, u32 off, u32 v) { cx_bus_write_io(&s->bus, 0x0C000000u | off, v & 0xFFFF, 2); }
static void pi32(CxSystem *s, u32 off, u32 v) { cx_bus_write_io(&s->bus, 0x0C003000u | off, v, 4); }

struct Cmds
{
    u8 b[64 * 1024];
    u32 n;
};

static void feed(CxSystem *s, const u8 *p, u32 n)
{
    while (n)
    {
        u32 k = n > 4096 ? 4096 : n;
        cx_gpu_gather_bytes(s, p, k);
        p += k;
        n -= k;
    }
}

static void cmd_flush(CxSystem *s, Cmds *c)
{
    if (c->n) feed(s, c->b, c->n);
    c->n = 0;
}

static void cmd_room(CxSystem *s, Cmds *c, u32 n)
{
    if (c->n + n > sizeof(c->b)) cmd_flush(s, c);
}

static void cmd_be32(Cmds *c, u32 v)
{
    cx_store_be32(c->b + c->n, v);
    c->n += 4;
}

static void load_bp(CxSystem *s, Cmds *c, u32 reg, u32 v)
{
    cmd_room(s, c, 5);
    c->b[c->n++] = 0x61;
    cmd_be32(c, (reg << 24) | (v & 0xFFFFFF));
}

static void load_cp(CxSystem *s, Cmds *c, u32 reg, u32 v)
{
    cmd_room(s, c, 6);
    c->b[c->n++] = 0x08;
    c->b[c->n++] = (u8)reg;
    cmd_be32(c, v);
}

static void load_xf(CxSystem *s, Cmds *c, u32 addr, const u32 *w, u32 n)
{
    u32 i;
    cmd_room(s, c, 5 + 4 * n);
    c->b[c->n++] = 0x10;
    cmd_be32(c, ((n - 1) << 16) | (addr & 0xFFFF));
    for (i = 0; i < n; i++) cmd_be32(c, w[i]);
}

static void pad_flush(CxSystem *s, Cmds *c)
{
    static const u8 nops[32] = { 0 };
    cmd_flush(s, c);
    if (s->gpu.gatherCount) cx_gpu_gather_bytes(s, nops, 32 - s->gpu.gatherCount);
    cx_gpu_gather_flush(s);
}

static int bp_loaded(u32 reg)
{
    return !(reg == 0x45 || reg == 0x47 || reg == 0x48 || reg == 0x52 || reg == 0x63 || reg == 0x65 || reg == 0x67);
}

static int xf_reg_loaded(u32 i)
{
    u32 a = 0x1000 + i;
    return !(a == 0x1007 || (a >= 0x1013 && a <= 0x1017) || (a >= 0x1027 && a <= 0x103E) || (a >= 0x1048 && a <= 0x104F));
}

static void write_memory(CxSystem *s, const CxDffUpdate *u)
{
    if (s->gpu.ring) cx_gpu_ring_sync(s);
    u32 a = u->addr & g_cxRamMask, n = u->size;
    if (a >= g_cxRamAlloc) return;
    if (a + n > g_cxRamAlloc) n = g_cxRamAlloc - a;
    memcpy(s->bus.ram + a, u->data, n);
    cx_bus_code_written(&s->bus, a, n);
}

int cx_dff_play(CxSystem *s, const CxDff *d, u32 frames, const CxDffPlayHooks *hooks)
{
    static Cmds c;
    const CxDffFrame *f0;
    u32 i, k, hi;
    if (!d->numFrames) return -1;
    if (!frames || frames > d->numFrames) frames = d->numFrames;
    f0 = &d->frames[0];
    c.n = 0;
    cp16(s, 0x02, 0);
    cp16(s, 0x04, 7);
    cp16(s, 0x20, f0->fifoStart);
    cp16(s, 0x22, f0->fifoStart >> 16);
    cp16(s, 0x24, f0->fifoEnd);
    cp16(s, 0x26, f0->fifoEnd >> 16);
    hi = (f0->fifoEnd - f0->fifoStart) * 3 / 4;
    cp16(s, 0x28, hi);
    cp16(s, 0x2A, hi >> 16);
    cp16(s, 0x2C, 0);
    cp16(s, 0x2E, 0);
    cp16(s, 0x30, 0);
    cp16(s, 0x32, 0);
    cp16(s, 0x34, f0->fifoStart);
    cp16(s, 0x36, f0->fifoStart >> 16);
    cp16(s, 0x38, f0->fifoStart);
    cp16(s, 0x3A, f0->fifoStart >> 16);
    pi32(s, 0x0C, f0->fifoStart);
    pi32(s, 0x10, f0->fifoEnd);
    pi32(s, 0x14, f0->fifoStart);
    s->gpu.gatherCount = 0;
    cp16(s, 0x02, 0x11);
    for (i = 0; i < CX_DFF_BP; i++)
        if (bp_loaded(i)) load_bp(s, &c, i, d->bp[i]);
    load_cp(s, &c, CX_DFF_CP_MATIDX_A, d->cp[CX_DFF_CP_MATIDX_A]);
    load_cp(s, &c, CX_DFF_CP_MATIDX_B, d->cp[CX_DFF_CP_MATIDX_B]);
    load_cp(s, &c, CX_DFF_CP_VCD_LO, d->cp[CX_DFF_CP_VCD_LO]);
    load_cp(s, &c, CX_DFF_CP_VCD_HI, d->cp[CX_DFF_CP_VCD_HI]);
    for (i = 0; i < 8; i++)
    {
        load_cp(s, &c, CX_DFF_CP_VAT_A + i, d->cp[CX_DFF_CP_VAT_A + i]);
        load_cp(s, &c, CX_DFF_CP_VAT_B + i, d->cp[CX_DFF_CP_VAT_B + i]);
        load_cp(s, &c, CX_DFF_CP_VAT_C + i, d->cp[CX_DFF_CP_VAT_C + i]);
    }
    for (i = 0; i < 16; i++)
    {
        load_cp(s, &c, CX_DFF_CP_ARRAY_BASE + i, d->cp[CX_DFF_CP_ARRAY_BASE + i]);
        load_cp(s, &c, CX_DFF_CP_ARRAY_STRIDE + i, d->cp[CX_DFF_CP_ARRAY_STRIDE + i]);
    }
    for (i = 0; i < CX_DFF_XF; i += 16) load_xf(s, &c, i, d->xf + i, 16);
    for (i = 0; i < CX_DFF_XFREGS; i++)
        if (xf_reg_loaded(i)) load_xf(s, &c, 0x1000 + i, d->xfRegs + i, 1);
    load_bp(s, &c, 0x49, 0);
    load_bp(s, &c, 0x4A, ((CX_EFB_H - 1) << 10) | (CX_EFB_W - 1));
    load_bp(s, &c, 0x4D, 0x140);
    load_bp(s, &c, 0x4B, 0);
    {
        u32 v = d->bp[0x52];
        v &= ~(0x3u | 0x4u | (0xFu << 3) | (3u << 7) | (1u << 9) | (1u << 10) | (3u << 12) | (1u << 14) | (1u << 15) | (1u << 16));
        v |= (6u << 1) << 3;
        v |= 1u << 11;
        load_bp(s, &c, 0x52, v);
    }
    load_bp(s, &c, 0x49, d->bp[0x49]);
    load_bp(s, &c, 0x4A, d->bp[0x4A]);
    load_bp(s, &c, 0x4D, d->bp[0x4D]);
    load_bp(s, &c, 0x4B, d->bp[0x4B]);
    pad_flush(s, &c);
    if (s->gx && s->gx->tmem) memcpy(s->gx->tmem, d->tmem, CX_DFF_TMEM < CX_TMEM_SIZE ? CX_DFF_TMEM : CX_TMEM_SIZE);
    for (i = 0; i < frames; i++)
    {
        const CxDffFrame *f = &d->frames[i];
        u32 pos = 0;
        if (g_cxDffEarly > 0 || (g_cxDffEarly < 0 && d->version < 6))
        {
            for (k = 0; k < f->numUpdates; k++) write_memory(s, &f->updates[k]);
            if (f->fifoSize) feed(s, f->fifo, f->fifoSize);
            pad_flush(s, &c);
            if (hooks && hooks->onFrame) hooks->onFrame(hooks->user, s, i);
            continue;
        }
        for (k = 0; k < f->numUpdates; k++)
        {
            const CxDffUpdate *u = &f->updates[k];
            u32 upTo = u->fifoPos < f->fifoSize ? u->fifoPos : f->fifoSize;
            if (upTo > pos)
            {
                feed(s, f->fifo + pos, upTo - pos);
                pos = upTo;
            }
            cx_gpu_gather_flush(s);
            write_memory(s, u);
        }
        if (f->fifoSize > pos) feed(s, f->fifo + pos, f->fifoSize - pos);
        pad_flush(s, &c);
        if (hooks && hooks->onFrame) hooks->onFrame(hooks->user, s, i);
    }
    return 0;
}

void cx_gpu_draw_ranges(struct CxSystem *s, u32 op, const u8 *v, u32 count, u32 *mn, u32 *mx, u32 *dsize);
extern int g_cxDlCache;

volatile int g_cxDffRecOn;
static struct
{
    CxDff d;
    CxDffFrame *f;
    u8 **shadow;
    u32 shadowPages;
    char path[260];
    u32 fifoBase, fifoEnd;
    u32 framesLeft, frames;
    int active, dlCacheWas, failed;
    u32 dynLo[512], dynHi[512], nDyn;
} s_rec;

int cx_dff_rec_begin(CxSystem *s, const char *path, u32 frames)
{
    if (g_cxDffRecOn || !frames) return -1;
    memset(&s_rec, 0, sizeof(s_rec));
    s_rec.fifoBase = s->gpu.fifoBase;
    s_rec.fifoEnd = s->gpu.fifoEnd;
    if (s_rec.fifoEnd <= s_rec.fifoBase)
    {
        s_rec.fifoBase = 0x01000000;
        s_rec.fifoEnd = 0x010FFFE0;
    }
    s_rec.shadowPages = (g_cxRamAlloc + 0xFFFF) >> 16;
    s_rec.shadow = (u8 **)calloc(s_rec.shadowPages, sizeof(u8 *));
    if (!s_rec.shadow || cx_dff_init(&s_rec.d))
    {
        free(s_rec.shadow);
        s_rec.shadow = NULL;
        return -1;
    }
    strncpy(s_rec.path, path, sizeof(s_rec.path) - 1);
    s_rec.framesLeft = frames;
    s_rec.dlCacheWas = g_cxDlCache;
    g_cxDlCache = 0;
    g_cxDffRecOn = 1;
    CX_INFO("[scenedump] armed: %u frame(s) to %s after the next display copy", frames, path);
    return 0;
}

static int rec_dynamic(u32 a, u32 n)
{
    u32 i;
    for (i = 0; i < s_rec.nDyn; i++)
        if (a < s_rec.dynHi[i] && a + n > s_rec.dynLo[i]) return 1;
    return 0;
}

static void rec_mem(CxSystem *s, u32 addr, u32 n, u32 type)
{
    u32 a = addr & g_cxRamMask;
    if (!n || a >= g_cxRamAlloc) return;
    if (n > g_cxRamAlloc - a) n = g_cxRamAlloc - a;
    if (rec_dynamic(a, n)) return;
    {
        u32 o = a, end = a + n, differs = 0;
        while (o < end)
        {
            u32 pg = o >> 16, off = o & 0xFFFF, len = 0x10000 - off;
            if (len > end - o) len = end - o;
            if (!s_rec.shadow[pg] && !(s_rec.shadow[pg] = (u8 *)calloc(0x10000, 1)))
            {
                s_rec.failed = 1;
                return;
            }
            if (memcmp(s_rec.shadow[pg] + off, s->bus.ram + o, len))
            {
                memcpy(s_rec.shadow[pg] + off, s->bus.ram + o, len);
                differs = 1;
            }
            o += len;
        }
        if (!differs) return;
    }
    if (cx_dff_frame_update(s_rec.f, a, s->bus.ram + a, n, type)) s_rec.failed = 1;
}

static u32 rec_tex_bytes(u32 fmt, u32 w, u32 h)
{
    u32 bw = 4, bh = 4, bytes = 32;
    switch (fmt)
    {
    case 0: case 8: case 14: bw = 8; bh = 8; break;
    case 1: case 2: case 9: bw = 8; bh = 4; break;
    case 6: bytes = 64; break;
    default: break;
    }
    return ((w + bw - 1) / bw) * ((h + bh - 1) / bh) * bytes;
}

static void rec_textures(CxSystem *s)
{
    const u32 *bp = s->gpu.bpRegs;
    u32 stages = ((bp[0x00] >> 10) & 15) + 1, ind = (bp[0x00] >> 16) & 7, used = 0, i, m;
    for (i = 0; i < stages; i++)
    {
        u32 o = bp[0x28 + i / 2] >> ((i & 1) ? 12 : 0);
        if ((o >> 6) & 1) used |= 1u << (o & 7);
    }
    for (i = 0; i < ind; i++) used |= 1u << ((bp[0x27] >> (6 * i)) & 7);
    for (m = 0; m < 8; m++)
    {
        u32 r0, r1, i0, i1, i3, w, h, fmt, addr, levels, l, total = 0;
        if (!((used >> m) & 1)) continue;
        r0 = bp[m < 4 ? 0x80 + m : 0xA0 + m - 4];
        r1 = bp[m < 4 ? 0x84 + m : 0xA4 + m - 4];
        i0 = bp[m < 4 ? 0x88 + m : 0xA8 + m - 4];
        i1 = bp[m < 4 ? 0x8C + m : 0xAC + m - 4];
        i3 = bp[m < 4 ? 0x94 + m : 0xB4 + m - 4];
        if ((i1 >> 21) & 1) continue;
        w = (i0 & 0x3FF) + 1;
        h = ((i0 >> 10) & 0x3FF) + 1;
        fmt = (i0 >> 20) & 15;
        addr = i3 << 5;
        levels = ((r0 >> 5) & 3) ? ((r1 >> 8) & 0xFF) / 16 + 1 : 1;
        for (l = 0; l < levels && l < 11; l++)
        {
            u32 lw = w >> l ? w >> l : 1, lh = h >> l ? h >> l : 1;
            total += rec_tex_bytes(fmt, lw, lh);
            if (lw == 1 && lh == 1) break;
        }
        rec_mem(s, addr, total, CX_DFF_MEM_TEXTURE);
    }
}

static void rec_start(CxSystem *s)
{
    CxDff *d = &s_rec.d;
    u32 i;
    memcpy(d->bp, s->gpu.bpRegs, sizeof(d->bp));
    memcpy(d->cp, s->gpu.cpRegs, sizeof(d->cp));
    for (i = 0; i < CX_DFF_XF; i++) d->xf[i] = s->gx ? s->gx->xf[i] : 0;
    for (i = 0; i < CX_DFF_XFREGS; i++) d->xfRegs[i] = s->gx ? s->gx->xf[0x1000 + i] : 0;
    if (s->gx && s->gx->tmem) memcpy(d->tmem, s->gx->tmem, CX_DFF_TMEM < CX_TMEM_SIZE ? CX_DFF_TMEM : CX_TMEM_SIZE);
    d->flags = g_cxWii ? CX_DFF_FLAG_WII : 0;
    d->mem1 = 0x01800000u;
    d->mem2 = g_cxWii ? 0x04000000u : 0;
    memcpy(d->gameId, s->gameId, 6);
    d->gameId[6] = d->gameId[7] = 0;
    s_rec.active = 1;
    s_rec.f = cx_dff_add_frame(d, s_rec.fifoBase, s_rec.fifoEnd);
    if (!s_rec.f) s_rec.failed = 1;
    CX_INFO("[scenedump] recording (frame counter %llu)", (unsigned long long)s->frames);
}

void cx_dff_rec_command(CxSystem *s, const u8 *p, u32 n)
{
    u32 op = p[0];
    int xfb;
    if (!g_cxDffRecOn || s_rec.failed) return;
    xfb = op == 0x61 && p[1] == 0x52 && (((((u32)p[2] << 16) | ((u32)p[3] << 8) | p[4]) >> 14) & 1);
    if (!s_rec.active)
    {
        if (xfb) rec_start(s);
        return;
    }
    if (op == 0x40 || op == 0x00 || op >= 0xC0) return;
    if (op - 0x80 < 0x40)
    {
        u32 mn[12], mx[12], dsize[12], i, count = ((u32)p[1] << 8) | p[2];
        cx_gpu_draw_ranges(s, op, p + 3, count, mn, mx, dsize);
        for (i = 0; i < 12; i++)
            if (mn[i] <= mx[i])
            {
                u32 base = s->gpu.cpRegs[0xA0 + i], stride = s->gpu.cpRegs[0xB0 + i];
                rec_mem(s, base + mn[i] * stride, (mx[i] - mn[i]) * stride + dsize[i], CX_DFF_MEM_VERTEX);
            }
        rec_textures(s);
    }
    else if (op == 0x20 || op == 0x28 || op == 0x30 || op == 0x38)
    {
        u32 arg = cx_load_be32(p + 1), arr = 12 + ((op - 0x20) >> 3);
        rec_mem(s, s->gpu.cpRegs[0xA0 + arr] + (arg >> 16) * s->gpu.cpRegs[0xB0 + arr], (((arg >> 12) & 15) + 1) * 4, CX_DFF_MEM_XF);
    }
    else if (op == 0x61 && p[1] == 0x65)
    {
        u32 v = ((u32)p[2] << 16) | ((u32)p[3] << 8) | p[4];
        rec_mem(s, s->gpu.bpRegs[0x64] << 5, ((v >> 10) & 0x7FF) * 32, CX_DFF_MEM_TMEM);
    }
    else if (op == 0x61 && p[1] == 0x63)
    {
        u32 v = ((u32)p[2] << 16) | ((u32)p[3] << 8) | p[4];
        rec_mem(s, s->gpu.bpRegs[0x60] << 5, (v & 0x7FFF) * 32, CX_DFF_MEM_TMEM);
    }
    else if (op == 0x61 && p[1] == 0x52 && s_rec.nDyn < 512)
    {
        u32 dest = (s->gpu.bpRegs[0x4B] << 5) & g_cxRamMask, stride = (s->gpu.bpRegs[0x4D] & 0x3FF) << 5;
        u32 h = ((s->gpu.bpRegs[0x4A] >> 10) & 0x3FF) + 1;
        s_rec.dynLo[s_rec.nDyn] = dest;
        s_rec.dynHi[s_rec.nDyn++] = dest + stride * h;
    }
    if (cx_dff_frame_bytes(s_rec.f, p, n)) s_rec.failed = 1;
    if (xfb)
    {
        s_rec.frames++;
        if (--s_rec.framesLeft == 0)
            cx_dff_rec_end();
        else if (!(s_rec.f = cx_dff_add_frame(&s_rec.d, s_rec.fifoBase, s_rec.fifoEnd)))
            s_rec.failed = 1;
    }
}

int cx_dff_rec_end(void)
{
    int r = -1;
    if (!g_cxDffRecOn) return -1;
    g_cxDffRecOn = 0;
    g_cxDlCache = s_rec.dlCacheWas;
    if (s_rec.active && !s_rec.failed && s_rec.frames)
    {
        u32 all = s_rec.d.numFrames;
        s_rec.d.numFrames = s_rec.frames < all ? s_rec.frames : all;
        r = cx_dff_save(&s_rec.d, s_rec.path);
        s_rec.d.numFrames = all;
    }
    CX_INFO("[scenedump] %s: %u frame(s)%s", s_rec.path, s_rec.frames, r ? " NOT written" : " written");
    if (s_rec.shadow)
    {
        u32 k;
        for (k = 0; k < s_rec.shadowPages; k++) free(s_rec.shadow[k]);
        free(s_rec.shadow);
    }
    s_rec.shadow = NULL;
    cx_dff_free(&s_rec.d);
    return r;
}
