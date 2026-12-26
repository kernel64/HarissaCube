// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#ifndef CX_HW_H
#define CX_HW_H

#include "../common/cx_types.h"
#include "../cpu/cx_gekko.h"
#include "../disc/cx_disc.h"
#include "../mem/cx_bus.h"

struct CxSystem;

enum
{
    CX_INT_PI = 0x1, CX_INT_RSW = 0x2, CX_INT_DI = 0x4, CX_INT_SI = 0x8, CX_INT_EXI = 0x10, CX_INT_AI = 0x20,
    CX_INT_DSP = 0x40, CX_INT_MEM = 0x80, CX_INT_VI = 0x100, CX_INT_PE_TOKEN = 0x200, CX_INT_PE_FINISH = 0x400,
    CX_INT_CP = 0x800, CX_INT_DEBUG = 0x1000, CX_INT_HSP = 0x2000, CX_INT_RST_BUTTON = 0x10000
};

struct CxPI
{
    u32 cause, mask;
    u32 fifoBase, fifoEnd, fifoWp;
    u32 resetCode, unknown, busStrength, errorCause;
};

struct CxVI
{
    u16 regs[0x80 / 2];
    u32 halfLine;
    u32 nextSiPoll;
    u64 lineStartCycle;
    u64 fields;
    u32 ticksPerHalfLine;
};

struct CxPadState
{
    int connected;
    u16 buttons;
    u8 stickX, stickY, cX, cY, trigL, trigR, analogA, analogB;
};

struct CxSI
{
    u32 out[4], inHi[4], inLo[4];
    u32 poll, comcsr, status, exiClock;
    u8 buf[128];
    u8 mode[4];
    u8 rumble[4];
};

struct CxEXIChannel
{
    u32 status, dmaAddr, dmaLen, control, imm;
};

struct CxMemcard
{
    u8 *data;
    u32 size;
    u32 mbits;
    u32 command, position, address, status;
    int interruptSwitch, interruptSet;
    u8 program[128];
    u64 cmdDoneAt, xferDoneAt;
    int dirty;
    u64 lastChange;
    char path[260];
};

struct CxEXI
{
    CxEXIChannel ch[3];
    CxMemcard card[2];
    u8 *rom;
    u32 iplCommand, iplCommandBytes, iplCursor;
    u8 sram[0x44];
    char uart[256];
    u32 uartLen;
};

struct CxDI
{
    u32 sr, cvr, cmd[3], mar, length, cr, imm, cfg;
    int driveState;
    u32 error;
    u32 pendingInt;
    u64 reads;
    int dtkEnabled, stream, stopAtTrackEnd;
    u64 audioPos, curStart, nextStart;
    u32 curLength, nextLength;
    s32 hist[4];
    s16 pcm[56];
    u32 pcmPos;
    u32 frac;
};

struct CxAI
{
    u32 control, volume, sampleCounter, interruptTiming;
    u64 lastCycle;
    u32 cyclesPerSample;
};

struct CxZeldaRender
{
    s16 buf[13][0x50];
    s16 resampleCoeffs[0x100], patterns[0x100], sineTable[0x80], afcCoeffs[0x20];
    u32 vpbBase, reverbBase, outL, outR;
    u16 outVolume;
    int prepared;
    u16 reverbFrame[4];
    s16 reverbLast8[4][8];
};

enum
{
    CX_ZELDA_MAKE_DOLBY_LOUDER = 0x02, CX_ZELDA_FOUR_MIXING_DESTS = 0x08, CX_ZELDA_TINY_VPB = 0x10,
    CX_ZELDA_VOLUME_EXPLICIT_STEP = 0x20,
    CX_ZELDA_NO_ARAM = 0x1000
};

struct CxZelda
{
    u32 flags;
    int state;
    u32 expected;
    u32 buf[64];
    u32 rd, wr, pending;
    int canExec;
    u32 reqFrames, curFrame, curVoice, syncMaxVoice;
    u16 voicesPerFrame;
    u16 skip[256];
    int secondHalf;
    CxZeldaRender r;
};

struct CxAX
{
    int buf[9][160];
    u16 cmdlist[512];
    u32 compressorPos;
};

struct CxDSP
{
    u16 control;
    u16 aramInfo, aramMode, aramRefresh;
    u32 aramMMAddr, aramARAddr, aramCount;
    u32 audioSource, audioCurrent;
    u16 audioControl;
    u32 audioBlocksLeft;
    u32 cpuMailbox;
    u32 mail[32];
    u8 mailInt[32];
    u32 mailHead, mailCount, lastMail;
    int halted;
    u16 pendingIntBits;
    u64 initCodeClearTb;
    int ucode;
    u32 ucodeCrc;
    u32 romNextParam, romRamAddr, romLength;
    int axState, axCmdlistSize, axUploadSetup, axUploadSteps, axNeedsResume;
    u32 axUploadIramAddr, axUploadIramSize;
    CxZelda zelda;
    CxAX ax;
    u8 *aram;
};

enum { CX_UCODE_ROM = 0, CX_UCODE_INIT, CX_UCODE_AX, CX_UCODE_CARD, CX_UCODE_ZELDA, CX_UCODE_GBA, CX_UCODE_UNKNOWN };

struct CxMI
{
    u16 regs[0x80 / 2];
};

struct CxGPU
{
    u8 gatherPipe[128];
    u32 gatherCount;
    u16 cpStatus, cpCtrl, cpClear, cpPerf, cpUnk0A;
    u32 fifoBase, fifoEnd, fifoHi, fifoLo, fifoDistance, fifoWp, fifoRp, fifoBp;
    int cpInterrupt;
    u16 peZConf, peAlphaConf, peDstAlpha, peAlphaMode, peAlphaRead, peCtrl, peToken;
    u16 peTokenPending;
    int peTokenIntPending, peFinishIntPending, peSignalToken, peSignalFinish, peEventRaised;
    u32 vcdLo, vcdHi, vat[8][3];
    u32 vtxSize[8];
    u32 cpRegs[256];
    u32 bpRegs[256];
    u32 bpMask;
    u32 bpGen, cpGen;
    u8 *pending;
    u32 pendingLen, pendingCap;
    u64 commands, primitives, vertices, displayLists, drawDones, efbCopies;
    u64 fifoBytes, listBytes, retries;
    u64 (*clock)(void);
    u64 ticksParse;
    u64 ticksPipe, ticksVertices, ticksBackend;
    u64 hwDraws, hwVertices;
    struct CxGpuRing *ring;
    int mode;
    u64 xfbCopies;
};

enum { CX_GPU_DIRECT = 0, CX_GPU_FEED = 1, CX_GPU_RENDER = 2, CX_GPU_SKIM = 3, CX_GPU_HANDOFF = 4 };

enum { CX_GPU_PARSER_QUEUE = 1024 };
struct CxGpuParserResult
{
    u32 finishes;
    u32 tokens, token;
    u32 tokenInt;
    u32 tokenMark;
};
struct CxGpuParser
{
    u8 *buf;
    u32 size;
    volatile u32 wr, rd;
    u32 wrLocal, rdSeen;
    volatile u32 done;
    volatile u32 sleeping;
    u32 seq;
    u32 latency;
    u32 window;
    u32 qSeq[CX_GPU_PARSER_QUEUE];
    u64 qWhen[CX_GPU_PARSER_QUEUE];
    u32 qHead, qCount;
    CxGpuParserResult res[CX_GPU_PARSER_QUEUE];
    struct CxSystem *ps;
    void (*kick)(void *user);
    void (*yield)(void *user);
    void *user;
    int winOpen;
    u8 *winBase;
    u32 winPrefix;
    void (*winClose)(void *user);
    void *winUser;
    u64 cpuWaits;
    u64 kicks;
    u64 chunks, bytes;
};

struct CxGpuRing
{
    u8 *buf;
    u32 size;
    volatile u32 wr;
    volatile u32 rd;
    u32 wrLocal;
    u32 rdSeen;
    u32 wrPublished;
    volatile u32 sleeping;
    volatile u32 markDone;
    u32 markSeq;
    u32 markWait;
    struct CxSystem *rs;
    void (*kick)(void *user);
    void (*yield)(void *user);
    void (*special)(void *user, u32 kind, u32 arg);
    void *user;
    u64 producerWaits;
    u64 dropped;
    u64 ticksLists, ticksFeed;
    struct CxGpuParser *parser;
    int convert;
    u32 cvMatA, cvMatB;
    u8 *cvLast;
    u32 cvEnd;
    int cvDecSent;
    volatile int cvBbox;
    float cvDec[14 * 2 * 4];
    u64 converted, convertedBytes;
};

int cx_gpu_split_begin(struct CxSystem *s, CxGpuRing *r, u32 size);
void cx_gpu_split_end(struct CxSystem *s);
void cx_gpu_ring_publish(struct CxSystem *s);
void cx_gpu_ring_special(struct CxSystem *s, u32 kind, u32 arg);
enum { CX_RTC_DRAW, CX_RTC_BP, CX_RTC_BPCOPY, CX_RTC_BPTEX, CX_RTC_CP, CX_RTC_XF, CX_RTC_XFIDX, CX_RTC_CALL, CX_RTC_OTHER,
       CX_RTC_PRESENT, CX_RTC_SPECIAL, CX_RTC_COUNT };
extern u64 g_cxRtcTicks[CX_RTC_COUNT], g_cxRtcCount[CX_RTC_COUNT];
extern u64 g_cxRtlTicks[CX_RTC_COUNT], g_cxRtlCount[CX_RTC_COUNT];
enum { CX_RING_THP = 0x40, CX_RING_DROPXFB = 0x41, CX_RING_MARK = 0x42, CX_RING_SPLITRAM = 0x43 };
u32 cx_gpu_skim(struct CxSystem *s, const u8 *p, u32 n);
void cx_gpu_ring_sync(struct CxSystem *s);
extern u64 g_cxPeSyncs, g_cxPeSyncParse, g_cxPeSyncDrain, g_cxPeSyncBytes, g_cxPeMarks, g_cxPeDrawnWaits, g_cxPeDrawnTicks;
void cx_gpu_wait_drawn(CxSystem *s);
extern u32 g_cxGpuLatencyGame;
extern int g_cxGpuLatencyForce;
extern u32 g_cxGpuLatencyBig;
extern int g_cxPeMark;
extern int g_cxXfSnap;
extern u64 g_cxXfSnaps;
extern u32 g_cxGpuLate;
extern u64 g_cxGpuLateN, g_cxGpuLateEvents, g_cxGpuLateIdle, g_cxGpuLateMax;
extern int g_cxPeTokLog;
extern u32 g_cxPeTokSkip[8], g_cxPeTokSkipN;
extern int g_cxPeSync, g_cxPeSyncForce;
void cx_gpu_split_resync(struct CxSystem *s);
u32 cx_gpu_ring_consume(CxGpuRing *r);
int cx_gpu_parser_begin(struct CxSystem *s, CxGpuParser *p, u32 size, u32 latency);
void cx_gpu_parser_end(struct CxSystem *s);
u32 cx_gpu_parser_run(CxGpuParser *p);
u64 cx_gpu_xfb_copies(struct CxSystem *s);
u64 cx_gpu_primitives(struct CxSystem *s);
u32 cx_gpu_copy_dest(struct CxSystem *s);

struct CxSystem
{
    CxBus bus;
    CxGekko cpu;
    CxDisc *disc;
    char gameId[8];
    int ntsc;
    CxPI pi;
    CxVI vi;
    CxSI si;
    CxEXI exi;
    CxDI di;
    CxAI ai;
    CxDSP dsp;
    CxMI mi;
    CxGPU gpu;
    CxPadState pads[4];
    struct CxJit *jit;
    struct CxGx *gx;
    int softGpu;
    struct CxGxBackend *gxBackend;
    u32 rtcBase;
    u32 fixedRtc;
    u64 frames;
    void (*onField)(void *ctx, CxSystem *sys);
    void (*audioSink)(void *user, const u8 *samples, u32 len, u32 rate);
    void *audioUser;
    u8 audioStage[2048];
    u32 audioStageLen;
    void *fieldCtx;
};

int cx_system_init(CxSystem *s);
void cx_system_free(CxSystem *s);
int cx_system_load_fonts(CxSystem *s, const char *dir);
int cx_system_boot_disc(CxSystem *s, CxDisc *disc);
int cx_system_run_function(CxSystem *s, u32 addr);
void cx_system_reset_hardware(CxSystem *s);
void cx_system_run(CxSystem *s, u64 cycles);

void cx_pi_set_interrupt(CxSystem *s, u32 cause, int set);
void cx_pi_map(CxSystem *s);
void cx_pi_reset(CxSystem *s);

void cx_vi_map(CxSystem *s);
void cx_vi_reset(CxSystem *s);
void cx_vi_event(CxSystem *s);
void cx_vi_retime(CxSystem *s);
void cx_system_set_clock(CxSystem *s, u32 pct);
u32 cx_vi_xfb_top(const CxSystem *s);
void cx_vi_size(const CxSystem *s, u32 *w, u32 *h);
void cx_vi_xfb_layout(const CxSystem *s, u32 *w, u32 *h, u32 *lineBytes);
int cx_vi_scanout(const CxSystem *s, u8 *rgb, u32 maxW, u32 maxH, u32 *outW, u32 *outH);

void cx_si_map(CxSystem *s);
void cx_si_reset(CxSystem *s);
void cx_si_poll(CxSystem *s);
void cx_si_event(CxSystem *s);
u32 cx_si_poll_lines(const CxSystem *s);

void cx_exi_map(CxSystem *s);
void cx_exi_reset(CxSystem *s);
int cx_memcard_insert(CxSystem *s, int slot, const char *path);
int cx_memcard_flush(CxSystem *s, int slot);
extern int g_cxCardLog;
extern int g_cxDiLog;
typedef struct CxDiscStat
{
    u64 reads, bytes, flight, idle;
    u64 start, snap;
    int active;
} CxDiscStat;
extern CxDiscStat g_cxDiscStat;
void cx_discstat_begin(CxSystem *s, u32 bytes);
void cx_discstat_end(CxSystem *s);
int cx_memcard_busy(const CxSystem *s, int slot);
void cx_memcard_eject(CxSystem *s, int slot);
void cx_memcard_select(CxSystem *s, int slot, int selected);
u8 cx_memcard_byte(CxSystem *s, int slot, u8 in);
void cx_memcard_dma(CxSystem *s, int slot, u32 addr, u32 len, int write);
void cx_memcard_event(CxSystem *s, int slot);
void cx_exi_update_interrupts(CxSystem *s);

void cx_di_map(CxSystem *s);
void cx_di_reset(CxSystem *s);
void cx_di_event(CxSystem *s);
int cx_di_read_to_ram(CxSystem *s, u64 discOffset, u32 ramAddr, u32 len);
enum { CX_DISC_MAX = 4 };
void cx_di_set_discs(CxSystem *s, const char *const *paths, int count, int current, CxDisc *booted);
int cx_di_disc_count(void);
int cx_di_disc_index(void);
int cx_di_change_disc(CxSystem *s, int index);
int cx_di_put_disc(CxSystem *s, int index);
void cx_di_tick(CxSystem *s);
void cx_di_discs_free(CxSystem *s);
void cx_di_pi_reset(CxSystem *s);
extern int g_cxDiscAuto;

void cx_ai_map(CxSystem *s);
void cx_ai_reset(CxSystem *s);
void cx_ai_event(CxSystem *s);
void cx_ai_retime(CxSystem *s);

void cx_dsp_map(CxSystem *s);
void cx_dsp_push_mail(CxSystem *s, u32 mail, int interrupt, u64 cyclesLater);
void cx_dsp_raise(CxSystem *s, u16 bits);
void cx_dsp_set_rom_ucode(CxSystem *s);
void cx_zelda_init(CxSystem *s, u32 crc);
void cx_zelda_mail(CxSystem *s, u32 mail);
void cx_dsp_reset(CxSystem *s);
void cx_dsp_event(CxSystem *s, int ev);
int cx_dsp_aram_busy(const CxSystem *s);
int cx_dsp_no_mail(const CxSystem *s);

enum { CX_DSPW_QUEUE = 1024, CX_DSPW_OUT = 4096 };
struct CxDspWorker
{
    struct CxSystem *sys;
    u32 inMail[CX_DSPW_QUEUE];
    u32 inArg[CX_DSPW_QUEUE];
    u8 inKind[CX_DSPW_QUEUE];
    u64 inWhen[CX_DSPW_QUEUE];
    u32 outEnd[CX_DSPW_QUEUE];
    volatile u32 inWr;
    volatile u32 done;
    u32 delivered;
    u32 outKind[CX_DSPW_OUT], outVal[CX_DSPW_OUT], outInt[CX_DSPW_OUT];
    u32 outWr;
    volatile u32 outRd;
    u32 latency, window;
    u64 intWhen;
    int capturing;
    volatile u32 sleeping;
    void (*kick)(void *user);
    void (*yield)(void *user);
    void *user;
    u64 (*clock)(void);
    u64 ticks, mails, waits, kicks, waitTicks;
    u64 syncs, syncWaits;
};
int cx_dsp_worker_begin(CxSystem *s, CxDspWorker *w, u32 latency, u32 window);
void cx_dsp_worker_end(CxSystem *s);
u32 cx_dsp_worker_run(CxDspWorker *w);
void cx_dsp_worker_sync(CxSystem *s);
void cx_dsp_worker_loaded(CxSystem *s);
void cx_dsp_audio_catch_up(CxSystem *s);
void cx_dsp_audio_rate_changed(CxSystem *s);
void cx_zelda_setup(CxSystem *s, u32 vpbBase, u32 tables, u32 afc, u32 reverbBase);
void cx_zelda_prepare_frame(CxSystem *s);
void cx_zelda_add_voice(CxSystem *s, u16 id);
void cx_zelda_finalize_frame(CxSystem *s);
void cx_zelda_render_check(CxSystem *s);
int cx_zelda_selftest(u32 cases, u32 seed);
void cx_zelda_bench(u32 n, u64 (*clock)(void), double cyclesPerTick);
struct CxZeldaProf
{
    int on;
    u64 (*clock)(void);
    u64 t[8], n[8];
};
extern CxZeldaProf g_cxZeldaProf;
void cx_di_stream_mix(CxSystem *s, s32 *lr, u32 n, u32 outRate);
extern int g_cxAxDebug;
extern int g_cxAxOld;
void cx_ax_command_list(CxSystem *s, u32 addr, u32 size);
int cx_ax_selftest(u32 cases, u32 seed);
void cx_ax_bench(u32 n, u64 (*clock)(void), double cyclesPerTick);

void cx_mi_map(CxSystem *s);
void cx_mi_reset(CxSystem *s);

void cx_gpu_map(CxSystem *s);
void cx_gpu_reset(CxSystem *s);
void cx_gpu_free(CxSystem *s);
void cx_gpu_event(CxSystem *s);
void cx_gpu_gather_bytes(struct CxSystem *s, const u8 *p, u32 n);
extern int (*g_cxGatherRedirect)(struct CxSystem *s, const u8 *p, u32 n);
int cx_gpu_split_ready(struct CxSystem *s);
u32 cx_gpu_split_wp(struct CxSystem *s, u32 bursts);
void cx_gpu_split_account(struct CxSystem *s, u32 bursts);
void cx_gpu_split_ram(u8 *ram);
void cx_gpu_split_feed(struct CxSystem *s, const u8 *data, u32 n, u8 *ram);
u32 cx_gpu_split_cp_read(struct CxSystem *s, u32 off, u32 wp);
u32 cx_gpu_split_held(void);
void cx_gpu_split_gate(struct CxSystem *s, int open);
void cx_gpu_split_drop(void);
int cx_gpu_split_parsed(void);
void cx_gpu_split_finish(struct CxSystem *s);
void cx_gpu_split_cut(struct CxSystem *s);
extern void (*g_cxGatherTap)(struct CxSystem *s, const u8 *p, u32 n);
u8 *cx_gpu_gather_open(struct CxSystem *s, u32 room, void (*close)(void *user), void *user);
void cx_gpu_gather_commit(struct CxSystem *s, u32 n);
u32 cx_gpu_vertex_size(const struct CxGPU *g, u32 vat);
extern volatile u32 g_cxDlcEpoch;
void cx_gpu_gather_flush(CxSystem *s);
void cx_gpu_gather_reset(CxSystem *s);

typedef u16 (*CxRead16)(CxSystem *s, u32 offset);
typedef void (*CxWrite16)(CxSystem *s, u32 offset, u16 value);
u32 cx_mmio16_read(CxSystem *s, u32 addr, int size, CxRead16 rd);
void cx_mmio16_write(CxSystem *s, u32 addr, u32 value, int size, CxRead16 rd, CxWrite16 wr);
typedef u32 (*CxRead32)(CxSystem *s, u32 offset);
typedef void (*CxWrite32)(CxSystem *s, u32 offset, u32 value);
u32 cx_mmio32_read(CxSystem *s, u32 addr, int size, CxRead32 rd);
void cx_mmio32_write(CxSystem *s, u32 addr, u32 value, int size, CxRead32 rd, CxWrite32 wr);

static CX_INLINE u8 *cx_ram(CxSystem *s, u32 phys) { return s->bus.ram + (phys & g_cxRamMask); }

#endif
