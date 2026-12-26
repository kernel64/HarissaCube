// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_gx.h"
#include "cx_gx_dff.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "../common/cx_endian.h"
#include "../common/cx_log.h"
#include "../hw/cx_hw.h"
#include "../common/cx_atomic.h"
#include "../system/cx_split.h"

enum
{
    BP_ZMODE = 0x40, BP_BLENDMODE = 0x41, BP_PE_CONTROL = 0x43, BP_EFB_TL = 0x49, BP_EFB_WH = 0x4A,
    BP_EFB_ADDR = 0x4B, BP_EFB_STRIDE = 0x4D, BP_DISP_YSCALE = 0x4E, BP_CLEAR_AR = 0x4F, BP_CLEAR_GB = 0x50,
    BP_CLEAR_Z = 0x51, BP_TRIGGER_COPY = 0x52, BP_LOADTLUT0 = 0x64, BP_LOADTLUT1 = 0x65, BP_TEV_REGS = 0xE0
};

static s16 s11(u32 v) { return (s16)((s32)(v << 21) >> 21); }

u32 g_cxGxEpoch;

static u32 s_tlutHash[CX_TMEM_SIZE >> 9];

static const u8 *s_tlutReplica;
static const u32 *s_tlutReplicaHash;

u32 cx_gx_tlut_hash(const CxGx *gx, const u8 *tlut)
{
    u32 off = (u32)(tlut - gx->tmem);
    if (off < CX_TMEM_SIZE) return s_tlutHash[off >> 9];
    if (s_tlutReplica)
    {
        off = (u32)(tlut - s_tlutReplica);
        if (off < CX_TMEM_SIZE) return s_tlutReplicaHash[off >> 9];
    }
    return 0;
}

void cx_gx_tlut_replica(const u8 *tmem, const u32 *hashes)
{
    s_tlutReplica = hashes ? tmem : NULL;
    s_tlutReplicaHash = hashes;
}

const u32 *cx_gx_tlut_hashes(void) { return s_tlutHash; }

int cx_gx_init(CxGx *gx)
{
    memset(gx, 0, sizeof(*gx));
    g_cxGxEpoch++;
    gx->color = (u32 *)calloc(CX_EFB_W * CX_EFB_H, sizeof(u32));
    gx->depth = (u32 *)calloc(CX_EFB_W * CX_EFB_H, sizeof(u32));
    gx->tmem = (u8 *)calloc(CX_TMEM_SIZE, 1);
    if (!gx->color || !gx->depth || !gx->tmem)
    {
        cx_gx_free(gx);
        return -1;
    }
    return 0;
}

void cx_gx_free(CxGx *gx)
{
    free(gx->color);
    free(gx->depth);
    free(gx->tmem);
    gx->color = gx->depth = NULL;
    gx->tmem = NULL;
}

void cx_gx_reset(CxGx *gx)
{
    g_cxGxEpoch++;
    cx_gx_preload_reset();
    memset(gx->color, 0, CX_EFB_W * CX_EFB_H * sizeof(u32));
    memset(gx->depth, 0, CX_EFB_W * CX_EFB_H * sizeof(u32));
    memset(gx->tmem, 0, CX_TMEM_SIZE);
    memset(gx->tevReg, 0, sizeof(gx->tevReg));
    memset(gx->tevKonst, 0, sizeof(gx->tevKonst));
    gx->xfbCopies = gx->textureCopies = gx->clears = 0;
}

struct Rect
{
    u32 x, y, w, h;
};

static Rect copy_rect(const u32 *bp)
{
    Rect r;
    r.x = bp[BP_EFB_TL] & 0x3FF;
    r.y = (bp[BP_EFB_TL] >> 10) & 0x3FF;
    r.w = (bp[BP_EFB_WH] & 0x3FF) + 1;
    r.h = ((bp[BP_EFB_WH] >> 10) & 0x3FF) + 1;
    if (r.x >= CX_EFB_W) r.x = CX_EFB_W - 1;
    if (r.y >= CX_EFB_H) r.y = CX_EFB_H - 1;
    if (r.x + r.w > CX_EFB_W) r.w = CX_EFB_W - r.x;
    if (r.y + r.h > CX_EFB_H) r.h = CX_EFB_H - r.y;
    return r;
}

static u8 clamp_u8(s32 v) { return (u8)(v < 0 ? 0 : v > 255 ? 255 : v); }

static void copy_to_xfb(CxSystem *s, const u32 *bp, Rect r, u32 copy)
{
    CxGx *gx = s->gx;
    u32 dest = (bp[BP_EFB_ADDR] << 5) & g_cxRamMask, stride = (bp[BP_EFB_STRIDE] & 0x3FF) << 5;
    u32 yscale = bp[BP_DISP_YSCALE] & 0x1FF, lines, y, x, k, gsel = (copy >> 7) & 3;
    u32 wp = (bp[0x53] & 63) + ((bp[0x53] >> 6) & 63), wc = ((bp[0x53] >> 12) & 63) + ((bp[0x53] >> 18) & 63) + (bp[0x54] & 63);
    u32 wn = ((bp[0x54] >> 6) & 63) + ((bp[0x54] >> 12) & 63);
    double scale;
    u8 lut[256];
    static s32 ys[CX_EFB_W + 2], us[CX_EFB_W + 2], vs[CX_EFB_W + 2];
    if (!yscale) yscale = 256;
    if (!r.w || !r.h) return;
    scale = (copy & (1u << 10)) ? 256.0 / yscale : yscale / 256.0;
    lines = (u32)(1.0 + (r.h - 1) * scale);
    for (x = 0; x < 256; x++)
        lut[x] = gsel ? (u8)floorf(powf((float)x / 255.0f, gsel == 1 ? 1.0f / 1.7f : 1.0f / 2.2f) * 255.0f + 0.5f) : (u8)x;
    for (y = 0; y < lines; y++)
    {
        u32 sy = r.y + (u32)(y / scale), py, ny;
        u8 *dst = s->bus.ram + ((dest + y * stride) & g_cxRamMask);
        const u32 *src, *sp, *sn;
        if (sy >= r.y + r.h) sy = r.y + r.h - 1;
        if (sy >= CX_EFB_H) sy = CX_EFB_H - 1;
        py = sy == ((copy & 1) ? r.y : 0) ? sy : sy - 1;
        ny = sy + 1 >= ((copy & 2) ? r.y + r.h : CX_EFB_H) ? sy : sy + 1;
        if (dest + y * stride + r.w * 2 > g_cxRamAlloc) break;
        src = gx->color + sy * CX_EFB_W + r.x;
        sp = gx->color + py * CX_EFB_W + r.x;
        sn = gx->color + ny * CX_EFB_W + r.x;
        for (x = 0; x < r.w && r.x + x < CX_EFB_W; x++)
        {
            s32 c[3], yy, uu, vv;
            for (k = 0; k < 3; k++)
            {
                u32 sh = 24 - 8 * k;
                u32 f = (((sp[x] >> sh) & 0xFF) * wp + ((src[x] >> sh) & 0xFF) * wc + ((sn[x] >> sh) & 0xFF) * wn) >> 6;
                c[k] = lut[f > 255 ? 255 : f];
            }
            yy = 66 * c[0] + 129 * c[1] + 25 * c[2];
            uu = -38 * c[0] - 74 * c[1] + 112 * c[2];
            vv = 112 * c[0] - 94 * c[1] - 18 * c[2];
            ys[x + 1] = (yy >> 8) + ((yy >> 7) & 1);
            us[x + 1] = (uu >> 8) + ((uu >> 7) & 1);
            vs[x + 1] = (vv >> 8) + ((vv >> 7) & 1);
        }
        if (!x) continue;
        ys[0] = ys[1], us[0] = us[1], vs[0] = vs[1];
        ys[x + 1] = ys[x], us[x + 1] = us[x], vs[x + 1] = vs[x];
        for (k = 1; k + 1 <= x; k += 2, dst += 4)
        {
            dst[0] = clamp_u8(ys[k] + 16);
            dst[1] = clamp_u8(128 + ((us[k - 1] + 2 * us[k] + us[k + 1]) >> 2));
            dst[2] = clamp_u8(ys[k + 1] + 16);
            dst[3] = clamp_u8(128 + ((vs[k - 1] + 2 * vs[k] + vs[k + 1]) >> 2));
        }
    }
    cx_bus_code_written(&s->bus, dest, lines * stride);
    gx->xfbCopies++;
}

int g_cxDepthCopyOld;
static void copy_to_texture(CxSystem *s, const u32 *bp, Rect r, u32 copy)
{
    CxGx *gx = s->gx;
    u32 dest = (bp[BP_EFB_ADDR] << 5) & g_cxRamMask, stride = (bp[BP_EFB_STRIDE] & 0x3FF) << 5;
    u32 fmt = ((copy >> 4) & 7) | (((copy >> 3) & 1) << 3), half = (copy >> 9) & 1, intensity = (copy >> 15) & 1;
    u32 depth = (bp[BP_PE_CONTROL] & 7) == 3, w = half ? r.w / 2 : r.w, h = half ? r.h / 2 : r.h;
    u32 bw, bh, bytes, x, y, k, end;
    u32 wp = (bp[0x53] & 63) + ((bp[0x53] >> 6) & 63), wc = ((bp[0x53] >> 12) & 63) + ((bp[0x53] >> 18) & 63) + (bp[0x54] & 63);
    u32 wn = ((bp[0x54] >> 6) & 63) + ((bp[0x54] >> 12) & 63), gsel = (copy >> 7) & 3;
    int filt = !half && (wp || wn || wc != 64 || gsel);
    u8 glut[256];
    if (!w || !h) return;
    if (filt)
        for (x = 0; x < 256; x++)
            glut[x] = gsel ? (u8)floorf(powf((float)x / 255.0f, gsel == 1 ? 1.0f / 1.7f : 1.0f / 2.2f) * 255.0f + 0.5f) : (u8)x;
    switch (fmt)
    {
    case 0: bw = 8; bh = 8; bytes = 32; break;
    case 1: case 2: case 7: case 8: case 9: case 10: bw = 8; bh = 4; bytes = 32; break;
    case 6: bw = 4; bh = 4; bytes = 64; break;
    default: bw = 4; bh = 4; bytes = 32; break;
    }
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++)
        {
            u32 c[4] = { 0, 0, 0, 0 }, n = half ? 2 : 1, i, j, idx;
            u8 *blk = s->bus.ram + ((dest + (y / bh) * stride + (x / bw) * bytes) & g_cxRamMask);
            for (j = 0; j < n; j++)
                for (i = 0; i < n; i++)
                {
                    u32 sx = r.x + x * n + i, sy = r.y + y * n + j, v;
                    if (sx >= CX_EFB_W) sx = CX_EFB_W - 1;
                    if (sy >= CX_EFB_H) sy = CX_EFB_H - 1;
                    v = depth ? (gx->depth[sy * CX_EFB_W + sx] << 8) | 0xFF : gx->color[sy * CX_EFB_W + sx];
                    for (k = 0; k < 4; k++) c[k] += (v >> (24 - 8 * k)) & 0xFF;
                }
            for (k = 0; k < 4; k++) c[k] /= n * n;
            if (filt)
            {
                u32 sx = r.x + x, sy = r.y + y, py, ny, vp, vn;
                if (sx >= CX_EFB_W) sx = CX_EFB_W - 1;
                if (sy >= CX_EFB_H) sy = CX_EFB_H - 1;
                py = (y == 0 && (copy & 1)) || sy == 0 ? sy : sy - 1;
                ny = (y + 1 == h && (copy & 2)) || sy + 1 >= CX_EFB_H ? sy : sy + 1;
                vp = depth ? (gx->depth[py * CX_EFB_W + sx] << 8) | 0xFF : gx->color[py * CX_EFB_W + sx];
                vn = depth ? (gx->depth[ny * CX_EFB_W + sx] << 8) | 0xFF : gx->color[ny * CX_EFB_W + sx];
                for (k = 0; k < 3; k++)
                {
                    u32 f = (((vp >> (24 - 8 * k)) & 0xFF) * wp + c[k] * wc + ((vn >> (24 - 8 * k)) & 0xFF) * wn) >> 6;
                    f &= 0x1FF;
                    c[k] = glut[f > 255 ? 255 : f];
                }
            }
            if (intensity && fmt <= 3 && !depth)
            {
                u32 yv = ((66 * c[0] + 129 * c[1] + 25 * c[2] + 128) >> 8) + 16;
                c[0] = c[1] = c[2] = yv > 255 ? 255 : yv;
            }
            idx = (y % bh) * bw + (x % bw);
            switch (fmt)
            {
            case 0:
                if (idx & 1) blk[idx >> 1] = (u8)((blk[idx >> 1] & 0xF0) | (c[0] >> 4));
                else blk[idx >> 1] = (u8)((blk[idx >> 1] & 0x0F) | (c[0] & 0xF0));
                break;
            case 1: case 8: blk[idx] = (u8)c[0]; break;
            case 7: blk[idx] = (u8)c[3]; break;
            case 9: blk[idx] = (u8)c[1]; break;
            case 10: blk[idx] = (u8)c[2]; break;
            case 2: blk[idx] = (u8)((c[3] & 0xF0) | (c[0] >> 4)); break;
            case 3: blk[2 * idx] = (u8)c[3]; blk[2 * idx + 1] = (u8)c[0]; break;
            case 11:
                blk[2 * idx] = (u8)(g_cxDepthCopyOld && depth ? c[0] : c[1]);
                blk[2 * idx + 1] = (u8)(g_cxDepthCopyOld && depth ? c[1] : c[0]);
                break;
            case 12:
                blk[2 * idx] = (u8)(g_cxDepthCopyOld && depth ? c[1] : c[2]);
                blk[2 * idx + 1] = (u8)(g_cxDepthCopyOld && depth ? c[2] : c[1]);
                break;
            case 4:
                cx_store_be16(blk + 2 * idx, (u16)(((c[0] >> 3) << 11) | ((c[1] >> 2) << 5) | (c[2] >> 3)));
                break;
            case 5:
                if (c[3] >= 0xE0)
                    cx_store_be16(blk + 2 * idx, (u16)(0x8000 | ((c[0] >> 3) << 10) | ((c[1] >> 3) << 5) | (c[2] >> 3)));
                else
                    cx_store_be16(blk + 2 * idx,
                                  (u16)(((c[3] >> 5) << 12) | ((c[0] >> 4) << 8) | ((c[1] >> 4) << 4) | (c[2] >> 4)));
                break;
            case 6:
                blk[2 * idx] = (u8)c[3];
                blk[2 * idx + 1] = (u8)c[0];
                blk[32 + 2 * idx] = (u8)c[1];
                blk[32 + 2 * idx + 1] = (u8)c[2];
                break;
            default:
                break;
            }
        }
    end = ((h + bh - 1) / bh) * stride;
    cx_bus_code_written(&s->bus, dest, end);
    gx->textureCopies++;
}

static u32 efb_keep(u32 c, u32 fmt)
{
    u32 r = c >> 24, g = (c >> 16) & 255, b = (c >> 8) & 255, a = c & 255;
    if (fmt == 1)
    {
        r = ((r >> 2) << 2) | (r >> 6);
        g = ((g >> 2) << 2) | (g >> 6);
        b = ((b >> 2) << 2) | (b >> 6);
        a = ((a >> 2) << 2) | (a >> 6);
    }
    else if (fmt == 2)
    {
        r = ((r >> 3) << 3) | (r >> 5);
        g = ((g >> 2) << 2) | (g >> 6);
        b = ((b >> 3) << 3) | (b >> 5);
    }
    return (r << 24) | (g << 16) | (b << 8) | a;
}

static void clear_rect(CxSystem *s, const u32 *bp, Rect r)
{
    CxGx *gx = s->gx;
    u32 color = ((bp[BP_CLEAR_AR] & 0xFF) << 24) | ((bp[BP_CLEAR_GB] & 0xFFFF) << 8) | ((bp[BP_CLEAR_AR] >> 8) & 0xFF);
    u32 z = bp[BP_CLEAR_Z] & 0xFFFFFF, keep = 0, x, y;
    int colorOn = (bp[BP_BLENDMODE] >> 3) & 1, alphaOn = (bp[BP_BLENDMODE] >> 4) & 1, zOn = (bp[BP_ZMODE] >> 4) & 1;
    if ((bp[BP_PE_CONTROL] & 7) != 1) alphaOn = 0;
    if (!colorOn) keep |= 0xFFFFFF00u;
    if (!alphaOn) keep |= 0xFFu;
    if (!(bp[BP_PE_CONTROL] & 7) || (bp[BP_PE_CONTROL] & 7) == 2) color |= 0xFF;
    color = efb_keep(color, bp[BP_PE_CONTROL] & 7);
    for (y = r.y; y < r.y + r.h; y++)
    {
        u32 *c = gx->color + y * CX_EFB_W + r.x, *d = gx->depth + y * CX_EFB_W + r.x;
        for (x = 0; x < r.w; x++)
        {
            c[x] = (c[x] & keep) | (color & ~keep);
            if (zOn) d[x] = z;
        }
    }
    gx->clears++;
}

int g_cxRtSkip, g_cxRtSkipNow;
volatile u32 g_cxRtViLines;
u64 g_cxRtSkipped, g_cxRtStat[4];
static u32 s_rtMulti, s_rtSeq;

void cx_gx_rt_present(void) { g_cxRtStat[3]++; }

static void rt_skip_next(const CxGxCopy *c)
{
    u32 lines = (u32)((float)c->h * c->yScale + 0.5f), vi = g_cxRtViLines;
    g_cxRtStat[0]++;
    if (!vi)
    {
        g_cxRtSkipNow = 0;
        return;
    }
    if (lines + lines / 8 < vi)
    {
        static int logged;
        if (g_cxRtSkip > 0 && logged < 4)
        {
            logged++;
            CX_INFO("[gx] render frame skip: display copy of %u lines to %08X, the VI shows %u (a part of a picture: none dropped for a while)",
                    lines, c->dest, vi);
        }
        s_rtMulti = 600;
        g_cxRtStat[2]++;
    }
    else
        g_cxRtStat[1]++;
    if (s_rtMulti) s_rtMulti--;
    if (g_cxRtSkip <= 0 || s_rtMulti)
    {
        g_cxRtSkipNow = 0;
        return;
    }
    g_cxRtSkipNow = ++s_rtSeq % (u32)(g_cxRtSkip + 1) != 0;
}

static void hw_copy(CxSystem *s, const u32 *bp)
{
    CxGxCopy c;
    u32 copy = bp[BP_TRIGGER_COPY], yscale = bp[BP_DISP_YSCALE] & 0x1FF, fmt = bp[BP_PE_CONTROL] & 7;
    Rect r = copy_rect(bp);
    c.x = r.x;
    c.y = r.y;
    c.w = r.w;
    c.h = r.h;
    c.dest = (bp[BP_EFB_ADDR] << 5) & g_cxRamMask;
    if (!((copy >> 14) & 1)) cx_gx_preload_copy(c.dest);
    if (g_cxRtSkipNow && !((copy >> 14) & 1))
    {
        s->gx->textureCopies++;
        return;
    }
    c.stride = (bp[BP_EFB_STRIDE] & 0x3FF) << 5;
    c.toXfb = (copy >> 14) & 1;
    c.format = ((copy >> 4) & 7) | (((copy >> 3) & 1) << 3);
    c.half = (copy >> 9) & 1;
    c.intensity = (copy >> 15) & 1;
    c.depth = fmt == 3;
    if (!yscale) yscale = 256;
    c.yScale = (copy & (1u << 10)) ? 256.0f / (float)yscale : (float)yscale / 256.0f;
    c.clear = (copy >> 11) & 1;
    c.clearColor = ((bp[BP_CLEAR_AR] >> 8 & 0xFF) << 24) | ((bp[BP_CLEAR_AR] & 0xFF) << 16) | (bp[BP_CLEAR_GB] & 0xFFFF);
    if (fmt != 1) c.clearColor |= 0xFF000000u;
    {
        u32 k = efb_keep(((c.clearColor << 8) | (c.clearColor >> 24)), fmt);
        c.clearColor = (k >> 8) | (k << 24);
    }
    c.clearZ = bp[BP_CLEAR_Z] & 0xFFFFFF;
    c.colorUpdate = (bp[BP_BLENDMODE] >> 3) & 1;
    c.alphaUpdate = ((bp[BP_BLENDMODE] >> 4) & 1) && fmt == 1;
    c.zUpdate = (bp[BP_ZMODE] >> 4) & 1;
    c.filtP = (bp[0x53] & 63) + ((bp[0x53] >> 6) & 63);
    c.filtC = ((bp[0x53] >> 12) & 63) + ((bp[0x53] >> 18) & 63) + (bp[0x54] & 63);
    c.filtN = ((bp[0x54] >> 6) & 63) + ((bp[0x54] >> 12) & 63);
    c.gamma = (copy >> 7) & 3;
    c.clampTB = copy & 3;
    c.filter = !c.toXfb && !c.half && (c.filtP || c.filtN || c.filtC != 64 || c.gamma);
    c.drop = 0;
    if (c.toXfb)
    {
        c.drop = (g_cxGxDropXfb & 1) || g_cxRtSkipNow;
        g_cxGxDropXfb >>= 1;
        if (c.drop) g_cxXfbDropped++;
        if (g_cxRtSkipNow) g_cxRtSkipped++;
    }
    s->gxBackend->copy(s->gxBackend->user, &c);
    if (c.toXfb)
    {
        s->gx->xfbCopies++;
        cx_gx_dec_frame();
        rt_skip_next(&c);
    }
    else s->gx->textureCopies++;
}

int cx_gx_tmem_put(CxSystem *s, u32 dst, const u8 *src, u32 n)
{
    static u32 s_loads;
    CxGxBackend *be = s->softGpu ? NULL : s->gxBackend;
    u32 h, i;
    if (dst >= CX_TMEM_SIZE) return 0;
    if (n > CX_TMEM_SIZE - dst) n = CX_TMEM_SIZE - dst;
    if (!memcmp(s->gx->tmem + dst, src, n)) return 0;
    if (be && be->tmemWrite) be->tmemWrite(be->user);
    memcpy(s->gx->tmem + dst, src, n);
    h = ++s_loads * 2654435761u;
    for (i = dst >> 9; i < (dst + n + 511) >> 9; i++) s_tlutHash[i] = h;
    if (be && be->tmemLoaded) be->tmemLoaded(be->user, dst, n, s->gx->tmem + dst, h);
    return 1;
}

static CX_NOINLINE void bp_work(CxSystem *s, u32 reg)
{
    const u32 *bp = s->gpu.bpRegs;
    if (reg >= BP_TEV_REGS && reg < BP_TEV_REGS + 8)
    {
        u32 v = bp[reg], i = (reg - BP_TEV_REGS) >> 1;
        s16 *r = (v >> 23) & 1 ? s->gx->tevKonst[i] : s->gx->tevReg[i];
        if (reg & 1)
        {
            r[2] = s11(v);
            r[1] = s11(v >> 12);
        }
        else
        {
            r[0] = s11(v);
            r[3] = s11(v >> 12);
        }
        return;
    }
    if (reg == BP_LOADTLUT1)
    {
        u32 src = (bp[BP_LOADTLUT0] << 5) & g_cxRamMask, dst = (bp[reg] & 0x3FF) << 9, n = ((bp[reg] >> 10) & 0x7FF) << 5;
        if (dst + n > CX_TMEM_SIZE) n = CX_TMEM_SIZE - dst;
        if (src + n > g_cxRamAlloc) n = g_cxRamAlloc - src;
        if (!memcmp(s->gx->tmem + dst, s->bus.ram + src, n)) return;
        if (s->gxBackend && s->gxBackend->tmemWrite) s->gxBackend->tmemWrite(s->gxBackend->user);
        memcpy(s->gx->tmem + dst, s->bus.ram + src, n);
        {
            u32 h = 2166136261u, i;
            for (i = 0; i + 4 <= n; i += 4)
                h = (h ^ cx_load_be32(s->gx->tmem + dst + i)) * 16777619u;
            for (i = dst >> 9; i < (dst + n + 511) >> 9 && i < (CX_TMEM_SIZE >> 9); i++) s_tlutHash[i] = h;
            if (s->gxBackend && s->gxBackend->tmemLoaded) s->gxBackend->tmemLoaded(s->gxBackend->user, dst, n, s->gx->tmem + dst, h);
        }
        return;
    }
    if (reg == BP_TRIGGER_COPY && !s->softGpu)
    {
        if (g_cxGxCopyHook) g_cxGxCopyHook(s, 0);
        if (s->gxBackend) hw_copy(s, bp);
        if (g_cxGxCopyHook) g_cxGxCopyHook(s, 1);
        return;
    }
    if (reg == BP_TRIGGER_COPY)
    {
        u32 copy = bp[BP_TRIGGER_COPY];
        Rect r = copy_rect(bp);
        if (g_cxGxCopyHook) g_cxGxCopyHook(s, 0);
        if (copy & (1u << 14)) copy_to_xfb(s, bp, r, copy);
        else copy_to_texture(s, bp, r, copy);
        if (copy & (1u << 11)) clear_rect(s, bp, r);
        if (g_cxGxCopyHook) g_cxGxCopyHook(s, 1);
    }
}

volatile u32 g_cxBbox[4];
volatile int g_cxBboxActive;
int g_cxBboxEnable, g_cxBboxForce = -1;

void cx_gx_bp(CxSystem *s, u32 reg)
{
    if (!s->gx) return;
    if (reg - BP_TEV_REGS < 8)
    {
        u32 v = s->gpu.bpRegs[reg], i = (reg - BP_TEV_REGS) >> 1;
        s16 *r = (v >> 23) & 1 ? s->gx->tevKonst[i] : s->gx->tevReg[i];
        if (reg & 1)
        {
            r[2] = s11(v);
            r[1] = s11(v >> 12);
        }
        else
        {
            r[0] = s11(v);
            r[3] = s11(v >> 12);
        }
        return;
    }
    if (reg == 0x66 && g_cxTexQuickFmt)
    {
        g_cxTexInvalGen++;
        s->gpu.bpGen++;
    }
    if (reg == 0x55 || reg == 0x56)
    {
        u32 v = s->gpu.bpRegs[reg], k = reg == 0x55 ? 0 : 2;
        g_cxBbox[k] = v & 0x3FF;
        g_cxBbox[k + 1] = (v >> 10) & 0x3FF;
        if (g_cxBboxEnable) g_cxBboxActive = 1;
        return;
    }
    if (reg == 0x63)
    {
        cx_gx_preload(s);
        return;
    }
    if (reg == BP_LOADTLUT1 || reg == BP_TRIGGER_COPY) bp_work(s, reg);
}

enum { RAMQ_N = 16, RAMQ_CAP = 128 * 1024 };
struct RamQEntry
{
    volatile u32 ready;
    u32 addr, len;
    u64 frame;
    u8 *data;
};
static RamQEntry s_ramq[RAMQ_N];
static u32 s_ramqHead, s_ramqTail;
volatile int g_cxGxRamQ;
u32 g_cxGxRamQStats[3];

void cx_gx_ramq_reset(void)
{
    u32 i;
    for (i = 0; i < RAMQ_N; i++) s_ramq[i].ready = 0;
    s_ramqHead = s_ramqTail = 0;
    g_cxGxRamQ = 0;
}

u8 *cx_gx_ramq_begin(u32 addr, u32 len, u64 frame)
{
    RamQEntry *e = &s_ramq[s_ramqHead % RAMQ_N];
    if (e->ready || !len || len > RAMQ_CAP)
    {
        g_cxGxRamQStats[1]++;
        return NULL;
    }
    if (!e->data) e->data = (u8 *)malloc(RAMQ_CAP);
    if (!e->data) return NULL;
    e->addr = addr;
    e->len = len;
    e->frame = frame;
    return e->data;
}

void cx_gx_ramq_commit(void)
{
    RamQEntry *e = &s_ramq[s_ramqHead % RAMQ_N];
    cx_lwsync();
    e->ready = 1;
    s_ramqHead++;
    g_cxGxRamQ = 1;
}

void cx_gx_ramq_apply(CxSystem *s)
{
    g_cxGxRamQ = 0;
    cx_lwsync();
    for (;;)
    {
        RamQEntry *e = &s_ramq[s_ramqTail % RAMQ_N];
        u32 a, len;
        if (!e->ready) break;
        cx_lwsync();
        a = e->addr & g_cxRamMask;
        len = e->len;
        if (s->frames - e->frame > 16 || a >= g_cxRamAlloc || len > g_cxRamAlloc - a) g_cxGxRamQStats[2]++;
        else
        {
            cx_bus_code_written(&s->bus, a, len);
            memcpy(cx_ram(s, a), e->data, len);
            cx_bus_mark(&s->bus, a & ~31u, len + (a & 31));
            if (g_cxSplitOn) cx_split_bulk(s, a, len);
            g_cxGxRamQStats[0]++;
        }
        cx_lwsync();
        e->ready = 0;
        s_ramqTail++;
    }
}
