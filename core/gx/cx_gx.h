// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#ifndef CX_GX_H
#define CX_GX_H

#include "../common/cx_types.h"

struct CxSystem;

enum { CX_EFB_W = 640, CX_EFB_H = 528 };

enum { CX_XF_SIZE = 0x1058 };
enum { CX_VS_CONSTS = 204, CX_VS_DECODE = 176 };

struct CxGx
{
    u32 *color;
    u32 *depth;
    union
    {
        u32 xf[CX_XF_SIZE];
        float xff[CX_XF_SIZE];
    };
    u8 *tmem;
    s16 tevReg[4][4];
    s16 tevKonst[4][4];
    u64 xfbCopies, textureCopies, clears;
    u64 primitives, triangles, pixels;
    u64 emptyBoxes, zFails, alphaFails, culled, clipped, behind;
    u64 lines;
    float vsConst[CX_VS_CONSTS][4];
    u64 vsDirtyMtx;
    u32 vsDirtyNrm;
    u32 vsDirtyMisc;
    u32 xfRegGen;
};

extern u32 g_cxGxEpoch;

int cx_gx_init(CxGx *gx);
void cx_gx_free(CxGx *gx);
void cx_gx_reset(CxGx *gx);
void cx_gx_bp(struct CxSystem *s, u32 reg);
extern int g_cxGxSameState;
void cx_gx_xf_load(struct CxSystem *s, u32 addr, u32 count, const u8 *data);
void cx_gx_xf_indexed(struct CxSystem *s, u32 which, u32 arg);
void cx_gx_draw(struct CxSystem *s, u32 cmd, const u8 *data, u32 n);

struct CxGxVertex
{
    float pos[4];
    float col[2][4];
    float tex[8][3];
    float depth;
};

struct CxGxTex
{
    const u8 *data;
    const u8 *data2;
    const u8 *tlut;
    u32 width, height, format, tlutFormat;
    u32 wrapS, wrapT, linear;
    u32 minFilter;
    float lodBias, minLod, maxLod;
    u32 addr;
    u32 tmem;
    u32 inval;
};

struct CxGxPipe
{
    u32 genMode;
    u32 tevColor[16], tevAlpha[16];
    u32 tref[8];
    u32 ksel[8];
    u32 alphaFunc;
    u32 fogMode;
    u32 dstAlphaOn;
    u32 zTex;
    u32 tevInd[16];
    u32 indRef;
    u32 indShift;
    u32 efbFmt;
    u32 psKeyEnd;
    u64 psHash;
    u32 serial;
    float tevReg[4][4];
    float konst[4][4];
    float alphaRef[2];
    float fog[4];
    float fogColor[4];
    float dstAlpha;
    float zTexBias;
    float zSlope[3];
    float indMtx[3][2][4];
    u32 texUsed;
    CxGxTex tex[8];
    float su[8][2];
    u32 cull;
    u32 zMode;
    u32 blendMode;
    u32 pixelFmt;
    s32 scissor[4];
};

struct CxGxCopy
{
    u32 x, y, w, h;
    u32 dest, stride;
    u32 toXfb;
    u32 format;
    u32 half, intensity, depth;
    float yScale;
    u32 clear;
    u32 clearColor;
    u32 clearZ;
    u32 colorUpdate, alphaUpdate, zUpdate;
    u32 filter, filtP, filtC, filtN, gamma, clampTB;
    u32 drop;
};

enum
{
    CX_VS_NRM = 1, CX_VS_COL0 = 2, CX_VS_COL1 = 4,
    CX_VS_TEX0 = 8,
    CX_VS_TEXIDX = 0x800,
    CX_VS_POINT = 0x1000, CX_VS_LINE = 0x2000,
    CX_VS_MIXED = 0x4000,
    CX_VS_MERGE = 0x8000
};
struct CxGxVsKey
{
    u32 inputs;
    u32 numTexGen, numChan;
    u32 color[2], alpha[2];
    u32 texInfo[8];
    u32 postNormalize;
    u32 dualTex, projOrtho;
    u32 pnIdx;
    u32 keyEnd;
    u64 hash;
};
struct CxGxVsDraw
{
    const CxGxVsKey *key;
    const float (*consts)[4];
    u64 dirtyMtx;
    u32 dirtyNrm, dirtyMisc;
    const float *vertices;
    u32 count;
    const u16 *indices;
    u32 indexCount;
    u32 slot;
};

enum { CX_DLC_CHUNKS = 4 };
struct CxGxDlCached
{
    u32 handle[4];
    u32 inputs, stride, nv, ni;
    u32 nChunks, chunkV[CX_DLC_CHUNKS], chunkI[CX_DLC_CHUNKS];
};

enum { CX_GXF_MAX_OPS = 24 };
struct CxGxFetchOp
{
    u8 kind, type, fmt, count;
    u8 out, array;
    u16 rawOff;
};
struct CxGxFetch
{
    u32 nOps, vtxBytes, outFloats;
    CxGxFetchOp op[CX_GXF_MAX_OPS];
    float init[60];
    u64 hash;
    u32 arrays, arrBase[12], arrStride[12], arrBytes[12];
};
u32 cx_gx_vs_fetch_source(const CxGxVsKey *k, const CxGxFetch *f, char *out, u32 size);
extern int g_cxGxFetch;
extern int g_cxGxMerge;
extern u64 g_cxGxFetchTicks[4];
extern u64 g_cxGxFetchStats[4];

struct CxGxBackend
{
    void *user;
    void (*draw)(void *user, const CxGxPipe *pipe, const CxGxVertex *v, u32 count);
    void (*copy)(void *user, const CxGxCopy *c);
    void (*drawVs)(void *user, const CxGxPipe *pipe, const CxGxVsDraw *d);
    void (*tmemWrite)(void *user);
    void (*preload)(void *user, u32 ramAddr, u32 tmemLine);
    float *(*vsBegin)(void *user, const CxGxPipe *pipe, const CxGxVsDraw *d, u16 **idx, u32 *base);
    void (*vsEnd)(void *user, u32 count, u32 indexCount);
    u8 *(*vsFetchBegin)(void *user, const CxGxPipe *pipe, const CxGxVsDraw *d, const CxGxFetch *f, u16 **idx, u32 *base);
    int (*dlStore)(void *user, const float *v, u32 nv, u32 stride, const u16 *idx, u32 ni, u32 handle[4]);
    void (*dlDraw)(void *user, const CxGxPipe *pipe, const CxGxVsDraw *d, const CxGxDlCached *c);
    u32 (*dlGen)(void *user);
    int (*dlPaused)(void *user);
    void (*tmemLoaded)(void *user, u32 dst, u32 n, const u8 *bytes, u32 hash);
};

void cx_gx_vtxjit_init(void *mem, u32 size, void (*flush)(void *addr, u32 len), int check);
void cx_gx_vtxjit_stats(u64 *checked, u64 *mismatches);
u32 cx_gx_vs_stride(u32 inputs);
u32 cx_gx_vs_source(const CxGxVsKey *k, char *out, u32 size);
void cx_gx_vs_xf_written(struct CxGx *gx, u32 addr, u32 count);
void cx_gx_vs_setup(struct CxSystem *s, u32 vat, CxGxVsKey *k);
void cx_gx_vs_matidx(struct CxSystem *s);
extern u64 g_cxGxTicks[8];
extern u64 g_cxGxSeen[8];
extern u64 g_cxGxCapFail[8];
extern int g_cxDlcMixed;
extern int g_cxGxInList;
extern int g_cxGxDrawTiming;
extern int g_cxGxWidescreen;
extern int g_cxGxDropXfb;
extern volatile u32 g_cxXfbDropped;
extern int g_cxRtSkip, g_cxRtSkipNow;
extern u64 g_cxRtSkipped;
extern u64 g_cxRtStat[4];
extern volatile u32 g_cxRtViLines;
void cx_gx_rt_present(void);
extern volatile u32 g_cxTexWriteGen;
extern int g_cxGxLdCache;
extern int g_cxGxQuadsVs;
extern int g_cxGxFillRule;
extern int g_cxGxHugeDrop;
extern int g_cxGxZFreeze;
extern int g_cxGxVtxSkip;
extern int g_cxGxLogDraws;
extern int g_cxGxZfCulled;
extern int g_cxGxZTexEarly;
extern float g_cxGxZFreezePix;
void cx_gx_zfreeze_track(struct CxSystem *s, u32 cmd, const u8 *data, u32 n);
extern volatile u32 g_cxBbox[4];
extern volatile int g_cxBboxActive;
extern int g_cxBboxEnable, g_cxBboxForce;
void cx_gx_bbox_track(struct CxSystem *s, u32 cmd, const u8 *data, u32 n);
extern int g_cxGxLoadScratch;
extern int g_cxGxVCache;
extern u64 g_cxGxVCacheHits, g_cxGxVCacheMisses;
extern int g_cxGxLoadWarm;
extern int g_cxGxVtxJit2;
extern void (*g_cxGxVtxLock)(void);
extern void (*g_cxGxVtxUnlock)(void);
extern int g_cxGxVtxNoReset;
extern int g_cxGxVtxDump;
extern u64 g_cxGxInterpDraws;
extern int g_cxGxPrefetch;

void cx_gx_pipe_setup(struct CxSystem *s, CxGxPipe *p);
u64 cx_gx_pipe_hash(const CxGxPipe *p);
u32 cx_gx_ps_source(const CxGxPipe *p, char *out, u32 size);
extern int g_cxPsDepthOut;
extern int g_cxPsTevExact;
extern int g_cxPsNoDepth;
extern int g_cxPsIndFix;
extern int g_cxPsDepthViz;
extern int g_cxPsBatchViz;
u32 cx_gx_copy_ps_source(u32 format, int intensity, int depth, int filter, int half, char *out, u32 size);
void cx_gx_hw_draw(struct CxSystem *s, u32 cmd, const u8 *data, u32 n);
void cx_gx_hw_draw_pre(struct CxSystem *s, u32 cmd, const u32 *v, u32 n, u32 stride, u32 each = 0);
void cx_gx_dl_capture_begin(void);
void cx_gx_dl_capture_fail(void);
int cx_gx_dl_capture_end(const float **v, u32 *nv, u32 *stride, u32 *inputs, const u16 **idx, u32 *ni);
void cx_gx_dl_capture_chunks(struct CxGxDlCached *c);
int cx_gx_dl_replay(struct CxSystem *s, u32 cmd, const u8 *data, u32 n, const CxGxDlCached *c);
void cx_gx_vtx_decode(struct CxSystem *s, const float *dec);
void cx_gx_ramq_reset(void);
u8 *cx_gx_ramq_begin(u32 addr, u32 len, u64 frame);
void cx_gx_ramq_commit(void);
void cx_gx_ramq_apply(struct CxSystem *s);
extern volatile int g_cxGxRamQ;
extern u32 g_cxGxRamQStats[3];
extern int g_cxGxRun;
extern u32 g_cxGxGapStat[4];
extern u32 g_cxGxGapNext[256];
extern u32 g_cxGxGapReg[2][256];
extern u64 g_cxGxRunStat[2];
extern u64 g_cxGxRunWhy[8];
struct CxGxRunWrite
{
    u32 at, reg, value, old;
};
void cx_gx_run_offer(const u8 *const *data, const u32 *n, u32 k, const CxGxRunWrite *w = NULL, u32 nw = 0);
u32 cx_gx_run_taken(void);
extern int g_cxGxDecMerge;
void cx_gx_dec_frame(void);
u32 cx_gx_vtx_prepare(struct CxSystem *s, u32 vat, u32 matA, u32 matB, const float **dec);
void cx_gx_vtx_convert(struct CxSystem *s, const u8 *data, u32 n, u32 *dst);
void cx_gx_tex_decode(const CxGxTex *t, u32 *argb, u32 pitch);
void cx_gx_tex_decode_ref(const CxGxTex *t, u32 *argb, u32 pitch);
u32 cx_gx_tex_levels(const CxGxTex *t);
void cx_gx_tex_level(const CxGxTex *t, u32 n, CxGxTex *l);
extern int g_cxGxMips;
u64 cx_gx_tex_hash(const CxGxTex *t);
u64 cx_gx_tex_hash_whole(const CxGxTex *t);
u64 cx_gx_tex_hash_quick(const CxGxTex *t, u32 lines);
extern u32 g_cxTexQuickFull;
extern int g_cxTexQuickFullForce;
extern u32 g_cxTexQuickFmt;
extern int g_cxTexQuickFmtForce;
extern u32 g_cxTexInvalGen;
int cx_gx_tex_quick_whole(const CxGxTex *t);

enum { CX_TMEM_SIZE = 0x100000 };

void cx_gx_tex_setup(struct CxSystem *s, u32 map, CxGxTex *t);
void cx_gx_preload(struct CxSystem *s);
void cx_gx_preload_copy(u32 addr);
void cx_gx_preload_reset(void);
int cx_gx_tmem_put(struct CxSystem *s, u32 dst, const u8 *src, u32 n);
u32 cx_gx_tlut_hash(const CxGx *gx, const u8 *tlut);
void cx_gx_tlut_replica(const u8 *tmem, const u32 *hashes);
const u32 *cx_gx_tlut_hashes(void);
void cx_gx_tex_sample(const CxGxTex *t, float u, float v, float lod, u8 *rgba);

extern s64 g_cxGxDrawMax;
extern u64 g_cxGxDrawLogLo, g_cxGxDrawLogHi;
extern u32 g_cxGxPixLog;

#endif
