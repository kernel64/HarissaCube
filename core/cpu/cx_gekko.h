// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#ifndef CX_GEKKO_H
#define CX_GEKKO_H

#include "../common/cx_types.h"
#include "../mem/cx_bus.h"
#include "../system/cx_sched.h"

enum
{
    CX_SPR_XER = 1, CX_SPR_LR = 8, CX_SPR_CTR = 9, CX_SPR_DSISR = 18, CX_SPR_DAR = 19, CX_SPR_DEC = 22,
    CX_SPR_SDR1 = 25, CX_SPR_SRR0 = 26, CX_SPR_SRR1 = 27, CX_SPR_TBL = 268, CX_SPR_TBU = 269,
    CX_SPR_SPRG0 = 272, CX_SPR_EAR = 282, CX_SPR_TBL_W = 284, CX_SPR_TBU_W = 285, CX_SPR_PVR = 287,
    CX_SPR_IBAT0U = 528, CX_SPR_DBAT0U = 536, CX_SPR_IBAT4U = 560, CX_SPR_DBAT4U = 568, CX_SPR_HID4 = 1011, CX_SPR_GQR0 = 912, CX_SPR_HID2 = 920, CX_SPR_WPAR = 921,
    CX_SPR_DMAU = 922, CX_SPR_DMAL = 923, CX_SPR_UMMCR0 = 936, CX_SPR_UPMC1 = 937, CX_SPR_UPMC2 = 938,
    CX_SPR_USIA = 939, CX_SPR_UMMCR1 = 940, CX_SPR_UPMC3 = 941, CX_SPR_UPMC4 = 942, CX_SPR_MMCR0 = 952,
    CX_SPR_PMC1 = 953, CX_SPR_PMC2 = 954, CX_SPR_SIA = 955, CX_SPR_MMCR1 = 956, CX_SPR_PMC3 = 957,
    CX_SPR_PMC4 = 958, CX_SPR_HID0 = 1008, CX_SPR_HID1 = 1009, CX_SPR_IABR = 1010, CX_SPR_DABR = 1013,
    CX_SPR_L2CR = 1017
};

enum
{
    CX_MSR_POW = 1u << 18, CX_MSR_ILE = 1u << 16, CX_MSR_EE = 1u << 15, CX_MSR_PR = 1u << 14,
    CX_MSR_FP = 1u << 13, CX_MSR_ME = 1u << 12, CX_MSR_FE0 = 1u << 11, CX_MSR_SE = 1u << 10,
    CX_MSR_BE = 1u << 9, CX_MSR_FE1 = 1u << 8, CX_MSR_IP = 1u << 6, CX_MSR_IR = 1u << 5,
    CX_MSR_DR = 1u << 4, CX_MSR_RI = 1u << 1, CX_MSR_LE = 1u << 0
};

static const u32 CX_HID0_DCE = 1u << 14;
static const u32 CX_HID2_LSQE = 1u << 31, CX_HID2_WPE = 1u << 30, CX_HID2_PSE = 1u << 29, CX_HID2_LCE = 1u << 28;

enum
{
    CX_EXC_ISI = 1u << 0,
    CX_EXC_DSI = 1u << 1,
    CX_EXC_ALIGNMENT = 1u << 2,
    CX_EXC_PROGRAM = 1u << 3,
    CX_EXC_FPU_UNAVAILABLE = 1u << 4,
    CX_EXC_SYSCALL = 1u << 5,
    CX_EXC_DECREMENTER = 1u << 6,
    CX_EXC_EXTERNAL = 1u << 7,
    CX_EXC_PERFMON = 1u << 8,
    CX_EXC_SYNC = CX_EXC_ISI | CX_EXC_DSI | CX_EXC_ALIGNMENT | CX_EXC_PROGRAM | CX_EXC_FPU_UNAVAILABLE | CX_EXC_SYSCALL
};

enum
{
    CX_PROG_FP = 1u << 20, CX_PROG_ILLEGAL = 1u << 19, CX_PROG_PRIVILEGED = 1u << 18, CX_PROG_TRAP = 1u << 17
};

enum
{
    CX_GEKKO_HZ = 486000000,
    CX_BUS_HZ = 162000000,
    CX_TB_DIVIDER = 12
};

extern u32 g_cxClockPct;
extern u32 g_cxCpuHz;

struct CxMemProf
{
    u64 insns, idleInsns, loads, stores, l1Miss, l2Miss, storeL1Miss, storeL2Miss;
    u64 lhs[4], alias[4];
    u32 idleLo, idleHi;
    u32 ringAddr[16], ringPc[16];
    u64 ringAt[16];
    u32 pairStore[4096], pairLoad[4096];
    u64 pairCount[4096];
    u32 prevPc, prevOp;
    u64 bcFwd[2], bcBack[2];
    u32 ringPos;
    u32 l1Tag[64][4], l2Tag[512][8];
    u64 l1Use[64][4], l2Use[512][8], tick;
};
extern struct CxMemProf *g_cxMemProf;
static inline u64 cx_hz(void) { return (u64)g_cxCpuHz * g_cxClockPct / 100; }
static inline u64 cx_cycles_to_tb(u64 dc)
{
    return g_cxClockPct == 100 ? dc / CX_TB_DIVIDER : dc * 100 / ((u64)CX_TB_DIVIDER * g_cxClockPct);
}
static inline u64 cx_tb_to_cycles(u64 n)
{
    return g_cxClockPct == 100 ? n * CX_TB_DIVIDER : (n * CX_TB_DIVIDER * g_cxClockPct + 99) / 100;
}

struct CxGekko;
typedef void (*CxEventFn)(void *ctx, CxGekko *cpu, int ev);

struct CxGekko
{
    u32 gpr[32];
    u64 ps0[32], ps1[32];
    u32 pc, npc;
    u32 cr;
    u32 xer;
    u32 lr, ctr;
    u32 msr;
    u32 fpscr;
    u32 sr[16];
    u32 spr[1024];
    u32 exceptions;
    int reserve;
    u32 reserveAddr;

    u64 cycles;
    u64 tbBase;
    u64 tbCycle;
    u32 decBase;
    u64 decCycle;

    CxBus *bus;
    CxScheduler sched;
    CxEventFn onEvent;
    void *eventCtx;

    u32 *ibat, *dbat;
    int stop;
    u32 batGen;
    u32 lastFpRound;
    int fastFpu;
};

enum { CX_BAT_SHIFT = 17, CX_BAT_VALID = 1, CX_BAT_WI = 2 };
enum { CX_HID4_SBE = 0x02000000u };

int cx_gekko_init(CxGekko *c, CxBus *bus);
void cx_gekko_free(CxGekko *c);
void cx_gekko_reset(CxGekko *c);

void cx_gekko_run(CxGekko *c, u64 cycles);
u32 cx_gekko_step(CxGekko *c);
void cx_gekko_ic_keep(CxGekko *c, u32 pc);
extern int g_cxIcKeepOff;
extern u32 g_cxGameDead;
int cx_fast_fpu_op(u32 inst);
extern int g_cxFastKeepFlags;
extern int g_cxYieldIdle;
extern int g_cxDrawSkip, g_cxFrameSkip;
extern int g_cxSkipLate, g_cxSkipMax;
extern int g_cxSkipGap;
extern const u32 *g_cxDrawFn;
extern const u32 *const *g_cxDrawPrep;
extern const u32 *const *g_cxDrawFill;
extern u32 g_cxDrawFillPc[4];
extern const u32 *g_cxDrawHold;
extern u32 g_cxDrawSpan[5];
extern int g_cxStepSkip;
extern u32 g_cxDrawStep;
extern u32 g_cxDrawFnPc;
extern int g_cxSearchNone, g_cxSearchNoneForce;
extern int g_cxFastIgnoreEnables;
extern const struct CxWaitLoop *g_cxWaitLoops;
extern int g_cxWaitLoopForce;
extern int g_cxYieldIdleForce;
extern int g_cxIcbiLog;
extern int g_cxFprf;
int cx_interp_estimate(CxGekko *c, u32 inst, const double *in, double *out);
enum { CX_SPR_FPRF_SHADOW = CX_SPR_XER };
static const u32 CX_FPRF_BITS = 0x1F000u;
u32 cx_jit_mcrfs(CxGekko *c, u32 crfs, u32 hostFpscr);
u32 cx_jit_fpscr_bits(CxGekko *c, u32 i, u32 hostFpscr);
void cx_jit_fcmp_nan(CxGekko *c, u32 ordered, double a, double b);
double cx_jit_est_recip(double v);
double cx_jit_est_rsqrt(double v);
void cx_gekko_events(CxGekko *c);

void cx_gekko_set_external(CxGekko *c, int asserted);

void cx_gekko_set_clock(CxGekko *c, u32 pct);
u64 cx_gekko_tb(const CxGekko *c);
void cx_gekko_set_tb(CxGekko *c, u64 tb);
u32 cx_gekko_dec(const CxGekko *c);
void cx_gekko_set_dec(CxGekko *c, u32 dec);

void cx_gekko_update_bats(CxGekko *c);

int cx_gekko_translate(CxGekko *c, u32 ea, int data, int write, u32 *phys);

extern int g_cxRedProf, g_cxRedActive;
void cx_redprof_before(CxGekko *c, u32 word);
void cx_redprof_after(CxGekko *c);
void cx_redprof_load(u32 ea, u32 value, int hw);
void cx_redprof_store(void);
void cx_redprof_report(void);
extern int g_cxStackProf, g_cxStackActive;
void cx_stackprof_before(CxGekko *c, u32 word);
void cx_stackprof_after(CxGekko *c);
void cx_stackprof_access(u32 ea, u32 phys, int size, int store);
void cx_stackprof_report(void);
extern int g_cxCallProf, g_cxCallActive;
extern u32 g_cxCallSkipLo, g_cxCallSkipHi;
extern const char *g_cxCallFile;
void cx_callprof_before(CxGekko *c, u32 word);
void cx_callprof_after(CxGekko *c);
void cx_callprof_report(void);
extern int g_cxJobTrace;
void cx_jobtrace_init(const char *pcs, const char *out);
void cx_jobtrace_before(CxGekko *c, u32 word);
void cx_jobtrace_after(CxGekko *c);
void cx_jobtrace_access(CxGekko *c, u32 phys, int size, int write);
void cx_jobtrace_exception(CxGekko *c, u32 srr0);
void cx_jobtrace_report(void);
void cx_jobtrace_clear(void);
extern int g_cxSpanProf;
extern u64 g_cxSpanGx;
void cx_spanprof_init(const char *out, u64 fromFrame, u64 frames);
void cx_spanprof_vi(u64 frame);
void cx_spanprof_before(CxGekko *c, u32 word);
void cx_spanprof_after(CxGekko *c);
void cx_spanprof_exception(CxGekko *c, u32 srr0);
void cx_spanprof_report(void);
u32 cx_gekko_read(CxGekko *c, u32 ea, int size);
u64 cx_gekko_read64(CxGekko *c, u32 ea);
void cx_gekko_write(CxGekko *c, u32 ea, u32 value, int size);
void cx_gekko_write64(CxGekko *c, u32 ea, u64 value);

void cx_gekko_program_exception(CxGekko *c, u32 cause);
extern u32 g_cxExcStorm;
extern u32 g_cxExcCount[32], g_cxExcPc[32];
void cx_gekko_dsi(CxGekko *c, u32 ea, int write);
extern u32 g_cxMmuUsed;
extern u32 g_cxFmMb, g_cxFmAliasEnd, g_cxFmAlias;
extern u32 g_cxFmFold;
enum { CX_WIN_L1_FOLD = 0x04000000 };
static inline u32 cx_fm_off(u32 ea)
{
    u32 o = ea & (0xFFFFFFFFu >> g_cxFmMb);
    if (g_cxFmFold) o = (o & ~0x04000000u) | ((ea >> 3) & 0x04000000u);
    return o;
}
static inline int cx_fm_aliases(u32 ea)
{
    u32 o = cx_fm_off(ea);
    return o < g_cxFmAliasEnd || (g_cxFmFold && o - (u32)CX_WIN_L1_FOLD < 0x10000u);
}
enum { CX_VM_ENTRIES = 1u << 20 };
extern u32 *g_cxVmTab;
extern u32 g_cxVmReadOnly;
extern CxGekko *g_cxVmOwner;
void cx_gekko_vm_flush(CxGekko *c, int all, u32 ea);
void cx_gekko_vm_fill_bats(int on);
extern void (*g_cxVmFlushHook)(int all, u32 ea);
void cx_gekko_alignment(CxGekko *c, u32 ea);
void cx_gekko_check_exceptions(CxGekko *c);

void cx_gekko_fpscr_changed(CxGekko *c);

#endif
