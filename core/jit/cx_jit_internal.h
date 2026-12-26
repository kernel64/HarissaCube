// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#ifndef CX_JIT_INTERNAL_H
#define CX_JIT_INTERNAL_H

#include "cx_jit.h"
#include "../mem/cx_bus.h"

struct CxJitBlock
{
    u32 pc, phys;
    u32 insns;
    int valid;
    u32 gen;
    int idle;
    int idleCall;
    int replayPure;
    u64 replayT1, replayT3, replayI1, replayI3;
    u32 replayN1, replayN3;
    u32 *body;
    u32 *bodyLinked;
    s8 entryGuest[12];
    s8 entryLoad[12];
    u32 nEntryLoads;
    CxJitBlock *hashNext, *pageNext;
    u32 linkHead;
    u64 profTicks;
    u64 profEntries;
    u32 firstInsns;
    u32 nSeg;
    u32 fpAssumed;
    int vmPc;
    CxJitBlock *vmNext;
    int vmListed;
    u32 segPhys[CX_JIT_MAX_SEG - 1], segInsns[CX_JIT_MAX_SEG - 1];
    u32 codeSum;
    u32 segPc[CX_JIT_MAX_SEG - 1];
    u32 wordsAt;
    int special;
    int noRevive;
};

struct CxJitSegRef
{
    CxJitBlock *block;
    u32 next;
};

struct CxJitLink
{
    u32 *site;
    u32 next;
};

CxJitBlock *cx_jit_new_block(CxJit *j, u32 pc, u32 phys);
void cx_jit_add_block(CxJit *j, CxJitBlock *b);
CxJitBlock *cx_jit_compile(CxJit *j, u32 pc, u32 phys);
int cx_jit_block_at(CxJit *j, u32 pc, u32 phys);
void cx_jit_emit_runtime(CxJit *j);
int cx_jit_link(CxJit *j, u32 *site, CxJitBlock *b, u32 fromPc);
enum { CX_JIT_POLY_MAX = 4 };
u32 *cx_jit_poly_add(CxJit *j, u32 *n, CxJitBlock *b);
u32 cx_jit_idle_probe(const u8 *ram, u32 pc, int calls, u32 *getter);
void cx_jit_unlink(CxJit *j, u32 *site);
void cx_jit_site_to_chain(CxJit *j, u32 *site);
int cx_jit_helper(CxJit *j, u32 pc, u32 index);
int cx_jit_hle_thp(CxJit *j, u32 pc, u32 index);
int cx_jit_hle_thp_old(CxJit *j, u32 pc, u32 index);
int cx_jit_hle_yield(CxJit *j, u32 pc, u32 index);
int cx_jit_hle_wait(CxJit *j, u32 pc, u32 index);
int cx_jit_watch(CxJit *j, u32 pc, u32 index);
extern u32 g_cxWatchPc;
int cx_jit_hle_memcpy(CxJit *j, u32 pc, u32 index);
int cx_jit_hle_sqrt(CxJit *j, u32 pc, u32 index);
int cx_jit_hle_axfx(CxJit *j, u32 pc, u32 index);
int cx_jit_hle_div2u(CxJit *j, u32 pc, u32 index);
int cx_jit_hle_div2i(CxJit *j, u32 pc, u32 index);
int cx_jit_hle_mod2u(CxJit *j, u32 pc, u32 index);
int cx_jit_hle_mod2i(CxJit *j, u32 pc, u32 index);
int cx_jit_hle_ndjudge(CxJit *j, u32 pc, u32 index);
int cx_jit_hle_core2(CxJit *j, u32 pc, u32 index);
int cx_jit_hle_split(CxJit *j, u32 pc, u32 index);
int cx_jit_hle_skipfn(CxJit *j, u32 pc, u32 index);
enum { CX_PHASE_MAX = 48 };
int cx_jit_hle_phasemark(CxJit *j, u32 pc, u32 index);
int cx_jit_phasemark_pc(u32 pc);
extern u32 g_cxPhaseN;
int cx_jit_hle_stepskip(CxJit *j, u32 pc, u32 index);
int cx_jit_hle_stepwait(CxJit *j, u32 pc, u32 index);
extern int g_cxJitMem2;
static CX_INLINE int cx_jit_code_ram(u32 phys)
{
    return phys < CX_RAM_ALLOC || (g_cxWii && g_cxJitMem2 && phys >= CX_MEM2_BASE && phys - CX_MEM2_BASE < CX_MEM2_SIZE);
}
int cx_jit_hle_drawprep(CxJit *j, u32 pc, u32 index);
int cx_jit_hle_drawfill(CxJit *j, u32 pc, u32 index);
int cx_jit_hle_drawhold(CxJit *j, u32 pc, u32 index);
int cx_jit_hle_drawskip(CxJit *j, u32 pc, u32 index);
const u32 *cx_jit_loop_simpyuv_words(u32 *count);
int cx_jit_hle_loop_simpyuv(CxJit *j, u32 pc, u32 index);
const u32 *cx_jit_loop_g4qskin_words(u32 *count);
int cx_jit_hle_loop_g4qskin(CxJit *j, u32 pc, u32 index);
const u32 *cx_jit_loop_mhemit_words(u32 *count);
int cx_jit_hle_loop_mhemit(CxJit *j, u32 pc, u32 index);
const u32 *cx_jit_loop_ggsbox_words(u32 *count);
int cx_jit_hle_loop_ggsbox(CxJit *j, u32 pc, u32 index);
const u32 *cx_jit_loop_mhskin_words(u32 *count);
int cx_jit_hle_loop_mhskin(CxJit *j, u32 pc, u32 index);
const u32 *cx_jit_loop_ggsquad_words(u32 *count);
void cx_jit_ggsquad_at(u32 pc, const u8 *code);
int cx_jit_hle_loop_ggsquad(CxJit *j, u32 pc, u32 index);
const u32 *cx_jit_loop_g8syuv_words(u32 *count);
int cx_jit_hle_loop_g8syuv(CxJit *j, u32 pc, u32 index);
const u32 *cx_jit_loop_criyuv_words(u32 layout, u32 *count, u32 *head);
int cx_jit_criyuv_match(const u8 *code, u32 layout);
const u32 *cx_jit_loop_criyuv3_words(u32 *count, u32 *head);
int cx_jit_criyuv3_match(const u8 *code);
int cx_jit_hle_loop_criyuv3(CxJit *j, u32 pc, u32 index);
const u32 *cx_jit_criidct_words(u32 *count);
int cx_jit_criidct_match(const u8 *code, u32 step);
int cx_jit_hle_criidct(CxJit *j, u32 pc, u32 index);
const u32 *cx_jit_vp6_words(u32 kind, u32 *count);
int cx_jit_vp6_match(const u8 *code, u32 avail);
int cx_jit_hle_vp6(CxJit *j, u32 pc, u32 index);
typedef int (*CxTazFn)(CxJit *j, u32 pc, u32 index);
int cx_jit_taz_match(CxJit *j, u32 pc, int *whole);
CxTazFn cx_jit_taz_fn(int kind);
const u32 *cx_jit_loop_barnfind_words(int which, u32 *count);
void cx_jit_barnfind_at(u32 pc, const u8 *code);
int cx_jit_hle_loop_barnfind(CxJit *j, u32 pc, u32 index);
int cx_jit_names_match(const u8 *ram, u32 phys);
void cx_jit_names_forget(void);
int cx_jit_hle_names_prefix(CxJit *j, u32 pc, u32 index);
int cx_jit_hle_names_list(CxJit *j, u32 pc, u32 index);
const u32 *cx_jit_loop_wrwater_words(int pass, u32 *count);
int cx_jit_hle_loop_wrwater_v(CxJit *j, u32 pc, u32 index);
int cx_jit_hle_loop_wrwater_h(CxJit *j, u32 pc, u32 index);
int cx_jit_hle_loop_wrwater_d(CxJit *j, u32 pc, u32 index);
int cx_jit_hle_loop_wrwater_i(CxJit *j, u32 pc, u32 index);
int cx_jit_mutex_match(const u8 *code, u32 bytesLeft);
int cx_jit_hle_oslock(CxJit *j, u32 pc, u32 index);
int cx_jit_hle_osunlock(CxJit *j, u32 pc, u32 index);
extern u32 g_cxSkipFn[4], g_cxSkipEvery;
int cx_jit_hle_flushloop(CxJit *j, u32 pc, u32 index);
int cx_jit_hle_mk5b564(CxJit *j, u32 pc, u32 index);
void cx_jit_mtspr_dmal(struct CxGekko *c, u32 v);
int cx_jit_syscall(CxJit *j, u32 pc, u32 index);
int cx_jit_syscall_hle_ok(CxJit *j);
int cx_jit_store_io(CxJit *j, u32 pc, u32 ea, u32 hi, u32 lo, u32 size);

enum { CX_SLOW_INTERP, CX_SLOW_EXIT, CX_SLOW_LOAD, CX_SLOW_STORE };
enum { CX_SLOW_LEAVE = 0x100 };
struct CxJitSlowMap
{
    s8 bGuest[12], rGuest[12];
    s8 bFguest[20], rFguest[20];
    u32 bDirty, bFdirty;
};
typedef char cx_slow_map_words[sizeof(CxJitSlowMap) % 4 == 0 ? 1 : -1];
struct CxJitSlowDesc
{
    u32 pc;
    u32 mapKind;
    u16 io;
    u16 blk;
    u16 index;
    u16 pending;
};
enum { CX_SLOW_DESC_WORDS = sizeof(CxJitSlowDesc) / 4 };
u32 cx_jit_slow_map(CxJit *j, const CxJitSlowMap *m);
enum { CX_JIT_LINK_DATA_WORDS = 6, CX_JIT_LINK_PC_R3 = 1 };
const u32 *cx_jit_link_data(const CxJit *j, const u32 *site);
int cx_jit_slow(CxJit *j);
int cx_jit_fm_learned(const CxJit *j, u32 pc);
int cx_jit_ck_site(const CxJit *j, u32 pc);
int cx_jit_gather_flush(CxJit *j, u32 pc);
void cx_jit_gather_drain(CxJit *j);
int cx_jit_std_map(CxJit *j);
int cx_jit_r1_pinned(const CxJit *j);
u32 cx_jit_prof_total(const CxJit *j, u32 from);
u32 cx_jit_prof_count(const CxJit *j, u32 from, u32 to);
u32 cx_jit_prof_best(const CxJit *j, u32 from, u32 *count);
int cx_jit_load_io(CxJit *j, u32 pc, u32 ea, u32 kind, u32 rd);
int cx_jit_guard_fail(CxJit *j, u32 pc);

#define CX_JIT_IC_UNSET 0x7C031840u
#define CX_JIT_IC_SET 0x7C030040u
#define CX_JIT_IC_XORIS 0x6C600000u
#define CX_JIT_IC_CMPLWI 0x28000000u

u32 cx_jit_ctx(const CxJit *j, const struct CxGekko *c);

enum { JR_CYC = 25, JR_JIT = 26, JR_NEXT = 27, JR_HP = 28, JR_FAST = 29, JR_RAM = 30, JR_CPU = 31 };
enum { JR_R1H = JR_FAST };

#endif
