// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_jit_internal.h"
#include "cx_ppc_emit.h"
#include "../system/cx_profile.h"
#include "../cpu/cx_axfx.h"
#include "../cpu/cx_div64.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "../common/cx_endian.h"
#include "../common/cx_log.h"
#include "../hw/cx_hw.h"
#include "../system/cx_hle_thp.h"
#include "../system/cx_core2.h"
#include "../system/cx_split.h"
#include "cx_recomp.h"

#define OFF_GPR(n) ((s32)(offsetof(CxGekko, gpr) + 4 * (n)))
#define OFF_CR ((s32)offsetof(CxGekko, cr))
#define OFF_XER ((s32)offsetof(CxGekko, xer))
#define OFF_LR ((s32)offsetof(CxGekko, lr))
#define OFF_CTR ((s32)offsetof(CxGekko, ctr))
#define OFF_PC ((s32)offsetof(CxGekko, pc))
#define OFF_CYCLES ((s32)offsetof(CxGekko, cycles))

static_assert(CX_JIT_MAX_MEM <= (1u << 25), "code memory out of a branch's reach");

static_assert(offsetof(CxJit, codeMap) < 32768 && offsetof(CxJit, fastPage) < 32768, "CxJit fields out of reach");

static u32 line_mb(void) { return g_cxWii ? 7u : 11u; }
static_assert(offsetof(CxSystem, cpu) + offsetof(CxGekko, cycles) < 32768, "CxGekko out of reach");
static_assert(offsetof(CxSystem, bus) + offsetof(CxBus, ram) < 32768, "CxBus.ram out of reach");
static_assert(offsetof(CxGekko, batGen) < 32768 && offsetof(CxGekko, sched) < 32768, "CxGekko fields out of reach");
static_assert(offsetof(CxJit, hash) < 32768 && offsetof(CxJit, cur) < 32768, "CxJit.hash out of reach");
static_assert(offsetof(CxJit, callerFpr) + 144 < 32768 && offsetof(CxJit, entrySp) < 32768, "CxJit.callerFpr out of reach");

enum { FRAME = 432 + 256, FRAME_CR = 120, FRAME_GPR = 128, FRAME_LR = 280, FRAME_FPR = 288 };

static u64 helper_addr(void) { return (u64)(uintptr_t)cx_jit_helper; }

enum { MAX_SLOW = CX_JIT_MAX_INSNS * 4, SLOW_PER_INSN = 16, BLOCK_WORDS = 7900, INSN_WORDS = 1800 };
enum { STORE_STUB_WORDS = 48 };

enum { RC_FIRST = 14, RC_COUNT = 11, G_CR = 32, G_XER = 33, G_LR = 34, G_CTR = 35, FC_FIRST = 14, FC_COUNT = 18 };

struct RegState
{
    s8 guest[RC_COUNT];
    u16 dirty;
    s8 fguest[FC_COUNT];
    u32 fdirty;
};

struct Slow
{
    u32 branchAt;
    u32 resumeAt;
    u32 pc;
    u32 pending;
    u32 index;
    RegState atBranch, atResume;
    u32 ioSize, ioHi, ioLo;
    u32 ioLoad, ioDest;
    u32 ioFp, ioF0, ioF1;
    int exitAfter;
    s32 eaReg, eaOff;
    int zeroHp;
    int leaveAfter;
    int fifoFull, fifoFix;
    u32 fifoJoin, fifoKind, fifoF0, fifoF1, fifoSize;
    int fcmpNan;
    u32 fcmpA, fcmpB, fcmpOrdered, fcmpField, fcmpJoin;
    int l1Kind;
    int l1Store;
    u32 l1Join, l1Reg;
    int fm;
    u32 gpc;
    u32 trampAt, coldAt;
    u64 in, out, fin, fout;
};

struct Gen
{
    CxJit *j;
    CxPpcCode c;
    u32 pc;
    int fmBlock;
    u32 pending;
    RegState rs;
    u32 lastUse[RC_COUNT], flastUse[FC_COUNT], tick;
    u32 nSlow;
    u32 exits[MAX_SLOW * 2 + CX_JIT_MAX_INSNS * 4];
    u32 nExits;
    u32 slowWords;
    int fpOk, fpscrOk, lsqeOk;
    u32 gqrOk, fpscrMode;
    u32 blockPc;
    u64 single;
    int recordLive;
    u64 seen;
    s8 liveIn[RC_COUNT];
    u32 icBase;
    int fpAssumed;
    u32 nLiveIn;
    int stopAfter;
    s32 hpGuest;
    u32 kmask, kval[32];
    struct CxJitBlock *blk;
    int hcr;
    struct LinkRec
    {
        u32 at, w[CX_JIT_LINK_DATA_WORDS];
    } linkRec[CX_JIT_MAX_INSNS * 2];
    u32 nLinkRec;
    int hpAdded;
    u32 hpReg;
    int r1hKeep;
    u32 insnSlow;
    u32 insn;
    u32 l1At, l1Join, l1Reg;
    int l1Kind, l1Store;
    int stdMap;
    int fm;
    u32 fdup;
    u32 nSeg, segPc[CX_JIT_MAX_SEG], segPhys[CX_JIT_MAX_SEG], segLen[CX_JIT_MAX_SEG];
    u32 followPc, followPhys;
    int lrKnown;
    u32 lrConst;
    int exactRet;
    int callExit;
    u32 nRet, retPc[16], retAt[16];
    int fifoLive;
    u32 fifoEndPos, fifoEndSlow;
    u32 profFrom;
    u32 nLate, latePc[4];
    u32 words[CX_JIT_MAX_INSNS];
    u32 insnAt[CX_JIT_MAX_INSNS];
    struct TailExit
    {
        u32 at, pending, target;
        int indirect;
        RegState rs;
    } tail[CX_JIT_MAX_INSNS];
    u32 nTail;
    u32 polyBne[8], polyRec[8], nPoly;
    int loopMode;
    RegState loopS;
    int loopFpOk, loopFpscrOk, loopLsqeOk;
    u32 loopGqrOk, loopHead, loopJumps[8], nLoopJumps;
    u32 fusePc, fuseField;
    int joinsOn, segJoinable;
    int followJoin, segLeaf, leafOk;
    int codeVm;
    u32 accRa;
    u32 followJoinT[8], nFollowJoinT;
    u32 joinFwd[CX_JIT_MAX_INSNS], nJoinFwd, joinBack[CX_JIT_MAX_INSNS], nJoinBack;
    u32 nJoin;
    struct Label
    {
        u32 pc, pos, pending, insn;
        RegState rs;
        u64 single;
        int fpOk, fpscrOk, lsqeOk;
        u32 gqrOk;
    } label[CX_JIT_MAX_INSNS];
    u32 nLabel;
    u8 caDead[CX_JIT_MAX_INSNS];
    u32 caNeed;
    const u32 *fw;
    u32 fwLen, insnTick;
    struct Fwd
    {
        s32 disp;
        u32 base, src, size, kind, slowFrom, slowTo;
    } fwd[8], fwdNew[2];
    u32 nFwd;
    u32 fwdHave;
    Slow slow[MAX_SLOW];
    struct Join
    {
        u32 target, at, pending, lpending, labelPos, labelInsn;
        int backward, resolved;
        RegState rs, l;
        u64 single;
        u32 kmask, kval[32];
        s32 hpGuest;
        int fpOk, fpscrOk, lsqeOk;
        u32 gqrOk;
        int lrKnown;
        u32 lrConst;
    } join[CX_JIT_MAX_INSNS];
};

static void fwd_drop(Gen *g, u32 r, int fpr);

static void load_ptr(CxPpcCode *c, u32 rt, s32 off, u32 ra)
{
#if defined(CX_JIT_ABI_XBOX)
    ppc_lwz(c, rt, off, ra);
#else
    ppc_ld(c, rt, off, ra);
#endif
}

static void store_ptr(CxPpcCode *c, u32 rs, s32 off, u32 ra)
{
#if defined(CX_JIT_ABI_XBOX)
    ppc_stw(c, rs, off, ra);
#else
    ppc_std(c, rs, off, ra);
#endif
}

static void test_mask(CxPpcCode *c, u32 rd, u32 rs, u32 mask)
{
    u32 mb = 0, me = 31;
    while (!(mask & (0x80000000u >> mb))) mb++;
    while (!(mask & (0x80000000u >> me))) me--;
    ppc_rlwinm(c, rd, rs, 0, mb, me);
    ppc_cmplwi(c, 0, rd, 0);
}

static s32 rc_off(s32 guest)
{
    return guest == G_CR ? OFF_CR : guest == G_XER ? OFF_XER : guest == G_LR ? OFF_LR : guest == G_CTR ? OFF_CTR
                                                                                       : OFF_GPR(guest);
}

enum { FC_BOTH = 64 };

static u64 fc_bits(s32 gid) { return gid >= FC_BOTH ? 3ull << (2 * (gid - FC_BOTH)) : 1ull << gid; }

static s32 fc_off(s32 id)
{
    if (id >= FC_BOTH) id = 2 * (id - FC_BOTH);
    return (s32)((id & 1 ? offsetof(CxGekko, ps1) : offsetof(CxGekko, ps0)) + 8 * (u32)(id >> 1));
}

static void fc_store(CxPpcCode *c, u32 reg, s32 gid, u64 skip)
{
    u64 m = fc_bits(gid) & ~skip;
    u32 h;
    for (h = 0; h < 64; h++)
        if ((m >> h) & 1) ppc_stfd(c, reg, fc_off((s32)h), JR_CPU);
}

static void rc_reset(RegState *rs)
{
    u32 k;
    for (k = 0; k < RC_COUNT; k++) rs->guest[k] = -1;
    for (k = 0; k < FC_COUNT; k++) rs->fguest[k] = -1;
    rs->dirty = 0;
    rs->fdirty = 0;
}

static void rc_reset_pins(Gen *g)
{
    u32 k;
    rc_reset(&g->rs);
    for (k = 0; k < RC_COUNT; k++)
        if ((g->j->pinMask >> k) & 1) g->rs.guest[k] = g->j->pin[k];
    for (k = 0; k < FC_COUNT; k++)
        if ((g->j->fpinMask >> k) & 1) g->rs.fguest[k] = g->j->fpin[k];
}

static int pinned(const Gen *g, u32 k) { return (int)((g->j->pinMask >> k) & 1); }

static u32 r1_pin(const CxJit *j)
{
    u32 k;
    for (k = 0; k < RC_COUNT; k++)
        if (((j->pinMask >> k) & 1) && j->pin[k] == 1) return RC_FIRST + k;
    return 0;
}

static void fm_off(CxPpcCode *c, u32 rd, u32 rs)
{
    ppc_rlwinm(c, rd, rs, 0, g_cxFmMb, 31);
    if (g_cxFmFold) ppc_rlwimi(c, rd, rs, 29, 5, 5);
}

static void r1h_set(CxPpcCode *c, const CxJit *j)
{
    fm_off(c, JR_R1H, r1_pin(j));
    ppc_add(c, JR_R1H, JR_R1H, JR_RAM);
}
static int fpinned(const Gen *g, u32 k) { return (int)((g->j->fpinMask >> k) & 1); }

static void rc_store_dirty(Gen *g, const RegState *rs)
{
    u32 k;
    for (k = 0; k < RC_COUNT; k++)
        if ((rs->dirty & (1u << k)) && !pinned(g, k)) ppc_stw(&g->c, RC_FIRST + k, rc_off(rs->guest[k]), JR_CPU);
    for (k = 0; k < FC_COUNT; k++)
        if ((rs->fdirty & (1u << k)) && !fpinned(g, k)) fc_store(&g->c, FC_FIRST + k, rs->fguest[k], 0);
}

static void rc_store_masked(Gen *g, const RegState *rs, u64 mask, u64 fmask)
{
    u32 k;
    for (k = 0; k < RC_COUNT; k++)
        if ((rs->dirty & (1u << k)) && ((mask >> rs->guest[k]) & 1))
            ppc_stw(&g->c, RC_FIRST + k, rc_off(rs->guest[k]), JR_CPU);
    for (k = 0; k < FC_COUNT; k++)
        if ((rs->fdirty & (1u << k)) && (fmask & fc_bits(rs->fguest[k])))
            fc_store(&g->c, FC_FIRST + k, rs->fguest[k], 0);
}

static void rc_transition(Gen *g, const RegState *from, const RegState *to, u64 stored, u64 changed, u64 fstored,
                          u64 fchanged)
{
    CxPpcCode *c = &g->c;
    u32 k;
    for (k = 0; k < RC_COUNT; k++)
    {
        s32 gb = from->guest[k], gr = to->guest[k];
        if (gb == gr && gr >= 0 && !((changed >> gr) & 1)) continue;
        if (gb >= 0 && (from->dirty & (1u << k)) && !(((stored | changed) >> gb) & 1))
            ppc_stw(c, RC_FIRST + k, rc_off(gb), JR_CPU);
    }
    for (k = 0; k < FC_COUNT; k++)
    {
        s32 gb = from->fguest[k], gr = to->fguest[k];
        if (gb == gr && gr >= 0 && !(fchanged & fc_bits(gr))) continue;
        if (gb >= 0 && (from->fdirty & (1u << k))) fc_store(c, FC_FIRST + k, gb, fstored | fchanged);
    }
    for (k = 0; k < RC_COUNT; k++)
    {
        s32 gb = from->guest[k], gr = to->guest[k];
        if (gb == gr && gr >= 0 && !((changed >> gr) & 1)) continue;
        if (gr >= 0) ppc_lwz(c, RC_FIRST + k, rc_off(gr), JR_CPU);
    }
    for (k = 0; k < FC_COUNT; k++)
    {
        s32 gb = from->fguest[k], gr = to->fguest[k];
        if (gb == gr && gr >= 0 && !(fchanged & fc_bits(gr))) continue;
        if (gr >= 0) ppc_lfd(c, FC_FIRST + k, fc_off(gr), JR_CPU);
    }
}

static void slow_regs(Gen *g, u32 first, u64 in, u64 out, u64 fin, u64 fout)
{
    u32 k;
    for (k = first; k < g->nSlow; k++)
    {
        g->slow[k].in = in;
        g->slow[k].out = out;
        g->slow[k].fin = fin;
        g->slow[k].fout = fout;
    }
}

static u64 gbit(u32 r) { return 1ull << r; }

static void rc_flush(Gen *g)
{
    u32 k;
    rc_store_dirty(g, &g->rs);
    for (k = 0; k < RC_COUNT; k++)
        if (pinned(g, k)) ppc_stw(&g->c, RC_FIRST + k, rc_off(g->rs.guest[k]), JR_CPU);
    for (k = 0; k < FC_COUNT; k++)
        if (fpinned(g, k)) fc_store(&g->c, FC_FIRST + k, g->rs.fguest[k], 0);
    g->rs.dirty = 0;
    g->rs.fdirty = 0;
}

static void rc_spill(Gen *g, int fpr)
{
    u32 k;
    for (k = 0; k < RC_COUNT; k++)
        if (!pinned(g, k) && g->rs.guest[k] >= 0)
        {
            if (g->rs.dirty & (1u << k)) ppc_stw(&g->c, RC_FIRST + k, rc_off(g->rs.guest[k]), JR_CPU);
            g->rs.guest[k] = -1;
            g->rs.dirty &= (u16)~(1u << k);
        }
    if (fpr)
        for (k = 0; k < FC_COUNT; k++)
            if (!fpinned(g, k) && g->rs.fguest[k] >= 0)
            {
                if (g->rs.fdirty & (1u << k)) fc_store(&g->c, FC_FIRST + k, g->rs.fguest[k], 0);
                g->rs.fguest[k] = -1;
                g->rs.fdirty &= ~(1u << k);
            }
}

static void rc_reload_pins(Gen *g)
{
    u32 k;
    for (k = 0; k < RC_COUNT; k++)
        if (pinned(g, k)) ppc_lwz(&g->c, RC_FIRST + k, rc_off(g->j->pin[k]), JR_CPU);
    if (g->r1hKeep) r1h_set(&g->c, g->j);
    for (k = 0; k < FC_COUNT; k++)
        if (fpinned(g, k)) ppc_lfd(&g->c, FC_FIRST + k, fc_off(g->j->fpin[k]), JR_CPU);
}

static void fp_halves(u32 op, u64 *rd, u64 *wr)
{
    u32 pri = op >> 26, d = (op >> 21) & 31, a = (op >> 16) & 31, b = (op >> 11) & 31, cc = (op >> 6) & 31;
    u32 xo = (op >> 1) & 0x3FF;
    u64 both = 3, ps0 = 1;
    *rd = *wr = 0;
    switch (pri)
    {
    case 4:
        if ((xo & 0x3F) == 6 || (xo & 0x3F) == 38) *wr = both << (2 * d);
        else if ((xo & 0x3F) == 7 || (xo & 0x3F) == 39) *rd = both << (2 * d);
        else if (xo == 1014) {}
        else
        {
            *rd = (both << (2 * a)) | (both << (2 * b)) | (both << (2 * cc));
            if (xo != 0 && xo != 32 && xo != 64 && xo != 96) *wr = both << (2 * d);
        }
        break;
    case 59:
        *rd = (ps0 << (2 * a)) | (ps0 << (2 * b)) | (ps0 << (2 * cc));
        *wr = both << (2 * d);
        break;
    case 63:
        *rd = (ps0 << (2 * a)) | (ps0 << (2 * b)) | (ps0 << (2 * cc));
        if (xo != 0 && xo != 32 && xo != 64 && xo != 38 && xo != 70 && xo != 134 && xo != 711) *wr = ps0 << (2 * d);
        break;
    case 48: case 49: case 56: case 57: *wr = both << (2 * d); break;
    case 50: case 51: *wr = ps0 << (2 * d); break;
    case 52: case 53: case 54: case 55: *rd = ps0 << (2 * d); break;
    case 60: case 61: *rd = both << (2 * d); break;
    case 31:
        if (xo == 535 || xo == 567) *wr = both << (2 * d);
        else if (xo == 599 || xo == 631) *wr = ps0 << (2 * d);
        else if (xo == 663 || xo == 695 || xo == 727 || xo == 759 || xo == 983) *rd = ps0 << (2 * d);
        break;
    }
}

static u32 fc_victim(Gen *g)
{
    u32 k, best = 0xFFFFFFFFu, bestDist = 0, bestDirty = 1;
    if (!g->fw)
    {
        best = 0xFFFFFFFFu;
        for (k = 0; k < FC_COUNT; k++)
            if (!fpinned(g, k) && (best == 0xFFFFFFFFu || g->flastUse[k] < g->flastUse[best])) best = k;
        return best;
    }
    for (k = 0; k < FC_COUNT; k++)
    {
        u64 bit = fc_bits(g->rs.fguest[k]);
        if (fpinned(g, k)) continue;
        u32 i, dist = 0xFFFFFFFFu, dirty = (g->rs.fdirty >> k) & 1;
        if (g->flastUse[k] > g->insnTick) continue;
        for (i = g->insn + 1; i < g->fwLen; i++)
        {
            u64 rd, wr;
            fp_halves(g->fw[i], &rd, &wr);
            if (rd & bit)
            {
                dist = i;
                break;
            }
            if (wr & bit) break;
        }
        if (best == 0xFFFFFFFFu || dist > bestDist || (dist == bestDist && dirty < bestDirty) ||
            (dist == bestDist && dirty == bestDirty && g->flastUse[k] < g->flastUse[best]))
        {
            best = k;
            bestDist = dist;
            bestDirty = dirty;
        }
    }
    if (best == 0xFFFFFFFFu)
    {
        for (k = 0; k < FC_COUNT; k++)
            if (!fpinned(g, k) && (best == 0xFFFFFFFFu || g->flastUse[k] < g->flastUse[best])) best = k;
    }
    return best;
}

static s32 fc_find(Gen *g, u32 id)
{
    u32 k;
    for (k = 0; k < FC_COUNT; k++)
        if (g->rs.fguest[k] == (s8)id) return (s32)k;
    return -1;
}

static u32 fc_alloc(Gen *g)
{
    u32 k;
    for (k = 0; k < FC_COUNT; k++)
        if (g->rs.fguest[k] < 0) return k;
    k = fc_victim(g);
    if (g->rs.fdirty & (1u << k)) fc_store(&g->c, FC_FIRST + k, g->rs.fguest[k], 0);
    g->rs.fguest[k] = -1;
    g->rs.fdirty &= ~(1u << k);
    return k;
}

static u32 fc_slot(Gen *g, u32 id, int load)
{
    s32 kb;
    u32 k;
    kb = fc_find(g, id);
    if (kb >= 0)
    {
        k = (u32)kb;
        goto found;
    }
    kb = fc_find(g, FC_BOTH + (id >> 1));
    if (kb >= 0)
    {
        if (load)
        {
            k = (u32)kb;
            goto found;
        }
        g->rs.fguest[kb] = (s8)(id ^ 1);
        g->flastUse[kb] = ++g->tick;
    }
    k = fc_alloc(g);
    g->rs.fguest[k] = (s8)id;
    g->rs.fdirty &= ~(1u << k);
    if (load) ppc_lfd(&g->c, FC_FIRST + k, fc_off((s32)id), JR_CPU);
found:
    if (!load && g->nFwd) fwd_drop(g, id >> 1, 1);
    g->flastUse[k] = ++g->tick;
    return k;
}

static u32 fc_slot_both(Gen *g, u32 r)
{
    s32 kb, k0, k1;
    u32 k;
    if (g->nFwd) fwd_drop(g, r, 1);
    for (k = 0; k < FC_COUNT; k++)
        if (fpinned(g, k) && g->rs.fguest[k] == (s8)(2 * r))
        {
            g->fdup |= 1u << k;
            g->rs.fdirty &= ~(1u << k);
            g->flastUse[k] = ++g->tick;
            return k;
        }
    kb = fc_find(g, FC_BOTH + r);
    k0 = fc_find(g, 2 * r);
    k1 = fc_find(g, 2 * r + 1);
    if (kb >= 0) k = (u32)kb;
    else if (k0 >= 0)
    {
        k = (u32)k0;
        if (k1 >= 0)
        {
            g->rs.fguest[k1] = -1;
            g->rs.fdirty &= ~(1u << k1);
        }
    }
    else if (k1 >= 0) k = (u32)k1;
    else k = fc_alloc(g);
    g->rs.fguest[k] = (s8)(FC_BOTH + r);
    g->rs.fdirty &= ~(1u << k);
    g->flastUse[k] = ++g->tick;
    return k;
}

static u32 fc_reg(Gen *g, u32 id) { return FC_FIRST + fc_slot(g, id, 1); }

static int is_single(const Gen *g, u32 id) { return (int)((g->single >> id) & 1); }
static void set_single(Gen *g, u32 id, int on)
{
    if (on) g->single |= 1ull << id;
    else g->single &= ~(1ull << id);
}

static void fc_dup(Gen *g)
{
    u32 k;
    if (!g->fdup) return;
    for (k = 0; k + 1 < FC_COUNT; k++)
        if ((g->fdup >> k) & 1)
        {
            ppc_fmr(&g->c, FC_FIRST + k + 1, FC_FIRST + k);
            g->rs.fdirty |= 1u << (k + 1);
            set_single(g, (u32)g->rs.fguest[k + 1], is_single(g, (u32)g->rs.fguest[k]));
        }
    g->fdup = 0;
}

static void fc_set(Gen *g, u32 id, u32 src)
{
    u32 k = fc_slot(g, id, 0);
    ppc_fmr(&g->c, FC_FIRST + k, src);
    g->rs.fdirty |= 1u << k;
    set_single(g, id, 0);
}

static void fc_flush(Gen *g, u32 id)
{
    s32 k = fc_find(g, id);
    if (k < 0) k = fc_find(g, FC_BOTH + (id >> 1));
    if (k >= 0 && (g->rs.fdirty & (1u << k)))
    {
        fc_store(&g->c, FC_FIRST + (u32)k, g->rs.fguest[k], 0);
        g->rs.fdirty &= ~(1u << k);
    }
}

static void fc_drop(Gen *g, u32 id)
{
    s32 k = fc_find(g, id);
    if (k >= 0 && fpinned(g, (u32)k))
    {
        ppc_lfd(&g->c, FC_FIRST + (u32)k, fc_off((s32)id), JR_CPU);
        g->rs.fdirty &= ~(1u << k);
        return;
    }
    if (k >= 0)
    {
        g->rs.fguest[k] = -1;
        g->rs.fdirty &= ~(1u << k);
        return;
    }
    k = fc_find(g, FC_BOTH + (id >> 1));
    if (k >= 0) g->rs.fguest[k] = (s8)(id ^ 1);
}

static void gp_regs(u32 op, u32 *rd, u32 *wr)
{
    u32 pri = op >> 26, d = (op >> 21) & 31, a = (op >> 16) & 31, b = (op >> 11) & 31, xo = (op >> 1) & 0x3FF;
    u32 A = a ? 1u << a : 0, D = 1u << d, B = 1u << b, Aw = 1u << a;
    *rd = *wr = 0;
    switch (pri)
    {
    case 14: case 15: *rd = A; *wr = D; break;
    case 7: case 8: case 12: case 13: *rd = Aw; *wr = D; break;
    case 10: case 11: *rd = Aw; break;
    case 24: case 25: case 26: case 27: case 28: case 29: case 21: *rd = D; *wr = Aw; break;
    case 20: *rd = D | Aw; *wr = Aw; break;
    case 23: *rd = D | B; *wr = Aw; break;
    case 32: case 34: case 40: case 42: *rd = A; *wr = D; break;
    case 33: case 35: case 41: case 43: *rd = A; *wr = D | Aw; break;
    case 46: *rd = A; *wr = ~0u << d; break;
    case 36: case 38: case 44: *rd = D | A; break;
    case 37: case 39: case 45: *rd = D | A; *wr = Aw; break;
    case 47: *rd = (~0u << d) | A; break;
    case 48: case 50: case 52: case 54: case 56: case 60: *rd = A; break;
    case 49: case 51: case 53: case 55: case 57: case 61: *rd = A; *wr = Aw; break;
    case 4:
        if ((xo & 0x3F) == 6 || (xo & 0x3F) == 7 || xo == 1014) *rd = A | B;
        else if ((xo & 0x3F) == 38 || (xo & 0x3F) == 39) { *rd = A | B; *wr = Aw; }
        break;
    case 31:
        switch (xo)
        {
        case 597: case 725:
        {
            u32 n = ((b ? b : 32) + 3) / 4, m = 0, k;
            for (k = 0; k < n; k++) m |= 1u << ((d + k) & 31);
            if (xo == 597) { *rd = A; *wr = m; }
            else *rd = A | m;
            break;
        }
        case 23: case 87: case 279: case 343: case 534: case 790: *rd = A | B; *wr = D; break;
        case 55: case 119: case 311: case 375: *rd = A | B; *wr = D | Aw; break;
        case 151: case 215: case 407: case 662: case 918: *rd = D | A | B; break;
        case 183: case 247: case 439: *rd = D | A | B; *wr = Aw; break;
        case 535: case 599: case 663: case 727: case 983: case 86: case 54: case 470: case 1014: case 246: case 278:
            *rd = A | B; break;
        case 567: case 631: case 695: case 759: *rd = A | B; *wr = Aw; break;
        case 28: case 60: case 124: case 284: case 316: case 412: case 444: case 476: case 24: case 536: case 792:
            *rd = D | B; *wr = Aw; break;
        case 824: case 954: case 922: case 26: *rd = D; *wr = Aw; break;
        case 339: case 19: case 83: case 371: case 595: case 659: *wr = D; break;
        case 467: case 144: case 146: case 210: case 242: *rd = D; break;
        case 0: case 32: case 4: *rd = Aw | B; break;
        default: *rd = Aw | B; *wr = D; break;
        }
        break;
    }
}

static s32 fp_written(u32 op)
{
    u32 pri = op >> 26, xo = (op >> 1) & 0x3FF;
    if ((pri >= 48 && pri <= 51) || pri == 56 || pri == 57 || pri == 4 || pri == 59 || pri == 63) return (s32)((op >> 21) & 31);
    if (pri == 31 && (xo == 535 || xo == 567 || xo == 599 || xo == 631)) return (s32)((op >> 21) & 31);
    return -1;
}

static int may_store(u32 op)
{
    u32 pri = op >> 26, xo = (op >> 1) & 0x3FF;
    switch (pri)
    {
    case 36: case 37: case 38: case 39: case 44: case 45: case 47:
    case 52: case 53: case 54: case 55: case 60: case 61:
        return 1;
    case 4:
        return (xo & 0x3F) == 7 || (xo & 0x3F) == 39 || xo == 1014;
    case 31:
        switch (xo)
        {
        case 150: case 151: case 183: case 215: case 247: case 407: case 439: case 662: case 918:
        case 663: case 695: case 727: case 759: case 983: case 1014: case 661: case 725: case 438: case 470:
            return 1;
        }
        return 0;
    }
    return 0;
}

static void fwd_drop(Gen *g, u32 r, int fpr)
{
    u32 k, n = 0;
    for (k = 0; k < g->nFwd; k++)
    {
        const Gen::Fwd *f = &g->fwd[k];
        int gone = fpr ? (f->kind != 0 && (f->src >> 1) == r) : (f->base == r || (f->kind == 0 && f->src == r));
        if (!gone) g->fwd[n++] = *f;
    }
    g->nFwd = n;
}

static void fwd_pre(Gen *g, u32 op)
{
    u32 pri = op >> 26, ra = (op >> 16) & 31, k, n = 0, size;
    s32 d = (s32)(s16)(op & 0xFFFF);
    g->fwdHave = 0;
    if (!g->nFwd || !may_store(op)) return;
    size = pri == 36 || pri == 37 || pri == 52 || pri == 53 ? 4 : pri == 44 || pri == 45 ? 2 : pri == 38 || pri == 39 ? 1
         : pri == 54 || pri == 55 ? 8 : pri == 47 ? 4 * (32 - ((op >> 21) & 31)) : 0;
    if (pri == 60 || pri == 61)
    {
        d = (s32)((op & 0xFFF) ^ 0x800) - 0x800;
        size = 8;
    }
    if (!size || ra == 0)
    {
        g->nFwd = 0;
        return;
    }
    for (k = 0; k < g->nFwd; k++)
    {
        const Gen::Fwd *f = &g->fwd[k];
        if (f->base == ra && (f->disp >= d + (s32)size || d >= f->disp + (s32)f->size)) g->fwd[n++] = *f;
    }
    g->nFwd = n;
}

static void fwd_post(Gen *g, u32 op)
{
    u32 rd, wr, k, xo = (op >> 1) & 0x3FF;
    s32 fw = fp_written(op);
    gp_regs(op, &rd, &wr);
    if ((op >> 26) == 31 && (xo == 533 || xo == 597)) g->nFwd = 0;
    for (k = 0; k < 32; k++)
        if ((wr >> k) & 1) fwd_drop(g, k, 0);
    if (fw >= 0) fwd_drop(g, (u32)fw, 1);
    for (k = 0; k < g->fwdHave; k++)
    {
        if (g->nFwd == 8)
        {
            memmove(&g->fwd[0], &g->fwd[1], 7 * sizeof(g->fwd[0]));
            g->nFwd = 7;
        }
        g->fwdNew[k].slowTo = g->nSlow;
        g->fwd[g->nFwd++] = g->fwdNew[k];
    }
    g->fwdHave = 0;
}

static void fwd_note(Gen *g, u32 ra, s32 disp, u32 size, u32 kind, u32 src)
{
    Gen::Fwd *f;
    if (!g->j->storeFwd || g->fwdHave >= 2) return;
    f = &g->fwdNew[g->fwdHave++];
    f->base = ra;
    f->disp = disp;
    f->size = size;
    f->kind = kind;
    f->src = src;
    f->slowFrom = g->insnSlow;
}

static Gen::Fwd *fwd_find(Gen *g, u32 ra, s32 disp, u32 size, u32 kind)
{
    u32 k;
    if (!g->j->storeFwd) return 0;
    for (k = g->nFwd; k-- > 0;)
    {
        Gen::Fwd *f = &g->fwd[k];
        if (f->base != ra || f->disp >= disp + (s32)size || disp >= f->disp + (s32)f->size) continue;
        if (f->disp != disp || f->size != size || f->kind != kind) return 0;
        return f;
    }
    return 0;
}

static void fwd_take(Gen *g, const Gen::Fwd *f)
{
    u32 s;
    for (s = f->slowFrom; s < f->slowTo; s++) g->slow[s].leaveAfter = 1;
    g->j->stats.storeFwd++;
}

static u32 rc_victim(Gen *g)
{
    u32 k, best = 0xFFFFFFFFu, bestDist = 0, bestDirty = 1;
    if (g->fw && g->j->rcBelady)
    {
        for (k = 0; k < RC_COUNT; k++)
        {
            s32 r = g->rs.guest[k];
            u32 i, dist = 0xFFFFFFFFu, dirty = (g->rs.dirty >> k) & 1;
            if (pinned(g, k) || g->lastUse[k] > g->insnTick) continue;
            if (r >= 32) dist = g->insn + 1;
            else
                for (i = g->insn; i < g->fwLen; i++)
                {
                    u32 rd, wr;
                    gp_regs(g->fw[i], &rd, &wr);
                    if ((rd >> r) & 1)
                    {
                        dist = i;
                        break;
                    }
                    if ((wr >> r) & 1) break;
                }
            if (best == 0xFFFFFFFFu || dist > bestDist || (dist == bestDist && dirty < bestDirty) ||
                (dist == bestDist && dirty == bestDirty && g->lastUse[k] < g->lastUse[best]))
            {
                best = k;
                bestDist = dist;
                bestDirty = dirty;
            }
        }
        if (best != 0xFFFFFFFFu) return best;
    }
    best = 0;
    while (pinned(g, best)) best++;
    for (k = best + 1; k < RC_COUNT; k++)
        if (!pinned(g, k) && g->lastUse[k] < g->lastUse[best]) best = k;
    return best;
}

static u32 rc_slot(Gen *g, u32 r, int load)
{
    u32 k;
    for (k = 0; k < RC_COUNT; k++)
        if (g->rs.guest[k] == (s8)r) goto found;
    for (k = 0; k < RC_COUNT; k++)
        if (g->rs.guest[k] < 0) goto take;
    k = rc_victim(g);
    if (g->rs.dirty & (1u << k)) ppc_stw(&g->c, RC_FIRST + k, rc_off(g->rs.guest[k]), JR_CPU);
take:
    g->rs.guest[k] = (s8)r;
    g->rs.dirty &= (u16)~(1u << k);
    if (load) ppc_lwz(&g->c, RC_FIRST + k, rc_off((s32)r), JR_CPU);
    if (g->recordLive && !(g->seen & (1ull << r)))
    {
        if (load && g->nLiveIn < RC_COUNT) g->liveIn[g->nLiveIn++] = (s8)r;
        g->seen |= 1ull << r;
    }
found:
    if (!load && (s32)r == g->hpGuest) g->hpGuest = -1;
    if (!load && r < 32 && g->nFwd) fwd_drop(g, r, 0);
    if (!load && r < 32) g->kmask &= ~(1u << r);
    g->lastUse[k] = ++g->tick;
    return k;
}

static void ld_gpr(Gen *g, u32 host, u32 guest) { ppc_mr(&g->c, host, RC_FIRST + rc_slot(g, guest, 1)); }

static u32 rc_reg(Gen *g, u32 r) { return RC_FIRST + rc_slot(g, r, 1); }
static void rc_dirty(Gen *g, u32 hostReg) { g->rs.dirty |= (u16)(1u << (hostReg - RC_FIRST)); }

static u32 src_reg(Gen *g, u32 guest) { return rc_reg(g, guest); }
static u32 dst_reg(Gen *g, u32 guest) { return RC_FIRST + rc_slot(g, guest, 0); }

static void st_gpr(Gen *g, u32 host, u32 guest)
{
    u32 k = rc_slot(g, guest, 0);
    ppc_mr(&g->c, RC_FIRST + k, host);
    g->rs.dirty |= (u16)(1u << k);
}

static void li32_guest(Gen *g, u32 rt, u32 v)
{
    CxPpcCode *c = &g->c;
    if (!(g->j->dense & CX_JIT_DENSE_LISCLR))
    {
        ppc_li32u(c, rt, v);
        return;
    }
    if ((s32)v >= -32768 && (s32)v <= 32767)
    {
        ppc_li(c, rt, (s32)v);
        return;
    }
    ppc_lis(c, rt, (s32)(s16)(v >> 16));
    if (v & 0xFFFF) ppc_ori(c, rt, rt, v & 0xFFFF);
}

static int s_down;

static void add_cycles(Gen *g, s32 n)
{
    if (!n) return;
    ppc_addi(&g->c, JR_CYC, JR_CYC, s_down ? -n : n);
}

static u32 event_within(CxPpcCode *c, s32 n, u32 bo)
{
    if (s_down)
    {
        ppc_cmpdi(c, 0, JR_CYC, n);
        return ppc_bc_fwd(c, bo, 0, PPC_LT);
    }
    ppc_addi(c, 6, JR_CYC, n);
    ppc_cmpld(c, 0, 6, JR_NEXT);
    return ppc_bc_fwd(c, bo, 0, PPC_GT);
}

#define OFF_NEXT ((s32)(offsetof(CxGekko, sched) + offsetof(CxScheduler, next)))

static void before_c(CxPpcCode *c)
{
    if (s_down)
    {
        ppc_ld(c, 0, OFF_NEXT, JR_CPU);
        ppc_subf(c, 0, JR_CYC, 0);
        ppc_std(c, 0, OFF_CYCLES, JR_CPU);
        return;
    }
    ppc_std(c, JR_CYC, OFF_CYCLES, JR_CPU);
}
static void after_c(CxPpcCode *c)
{
    if (s_down)
    {
        ppc_ld(c, 0, OFF_CYCLES, JR_CPU);
        ppc_ld(c, JR_CYC, OFF_NEXT, JR_CPU);
        ppc_subf(c, JR_CYC, 0, JR_CYC);
        return;
    }
    ppc_ld(c, JR_CYC, OFF_CYCLES, JR_CPU);
    ppc_ld(c, JR_NEXT, OFF_NEXT, JR_CPU);
}

enum { EXIT_R3 = 0x80000000u };
static void exit_branch(Gen *g, u32 at)
{
    if (g->nExits < sizeof(g->exits) / sizeof(g->exits[0])) g->exits[g->nExits++] = at;
    else g->c.overflow = 1;
}

static void store_cur(Gen *g, u32 tmp);

static void hcr_to_mem(CxPpcCode *c, u32 t1, u32 t2);
static void hcr_from_mem(CxPpcCode *c, u32 t);

static void restore_lr(CxPpcCode *c)
{
    ppc_ld(c, 0, FRAME_LR, 1);
    ppc_mtlr(c, 0);
}

static void call_helper_fn(Gen *g, u32 pc, u64 fn)
{
    CxPpcCode *c = &g->c;
    store_cur(g, 12);
    if (g->hcr) hcr_to_mem(c, 0, 12);
    before_c(c);
    ppc_mr(c, 3, JR_JIT);
    ppc_li32u(c, 4, pc);
    ppc_li(c, 5, (s32)g->insn);
#if defined(CX_JIT_ABI_ELFV1)
    ppc_li64(c, 11, fn);
    ppc_ld(c, 0, 0, 11);
    ppc_ld(c, 2, 8, 11);
    ppc_mtctr(c, 0);
#else
    ppc_li32u(c, 12, (u32)fn);
    ppc_mtctr(c, 12);
#endif
    ppc_bctrl(c);
    restore_lr(c);
    after_c(c);
    if (g->hcr) hcr_from_mem(c, 0);
    ppc_cmpwi(c, 0, 3, 0);
}

static void call_c_kind(Gen *g, const void *fn, int pure)
{
    CxPpcCode *c = &g->c;
    pure = pure && g->j->pureC;
    if (g->hcr && pure) ppc_put(c, 0x4C000000u | (2u << 23) | (1u << 18));
    else if (g->hcr)
    {
        ppc_put(c, 0x7C000026u | (0u << 21) | (1u << 20) | (0x40u << 12));
        ppc_stw(c, 0, (s32)offsetof(CxJit, slowCr), JR_JIT);
    }
    if (!pure) before_c(c);
#if defined(CX_JIT_ABI_ELFV1)
    ppc_li64(c, 11, (u64)(uintptr_t)fn);
    ppc_ld(c, 0, 0, 11);
    ppc_ld(c, 2, 8, 11);
    ppc_mtctr(c, 0);
#else
    ppc_li32u(c, 12, (u32)(uintptr_t)fn);
    ppc_mtctr(c, 12);
#endif
    ppc_bctrl(c);
    restore_lr(c);
    if (!pure) after_c(c);
    if (g->hcr && pure) ppc_put(c, 0x4C000000u | (1u << 23) | (2u << 18));
    else if (g->hcr)
    {
        ppc_lwz(c, 0, (s32)offsetof(CxJit, slowCr), JR_JIT);
        ppc_put(c, 0x7C100120u | (0u << 21) | (0x40u << 12));
    }
}

static void call_c(Gen *g, const void *fn) { call_c_kind(g, fn, 0); }

static void guards_reset(Gen *g);

static void emit_interp_fn(Gen *g, u64 fn);
static void emit_interp(Gen *g) { emit_interp_fn(g, helper_addr()); }

static void fprf_host_to_shadow(CxPpcCode *c)
{
    ppc_put(c, (63u << 26) | (0u << 21) | (583u << 1));
    ppc_stfd(c, 0, (s32)offsetof(CxJit, fpScratch), JR_JIT);
    ppc_lwz(c, 5, (s32)offsetof(CxJit, fpScratch) + 4, JR_JIT);
    ppc_rlwinm(c, 5, 5, 0, 15, 19);
    ppc_stw(c, 5, (s32)(offsetof(CxGekko, spr) + 4 * CX_SPR_FPRF_SHADOW), JR_CPU);
}

static void fprf_shadow_to_host(CxPpcCode *c)
{
    ppc_lwz(c, 5, (s32)(offsetof(CxGekko, spr) + 4 * CX_SPR_FPRF_SHADOW), JR_CPU);
    ppc_stw(c, 5, (s32)offsetof(CxJit, fpScratch) + 4, JR_JIT);
    ppc_lfd(c, 0, (s32)offsetof(CxJit, fpScratch), JR_JIT);
    ppc_put(c, (63u << 26) | (0x18u << 17) | (0u << 11) | (711u << 1));
}

static void emit_interp_fn(Gen *g, u64 fn)
{
    u32 iop = g->words[g->insn], fpOp = g_cxFprf && g->j->sys->cpu.fastFpu && ((iop >> 26) == 4 || (iop >> 26) == 59 || (iop >> 26) == 63);
    rc_flush(g);
    rc_reset_pins(g);
    g->fdup = 0;
    g->kmask = 0;
    guards_reset(g);
    g->single = 0;
    g->nFwd = 0;
    g->fwdHave = 0;
    g->lrKnown = 0;
    add_cycles(g, (s32)g->pending);
    g->pending = 0;
    if (fpOp) fprf_host_to_shadow(&g->c);
    call_helper_fn(g, g->pc, fn);
    if (fpOp) fprf_shadow_to_host(&g->c);
    rc_reload_pins(g);
    exit_branch(g, ppc_bc_fwd(&g->c, 4, 0, PPC_EQ));
}

static void link_data(Gen *g, u32 pc);

static void emit_ret_lookup(Gen *g)
{
    CxPpcCode *c = &g->c;
    u32 miss[2], k;
    static_assert(CX_JIT_RET_SIZE == 16384, "emit_ret_lookup masks 14 bits");
    ppc_rlwinm(c, 8, 3, 2, 14, 27);
    load_ptr(c, 9, (s32)offsetof(CxJit, retTab), JR_JIT);
    ppc_add(c, 9, 9, 8);
    ppc_lwz(c, 10, 0, 9);
    ppc_lwz(c, 11, 4, 9);
#if defined(CX_JIT_ABI_XBOX)
    ppc_lwz(c, 12, 12, 9);
#else
    ppc_ld(c, 12, 8, 9);
#endif
    ppc_lwz(c, 0, (s32)offsetof(CxJit, fullGen), JR_JIT);
    ppc_cmplw(c, 0, 10, 3);
    miss[0] = ppc_bc_fwd(c, 4, 0, PPC_EQ);
    ppc_cmplw(c, 0, 11, 0);
    miss[1] = ppc_bc_fwd(c, 4, 0, PPC_EQ);
    if (g->j->linkProf)
    {
        ppc_ld(c, 11, (s32)offsetof(CxJit, retRun), JR_JIT);
        ppc_addi(c, 11, 11, 1);
        ppc_std(c, 11, (s32)offsetof(CxJit, retRun), JR_JIT);
    }
    ppc_mtlr(c, 12);
    ppc_blr(c);
    for (k = 0; k < 2; k++) ppc_patch_here(c, miss[k]);
    if (g->j->linkProf)
    {
        ppc_ld(c, 11, (s32)offsetof(CxJit, retRun) + 8, JR_JIT);
        ppc_addi(c, 11, 11, 1);
        ppc_std(c, 11, (s32)offsetof(CxJit, retRun) + 8, JR_JIT);
    }
}

static void note_late_ret(Gen *g)
{
    u32 k;
    if (!g->lrKnown || !g->j->retStack || g->j->noChain) return;
    for (k = 0; k < g->nLate; k++)
        if (g->latePc[k] == g->lrConst) return;
    if (g->nLate < sizeof(g->latePc) / sizeof(g->latePc[0])) g->latePc[g->nLate++] = g->lrConst;
}

static void exit_to_reg_ret(Gen *g, u32 reg, int ret)
{
    CxPpcCode *c = &g->c;
    s32 off;
    note_late_ret(g);
    rc_store_dirty(g, &g->rs);
    add_cycles(g, (s32)g->pending);
    if (reg != 3) ppc_mr(c, 3, reg);
    if (g->j->noChain)
    {
        ppc_stw(c, 3, OFF_PC, JR_CPU);
        exit_branch(g, ppc_b_fwd(c) | EXIT_R3);
        return;
    }
    if (g->j->dense & CX_JIT_DENSE_ICXOR)
        ppc_put(c, CX_JIT_IC_XORIS);
    else
    {
        ppc_lis(c, 0, 0);
        ppc_ori(c, 0, 0, 0);
    }
    ppc_put(c, CX_JIT_IC_UNSET);
    if (ret && g->j->retStack)
    {
        u32 miss = ppc_bc_fwd(c, 4, 0, PPC_EQ);
        off = (s32)((u8 *)g->j->rtLinkReq - (u8 *)(c->buf + c->pos));
        ppc_put(c, 0x48000001u | ((u32)off & 0x03FFFFFCu));
        link_data(g, CX_JIT_LINK_PC_R3);
        ppc_patch_here(c, miss);
        emit_ret_lookup(g);
        exit_branch(g, ppc_b_fwd(c) | EXIT_R3);
        return;
    }
    if (g->j->polyIC && g->nPoly < sizeof(g->polyBne) / sizeof(g->polyBne[0]))
    {
        g->polyBne[g->nPoly] = ppc_bc_fwd(c, 4, 0, PPC_EQ);
        g->polyRec[g->nPoly++] = g->nLinkRec;
    }
    else if (g->j->diag)
    {
        u32 miss = ppc_bc_fwd(c, 4, 0, PPC_EQ), over;
        off = (s32)((u8 *)g->j->rtLinkReq - (u8 *)(c->buf + c->pos));
        ppc_put(c, 0x48000001u | ((u32)off & 0x03FFFFFCu));
        link_data(g, CX_JIT_LINK_PC_R3);
        over = ppc_b_fwd(c);
        ppc_patch_here(c, miss);
        ppc_ld(c, 11, (s32)offsetof(CxJit, icMiss), JR_JIT);
        ppc_addi(c, 11, 11, 1);
        ppc_std(c, 11, (s32)offsetof(CxJit, icMiss), JR_JIT);
        exit_branch(g, ppc_b_fwd(c) | EXIT_R3);
        ppc_patch_here(c, over);
        return;
    }
    else exit_branch(g, ppc_bc_fwd(c, 4, 0, PPC_EQ) | EXIT_R3);
    off = (s32)((u8 *)g->j->rtLinkReq - (u8 *)(c->buf + c->pos));
    ppc_put(c, 0x48000001u | ((u32)off & 0x03FFFFFCu));
    link_data(g, CX_JIT_LINK_PC_R3);
}

static void exit_to_reg(Gen *g, u32 reg) { exit_to_reg_ret(g, reg, 0); }

static void note_late_ret(Gen *g);

static u32 s_passNSeg, s_passSegPc[CX_JIT_MAX_SEG], s_passSegPhys[CX_JIT_MAX_SEG], s_passSegLen[CX_JIT_MAX_SEG];

void cx_jit_dead_regs(int (*word)(void *ctx, u32 pc, u32 *op), void *ctx, u32 pc, u32 *gdead, u32 *f0dead, u32 *f1dead)
{
    u32 gr = 0, gw = 0, f0r = 0, f0w = 0, f1r = 0, f1w = 0, k;
    for (k = 0; k < 32; k++, pc += 4)
    {
        u32 op, o, d, a, b, cc, x, ra0, rd = 0, wr = 0, frd = 0, fw0 = 0, fw1 = 0;
        if (!word(ctx, pc, &op)) break;
        o = op >> 26; d = (op >> 21) & 31; a = (op >> 16) & 31; b = (op >> 11) & 31; cc = (op >> 6) & 31; x = (op >> 1) & 0x3FF;
        ra0 = a ? 1u << a : 0u;
        switch (o)
        {
        case 14: case 15: rd = ra0; wr = 1u << d; break;
        case 7: case 8: case 12: case 13: rd = 1u << a; wr = 1u << d; break;
        case 10: case 11: rd = 1u << a; break;
        case 20: rd = (1u << d) | (1u << a); wr = 1u << a; break;
        case 21: case 24: case 25: case 26: case 27: case 28: case 29: rd = 1u << d; wr = 1u << a; break;
        case 32: case 34: case 40: case 42: rd = ra0; wr = 1u << d; break;
        case 33: case 35: case 41: case 43: rd = 1u << a; wr = (1u << d) | (1u << a); break;
        case 36: case 38: case 44: rd = ra0 | (1u << d); break;
        case 37: case 39: case 45: rd = (1u << a) | (1u << d); wr = 1u << a; break;
        case 48: rd = ra0; fw0 = fw1 = 1u << d; break;
        case 50: rd = ra0; fw0 = 1u << d; break;
        case 49: rd = 1u << a; wr = 1u << a; fw0 = fw1 = 1u << d; break;
        case 51: rd = 1u << a; wr = 1u << a; fw0 = 1u << d; break;
        case 56: rd = ra0; fw0 = fw1 = 1u << d; break;
        case 57: rd = 1u << a; wr = 1u << a; fw0 = fw1 = 1u << d; break;
        case 52: case 54: case 60: rd = ra0; frd = 1u << d; break;
        case 53: case 55: case 61: rd = 1u << a; wr = 1u << a; frd = 1u << d; break;
        case 59: frd = (1u << a) | (1u << b) | (1u << cc); fw0 = fw1 = 1u << d; break;
        case 4:
            if ((op & 0x3F) == 6 || (op & 0x3F) == 7 || (op & 0x3F) == 38 || (op & 0x3F) == 39) goto stop;
            frd = (1u << a) | (1u << b) | (1u << cc);
            if (x == 0 || x == 32 || x == 64 || x == 96) break;
            fw0 = fw1 = 1u << d;
            break;
        case 63:
            if (x == 0 || x == 32 || x == 64) { frd = (1u << a) | (1u << b); break; }
            if (x == 583 || x == 711 || x == 70 || x == 38 || x == 134) goto stop;
            frd = (1u << a) | (1u << b) | (1u << cc);
            fw0 = 1u << d;
            if (x == 12) fw1 = 1u << d;
            break;
        case 31:
            switch (x)
            {
            case 266: case 40: case 8: case 10: case 138: case 136: case 235: case 75: case 11: case 491: case 459:
                rd = (1u << a) | (1u << b); wr = 1u << d; break;
            case 28: case 60: case 444: case 124: case 316: case 284: case 412: case 476: case 24: case 536: case 792:
                rd = (1u << d) | (1u << b); wr = 1u << a; break;
            case 824: case 26: case 954: case 922: rd = 1u << d; wr = 1u << a; break;
            case 0: case 32: rd = (1u << a) | (1u << b); break;
            case 23: case 87: case 279: case 534: case 790: rd = ra0 | (1u << b); wr = 1u << d; break;
            case 151: case 215: case 407: rd = ra0 | (1u << b) | (1u << d); break;
            case 535: rd = ra0 | (1u << b); fw0 = fw1 = 1u << d; break;
            case 599: rd = ra0 | (1u << b); fw0 = 1u << d; break;
            case 663: case 727: rd = ra0 | (1u << b); frd = 1u << d; break;
            case 339: wr = 1u << d; break;
            case 467: rd = 1u << d; break;
            case 104: rd = 1u << a; wr = 1u << d; break;
            default: goto stop;
            }
            break;
        default: goto stop;
        }
        gr |= rd & ~gw;
        gw |= wr;
        f0r |= frd & ~f0w;
        f1r |= frd & ~f1w;
        f0w |= fw0;
        f1w |= fw1;
    }
stop:
    *gdead = gw & ~gr;
    *f0dead = f0w & ~f0r;
    *f1dead = f1w & ~f1r;
}

static int pass_word(void *ctx, u32 pc, u32 *op)
{
    const u8 *ram = (const u8 *)ctx;
    u32 k;
    for (k = 0; k < s_passNSeg; k++)
        if (pc - s_passSegPc[k] < 4 * s_passSegLen[k])
        {
            *op = cx_load_be32(ram + s_passSegPhys[k] + (pc - s_passSegPc[k]));
            return 1;
        }
    return 0;
}

static void exit_to(Gen *g, u32 target)
{
    CxPpcCode *c = &g->c;
    s32 off;
    note_late_ret(g);
    if (g->j->noChain)
    {
        ppc_li32u(c, 3, target);
        exit_to_reg(g, 3);
        return;
    }
    if (g->j->deadWb && s_passNSeg && g->stdMap)
    {
        u32 gd, f0d, f1d, k, r;
        u64 skip = 0;
        cx_jit_dead_regs(pass_word, g->j->sys->bus.ram, target, &gd, &f0d, &f1d);
        for (r = 0; r < 32; r++)
        {
            if ((f0d >> r) & 1) skip |= 1ull << (2 * r);
            if ((f1d >> r) & 1) skip |= 1ull << (2 * r + 1);
        }
        for (k = 0; k < RC_COUNT; k++)
            if ((g->rs.dirty & (1u << k)) && !pinned(g, k) && !(g->rs.guest[k] < 32 && ((gd >> g->rs.guest[k]) & 1)))
                ppc_stw(c, RC_FIRST + k, rc_off(g->rs.guest[k]), JR_CPU);
        for (k = 0; k < FC_COUNT; k++)
            if ((g->rs.fdirty & (1u << k)) && !fpinned(g, k)) fc_store(c, FC_FIRST + k, g->rs.fguest[k], skip);
        g->j->stats.deadWbExits++;
    }
    else
    rc_store_dirty(g, &g->rs);
    add_cycles(g, (s32)g->pending);
    off = (s32)((u8 *)g->j->rtLinkReq - (u8 *)(c->buf + c->pos));
    ppc_put(c, 0x48000001u | ((u32)off & 0x03FFFFFCu));
    link_data(g, target);
}

static void emit_return_point(Gen *g, u32 retPc)
{
    RegState saved = g->rs;
    u32 pending = g->pending;
    if (g->nRet >= sizeof(g->retPc) / sizeof(g->retPc[0])) return;
    g->retPc[g->nRet] = retPc;
    g->retAt[g->nRet++] = g->c.pos;
    rc_reset_pins(g);
    g->pending = 0;
    exit_to(g, retPc);
    g->rs = saved;
    g->pending = pending;
}

static void link_data(Gen *g, u32 pc)
{
    u32 k, w;
    Gen::LinkRec *r;
    if (g->nLinkRec >= sizeof(g->linkRec) / sizeof(g->linkRec[0]))
    {
        g->c.overflow = 1;
        return;
    }
    r = &g->linkRec[g->nLinkRec++];
    r->at = g->c.pos;
    for (k = 0; k < 12; k += 4)
    {
        u32 i;
        w = 0;
        for (i = 0; i < 4; i++)
            w |= (u32)(k + i < RC_COUNT ? (u8)g->rs.guest[k + i] : 0xFFu) << (24 - 8 * i);
        r->w[k / 4] = w;
    }
    if (g->callExit) r->w[2] = (r->w[2] & ~0xFFu) | 0xFEu;
    r->w[3] = pc;
    r->w[4] = (u32)((u64)(uintptr_t)g->blk >> 32);
    r->w[5] = (u32)(uintptr_t)g->blk;
    ppc_put(&g->c, 0);
}

static void store_cur(Gen *g, u32 tmp)
{
#if defined(CX_JIT_ABI_XBOX)
    ppc_li32u(&g->c, tmp, (u32)(uintptr_t)g->blk);
#else
    ppc_li64(&g->c, tmp, (u64)(uintptr_t)g->blk);
#endif
    store_ptr(&g->c, tmp, (s32)offsetof(CxJit, cur), JR_JIT);
}

static void hcr_to_mem(CxPpcCode *c, u32 t1, u32 t2)
{
    ppc_put(c, 0x7C000026u | (t1 << 21) | (1u << 20) | (0x40u << 12));
    ppc_rlwinm(c, t1, t1, 4, 0, 3);
    ppc_lwz(c, t2, (s32)offsetof(CxGekko, cr), JR_CPU);
    ppc_rlwimi(c, t2, t1, 0, 0, 3);
    ppc_stw(c, t2, (s32)offsetof(CxGekko, cr), JR_CPU);
}
static void hcr_from_mem(CxPpcCode *c, u32 t)
{
    ppc_lwz(c, t, (s32)offsetof(CxGekko, cr), JR_CPU);
    ppc_rlwinm(c, t, t, 28, 0, 31);
    ppc_put(c, 0x7C100120u | (t << 21) | (0x40u << 12));
}

static void cr_field_insert(Gen *g, u32 crf)
{
    CxPpcCode *c = &g->c;
    u32 sh = crf * 4, cr;
    ppc_rlwinm(c, 11, rc_reg(g, G_XER), 1, 31, 31);
    ppc_or(c, 12, 12, 11);
    cr = rc_reg(g, G_CR);
    ppc_rlwimi(c, cr, 12, (28 - sh) & 31, sh, sh + 3);
    rc_dirty(g, cr);
    g->fusePc = g->pc + 4;
    g->fuseField = crf;
}

static void cr_field_from_ext(Gen *g, u32 crf)
{
    CxPpcCode *c = &g->c;
    ppc_subf(c, 0, 12, 11);
    ppc_subf(c, 12, 11, 12);
    ppc_sradi(c, 0, 0, 63);
    ppc_sradi(c, 12, 12, 63);
    ppc_rlwinm(c, 0, 0, 0, 29, 30);
    ppc_rlwinm(c, 12, 12, 0, 30, 30);
    ppc_add(c, 12, 0, 12);
    ppc_addi(c, 12, 12, 2);
    cr_field_insert(g, crf);
}

static void emit_compare(Gen *g, u32 crf, u32 ra, int useImm, u32 rb, u32 imm, int logical)
{
    CxPpcCode *c = &g->c;
    if (g->hcr && crf == 0)
    {
        if (logical && useImm) ppc_cmplwi(c, 1, ra, imm & 0xFFFF);
        else if (logical) ppc_cmplw(c, 1, ra, rb);
        else if (useImm) ppc_cmpwi(c, 1, ra, (s32)(s16)imm);
        else ppc_cmpw(c, 1, ra, rb);
        g->fusePc = 0;
        return;
    }
    if (useImm && !(imm & 0xFFFF))
    {
        if (logical) ppc_cmplwi(c, 0, ra, 0);
        else ppc_cmpwi(c, 0, ra, 0);
        ppc_put(c, (31u << 26) | (ra << 21) | (12u << 16) | (26u << 1));
        ppc_rlwinm(c, 12, 12, 28, 30, 30);
        if (logical)
            ppc_subfic(c, 12, 12, 4);
        else
        {
            ppc_rlwinm(c, 0, ra, 3, 29, 29);
            ppc_subf(c, 12, 12, 0);
            ppc_addi(c, 12, 12, 4);
        }
        cr_field_insert(g, crf);
        return;
    }
    if (logical)
    {
        if (useImm) ppc_cmplwi(c, 0, ra, imm);
        else ppc_cmplw(c, 0, ra, rb);
        ppc_clrldi(c, 11, ra, 32);
        if (useImm && (imm & 0xFFFF) < 0x8000) ppc_li(c, 12, (s32)(imm & 0xFFFF));
        else if (useImm)
        {
            ppc_li(c, 12, 0);
            ppc_ori(c, 12, 12, imm & 0xFFFF);
        }
        else ppc_clrldi(c, 12, rb, 32);
    }
    else
    {
        if (useImm) ppc_cmpwi(c, 0, ra, (s32)(s16)imm);
        else ppc_cmpw(c, 0, ra, rb);
        ppc_extsw(c, 11, ra);
        if (useImm) ppc_li(c, 12, (s32)(s16)imm);
        else ppc_extsw(c, 12, rb);
    }
    cr_field_from_ext(g, crf);
}

static void update_cr0(Gen *g, u32 reg)
{
    emit_compare(g, 0, reg, 1, 0, 0, 0);
}

static void load_ca(Gen *g, u32 rt)
{
    ppc_rlwinm(&g->c, rt, rc_reg(g, G_XER), 3, 31, 31);
}

static void store_ca_from_sum(Gen *g, u32 reg)
{
    CxPpcCode *c = &g->c;
    u32 x;
    ppc_rldicl(c, 6, reg, 32, 63);
    x = rc_reg(g, G_XER);
    ppc_rlwimi(c, x, 6, 29, 2, 2);
    rc_dirty(g, x);
}

static void store_ca_from_host(Gen *g)
{
    CxPpcCode *c = &g->c;
    u32 x;
    ppc_put(c, 0x7CC102A6u);
    ppc_rlwinm(c, 6, 6, 3, 31, 31);
    x = rc_reg(g, G_XER);
    ppc_rlwimi(c, x, 6, 29, 2, 2);
    rc_dirty(g, x);
}

enum { FM_AT = 0x80000000u };

static int ck(const Gen *g)
{
    int m = g->j->checkStores;
    return m == 1 || (m == 2 && cx_jit_ck_site(g->j, g->pc));
}

static void add_slow(Gen *g, u32 at);
static u32 fast_translate(Gen *g, int store, u32 *slow2, int allowFm)
{
    CxPpcCode *c = &g->c;
    u32 at;
    if (g->fm && allowFm)
    {
        at = c->pos | FM_AT;
        fm_off(c, 4, 3);
    }
    else if (g->stdMap && g->j->vmMode && g->j->vmTab &&
             (g->j->vmInline == 1 || (g->j->vmInline == 2 && g->codeVm && g->accRa != 1) ||
              (g->j->vmInline == 3 && g->fmBlock && !g->fm)))
    {
        ppc_rlwinm(c, 0, 3, 0, 20, 31);
        ppc_cmplwi(c, 0, 0, 0xFF8);
        add_slow(g, ppc_bc_fwd(c, 12, 0, PPC_GT));
        load_ptr(c, 4, (s32)offsetof(CxJit, vmTab), JR_JIT);
        ppc_rlwinm(c, 0, 3, 22, 10, 29);
        ppc_lwzx(c, 4, 4, 0);
        if (store) ppc_rlwinm(c, 0, 4, 0, 31, 31);
        ppc_cmplwi(c, 0, store ? 0 : 4, 0);
        at = ppc_bc_fwd(c, 12, 0, PPC_EQ);
        ppc_rlwimi(c, 4, 3, 0, 20, 31);
        g->l1Kind = 1;
        g->l1Store = store;
        g->l1At = at;
        g->l1Join = c->pos;
    }
    else if (g->stdMap && !g_cxWii)
    {
        test_mask(c, 0, 3, 0x3E000000u);
        at = ppc_bc_fwd(c, 4, 0, PPC_EQ);
        ppc_rlwinm(c, 4, 3, 0, 7, 31);
        g->l1Kind = 1;
        g->l1Store = store;
        g->l1At = at;
        g->l1Join = c->pos;
    }
    else
    {
    ppc_rlwinm(c, 4, 3, 17, 15, 29);
    if (g->j->r1hOn)
    {
        load_ptr(c, 0, (s32)offsetof(CxJit, fastPage), JR_JIT);
        ppc_lwzx(c, 4, 4, 0);
    }
    else
    ppc_lwzx(c, 4, JR_FAST, 4);
    ppc_cmplwi(c, 0, 4, 0);
    at = ppc_bc_fwd(c, 12, 0, PPC_EQ);
    ppc_rlwimi(c, 4, 3, 0, 15, 31);
    }
    *slow2 = 0xFFFFFFFFu;
    if (store && ck(g))
    {
        ppc_rlwinm(c, 6, 4, 28, line_mb(), 30);
        load_ptr(c, 7, (s32)offsetof(CxJit, codeMap), JR_JIT);
        ppc_lhzx(c, 6, 7, 6);
        ppc_cmpwi(c, 0, 6, 0);
        *slow2 = ppc_bc_fwd(c, 4, 0, PPC_EQ);
    }
    return at;
}

static void card_mark(Gen *g, u32 ea, s32 off)
{
    CxPpcCode *c = &g->c;
    if (!g->j->cardOn) return;
    if (off)
    {
        ppc_addi(c, 0, ea, off);
        ea = 0;
    }
    ppc_rlwinm(c, 0, ea, 21, 18, 30);
    ppc_oris(c, 0, 0, (u32)CX_CARD_OFF >> 16);
    ppc_sthx(c, 0, JR_RAM, 0);
}

static void add_slow(Gen *g, u32 at)
{
    if (at == 0xFFFFFFFFu) return;
    if (g->nSlow >= MAX_SLOW)
    {
        g->c.overflow = 1;
        return;
    }
    memset(&g->slow[g->nSlow], 0, sizeof(g->slow[0]));
    g->slow[g->nSlow].branchAt = at;
    if (g->j->hintSlow && !(at & FM_AT) && at < g->c.cap && (g->c.buf[at] >> 26) == 16)
    {
        u32 w = g->c.buf[at], bo = (w >> 21) & 31;
        if (bo == 4 || bo == 12) g->c.buf[at] = (w & ~(31u << 21)) | ((bo | 2u) << 21);
    }
    g->slow[g->nSlow].pc = g->pc;
    g->slow[g->nSlow].pending = g->pending;
    g->slow[g->nSlow].index = g->insn;
    g->slow[g->nSlow].resumeAt = 0;
    g->slow[g->nSlow].atBranch = g->rs;
    g->slow[g->nSlow].ioSize = 0;
    g->slow[g->nSlow].ioLoad = 0;
    g->slow[g->nSlow].ioFp = 0;
    g->slow[g->nSlow].in = g->slow[g->nSlow].out = ~0ull;
    g->slow[g->nSlow].fin = g->slow[g->nSlow].fout = ~0ull;
    g->slow[g->nSlow].exitAfter = 0;
    g->slow[g->nSlow].eaReg = -1;
    g->slow[g->nSlow].eaOff = 0;
    g->slow[g->nSlow].zeroHp = 0;
    g->slow[g->nSlow].l1Kind = 0;
    g->slow[g->nSlow].l1Store = 0;
    g->slow[g->nSlow].leaveAfter = 0;
    g->slow[g->nSlow].fifoFull = 0;
    g->slow[g->nSlow].fifoFix = 0;
    g->slow[g->nSlow].fcmpNan = 0;
    g->slow[g->nSlow].fm = 0;
    g->slow[g->nSlow].gpc = g->pc;
    if (at & FM_AT)
    {
        g->slow[g->nSlow].branchAt = at & ~FM_AT;
        g->slow[g->nSlow].fm = 1;
    }
    if (g->l1Kind && at == g->l1At)
    {
        g->slow[g->nSlow].l1Kind = g->l1Kind;
        g->slow[g->nSlow].l1Store = g->l1Store;
        g->slow[g->nSlow].l1Join = g->l1Join;
        g->slow[g->nSlow].l1Reg = g->l1Reg;
        g->slowWords += 8;
        g->l1Kind = 0;
    }
    g->slowWords += 6 + CX_SLOW_DESC_WORDS;
    g->nSlow++;
}

static void add_slow_exit(Gen *g, u32 at)
{
    add_slow(g, at);
    g->slow[g->nSlow - 1].exitAfter = 1;
}

static void guards_reset(Gen *g)
{
    g->fpOk = g->fpscrOk = g->lsqeOk = 0;
    g->gqrOk = 0;
    g->hpGuest = -1;
}

static void add_slow_io(Gen *g, u32 at, u32 size, u32 hi, u32 lo)
{
    add_slow(g, at);
    g->slow[g->nSlow - 1].ioSize = size;
    g->slow[g->nSlow - 1].ioHi = hi;
    g->slow[g->nSlow - 1].ioLo = lo;
    g->slowWords += STORE_STUB_WORDS;
}

static void set_resume(Gen *g, u32 firstSlow)
{
    u32 k;
    for (k = firstSlow; k < g->nSlow; k++)
    {
        g->slow[k].resumeAt = g->c.pos;
        g->slow[k].atResume = g->rs;
    }
}

static void gp_regs(u32 op, u32 *rd, u32 *wr);
static int is_block_end(u32 op);

static void hp_prefetch(Gen *g, u32 ra, s32 imm)
{
    CxPpcCode *c = &g->c;
    s32 done[8];
    u32 nd = 0, i, k;
    if (!g->fw) return;
    done[nd++] = imm >> 7;
    for (i = g->insn + 1; i < g->fwLen && nd <= g->j->dataPrefetch; i++)
    {
        u32 op = g->fw[i], pri = op >> 26, a = (op >> 16) & 31, rd, wr;
        s32 d = 0x7FFFFFFF;
        if (is_block_end(op)) break;
        if (a == ra)
        {
            if ((pri >= 32 && pri <= 55) || pri == 46 || pri == 47) d = (s32)(s16)(op & 0xFFFF);
            else if (pri == 56 || pri == 57 || pri == 60 || pri == 61) d = (s32)(op << 20) >> 20;
        }
        if (d != 0x7FFFFFFF)
        {
            for (k = 0; k < nd && done[k] != (d >> 7); k++) {}
            if (k == nd)
            {
                done[nd++] = d >> 7;
                ppc_li(c, 0, d);
                ppc_dcbt(c, JR_HP, 0);
            }
        }
        gp_regs(op, &rd, &wr);
        if ((wr >> ra) & 1) break;
    }
}

static u32 hp_base(Gen *g, u32 ra, s32 imm)
{
    CxPpcCode *c = &g->c;
    u32 rb = src_reg(g, ra), at;
    g->hpAdded = 1;
    g->hpReg = JR_HP;
    if (ra == 1 && g->r1hKeep && g->fm)
    {
        g->hpReg = JR_R1H;
        add_slow(g, c->pos | FM_AT);
        g->slow[g->nSlow - 1].eaReg = (s32)rb;
        g->slow[g->nSlow - 1].eaOff = imm;
        return rb;
    }
    if ((s32)ra == g->hpGuest && g->j->noHpStores)
    {
        g->hpAdded = 0;
        return rb;
    }
    if ((s32)ra == g->hpGuest)
    {
        ppc_cmpwi(c, 0, JR_HP, 0);
        at = ppc_bc_fwd(c, 12, 0, PPC_EQ);
        add_slow(g, at);
        g->slow[g->nSlow - 1].eaReg = (s32)rb;
        g->slow[g->nSlow - 1].eaOff = imm;
        return rb;
    }
    for (at = g->insnSlow; at < g->nSlow; at++)
    {
        g->slow[at].zeroHp = 1;
        g->slow[at].leaveAfter = g->j->noHpStores;
    }
    if (g->fm)
    {
        u32 site = c->pos;
        fm_off(c, 4, rb);
        ppc_add(c, JR_HP, 4, JR_RAM);
        if (g->j->dataPrefetch) hp_prefetch(g, ra, imm);
        add_slow(g, site | FM_AT);
        g->slow[g->nSlow - 1].eaReg = (s32)rb;
        g->slow[g->nSlow - 1].eaOff = imm;
        g->slow[g->nSlow - 1].zeroHp = 1;
        g->slow[g->nSlow - 1].leaveAfter = g->j->noHpStores;
        g->hpGuest = (s32)ra;
        return rb;
    }
    if (g->stdMap)
    {
        test_mask(c, 0, rb, 0x3E000000u);
        at = ppc_bc_fwd(c, 4, 0, PPC_EQ);
    }
    else
    {
    ppc_rlwinm(c, 4, rb, 17, 15, 29);
    if (g->j->r1hOn)
    {
        load_ptr(c, 0, (s32)offsetof(CxJit, fastPage), JR_JIT);
        ppc_lwzx(c, 4, 4, 0);
    }
    else
    ppc_lwzx(c, 4, JR_FAST, 4);
    ppc_cmplwi(c, 0, 4, 0);
    at = ppc_bc_fwd(c, 12, 0, PPC_EQ);
    }
    add_slow(g, at);
    g->slow[g->nSlow - 1].eaReg = (s32)rb;
    g->slow[g->nSlow - 1].eaOff = imm;
    g->slow[g->nSlow - 1].zeroHp = 1;
    g->slow[g->nSlow - 1].leaveAfter = g->j->noHpStores;
    if (g->stdMap) ppc_rlwinm(c, 4, rb, 0, 7, 31);
    else ppc_rlwimi(c, 4, rb, 0, 15, 31);
    ppc_add(c, JR_HP, 4, JR_RAM);
    if (g->j->dataPrefetch) hp_prefetch(g, ra, imm);
    if (g->stdMap)
    {
        Slow *sl = &g->slow[g->nSlow - 1];
        sl->l1Kind = 2;
        sl->l1Join = c->pos;
        sl->l1Reg = rb;
        g->slowWords += 8;
    }
    g->hpGuest = (s32)ra;
    return rb;
}

static int hp_ok(u32 ra, int indexed, int update) { return ra != 0 && !indexed && !update; }
static int hp_use(const Gen *g, u32 ra, int indexed, int update) { return hp_ok(ra, indexed, update) && (!g->j->vmMode || g->j->vmKeepHp); }

static void r1h_after(Gen *g, u32 op)
{
    u32 rd, wr;
    gp_regs(op, &rd, &wr);
    if ((wr >> 1) & 1) r1h_set(&g->c, g->j);
}

enum { FPM_LFS, FPM_LFD, FPM_STFS, FPM_STFD, FPM_STFIW, FPM_PSQL, FPM_PSQST };

static int fifo_ea(Gen *g, u32 ra, int indexed, u32 rbOrImm, int update, u32 *ea)
{
    u32 v;
    if (indexed || ra == 0 || !g->stdMap) return 0;
    if (!((g->kmask >> ra) & 1))
    {
        CxPpcCode *c = &g->c;
        if (!g->j->fifoSpec) return 0;
        v = g->j->sys->cpu.gpr[ra];
        if ((v & 0xFFFF) && !(update && !(rbOrImm & 0xFFFF) && v == 0xCC008000u)) return 0;
        if ((v + (u32)(s32)(s16)rbOrImm) - 0xCC008000u >= 0x400u) return 0;
        ppc_li32u(c, 6, v);
        ppc_cmplw(c, 0, src_reg(g, ra), 6);
        add_slow_exit(g, ppc_bc_fwd(c, 4, 0, PPC_EQ));
        g->kmask |= 1u << ra;
        g->kval[ra] = v;
        g->j->stats.fifoSpecs++;
    }
    v = g->kval[ra] + (u32)(s32)(s16)rbOrImm;
    if (v - 0xCC008000u >= 0x400u) return 0;
    *ea = v;
    return 1;
}

static int words_keep_r9_r12(const u32 *buf, u32 from, u32 to, int branches)
{
    u32 k;
    for (k = from; k < to; k++)
    {
        u32 w = buf[k], op = w >> 26, d = (w >> 21) & 31, a = (w >> 16) & 31;
        int wd = 0, wa = 0;
        switch (op)
        {
        case 7: case 8: case 12: case 13: case 14: case 15: case 32: case 34: case 40: case 42: case 58:
            wd = 1; break;
        case 33: case 35: case 41: case 43: wd = wa = 1; break;
        case 37: case 39: case 45: case 49: case 51: case 53: case 55: wa = 1; break;
        case 36: case 38: case 44: case 47: case 48: case 50: case 52: case 54: case 10: case 11:
        case 4: case 59: case 63: break;
        case 62: wa = (w & 3) == 1; break;
        case 20: case 21: case 23: case 24: case 25: case 26: case 27: case 28: case 29: case 30: wa = 1; break;
        case 46: if (d <= 12) return 0; break;
        case 16: if (!branches || (w & 1)) return 0; break;
        case 18: if (!branches || (w & 1)) return 0; break;
        case 31: wd = wa = 1; break;
        default: return 0;
        }
        if ((wd && (d == 9 || d == 12)) || (wa && (a == 9 || a == 12))) return 0;
    }
    return 1;
}

static void emit_fifo_append(Gen *g, u32 size, int fpKind, u32 f0, u32 f1, u32 hi, u32 lo, u32 ra, int update, u32 ea)
{
    CxPpcCode *c = &g->c;
    const s32 len = (s32)offsetof(CxJit, gatherLen);
    u32 at;
    if (!(g->j->fifoKeep && g->fifoLive && (g->fifoEndSlow == g->nSlow || g->j->fifoKeepSlow) && c->pos >= g->fifoEndPos &&
          words_keep_r9_r12(c->buf, g->fifoEndPos, c->pos, g->j->fifoKeepSlow)))
    {
        ppc_lwz(c, 9, len, JR_JIT);
        load_ptr(c, 12, (s32)offsetof(CxJit, gatherPtr), JR_JIT);
    }
    if (fpKind >= 0)
    {
        if (g->j->gatherWin)
        {
            ppc_add(c, 11, 12, 9);
            ppc_rlwinm(c, 11, 11, 0, fpKind == FPM_STFD ? 29 : 30, 31);
        }
        else
            ppc_rlwinm(c, 11, 9, 0, fpKind == FPM_STFD ? 29 : 30, 31);
        ppc_cmplwi(c, 0, 11, 0);
        add_slow(g, ppc_bc_fwd(c, 4, 0, PPC_EQ));
        {
            Slow *sl = &g->slow[g->nSlow - 1];
            sl->fifoFix = 1;
            sl->fifoKind = (u32)fpKind;
            sl->fifoF0 = f0;
            sl->fifoF1 = f1;
            sl->fifoSize = size;
            g->slowWords += 16;
        }
        if (fpKind == FPM_STFD) ppc_stfdx(c, f0, 12, 9);
        else if (fpKind == FPM_STFIW) ppc_stfiwx(c, f0, 12, 9);
        else
        {
            ppc_stfsx(c, f0, 12, 9);
            if (f1)
            {
                ppc_addi(c, 11, 9, 4);
                ppc_stfsx(c, f1, 12, 11);
            }
        }
        g->slow[g->nSlow - 1].fifoJoin = c->pos;
    }
    else if (size == 1) ppc_stbx(c, hi, 12, 9);
    else if (size == 2) ppc_sthx(c, hi, 12, 9);
    else
    {
        ppc_stwx(c, hi, 12, 9);
        if (size == 8)
        {
            ppc_addi(c, 11, 9, 4);
            ppc_stwx(c, lo, 12, 11);
        }
    }
    ppc_addi(c, 9, 9, (s32)size);
    ppc_stw(c, 9, len, JR_JIT);
    if (update)
    {
        u32 dd = dst_reg(g, ra);
        ppc_li32u(c, dd, ea);
        rc_dirty(g, dd);
        g->kval[ra] = ea;
        g->kmask |= 1u << ra;
    }
#if defined(CX_JIT_ABI_ELFV1)
    ppc_li64(c, 11, (u64)(uintptr_t)&g->j->sys->gpu.gatherCount);
#else
    ppc_li32u(c, 11, (u32)(uintptr_t)&g->j->sys->gpu.gatherCount);
#endif
    ppc_lwz(c, 11, 0, 11);
    ppc_add(c, 11, 11, 9);
    ppc_lwz(c, 6, (s32)offsetof(CxJit, gatherLimit), JR_JIT);
    ppc_cmplw(c, 0, 11, 6);
    at = ppc_bc_fwd(c, 4, 0, PPC_LT);
    add_slow(g, at);
    g->slow[g->nSlow - 1].fifoFull = 1;
    g->slow[g->nSlow - 1].fifoSize = size;
    g->fifoLive = 1;
    g->fifoEndPos = c->pos;
    g->fifoEndSlow = g->nSlow;
}

static void emit_load(Gen *g, u32 rd, u32 ra, int indexed, u32 rbOrImm, int size, int sign, int update)
{
    g->accRa = ra;
    CxPpcCode *c = &g->c;
    u32 first = g->nSlow, at, at2;
    Gen::Fwd *f;
    if (hp_ok(ra, indexed, update) && (f = fwd_find(g, ra, (s32)(s16)rbOrImm, (u32)size, 0)) != 0)
    {
        u32 src = f->src, s, dd;
        fwd_take(g, f);
        s = src_reg(g, src);
        int known = size == 4 && ((g->kmask >> src) & 1);
        u32 kv = g->kval[src];
        dd = dst_reg(g, rd);
        if (size == 4) ppc_clrldi(c, dd, s, 32);
        else if (size == 2 && sign) ppc_extsh(c, dd, s);
        else if (size == 2) ppc_rlwinm(c, dd, s, 0, 16, 31);
        else ppc_rlwinm(c, dd, s, 0, 24, 31);
        rc_dirty(g, dd);
        if (known)
        {
            g->kval[rd] = kv;
            g->kmask |= 1u << rd;
        }
        return;
    }
    if (hp_use(g, ra, indexed, update))
    {
        s32 imm = (s32)(s16)rbOrImm;
        u32 dd;
        if (g->fm)
        {
            src_reg(g, ra);
            dd = dst_reg(g, rd);
        }
        hp_base(g, ra, imm);
        if (g->hpAdded)
        {
            g->slow[g->nSlow - 1].ioLoad = (u32)size | (sign ? 16u : 0u);
            g->slow[g->nSlow - 1].ioDest = rd;
        }
        if (g->fm)
        {
            if (rd == ra) g->hpGuest = -1;
        }
        else dd = dst_reg(g, rd);
        if (size == 4) ppc_lwz(c, dd, imm, g->hpReg);
        else if (size == 2) ppc_lhz(c, dd, imm, g->hpReg);
        else ppc_lbz(c, dd, imm, g->hpReg);
        if (size == 2 && sign) ppc_extsh(c, dd, dd);
        rc_dirty(g, dd);
        slow_regs(g, first, gbit(ra), gbit(rd), 0, 0);
        set_resume(g, first);
        return;
    }
    if (ra == 0 && !update)
    {
        if (indexed) ld_gpr(g, 3, rbOrImm);
        else ppc_li32u(c, 3, (u32)(s32)(s16)rbOrImm);
    }
    else
    {
        u32 rA = src_reg(g, ra);
        if (indexed) ppc_add(c, 3, rA, src_reg(g, rbOrImm));
        else ppc_addi(c, 3, rA, (s32)(s16)rbOrImm);
    }
    {
        u32 dd = 0;
        int fm = g->fm && !update;
        if (fm) dd = dst_reg(g, rd);
        at = fast_translate(g, 0, &at2, fm);
        add_slow(g, at);
        if (!update || (ra != 0 && ra != rd))
        {
            g->slow[g->nSlow - 1].ioLoad = (u32)size | (sign ? 16u : 0u) |
                                           (update ? 32u | ((ra >> 3) << 6) | ((ra & 7) << 13) : 0u);
            g->slow[g->nSlow - 1].ioDest = rd;
        }
        if (update) st_gpr(g, 3, ra);
        if (!fm) dd = dst_reg(g, rd);
        if (size == 4) ppc_lwzx(c, dd, JR_RAM, 4);
        else if (size == 2 && sign)
        {
            ppc_lhzx(c, dd, JR_RAM, 4);
            ppc_extsh(c, dd, dd);
        }
        else if (size == 2) ppc_lhzx(c, dd, JR_RAM, 4);
        else ppc_lbzx(c, dd, JR_RAM, 4);
        rc_dirty(g, dd);
    }
    slow_regs(g, first, gbit(ra) | (indexed ? gbit(rbOrImm) : 0), gbit(rd) | (update ? gbit(ra) : 0), 0, 0);
    set_resume(g, first);
}

static void emit_store(Gen *g, u32 rs, u32 ra, int indexed, u32 rbOrImm, int size, int update)
{
    g->accRa = ra;
    CxPpcCode *c = &g->c;
    u32 first = g->nSlow, at, at2, fea;
    if (fifo_ea(g, ra, indexed, rbOrImm, update, &fea))
    {
        emit_fifo_append(g, (u32)size, -1, 0, 0, src_reg(g, rs), 0, ra, update, fea);
        slow_regs(g, first, gbit(ra) | gbit(rs), update ? gbit(ra) : 0, 0, 0);
        set_resume(g, first);
        return;
    }
    if (hp_ok(ra, indexed, update)) fwd_note(g, ra, (s32)(s16)rbOrImm, (u32)size, 0, rs);
    if (hp_use(g, ra, indexed, update) && (!g->j->noHpStores || (ra == 1 && g->r1hKeep && g->fm)))
    {
        s32 imm = (s32)(s16)rbOrImm;
        u32 rv = src_reg(g, rs);
        hp_base(g, ra, imm);
        g->slow[g->nSlow - 1].ioSize = (u32)size;
        g->slow[g->nSlow - 1].ioHi = rv;
        g->slow[g->nSlow - 1].ioLo = 0;
        g->slowWords += STORE_STUB_WORDS;
        if (ck(g))
        {
            ppc_subf(c, 4, JR_RAM, g->hpReg);
            ppc_addi(c, 4, 4, imm);
            ppc_rlwinm(c, 6, 4, 28, line_mb(), 30);
            load_ptr(c, 7, (s32)offsetof(CxJit, codeMap), JR_JIT);
            ppc_lhzx(c, 6, 7, 6);
            ppc_cmpwi(c, 0, 6, 0);
            at2 = ppc_bc_fwd(c, 4, 0, PPC_EQ);
            add_slow(g, at2);
            g->slow[g->nSlow - 1].eaReg = (s32)src_reg(g, ra);
            g->slow[g->nSlow - 1].eaOff = imm;
        }
        if (size == 4) ppc_stw(c, rv, imm, g->hpReg);
        else if (size == 2) ppc_sth(c, rv, imm, g->hpReg);
        else ppc_stb(c, rv, imm, g->hpReg);
        if (ra != 1) card_mark(g, src_reg(g, ra), imm);
        slow_regs(g, first, gbit(ra) | gbit(rs), 0, 0, 0);
        set_resume(g, first);
        return;
    }
    if (g->fm && !update && ra != 0 && !ck(g) && g->j->shortStores)
    {
        u32 rv = src_reg(g, rs), rA = src_reg(g, ra), site;
        s32 imm = (s32)(s16)rbOrImm;
        int direct = !indexed && imm == 0;
        if (indexed) ppc_add(c, 3, rA, src_reg(g, rbOrImm));
        else if (!direct) ppc_addi(c, 3, rA, imm);
        site = c->pos | FM_AT;
        fm_off(c, 4, direct ? rA : 3);
        add_slow_io(g, site, (u32)size, rv, 0);
        if (direct)
        {
            g->slow[g->nSlow - 1].eaReg = (s32)rA;
            g->slow[g->nSlow - 1].eaOff = 0;
        }
        if (size == 4) ppc_stwx(c, rv, JR_RAM, 4);
        else if (size == 2) ppc_sthx(c, rv, JR_RAM, 4);
        else ppc_stbx(c, rv, JR_RAM, 4);
        if (ra != 1) card_mark(g, direct ? rA : 3, 0);
        slow_regs(g, first, gbit(ra) | gbit(rs) | (indexed ? gbit(rbOrImm) : 0), 0, 0, 0);
        set_resume(g, first);
        return;
    }
    if ((g->j->dense & CX_JIT_DENSE_STWU) && update && !indexed && ra == 1 && size == 4 && g->r1hKeep && g->fm &&
        !ck(g) && (!g->j->vmMode || g->j->vmKeepHp))
    {
        s32 imm = (s32)(s16)rbOrImm;
        u32 rv = src_reg(g, rs), r1 = src_reg(g, 1), d;
        add_slow(g, c->pos | FM_AT);
        g->slow[g->nSlow - 1].eaReg = (s32)r1;
        g->slow[g->nSlow - 1].eaOff = imm;
        ppc_stw(c, rv, imm, JR_R1H);
        d = dst_reg(g, 1);
        ppc_addi(c, d, r1, imm);
        rc_dirty(g, d);
        slow_regs(g, first, gbit(1) | gbit(rs), gbit(1), 0, 0);
        set_resume(g, first);
        return;
    }
    if (ra == 0 && !update)
    {
        if (indexed) ld_gpr(g, 3, rbOrImm);
        else ppc_li32u(c, 3, (u32)(s32)(s16)rbOrImm);
    }
    else
    {
        u32 rA = src_reg(g, ra);
        if (indexed) ppc_add(c, 3, rA, src_reg(g, rbOrImm));
        else ppc_addi(c, 3, rA, (s32)(s16)rbOrImm);
    }
    ld_gpr(g, 5, rs);
    at = fast_translate(g, 1, &at2, 1);
    if (update) add_slow(g, at);
    else add_slow_io(g, at, (u32)size, 5, 0);
    add_slow(g, at2);
    if (size == 4) ppc_stwx(c, 5, JR_RAM, 4);
    else if (size == 2) ppc_sthx(c, 5, JR_RAM, 4);
    else ppc_stbx(c, 5, JR_RAM, 4);
    if (ra != 1) card_mark(g, 3, 0);
    if (update) st_gpr(g, 3, ra);
    slow_regs(g, first, gbit(ra) | gbit(rs) | (indexed ? gbit(rbOrImm) : 0), update ? gbit(ra) : 0, 0, 0);
    set_resume(g, first);
}

static void emit_multiple(Gen *g, u32 rd, u32 ra, u32 imm, int store, u32 nbytes)
{
    g->accRa = ra;
    CxPpcCode *c = &g->c;
    u32 first = g->nSlow, at, at2, len = nbytes ? nbytes : (32 - rd) * 4, k;
    u32 nregs = (len + 3) / 4, tail = len & 3, last = rd + nregs - 1;
    if (ra == 0) ppc_li32u(c, 3, (u32)(s32)(s16)imm);
    else
    {
        ld_gpr(g, 3, ra);
        ppc_addi(c, 3, 3, (s32)(s16)imm);
    }
    test_mask(c, 5, 3, 3);
    add_slow(g, ppc_bc_fwd(c, 4, 0, PPC_EQ));
    if (!g->fm && g->j->vmMode)
    {
        ppc_rlwinm(c, 5, 3, 0, 20, 31);
        ppc_addi(c, 5, 5, (s32)len - 1);
        ppc_rlwinm(c, 5, 5, 20, 12, 31);
        ppc_cmpwi(c, 0, 5, 0);
        add_slow(g, ppc_bc_fwd(c, 4, 0, PPC_EQ));
    }
    else if (!g->fm)
    {
        ppc_rlwinm(c, 5, 3, 0, 15, 31);
        ppc_addi(c, 5, 5, (s32)len - 1);
        ppc_rlwinm(c, 5, 5, 15, 17, 31);
        ppc_cmpwi(c, 0, 5, 0);
        add_slow(g, ppc_bc_fwd(c, 4, 0, PPC_EQ));
    }
    at = fast_translate(g, 0, &at2, g->fm);
    add_slow(g, at);
    if (store && ck(g))
    {
        u32 lines = (len + 31) / 32 + 1;
        ppc_rlwinm(c, 5, 4, 28, line_mb(), 30);
        load_ptr(c, 6, (s32)offsetof(CxJit, codeMap), JR_JIT);
        ppc_add(c, 5, 5, 6);
        ppc_lhz(c, 7, 0, 5);
        for (k = 1; k < lines; k++)
        {
            ppc_lhz(c, 6, (s32)(2 * k), 5);
            ppc_or(c, 7, 7, 6);
        }
        ppc_cmpwi(c, 0, 7, 0);
        add_slow(g, ppc_bc_fwd(c, 4, 0, PPC_EQ));
    }
    ppc_add(c, 4, 4, JR_RAM);
    for (k = 0; k < nregs; k++)
    {
        if (tail && rd + k == last)
        {
            u32 i, src, o = 4 * k, n;
            for (i = 0; i < RC_COUNT && g->rs.guest[i] != (s8)(rd + k); i++) {}
            if (store)
            {
                if (i < RC_COUNT) src = RC_FIRST + i;
                else
                {
                    ppc_lwz(c, 5, rc_off(rd + k), JR_CPU);
                    src = 5;
                }
                for (n = 0; n < tail; n++)
                {
                    ppc_rlwinm(c, 6, src, 8 * (n + 1), 24, 31);
                    ppc_stb(c, 6, (s32)(o + n), 4);
                }
                continue;
            }
            if (!g->fm) src = dst_reg(g, rd + k);
            else if (i < RC_COUNT) src = RC_FIRST + i;
            else src = 5;
            ppc_lbz(c, src, (s32)o, 4);
            ppc_rlwinm(c, src, src, 24, 0, 7);
            for (n = 1; n < tail; n++)
            {
                ppc_lbz(c, 6, (s32)(o + n), 4);
                ppc_rlwimi(c, src, 6, 24 - 8 * n, 8 * n, 8 * n + 7);
            }
            if (src == 5) ppc_stw(c, 5, rc_off(rd + k), JR_CPU);
            else rc_dirty(g, src);
            continue;
        }
        if (store)
        {
            u32 i;
            for (i = 0; i < RC_COUNT && g->rs.guest[i] != (s8)(rd + k); i++) {}
            if (i < RC_COUNT) ppc_stw(c, RC_FIRST + i, (s32)(4 * k), 4);
            else
            {
                ppc_lwz(c, 5, rc_off(rd + k), JR_CPU);
                ppc_stw(c, 5, (s32)(4 * k), 4);
            }
        }
        else if (g->fm)
        {
            u32 i;
            for (i = 0; i < RC_COUNT && g->rs.guest[i] != (s8)(rd + k); i++) {}
            if (i < RC_COUNT)
            {
                ppc_lwz(c, RC_FIRST + i, (s32)(4 * k), 4);
                rc_dirty(g, RC_FIRST + i);
            }
            else
            {
                ppc_lwz(c, 0, (s32)(4 * k), 4);
                ppc_stw(c, 0, rc_off(rd + k), JR_CPU);
            }
        }
        else
        {
            u32 dd = dst_reg(g, rd + k);
            ppc_lwz(c, dd, (s32)(4 * k), 4);
            rc_dirty(g, dd);
        }
    }
    if (store && ra != 1 && g->j->cardOn)
    {
        card_mark(g, 3, 0);
        card_mark(g, 3, (s32)len - 1);
    }
    if (!store && g->fm)
        for (k = rd; k <= last; k++)
        {
            if (g->hpGuest == (s32)k) g->hpGuest = -1;
            g->kmask &= ~(1u << k);
        }
    {
        u64 range = (~0ull << rd) & (0xFFFFFFFFull >> (31 - last));
        slow_regs(g, first, gbit(ra) | (store ? range : 0), store ? 0 : range, 0, 0);
    }
    set_resume(g, first);
}

#define OFF_PS0(n) ((s32)(offsetof(CxGekko, ps0) + 8 * (n)))
#define OFF_PS1(n) ((s32)(offsetof(CxGekko, ps1) + 8 * (n)))

static void check_fp(Gen *g)
{
    if (g->fpOk) return;
    if (g->j->fpCtx && (g->j->sys->cpu.msr & CX_MSR_FP))
    {
        g->fpOk = 1;
        g->fpAssumed = 1;
        return;
    }
    ppc_lwz(&g->c, 5, (s32)offsetof(CxGekko, msr), JR_CPU);
    if (g->j->dense & CX_JIT_DENSE_GUARDREC)
    {
        static_assert(CX_MSR_FP < 0x10000u, "andi. takes 16 bits");
        ppc_put(&g->c, (28u << 26) | (5u << 21) | (5u << 16) | CX_MSR_FP);
    }
    else
        test_mask(&g->c, 5, 5, CX_MSR_FP);
    add_slow_exit(g, ppc_bc_fwd(&g->c, 12, 0, PPC_EQ));
    g->fpOk = 1;
}

static void check_fpscr(Gen *g)
{
    if (g->fpscrOk) return;
    if (!g->j->fpscrGuards)
    {
        g->fpscrOk = 1;
        return;
    }
    ppc_lwz(&g->c, 5, (s32)offsetof(CxGekko, fpscr), JR_CPU);
    test_mask(&g->c, 5, 5, 0xFC);
    ppc_cmpwi(&g->c, 0, 5, (s32)g->fpscrMode);
    add_slow_exit(g, ppc_bc_fwd(&g->c, 4, 0, PPC_EQ));
    g->fpscrOk = 1;
}

static void emit_s2d(Gen *g, u32 rd, u32 rs)
{
    CxPpcCode *c = &g->c;
    u32 zero, special, build1, build2;
    ppc_rlwinm(c, 6, rs, 9, 24, 31);
    ppc_cmpwi(c, 0, 6, 0);
    zero = ppc_bc_fwd(c, 12, 0, PPC_EQ);
    ppc_cmpwi(c, 0, 6, 255);
    special = ppc_bc_fwd(c, 12, 0, PPC_EQ);
    ppc_rlwinm(c, 7, rs, 2, 31, 31);
    ppc_xori(c, 7, 7, 1);
    build1 = ppc_b_fwd(c);
    ppc_patch_here(c, zero);
    ppc_rlwinm(c, 7, rs, 0, 9, 31);
    ppc_cmpwi(c, 0, 7, 0);
    add_slow(g, ppc_bc_fwd(c, 4, 0, PPC_EQ));
    ppc_li(c, 7, 0);
    build2 = ppc_b_fwd(c);
    ppc_patch_here(c, special);
    ppc_li(c, 7, 1);
    ppc_patch_here(c, build1);
    ppc_patch_here(c, build2);
    ppc_mulli(c, 7, 7, 7);
    ppc_sldi(c, 7, 7, 59);
    ppc_rlwinm(c, 6, rs, 0, 0, 1);
    ppc_sldi(c, 6, 6, 32);
    ppc_rlwinm(c, 9, rs, 0, 2, 31);
    ppc_sldi(c, 9, 9, 29);
    ppc_or(c, rd, 6, 9);
    ppc_or(c, rd, rd, 7);
}

static void emit_d2s(Gen *g, u32 rd, u32 rs, int ftz)
{
    CxPpcCode *c = &g->c;
    u32 big, zero, done = 0xFFFFFFFFu;
    ppc_rldicl(c, 6, rs, 12, 53);
    ppc_cmplwi(c, 0, 6, 896);
    big = ppc_bc_fwd(c, 12, 0, PPC_GT);
    ppc_rldicl(c, 7, rs, 0, 1);
    ppc_cmpldi(c, 0, 7, 0);
    zero = ppc_bc_fwd(c, 12, 0, PPC_EQ);
    if (ftz)
    {
        ppc_srdi(c, rd, rs, 32);
        ppc_rlwinm(c, rd, rd, 0, 0, 0);
        done = ppc_b_fwd(c);
    }
    else
        add_slow(g, ppc_b_fwd(c));
    ppc_patch_here(c, big);
    ppc_patch_here(c, zero);
    ppc_srdi(c, 6, rs, 32);
    ppc_rlwinm(c, 6, 6, 0, 0, 1);
    ppc_srdi(c, 7, rs, 29);
    ppc_rlwinm(c, 7, 7, 0, 2, 31);
    ppc_or(c, rd, 6, 7);
    if (done != 0xFFFFFFFFu) ppc_patch_here(c, done);
}

static void emit_q2d(Gen *g, u32 rd, u32 rs, s32 e)
{
    CxPpcCode *c = &g->c;
    ppc_srawi(c, 6, rs, 31);
    ppc_xor(c, 7, rs, 6);
    ppc_subf(c, 7, 6, 7);
    ppc_clrldi(c, 7, 7, 32);
    ppc_put(c, (31u << 26) | (7u << 21) | (9u << 16) | (26u << 1));
    ppc_addi(c, 0, 9, 21);
    ppc_sld(c, 0, 7, 0);
    ppc_clrldi(c, 0, 0, 12);
    ppc_subfic(c, 11, 9, 1054 + e);
    ppc_sldi(c, 11, 11, 52);
    ppc_or(c, 0, 0, 11);
    ppc_rldicr(c, 6, 6, 0, 0);
    ppc_or(c, 0, 0, 6);
    ppc_neg(c, 12, 7);
    ppc_sradi(c, 12, 12, 63);
    ppc_and(c, rd, 0, 12);
}

static void emit_q_clamp(Gen *g, u32 rd, u32 stype);

enum { Q_SCALE_RUN = 0x100 };
static void emit_d2q_pair(Gen *g, u32 src0, u32 src1, u32 stype, u32 scale)
{
    CxPpcCode *c = &g->c;
    int two = src1 != 0xFFFFFFFFu;
    if (scale >= Q_SCALE_RUN)
    {
        ppc_lwz(c, 6, (s32)(offsetof(CxGekko, spr) + 4 * (CX_SPR_GQR0 + scale - Q_SCALE_RUN)), JR_CPU);
        ppc_rlwinm(c, 6, 6, 27, 23, 28);
        ppc_addi(c, 6, 6, (s32)offsetof(CxJit, fpStoreScale));
        ppc_lfdx(c, 2, JR_JIT, 6);
    }
    else ppc_lfd(c, 2, (s32)(offsetof(CxJit, fpStoreScale) + 8 * scale), JR_JIT);
    ppc_frsp(c, 1, src0);
    if (two) ppc_frsp(c, 3, src1);
    ppc_fmuls(c, 1, 1, 2);
    if (two) ppc_fmuls(c, 3, 3, 2);
    ppc_fctiwz(c, 1, 1);
    if (two) ppc_fctiwz(c, 3, 3);
    ppc_addi(c, 9, JR_JIT, (s32)offsetof(CxJit, fpScratch));
    ppc_stfiwx(c, 1, 0, 9);
    if (two)
    {
        ppc_li(c, 6, 4);
        ppc_stfiwx(c, 3, 9, 6);
    }
    ppc_lwz(c, 8, (s32)offsetof(CxJit, fpScratch), JR_JIT);
    if (two) ppc_lwz(c, 10, (s32)offsetof(CxJit, fpScratch) + 4, JR_JIT);
    emit_q_clamp(g, 8, stype);
    if (two) emit_q_clamp(g, 10, stype);
}

static void emit_q_clamp(Gen *g, u32 rd, u32 stype)
{
    CxPpcCode *c = &g->c;
    u32 skip;
    if (stype >= 6)
    {
        s32 lo = stype == 6 ? -128 : -32768, hi = stype == 6 ? 127 : 32767;
        ppc_lis(c, 6, -32768);
        ppc_cmpw(c, 0, rd, 6);
        add_slow(g, ppc_bc_fwd(c, 12, 0, PPC_EQ));
        ppc_cmpwi(c, 0, rd, hi);
        skip = ppc_bc_fwd(c, 4, 0, PPC_GT);
        ppc_li(c, rd, hi);
        ppc_patch_here(c, skip);
        ppc_cmpwi(c, 0, rd, lo);
        skip = ppc_bc_fwd(c, 4, 0, PPC_LT);
        ppc_li(c, rd, lo);
        ppc_patch_here(c, skip);
        ppc_rlwinm(c, rd, rd, 0, stype == 6 ? 24 : 16, 31);
    }
    else
    {
        ppc_cmpwi(c, 0, rd, 0);
        skip = ppc_bc_fwd(c, 4, 0, PPC_LT);
        ppc_li(c, rd, 0);
        ppc_patch_here(c, skip);
        ppc_cmplwi(c, 0, rd, stype == 4 ? 255 : 65535);
        skip = ppc_bc_fwd(c, 4, 0, PPC_GT);
        ppc_li32u(c, rd, stype == 4 ? 255 : 65535);
        ppc_patch_here(c, skip);
    }
}

static void fp_a(CxPpcCode *c, u32 opcd, u32 d, u32 a, u32 b, u32 cc, u32 xo);

static float s_tabU8[256], s_tabS8[256];
static double s_qK[65];

static void q_tables(void)
{
    static int done;
    int k;
    if (done) return;
    for (k = 0; k < 256; k++)
    {
        s_tabU8[k] = (float)k;
        s_tabS8[k] = (float)(k < 128 ? k : k - 256);
    }
    for (k = 0; k < 64; k++)
    {
        int e = k < 32 ? -k : 64 - k;
        double v = 1.0;
        while (e > 0) { v *= 2.0; e--; }
        while (e < 0) { v *= 0.5; e++; }
        s_qK[k] = v;
    }
    s_qK[64] = 256.0;
    done = 1;
}

static void load_addr(CxPpcCode *c, u32 rt, const void *p)
{
#if defined(CX_JIT_ABI_XBOX)
    ppc_li32u(c, rt, (u32)(uintptr_t)p);
#else
    ppc_li64(c, rt, (u64)(uintptr_t)p);
#endif
}

static void emit_q_load(CxPpcCode *c, u32 qtype, u32 esize, u32 w, u32 scale, u32 dst0, u32 dst1)
{
    u32 k, n = w ? 1u : 2u, signedT = qtype >= 6;
    q_tables();
    load_addr(c, 9, s_tabU8);
    load_addr(c, 12, signedT ? s_tabS8 : s_tabU8);
    load_addr(c, 11, s_qK);
    if (esize == 2) ppc_lfd(c, 4, 64 * 8, 11);
    if (scale >= Q_SCALE_RUN)
    {
        ppc_lwz(c, 5, (s32)(offsetof(CxGekko, spr) + 4 * (CX_SPR_GQR0 + scale - Q_SCALE_RUN)), JR_CPU);
        ppc_rlwinm(c, 5, 5, 11, 23, 28);
        ppc_lfdx(c, 5, 11, 5);
    }
    else if (scale) ppc_lfd(c, 5, (s32)(8 * scale), 11);
    for (k = 0; k < n; k++)
    {
        u32 d = k ? dst1 : dst0, o = k * esize;
        u32 t = scale ? 1 + 2 * k : d;
        if (esize == 1)
        {
            ppc_lbz(c, 5, (s32)o, 4);
            ppc_rlwinm(c, 5, 5, 2, 0, 29);
            ppc_lfsx(c, t, 12, 5);
        }
        else
        {
            ppc_lbz(c, 5, (s32)o, 4);
            ppc_lbz(c, 6, (s32)o + 1, 4);
            ppc_rlwinm(c, 5, 5, 2, 0, 29);
            ppc_rlwinm(c, 6, 6, 2, 0, 29);
            ppc_lfsx(c, 0, 12, 5);
            ppc_lfsx(c, 3, 9, 6);
            fp_a(c, 63, t, 0, 3, 4, 29);
        }
        if (scale) ppc_fmul(c, d, t, 5);
    }
}

static void emit_ftz_consts(Gen *g)
{
    const s32 k = (s32)offsetof(CxJit, fpConst);
    ppc_lfd(&g->c, 3, k + 56, JR_JIT);
    ppc_lfd(&g->c, 4, k + 16, JR_JIT);
}

static void emit_ftz(Gen *g, u32 rd, u32 src)
{
    CxPpcCode *c = &g->c;
    ppc_fabs(c, 0, src);
    ppc_fsub(c, 5, 3, 0);
    ppc_fmul(c, 6, src, 4);
    fp_a(c, 63, rd, 5, src, 6, 23);
}

static void emit_fp_mem(Gen *g, int kind, u32 fd, u32 ra, int indexed, u32 rbOrImm, int update, u32 w, u32 gqr)
{
    g->accRa = ra;
    CxPpcCode *c = &g->c;
    u32 first = g->nSlow, at, at2, size, qtype = 0, esize = 4, stype = 0, sscale = 0;
    s32 qexp = 0;
    int store = kind == FPM_STFS || kind == FPM_STFD || kind == FPM_STFIW || kind == FPM_PSQST, fastLoad, fastStore;
    u32 f0 = 0, f1 = 0, mb, mo, fea = 0;
    int hp, direct = 0, alignCheck, fifo, fmOk, xform = 0, sEa = 0;
    s32 imm;
    check_fp(g);
    if (kind == FPM_PSQL || kind == FPM_PSQST)
    {
        u32 v = g->j->sys->cpu.spr[CX_SPR_GQR0 + gqr];
        if (!g->lsqeOk && !g->j->lsqeGuards)
        {
            if (!g->j->lsqeAssumed) add_slow_exit(g, ppc_b_fwd(c));
            g->lsqeOk = 1;
        }
        if (!g->lsqeOk)
        {
            ppc_lwz(c, 5, (s32)(offsetof(CxGekko, spr) + 4 * CX_SPR_HID2), JR_CPU);
            if (g->j->dense & CX_JIT_DENSE_GUARDREC)
            {
                static_assert(CX_HID2_LSQE == 0x80000000u, "LSQE is HID2's bit 0");
                ppc_put(c, (29u << 26) | (5u << 21) | (5u << 16) | 0x8000u);
            }
            else
            {
            ppc_rlwinm(c, 5, 5, 1, 31, 31);
            ppc_cmpwi(c, 0, 5, 0);
            }
            add_slow_exit(g, ppc_bc_fwd(c, 12, 0, PPC_EQ));
            g->lsqeOk = 1;
        }
        if (g->j->qScale)
        {
            u32 st = kind == FPM_PSQST, have = (st ? 0x10001u : 0x101u) << gqr;
            if (!(g->gqrOk & have))
            {
                ppc_lwz(c, 5, (s32)(offsetof(CxGekko, spr) + 4 * (CX_SPR_GQR0 + gqr)), JR_CPU);
                if (st) ppc_rlwinm(c, 5, 5, 0, 29, 31);
                else ppc_rlwinm(c, 5, 5, 16, 29, 31);
                ppc_cmpwi(c, 0, 5, (s32)(st ? v & 7 : (v >> 16) & 7));
                add_slow_exit(g, ppc_bc_fwd(c, 4, 0, PPC_EQ));
                g->gqrOk |= (st ? 0x10000u : 0x100u) << gqr;
            }
        }
        else if (!(g->gqrOk & (1u << gqr)))
        {
            ppc_lwz(c, 5, (s32)(offsetof(CxGekko, spr) + 4 * (CX_SPR_GQR0 + gqr)), JR_CPU);
            ppc_li32u(c, 6, v);
            ppc_cmpw(c, 0, 5, 6);
            add_slow_exit(g, ppc_bc_fwd(c, 4, 0, PPC_EQ));
            g->gqrOk |= 0x10101u << gqr;
        }
        if (kind == FPM_PSQL)
        {
            u32 scale = (v >> 24) & 0x3F;
            qtype = (v >> 16) & 7;
            if (qtype != 0 && qtype < 4) qtype = 0xFF;
            if (qtype == 0xFF) add_slow(g, ppc_b_fwd(c));
            esize = qtype == 0 || qtype == 0xFF ? 4 : (qtype == 4 || qtype == 6) ? 1 : 2;
            qexp = scale < 32 ? -(s32)scale : 64 - (s32)scale;
        }
        else
        {
            stype = v & 7;
            sscale = (v >> 8) & 0x3F;
            if (stype != 0)
            {
                if (stype < 4) add_slow(g, ppc_b_fwd(c));
                esize = (stype == 4 || stype == 6) ? 1 : 2;
            }
        }
    }
    fastLoad = g->j->sys->cpu.fastFpu && (kind == FPM_LFD || kind == FPM_LFS || (kind == FPM_PSQL && qtype == 0));
    fastStore = g->j->sys->cpu.fastFpu && (kind == FPM_STFD || kind == FPM_STFS || kind == FPM_STFIW ||
                                           (kind == FPM_PSQST && stype == 0));
    size = (kind == FPM_LFD || kind == FPM_STFD) ? 8 : (kind == FPM_PSQL || kind == FPM_PSQST) ? esize * (w ? 1 : 2) : 4;
    hp = hp_use(g, ra, indexed, update) &&
         !(store && (ck(g) || (g->j->noHpStores && !(ra == 1 && g->r1hKeep && g->fm))));
    fmOk = store || fastLoad || (kind == FPM_PSQL && qtype >= 4 && qtype <= 7);
    if (g->fm && !fmOk) hp = 0;
    imm = (s32)(s16)rbOrImm;
    alignCheck = !g->j->sys->cpu.fastFpu;
    fifo = store && fifo_ea(g, ra, indexed, rbOrImm, update, &fea);
    if (fifo) hp = 0;
    sEa = g->fm && store && fastStore && !update && !indexed && ra != 0 && !hp && !fifo && !alignCheck &&
          g->j->shortStores && !ck(g) && (imm == 0 || (kind == FPM_PSQST && imm >= -32768 && imm <= 32760));
    if (hp_ok(ra, indexed, update) && g->j->sys->cpu.fastFpu)
    {
        int psqs = kind == FPM_PSQST && stype == 0 && g->j->sys->cpu.fastFpu == 2;
        int psql = kind == FPM_PSQL && qtype == 0;
        Gen::Fwd *f0 = 0, *f1 = 0;
        if (store && !fifo)
        {
            if ((kind == FPM_STFS || psqs) && is_single(g, 2 * fd)) fwd_note(g, ra, imm, 4, 1, 2 * fd);
            if (psqs && !w && is_single(g, 2 * fd + 1)) fwd_note(g, ra, imm + 4, 4, 1, 2 * fd + 1);
            if (kind == FPM_STFD) fwd_note(g, ra, imm, 8, 2, 2 * fd);
        }
        if (kind == FPM_LFS || psql) f0 = fwd_find(g, ra, imm, 4, 1);
        else if (kind == FPM_LFD) f0 = fwd_find(g, ra, imm, 8, 2);
        if (f0 && psql && !w)
        {
            f1 = fwd_find(g, ra, imm + 4, 4, 1);
            if (!f1 || ((f0->src >> 1 == fd || f1->src >> 1 == fd) && (f0->src != 2 * fd || f1->src != 2 * fd + 1))) f0 = 0;
        }
        if (f0)
        {
            u32 s0 = fc_reg(g, f0->src), s1 = f1 ? fc_reg(g, f1->src) : 0, k0, k1;
            int sg = is_single(g, f0->src);
            fwd_take(g, f0);
            if (f1) fwd_take(g, f1);
            if (kind == FPM_LFS)
            {
                k0 = FC_FIRST + fc_slot_both(g, fd);
                set_single(g, 2 * fd + 1, 1);
            }
            else k0 = FC_FIRST + fc_slot(g, 2 * fd, 0);
            if (k0 != s0) ppc_fmr(c, k0, s0);
            g->rs.fdirty |= 1u << (k0 - FC_FIRST);
            set_single(g, 2 * fd, sg);
            if (psql)
            {
                k1 = FC_FIRST + fc_slot(g, 2 * fd + 1, 0);
                if (w) ppc_lfd(c, k1, (s32)(offsetof(CxJit, fpConst) + 48), JR_JIT);
                else if (k1 != s1) ppc_fmr(c, k1, s1);
                g->rs.fdirty |= 1u << (k1 - FC_FIRST);
                set_single(g, 2 * fd + 1, 1);
            }
            set_resume(g, first);
            return;
        }
    }
    if (!fifo)
    {
    if (hp)
    {
        if (esize == 4 && alignCheck)
        {
            u32 rA = src_reg(g, ra);
            if (imm & 3)
            {
                ppc_addi(c, 3, rA, imm);
                test_mask(c, 5, 3, 3);
            }
            else
                test_mask(c, 5, rA, 3);
            add_slow(g, ppc_bc_fwd(c, 4, 0, PPC_EQ));
        }
    }
    else if (ra == 0 && !update)
    {
        if (indexed) ld_gpr(g, 3, rbOrImm);
        else ppc_li32u(c, 3, (u32)(s32)(s16)rbOrImm);
    }
    else if (sEa) src_reg(g, ra);
    else
    {
        u32 rA = src_reg(g, ra);
        if (indexed) ppc_add(c, 3, rA, src_reg(g, rbOrImm));
        else ppc_addi(c, 3, rA, (s32)(s16)rbOrImm);
    }
    if (esize == 4 && !hp && alignCheck)
    {
        test_mask(c, 5, 3, 3);
        add_slow(g, ppc_bc_fwd(c, 4, 0, PPC_EQ));
    }
    if (size > 1 && !hp && !(esize == 4 && size == 4 && alignCheck) && !g->stdMap)
    {
        ppc_rlwinm(c, 5, 3, 0, 15, 31);
        ppc_addi(c, 5, 5, (s32)size - 1);
        ppc_rlwinm(c, 5, 5, 15, 17, 31);
        ppc_cmpwi(c, 0, 5, 0);
        add_slow(g, ppc_bc_fwd(c, 4, 0, PPC_EQ));
    }
    }
    if (fastStore)
    {
        f0 = fc_reg(g, 2 * fd);
        if (kind == FPM_PSQST && g->j->sys->cpu.fastFpu == 2)
        {
            if (!w) f1 = fc_reg(g, 2 * fd + 1);
        }
        else if (kind == FPM_PSQST)
        {
            emit_ftz_consts(g);
            emit_ftz(g, 1, f0);
            f0 = 1;
            if (!w)
            {
                emit_ftz(g, 2, fc_reg(g, 2 * fd + 1));
                f1 = 2;
            }
        }
    }
    else switch (kind)
    {
    case FPM_STFD:
        fc_flush(g, 2 * fd);
        ppc_lwz(c, 8, OFF_PS0(fd), JR_CPU);
        ppc_lwz(c, 10, OFF_PS0(fd) + 4, JR_CPU);
        break;
    case FPM_STFIW:
        fc_flush(g, 2 * fd);
        ppc_lwz(c, 8, OFF_PS0(fd) + 4, JR_CPU);
        break;
    case FPM_STFS:
        fc_flush(g, 2 * fd);
        ppc_ld(c, 5, OFF_PS0(fd), JR_CPU);
        emit_d2s(g, 8, 5, 0);
        break;
    case FPM_PSQST:
        if (stype >= 4)
        {
            u32 s0 = fc_reg(g, 2 * fd), s1 = w ? 0xFFFFFFFFu : fc_reg(g, 2 * fd + 1);
            emit_d2q_pair(g, s0, s1, stype, g->j->qScale ? Q_SCALE_RUN + gqr : sscale);
            if (!w)
            {
                ppc_rlwimi(c, 10, 8, 8 * esize, 0, 31 - 8 * esize);
                ppc_mr(c, 8, 10);
            }
            break;
        }
        fc_flush(g, 2 * fd);
        if (!w) fc_flush(g, 2 * fd + 1);
        ppc_ld(c, 5, OFF_PS0(fd), JR_CPU);
        emit_d2s(g, 8, 5, 1);
        if (!w)
        {
            ppc_ld(c, 5, OFF_PS1(fd), JR_CPU);
            emit_d2s(g, 10, 5, 1);
        }
        break;
    }
    if (fifo)
    {
        emit_fifo_append(g, size, fastStore ? kind : -1, f0, f1, 8, 10, ra, update, fea);
        slow_regs(g, first, gbit(ra) | (indexed ? gbit(rbOrImm) : 0), update ? gbit(ra) : 0,
                  (1ull << (2 * fd)) | (1ull << (2 * fd + 1)), 0);
        set_resume(g, first);
        return;
    }
    if (g->fm && !store && fmOk)
    {
        if (kind == FPM_LFS) fc_slot_both(g, fd);
        else
        {
            fc_slot(g, 2 * fd, 0);
            if (kind != FPM_LFD) fc_slot(g, 2 * fd + 1, 0);
        }
    }
    if (hp)
    {
        hp_base(g, ra, imm);
        if (store)
        {
            g->slow[g->nSlow - 1].ioSize = size;
            g->slow[g->nSlow - 1].ioHi = 8;
            g->slow[g->nSlow - 1].ioLo = 10;
            g->slowWords += STORE_STUB_WORDS;
            if (fastStore)
            {
                g->slow[g->nSlow - 1].ioFp = (u32)kind + 1;
                g->slow[g->nSlow - 1].ioF0 = f0;
                g->slow[g->nSlow - 1].ioF1 = f1;
                g->slowWords += 8;
            }
        }
        if ((fastLoad || fastStore) && imm >= -32768 && imm <= 32760) direct = 1;
        else ppc_addi(c, 4, g->hpReg, imm);
    }
    else
    {
    if (sEa)
    {
        at = c->pos | FM_AT;
        fm_off(c, 4, src_reg(g, ra));
        at2 = 0xFFFFFFFFu;
    }
    else at = fast_translate(g, store, &at2, fmOk);
    if (store && !update)
    {
        add_slow_io(g, at, size, 8, 10);
        if (sEa)
        {
            g->slow[g->nSlow - 1].eaReg = (s32)src_reg(g, ra);
            g->slow[g->nSlow - 1].eaOff = imm;
        }
        if (fastStore)
        {
            g->slow[g->nSlow - 1].ioFp = (u32)kind + 1;
            g->slow[g->nSlow - 1].ioF0 = f0;
            g->slow[g->nSlow - 1].ioF1 = f1;
            g->slowWords += 8;
        }
    }
    else add_slow(g, at);
    add_slow(g, at2);
    if (store && size == 8 && ck(g))
    {
        ppc_addi(c, 6, 4, 7);
        ppc_rlwinm(c, 6, 6, 28, line_mb(), 30);
        load_ptr(c, 7, (s32)offsetof(CxJit, codeMap), JR_JIT);
        ppc_lhzx(c, 6, 7, 6);
        ppc_cmpwi(c, 0, 6, 0);
        add_slow(g, ppc_bc_fwd(c, 4, 0, PPC_EQ));
    }
    xform = (fastLoad && (kind == FPM_LFS || kind == FPM_LFD)) || (fastStore && (kind == FPM_STFS || kind == FPM_STFD));
    if (!xform) ppc_add(c, 4, 4, JR_RAM);
    }
    if (kind == FPM_PSQL && qtype >= 4 && qtype <= 7)
    {
        u32 k0 = FC_FIRST + fc_slot(g, 2 * fd, 0), k1 = FC_FIRST + fc_slot(g, 2 * fd + 1, 0);
        u32 scale = g->j->qScale ? Q_SCALE_RUN + gqr : (g->j->sys->cpu.spr[CX_SPR_GQR0 + gqr] >> 24) & 0x3F;
        if (direct) ppc_addi(c, 4, g->hpReg, imm);
        emit_q_load(c, qtype, esize, w, scale, k0, k1);
        if (w) ppc_lfd(c, k1, (s32)(offsetof(CxJit, fpConst) + 48), JR_JIT);
        g->rs.fdirty |= (1u << (k0 - FC_FIRST)) | (1u << (k1 - FC_FIRST));
        set_single(g, 2 * fd, 1);
        set_single(g, 2 * fd + 1, 1);
        if (update) st_gpr(g, 3, ra);
        slow_regs(g, first, gbit(ra) | (indexed ? gbit(rbOrImm) : 0), update ? gbit(ra) : 0, 0,
                  (1ull << (2 * fd)) | (1ull << (2 * fd + 1)));
        set_resume(g, first);
        return;
    }
    if (fastLoad)
    {
        u32 k0, k1;
        mb = direct ? g->hpReg : 4;
        mo = direct ? (u32)imm : 0;
        if (kind == FPM_LFS)
        {
            k0 = FC_FIRST + fc_slot_both(g, fd);
            if (xform) ppc_lfsx(c, k0, 4, JR_RAM);
            else ppc_lfs(c, k0, (s32)mo, mb);
            g->rs.fdirty |= 1u << (k0 - FC_FIRST);
            set_single(g, 2 * fd, 1);
            set_single(g, 2 * fd + 1, 1);
            if (update) st_gpr(g, 3, ra);
            slow_regs(g, first, gbit(ra) | (indexed ? gbit(rbOrImm) : 0), update ? gbit(ra) : 0, 0,
                      (1ull << (2 * fd)) | (1ull << (2 * fd + 1)));
            set_resume(g, first);
            return;
        }
        k0 = FC_FIRST + fc_slot(g, 2 * fd, 0);
        if (xform) ppc_lfdx(c, k0, 4, JR_RAM);
        else if (kind == FPM_LFD) ppc_lfd(c, k0, (s32)mo, mb);
        else ppc_lfs(c, k0, (s32)mo, mb);
        g->rs.fdirty |= 1u << (k0 - FC_FIRST);
        set_single(g, 2 * fd, kind != FPM_LFD);
        if (kind != FPM_LFD)
        {
            set_single(g, 2 * fd + 1, 1);
            k1 = FC_FIRST + fc_slot(g, 2 * fd + 1, 0);
            if (kind == FPM_LFS) ppc_lfs(c, k1, (s32)mo, mb);
            else if (w) ppc_lfd(c, k1, (s32)(offsetof(CxJit, fpConst) + 48), JR_JIT);
            else ppc_lfs(c, k1, (s32)mo + 4, mb);
            g->rs.fdirty |= 1u << (k1 - FC_FIRST);
        }
        if (update) st_gpr(g, 3, ra);
        slow_regs(g, first, gbit(ra) | (indexed ? gbit(rbOrImm) : 0), update ? gbit(ra) : 0, 0,
                  (1ull << (2 * fd)) | (1ull << (2 * fd + 1)));
        set_resume(g, first);
        return;
    }
    if (fastStore)
    {
        mb = direct ? g->hpReg : 4;
        mo = direct || sEa ? (u32)imm : 0;
        if (xform && kind == FPM_STFD) ppc_stfdx(c, f0, 4, JR_RAM);
        else if (xform) ppc_stfsx(c, f0, 4, JR_RAM);
        else if (kind == FPM_STFD) ppc_stfd(c, f0, (s32)mo, mb);
        else if (kind == FPM_STFIW)
        {
            if (direct) ppc_addi(c, 4, g->hpReg, imm);
            ppc_put(c, (31u << 26) | (f0 << 21) | (0u << 16) | (4u << 11) | (983u << 1));
        }
        else
        {
            ppc_stfs(c, f0, (s32)mo, mb);
            if (kind == FPM_PSQST && !w) ppc_stfs(c, f1, (s32)mo + 4, mb);
        }
        if (ra != 1 && g->j->cardOn) card_mark(g, (hp || sEa) ? src_reg(g, ra) : 3, (hp || sEa) ? imm : 0);
        if (update) st_gpr(g, 3, ra);
        slow_regs(g, first, gbit(ra) | (indexed ? gbit(rbOrImm) : 0), update ? gbit(ra) : 0,
                  (1ull << (2 * fd)) | (1ull << (2 * fd + 1)), 0);
        set_resume(g, first);
        return;
    }
    switch (kind)
    {
    case FPM_LFD:
        ppc_lwz(c, 5, 0, 4);
        ppc_lwz(c, 10, 4, 4);
        ppc_stw(c, 5, OFF_PS0(fd), JR_CPU);
        ppc_stw(c, 10, OFF_PS0(fd) + 4, JR_CPU);
        break;
    case FPM_STFD:
        ppc_stw(c, 8, 0, 4);
        ppc_stw(c, 10, 4, 4);
        break;
    case FPM_STFIW:
        ppc_stw(c, 8, 0, 4);
        break;
    case FPM_LFS:
        ppc_lwz(c, 5, 0, 4);
        emit_s2d(g, 8, 5);
        ppc_std(c, 8, OFF_PS0(fd), JR_CPU);
        ppc_std(c, 8, OFF_PS1(fd), JR_CPU);
        break;
    case FPM_STFS:
        ppc_stw(c, 8, 0, 4);
        break;
    case FPM_PSQL:
        if (qtype)
        {
            u32 k;
            for (k = 0; k < (w ? 1u : 2u); k++)
            {
                s32 o = (s32)(k * esize);
                if (qtype == 4 || qtype == 6) ppc_lbz(c, 5, o, 4);
                else if (qtype == 5) ppc_lhz(c, 5, o, 4);
                else ppc_lhz(c, 5, o, 4);
                if (qtype == 6) ppc_extsb(c, 5, 5);
                if (qtype == 7) ppc_extsh(c, 5, 5);
                emit_q2d(g, k ? 10 : 8, 5, qexp);
            }
            if (w)
            {
                ppc_li(c, 10, 0x3FF);
                ppc_sldi(c, 10, 10, 52);
            }
            ppc_std(c, 8, OFF_PS0(fd), JR_CPU);
            ppc_std(c, 10, OFF_PS1(fd), JR_CPU);
            break;
        }
        ppc_lwz(c, 5, 0, 4);
        emit_s2d(g, 8, 5);
        if (w)
        {
            ppc_li(c, 10, 0x3FF);
            ppc_sldi(c, 10, 10, 52);
        }
        else
        {
            ppc_lwz(c, 5, 4, 4);
            emit_s2d(g, 10, 5);
        }
        ppc_std(c, 8, OFF_PS0(fd), JR_CPU);
        ppc_std(c, 10, OFF_PS1(fd), JR_CPU);
        break;
    case FPM_PSQST:
        if (stype >= 4)
        {
            if (size == 1) ppc_stb(c, 8, 0, 4);
            else if (size == 2) ppc_sth(c, 8, 0, 4);
            else ppc_stw(c, 8, 0, 4);
            break;
        }
        if (!w) ppc_stw(c, 10, 4, 4);
        ppc_stw(c, 8, 0, 4);
        break;
    }
    if (store && ra != 1 && g->j->cardOn) card_mark(g, (hp || sEa) ? src_reg(g, ra) : 3, (hp || sEa) ? imm : 0);
    if (kind == FPM_LFD)
    {
        fc_drop(g, 2 * fd);
        set_single(g, 2 * fd, 0);
    }
    else if (kind == FPM_LFS || kind == FPM_PSQL)
    {
        fc_drop(g, 2 * fd);
        fc_drop(g, 2 * fd + 1);
        set_single(g, 2 * fd, 1);
        set_single(g, 2 * fd + 1, 1);
    }
    if (update) st_gpr(g, 3, ra);
    slow_regs(g, first, gbit(ra) | (indexed ? gbit(rbOrImm) : 0), update ? gbit(ra) : 0,
              store ? (1ull << (2 * fd)) | (1ull << (2 * fd + 1)) : 0,
              store ? 0 : (1ull << (2 * fd)) | (1ull << (2 * fd + 1)));
    set_resume(g, first);
}

static int emit_fp_move(Gen *g, u32 op, int paired)
{
    CxPpcCode *c = &g->c;
    u32 d = (op >> 21) & 31, a = (op >> 16) & 31, b = (op >> 11) & 31, xo = (op >> 1) & 1023;
    u32 first = g->nSlow, half;
    if (op & 1) return 0;
    if (xo != 40 && xo != 72 && xo != 136 && xo != 264 && !(paired && (xo == 528 || xo == 560 || xo == 592 || xo == 624)))
        return 0;
    check_fp(g);
    if (xo >= 528)
    {
        u32 src0 = 2 * a + ((xo == 592 || xo == 624) ? 1 : 0), src1 = 2 * b + ((xo == 560 || xo == 624) ? 1 : 0);
        int s0 = is_single(g, src0), s1 = is_single(g, src1);
        ppc_fmr(c, 0, fc_reg(g, src0));
        ppc_fmr(c, 9, fc_reg(g, src1));
        fc_set(g, 2 * d, 0);
        fc_set(g, 2 * d + 1, 9);
        set_single(g, 2 * d, s0);
        set_single(g, 2 * d + 1, s1);
        set_resume(g, first);
        return 1;
    }
    for (half = 0; half < (paired ? 2u : 1u); half++)
    {
        u32 src = fc_reg(g, 2 * b + half);
        int sgl = is_single(g, 2 * b + half);
        if (xo == 40) ppc_fneg(c, 0, src);
        else if (xo == 136) ppc_fnabs(c, 0, src);
        else if (xo == 264) ppc_fabs(c, 0, src);
        else ppc_fmr(c, 0, src);
        fc_set(g, 2 * d + half, 0);
        set_single(g, 2 * d + half, sgl);
    }
    set_resume(g, first);
    return 1;
}

static void fp_a(CxPpcCode *c, u32 opcd, u32 d, u32 a, u32 b, u32 cc, u32 xo)
{
    ppc_put(c, (opcd << 26) | (d << 21) | (a << 16) | (b << 11) | (cc << 6) | (xo << 1));
}

static void emit_force25_2(Gen *g, u32 srcA, u32 srcB)
{
    CxPpcCode *c = &g->c;
    const s32 k = (s32)offsetof(CxJit, fpConst);
    static const u32 T[2] = { 3, 8 }, D[2] = { 4, 9 }, R[2] = { 5, 10 }, AB[2] = { 6, 11 }, CMP[2] = { 7, 12 };
    u32 src[2], n = srcB == 0xFFFFFFFFu ? 1 : 2, h;
    src[0] = srcA;
    src[1] = srcB;
    ppc_lfd(c, 0, k + 24, JR_JIT);
    ppc_lfd(c, 1, k + 32, JR_JIT);
    ppc_lfd(c, 2, k + 40, JR_JIT);
    for (h = 0; h < n; h++) ppc_fmul(c, T[h], src[h], 0);
    for (h = 0; h < n; h++) ppc_fsub(c, D[h], T[h], src[h]);
    for (h = 0; h < n; h++) ppc_fsub(c, R[h], T[h], D[h]);
    for (h = 0; h < n; h++) ppc_fabs(c, AB[h], src[h]);
    for (h = 0; h < n; h++) ppc_fsub(c, CMP[h], AB[h], 1);
    for (h = 0; h < n; h++) fp_a(c, 63, R[h], CMP[h], src[h], R[h], 23);
    for (h = 0; h < n; h++) ppc_fsub(c, CMP[h], 2, AB[h]);
    for (h = 0; h < n; h++) fp_a(c, 63, R[h], CMP[h], src[h], R[h], 23);
}

static int fp_exc_enabled(const Gen *g)
{
    return (g->fpscrMode & 0xF8) && !(g->j->sys->cpu.fastFpu && g->j->fpEnNative);
}

static int emit_fp_arith(Gen *g, u32 op)
{
    CxPpcCode *c = &g->c;
    u32 opcd = op >> 26, d = (op >> 21) & 31, a = (op >> 16) & 31, b = (op >> 11) & 31, cc = (op >> 6) & 31;
    u32 xo = (op >> 1) & 31, first = g->nSlow, h, nh;
    u32 fa[2], fb[2], fcr[2], need25[2], dst[2] = { 0, 0 };
    int paired = opcd == 4, single = opcd != 63, direct = 0;
    u32 hostOp = single ? 59 : 63;
    if (!g->j->sys->cpu.fastFpu || !cx_fast_fpu_op(op)) return 0;
    if (fp_exc_enabled(g)) return 0;
    check_fp(g);
    check_fpscr(g);
    nh = paired ? 2u : 1u;
    for (h = 0; h < nh; h++)
    {
        u32 ia = 2 * a + h, ib = 2 * b + h, ic = 2 * cc + h;
        if (paired && (xo == 12 || xo == 14)) ic = 2 * cc;
        if (paired && (xo == 13 || xo == 15)) ic = 2 * cc + 1;
        fa[h] = fb[h] = fcr[h] = 0;
        need25[h] = 0;
        switch (xo)
        {
        case 10: case 11:
            if ((xo == 10) == (h == 0))
            {
                fa[h] = fc_reg(g, 2 * a);
                fb[h] = fc_reg(g, 2 * b + 1);
            }
            else
                fcr[h] = fc_reg(g, 2 * cc + h);
            break;
        case 18: case 20: case 21:
            fa[h] = fc_reg(g, ia);
            fb[h] = fc_reg(g, ib);
            break;
        case 12: case 13: case 25:
            fcr[h] = fc_reg(g, ic);
            need25[h] = single && !is_single(g, ic) && !g->j->fastMul;
            fa[h] = fc_reg(g, ia);
            break;
        default:
            fcr[h] = fc_reg(g, ic);
            need25[h] = single && !is_single(g, ic) && !g->j->fastMul;
            fa[h] = fc_reg(g, ia);
            fb[h] = fc_reg(g, ib);
            break;
        }
    }
    if (need25[0] || (nh == 2 && need25[1]))
    {
        if (need25[0] && nh == 2 && need25[1] && fcr[0] == fcr[1])
        {
            emit_force25_2(g, fcr[0], 0xFFFFFFFFu);
            fcr[0] = fcr[1] = 5;
        }
        else if (need25[0] && nh == 2 && need25[1])
        {
            emit_force25_2(g, fcr[0], fcr[1]);
            fcr[0] = 5;
            fcr[1] = 10;
        }
        else if (need25[0])
        {
            emit_force25_2(g, fcr[0], 0xFFFFFFFFu);
            fcr[0] = 5;
        }
        else
        {
            emit_force25_2(g, fcr[1], 0xFFFFFFFFu);
            fcr[1] = 5;
        }
    }
    {
        int ni = (g->fpscrMode & 0x04) && g->j->niFlush;
        if (!ni)
        {
            if (!paired && single) dst[0] = dst[1] = FC_FIRST + fc_slot_both(g, d);
            else
            {
                dst[0] = FC_FIRST + fc_slot(g, 2 * d, 0);
                dst[1] = paired ? FC_FIRST + fc_slot(g, 2 * d + 1, 0) : 0;
            }
            direct = !(paired && (fa[0] == dst[1] || fb[0] == dst[1] || fcr[0] == dst[1]));
        }
    }
    for (h = nh; h-- > 0;)
    {
        u32 rr[2], nr = 1, t;
        rr[0] = direct ? dst[h] : 12 + h;
        for (t = 0; t < nr; t++)
        {
        u32 r = rr[t];
        switch (xo)
        {
        case 10: case 11:
            if ((xo == 10) == (h == 0)) fp_a(c, 59, r, fa[h], fb[h], 0, 21);
            else ppc_frsp(c, r, fcr[h]);
            break;
        case 18: case 20: case 21:
            fp_a(c, hostOp, r, fa[h], fb[h], 0, xo);
            break;
        case 12: case 13: case 25:
            fp_a(c, hostOp, r, fa[h], 0, fcr[h], 25);
            break;
        default:
            fp_a(c, hostOp, r, fa[h], fb[h], fcr[h], xo == 14 || xo == 15 ? 29 : xo);
            break;
        }
        }
    }
    if ((g->fpscrMode & 0x04) && g->j->niFlush)
    {
        static const u32 AB[2] = { 3, 8 }, SUB[2] = { 4, 9 }, Z[2] = { 6, 11 };
        ppc_lfd(c, 1, (s32)(offsetof(CxJit, fpConst) + (single ? 0 : 8)), JR_JIT);
        ppc_lfd(c, 2, (s32)(offsetof(CxJit, fpConst) + 16), JR_JIT);
        for (h = 0; h < nh; h++) ppc_fabs(c, AB[h], 12 + h);
        for (h = 0; h < nh; h++) ppc_fsub(c, SUB[h], AB[h], 1);
        for (h = 0; h < nh; h++) ppc_fmul(c, Z[h], 12 + h, 2);
        for (h = 0; h < nh; h++) fp_a(c, 63, 12 + h, SUB[h], Z[h], 12 + h, 23);
        if (g_cxFprf)
        {
            ppc_lfd(c, 1, (s32)(offsetof(CxJit, fpConst) + 48), JR_JIT);
            fp_a(c, single ? 59 : 63, 0, 12, 0, 1, 25);
        }
    }
    if (direct)
    {
        g->rs.fdirty |= 1u << (dst[0] - FC_FIRST);
        set_single(g, 2 * d, 0);
        if (paired)
        {
            g->rs.fdirty |= 1u << (dst[1] - FC_FIRST);
            set_single(g, 2 * d + 1, 0);
        }
        else if (single)
        {
            g->rs.fdirty |= 1u << (dst[1] - FC_FIRST);
            set_single(g, 2 * d + 1, 0);
        }
    }
    else
    {
        if (!paired && single)
        {
            u32 k = fc_slot_both(g, d);
            ppc_fmr(c, FC_FIRST + k, 12);
            g->rs.fdirty |= 1u << k;
        }
        else
        {
            fc_set(g, 2 * d, 12);
            if (paired) fc_set(g, 2 * d + 1, 13);
        }
    }
    if (single)
    {
        set_single(g, 2 * d, 1);
        set_single(g, 2 * d + 1, 1);
    }
    set_resume(g, first);
    return 1;
}

static void fcmp_nan_stub(Gen *g, u32 op, u32 fa, u32 fb, u32 hostField)
{
    Slow *sl = &g->slow[g->nSlow - 1];
    u32 opcd = op >> 26, xo = (op >> 1) & 0x3FF;
    if (!g->j->sys->cpu.fastFpu || !g->j->fcmpC) return;
    sl->fcmpNan = 1;
    sl->fcmpA = fa;
    sl->fcmpB = fb;
    sl->fcmpOrdered = opcd == 63 ? xo == 32 : (xo == 32 || xo == 96);
    sl->fcmpField = hostField;
    sl->fcmpJoin = g->c.pos;
    g->slowWords += 32;
}

static int emit_fpscr_bits(Gen *g, u32 op)
{
    CxPpcCode *c = &g->c;
    u32 skip, p, xo = (op >> 1) & 0x3FF;
    if (!g->j->sys->cpu.fastFpu || !g->j->fpscrNative || (op & 1)) return 0;
    check_fp(g);
    check_fpscr(g);
    if (xo == 711) fc_flush(g, 2 * ((op >> 11) & 31));
    if (g_cxFprf)
    {
        ppc_put(c, (63u << 26) | (0u << 21) | (583u << 1));
        ppc_stfd(c, 0, (s32)offsetof(CxJit, fpScratch), JR_JIT);
        ppc_lwz(c, 5, (s32)offsetof(CxJit, fpScratch) + 4, JR_JIT);
    }
    ppc_mr(c, 3, JR_CPU);
    ppc_li32u(c, 4, op);
    call_c_kind(g, (const void *)cx_jit_fpscr_bits, 1);
    if (g_cxFprf && xo != 583) fprf_shadow_to_host(c);
    if (xo == 583)
    {
        fc_drop(g, 2 * ((op >> 21) & 31));
        set_single(g, 2 * ((op >> 21) & 31), 0);
    }
    ppc_cmplwi(c, 0, 3, g->fpscrMode & 0xFC);
    skip = ppc_bc_fwd(c, 12, 0, PPC_EQ);
    p = g->pending;
    g->pending = p + 1;
    exit_to(g, g->pc + 4);
    g->pending = p;
    ppc_patch_here(c, skip);
    g->fusePc = 0;
    return 1;
}

static int emit_mcrfs(Gen *g, u32 op)
{
    CxPpcCode *c = &g->c;
    u32 crfd = (op >> 23) & 7, crfs = (op >> 18) & 7;
    if (!g->j->sys->cpu.fastFpu || !g->j->fcmpC || fp_exc_enabled(g)) return 0;
    check_fp(g);
    check_fpscr(g);
    if (g_cxFprf)
    {
        ppc_put(c, (63u << 26) | (0u << 21) | (583u << 1));
        ppc_stfd(c, 0, (s32)offsetof(CxJit, fpScratch), JR_JIT);
        ppc_lwz(c, 5, (s32)offsetof(CxJit, fpScratch) + 4, JR_JIT);
    }
    ppc_mr(c, 3, JR_CPU);
    ppc_li(c, 4, (s32)crfs);
    call_c_kind(g, (const void *)cx_jit_mcrfs, 1);
    if (g->hcr && crfd == 0)
    {
        ppc_rlwinm(c, 0, 3, 24, 4, 7);
        ppc_put(c, 0x7C100120u | (0u << 21) | (0x40u << 12));
    }
    else
    {
        u32 cr = rc_reg(g, G_CR);
        ppc_rlwimi(c, cr, 3, (32 - 4 * (crfd + 1)) & 31, 4 * crfd, 4 * crfd + 3);
        rc_dirty(g, cr);
    }
    g->fusePc = 0;
    return 1;
}

static int emit_fcmp(Gen *g, u32 op, u32 half)
{
    CxPpcCode *c = &g->c;
    u32 crf = (op >> 23) & 7, a = (op >> 16) & 31, b = (op >> 11) & 31, first = g->nSlow, fa, fb, cr;
    int fpcc = !g->j->sys->cpu.fastFpu || g->j->fpccAlways;
    if (fp_exc_enabled(g)) return 0;
    check_fp(g);
    check_fpscr(g);
    fa = fc_reg(g, 2 * a + half);
    fb = fc_reg(g, 2 * b + half);
    if (g->hcr)
    {
        u32 hf = crf == 0 ? 1 : 0;
        cr = crf ? rc_reg(g, G_CR) : 0;
        ppc_fcmpu(c, hf, fa, fb);
        add_slow(g, ppc_bc_fwd(c, 12, hf, PPC_UN));
        fcmp_nan_stub(g, op, fa, fb, hf);
        if (!fpcc && !crf)
        {
            set_resume(g, first);
            return 1;
        }
        ppc_put(c, 0x7C000026u | (0u << 21) | (1u << 20) | ((0x80u >> hf) << 12));
        if (hf) ppc_rlwinm(c, 0, 0, 4, 0, 3);
        if (crf)
        {
            ppc_rlwimi(c, cr, 0, (32 - crf * 4) & 31, crf * 4, crf * 4 + 3);
            rc_dirty(g, cr);
        }
    }
    else
    {
    cr = rc_reg(g, G_CR);
    ppc_fcmpu(c, 1, fa, fb);
    add_slow(g, ppc_bc_fwd(c, 12, 1, PPC_UN));
    fcmp_nan_stub(g, op, fa, fb, 1);
    ppc_put(c, 0x7C000026u | (0u << 21) | (1u << 20) | (0x40u << 12));
    ppc_rlwinm(c, 0, 0, 4, 0, 3);
    ppc_rlwimi(c, cr, 0, (32 - crf * 4) & 31, crf * 4, crf * 4 + 3);
    rc_dirty(g, cr);
    }
    if (fpcc)
    {
        ppc_lwz(c, 5, (s32)offsetof(CxGekko, fpscr), JR_CPU);
        ppc_rlwimi(c, 5, 0, 16, 16, 19);
        ppc_stw(c, 5, (s32)offsetof(CxGekko, fpscr), JR_CPU);
    }
    set_resume(g, first);
    return 1;
}

static int emit_estimate(Gen *g, u32 op)
{
    CxPpcCode *c = &g->c;
    u32 opcd = op >> 26, d = (op >> 21) & 31, b = (op >> 11) & 31, xo = (op >> 1) & 31, first = g->nSlow;
    const s32 scr = (s32)offsetof(CxJit, fpScratch);
    int paired = opcd == 4, root = xo == 26, both = paired || !root;
    if (!g->j->sys->cpu.fastFpu || fp_exc_enabled(g) || (op & 1)) return 0;
    check_fp(g);
    check_fpscr(g);
    if (!paired && !g->j->estMemory)
    {
        u32 toC[6], nC = 0, done = 0, k;
        if (g->j->estNative)
        {
            const s32 tab = (s32)offsetof(CxJit, estTab) + (root ? 0 : 256);
            g->fifoLive = 0;
            ppc_stfd(c, fc_reg(g, 2 * b), scr, JR_JIT);
            ppc_ld(c, 6, scr, JR_JIT);
            ppc_rldicl(c, 7, 6, 12, 53);
            if (root)
            {
                ppc_cmpdi(c, 0, 6, 0);
                toC[nC++] = ppc_bc_fwd(c, 12, 0, PPC_LT);
            }
            ppc_cmpwi(c, 0, 7, 0);
            toC[nC++] = ppc_bc_fwd(c, 12, 0, PPC_EQ);
            ppc_cmpwi(c, 0, 7, root ? 0x7FF : 895);
            toC[nC++] = ppc_bc_fwd(c, 12, 0, root ? PPC_EQ : PPC_LT);
            if (root)
            {
                ppc_li(c, 8, 0xBFC);
                ppc_subf(c, 8, 7, 8);
                ppc_rlwinm(c, 8, 8, 31, 1, 31);
                ppc_sldi(c, 8, 8, 52);
                ppc_rldicl(c, 11, 6, 16, 60);
                ppc_rlwimi(c, 11, 7, 4, 27, 27);
                ppc_rldicl(c, 10, 6, 27, 53);
            }
            else
            {
                ppc_cmpwi(c, 0, 7, 1149);
                toC[nC++] = ppc_bc_fwd(c, 4, 0, PPC_LT);
                ppc_cmpwi(c, 0, 7, 0x7FF);
                toC[nC++] = ppc_bc_fwd(c, 12, 0, PPC_EQ);
                ppc_subfic(c, 8, 7, 0x7FD);
                ppc_sldi(c, 8, 8, 52);
                ppc_rldicr(c, 7, 6, 0, 0);
                ppc_or(c, 8, 8, 7);
                ppc_rldicl(c, 11, 6, 17, 59);
                ppc_rldicl(c, 10, 6, 27, 54);
            }
            ppc_rlwinm(c, 11, 11, 3, 0, 28);
            ppc_addi(c, 11, 11, tab);
            ppc_lwzx(c, 6, 11, JR_JIT);
            ppc_addi(c, 11, 11, 4);
            ppc_lwzx(c, 7, 11, JR_JIT);
            ppc_mullw(c, 7, 7, 10);
            if (root)
            {
                ppc_add(c, 6, 6, 7);
                ppc_sldi(c, 6, 6, 26);
            }
            else
            {
                ppc_addi(c, 7, 7, 1);
                ppc_rlwinm(c, 7, 7, 31, 1, 31);
                ppc_subf(c, 6, 7, 6);
                ppc_sldi(c, 6, 6, 29);
            }
            ppc_or(c, 6, 6, 8);
            ppc_std(c, 6, scr, JR_JIT);
            ppc_lfd(c, 1, scr, JR_JIT);
            done = ppc_b_fwd(c);
            for (k = 0; k < nC; k++) ppc_patch_here(c, toC[k]);
        }
        ppc_fmr(c, 1, fc_reg(g, 2 * b));
        call_c_kind(g, root ? (const void *)cx_jit_est_rsqrt : (const void *)cx_jit_est_recip, 1);
        ppc_fcmpu(c, 0, 1, 1);
        add_slow(g, ppc_bc_fwd(c, 12, 0, PPC_UN));
        if (done) ppc_patch_here(c, done);
        if (g_cxFprf)
        {
            ppc_lfd(c, 0, (s32)(offsetof(CxJit, fpConst) + 48), JR_JIT);
            ppc_fmul(c, 0, 1, 0);
        }
        slow_regs(g, first, 0, 0, (1ull << (2 * b)) | (1ull << (2 * b + 1)), (1ull << (2 * d)) | (1ull << (2 * d + 1)));
        fc_set(g, 2 * d, 1);
        if (both) fc_set(g, 2 * d + 1, 1);
        set_single(g, 2 * d, !root);
        if (both) set_single(g, 2 * d + 1, 1);
        set_resume(g, first);
        return 1;
    }
    ppc_stfd(c, fc_reg(g, 2 * b), scr, JR_JIT);
    if (paired) ppc_stfd(c, fc_reg(g, 2 * b + 1), scr + 8, JR_JIT);
    ppc_mr(c, 3, JR_CPU);
    ppc_li32u(c, 4, op);
    ppc_addi(c, 5, JR_JIT, scr);
    ppc_mr(c, 6, 5);
    call_c(g, (const void *)cx_interp_estimate);
    ppc_cmpwi(c, 0, 3, 0);
    add_slow(g, ppc_bc_fwd(c, 12, 0, PPC_EQ));
    ppc_lfd(c, 12, scr, JR_JIT);
    if (both) ppc_lfd(c, 13, scr + 8, JR_JIT);
    if (g_cxFprf)
    {
        ppc_lfd(c, 0, (s32)(offsetof(CxJit, fpConst) + 48), JR_JIT);
        ppc_fmul(c, 0, 12, 0);
    }
    slow_regs(g, first, 0, 0, (1ull << (2 * b)) | (1ull << (2 * b + 1)), (1ull << (2 * d)) | (1ull << (2 * d + 1)));
    fc_set(g, 2 * d, 12);
    if (both) fc_set(g, 2 * d + 1, 13);
    set_single(g, 2 * d, !(root && !paired));
    if (both) set_single(g, 2 * d + 1, 1);
    set_resume(g, first);
    return 1;
}

static int emit_frsp(Gen *g, u32 op)
{
    CxPpcCode *c = &g->c;
    u32 d = (op >> 21) & 31, b = (op >> 11) & 31, first = g->nSlow;
    if (!g->j->sys->cpu.fastFpu || fp_exc_enabled(g)) return 0;
    check_fp(g);
    check_fpscr(g);
    ppc_frsp(c, 12, fc_reg(g, 2 * b));
    if ((g->fpscrMode & 0x04) && g->j->niFlush)
    {
        ppc_lfd(c, 1, (s32)offsetof(CxJit, fpConst), JR_JIT);
        ppc_lfd(c, 2, (s32)(offsetof(CxJit, fpConst) + 16), JR_JIT);
        ppc_fabs(c, 3, 12);
        ppc_fsub(c, 4, 3, 1);
        ppc_fmul(c, 6, 12, 2);
        fp_a(c, 63, 12, 4, 6, 12, 23);
    }
    fc_set(g, 2 * d, 12);
    fc_set(g, 2 * d + 1, 12);
    set_single(g, 2 * d, 1);
    set_single(g, 2 * d + 1, 1);
    set_resume(g, first);
    return 1;
}

static int emit_fctiw(Gen *g, u32 op, int toZero)
{
    CxPpcCode *c = &g->c;
    u32 d = (op >> 21) & 31, b = (op >> 11) & 31, first = g->nSlow, src, at;
    const s32 o = (s32)offsetof(CxJit, fpScratch);
    if (!g->j->sys->cpu.fastFpu || fp_exc_enabled(g)) return 0;
    check_fp(g);
    check_fpscr(g);
    src = fc_reg(g, 2 * b);
    ppc_put(c, (63u << 26) | (0u << 21) | (src << 11) | ((toZero ? 15u : 14u) << 1));
    ppc_addi(c, 9, JR_JIT, o + 4);
    ppc_put(c, (31u << 26) | (0u << 21) | (0u << 16) | (9u << 11) | (983u << 1));
    ppc_lwz(c, 5, o + 4, JR_JIT);
    ppc_lis(c, 7, (s32)(s16)0xFFF8);
    ppc_cmpwi(c, 0, 5, 0);
    at = ppc_bc_fwd(c, 4, 0, PPC_EQ);
    ppc_stfd(c, src, o + 8, JR_JIT);
    ppc_lwz(c, 6, o + 8, JR_JIT);
    ppc_rlwinm(c, 6, 6, 1, 31, 31);
    ppc_or(c, 7, 7, 6);
    ppc_patch_here(c, at);
    ppc_stw(c, 7, o, JR_JIT);
    ppc_lfd(c, 12, o, JR_JIT);
    fc_set(g, 2 * d, 12);
    set_resume(g, first);
    return 1;
}

static int emit_fsel(Gen *g, u32 op, int paired)
{
    CxPpcCode *c = &g->c;
    u32 d = (op >> 21) & 31, a = (op >> 16) & 31, b = (op >> 11) & 31, cc = (op >> 6) & 31, first = g->nSlow, h;
    u32 fa[2], fb[2], fcr[2];
    int sgl[2];
    if (op & 1) return 0;
    check_fp(g);
    for (h = 0; h < (paired ? 2u : 1u); h++)
    {
        fa[h] = fc_reg(g, 2 * a + h);
        fb[h] = fc_reg(g, 2 * b + h);
        fcr[h] = fc_reg(g, 2 * cc + h);
        sgl[h] = is_single(g, 2 * b + h) && is_single(g, 2 * cc + h);
    }
    for (h = 0; h < (paired ? 2u : 1u); h++) fp_a(c, 63, 12 + h, fa[h], fb[h], fcr[h], 23);
    fc_set(g, 2 * d, 12);
    set_single(g, 2 * d, sgl[0]);
    if (paired)
    {
        fc_set(g, 2 * d + 1, 13);
        set_single(g, 2 * d + 1, sgl[1]);
    }
    set_resume(g, first);
    return 1;
}

static int pc_in(const u32 *set, u32 n, u32 pc);
static int resv_open(Gen *g, u32 op)
{
    u32 a = (op >> 16) & 31, b = (op >> 11) & 31, k, wr = 0;
    for (k = 1; k <= 5 && k <= g->insn; k++)
    {
        u32 w = g->words[g->insn - k], xo = (w >> 1) & 0x3FF;
        if (g->joinsOn && (pc_in(g->joinFwd, g->nJoinFwd, g->pc - 4 * (k - 1)) || pc_in(g->joinBack, g->nJoinBack, g->pc - 4 * (k - 1)))) return 0;
        if (g->segLen[g->nSeg - 1] < k) return 0;
        if ((w >> 26) == 31 && xo == 20)
            return ((w >> 16) & 31) == a && ((w >> 11) & 31) == b && !((wr | (1u << ((w >> 21) & 31))) & ((a ? 1u << a : 0u) | (1u << b)));
        if ((w >> 26) == 31 && (xo == 266 || xo == 40)) wr |= 1u << ((w >> 21) & 31);
        else if ((w >> 26) == 31 && (xo == 28 || xo == 60 || xo == 444 || xo == 316)) wr |= 1u << ((w >> 16) & 31);
        else if ((w >> 26) == 14 || (w >> 26) == 15) wr |= 1u << ((w >> 21) & 31);
        else if ((w >> 26) == 24) wr |= 1u << ((w >> 16) & 31);
        else return 0;
    }
    return 0;
}

static int emit_native(Gen *g, u32 op)
{
    CxPpcCode *c = &g->c;
    u32 opcd = op >> 26, d = (op >> 21) & 31, a = (op >> 16) & 31, b = (op >> 11) & 31, rc = op & 1;
    s32 simm = (s32)(s16)(op & 0xFFFF);
    u32 uimm = op & 0xFFFF;
    switch (opcd)
    {
    case 14:
    case 15:
    {
        int known = a == 0 || ((g->kmask >> a) & 1);
        u32 kv = (a ? g->kval[a] : 0) + (opcd == 14 ? (u32)simm : uimm << 16);
        u32 s = a ? src_reg(g, a) : 0, dd = dst_reg(g, d);
        if (a == 0) li32_guest(g, dd, opcd == 14 ? (u32)simm : uimm << 16);
        else if (opcd == 14) ppc_addi(c, dd, s, simm);
        else ppc_addis(c, dd, s, simm);
        rc_dirty(g, dd);
        if (known)
        {
            g->kval[d] = kv;
            g->kmask |= 1u << d;
        }
        return 1;
    }
    case 24: case 25: case 26: case 27: case 28: case 29:
    {
        int kd = (g->kmask >> d) & 1;
        u32 kvd = g->kval[d];
        u32 s = src_reg(g, d), dd = dst_reg(g, a);
        if (opcd >= 28)
        {
            if (opcd == 28) ppc_li32u(c, 0, uimm);
            else ppc_li32u(c, 0, uimm << 16);
            ppc_and(c, dd, s, 0);
        }
        else
            ppc_put(c, (opcd << 26) | (s << 21) | (dd << 16) | uimm);
        rc_dirty(g, dd);
        if (opcd >= 28) update_cr0(g, dd);
        else if (opcd <= 25 && kd)
        {
            g->kval[a] = kvd | (opcd == 24 ? uimm : uimm << 16);
            g->kmask |= 1u << a;
        }
        return 1;
    }
    case 7:
    {
        u32 s = src_reg(g, a), dd = dst_reg(g, d);
        ppc_mulli(c, dd, s, simm);
        rc_dirty(g, dd);
        return 1;
    }
    case 12: case 13:
        if (g->j->dense & CX_JIT_DENSE_CARRYIN) ppc_clrldi(c, 3, src_reg(g, a), 32);
        else
        {
        ld_gpr(g, 3, a);
        ppc_clrldi(c, 3, 3, 32);
        }
        ppc_li32u(c, 4, (u32)simm);
        ppc_add(c, 5, 3, 4);
        st_gpr(g, 5, d);
        store_ca_from_sum(g, 5);
        if (opcd == 13) update_cr0(g, 5);
        return 1;
    case 8:
        if (g->j->dense & CX_JIT_DENSE_CARRYIN)
        {
            u32 sa = src_reg(g, a);
            ppc_nor(c, 3, sa, sa);
        }
        else
        {
        ld_gpr(g, 3, a);
        ppc_nor(c, 3, 3, 3);
        }
        ppc_clrldi(c, 3, 3, 32);
        ppc_li32u(c, 4, (u32)simm);
        ppc_add(c, 5, 3, 4);
        ppc_addi(c, 5, 5, 1);
        st_gpr(g, 5, d);
        store_ca_from_sum(g, 5);
        return 1;
    case 10: case 11:
        emit_compare(g, d >> 2, src_reg(g, a), 1, 0, opcd == 11 ? (u32)simm : uimm, opcd == 10);
        return 1;
    case 20: case 21: case 23:
    {
        u32 s = src_reg(g, d), sb = opcd == 23 ? src_reg(g, b) : 0;
        u32 dd = opcd == 20 ? src_reg(g, a) : dst_reg(g, a);
        if (opcd == 20) ppc_rlwimi(c, dd, s, b, (op >> 6) & 31, (op >> 1) & 31);
        else if (opcd == 21) ppc_rlwinm(c, dd, s, b, (op >> 6) & 31, (op >> 1) & 31);
        else ppc_put(c, (23u << 26) | (s << 21) | (dd << 16) | (sb << 11) | (op & 0x7FE));
        rc_dirty(g, dd);
        if (rc) update_cr0(g, dd);
        return 1;
    }
    case 32: emit_load(g, d, a, 0, uimm, 4, 0, 0); return 1;
    case 33: if (a == 0 || a == d) return 0; emit_load(g, d, a, 0, uimm, 4, 0, 1); return 1;
    case 34: emit_load(g, d, a, 0, uimm, 1, 0, 0); return 1;
    case 35: if (a == 0 || a == d) return 0; emit_load(g, d, a, 0, uimm, 1, 0, 1); return 1;
    case 40: emit_load(g, d, a, 0, uimm, 2, 0, 0); return 1;
    case 41: if (a == 0 || a == d) return 0; emit_load(g, d, a, 0, uimm, 2, 0, 1); return 1;
    case 42: emit_load(g, d, a, 0, uimm, 2, 1, 0); return 1;
    case 43: if (a == 0 || a == d) return 0; emit_load(g, d, a, 0, uimm, 2, 1, 1); return 1;
    case 36: emit_store(g, d, a, 0, uimm, 4, 0); return 1;
    case 46: emit_multiple(g, d, a, uimm, 0, 0); return 1;
    case 47: emit_multiple(g, d, a, uimm, 1, 0); return 1;
    case 37: if (a == 0) return 0; emit_store(g, d, a, 0, uimm, 4, 1); return 1;
    case 38: emit_store(g, d, a, 0, uimm, 1, 0); return 1;
    case 39: if (a == 0) return 0; emit_store(g, d, a, 0, uimm, 1, 1); return 1;
    case 44: emit_store(g, d, a, 0, uimm, 2, 0); return 1;
    case 45: if (a == 0) return 0; emit_store(g, d, a, 0, uimm, 2, 1); return 1;
    case 19:
        switch ((op >> 1) & 0x3FF)
        {
        case 150: return 1;
        case 0:
        case 257: case 129: case 289: case 225: case 33: case 449: case 417: case 193:
        {
            u32 cr;
            if (g->hcr)
            {
                u32 bd = (op >> 21) & 31, ba = (op >> 16) & 31, bb = (op >> 11) & 31, xo = (op >> 1) & 0x3FF, gx;
                if (xo == 0)
                {
                    u32 fd = (op >> 23) & 7, fs = (op >> 18) & 7;
                    if (fd == fs) return 1;
                    cr = rc_reg(g, G_CR);
                    if (fd == 0)
                    {
                        ppc_rlwinm(c, 0, cr, (4 * fs - 4) & 31, 0, 31);
                        ppc_put(c, 0x7C100120u | (0u << 21) | ((0x80u >> 1) << 12));
                        return 1;
                    }
                    if (fs == 0)
                    {
                        ppc_put(c, 0x7C100026u | (0u << 21) | ((0x80u >> 1) << 12));
                        ppc_rlwimi(c, cr, 0, (4 - 4 * fd) & 31, 4 * fd, 4 * fd + 3);
                    }
                    else
                        ppc_rlwimi(c, cr, cr, (4 * fs - 4 * fd) & 31, 4 * fd, 4 * fd + 3);
                    rc_dirty(g, cr);
                    return 1;
                }
                if (bd <= 3 && ba <= 3 && bb <= 3)
                {
                    ppc_put(c, op + (4u << 21) + (4u << 16) + (4u << 11));
                    return 1;
                }
                if (bd <= 3 || ba <= 3 || bb <= 3) return 0;
                cr = rc_reg(g, G_CR);
                if (ba == bb && ba == bd && (xo == 289 || xo == 193))
                {
                    if (xo == 289)
                    {
                        if (bd < 16) ppc_oris(c, cr, cr, 0x8000u >> bd);
                        else ppc_ori(c, cr, cr, 0x8000u >> (bd - 16));
                    }
                    else ppc_rlwinm(c, cr, cr, 0, (bd + 1) & 31, (bd + 31) & 31);
                }
                else
                {
                    switch (xo)
                    {
                    case 257: gx = 28; break;
                    case 129: gx = 60; break;
                    case 289: gx = 284; break;
                    case 225: gx = 476; break;
                    case 33: gx = 124; break;
                    case 449: gx = 444; break;
                    case 417: gx = 412; break;
                    default: gx = 316; break;
                    }
                    ppc_rlwinm(c, 5, cr, (ba + 1) & 31, 31, 31);
                    ppc_rlwinm(c, 6, cr, (bb + 1) & 31, 31, 31);
                    ppc_put(c, (31u << 26) | (5u << 21) | (5u << 16) | (6u << 11) | (gx << 1));
                    ppc_rlwimi(c, cr, 5, (31 - bd) & 31, bd, bd);
                }
                rc_dirty(g, cr);
                return 1;
            }
            cr = rc_reg(g, G_CR);
            ppc_mtcrf(c, 0xFF, cr);
            ppc_put(c, op);
            ppc_mfcr(c, cr);
            rc_dirty(g, cr);
            return 1;
        }
        }
        return 0;
    case 48: case 50: case 52: case 54:
    case 49: case 51: case 53: case 55:
    {
        static const int kinds[4] = { FPM_LFS, FPM_LFD, FPM_STFS, FPM_STFD };
        int update = opcd & 1;
        if (update && a == 0) return 0;
        emit_fp_mem(g, kinds[(opcd - 48) >> 1], d, a, 0, uimm, update, 0, 0);
        return 1;
    }
    case 56: case 57: case 60: case 61:
    {
        int update = opcd & 1;
        if (update && a == 0) return 0;
        emit_fp_mem(g, opcd < 60 ? FPM_PSQL : FPM_PSQST, d, a, 0, (u32)(((s32)(op << 20)) >> 20) & 0xFFFF, update,
                    (op >> 15) & 1, (op >> 12) & 7);
        return 1;
    }
    case 59:
        if (((op >> 1) & 31) == 24) return emit_estimate(g, op);
        return emit_fp_arith(g, op);
    case 63:
        if (((op >> 1) & 31) == 26) return emit_estimate(g, op);
        if (((op >> 1) & 31) == 23 && ((op >> 1) & 16)) return emit_fsel(g, op, 0);
        if (!(op & 1) && ((op >> 1) & 0x3FF) == 12) return emit_frsp(g, op);
        if (!(op & 1) && (((op >> 1) & 0x3FF) == 14 || ((op >> 1) & 0x3FF) == 15))
            return emit_fctiw(g, op, ((op >> 1) & 0x3FF) == 15);
        if ((op >> 1) & 16) return emit_fp_arith(g, op);
        if (((op >> 1) & 0x3FF) == 0 || ((op >> 1) & 0x3FF) == 32) return emit_fcmp(g, op, 0);
        if (((op >> 1) & 0x3FF) == 64) return emit_mcrfs(g, op);
        if (((op >> 1) & 0x3FF) == 38 || ((op >> 1) & 0x3FF) == 70 || ((op >> 1) & 0x3FF) == 134 ||
            ((op >> 1) & 0x3FF) == 583 || ((op >> 1) & 0x3FF) == 711)
            return emit_fpscr_bits(g, op);
        return emit_fp_move(g, op, 0);
    case 4:
        if (((op >> 1) & 0x3F) == 6 || ((op >> 1) & 0x3F) == 7 || ((op >> 1) & 0x3F) == 38 || ((op >> 1) & 0x3F) == 39)
        {
            int update = ((op >> 1) & 0x3F) >= 38;
            if (update && a == 0) return 0;
            emit_fp_mem(g, (op >> 1) & 1 ? FPM_PSQST : FPM_PSQL, d, a, 1, b, update, (op >> 10) & 1, (op >> 7) & 7);
            return 1;
        }
        if (((op >> 1) & 31) == 23) return emit_fsel(g, op, 1);
        if (((op >> 1) & 31) == 24 || ((op >> 1) & 31) == 26) return emit_estimate(g, op);
        if (cx_fast_fpu_op(op)) return emit_fp_arith(g, op);
        if (((op >> 1) & 0x3FF) <= 96 && !(((op >> 1) & 0x3FF) & 31))
            return emit_fcmp(g, op, ((op >> 1) & 0x3FF) >= 64);
        if (((op >> 1) & 31) != 8 && ((op >> 1) & 31) != 16) return 0;
        return emit_fp_move(g, op, 1);
    case 31:
        break;
    default:
        return 0;
    }

    switch ((op >> 1) & 0x3FF)
    {
    case 266: case 40: case 235: case 75: case 11:
    {
        u32 sa = src_reg(g, a), sb = src_reg(g, b), dd = dst_reg(g, d);
        ppc_put(c, (op & ~(0x1Fu << 21 | 0x1Fu << 16 | 0x1Fu << 11 | 1u)) | (dd << 21) | (sa << 16) | (sb << 11));
        rc_dirty(g, dd);
        if (rc) update_cr0(g, dd);
        return 1;
    }
    case 491: case 459:
    {
        u32 sa = src_reg(g, a), sb = src_reg(g, b), spec, done = 0, dd;
        int sign = ((op >> 1) & 0x3FF) == 491;
        if (sign)
        {
            ppc_extsw(c, 11, sa);
            ppc_extsw(c, 12, sb);
        }
        else
        {
            ppc_clrldi(c, 11, sa, 32);
            ppc_clrldi(c, 12, sb, 32);
        }
        ppc_cmpdi(c, 0, 12, 0);
        spec = ppc_bc_fwd(c, 12, 0, PPC_EQ);
        if (sign)
        {
            ppc_divd(c, 0, 11, 12);
            ppc_li(c, 12, 1);
            ppc_sldi(c, 12, 12, 31);
            ppc_cmpd(c, 0, 0, 12);
            done = ppc_bc_fwd(c, 4, 0, PPC_EQ);
            ppc_patch_here(c, spec);
            ppc_sradi(c, 0, 11, 63);
        }
        else
        {
            ppc_divdu(c, 0, 11, 12);
            done = ppc_b_fwd(c);
            ppc_patch_here(c, spec);
            ppc_li(c, 0, 0);
        }
        ppc_patch_here(c, done);
        dd = dst_reg(g, d);
        ppc_mr(c, dd, 0);
        rc_dirty(g, dd);
        if (rc) update_cr0(g, dd);
        return 1;
    }
    case 104:
    {
        u32 s = src_reg(g, a), dd = dst_reg(g, d);
        ppc_neg(c, dd, s);
        rc_dirty(g, dd);
        if (rc) update_cr0(g, dd);
        return 1;
    }
    case 10: case 138: case 202: case 234:
    case 8: case 136: case 200: case 232:
    {
        u32 xo = (op >> 1) & 0x3FF;
        int sub = xo == 8 || xo == 136 || xo == 200 || xo == 232;
        int direct = (g->j->dense & CX_JIT_DENSE_CARRYIN) != 0;
        if (direct)
        {
            u32 sa = src_reg(g, a);
            if (sub)
            {
                ppc_nor(c, 3, sa, sa);
                ppc_clrldi(c, 3, 3, 32);
            }
            else
                ppc_clrldi(c, 3, sa, 32);
        }
        else
        {
        ld_gpr(g, 3, a);
        if (sub) ppc_nor(c, 3, 3, 3);
        ppc_clrldi(c, 3, 3, 32);
        }
        if (xo == 10 || xo == 138 || xo == 8 || xo == 136)
        {
            if (direct) ppc_clrldi(c, 4, src_reg(g, b), 32);
            else
            {
            ld_gpr(g, 4, b);
            ppc_clrldi(c, 4, 4, 32);
            }
        }
        else if (xo == 234 || xo == 232)
        {
            ppc_li(c, 4, -1);
            ppc_clrldi(c, 4, 4, 32);
        }
        else
            ppc_li(c, 4, 0);
        ppc_add(c, 5, 3, 4);
        if (xo == 8) ppc_addi(c, 5, 5, 1);
        else if (xo != 10)
        {
            load_ca(g, 7);
            ppc_add(c, 5, 5, 7);
        }
        st_gpr(g, 5, d);
        store_ca_from_sum(g, 5);
        if (rc) update_cr0(g, 5);
        return 1;
    }
    case 28: case 60: case 124: case 444: case 412: case 476: case 284: case 316:
    case 24: case 536:
    {
        u32 s = src_reg(g, d), sb = src_reg(g, b), dd = dst_reg(g, a);
        ppc_put(c, (op & ~(0x1Fu << 21 | 0x1Fu << 16 | 0x1Fu << 11 | 1u)) | (s << 21) | (dd << 16) | (sb << 11));
        rc_dirty(g, dd);
        if (rc) update_cr0(g, dd);
        return 1;
    }
    case 954: case 922: case 26:
    {
        u32 s = src_reg(g, d), dd = dst_reg(g, a);
        ppc_put(c, (op & ~(0x1Fu << 21 | 0x1Fu << 16 | 1u)) | (s << 21) | (dd << 16));
        rc_dirty(g, dd);
        if (rc) update_cr0(g, dd);
        return 1;
    }
    case 824:
    {
        u32 sh = b, s = src_reg(g, d), dd, x;
        if (g->caDead[g->insn])
        {
            dd = dst_reg(g, a);
            ppc_srawi(c, dd, s, sh);
            rc_dirty(g, dd);
            if (rc) update_cr0(g, dd);
            return 1;
        }
        if (sh)
        {
            ppc_rlwinm(c, 0, s, 0, 32 - sh, 31);
            ppc_put(c, (31u << 26) | (0u << 21) | (0u << 16) | (26u << 1));
            ppc_rlwinm(c, 0, 0, 27, 31, 31);
            ppc_xori(c, 0, 0, 1);
            ppc_rlwinm(c, 6, s, 1, 31, 31);
            ppc_and(c, 6, 6, 0);
        }
        else
            ppc_li(c, 6, 0);
        dd = dst_reg(g, a);
        ppc_srawi(c, dd, s, sh);
        rc_dirty(g, dd);
        x = rc_reg(g, G_XER);
        ppc_rlwimi(c, x, 6, 29, 2, 2);
        rc_dirty(g, x);
        if (rc) update_cr0(g, dd);
        return 1;
    }
    case 792:
        ld_gpr(g, 3, d);
        if (((op >> 1) & 0x3FF) == 792)
        {
            ld_gpr(g, 4, b);
            ppc_sraw(c, 5, 3, 4);
        }
        else
            ppc_srawi(c, 5, 3, b);
        st_gpr(g, 5, a);
        if (!g->caDead[g->insn]) store_ca_from_host(g);
        if (rc) update_cr0(g, 5);
        return 1;
    case 0: case 32:
    {
        u32 sa = src_reg(g, a), sb = src_reg(g, b);
        emit_compare(g, d >> 2, sa, 0, sb, 0, ((op >> 1) & 0x3FF) == 32);
        return 1;
    }
    case 339:
    case 467:
    {
        u32 spr = ((op >> 16) & 31) | (((op >> 11) & 31) << 5);
        s32 off = spr == 8 ? OFF_LR : spr == 9 ? OFF_CTR : spr == 1 ? OFF_XER : -1;
        if (((op >> 1) & 0x3FF) == 339 && (spr == CX_SPR_TBL || spr == CX_SPR_TBU)) goto tb;
        if (off < 0 && ((op >> 1) & 0x3FF) == 339 && spr != CX_SPR_DEC && spr != CX_SPR_TBL && spr != CX_SPR_TBU &&
            spr != CX_SPR_UPMC1 && spr != CX_SPR_UPMC2 && spr != CX_SPR_UPMC3 && spr != CX_SPR_UPMC4 &&
            spr != CX_SPR_IABR && spr != CX_SPR_WPAR)
        {
            u32 first = g->nSlow;
            ppc_lwz(c, 4, (s32)offsetof(CxGekko, msr), JR_CPU);
            test_mask(c, 4, 4, CX_MSR_PR);
            add_slow(g, ppc_bc_fwd(c, 4, 0, PPC_EQ));
            ppc_lwz(c, 3, (s32)(offsetof(CxGekko, spr) + 4 * spr), JR_CPU);
            st_gpr(g, 3, d);
            set_resume(g, first);
            return 1;
        }
        if (((op >> 1) & 0x3FF) == 467 && spr >= CX_SPR_GQR0 && spr < CX_SPR_GQR0 + 8)
        {
            u32 first = g->nSlow, v = src_reg(g, d);
            ppc_lwz(c, 4, (s32)offsetof(CxGekko, msr), JR_CPU);
            test_mask(c, 4, 4, CX_MSR_PR);
            add_slow(g, ppc_bc_fwd(c, 4, 0, PPC_EQ));
            ppc_stw(c, v, (s32)(offsetof(CxGekko, spr) + 4 * spr), JR_CPU);
            set_resume(g, first);
            g->stopAfter = 1;
            return 1;
        }
        if (((op >> 1) & 0x3FF) == 467 && spr == CX_SPR_DMAL && g->j->dmalNative)
        {
            u32 first = g->nSlow, v = src_reg(g, d);
            ppc_lwz(c, 4, (s32)offsetof(CxGekko, msr), JR_CPU);
            test_mask(c, 4, 4, CX_MSR_PR);
            add_slow(g, ppc_bc_fwd(c, 4, 0, PPC_EQ));
            ppc_mr(c, 4, v);
            ppc_mr(c, 3, JR_CPU);
            call_c(g, (const void *)cx_jit_mtspr_dmal);
            set_resume(g, first);
            g->stopAfter = 1;
            return 1;
        }
        if (((op >> 1) & 0x3FF) == 467 && off < 0 && spr != CX_SPR_DEC && spr != CX_SPR_TBL_W && spr != CX_SPR_TBU_W &&
            spr != CX_SPR_PVR && spr != CX_SPR_TBL && spr != CX_SPR_TBU && spr != CX_SPR_HID1 && spr != CX_SPR_HID2 &&
            spr != CX_SPR_DMAL && spr != CX_SPR_SDR1 && !(spr >= CX_SPR_IBAT0U && spr < CX_SPR_IBAT0U + 16) &&
            !(spr >= CX_SPR_GQR0 && spr < CX_SPR_GQR0 + 8) && spr != CX_SPR_WPAR)
        {
            u32 first = g->nSlow, v = src_reg(g, d);
            ppc_lwz(c, 4, (s32)offsetof(CxGekko, msr), JR_CPU);
            test_mask(c, 4, 4, CX_MSR_PR);
            add_slow(g, ppc_bc_fwd(c, 4, 0, PPC_EQ));
            if (spr == CX_SPR_HID0)
            {
                test_mask(c, 4, v, 1u << 11);
                add_slow(g, ppc_bc_fwd(c, 4, 0, PPC_EQ));
            }
            ppc_stw(c, v, (s32)(offsetof(CxGekko, spr) + 4 * spr), JR_CPU);
            slow_regs(g, first, gbit(d), 0, 0, 0);
            set_resume(g, first);
            return 1;
        }
        if (spr == 1 && ((op >> 1) & 0x3FF) == 467)
        {
            u32 first = g->nSlow, v = src_reg(g, d), x;
            if (g->hcr)
            {
                test_mask(c, 4, v, 0x80000000u);
                add_slow(g, ppc_bc_fwd(c, 4, 0, PPC_EQ));
            }
            x = dst_reg(g, G_XER);
            ppc_li32u(c, 5, 0xE000FF7Fu);
            ppc_and(c, x, v, 5);
            rc_dirty(g, x);
            slow_regs(g, first, gbit(d), gbit(G_XER), 0, 0);
            set_resume(g, first);
            return 1;
        }
        if (off < 0) return 0;
        (void)off;
        if ((g->j->dense & CX_JIT_DENSE_SPRMOVE) && spr != 1)
        {
            int from = ((op >> 1) & 0x3FF) == 339;
            u32 gs = from ? (spr == 8 ? G_LR : G_CTR) : d, gd = from ? d : (spr == 8 ? G_LR : G_CTR);
            u32 rs = src_reg(g, gs), rd = dst_reg(g, gd);
            ppc_mr(c, rd, rs);
            rc_dirty(g, rd);
            if (!from && spr == 8) g->lrKnown = 0;
            return 1;
        }
        if (((op >> 1) & 0x3FF) == 339)
        {
            ld_gpr(g, 3, spr == 1 ? G_XER : spr == 8 ? G_LR : G_CTR);
            st_gpr(g, 3, d);
        }
        else
        {
            ld_gpr(g, 3, d);
            st_gpr(g, 3, spr == 8 ? G_LR : G_CTR);
            if (spr == 8) g->lrKnown = 0;
        }
        return 1;
    }
    case 512:
    {
        u32 fd = (op >> 23) & 7, x;
        if (!(g->j->dense & CX_JIT_DENSE_MCRXR) || (op & 0x007FF801u)) return 0;
        x = rc_reg(g, G_XER);
        if (g->hcr && fd == 0)
        {
            ppc_rlwinm(c, 0, x, 28, 0, 31);
            ppc_put(c, 0x7C100120u | (0u << 21) | (0x40u << 12));
        }
        else
        {
            u32 cr = rc_reg(g, G_CR);
            ppc_rlwimi(c, cr, x, (32 - 4 * fd) & 31, 4 * fd, 4 * fd + 3);
            rc_dirty(g, cr);
        }
        ppc_rlwinm(c, x, x, 0, 4, 31);
        rc_dirty(g, x);
        return 1;
    }
    case 19:
        ld_gpr(g, 3, G_CR);
        if (g->hcr)
        {
            ppc_put(c, 0x7C000026u | (0u << 21) | (1u << 20) | (0x40u << 12));
            ppc_rlwinm(c, 0, 0, 4, 0, 3);
            ppc_rlwimi(c, 3, 0, 0, 0, 3);
        }
        st_gpr(g, 3, d);
        return 1;
    case 144:
    {
        u32 crm = (op >> 12) & 0xFF, m = 0, k;
        for (k = 0; k < 8; k++)
            if (crm & (1u << k)) m |= 0xFu << (k * 4);
        u32 cr;
        ld_gpr(g, 3, d);
        ppc_li32u(c, 5, m);
        ppc_and(c, 3, 3, 5);
        cr = rc_reg(g, G_CR);
        ppc_andc(c, cr, cr, 5);
        ppc_or(c, cr, cr, 3);
        rc_dirty(g, cr);
        if (g->hcr && (crm & 0x80))
        {
            ppc_rlwinm(c, 0, 3, 28, 0, 31);
            ppc_put(c, 0x7C100120u | (0u << 21) | (0x40u << 12));
        }
        return 1;
    }
    case 597: case 725:
    {
        u32 nb = b ? b : 32, last = d + (nb + 3) / 4 - 1;
        int st = ((op >> 1) & 0x3FF) == 725;
        if (!g->j->strNative || last > 31 || (!st && a != 0 && a >= d && a <= last)) return 0;
        emit_multiple(g, d, a, 0, st, nb);
        return 1;
    }
    case 20:
    {
        u32 rb;
        if (!g->j->resvNative) return 0;
        rb = src_reg(g, b);
        if (a) ppc_add(c, 11, src_reg(g, a), rb);
        else ppc_mr(c, 11, rb);
        ppc_li(c, 12, 1);
        ppc_stw(c, 11, (s32)offsetof(CxGekko, reserveAddr), JR_CPU);
        ppc_stw(c, 12, (s32)offsetof(CxGekko, reserve), JR_CPU);
        emit_load(g, d, a, 1, b, 4, 0, 0);
        return 1;
    }
    case 150:
        if (!(op & 1) || !g->j->resvNative || !resv_open(g, op)) return 0;
        emit_store(g, d, a, 1, b, 4, 0);
        ppc_li(c, 5, 0);
        ppc_stw(c, 5, (s32)offsetof(CxGekko, reserve), JR_CPU);
        update_cr0(g, 5);
        return 1;
    case 534: case 790:
    {
        u32 s;
        if (!g->j->brxNative) return 0;
        emit_load(g, d, a, 1, b, ((op >> 1) & 0x3FF) == 534 ? 4 : 2, 0, 0);
        s = src_reg(g, d);
        if (((op >> 1) & 0x3FF) == 534)
        {
            ppc_rlwinm(c, 0, s, 8, 0, 31);
            ppc_rlwimi(c, 0, s, 24, 0, 7);
            ppc_rlwimi(c, 0, s, 24, 16, 23);
        }
        else
        {
            ppc_rlwinm(c, 0, s, 8, 16, 23);
            ppc_rlwimi(c, 0, s, 24, 24, 31);
        }
        st_gpr(g, 0, d);
        return 1;
    }
    case 23: emit_load(g, d, a, 1, b, 4, 0, 0); return 1;
    case 55: if (a == 0 || a == d) return 0; emit_load(g, d, a, 1, b, 4, 0, 1); return 1;
    case 87: emit_load(g, d, a, 1, b, 1, 0, 0); return 1;
    case 119: if (a == 0 || a == d) return 0; emit_load(g, d, a, 1, b, 1, 0, 1); return 1;
    case 279: emit_load(g, d, a, 1, b, 2, 0, 0); return 1;
    case 311: if (a == 0 || a == d) return 0; emit_load(g, d, a, 1, b, 2, 0, 1); return 1;
    case 343: emit_load(g, d, a, 1, b, 2, 1, 0); return 1;
    case 375: if (a == 0 || a == d) return 0; emit_load(g, d, a, 1, b, 2, 1, 1); return 1;
    case 151: emit_store(g, d, a, 1, b, 4, 0); return 1;
    case 183: if (a == 0) return 0; emit_store(g, d, a, 1, b, 4, 1); return 1;
    case 215: emit_store(g, d, a, 1, b, 1, 0); return 1;
    case 247: if (a == 0) return 0; emit_store(g, d, a, 1, b, 1, 1); return 1;
    case 407: emit_store(g, d, a, 1, b, 2, 0); return 1;
    case 439: if (a == 0) return 0; emit_store(g, d, a, 1, b, 2, 1); return 1;
    case 54: case 86:
    {
        u32 first = g->nSlow, at, at2;
        if (!g_cxGpuFlush) return 1;
        if (a == 0) ld_gpr(g, 3, b);
        else
        {
            ld_gpr(g, 3, a);
            ld_gpr(g, 4, b);
            ppc_add(c, 3, 3, 4);
        }
        ppc_rlwinm(c, 3, 3, 0, 0, 26);
        at = fast_translate(g, 0, &at2, 1);
        add_slow(g, at);
        add_slow(g, at2);
        ppc_add(c, 4, 4, JR_RAM);
        ppc_put(c, 0x7C00006Cu | (4u << 11));
        slow_regs(g, first, gbit(a) | gbit(b), 0, 0, 0);
        set_resume(g, first);
        return 1;
    }
    case 598: case 854: case 278: case 246:
        return 1;
    case 982: return 0;
    case 535: case 599: case 663: case 727:
    case 567: case 631: case 695: case 759:
    {
        static const int kinds[4] = { FPM_LFS, FPM_LFD, FPM_STFS, FPM_STFD };
        u32 xo = (op >> 1) & 0x3FF;
        int update = ((xo - 535) >> 5) & 1;
        if (update && a == 0) return 0;
        emit_fp_mem(g, kinds[(xo - 535) >> 6], d, a, 1, b, update, 0, 0);
        return 1;
    }
    case 983:
        emit_fp_mem(g, FPM_STFIW, d, a, 1, b, 0, 0, 0);
        return 1;
    case 146:
    {
        u32 first = g->nSlow, ok;
        if (g->j->eeHook) return 0;
        ld_gpr(g, 3, d);
        ppc_lwz(c, 4, (s32)offsetof(CxGekko, msr), JR_CPU);
        test_mask(c, 5, 4, CX_MSR_PR);
        add_slow(g, ppc_bc_fwd(c, 4, 0, PPC_EQ));
        ppc_xor(c, 5, 3, 4);
        ppc_rlwinm(c, 5, 5, 0, 17, 15);
        ppc_rlwinm(c, 5, 5, 0, 31, 29);
        if (!g->j->fpCtx) ppc_rlwinm(c, 5, 5, 0, 19, 17);
        ppc_cmpwi(c, 0, 5, 0);
        add_slow(g, ppc_bc_fwd(c, 4, 0, PPC_EQ));
        test_mask(c, 5, 3, CX_MSR_EE);
        ok = ppc_bc_fwd(c, 12, 0, PPC_EQ);
        ppc_lwz(c, 6, (s32)offsetof(CxGekko, exceptions), JR_CPU);
        ppc_cmpwi(c, 0, 6, 0);
        add_slow(g, ppc_bc_fwd(c, 4, 0, PPC_EQ));
        ppc_patch_here(c, ok);
        ppc_stw(c, 3, (s32)offsetof(CxGekko, msr), JR_CPU);
        set_resume(g, first);
        g->fpOk = 0;
        return 1;
    }
    case 371:
    tb:
    {
        u32 spr = ((op >> 16) & 31) | (((op >> 11) & 31) << 5);
        if (spr != CX_SPR_TBL && spr != CX_SPR_TBU) return 0;
        if (s_down)
        {
            ppc_ld(c, 3, OFF_NEXT, JR_CPU);
            ppc_subf(c, 3, JR_CYC, 3);
            ppc_addi(c, 3, 3, (s32)g->pending);
        }
        else
        ppc_addi(c, 3, JR_CYC, (s32)g->pending);
        ppc_ld(c, 4, (s32)offsetof(CxGekko, tbCycle), JR_CPU);
        ppc_subf(c, 3, 4, 3);
        ppc_mulli(c, 3, 3, 100);
        ppc_ld(c, 5, (s32)offsetof(CxJit, tbDiv), JR_JIT);
        ppc_divdu(c, 3, 3, 5);
        ppc_ld(c, 4, (s32)offsetof(CxGekko, tbBase), JR_CPU);
        ppc_add(c, 3, 3, 4);
        if (spr == CX_SPR_TBU) ppc_srdi(c, 3, 3, 32);
        st_gpr(g, 3, d);
        return 1;
    }
    case 1014:
    {
        u32 first = g->nSlow, at, at2;
        cx_gekko_ic_keep(&g->j->sys->cpu, g->pc);
        ppc_lwz(c, 5, (s32)(offsetof(CxGekko, spr) + 4 * CX_SPR_HID0), JR_CPU);
        test_mask(c, 5, 5, CX_HID0_DCE);
        add_slow(g, ppc_bc_fwd(c, 12, 0, PPC_EQ));
        if (a == 0) ld_gpr(g, 3, b);
        else
        {
            ld_gpr(g, 3, a);
            ld_gpr(g, 4, b);
            ppc_add(c, 3, 3, 4);
        }
        ppc_rlwinm(c, 3, 3, 0, 0, 26);
        at = fast_translate(g, 1, &at2, 1);
        add_slow(g, at);
        add_slow(g, at2);
        ppc_add(c, 4, 4, JR_RAM);
        ppc_li(c, 0, 0);
        ppc_std(c, 0, 0, 4);
        ppc_std(c, 0, 8, 4);
        ppc_std(c, 0, 16, 4);
        ppc_std(c, 0, 24, 4);
        card_mark(g, 3, 0);
        slow_regs(g, first, gbit(a) | gbit(b), 0, 0, 0);
        set_resume(g, first);
        return 1;
    }
    case 470:
    case 83:
    {
        u32 first = g->nSlow;
        ppc_lwz(c, 3, (s32)offsetof(CxGekko, msr), JR_CPU);
        test_mask(c, 4, 3, CX_MSR_PR);
        add_slow(g, ppc_bc_fwd(c, 4, 0, PPC_EQ));
        if (((op >> 1) & 0x3FF) == 83) st_gpr(g, 3, d);
        set_resume(g, first);
        return 1;
    }
    }
    return 0;
}

static int is_block_end(u32 op)
{
    u32 opcd = op >> 26;
    if (opcd == 16 || opcd == 18 || opcd == 17) return 1;
    if (opcd == 19)
    {
        u32 xo = (op >> 1) & 0x3FF;
        return xo == 16 || xo == 528 || xo == 50;
    }
    return 0;
}

enum { FOLLOW_CALL, FOLLOW_RETURN };
static int is_block_end(u32 op);
static int can_follow(Gen *g, u32 target, int kind)
{
    CxGekko *cpu = &g->j->sys->cpu;
    u32 ph, k;
    g->followJoin = 0;
    if (g->j->noChain || g->j->noFollow || g->nSeg >= CX_JIT_MAX_SEG) return 0;
    if (g->insn + 8 >= CX_JIT_MAX_INSNS || (target & 3) || target == g->blockPc) return 0;
    if (g_cxCore2On && cx_core2_hook_kind(g->j, target)) return 0;
    if (g_cxSplitOn && cx_split_hook_kind(g->j, target)) return 0;
    if (g_cxDrawSpan[0] && (target == g_cxDrawSpan[0] || target == g_cxDrawSpan[3])) return 0;
    if (cx_gekko_translate(cpu, target, 0, 0, &ph) || !cx_jit_code_ram(ph)) return 0;
    for (k = 0; k < g->nSeg; k++)
        if (ph >= g->segPhys[k] && ph < g->segPhys[k] + g->segLen[k] * 4 + (g->exactRet && k + 1 < g->nSeg ? 0 : 4)) return 0;
    if (kind == FOLLOW_CALL)
    {
        const u8 *ram = g->j->sys->bus.ram;
        u32 nt = 0, i;
        for (k = 0; k < g->j->leafMax; k++)
        {
            u32 op, xo;
            if (((ph + 4 * k) & 0xFFF) == 0 && k) return 0;
            op = cx_load_be32(ram + ph + 4 * k);
            xo = (op >> 1) & 0x3FF;
            if (op == 0x4E800020u) break;
            if (is_block_end(op))
            {
                u32 bo = (op >> 21) & 31;
                s32 disp;
                if (!g->leafOk || (op & 3) || nt >= 8) return 0;
                if ((op >> 26) == 16 && (bo & 4) && !(bo & 16)) disp = (s32)(s16)(op & 0xFFFC);
                else if ((op >> 26) == 18) disp = (((s32)(op << 6)) >> 6) & ~3;
                else return 0;
                if (disp <= 4) return 0;
                g->followJoinT[nt++] = target + 4 * k + (u32)disp;
                continue;
            }
            if ((op >> 26) == 31 && (xo == 467 || xo == 339) && ((op >> 16) & 31) == 8) return 0;
        }
        if (k == g->j->leafMax) return 0;
        for (i = 0; i < nt; i++)
            if (g->followJoinT[i] > target + 4 * k) return 0;
        g->nFollowJoinT = nt;
        g->followJoin = nt != 0;
    }
    g->followPc = target;
    g->followPhys = ph;
    return 1;
}

static int loop_back(Gen *g)
{
    CxPpcCode *c = &g->c;
    u32 k;
    if (g->loopMode == 1)
    {
        if (g->nLinkRec * 2 + 8 > sizeof(g->linkRec) / sizeof(g->linkRec[0]) ||
            g->nExits * 2 + 8 > sizeof(g->exits) / sizeof(g->exits[0]) || g->nSlow * 2 + SLOW_PER_INSN > MAX_SLOW ||
            (c->pos + g->slowWords) * 2 + INSN_WORDS > BLOCK_WORDS || g->nTail || g->nPoly)
        {
            g->loopMode = 0;
            return 0;
        }
        g->loopS = g->rs;
        g->loopFpOk = g->fpOk;
        g->loopFpscrOk = g->fpscrOk;
        g->loopLsqeOk = g->lsqeOk;
        g->loopGqrOk = g->gqrOk;
        add_cycles(g, (s32)g->pending);
        g->loopJumps[g->nLoopJumps++] = c->pos;
        ppc_put(c, 0x48000000u);
        g->loopMode = 3;
        return 1;
    }
    if (g->loopMode != 2 || g->nLoopJumps >= sizeof(g->loopJumps) / sizeof(g->loopJumps[0])) return 0;
    for (k = 0; k < RC_COUNT; k++)
        if (g->loopS.guest[k] >= 0 && g->rs.guest[k] != g->loopS.guest[k]) break;
    if (k < RC_COUNT) return 0;
    for (k = 0; k < FC_COUNT; k++)
        if (g->loopS.fguest[k] >= 0 && g->rs.fguest[k] != g->loopS.fguest[k]) break;
    if (k < FC_COUNT) return 0;
    if ((g->loopFpOk && !g->fpOk) || (g->loopFpscrOk && !g->fpscrOk) || (g->loopLsqeOk && !g->lsqeOk) ||
        (g->loopGqrOk & ~g->gqrOk))
        return 0;
    for (k = 0; k < RC_COUNT; k++)
        if (((g->rs.dirty >> k) & 1) && !((g->loopS.dirty >> k) & 1) && !pinned(g, k))
            ppc_stw(c, RC_FIRST + k, rc_off(g->rs.guest[k]), JR_CPU);
    for (k = 0; k < FC_COUNT; k++)
        if (((g->rs.fdirty >> k) & 1) && !((g->loopS.fdirty >> k) & 1) && !fpinned(g, k))
            fc_store(c, FC_FIRST + k, g->rs.fguest[k], 0);
    add_cycles(g, (s32)g->pending);
    {
        s32 off = (s32)(g->loopHead - c->pos) * 4;
        ppc_put(c, 0x48000000u | ((u32)off & 0x03FFFFFCu));
    }
    g->j->stats.loopsClosed++;
    return 1;
}

static int emit_rfi(Gen *g)
{
    CxPpcCode *c = &g->c;
    u32 first = g->nSlow, ok;
    ppc_lwz(c, 4, (s32)offsetof(CxGekko, msr), JR_CPU);
    test_mask(c, 5, 4, CX_MSR_PR);
    add_slow(g, ppc_bc_fwd(c, 4, 0, PPC_EQ));
    ppc_lwz(c, 5, (s32)(offsetof(CxGekko, spr) + 4 * CX_SPR_SRR1), JR_CPU);
    ppc_li32u(c, 6, 0x87C0FFFFu);
    ppc_and(c, 5, 5, 6);
    ppc_andc(c, 4, 4, 6);
    ppc_or(c, 4, 4, 5);
    ppc_rlwinm(c, 4, 4, 0, 14, 12);
    test_mask(c, 5, 4, CX_MSR_EE);
    ok = ppc_bc_fwd(c, 12, 0, PPC_EQ);
    ppc_lwz(c, 6, (s32)offsetof(CxGekko, exceptions), JR_CPU);
    ppc_cmpwi(c, 0, 6, 0);
    add_slow(g, ppc_bc_fwd(c, 4, 0, PPC_EQ));
    ppc_patch_here(c, ok);
    ppc_stw(c, 4, (s32)offsetof(CxGekko, msr), JR_CPU);
    ppc_lwz(c, 3, (s32)(offsetof(CxGekko, spr) + 4 * CX_SPR_SRR0), JR_CPU);
    ppc_rlwinm(c, 3, 3, 0, 0, 29);
    set_resume(g, first);
    g->pending++;
    rc_store_dirty(g, &g->rs);
    add_cycles(g, (s32)g->pending);
    ppc_stw(c, 3, OFF_PC, JR_CPU);
    exit_branch(g, ppc_b_fwd(c) | EXIT_R3);
    return 1;
}

static int prof_hot(Gen *g, u32 to)
{
    CxJit *j = g->j;
    u32 tot;
    if (!j->prof || !j->traceFollow || !g->profFrom || g->loopMode) return 0;
    tot = cx_jit_prof_total(j, g->profFrom);
    if (tot < j->traceMin) return 0;
    return (u64)cx_jit_prof_count(j, g->profFrom, to) * 100u >= (u64)tot * j->tracePct;
}

static int prof_cold(Gen *g, u32 to)
{
    CxJit *j = g->j;
    u32 tot;
    if (!j->prof || !j->coldTailPct || !g->profFrom || g->loopMode) return 0;
    tot = cx_jit_prof_total(j, g->profFrom);
    if (tot < j->traceMin) return 0;
    return (u64)cx_jit_prof_count(j, g->profFrom, to) * 100u <= (u64)tot * j->coldTailPct;
}

static void add_tail_exit(Gen *g, u32 at, u32 target, int indirect)
{
    Gen::TailExit *t = &g->tail[g->nTail++];
    u32 words = indirect ? 12 : 3, i;
    t->at = at;
    t->pending = g->pending;
    t->target = target;
    t->indirect = indirect;
    t->rs = g->rs;
    for (i = 0; i < RC_COUNT; i++)
        if ((g->rs.dirty >> i) & 1) words++;
    for (i = 0; i < FC_COUNT; i++)
        if ((g->rs.fdirty >> i) & 1) words += 2;
    g->slowWords += words;
}

static int pc_in(const u32 *set, u32 n, u32 pc)
{
    u32 k;
    for (k = 0; k < n; k++)
        if (set[k] == pc) return 1;
    return 0;
}

static struct BackKnow
{
    u32 pc;
    u64 single;
    int fpOk, fpscrOk, lsqeOk;
    u32 gqrOk;
} s_backKnow[8];
static u32 s_nBackKnow;
static int s_backBad, s_backOff;

static BackKnow *back_find(u32 pc)
{
    u32 k;
    for (k = 0; k < s_nBackKnow; k++)
        if (s_backKnow[k].pc == pc) return &s_backKnow[k];
    return NULL;
}

static void back_hint(Gen *g, u32 target)
{
    BackKnow *bk = back_find(target);
    if (!bk)
    {
        if (s_nBackKnow >= sizeof(s_backKnow) / sizeof(s_backKnow[0])) return;
        bk = &s_backKnow[s_nBackKnow++];
        bk->pc = target;
        bk->single = g->single;
        bk->fpOk = g->fpOk;
        bk->fpscrOk = g->fpscrOk;
        bk->lsqeOk = g->lsqeOk;
        bk->gqrOk = g->gqrOk;
        return;
    }
    bk->single &= g->single;
    bk->fpOk &= g->fpOk;
    bk->fpscrOk &= g->fpscrOk;
    bk->lsqeOk &= g->lsqeOk;
    bk->gqrOk &= g->gqrOk;
}

static void join_add(Gen *g, u32 at, u32 target, int backward)
{
    Gen::Join *jn = &g->join[g->nJoin++];
    memset(jn, 0, sizeof(*jn));
    jn->target = target;
    jn->at = at;
    jn->pending = g->pending;
    jn->backward = backward;
    jn->resolved = 0;
    jn->rs = g->rs;
    jn->single = g->single;
    jn->kmask = g->kmask;
    memcpy(jn->kval, g->kval, sizeof(jn->kval));
    jn->hpGuest = g->hpGuest;
    jn->fpOk = g->fpOk;
    jn->fpscrOk = g->fpscrOk;
    jn->lsqeOk = g->lsqeOk;
    jn->gqrOk = g->gqrOk;
    jn->lrKnown = g->lrKnown;
    jn->lrConst = g->lrConst;
    if (backward)
    {
        u32 k;
        for (k = 0; k < g->nLabel && g->label[k].pc != target; k++) {}
        jn->labelPos = g->label[k].pos;
        jn->labelInsn = g->label[k].insn;
        jn->l = g->label[k].rs;
        jn->lpending = g->label[k].pending;
        jn->resolved = 1;
        {
            const Gen::Label *l = &g->label[k];
            if ((l->single & ~g->single) || (l->fpOk && !g->fpOk) || (l->fpscrOk && !g->fpscrOk) || (l->lsqeOk && !g->lsqeOk) ||
                (l->gqrOk & ~g->gqrOk))
            {
                BackKnow *bk = back_find(target);
                if (bk)
                {
                    bk->single &= g->single;
                    bk->fpOk &= g->fpOk;
                    bk->fpscrOk &= g->fpscrOk;
                    bk->lsqeOk &= g->lsqeOk;
                    bk->gqrOk &= g->gqrOk;
                }
                s_backBad = 1;
            }
        }
    }
    g->slowWords += 72;
    g->j->stats.joins++;
}

static void join_label(Gen *g, u32 pc)
{
    CxPpcCode *c = &g->c;
    int back = pc_in(g->joinBack, g->nJoinBack, pc), any = back;
    u32 k, i, r;
    for (i = 0; i < g->nJoin; i++)
        if (!g->join[i].resolved && g->join[i].target == pc) any = 1;
    if (!any) return;
    for (k = 0; k < FC_COUNT; k++)
    {
        s32 gid = g->rs.fguest[k];
        int keep = !back;
        if (gid < FC_BOTH || fpinned(g, k)) continue;
        for (i = 0; i < g->nJoin; i++)
            if (!g->join[i].resolved && g->join[i].target == pc && g->join[i].rs.fguest[k] != gid) keep = 0;
        if (keep) continue;
        if (g->rs.fdirty & (1u << k)) fc_store(c, FC_FIRST + k, gid, 0);
        g->rs.fguest[k] = -1;
        g->rs.fdirty &= ~(1u << k);
    }
    for (i = 0; i < g->nJoin; i++)
    {
        Gen::Join *jn = &g->join[i];
        if (jn->resolved || jn->target != pc) continue;
        for (k = 0; k < RC_COUNT; k++)
            if (jn->rs.guest[k] >= 0 && jn->rs.guest[k] == g->rs.guest[k] && ((jn->rs.dirty >> k) & 1)) g->rs.dirty |= (u16)(1u << k);
        for (k = 0; k < FC_COUNT; k++)
            if (jn->rs.fguest[k] >= 0 && jn->rs.fguest[k] == g->rs.fguest[k] && ((jn->rs.fdirty >> k) & 1)) g->rs.fdirty |= 1u << k;
        g->single &= jn->single;
        for (r = 0; r < 32; r++)
            if (!((jn->kmask >> r) & 1) || jn->kval[r] != g->kval[r]) g->kmask &= ~(1u << r);
        if (jn->hpGuest != g->hpGuest) g->hpGuest = -1;
        g->fpOk &= jn->fpOk;
        g->fpscrOk &= jn->fpscrOk;
        g->lsqeOk &= jn->lsqeOk;
        g->gqrOk &= jn->gqrOk;
    }
    if (back)
    {
        const BackKnow *bk = g->j->joinKnow && !s_backOff ? back_find(pc) : NULL;
        if (bk)
        {
            g->single &= bk->single;
            g->fpOk &= bk->fpOk;
            g->fpscrOk &= bk->fpscrOk;
            g->lsqeOk &= bk->lsqeOk;
            g->gqrOk &= bk->gqrOk;
            if (g->single || g->fpOk || g->gqrOk) g->j->stats.joinKnowLabels++;
        }
        else
        {
            g->single = 0;
            g->fpOk = g->fpscrOk = g->lsqeOk = 0;
            g->gqrOk = 0;
        }
        g->kmask = 0;
        g->hpGuest = -1;
    }
    g->fusePc = 0;
    {
        int keepLr = !back && g->lrKnown;
        for (i = 0; i < g->nJoin && keepLr; i++)
            if (!g->join[i].resolved && g->join[i].target == pc && (!g->join[i].lrKnown || g->join[i].lrConst != g->lrConst)) keepLr = 0;
        if (!keepLr) g->lrKnown = 0;
    }
    g->nFwd = 0;
    g->fwdHave = 0;
    g->fifoLive = 0;
    for (i = 0; i < g->nJoin; i++)
    {
        Gen::Join *jn = &g->join[i];
        if (jn->resolved || jn->target != pc) continue;
        jn->resolved = 1;
        jn->labelPos = c->pos;
        jn->l = g->rs;
        jn->lpending = g->pending;
    }
    if (back && g->nLabel < CX_JIT_MAX_INSNS)
    {
        Gen::Label *l = &g->label[g->nLabel++];
        l->pc = pc;
        l->pos = c->pos;
        l->insn = g->insn;
        l->pending = g->pending;
        l->rs = g->rs;
        l->single = g->single;
        l->fpOk = g->fpOk;
        l->fpscrOk = g->fpscrOk;
        l->lsqeOk = g->lsqeOk;
        l->gqrOk = g->gqrOk;
    }
}

static void join_stub(Gen *g, Gen::Join *jn, u32 n)
{
    CxPpcCode *c = &g->c;
    u32 k, ev = 0;
    s32 off;
    ppc_patch_here(c, jn->at);
    g->rs = jn->rs;
    g->pending = jn->pending;
    if (!jn->resolved)
    {
        exit_to(g, jn->target);
        return;
    }
    if (jn->backward)
    {
        add_cycles(g, (s32)jn->pending);
        g->pending = 0;
        ev = event_within(c, (s32)(n - jn->labelInsn), 12);
        add_cycles(g, -(s32)jn->lpending);
    }
    else if (jn->pending != jn->lpending)
        add_cycles(g, (s32)jn->pending - (s32)jn->lpending);
    for (k = 0; k < RC_COUNT; k++)
        if (jn->rs.guest[k] >= 0 && jn->rs.guest[k] == jn->l.guest[k] && ((jn->rs.dirty >> k) & 1) &&
            !((jn->l.dirty >> k) & 1) && !pinned(g, k))
            ppc_stw(c, RC_FIRST + k, rc_off(jn->rs.guest[k]), JR_CPU);
    for (k = 0; k < FC_COUNT; k++)
        if (jn->rs.fguest[k] >= 0 && jn->rs.fguest[k] == jn->l.fguest[k] && ((jn->rs.fdirty >> k) & 1) &&
            !((jn->l.fdirty >> k) & 1) && !fpinned(g, k))
            fc_store(c, FC_FIRST + k, jn->rs.fguest[k], 0);
    rc_transition(g, &jn->rs, &jn->l, 0, 0, 0, 0);
    off = (s32)(jn->labelPos - c->pos) * 4;
    ppc_put(c, 0x48000000u | ((u32)off & 0x03FFFFFCu));
    if (jn->backward)
    {
        ppc_patch_here(c, ev);
        g->rs = jn->rs;
        exit_to(g, jn->target);
    }
}

static u32 join_next_target(const Gen *g, u32 pc)
{
    u32 i, best = 0;
    for (i = 0; i < g->nJoin; i++)
    {
        const Gen::Join *jn = &g->join[i];
        if (jn->resolved || jn->backward || jn->target <= pc || (jn->target >> 12) != (pc >> 12)) continue;
        if (!best || jn->target < best) best = jn->target;
    }
    return best;
}

static void join_resume(Gen *g, u32 t, const u8 *pageRam)
{
    u32 i, k;
    for (i = 0; i < g->nJoin; i++)
        if (!g->join[i].resolved && g->join[i].target == t) break;
    {
        const Gen::Join *jn = &g->join[i];
        g->rs = jn->rs;
        g->pending = jn->pending;
        g->single = jn->single;
        g->kmask = jn->kmask;
        memcpy(g->kval, jn->kval, sizeof(g->kval));
        g->hpGuest = jn->hpGuest;
        g->fpOk = jn->fpOk;
        g->fpscrOk = jn->fpscrOk;
        g->lsqeOk = jn->lsqeOk;
        g->gqrOk = jn->gqrOk;
    }
    g->fusePc = 0;
    g->lrKnown = 0;
    g->nFwd = 0;
    g->fwdHave = 0;
    g->fifoLive = 0;
    for (k = t; (k >> 12) == (t >> 12) && k - t < 4 * CX_JIT_MAX_INSNS; k += 4)
    {
        u32 w = cx_load_be32(pageRam + (k & 0xFFF)), tt;
        if ((w >> 26) != 16 || (w & 3)) continue;
        tt = k + (u32)(s32)(s16)(w & 0xFFFC);
        if (tt == g->blockPc || tt < t || (tt >> 12) != (t >> 12)) continue;
        if (tt > k)
        {
            if (!pc_in(g->joinFwd, g->nJoinFwd, tt) && g->nJoinFwd < CX_JIT_MAX_INSNS) g->joinFwd[g->nJoinFwd++] = tt;
        }
        else if (!pc_in(g->joinBack, g->nJoinBack, tt) && g->nJoinBack < CX_JIT_MAX_INSNS) g->joinBack[g->nJoinBack++] = tt;
    }
    g->j->stats.joinResumes++;
}

static int emit_branch(Gen *g, u32 op)
{
    CxPpcCode *c = &g->c;
    u32 opcd = op >> 26, bo = (op >> 21) & 31, bi = (op >> 16) & 31, lk = op & 1, xo = (op >> 1) & 0x3FF;
    u32 notTaken[2], nNot = 0, k, target = 0, crReg = 0, ctrReg = 0;
    int dynamic = 0;
    int fused = g->fusePc == g->pc && g->fuseField == (bi >> 2) && (bi & 3) != 3 && (bo & 4);
    if (opcd == 18)
    {
        target = op & 0x03FFFFFC;
        if (target & 0x02000000) target |= 0xFC000000u;
        if (!(op & 2)) target += g->pc;
        g->pending++;
        if (lk)
        {
            u32 l = dst_reg(g, G_LR);
            li32_guest(g, l, g->pc + 4);
            rc_dirty(g, l);
        }
        if (lk && can_follow(g, target, FOLLOW_CALL))
        {
            if (lk)
            {
                g->lrKnown = 1;
                g->lrConst = g->pc + 4;
            }
            return 3;
        }
        if (prof_hot(g, target) && can_follow(g, target, FOLLOW_RETURN))
        {
            g->lrKnown = lk ? 1 : 0;
            g->lrConst = g->pc + 4;
            g->j->stats.traceFollows[0]++;
            return 3;
        }
        if (lk) g->lrKnown = 0;
        if (lk && g->j->retStack && !g->j->noChain && g->nRet < sizeof(g->retPc) / sizeof(g->retPc[0]))
        {
            g->callExit = 1;
            exit_to(g, target);
            g->callExit = 0;
            emit_return_point(g, g->pc + 4);
            return 1;
        }
        if (!lk && target == g->blockPc && loop_back(g)) return 1;
        if (!lk && g->segLeaf && target > g->pc)
        {
            if (g->joinsOn && g->segJoinable && g->nJoin < CX_JIT_MAX_INSNS && pc_in(g->joinFwd, g->nJoinFwd, target))
            {
                join_add(g, ppc_bc_fwd(c, 20, 0, 0), target, 0);
                return 2;
            }
            exit_to(g, target);
            return 2;
        }
        if (!lk && g->j->followJumps && target > g->pc &&
            target - g->pc <= (g->j->followJumps == 1 ? 512u : (u32)g->j->followJumps) && can_follow(g, target, FOLLOW_RETURN))
            return 3;
        exit_to(g, target);
        return 1;
    }
    if (opcd == 16)
    {
        target = (u32)(s32)(s16)(op & 0xFFFC);
        if (!(op & 2)) target += g->pc;
    }
    else if (opcd == 19 && xo == 50 && g->j->rfiNative)
        return emit_rfi(g);
    else if (opcd == 19 && (xo == 16 || xo == 528))
    {
        if (xo == 528 && !(bo & 4)) return 0;
        if (xo == 16 && (bo & 0x14) == 0x14 && !lk && g->lrKnown && can_follow(g, g->lrConst, FOLLOW_RETURN))
        {
            g->pending++;
            g->lrKnown = 0;
            return 3;
        }
        dynamic = 1;
        ppc_rlwinm(c, 3, src_reg(g, xo == 16 ? G_LR : G_CTR), 0, 0, 29);
        if (!lk && (bo & 0x14) == 0x14 && g->j->prof && g->nTail < sizeof(g->tail) / sizeof(g->tail[0]))
        {
            u32 cnt, best = cx_jit_prof_best(g->j, g->profFrom, &cnt), at;
            if (best && prof_hot(g, best) && can_follow(g, best, FOLLOW_RETURN))
            {
                g->pending++;
                ppc_li32u(c, 0, best);
                ppc_cmplw(c, 0, 3, 0);
                at = ppc_bc_fwd(c, 4, 0, PPC_EQ);
                add_tail_exit(g, at, 0, 1);
                g->lrKnown = 0;
                g->j->stats.traceFollows[2]++;
                return 3;
            }
        }
    }
    else
        return 0;
    g->pending++;
    if (!(bo & 16) && !(g->hcr && (bi >> 2) == 0)) crReg = rc_reg(g, G_CR);
    if (!(bo & 4))
    {
        ctrReg = rc_reg(g, G_CTR);
        ppc_addi(c, ctrReg, ctrReg, -1);
        rc_dirty(g, ctrReg);
    }
    if (lk)
    {
        u32 l = dst_reg(g, G_LR);
        g->lrKnown = 0;
        li32_guest(g, l, g->pc + 4);
        rc_dirty(g, l);
    }
    if (opcd == 16 && !lk && ((bo & 4) != 0) != ((bo & 16) != 0) && g->nTail < sizeof(g->tail) / sizeof(g->tail[0]) &&
        target != g->blockPc && prof_hot(g, target) && can_follow(g, target, FOLLOW_RETURN))
    {
        u32 at;
        if (!(bo & 4))
        {
            ppc_cmpwi(c, 0, ctrReg, 0);
            at = ppc_bc_fwd(c, (bo & 2) ? 4 : 12, 0, PPC_EQ);
        }
        else if (g->hcr && (bi >> 2) == 0) at = ppc_bc_fwd(c, (bo & 8) ? 4 : 12, 1, bi & 3);
        else if (fused) at = ppc_bc_fwd(c, (bo & 8) ? 4 : 12, 0, bi & 3);
        else if (g->hcr)
        {
            ppc_rlwinm(c, 0, crReg, 4 * (bi >> 2), 0, 31);
            ppc_put(c, 0x7C100120u | (0u << 21) | (0x80u << 12));
            at = ppc_bc_fwd(c, (bo & 8) ? 4 : 12, 0, bi & 3);
        }
        else
        {
            ppc_put(c, 0x7C100120u | (crReg << 21) | ((0x80u >> (bi >> 2)) << 12));
            at = ppc_bc_fwd(c, (bo & 8) ? 4 : 12, bi >> 2, bi & 3);
        }
        add_tail_exit(g, at, g->pc + 4, 0);
        g->j->stats.traceFollows[1]++;
        return 3;
    }
    if (opcd == 16 && !lk && g->j->followTaken && target > g->pc && target - g->pc <= 512 &&
        ((bo & 4) != 0) != ((bo & 16) != 0) && can_follow(g, target, FOLLOW_RETURN))
    {
        u32 skip;
        if (!(bo & 4))
        {
            ppc_cmpwi(c, 0, ctrReg, 0);
            skip = ppc_bc_fwd(c, (bo & 2) ? 12 : 4, 0, PPC_EQ);
        }
        else if (g->hcr && (bi >> 2) == 0) skip = ppc_bc_fwd(c, (bo & 8) ? 12 : 4, 1, bi & 3);
        else if (fused) skip = ppc_bc_fwd(c, (bo & 8) ? 12 : 4, 0, bi & 3);
        else if (g->hcr)
        {
            ppc_rlwinm(c, 0, crReg, 4 * (bi >> 2), 0, 31);
            ppc_put(c, 0x7C100120u | (0u << 21) | (0x80u << 12));
            skip = ppc_bc_fwd(c, (bo & 8) ? 12 : 4, 0, bi & 3);
        }
        else
        {
            ppc_put(c, 0x7C100120u | (crReg << 21) | ((0x80u >> (bi >> 2)) << 12));
            skip = ppc_bc_fwd(c, (bo & 8) ? 12 : 4, bi >> 2, bi & 3);
        }
        exit_to(g, g->pc + 4);
        ppc_patch_here(c, skip);
        return 3;
    }
    if (opcd == 16 && !lk && g->recordLive && g->nSeg == 1 && target <= g->pc && target != g->blockPc && target > g->blockPc)
        back_hint(g, target);
    if (opcd == 16 && !lk && g->joinsOn && g->segJoinable && target != g->blockPc && ((bo & 4) != 0) != ((bo & 16) != 0) &&
        g->nJoin < CX_JIT_MAX_INSNS &&
        ((target > g->pc && pc_in(g->joinFwd, g->nJoinFwd, target)) ||
         (target <= g->pc && pc_in(g->joinBack, g->nJoinBack, target))))
    {
        int backward = target <= g->pc, ok = 1;
        u32 at, k;
        if (backward)
        {
            for (k = 0; k < g->nLabel && g->label[k].pc != target; k++) {}
            ok = k < g->nLabel;
        }
        if (ok)
        {
            if (!(bo & 4))
            {
                ppc_cmpwi(c, 0, ctrReg, 0);
                at = ppc_bc_fwd(c, (bo & 2) ? 12 : 4, 0, PPC_EQ);
            }
            else if (g->hcr && (bi >> 2) == 0) at = ppc_bc_fwd(c, (bo & 8) ? 12 : 4, 1, bi & 3);
            else if (fused) at = ppc_bc_fwd(c, (bo & 8) ? 12 : 4, 0, bi & 3);
            else if (g->hcr)
            {
                ppc_rlwinm(c, 0, crReg, 4 * (bi >> 2), 0, 31);
                ppc_put(c, 0x7C100120u | (0u << 21) | (0x80u << 12));
                at = ppc_bc_fwd(c, (bo & 8) ? 12 : 4, 0, bi & 3);
            }
            else
            {
                ppc_put(c, 0x7C100120u | (crReg << 21) | ((0x80u >> (bi >> 2)) << 12));
                at = ppc_bc_fwd(c, (bo & 8) ? 12 : 4, bi >> 2, bi & 3);
            }
            join_add(g, at, target, backward);
            return 2;
        }
    }
    if (opcd == 16 && !lk && target != g->blockPc &&
        ((g->j->tailExits && (g->j->tailExits != 2 || target > g->pc)) || prof_cold(g, target)) &&
        ((bo & 4) != 0) != ((bo & 16) != 0) &&
        g->nTail < sizeof(g->tail) / sizeof(g->tail[0]))
    {
        Gen::TailExit *t = &g->tail[g->nTail++];
        u32 at, words = 3, i;
        if (!(bo & 4))
        {
            ppc_cmpwi(c, 0, ctrReg, 0);
            at = ppc_bc_fwd(c, (bo & 2) ? 12 : 4, 0, PPC_EQ);
        }
        else if (g->hcr && (bi >> 2) == 0) at = ppc_bc_fwd(c, (bo & 8) ? 12 : 4, 1, bi & 3);
        else if (fused) at = ppc_bc_fwd(c, (bo & 8) ? 12 : 4, 0, bi & 3);
        else if (g->hcr)
        {
            ppc_rlwinm(c, 0, crReg, 4 * (bi >> 2), 0, 31);
            ppc_put(c, 0x7C100120u | (0u << 21) | (0x80u << 12));
            at = ppc_bc_fwd(c, (bo & 8) ? 12 : 4, 0, bi & 3);
        }
        else
        {
            ppc_put(c, 0x7C100120u | (crReg << 21) | ((0x80u >> (bi >> 2)) << 12));
            at = ppc_bc_fwd(c, (bo & 8) ? 12 : 4, bi >> 2, bi & 3);
        }
        t->at = at;
        t->pending = g->pending;
        t->target = target;
        t->rs = g->rs;
        for (i = 0; i < RC_COUNT; i++)
            if ((g->rs.dirty >> i) & 1) words++;
        for (i = 0; i < FC_COUNT; i++)
            if ((g->rs.fdirty >> i) & 1) words += 2;
        if (g->j->noChain) words += 4;
        g->slowWords += words;
        return 2;
    }
    if (!(bo & 4))
    {
        ppc_cmpwi(c, 0, ctrReg, 0);
        notTaken[nNot++] = ppc_bc_fwd(c, (bo & 2) ? 4 : 12, 0, PPC_EQ);
    }
    if (!(bo & 16))
    {
        if (g->hcr && (bi >> 2) == 0) notTaken[nNot++] = ppc_bc_fwd(c, (bo & 8) ? 4 : 12, 1, bi & 3);
        else if (fused) notTaken[nNot++] = ppc_bc_fwd(c, (bo & 8) ? 4 : 12, 0, bi & 3);
        else if (g->hcr)
        {
            ppc_rlwinm(c, 0, crReg, 4 * (bi >> 2), 0, 31);
            ppc_put(c, 0x7C100120u | (0u << 21) | (0x80u << 12));
            notTaken[nNot++] = ppc_bc_fwd(c, (bo & 8) ? 4 : 12, 0, bi & 3);
        }
        else
        {
            ppc_put(c, 0x7C100120u | (crReg << 21) | ((0x80u >> (bi >> 2)) << 12));
            notTaken[nNot++] = ppc_bc_fwd(c, (bo & 8) ? 4 : 12, bi >> 2, bi & 3);
        }
    }
    if (dynamic && xo == 528 && lk && !nNot && g->j->retStack && !g->j->noChain &&
        g->nRet < sizeof(g->retPc) / sizeof(g->retPc[0]))
    {
        g->callExit = 1;
        exit_to_reg(g, 3);
        g->callExit = 0;
        emit_return_point(g, g->pc + 4);
        return 1;
    }
    if (nNot == 1 && opcd == 16 && g->j->bcHint)
    {
        u32 lo = 0, hi = g->j->bcHintCount, at = notTaken[0];
        while (lo < hi)
        {
            u32 mid = (lo + hi) / 2;
            if (g->j->bcHint[2 * mid] < g->pc) lo = mid + 1;
            else hi = mid;
        }
        if (lo < g->j->bcHintCount && g->j->bcHint[2 * lo] == g->pc)
        {
            u32 pct = g->j->bcHint[2 * lo + 1], w = c->buf[at], hbo = (w >> 21) & 31;
            if ((hbo == 4 || hbo == 12) && (pct >= 90 || pct <= 10))
                c->buf[at] = (w & ~(31u << 21)) | ((hbo | (pct >= 90 ? 2u : 3u)) << 21);
        }
    }
    if (dynamic) exit_to_reg_ret(g, 3, xo == 16 && !lk);
    else if (!(opcd == 16 && !lk && target == g->blockPc && loop_back(g))) exit_to(g, target);
    for (k = 0; k < nNot; k++) ppc_patch_here(c, notTaken[k]);
    if (opcd == 16 && !lk && nNot && target != g->blockPc) return 2;
    if (opcd == 19 && xo == 16 && !lk && nNot && g->j->bclrCont) return 2;
    if (!nNot) return 1;
    exit_to(g, g->pc + 4);
    return 1;
}

static void emit_pc_from_data(CxPpcCode *c)
{
    u32 skip;
    ppc_lwz(c, 7, 12, 6);
    ppc_cmplwi(c, 0, 7, CX_JIT_LINK_PC_R3);
    skip = ppc_bc_fwd(c, 12, 0, PPC_EQ);
    ppc_mr(c, 3, 7);
    ppc_patch_here(c, skip);
}

static void emit_chain(CxJit *j, CxPpcCode *c)
{
    u32 slow[12], n = 0, k;
    j->rtExit = c->buf + c->pos;
    ppc_lwz(c, 3, OFF_PC, JR_CPU);
    j->rtExitR3 = c->buf + c->pos;
    if (j->linkProf)
    {
        ppc_ld(c, 11, (s32)offsetof(CxJit, chainRun), JR_JIT);
        ppc_addi(c, 11, 11, 1);
        ppc_std(c, 11, (s32)offsetof(CxJit, chainRun), JR_JIT);
    }
    ppc_mr(c, 4, JR_CYC);
    if (s_down)
    {
        ppc_cmpdi(c, 0, JR_CYC, 0);
        slow[n++] = ppc_bc_fwd(c, 4, 0, PPC_GT);
    }
    else
    {
    ppc_cmpld(c, 0, 4, JR_NEXT);
    slow[n++] = ppc_bc_fwd(c, 4, 0, PPC_LT);
    }
    ppc_lwz(c, 6, (s32)offsetof(CxGekko, stop), JR_CPU);
    ppc_lwz(c, 7, (s32)offsetof(CxJit, curInvalidated), JR_JIT);
    ppc_or(c, 6, 6, 7);
    ppc_cmpwi(c, 0, 6, 0);
    slow[n++] = ppc_bc_fwd(c, 4, 0, PPC_EQ);
    ppc_lwz(c, 6, (s32)offsetof(CxGekko, batGen), JR_CPU);
    ppc_lwz(c, 5, (s32)offsetof(CxGekko, msr), JR_CPU);
    ppc_rlwinm(c, 7, 5, 28, 30, 31);
    ppc_rlwimi(c, 7, 5, 21, 29, 29);
    ppc_rlwimi(c, 7, 6, 3, 0, 28);
    ppc_lwz(c, 6, (s32)offsetof(CxJit, fullGen), JR_JIT);
    ppc_cmpw(c, 0, 7, 6);
    slow[n++] = ppc_bc_fwd(c, 4, 0, PPC_EQ);
    static_assert(CX_JIT_HASH_SIZE == 65536, "emit_chain hashes on 16 bits");
    ppc_rlwinm(c, 8, 3, 30, 16, 31);
    ppc_rlwinm(c, 10, 3, 14, 16, 31);
    ppc_xor(c, 8, 8, 10);
#if defined(CX_JIT_ABI_XBOX)
    ppc_rlwinm(c, 8, 8, 2, 14, 29);
    ppc_addi(c, 8, 8, (s32)offsetof(CxJit, hash));
    ppc_lwzx(c, 9, JR_JIT, 8);
    ppc_cmplwi(c, 0, 9, 0);
#else
    ppc_rlwinm(c, 8, 8, 3, 13, 28);
    ppc_addi(c, 8, 8, (s32)offsetof(CxJit, hash));
    ppc_ldx(c, 9, JR_JIT, 8);
    ppc_cmpldi(c, 0, 9, 0);
#endif
    slow[n++] = ppc_bc_fwd(c, 12, 0, PPC_EQ);
    ppc_lwz(c, 10, (s32)offsetof(CxJitBlock, pc), 9);
    ppc_cmpw(c, 0, 10, 3);
    slow[n++] = ppc_bc_fwd(c, 4, 0, PPC_EQ);
    ppc_lwz(c, 10, (s32)offsetof(CxJitBlock, gen), 9);
    ppc_cmpw(c, 0, 10, 7);
    slow[n++] = ppc_bc_fwd(c, 4, 0, PPC_EQ);
    ppc_lwz(c, 10, (s32)offsetof(CxJitBlock, valid), 9);
    ppc_cmpwi(c, 0, 10, 0);
    slow[n++] = ppc_bc_fwd(c, 12, 0, PPC_EQ);
    if (!j->lateEvents)
    {
        ppc_lwz(c, 10, (s32)offsetof(CxJitBlock, insns), 9);
        if (s_down)
        {
            ppc_cmpd(c, 0, JR_CYC, 10);
            slow[n++] = ppc_bc_fwd(c, 12, 0, PPC_LT);
        }
        else
        {
        ppc_add(c, 10, 4, 10);
        ppc_cmpld(c, 0, 10, JR_NEXT);
        slow[n++] = ppc_bc_fwd(c, 12, 0, PPC_GT);
        }
    }
#if defined(CX_JIT_ABI_XBOX)
    ppc_stw(c, 9, (s32)offsetof(CxJit, cur), JR_JIT);
    ppc_lwz(c, 12, (s32)offsetof(CxJitBlock, body), 9);
#else
    ppc_std(c, 9, (s32)offsetof(CxJit, cur), JR_JIT);
    ppc_ld(c, 12, (s32)offsetof(CxJitBlock, body), 9);
#endif
    if (j->linkProf)
    {
        ppc_ld(c, 11, (s32)offsetof(CxJit, chainRun) + 8, JR_JIT);
        ppc_addi(c, 11, 11, 1);
        ppc_std(c, 11, (s32)offsetof(CxJit, chainRun) + 8, JR_JIT);
    }
    ppc_mtctr(c, 12);
    ppc_bctr(c);
    for (k = 0; k < n; k++) ppc_patch_here(c, slow[k]);
}

void cx_jit_emit_runtime(CxJit *j)
{
    CxPpcCode cc, *c = &cc;
    s_down = j->downCount;
    u8 *start = j->mem;
    u32 r;
#if defined(CX_JIT_ABI_ELFV1)
    start += 32;
#endif
    c->buf = (u32 *)start;
    c->pos = 0;
    c->cap = 2048;
    c->overflow = 0;
#if defined(CX_JIT_ABI_XBOX)
    ppc_stwu(c, 1, -FRAME, 1);
#else
    ppc_stdu(c, 1, -FRAME, 1);
#endif
    ppc_mflr(c, 0);
    ppc_std(c, 0, FRAME_LR, 1);
    ppc_mfcr(c, 0);
    ppc_stw(c, 0, FRAME_CR, 1);
    for (r = 14; r < 32; r++) ppc_std(c, r, FRAME_GPR + 8 * (s32)(r - 14), 1);
    for (r = 14; r < 32; r++) ppc_stfd(c, r, FRAME_FPR + 8 * (s32)(r - 14), 1);
    if (j->frameCheck)
    {
        for (r = 14; r < 32; r++) ppc_stfd(c, r, (s32)offsetof(CxJit, callerFpr) + 8 * (s32)(r - 14), 3);
        ppc_stw(c, 1, (s32)offsetof(CxJit, entrySp), 3);
        for (r = 0; r < 54; r++)
        {
            ppc_ld(c, 0, 8 * (s32)r, 1);
            ppc_std(c, 0, (s32)offsetof(CxJit, frameCopy) + 8 * (s32)r, 3);
        }
    }
    ppc_mr(c, JR_JIT, 3);
    load_ptr(c, JR_CPU, (s32)offsetof(CxJit, sys), JR_JIT);
    load_ptr(c, JR_RAM, (s32)(offsetof(CxSystem, bus) + offsetof(CxBus, ram)), JR_CPU);
    ppc_addi(c, JR_CPU, JR_CPU, (s32)offsetof(CxSystem, cpu));
    load_ptr(c, JR_FAST, (s32)offsetof(CxJit, fastPage), JR_JIT);
    after_c(c);
    if (j->hostCr0) hcr_from_mem(c, 0);
    for (r = 0; r < RC_COUNT; r++)
        if ((j->pinMask >> r) & 1) ppc_lwz(c, RC_FIRST + r, rc_off(j->pin[r]), JR_CPU);
    if (j->r1h && r1_pin(j))
    {
        u32 off;
        ppc_lwz(c, 0, (s32)offsetof(CxJit, r1hOn), JR_JIT);
        ppc_cmpwi(c, 0, 0, 0);
        off = ppc_bc_fwd(c, 12, 0, PPC_EQ);
        r1h_set(c, j);
        ppc_patch_here(c, off);
    }
    for (r = 0; r < FC_COUNT; r++)
        if ((j->fpinMask >> r) & 1) ppc_lfd(c, FC_FIRST + r, fc_off(j->fpin[r]), JR_CPU);
    ppc_mtctr(c, 4);
    ppc_bctr(c);
    emit_chain(j, c);
    ppc_li(c, 0, 0);
    store_ptr(c, 0, (s32)offsetof(CxJit, cur), JR_JIT);
    j->rtExitSlowR3 = c->buf + c->pos;
    ppc_stw(c, 3, OFF_PC, JR_CPU);
    j->rtExitSlow = c->buf + c->pos;
    if (j->hostCr0) hcr_to_mem(c, 0, 5);
    for (r = 0; r < RC_COUNT; r++)
        if ((j->pinMask >> r) & 1) ppc_stw(c, RC_FIRST + r, rc_off(j->pin[r]), JR_CPU);
    for (r = 0; r < FC_COUNT; r++)
        if ((j->fpinMask >> r) & 1) ppc_stfd(c, FC_FIRST + r, fc_off(j->fpin[r]), JR_CPU);
    before_c(c);
    ppc_ld(c, 0, FRAME_LR, 1);
    ppc_mtlr(c, 0);
    ppc_lwz(c, 0, FRAME_CR, 1);
    ppc_mtcrf(c, 0xFF, 0);
    if (j->frameCheck)
        for (r = 14; r < 32; r++) ppc_lfd(c, r, (s32)offsetof(CxJit, callerFpr) + 8 * (s32)(r - 14), JR_JIT);
    else
        for (r = 14; r < 32; r++) ppc_lfd(c, r, FRAME_FPR + 8 * (s32)(r - 14), 1);
    for (r = 14; r < 32; r++) ppc_ld(c, r, FRAME_GPR + 8 * (s32)(r - 14), 1);
    ppc_addi(c, 1, 1, FRAME);
    ppc_blr(c);
    j->rtLinkReq = c->buf + c->pos;
    ppc_mflr(c, 5);
    ppc_addi(c, 5, 5, -4);
    store_ptr(c, 5, (s32)offsetof(CxJit, linkSite), JR_JIT);
    ppc_lwz(c, 6, 4, 5);
    load_ptr(c, 7, (s32)offsetof(CxJit, mem), JR_JIT);
    ppc_add(c, 6, 6, 7);
    emit_pc_from_data(c);
#if defined(CX_JIT_ABI_XBOX)
    ppc_lwz(c, 6, 20, 6);
#else
    ppc_ld(c, 6, 16, 6);
#endif
    store_ptr(c, 6, (s32)offsetof(CxJit, cur), JR_JIT);
    {
        s32 off = (s32)((u8 *)j->rtExitSlowR3 - (u8 *)(c->buf + c->pos));
        ppc_put(c, 0x48000000u | ((u32)off & 0x03FFFFFCu));
    }
    j->rtPolyReq = c->buf + c->pos;
    ppc_mflr(c, 5);
    ppc_addi(c, 5, 5, -4);
    store_ptr(c, 5, (s32)offsetof(CxJit, polySite), JR_JIT);
    ppc_lwz(c, 6, 4, 5);
    load_ptr(c, 7, (s32)offsetof(CxJit, mem), JR_JIT);
    ppc_add(c, 6, 6, 7);
#if defined(CX_JIT_ABI_XBOX)
    ppc_lwz(c, 6, 20, 6);
#else
    ppc_ld(c, 6, 16, 6);
#endif
    store_ptr(c, 6, (s32)offsetof(CxJit, cur), JR_JIT);
    {
        s32 off = (s32)((u8 *)j->rtExitSlowR3 - (u8 *)(c->buf + c->pos));
        ppc_put(c, 0x48000000u | ((u32)off & 0x03FFFFFCu));
    }
    j->rtExitData = c->buf + c->pos;
    ppc_mflr(c, 5);
    restore_lr(c);
    ppc_lwz(c, 6, 0, 5);
    load_ptr(c, 7, (s32)offsetof(CxJit, mem), JR_JIT);
    ppc_add(c, 6, 6, 7);
    emit_pc_from_data(c);
    {
        s32 off = (s32)((u8 *)j->rtExitR3 - (u8 *)(c->buf + c->pos));
        ppc_put(c, 0x48000000u | ((u32)off & 0x03FFFFFCu));
    }
    j->rtSlow = c->buf + c->pos;
    {
        u32 back;
        before_c(c);
        if (j->hostCr0)
        {
            ppc_put(c, 0x7C000026u | (0u << 21) | (1u << 20) | (0x40u << 12));
            ppc_stw(c, 0, (s32)offsetof(CxJit, slowCr), JR_JIT);
        }
        ppc_mflr(c, 0);
        store_ptr(c, 0, (s32)offsetof(CxJit, slowDesc), JR_JIT);
        ppc_stw(c, 3, (s32)offsetof(CxJit, slowEa), JR_JIT);
        ppc_stw(c, 8, (s32)offsetof(CxJit, slowHi), JR_JIT);
        ppc_stw(c, 10, (s32)offsetof(CxJit, slowLo), JR_JIT);
        for (r = 0; r < RC_COUNT; r++) ppc_stw(c, RC_FIRST + r, (s32)(offsetof(CxJit, slowGpr) + 4 * r), JR_JIT);
        for (r = 0; r < FC_COUNT; r++) ppc_stfd(c, FC_FIRST + r, (s32)(offsetof(CxJit, slowFpr) + 8 * r), JR_JIT);
        ppc_mr(c, 3, JR_JIT);
#if defined(CX_JIT_ABI_ELFV1)
        ppc_li64(c, 11, (u64)(uintptr_t)cx_jit_slow);
        ppc_ld(c, 0, 0, 11);
        ppc_ld(c, 2, 8, 11);
        ppc_mtctr(c, 0);
#else
        ppc_li32u(c, 12, (u32)(uintptr_t)cx_jit_slow);
        ppc_mtctr(c, 12);
#endif
        ppc_bctrl(c);
        restore_lr(c);
        for (r = 0; r < RC_COUNT; r++) ppc_lwz(c, RC_FIRST + r, (s32)(offsetof(CxJit, slowGpr) + 4 * r), JR_JIT);
        for (r = 0; r < FC_COUNT; r++) ppc_lfd(c, FC_FIRST + r, (s32)(offsetof(CxJit, slowFpr) + 8 * r), JR_JIT);
        after_c(c);
        if (j->hostCr0) hcr_from_mem(c, 0);
        ppc_cmpwi(c, 0, 3, 0);
        back = ppc_bc_fwd(c, 12, 0, PPC_EQ);
        {
            s32 off = (s32)((u8 *)j->rtExit - (u8 *)(c->buf + c->pos));
            ppc_put(c, 0x48000000u | ((u32)off & 0x03FFFFFCu));
        }
        ppc_patch_here(c, back);
        load_ptr(c, 11, (s32)offsetof(CxJit, slowDesc), JR_JIT);
        ppc_addi(c, 11, 11, (s32)sizeof(CxJitSlowDesc));
        ppc_mtctr(c, 11);
        j->rtSlowReload = j->fifoKeepSlow;
        if (j->rtSlowReload)
        {
            ppc_lwz(c, 9, (s32)offsetof(CxJit, gatherLen), JR_JIT);
            load_ptr(c, 12, (s32)offsetof(CxJit, gatherPtr), JR_JIT);
        }
        ppc_bctr(c);
    }
    {
        enum { KF = 224 };
        u32 *kstart = c->buf + c->pos, k, top;
#if defined(CX_JIT_ABI_XBOX)
        ppc_stwu(c, 1, -KF, 1);
#else
        ppc_stdu(c, 1, -KF, 1);
#endif
        for (k = 0; k < 12; k++) ppc_stfd(c, 14 + k, 112 + 8 * (s32)k, 1);
        for (k = 0; k < 12; k++) ppc_lfs(c, 14 + k, 4 * (s32)k, 3);
        ppc_addi(c, 3, 3, 48);
        ppc_mtctr(c, 4);
        top = c->pos;
        for (k = 0; k < 7; k++) ppc_lfs(c, k, 4 * (s32)k, 3);
        ppc_fmuls(c, 7, 14, 1);
        ppc_fmuls(c, 8, 15, 1);
        ppc_fmuls(c, 9, 16, 1);
        ppc_put(c, ppc_a(59, 7, 17, 7, 2, 29));
        ppc_put(c, ppc_a(59, 8, 18, 8, 2, 29));
        ppc_put(c, ppc_a(59, 9, 19, 9, 2, 29));
        ppc_put(c, ppc_a(59, 7, 20, 7, 3, 29));
        ppc_put(c, ppc_a(59, 8, 21, 8, 3, 29));
        ppc_put(c, ppc_a(59, 9, 22, 9, 3, 29));
        ppc_fadds(c, 7, 23, 7);
        ppc_fadds(c, 8, 24, 8);
        ppc_fadds(c, 9, 25, 9);
        ppc_fmuls(c, 10, 14, 4);
        ppc_fmuls(c, 11, 15, 4);
        ppc_fmuls(c, 12, 16, 4);
        ppc_put(c, ppc_a(59, 10, 17, 10, 5, 29));
        ppc_put(c, ppc_a(59, 11, 18, 11, 5, 29));
        ppc_put(c, ppc_a(59, 12, 19, 12, 5, 29));
        ppc_put(c, ppc_a(59, 10, 20, 10, 6, 29));
        ppc_put(c, ppc_a(59, 11, 21, 11, 6, 29));
        ppc_put(c, ppc_a(59, 12, 22, 12, 6, 29));
        for (k = 0; k < 6; k++)
        {
            u32 v = k < 3 ? 7 + k : 10 + (k - 3), o = k < 3 ? 32 + 4 * k : 48 + 4 * (k - 3);
            ppc_lfs(c, 13, (s32)o, 3);
            ppc_put(c, ppc_a(59, v, v, 13, 0, 29));
            ppc_stfs(c, v, (s32)o, 3);
        }
        ppc_addi(c, 3, 3, 64);
        ppc_put(c, 0x42000000u | (((top - c->pos) * 4) & 0xFFFCu));
        for (k = 0; k < 12; k++) ppc_lfd(c, 14 + k, 112 + 8 * (s32)k, 1);
        ppc_addi(c, 1, 1, KF);
        ppc_blr(c);
#if defined(CX_JIT_ABI_ELFV1)
        j->g4qDesc[0] = (u64)(uintptr_t)kstart;
        j->g4qDesc[1] = ((const u64 *)(uintptr_t)helper_addr())[1];
        j->g4qDesc[2] = 0;
        *(void **)&j->g4qKernel = (void *)j->g4qDesc;
#else
        *(void **)&j->g4qKernel = (void *)kstart;
#endif
    }
    {
        enum { KF = 256 };
        u32 *kstart = c->buf + c->pos, k, top, bfirst, bstore;
        static const u8 mo[12] = { 0x00, 0x04, 0x08, 0x10, 0x14, 0x18, 0x20, 0x24, 0x28, 0x30, 0x34, 0x38 };
#if defined(CX_JIT_ABI_XBOX)
        ppc_stwu(c, 1, -KF, 1);
#else
        ppc_stdu(c, 1, -KF, 1);
#endif
        for (k = 0; k < 18; k++) ppc_stfd(c, 14 + k, 112 + 8 * (s32)k, 1);
        ppc_mtctr(c, 4);
        top = c->pos;
        ppc_lwz(c, 6, 28, 3);
        ppc_lwz(c, 7, 32, 3);
        ppc_add(c, 6, 6, 5);
        for (k = 0; k < 7; k++) ppc_lfs(c, k, 4 * (s32)k, 3);
        for (k = 0; k < 12; k++) ppc_lfs(c, 14 + k, mo[k], 6);
        for (k = 0; k < 3; k++)
        {
            ppc_fmuls(c, 7 + k, 1, 17 + k);
            ppc_put(c, ppc_a(59, 7 + k, 0, 7 + k, 14 + k, 29));
            ppc_put(c, ppc_a(59, 7 + k, 2, 7 + k, 20 + k, 29));
            ppc_fadds(c, 7 + k, 23 + k, 7 + k);
            ppc_fmuls(c, 10 + k, 4, 17 + k);
            ppc_put(c, ppc_a(59, 10 + k, 3, 10 + k, 14 + k, 29));
            ppc_put(c, ppc_a(59, 10 + k, 5, 10 + k, 20 + k, 29));
        }
        ppc_cmpwi(c, 0, 7, 0);
        bfirst = c->pos;
        ppc_put(c, 0x41820000u);
        for (k = 0; k < 6; k++) ppc_put(c, ppc_a(59, 26 + k, 7 + k, 26 + k, 6, 29));
        bstore = ppc_b_fwd(c);
        ppc_patch_here(c, bfirst);
        for (k = 0; k < 6; k++) ppc_fmuls(c, 26 + k, 7 + k, 6);
        ppc_patch_here(c, bstore);
        for (k = 0; k < 6; k++) ppc_stfs(c, 26 + k, 40 + 4 * (s32)k, 3);
        ppc_addi(c, 3, 3, 64);
        ppc_put(c, 0x42000000u | (((top - c->pos) * 4) & 0xFFFCu));
        for (k = 0; k < 18; k++) ppc_lfd(c, 14 + k, 112 + 8 * (s32)k, 1);
        ppc_addi(c, 1, 1, KF);
        ppc_blr(c);
#if defined(CX_JIT_ABI_ELFV1)
        j->mhDesc[0] = (u64)(uintptr_t)kstart;
        j->mhDesc[1] = ((const u64 *)(uintptr_t)helper_addr())[1];
        j->mhDesc[2] = 0;
        *(void **)&j->mhKernel = (void *)j->mhDesc;
#else
        *(void **)&j->mhKernel = (void *)kstart;
#endif
    }
    {
        enum { KF = 224 };
        u32 *kstart = c->buf + c->pos, k, top;
#if defined(CX_JIT_ABI_XBOX)
        ppc_stwu(c, 1, -KF, 1);
#else
        ppc_stdu(c, 1, -KF, 1);
#endif
        for (k = 0; k < 13; k++) ppc_stfd(c, 13 + k, 112 + 8 * (s32)k, 1);
        for (k = 0; k < 13; k++) ppc_lfs(c, k < 12 ? 14 + k : 13, 4 * (s32)k, 3);
        ppc_addi(c, 3, 3, 64);
        ppc_mtctr(c, 4);
        top = c->pos;
        for (k = 0; k < 3; k++) ppc_lfs(c, k, 4 * (s32)k, 3);
        for (k = 0; k < 3; k++)
        {
            u32 m = 14 + 4 * k;
            ppc_fmuls(c, 3, m, 0);
            ppc_fmuls(c, 4, m + 1, 1);
            ppc_put(c, ppc_a(59, 5, m + 2, 3, 2, 29));
            ppc_put(c, ppc_a(59, 6, m + 3, 4, 13, 29));
            ppc_fadds(c, 7, 5, 6);
            ppc_stfs(c, 7, 16 + 4 * (s32)k, 3);
        }
        ppc_addi(c, 3, 3, 32);
        ppc_put(c, 0x42000000u | (((top - c->pos) * 4) & 0xFFFCu));
        for (k = 0; k < 13; k++) ppc_lfd(c, 13 + k, 112 + 8 * (s32)k, 1);
        ppc_addi(c, 1, 1, KF);
        ppc_blr(c);
#if defined(CX_JIT_ABI_ELFV1)
        j->ggsDesc[0] = (u64)(uintptr_t)kstart;
        j->ggsDesc[1] = ((const u64 *)(uintptr_t)helper_addr())[1];
        j->ggsDesc[2] = 0;
        *(void **)&j->ggsKernel = (void *)j->ggsDesc;
#else
        *(void **)&j->ggsKernel = (void *)kstart;
#endif
    }
#if defined(CX_JIT_ABI_ELFV1)
    {
        u64 *desc = (u64 *)j->mem;
        desc[0] = (u64)(uintptr_t)start;
        desc[1] = ((const u64 *)(uintptr_t)helper_addr())[1];
        desc[2] = 0;
        *(void **)&j->enter = (void *)desc;
    }
#else
    *(void **)&j->enter = (void *)start;
#endif
    j->memUsed = (u32)((u8 *)(c->buf + c->pos) - j->mem);
    j->memUsed = (j->memUsed + 63) & ~63u;
    if (j->flushIcache) j->flushIcache(j->mem, j->memUsed);
}

static void patch_branch(CxJit *j, u32 *at, const u32 *to, u32 lk)
{
    s32 off = (s32)((const u8 *)to - (const u8 *)at);
    *at = 0x48000000u | ((u32)off & 0x03FFFFFCu) | lk;
    if (j->flushIcache) j->flushIcache(at, 4);
}

int cx_jit_link(CxJit *j, u32 *site, CxJitBlock *b, u32 fromPc)
{
    CxPpcCode cc, *c = &cc;
    u32 slow = 0, call = 0;
    u32 *entry = b->bodyLinked + (j->entryCheck && j->fwdSkip && fromPc != 0xFFFFFFFFu && b->pc > fromPc ? 3 : 0);
    if (j->memUsed + 256 > j->coldBase) return -1;
    c->buf = (u32 *)(j->mem + j->memUsed);
    c->pos = 0;
    c->cap = 64;
    c->overflow = 0;
    if (!j->entryCheck)
    {
        slow = event_within(c, (s32)b->insns, j->hintSlow ? 14 : 12);
    }
    {
        static const u32 temps[RC_COUNT] = { 0, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12 };
        u32 dst[RC_COUNT], nm = 0, k, i, m, nl = 0, kind;
        s8 held[RC_COUNT];
        const u32 *data = cx_jit_link_data(j, site);
        call = (data[2] & 0xFF) == 0xFE;
        for (i = 0; i < RC_COUNT; i++) held[i] = (s8)((data[i / 4] >> (24 - 8 * (i & 3))) & 0xFF);
        for (k = 0; k < RC_COUNT; k++)
        {
            if (b->entryGuest[k] < 0) continue;
            for (i = 0; i < RC_COUNT && held[i] != b->entryGuest[k]; i++) {}
            if (i == RC_COUNT) nl++;
            else if (i != k) nm++;
        }
        kind = nl ? 2 : nm ? 1 : 0;
        if (kind == 2 && !nm && j->entryCheck && j->linkSuffix)
        {
            u32 s, ok = 1;
            for (s = 0; s < b->nEntryLoads && held[(u32)b->entryLoad[s]] == b->entryGuest[(u32)b->entryLoad[s]]; s++) {}
            for (i = s; i < b->nEntryLoads; i++)
                if (held[(u32)b->entryLoad[i]] == b->entryGuest[(u32)b->entryLoad[i]]) ok = 0;
            if (ok)
            {
                kind = 3;
                j->stats.linkKind[3]++;
                if (j->linkProf)
                {
                    s32 o = (s32)(offsetof(CxJit, linkRun) + 8 * kind);
                    ppc_ld(c, 11, o, JR_JIT);
                    ppc_addi(c, 11, 11, 1);
                    ppc_std(c, 11, o, JR_JIT);
                    patch_branch(j, c->buf + c->pos, b->body + s, 0);
                    c->pos++;
                    if (j->flushIcache) j->flushIcache(c->buf, c->pos * 4);
                    j->memUsed += (c->pos * 4 + 15) & ~15u;
                    patch_branch(j, site, c->buf, call);
                }
                else patch_branch(j, site, b->body + s, call);
                return 0;
            }
        }
        j->stats.linkKind[kind]++;
        nm = 0;
        if (j->linkProf)
        {
            s32 o = (s32)(offsetof(CxJit, linkRun) + 8 * kind);
            ppc_ld(c, 11, o, JR_JIT);
            ppc_addi(c, 11, 11, 1);
            ppc_std(c, 11, o, JR_JIT);
        }
        for (k = 0; k < RC_COUNT; k++)
        {
            if (b->entryGuest[k] < 0) continue;
            for (i = 0; i < RC_COUNT && held[i] != b->entryGuest[k]; i++) {}
            if (i < RC_COUNT && i != k)
            {
                ppc_mr(c, temps[nm], RC_FIRST + i);
                dst[nm++] = k;
            }
        }
        for (m = 0; m < nm; m++) ppc_mr(c, RC_FIRST + dst[m], temps[m]);
        for (k = 0; k < RC_COUNT; k++)
        {
            if (b->entryGuest[k] < 0) continue;
            for (i = 0; i < RC_COUNT && held[i] != b->entryGuest[k]; i++) {}
            if (i == RC_COUNT) ppc_lwz(c, RC_FIRST + k, rc_off(b->entryGuest[k]), JR_CPU);
        }
    }
    if (j->entryCheck && c->pos == 0)
    {
        patch_branch(j, site, entry, call);
        return 0;
    }
    patch_branch(j, c->buf + c->pos, j->entryCheck ? entry : b->bodyLinked, 0);
    c->pos++;
    if (j->entryCheck)
    {
        if (c->overflow) return -1;
        if (j->flushIcache) j->flushIcache(c->buf, c->pos * 4);
        j->memUsed += (c->pos * 4 + 15) & ~15u;
        patch_branch(j, site, c->buf, call);
        return 0;
    }
    ppc_patch_here(c, slow);
    ppc_lis(c, 3, (s32)(s16)(b->pc >> 16));
    ppc_ori(c, 3, 3, b->pc & 0xFFFF);
    patch_branch(j, c->buf + c->pos, j->rtExitR3, 0);
    c->pos++;
    if (c->overflow) return -1;
    if (j->flushIcache) j->flushIcache(c->buf, c->pos * 4);
    j->memUsed += (c->pos * 4 + 15) & ~15u;
    patch_branch(j, site, c->buf, call);
    return 0;
}

u32 *cx_jit_poly_add(CxJit *j, u32 *n, CxJitBlock *b)
{
    u32 *p = (u32 *)(j->mem + j->memUsed), *p0 = p;
    if (!b || n[2] >= CX_JIT_POLY_MAX || j->memUsed + 512 > j->coldBase)
    {
        patch_branch(j, n, j->rtExitR3, 0);
        return NULL;
    }
    if (j->dense & CX_JIT_DENSE_ICXOR)
    {
        p[0] = CX_JIT_IC_XORIS | (b->pc >> 16);
        p[1] = CX_JIT_IC_CMPLWI | (b->pc & 0xFFFF);
        p[2] = 0x40820000u | 12u;
        p += -1;
    }
    else
    {
        p[0] = 0x3C000000u | (b->pc >> 16);
        p[1] = 0x60000000u | (b->pc & 0xFFFF);
        p[2] = CX_JIT_IC_SET;
        p[3] = 0x40820000u | 12u;
    }
    p[4] = 0;
    p[5] = n[1];
    patch_branch(j, p + 6, j->rtPolyReq, 1);
    p[7] = n[1];
    p[8] = n[2] + 1;
    j->memUsed += (j->dense & CX_JIT_DENSE_ICXOR) ? 32 : 48;
    if (cx_jit_link(j, p + 4, b, 0xFFFFFFFFu))
    {
        patch_branch(j, p + 4, j->rtExitR3, 0);
        if (j->flushIcache) j->flushIcache(p0, 36);
        patch_branch(j, n, j->rtExitR3, 0);
        return NULL;
    }
    if (j->flushIcache) j->flushIcache(p0, 36);
    patch_branch(j, n, p0, 0);
    return p + 4;
}

void cx_jit_unlink(CxJit *j, u32 *site)
{
    patch_branch(j, site, j->rtLinkReq, 1);
}

const u32 *cx_jit_link_data(const CxJit *j, const u32 *site)
{
    return (const u32 *)(j->mem + site[1]);
}

void cx_jit_site_to_chain(CxJit *j, u32 *site)
{
    patch_branch(j, site, j->rtExitData, 1);
}

static int is_idle_loop_at(const u8 *ram, u32 phys, u32 pc, u32 n, int calls, u32 *getter)
{
    const u8 *code = ram + phys;
    u32 written = 0, readOk, k, last, nGet = 0;
    u32 writes[CX_JIT_MAX_INSNS], reads[CX_JIT_MAX_INSNS];
    if (getter) *getter = 0;
    if (n < 2 || n > 8) return 0;
    last = cx_load_be32(code + (n - 1) * 4);
    if ((last >> 26) != 16 || (last & 3) || !(last & (4u << 21))) return 0;
    if ((s32)(s16)(last & 0xFFFC) != -(s32)((n - 1) * 4)) return 0;
    for (k = 0; k + 1 < n; k++)
    {
        u32 op = cx_load_be32(code + k * 4), pri = op >> 26;
        u32 d = (op >> 21) & 31, a = (op >> 16) & 31, b = (op >> 11) & 31, xo = (op >> 1) & 1023;
        writes[k] = reads[k] = 0;
        switch (pri)
        {
        case 32: case 34: case 40: case 42:
            if (a == d) return 0;
            writes[k] = 1u << d;
            reads[k] = a ? 1u << a : 0;
            break;
        case 10: case 11:
            reads[k] = 1u << a;
            break;
        case 28:
        case 21:
            writes[k] = 1u << a;
            reads[k] = 1u << d;
            break;
        case 14:
            if (!calls) return 0;
            writes[k] = 1u << d;
            reads[k] = a ? 1u << a : 0;
            break;
        case 18:
        {
            u32 t, tPhys, i;
            if (!calls || nGet || (op & 3) != 1) return 0;
            t = pc + k * 4 + (u32)(((s32)(op << 6)) >> 6 & ~3);
            tPhys = phys + (t - pc);
            if ((t & 3) || tPhys + 16 > CX_RAM_SIZE) return 0;
            for (i = 0; i < 4; i++)
            {
                u32 g = cx_load_be32(ram + tPhys + i * 4), gp = g >> 26, gd = (g >> 21) & 31, ga = (g >> 16) & 31;
                if (g == 0x4E800020u) break;
                if ((gp != 32 && gp != 34 && gp != 40 && gp != 42) || ga == gd || i == 3) return 0;
                writes[k] |= 1u << gd;
                if (ga && !(writes[k] & (1u << ga))) reads[k] |= 1u << ga;
            }
            if (i == 0) return 0;
            nGet = i + 1;
            break;
        }
        case 31:
            if (xo == 0 || xo == 32)
            {
                reads[k] = (1u << a) | (1u << b);
                break;
            }
            if (calls && (xo == 40 || xo == 266) && !(op & 1))
            {
                writes[k] = 1u << d;
                reads[k] = (1u << a) | (1u << b);
                break;
            }
            return 0;
        default:
            return 0;
        }
    }
    for (k = 0; k + 1 < n; k++) written |= writes[k];
    readOk = ~written;
    for (k = 0; k + 1 < n; k++)
    {
        if (reads[k] & ~readOk) return 0;
        readOk |= writes[k];
    }
    if (getter) *getter = nGet;
    return 1;
}

static int is_cache_loop(const u8 *code, u32 pc, u32 *reg, s32 *step)
{
    u32 a = cx_load_be32(code), b2 = cx_load_be32(code + 4), c3 = cx_load_be32(code + 8), xo = (a >> 1) & 0x3FF, rb;
    if ((pc & 0xFFF) + 12 > 0x1000) return 0;
    if ((a >> 26) != 31 || (a & 1) || ((a >> 16) & 31) != 0) return 0;
    if (xo != 54 && xo != 86 && xo != 470 && xo != 246 && xo != 278) return 0;
    rb = (a >> 11) & 31;
    if ((b2 >> 26) != 14 || ((b2 >> 21) & 31) != rb || ((b2 >> 16) & 31) != rb) return 0;
    if (c3 != 0x4200FFF8u) return 0;
    *reg = rb;
    *step = (s32)(s16)(b2 & 0xFFFF);
    return 1;
}

static void emit_cache_loop(Gen *g, u32 reg, s32 step, u32 first)
{
    CxPpcCode *c = &g->c;
    u32 normal[3], nn = 0, k, rb, ctr;
    RegState saved;
    rb = rc_reg(g, reg);
    ctr = rc_reg(g, G_CTR);
    if (((first >> 1) & 0x3FF) == 470)
    {
        ppc_lwz(c, 3, (s32)offsetof(CxGekko, msr), JR_CPU);
        test_mask(c, 4, 3, CX_MSR_PR);
        normal[nn++] = ppc_bc_fwd(c, 4, 0, PPC_EQ);
    }
    ppc_clrldi(c, 7, ctr, 32);
    ppc_cmpldi(c, 0, 7, 0);
    normal[nn++] = ppc_bc_fwd(c, 12, 0, PPC_EQ);
    ppc_put(c, (7u << 26) | (6u << 21) | (7u << 16) | 3u);
    if (s_down)
    {
        ppc_cmpd(c, 0, JR_CYC, 6);
        normal[nn++] = ppc_bc_fwd(c, 12, 0, PPC_LT);
        ppc_subf(c, 6, 6, JR_CYC);
    }
    else
    {
    ppc_add(c, 6, 6, JR_CYC);
    ppc_cmpld(c, 0, 6, JR_NEXT);
    normal[nn++] = ppc_bc_fwd(c, 12, 0, PPC_GT);
    }
    saved = g->rs;
    ppc_put(c, (7u << 26) | (8u << 21) | (7u << 16) | ((u32)step & 0xFFFF));
    ppc_add(c, rb, rb, 8);
    rc_dirty(g, rb);
    ppc_li(c, ctr, 0);
    rc_dirty(g, ctr);
    ppc_mr(c, JR_CYC, 6);
    exit_to(g, g->blockPc + 12);
    g->rs = saved;
    for (k = 0; k < nn; k++) ppc_patch_here(c, normal[k]);
}

static void emit_hle_c(Gen *g, u32 pc, u64 fn)
{
    rc_flush(g);
    rc_reset_pins(g);
    g->kmask = 0;
    guards_reset(g);
    g->lrKnown = 0;
    call_helper_fn(g, pc, fn);
    rc_reload_pins(g);
    exit_branch(g, ppc_bc_fwd(&g->c, 4, 0, PPC_EQ));
    g->j->stats.hleCalls++;
}

static void emit_hle_c_ret(Gen *g, u32 pc, u64 fn)
{
    CxPpcCode *c = &g->c;
    u32 at, lr;
    if (!g->j->hleRet)
    {
        emit_hle_c(g, pc, fn);
        return;
    }
    rc_flush(g);
    rc_reset_pins(g);
    g->kmask = 0;
    guards_reset(g);
    g->lrKnown = 0;
    call_helper_fn(g, pc, fn);
    rc_reload_pins(g);
    lr = src_reg(g, G_LR);
    at = ppc_bc_fwd(c, 12, 0, PPC_EQ);
    ppc_rlwinm(c, 3, lr, 0, 0, 29);
    exit_to_reg_ret(g, 3, 1);
    ppc_patch_here(c, at);
    g->j->stats.hleCalls++;
}

static const u32 s_psmtxConcat[51] = {
    0x9421FFC0u, 0xE0030000u, 0xD9C10008u, 0xE0C40000u, 0x3CC0803Du, 0xE0E40008u,
    0xD9E10010u, 0x38C69568u, 0xDBE10028u, 0xE1040010u, 0x11860018u, 0xE0430010u,
    0x11A70018u, 0xE3E60000u, 0x11C60098u, 0xE1240018u, 0x11E70098u, 0xE0230008u,
    0x1188601Eu, 0xE0630018u, 0x11C8709Eu, 0xE1440020u, 0x11A9681Eu, 0xE1640028u,
    0x11E9789Eu, 0xE0830020u, 0xE0A30028u, 0x118A605Cu, 0x11AB685Cu, 0x11CA70DCu,
    0x11EB78DCu, 0xF1850000u, 0x10460118u, 0x11BF685Eu, 0x10070118u, 0xF1C50010u,
    0x11FF78DEu, 0xF1A50008u, 0x1048111Eu, 0x1009011Eu, 0x104A115Cu, 0xC9C10008u,
    0xF1E50018u, 0x100B015Cu, 0xF0450020u, 0x101F015Eu, 0xC9E10010u, 0xF0050028u,
    0xCBE10028u, 0x38210040u, 0x4E800020u,
};

const u32 *cx_jit_hle_concat_words(void) { return s_psmtxConcat; }

static int hle_concat_match(const u8 *code, u32 pc, u32 *table)
{
    u32 k;
    if ((pc & 0xFFF) + 51 * 4 > 0x1000) return 0;
    for (k = 0; k < 51; k++)
    {
        u32 w = cx_load_be32(code + 4 * k), e = s_psmtxConcat[k];
        if (k == 4 || k == 7) { w &= 0xFFFF0000u; e &= 0xFFFF0000u; }
        if (w != e) return 0;
    }
    *table = ((u32)(s32)(s16)(cx_load_be32(code + 16) & 0xFFFF) << 16) + (u32)(s32)(s16)(cx_load_be32(code + 28) & 0xFFFF);
    return 1;
}

static const u32 s_memcpy[20] = {
    0x7C041840u, 0x41800028u, 0x3884FFFFu, 0x38C3FFFFu, 0x38A50001u, 0x4800000Cu, 0x8C040001u, 0x9C060001u, 0x34A5FFFFu, 0x4082FFF4u,
    0x4E800020u, 0x7C842A14u, 0x7CC32A14u, 0x38A50001u, 0x4800000Cu, 0x8C04FFFFu, 0x9C06FFFFu, 0x34A5FFFFu, 0x4082FFF4u, 0x4E800020u,
};

static const u32 s_sqrt[137] = {
    0x9421FFE0u, 0xD8210008u, 0x80C10008u, 0x8001000Cu, 0x54C30056u, 0x3C638010u, 0x28030000u, 0x40820014u,
    0xFC21087Au, 0x38000021u, 0x900D8FC0u, 0x480001F0u, 0x2C060000u, 0x41810030u, 0x54C3007Eu, 0x7C031B79u,
    0x40820008u, 0x480001D8u, 0x2C060000u, 0x40800018u, 0x3C60804Eu, 0x38000021u, 0x900D8FC0u, 0xC0231858u,
    0x480001BCu, 0x7CC3A671u, 0x40820050u, 0x48000014u, 0x5404AAFEu, 0x5400A814u, 0x7CC62378u, 0x3863FFEBu,
    0x2C060000u, 0x4182FFECu, 0x38E00000u, 0x4800000Cu, 0x54C6083Cu, 0x38E70001u, 0x54C402D7u, 0x4182FFF4u,
    0x20870020u, 0x38A7FFFFu, 0x7C042430u, 0x7C003830u, 0x7C651850u, 0x7CC62378u, 0x3883FC01u, 0x54C5033Eu,
    0x548407FFu, 0x64A50010u, 0x41820014u, 0x54040FFEu, 0x7C000214u, 0x7C842A14u, 0x7CA52214u, 0x54040FFEu,
    0x7C000214u, 0x7C842A14u, 0x39200000u, 0x7CA52214u, 0x39600000u, 0x39400000u, 0x39800000u, 0x3CC00020u,
    0x48000030u, 0x7C8B3214u, 0x7C042800u, 0x41810010u, 0x7D643214u, 0x7CA42850u, 0x7D8C3214u, 0x54040FFEu,
    0x7C000214u, 0x7C842A14u, 0x54C6F87Eu, 0x7CA52214u, 0x28060000u, 0x4082FFD0u, 0x3CC08000u, 0x4800006Cu,
    0x7C0B2800u, 0x7D675B78u, 0x7D093214u, 0x41800010u, 0x40820044u, 0x7C080040u, 0x4181003Cu, 0x55040000u,
    0x7D283214u, 0x3C848000u, 0x28040000u, 0x40820010u, 0x55240001u, 0x40820008u, 0x396B0001u, 0x7C004040u,
    0x7CA72850u, 0x40800008u, 0x38A5FFFFu, 0x7C080050u, 0x7D4A3214u, 0x54040FFEu, 0x7C000214u, 0x7C842A14u,
    0x54C6F87Eu, 0x7CA52214u, 0x28060000u, 0x4082FF94u, 0x7CA00379u, 0x41820030u, 0xC8028920u, 0x3C0A0001u,
    0x2800FFFFu, 0xD8010010u, 0xD8010010u, 0x40820010u, 0x39400000u, 0x398C0001u, 0x4800000Cu, 0x554007FEu,
    0x7D4A0214u, 0x558007FEu, 0x7D840E70u, 0x2C000001u, 0x5545F87Eu, 0x3C843FE0u, 0x40820008u, 0x64A58000u,
    0x3803FC01u, 0x90A10014u, 0x7C000E70u, 0x5400A016u, 0x7C840214u, 0x90810010u, 0xC8210010u, 0x38210020u,
    0x4E800020u,
};

static const u32 s_mk5b564[88] = {
    0x9421FFD0u, 0xBF410018u, 0x81430000u, 0x38600000u, 0xA1050012u, 0xA1250010u, 0x80840004u, 0x800A0018u,
    0x81650018u, 0xC0028634u, 0x7D0903A6u, 0x2C080000u, 0x40810028u, 0x7D4B1A2Eu, 0x38630002u, 0x1D4A0003u,
    0x554A103Au, 0x7D445214u, 0xD00A0000u, 0xD00A0004u, 0xD00A0008u, 0x4200FFE0u, 0x8162862Cu, 0x39400000u,
    0x80628630u, 0x91610008u, 0x9061000Cu, 0x3BA10008u, 0x480000D8u, 0x5543043Eu, 0x81850018u, 0x5463083Cu,
    0x39600000u, 0x7D8C1A2Eu, 0x1D8C0003u, 0x558C103Au, 0x7F646214u, 0x480000A4u, 0x556C043Eu, 0xC01B0000u,
    0x1F8C000Cu, 0x396B0001u, 0x558C103Au, 0x7C27642Eu, 0x3B9C0004u, 0x7F86E02Eu, 0x7F43E22Eu, 0x575C04DEu,
    0x575F0420u, 0x1F9C000Cu, 0x575E0462u, 0x7FFF7E70u, 0x7FDE7670u, 0x7F80E214u, 0x57FF103Au, 0xC09C0000u,
    0x57DE103Au, 0x7C5DFC2Eu, 0x575F04A4u, 0x7FFF6E70u, 0xC0BC0004u, 0xEC8400B2u, 0x7C7DF42Eu, 0x57FF103Au,
    0xC0DC0008u, 0x7C5DFC2Eu, 0xECA500F2u, 0xEC04007Au, 0xECC600B2u, 0xD01B0000u, 0x7C27642Eu, 0xC01B0004u,
    0xEC05007Au, 0xD01B0004u, 0x7C27642Eu, 0xC01B0008u, 0xEC06007Au, 0xD01B0008u, 0x556C043Eu, 0x7C0C4800u,
    0x4180FF58u, 0x394A0001u, 0x5543043Eu, 0x7C034000u, 0x4180FF24u, 0xBB410018u, 0x38210030u, 0x4E800020u,
};

static const u32 s_ndJudge[35] = {
    0x9421FFE0u, 0x7C0802A6u, 0x90010024u, 0x39610020u, 0x480E3FEDu, 0x7C9D2378u, 0x7CBE2B78u, 0x28030000u,
    0x4182000Cu, 0x83E30008u, 0x48000040u, 0x3BE00000u, 0x48000038u, 0x7FC4F378u, 0x7FACEB78u, 0x7D8903A6u,
    0x4E800421u, 0x28030000u, 0x41820008u, 0x48000028u, 0x7FE3FB78u, 0x281F0000u, 0x4182000Cu, 0x83FF0008u,
    0x48000008u, 0x3BE00000u, 0x28030000u, 0x4082FFC8u, 0x38600000u, 0x39610020u, 0x480E3FD1u, 0x80010024u,
    0x7C0803A6u, 0x38210020u, 0x4E800020u,
};

static int ndjudge_match(const u8 *code, u32 pc)
{
    u32 k;
    if ((pc & 0xFFF) + 35 * 4 > 0x1000) return 0;
    for (k = 0; k < 35; k++)
    {
        u32 w = cx_load_be32(code + 4 * k), e = s_ndJudge[k];
        if (k == 4 || k == 30) { w &= 0xFC000003u; e &= 0xFC000003u; }
        if (w != e) return 0;
    }
    return 1;
}

static const u32 s_fpcDwHandler[21] = {
    0x9421FFF0u, 0x7C0802A6u, 0x90010014u, 0x93E1000Cu, 0x93C10008u, 0x7C7E1B78u, 0x7C9F2378u, 0x48200EA5u,
    0x7FE3FB78u, 0x7FCCF378u, 0x7D8903A6u, 0x4E800421u, 0x7C7F1B78u, 0x48200EBDu, 0x7FE3FB78u, 0x83E1000Cu,
    0x83C10008u, 0x80010014u, 0x7C0803A6u, 0x38210010u, 0x4E800020u,
};

static int drawskip_match(const u8 *code, u32 pc)
{
    u32 k;
    if ((pc & 0xFFF) + 21 * 4 > 0x1000) return 0;
    for (k = 0; k < 21; k++)
    {
        u32 w = cx_load_be32(code + 4 * k), e = s_fpcDwHandler[k];
        if (k == 7 || k == 13) { w &= 0xFC000003u; e &= 0xFC000003u; }
        if (w != e) return 0;
    }
    return 1;
}

static int drawhold_match(const u8 *code)
{
    u32 k;
    for (k = 0; k < g_cxDrawHold[0]; k++)
        if (cx_load_be32(code + 4 * k) != g_cxDrawHold[1 + k]) return 0;
    CX_INFO("[jit] a picture built over several steps: its count found");
    return 1;
}

static int drawprep_match(CxJit *j, const u8 *ram, u32 phys, u32 pc)
{
    u32 k, i;
    for (i = 0; i < 5; i++)
    {
        const u32 *p = g_cxDrawPrep[i];
        if (cx_load_be32(ram + phys) != p[1] || phys + 4 * p[0] > CX_RAM_SIZE) continue;
        for (k = 1; k < p[0]; k++)
        {
            u32 w = cx_load_be32(ram + phys + 4 * k), e = p[1 + k];
            if ((e & 0xFC000003u) == 0x48000001u) { w &= 0xFC000003u; e &= 0xFC000003u; }
            if (w != e) break;
        }
        if (k < p[0]) continue;
        if (j->prepAt[i] != pc) CX_INFO("[jit] what the draw call needs (%u of 5) is prepared at %08X", i + 1, pc);
        j->prepAt[i] = pc;
        return 1;
    }
    return 0;
}

static int drawfill_match(const u8 *ram, u32 phys, u32 pc)
{
    u32 k, i;
    for (i = 0; i < 4 && g_cxDrawFill[i]; i++)
    {
        const u32 *p = g_cxDrawFill[i];
        const u32 count = p[0] & 0xFFFFu;
        if (cx_load_be32(ram + phys) != p[1] || phys + 4 * count > CX_RAM_SIZE) continue;
        for (k = 1; k < count; k++)
        {
            u32 w = cx_load_be32(ram + phys + 4 * k), e = p[1 + k];
            if ((e & 0xFC000003u) == 0x48000001u) { w &= 0xFC000003u; e &= 0xFC000003u; }
            if (w != e) break;
        }
        if (k < count) continue;
        if (g_cxDrawFillPc[i] != pc) CX_INFO("[jit] the draw call after %08X is not left out%s", pc, p[0] >> 16 ? " when it asks for a picture" : "");
        g_cxDrawFillPc[i] = pc;
        return 1;
    }
    return 0;
}

static int drawfn_match(const u8 *ram, u32 phys)
{
    u32 k, n = g_cxDrawFn[0];
    if (cx_load_be32(ram + phys) != g_cxDrawFn[1] || phys + 4 * n > CX_RAM_SIZE) return 0;
    for (k = 1; k < n; k++)
    {
        u32 w = cx_load_be32(ram + phys + 4 * k), e = g_cxDrawFn[1 + k];
        if (g_cxDrawStep && ((e >> 26) == 15 || (e >> 26) == 14) && ((e >> 16) & 31) != 1) { w >>= 16; e >>= 16; }
        else if ((e & 0xFC000003u) == 0x48000001u) { w &= 0xFC000003u; e &= 0xFC000003u; }
        else if ((e >> 26) >= 32 && ((e >> 16) & 31) == 13) { w >>= 16; e >>= 16; }
        if (w != e) return 0;
    }
    CX_INFO("[jit] the game's %s at %08X", g_cxDrawStep ? "end of a step" : "draw call", 0x80000000u + phys);
    return 1;
}

static int sqrt_match(const u8 *code)
{
    u32 k;
    for (k = 0; k < 137; k++)
    {
        u32 w = cx_load_be32(code + 4 * k), e = s_sqrt[k], op = e >> 26;
        if (w == e) continue;
        if ((op == 14 || op == 15 || op == 32 || op == 34 || op == 36 || op == 40 || op == 48 || op == 50 ||
             op == 52 || op == 54) && (w >> 16) == (e >> 16))
            continue;
        return 0;
    }
    return 1;
}

static const u32 s_gxLoadPosMtxImm[20] = {
    0x3CA0CC01u, 0x38000010u, 0x5484103Au, 0x98058000u, 0x6480000Bu, 0x90058000u, 0x38858000u, 0xE0A30000u,
    0xE0830008u, 0xE0630010u, 0xE0430018u, 0xE0230020u, 0xE0030028u, 0xF0A40000u, 0xF0840000u, 0xF0640000u,
    0xF0440000u, 0xF0240000u, 0xF0040000u, 0x4E800020u,
};

static const u32 s_yieldWii[15] = { 0x9421FFF0u, 0x7C0802A6u, 0x90010014u, 0x93E1000Cu, 0, 0x7C7F1B78u, 0x38600001u, 0,
                                    0x7FE3FB78u, 0, 0x80010014u, 0x83E1000Cu, 0x7C0803A6u, 0x38210010u, 0x4E800020u };

static int hle_yield_select_wii(const u8 *ram, u32 sp, s32 *bitsOff, s32 *lockOff, u32 *queues)
{
    u32 k, op, hi[32];
    memset(hi, 0, sizeof(hi));
    *lockOff = *bitsOff = 0x7FFFFFFF;
    *queues = 0;
    for (k = 0; k < 64; k++)
    {
        op = cx_load_be32(ram + sp + 4 * k);
        if ((op & 0xFC1F0000u) == 0x3C000000u) hi[(op >> 21) & 31] = (op << 16) | 1;
        else if ((op & 0xFC000000u) == 0x38000000u && ((op >> 16) & 31) && (hi[(op >> 16) & 31] & 1) && !*queues)
        {
            u32 a = (hi[(op >> 16) & 31] & ~0xFFFFu) + (u32)(s32)(s16)(op & 0xFFFF);
            if (a >= 0x80004000u && !(a & 7)) *queues = a;
        }
        if ((op & 0xFC1F0000u) == 0x800D0000u && *lockOff == 0x7FFFFFFF) *lockOff = (s32)(s16)(op & 0xFFFF);
        if ((op & 0xFC00FFFFu) == 0x7C000034u && ((op >> 21) & 31) == ((op >> 16) & 31) && k >= 2 && *bitsOff == 0x7FFFFFFF)
        {
            u32 r = (op >> 21) & 31, j2;
            for (j2 = k - 1; j2 + 3 >= k && j2 > 0; j2--)
            {
                u32 o2 = cx_load_be32(ram + sp + 4 * j2);
                if ((o2 & 0xFFFF0000u) == (0x800D0000u | r << 21)) { *bitsOff = (s32)(s16)(o2 & 0xFFFF); break; }
            }
        }
    }
    return *queues && *lockOff != 0x7FFFFFFF && *bitsOff != 0x7FFFFFFF;
}

static int hle_yield_match(const u8 *ram, u32 phys, u32 pc, s32 *bitsOff, s32 *lockOff, u32 *queues)
{
    static const u32 w[15] = { 0x7C0802A6u, 0x90010004u, 0x9421FFF0u, 0x93E1000Cu, 0, 0x3BE30000u, 0x38600001u, 0,
                               0x7FE3FB78u, 0, 0x80010014u, 0x83E1000Cu, 0x38210010u, 0x7C0803A6u, 0x4E800020u };
    const u8 *code = ram + phys;
    u32 k, sel, sp, op;
    s32 off;
    int wii = 1;
    if ((pc & 0xFFF) + 15 * 4 > 0x1000 || phys + 60 > CX_RAM_SIZE) return 0;
    for (k = 0; k < 15 && wii; k++)
    {
        op = cx_load_be32(code + 4 * k);
        if (s_yieldWii[k] ? op != s_yieldWii[k] : (op & 0xFC000003u) != 0x48000001u) wii = 0;
    }
    if (wii)
    {
        op = cx_load_be32(code + 28);
        off = (s32)(op & 0x03FFFFFCu);
        if (off & 0x02000000) off -= 0x04000000;
        sel = pc + 28 + (u32)off;
        sp = sel & 0x01FFFFFFu;
        if ((sel & 0xFE000000u) != 0x80000000u || sp + 64 * 4 > CX_RAM_SIZE) return 0;
        return hle_yield_select_wii(ram, sp, bitsOff, lockOff, queues);
    }
    for (k = 0; k < 15; k++)
    {
        op = cx_load_be32(code + 4 * k);
        if (w[k] ? op != w[k] : (op & 0xFC000003u) != 0x48000001u) return 0;
    }
    op = cx_load_be32(code + 28);
    off = (s32)(op & 0x03FFFFFCu);
    if (off & 0x02000000) off -= 0x04000000;
    sel = pc + 28 + (u32)off;
    sp = (sel & 0x01FFFFFFu);
    if ((sel & 0xFE000000u) != 0x80000000u || sp + 64 * 4 > CX_RAM_SIZE) return 0;
    *lockOff = *bitsOff = 0x7FFFFFFF;
    *queues = 0;
    for (k = 0; k < 64; k++)
    {
        op = cx_load_be32(ram + sp + 4 * k);
        if ((op & 0xFFFF0000u) == 0x3C800000u && !*queues) *queues = op << 16;
        else if ((op & 0xFFFF0000u) == 0x3BE40000u && (*queues & 0xFFFF) == 0 && *queues)
            *queues = (*queues + (u32)(s32)(s16)(op & 0xFFFF)) | 1;
        if ((op & 0xFC1F0000u) == 0x800D0000u && *lockOff == 0x7FFFFFFF) *lockOff = (s32)(s16)(op & 0xFFFF);
        if (op == 0x7C840034u && k >= 2)
        {
            u32 j2;
            for (j2 = k - 1; j2 + 3 >= k && j2 > 0; j2--)
            {
                u32 o2 = cx_load_be32(ram + sp + 4 * j2);
                if ((o2 & 0xFFFF0000u) == 0x808D0000u) { *bitsOff = (s32)(s16)(o2 & 0xFFFF); break; }
            }
            break;
        }
    }
    if (!(*queues & 1)) return 0;
    *queues &= ~1u;
    return *lockOff != 0x7FFFFFFF && *bitsOff != 0x7FFFFFFF;
}

static int hle_words_match(const u8 *code, u32 pc, const u32 *w, u32 n)
{
    u32 k;
    if ((pc & 0xFFF) + n * 4 > 0x1000) return 0;
    for (k = 0; k < n; k++)
    {
        u32 d = cx_load_be32(code + 4 * k) ^ w[k];
        if (d && ((d & 0xFC000003u) || (w[k] & 0xFC000003u) != 0x48000001u)) return 0;
    }
    return 1;
}

static void hle_fmuls(CxPpcCode *c, u32 d, u32 a, u32 cc) { fp_a(c, 59, d, a, 0, cc, 25); }
static void hle_fmadds(CxPpcCode *c, u32 d, u32 a, u32 cc, u32 b) { fp_a(c, 59, d, a, b, cc, 29); }

#define HLE_PS(fr, half, h) ppc_stfd(c, (h), (s32)((half) ? offsetof(CxGekko, ps1) : offsetof(CxGekko, ps0)) + 8 * (fr), JR_CPU)

static void emit_hle_concat(Gen *g, u32 table, u32 insns)
{
    CxPpcCode *c = &g->c;
    u32 fb[8], nf = 0, k, i, j, h[3];
    static const u32 guest[3] = { 3, 4, 5 };
    RegState saved;
    for (k = 0; k < 3; k++) h[k] = src_reg(g, guest[k]);
    ppc_lwz(c, 6, (s32)offsetof(CxGekko, msr), JR_CPU);
    test_mask(c, 7, 6, CX_MSR_FP);
    fb[nf++] = ppc_bc_fwd(c, 12, 0, PPC_EQ);
    ppc_lwz(c, 6, (s32)(offsetof(CxGekko, spr) + 4 * CX_SPR_GQR0), JR_CPU);
    ppc_cmpwi(c, 0, 6, 0);
    fb[nf++] = ppc_bc_fwd(c, 4, 0, PPC_EQ);
    ppc_lwz(c, 6, (s32)(offsetof(CxGekko, spr) + 4 * CX_SPR_HID2), JR_CPU);
    ppc_li32u(c, 7, CX_HID2_LSQE | CX_HID2_PSE);
    ppc_and(c, 6, 6, 7);
    ppc_cmplw(c, 0, 6, 7);
    fb[nf++] = ppc_bc_fwd(c, 4, 0, PPC_EQ);
    ppc_li32u(c, 7, CX_RAM_ALLOC - 48);
    for (k = 0; k < 3; k++)
    {
        ppc_rlwinm(c, 8 + k, h[k], 0, 2, 31);
        ppc_cmplw(c, 0, 8 + k, 7);
        fb[nf++] = ppc_bc_fwd(c, 12, 0, PPC_GT);
    }
    for (k = 0; k < 3; k++) ppc_add(c, 8 + k, 8 + k, JR_RAM);
    ppc_li32u(c, 11, table & 0x3FFFFFFFu);
    ppc_add(c, 11, 11, JR_RAM);
    for (k = 0; k < 12; k++) ppc_lfs(c, k, (s32)(4 * k), 9);
    ppc_lfs(c, 12, 0, 11);
    ppc_lfs(c, 13, 4, 11);
    for (i = 0; i < 3; i++)
    {
        for (k = 0; k < 4; k++) ppc_lfs(c, 14 + k, (s32)(16 * i + 4 * k), 8);
        for (j = 0; j < 4; j++) hle_fmuls(c, 18 + j, j, 14);
        for (j = 0; j < 4; j++) hle_fmadds(c, 18 + j, 4 + j, 15, 18 + j);
        for (j = 0; j < 4; j++) hle_fmadds(c, 18 + j, 8 + j, 16, 18 + j);
        for (j = 2; j < 4; j++) hle_fmadds(c, 18 + j, 12 + (j - 2), 17, 18 + j);
        for (j = 0; j < 4; j++) ppc_stfs(c, 18 + j, (s32)(16 * i + 4 * j), 10);
        if (i == 0)
        {
            HLE_PS(12, 0, 18); HLE_PS(12, 1, 19); HLE_PS(13, 0, 20); HLE_PS(13, 1, 21);
            HLE_PS(1, 0, 16); HLE_PS(1, 1, 17);
        }
        else if (i == 1)
        {
            HLE_PS(14, 1, 19); HLE_PS(15, 1, 21);
            HLE_PS(3, 0, 16); HLE_PS(3, 1, 17);
        }
        else
        {
            HLE_PS(2, 0, 18); HLE_PS(2, 1, 19); HLE_PS(0, 0, 20); HLE_PS(0, 1, 21);
            HLE_PS(4, 0, 14); HLE_PS(4, 1, 15); HLE_PS(5, 0, 16); HLE_PS(5, 1, 17);
        }
    }
    for (k = 0; k < 12; k++) HLE_PS(6 + k / 2, k & 1, k);
    HLE_PS(31, 1, 13);
    card_mark(g, h[2], 0);
    card_mark(g, h[2], 44);
    if (g->j->linkProf)
    {
        ppc_ld(c, 11, (s32)offsetof(CxJit, hleRuns), JR_JIT);
        ppc_addi(c, 11, 11, 1);
        ppc_std(c, 11, (s32)offsetof(CxJit, hleRuns), JR_JIT);
    }
    saved = g->rs;
    {
        u32 r6 = dst_reg(g, 6), lr;
        ppc_li32u(c, r6, table);
        rc_dirty(g, r6);
        lr = src_reg(g, G_LR);
        ppc_rlwinm(c, 3, lr, 0, 0, 29);
        g->pending = insns;
        exit_to_reg_ret(g, 3, 1);
        g->pending = 0;
    }
    g->rs = saved;
    g->j->stats.hleCalls++;
    for (k = 0; k < nf; k++) ppc_patch_here(c, fb[k]);
}

static const u32 s_m44[37] = {
    0x9421FFE8u, 0xBFA1000Cu, 0x3BC40010u, 0x3BE50004u, 0x39840020u, 0x38C50008u, 0x38E40030u, 0x3905000Cu,
    0x39200000u, 0x3BA00004u, 0x55202036u, 0x7FA903A6u, 0x39490001u, 0x7D601A14u, 0x39200000u, 0x7DA9F42Eu,
    0x7C1F042Eu, 0x7D69242Eu, 0x7D45042Eu, 0xEDAD0032u, 0x7D89642Eu, 0x7D26042Eu, 0xED6B6ABAu, 0x7C093C2Eu,
    0x7DA8042Eu, 0xED8C5A7Au, 0x39290004u, 0xEC00637Au, 0xD00B0000u, 0x396B0004u, 0x4200FFC4u, 0x7D495378u,
    0x2C090003u, 0x4081FFA0u, 0xBBA1000Cu, 0x38210018u, 0x4E800020u,
};

const u32 *cx_jit_hle_m44_words(void) { return s_m44; }

static void emit_hle_m44(Gen *g)
{
    CxPpcCode *c = &g->c;
    u32 fb[8], nf = 0, k, i, j, h[3];
    static const u32 guest[3] = { 4, 5, 3 };
    RegState saved;
    for (k = 0; k < 3; k++) h[k] = src_reg(g, guest[k]);
    ppc_lwz(c, 6, (s32)offsetof(CxGekko, msr), JR_CPU);
    test_mask(c, 7, 6, CX_MSR_FP);
    fb[nf++] = ppc_bc_fwd(c, 12, 0, PPC_EQ);
    ppc_li32u(c, 7, CX_RAM_ALLOC - 64);
    for (k = 0; k < 3; k++)
    {
        ppc_rlwinm(c, 8 + k, h[k], 0, 2, 31);
        ppc_cmplw(c, 0, 8 + k, 7);
        fb[nf++] = ppc_bc_fwd(c, 12, 0, PPC_GT);
    }
    for (k = 0; k < 2; k++)
    {
        ppc_subf(c, 6, 8 + k, 10);
        ppc_addi(c, 6, 6, 63);
        ppc_cmplwi(c, 0, 6, 126);
        fb[nf++] = ppc_bc_fwd(c, 4, 0, PPC_GT);
    }
    for (k = 0; k < 3; k++) ppc_add(c, 8 + k, 8 + k, JR_RAM);
    for (k = 0; k < 16; k++) ppc_lfs(c, k, (s32)(4 * k), 8);
    for (i = 0; i < 4; i++)
    {
        for (k = 0; k < 4; k++) ppc_lfs(c, 16 + k, (s32)(16 * i + 4 * k), 9);
        for (j = 0; j < 4; j++) hle_fmuls(c, 20 + j, 4 + j, 17);
        for (j = 0; j < 4; j++) hle_fmadds(c, 20 + j, j, 16, 20 + j);
        if (i == 3) HLE_PS(11, 0, 23), HLE_PS(11, 1, 23);
        for (j = 0; j < 4; j++) hle_fmadds(c, 20 + j, 8 + j, 18, 20 + j);
        if (i == 3) HLE_PS(12, 0, 23), HLE_PS(12, 1, 23);
        for (j = 0; j < 4; j++) hle_fmadds(c, 20 + j, 12 + j, 19, 20 + j);
        for (j = 0; j < 4; j++) ppc_stfs(c, 20 + j, (s32)(16 * i + 4 * j), 10);
    }
    HLE_PS(0, 0, 23); HLE_PS(0, 1, 23);
    HLE_PS(9, 0, 18); HLE_PS(9, 1, 18);
    HLE_PS(10, 0, 16); HLE_PS(10, 1, 16);
    HLE_PS(13, 0, 19); HLE_PS(13, 1, 19);
    card_mark(g, h[2], 0);
    card_mark(g, h[2], 60);
    if (g->j->linkProf)
    {
        ppc_ld(c, 11, (s32)offsetof(CxJit, hleRuns), JR_JIT);
        ppc_addi(c, 11, 11, 1);
        ppc_std(c, 11, (s32)offsetof(CxJit, hleRuns), JR_JIT);
    }
    saved = g->rs;
    {
        u32 lr = src_reg(g, G_LR);
        ppc_rlwinm(c, 3, lr, 0, 0, 29);
        g->pending = 304;
        exit_to_reg_ret(g, 3, 1);
        g->pending = 0;
    }
    g->rs = saved;
    g->j->stats.hleCalls++;
    for (k = 0; k < nf; k++) ppc_patch_here(c, fb[k]);
}

static const u32 s_gxLoadTexMtxImm[45] = {
    0x28040040u, 0x41800014u, 0x3804FFC0u, 0x5404103Au, 0x38E40500u, 0x48000008u, 0x5487103Au, 0x2C050001u,
    0x4082000Cu, 0x38800008u, 0x48000008u, 0x3880000Cu, 0x3804FFFFu, 0x5406801Eu, 0x38000010u, 0x3C80CC01u,
    0x98048000u, 0x7CE03378u, 0x2C050000u, 0x90048000u, 0x4082003Cu, 0x38848000u, 0xE0A30000u, 0xE0830008u,
    0xE0630010u, 0xE0430018u, 0xE0230020u, 0xE0030028u, 0xF0A40000u, 0xF0840000u, 0xF0640000u, 0xF0440000u,
    0xF0240000u, 0xF0040000u, 0x4E800020u, 0x38848000u, 0xE0630000u, 0xE0430008u, 0xE0230010u, 0xE0030018u,
    0xF0640000u, 0xF0440000u, 0xF0240000u, 0xF0040000u, 0x4E800020u,
};

static void emit_hle_loadmtx(Gen *g, u32 insns, int tex)
{
    CxPpcCode *c = &g->c;
    const s32 len = (s32)offsetof(CxJit, gatherLen);
    u32 fb[8], nf = 0, k, m, id, ty = 0;
    RegState saved;
    m = src_reg(g, 3);
    id = src_reg(g, 4);
    if (tex) ty = src_reg(g, 5);
    ppc_lwz(c, 6, (s32)offsetof(CxGekko, msr), JR_CPU);
    test_mask(c, 7, 6, CX_MSR_FP);
    fb[nf++] = ppc_bc_fwd(c, 12, 0, PPC_EQ);
    ppc_lwz(c, 6, (s32)(offsetof(CxGekko, spr) + 4 * CX_SPR_GQR0), JR_CPU);
    ppc_cmpwi(c, 0, 6, 0);
    fb[nf++] = ppc_bc_fwd(c, 4, 0, PPC_EQ);
    ppc_lwz(c, 6, (s32)(offsetof(CxGekko, spr) + 4 * CX_SPR_HID2), JR_CPU);
    ppc_li32u(c, 7, CX_HID2_LSQE | CX_HID2_PSE);
    ppc_and(c, 6, 6, 7);
    ppc_cmplw(c, 0, 6, 7);
    fb[nf++] = ppc_bc_fwd(c, 4, 0, PPC_EQ);
    if (tex)
    {
        ppc_cmplwi(c, 0, ty, 1);
        fb[nf++] = ppc_bc_fwd(c, 12, 0, PPC_GT);
    }
    ppc_rlwinm(c, 8, m, 0, 2, 31);
    ppc_li32u(c, 7, CX_RAM_ALLOC - 48);
    ppc_cmplw(c, 0, 8, 7);
    fb[nf++] = ppc_bc_fwd(c, 12, 0, PPC_GT);
    ppc_add(c, 8, 8, JR_RAM);
    ppc_lwz(c, 9, len, JR_JIT);
#if defined(CX_JIT_ABI_ELFV1)
    ppc_li64(c, 11, (u64)(uintptr_t)&g->j->sys->gpu.gatherCount);
#else
    ppc_li32u(c, 11, (u32)(uintptr_t)&g->j->sys->gpu.gatherCount);
#endif
    ppc_lwz(c, 11, 0, 11);
    ppc_add(c, 11, 11, 9);
    ppc_addi(c, 11, 11, 53);
    ppc_lwz(c, 6, (s32)offsetof(CxJit, gatherLimit), JR_JIT);
    ppc_cmplw(c, 0, 11, 6);
    fb[nf++] = ppc_bc_fwd(c, 12, 0, PPC_GT);
    load_ptr(c, 12, (s32)offsetof(CxJit, gatherPtr), JR_JIT);
    ppc_add(c, 12, 12, 9);
    ppc_li(c, 0, 0x10);
    ppc_stb(c, 0, 0, 12);
    if (!tex)
    {
        ppc_rlwinm(c, 0, id, 2, 0, 29);
        ppc_oris(c, 0, 0, 0x000B);
    }
    else
    {
        u32 lo, done;
        ppc_cmplwi(c, 0, id, 0x40);
        lo = ppc_bc_fwd(c, 12, 0, PPC_LT);
        ppc_addi(c, 7, id, -0x40);
        ppc_rlwinm(c, 7, 7, 2, 0, 29);
        ppc_addi(c, 7, 7, 0x500);
        done = ppc_b_fwd(c);
        ppc_patch_here(c, lo);
        ppc_rlwinm(c, 7, id, 2, 0, 29);
        ppc_patch_here(c, done);
        ppc_rlwinm(c, 6, ty, 2, 0, 29);
        ppc_subfic(c, 6, 6, 11);
        ppc_rlwinm(c, 6, 6, 16, 0, 15);
        ppc_or(c, 0, 7, 6);
    }
    ppc_stw(c, 0, 1, 12);
    for (k = 0; k < 12; k++)
    {
        ppc_lwz(c, 10, (s32)(4 * k), 8);
        ppc_stw(c, 10, (s32)(5 + 4 * k), 12);
    }
    if (tex)
    {
        ppc_rlwinm(c, 11, ty, 4, 0, 27);
        ppc_subf(c, 9, 11, 9);
    }
    ppc_addi(c, 9, 9, 53);
    ppc_stw(c, 9, len, JR_JIT);
    if (g->j->linkProf)
    {
        ppc_ld(c, 11, (s32)offsetof(CxJit, hleRuns), JR_JIT);
        ppc_addi(c, 11, 11, 1);
        ppc_std(c, 11, (s32)offsetof(CxJit, hleRuns), JR_JIT);
    }
    saved = g->rs;
    {
        u32 r, lr;
        r = dst_reg(g, 0);
        ppc_mr(c, r, 0);
        rc_dirty(g, r);
        if (tex)
        {
            r = dst_reg(g, 6);
            ppc_mr(c, r, 6);
            rc_dirty(g, r);
            r = dst_reg(g, 7);
            ppc_mr(c, r, 7);
            rc_dirty(g, r);
        }
        r = dst_reg(g, 4);
        ppc_li32u(c, r, 0xCC008000u);
        rc_dirty(g, r);
        if (!tex)
        {
            r = dst_reg(g, 5);
            ppc_li32u(c, r, 0xCC010000u);
            rc_dirty(g, r);
        }
        lr = src_reg(g, G_LR);
        ppc_rlwinm(c, 3, lr, 0, 0, 29);
        g->pending = insns;
        exit_to_reg_ret(g, 3, 1);
        g->pending = 0;
    }
    g->rs = saved;
    g->j->stats.hleCalls++;
    for (k = 0; k < nf; k++) ppc_patch_here(c, fb[k]);
}

enum { HLE_SPLIT_POS = 0, HLE_SPLIT_NRM = 1, HLE_SPLIT_TEX = 2 };
static const u32 s_splitPos[15] = {
    0x7C0802A6u, 0x90010004u, 0x9421FFF8u, 0x38C00010u, 0x3CA0CC01u, 0x5480103Au, 0x98C58000u, 0x6400000Bu,
    0x90058000u, 0x38858000u, 0x48000001u, 0x8001000Cu, 0x38210008u, 0x7C0803A6u, 0x4E800020u,
};
static const u32 s_splitNrm[16] = {
    0x7C0802A6u, 0x90010004u, 0x9421FFF8u, 0x1C840003u, 0x38040400u, 0x3CA0CC01u, 0x38C00010u, 0x98C58000u,
    0x64000008u, 0x38858000u, 0x90058000u, 0x48000001u, 0x8001000Cu, 0x38210008u, 0x7C0803A6u, 0x4E800020u,
};
static const u32 s_splitTex[33] = {
    0x7C0802A6u, 0x90010004u, 0x9421FFF8u, 0x28040040u, 0x41800014u, 0x3804FFC0u, 0x5404103Au, 0x38E40500u,
    0x48000008u, 0x5487103Au, 0x2C050001u, 0x4082000Cu, 0x38800008u, 0x48000008u, 0x3880000Cu, 0x3804FFFFu,
    0x5400801Eu, 0x38C00010u, 0x3C80CC01u, 0x98C48000u, 0x7CE00378u, 0x2C050000u, 0x90048000u, 0x40820010u,
    0x38848000u, 0x48000001u, 0x4800000Cu, 0x38848000u, 0x48000001u, 0x8001000Cu, 0x38210008u, 0x7C0803A6u,
    0x4E800020u,
};
static const u32 s_split12[13] = {
    0xE0030000u, 0xE0230008u, 0xE0430010u, 0xE0630018u, 0xE0830020u, 0xE0A30028u, 0xF0040000u, 0xF0240000u,
    0xF0440000u, 0xF0640000u, 0xF0840000u, 0xF0A40000u, 0x4E800020u,
};
static const u32 s_split9[13] = {
    0xE0030000u, 0xC0230008u, 0xE0430010u, 0xC0630018u, 0xE0830020u, 0xC0A30028u, 0xF0040000u, 0xD0240000u,
    0xF0440000u, 0xD0640000u, 0xF0840000u, 0xD0A40000u, 0x4E800020u,
};
static const u32 s_split8[9] = {
    0xE0030000u, 0xE0230008u, 0xE0430010u, 0xE0630018u, 0xF0040000u, 0xF0240000u, 0xF0440000u, 0xF0640000u,
    0x4E800020u,
};

static int split_words(const u8 *ram, u32 phys, u32 pc, const u32 *w, u32 n, const u32 *const *helpers, const u32 *hn)
{
    u32 k, nb = 0;
    if ((pc & 0xFFF) + n * 4 > 0x1000 || phys + n * 4 > CX_RAM_SIZE) return 0;
    for (k = 0; k < n; k++)
    {
        u32 op = cx_load_be32(ram + phys + 4 * k);
        if (w[k] == 0x48000001u)
        {
            s32 disp = (((s32)(op << 6)) >> 6) & ~3;
            u32 t = phys + 4 * k + (u32)disp, i;
            if ((op & 0xFC000003u) != 0x48000001u || t + hn[nb] * 4 > CX_RAM_SIZE) return 0;
            for (i = 0; i < hn[nb]; i++)
                if (cx_load_be32(ram + t + 4 * i) != helpers[nb][i]) return 0;
            nb++;
        }
        else if (op != w[k]) return 0;
    }
    return 1;
}

static int hle_split_match(const u8 *ram, u32 phys, u32 pc)
{
    static const u32 *const hp[1] = { s_split12 };
    static const u32 *const h9[1] = { s_split9 };
    static const u32 *const ht[2] = { s_split12, s_split8 };
    static const u32 np[1] = { 13 }, n9[1] = { 13 }, nt[2] = { 13, 9 };
    if (cx_load_be32(ram + phys) != 0x7C0802A6u) return -1;
    if (split_words(ram, phys, pc, s_splitPos, 15, hp, np)) return HLE_SPLIT_POS;
    if (split_words(ram, phys, pc, s_splitNrm, 16, h9, n9)) return HLE_SPLIT_NRM;
    if (split_words(ram, phys, pc, s_splitTex, 33, ht, nt)) return HLE_SPLIT_TEX;
    return -1;
}

static void emit_hle_split(Gen *g, u32 insns, int kind)
{
    CxPpcCode *c = &g->c;
    const s32 len = (s32)offsetof(CxJit, gatherLen);
    u32 fb[8], nf = 0, k, m, id, ty = 0, done8 = 0;
    RegState saved;
    m = src_reg(g, 3);
    id = src_reg(g, 4);
    if (kind == HLE_SPLIT_TEX) ty = src_reg(g, 5);
    ppc_lwz(c, 6, (s32)offsetof(CxGekko, msr), JR_CPU);
    test_mask(c, 7, 6, CX_MSR_FP);
    fb[nf++] = ppc_bc_fwd(c, 12, 0, PPC_EQ);
    ppc_lwz(c, 6, (s32)(offsetof(CxGekko, spr) + 4 * CX_SPR_GQR0), JR_CPU);
    ppc_cmpwi(c, 0, 6, 0);
    fb[nf++] = ppc_bc_fwd(c, 4, 0, PPC_EQ);
    ppc_lwz(c, 6, (s32)(offsetof(CxGekko, spr) + 4 * CX_SPR_HID2), JR_CPU);
    ppc_li32u(c, 7, CX_HID2_LSQE | CX_HID2_PSE);
    ppc_and(c, 6, 6, 7);
    ppc_cmplw(c, 0, 6, 7);
    fb[nf++] = ppc_bc_fwd(c, 4, 0, PPC_EQ);
    if (kind == HLE_SPLIT_TEX)
    {
        ppc_cmplwi(c, 0, ty, 1);
        fb[nf++] = ppc_bc_fwd(c, 12, 0, PPC_GT);
    }
    ppc_rlwinm(c, 8, m, 0, 2, 31);
    ppc_li32u(c, 7, CX_RAM_ALLOC - 48);
    ppc_cmplw(c, 0, 8, 7);
    fb[nf++] = ppc_bc_fwd(c, 12, 0, PPC_GT);
    ppc_add(c, 8, 8, JR_RAM);
    ppc_lwz(c, 9, len, JR_JIT);
#if defined(CX_JIT_ABI_ELFV1)
    ppc_li64(c, 11, (u64)(uintptr_t)&g->j->sys->gpu.gatherCount);
#else
    ppc_li32u(c, 11, (u32)(uintptr_t)&g->j->sys->gpu.gatherCount);
#endif
    ppc_lwz(c, 11, 0, 11);
    ppc_add(c, 11, 11, 9);
    ppc_addi(c, 11, 11, 53);
    ppc_lwz(c, 6, (s32)offsetof(CxJit, gatherLimit), JR_JIT);
    ppc_cmplw(c, 0, 11, 6);
    fb[nf++] = ppc_bc_fwd(c, 12, 0, PPC_GT);
    g->fifoLive = 0;
    load_ptr(c, 12, (s32)offsetof(CxJit, gatherPtr), JR_JIT);
    ppc_add(c, 12, 12, 9);
    ppc_li(c, 0, 0x10);
    ppc_stb(c, 0, 0, 12);
    if (kind == HLE_SPLIT_POS)
    {
        ppc_rlwinm(c, 0, id, 2, 0, 29);
        ppc_oris(c, 0, 0, 0x000B);
    }
    else if (kind == HLE_SPLIT_NRM)
    {
        ppc_mulli(c, 6, id, 3);
        ppc_addi(c, 0, 6, 0x400);
        ppc_oris(c, 0, 0, 0x0008);
    }
    else
    {
        u32 lo, done;
        ppc_cmplwi(c, 0, id, 0x40);
        lo = ppc_bc_fwd(c, 12, 0, PPC_LT);
        ppc_addi(c, 7, id, -0x40);
        ppc_rlwinm(c, 7, 7, 2, 0, 29);
        ppc_addi(c, 7, 7, 0x500);
        done = ppc_b_fwd(c);
        ppc_patch_here(c, lo);
        ppc_rlwinm(c, 7, id, 2, 0, 29);
        ppc_patch_here(c, done);
        ppc_rlwinm(c, 6, ty, 2, 0, 29);
        ppc_subfic(c, 6, 6, 11);
        ppc_rlwinm(c, 6, 6, 16, 0, 15);
        ppc_or(c, 0, 7, 6);
    }
    ppc_stw(c, 0, 1, 12);
    if (kind == HLE_SPLIT_NRM)
    {
        static const u8 src[9] = { 0, 1, 2, 4, 5, 6, 8, 9, 10 };
        for (k = 0; k < 9; k++)
        {
            ppc_lwz(c, 10, (s32)(4 * src[k]), 8);
            ppc_stw(c, 10, (s32)(5 + 4 * k), 12);
        }
    }
    else
        for (k = 0; k < 12; k++)
        {
            ppc_lwz(c, 10, (s32)(4 * k), 8);
            ppc_stw(c, 10, (s32)(5 + 4 * k), 12);
        }
    if (kind == HLE_SPLIT_TEX)
    {
        ppc_rlwinm(c, 11, ty, 4, 0, 27);
        ppc_subf(c, 9, 11, 9);
    }
    ppc_addi(c, 9, 9, kind == HLE_SPLIT_NRM ? 41 : 53);
    ppc_stw(c, 9, len, JR_JIT);
    if (kind == HLE_SPLIT_TEX)
    {
        ppc_cmplwi(c, 0, ty, 1);
        done8 = ppc_bc_fwd(c, 12, 0, PPC_EQ);
    }
    for (k = 0; k < 6; k++)
    {
        if (kind == HLE_SPLIT_NRM && (k & 1))
        {
            ppc_lfs(c, 0, (s32)(4 * (2 * k)), 8);
            HLE_PS(k, 0, 0);
            HLE_PS(k, 1, 0);
        }
        else
        {
            u32 o = kind == HLE_SPLIT_NRM ? 4 * (2 * k) : 8 * k;
            ppc_lfs(c, 0, (s32)o, 8);
            HLE_PS(k, 0, 0);
            ppc_lfs(c, 0, (s32)(o + 4), 8);
            HLE_PS(k, 1, 0);
        }
    }
    if (kind == HLE_SPLIT_TEX)
    {
        u32 end = ppc_b_fwd(c);
        ppc_patch_here(c, done8);
        for (k = 0; k < 4; k++)
        {
            ppc_lfs(c, 0, (s32)(8 * k), 8);
            HLE_PS(k, 0, 0);
            ppc_lfs(c, 0, (s32)(8 * k + 4), 8);
            HLE_PS(k, 1, 0);
        }
        ppc_patch_here(c, end);
    }
    if (g->j->linkProf)
    {
        ppc_ld(c, 11, (s32)offsetof(CxJit, hleRuns), JR_JIT);
        ppc_addi(c, 11, 11, 1);
        ppc_std(c, 11, (s32)offsetof(CxJit, hleRuns), JR_JIT);
    }
    saved = g->rs;
    {
        u32 r, lr = src_reg(g, G_LR);
        r = dst_reg(g, 0);
        ppc_mr(c, r, lr);
        rc_dirty(g, r);
        r = dst_reg(g, 6);
        ppc_li(c, r, 0x10);
        rc_dirty(g, r);
        if (kind == HLE_SPLIT_TEX)
        {
            r = dst_reg(g, 7);
            ppc_mr(c, r, 7);
            rc_dirty(g, r);
        }
        else
        {
            r = dst_reg(g, 5);
            ppc_li32u(c, r, 0xCC010000u);
            rc_dirty(g, r);
        }
        r = dst_reg(g, 4);
        ppc_li32u(c, r, 0xCC008000u);
        rc_dirty(g, r);
        lr = src_reg(g, G_LR);
        ppc_rlwinm(c, 3, lr, 0, 0, 29);
        g->pending = insns;
        exit_to_reg_ret(g, 3, 1);
        g->pending = 0;
    }
    g->rs = saved;
    g->j->stats.hleCalls++;
    for (k = 0; k < nf; k++) ppc_patch_here(c, fb[k]);
}

static u32 idle_loop_len(const u8 *ram, u32 phys, u32 pc, int calls, u32 *getter)
{
    u32 n;
    for (n = 2; n <= 8 && (pc & 0xFFF) + n * 4 <= 0x1000; n++)
        if (is_idle_loop_at(ram, phys, pc, n, calls, getter)) return n;
    return 0;
}

u32 cx_jit_idle_probe(const u8 *ram, u32 pc, int calls, u32 *getter)
{
    return idle_loop_len(ram, pc & 0x01FFFFFFu, pc, calls, getter);
}

static int ca_use(u32 op)
{
    u32 pri = op >> 26, xo = (op >> 1) & 0x3FF;
    if (pri == 16 || pri == 18 || pri == 19 || pri == 17) return 4;
    if (pri == 8 || pri == 12 || pri == 13) return 2;
    if (pri != 31) return 0;
    switch (xo & 0x1FF)
    {
    case 10: case 8: return 2;
    case 138: case 136: case 202: case 234: case 200: case 232: return 1;
    }
    switch (xo)
    {
    case 824: case 792: return 2;
    case 512: return 1;
    case 339: case 467:
        if ((((op >> 16) & 31) | (((op >> 11) & 31) << 5)) == 1) return xo == 339 ? 1 : 2;
        return 0;
    }
    return 0;
}

static void ca_liveness(Gen *g, const u32 *code, u32 n)
{
    u32 k, i;
    memset(g->caDead, 0, sizeof(g->caDead));
    g->caNeed = 0;
    for (k = 0; k < n; k++)
    {
        u32 op = code[k], xo = (op >> 1) & 0x3FF;
        if ((op >> 26) != 31 || (xo != 824 && xo != 792)) continue;
        for (i = k + 1; i < n; i++)
        {
            int u = ca_use(code[i]);
            if (u == 1 || u == 4) break;
            if (u == 2)
            {
                g->caDead[k] = 1;
                if (i > g->caNeed) g->caNeed = i;
                break;
            }
        }
    }
}

static_assert(offsetof(CxJit, gatherBuf) + CX_JIT_GATHER_MAX < 32768 && offsetof(CxJit, gatherLen) < 32768 &&
                  offsetof(CxJit, gatherLimit) < 32768 && offsetof(CxJit, gatherFull) < 32768,
              "CxJit gather fields out of reach");

static u32 emit_gather_inline(Gen *g, const Slow *s, const u32 *resume)
{
    CxPpcCode *c = &g->c;
    const s32 len = (s32)offsetof(CxJit, gatherLen);
    u32 notGather, toSlow;
    s32 off;
    ppc_addis(c, 11, 3, 0x3400);
    ppc_addi(c, 11, 11, -0x8000);
    ppc_cmplwi(c, 0, 11, 0x400);
    notGather = ppc_bc_fwd(c, 4, 0, PPC_LT);
    ppc_lwz(c, 9, len, JR_JIT);
    load_ptr(c, 12, (s32)offsetof(CxJit, gatherPtr), JR_JIT);
    if (s->ioFp)
    {
        u32 kind = s->ioFp - 1, mis, join;
        const s32 o = (s32)offsetof(CxJit, fpScratch);
        ppc_add(c, 11, 12, 9);
        ppc_rlwinm(c, 11, 11, 0, kind == FPM_STFD ? 29 : 30, 31);
        ppc_cmplwi(c, 0, 11, 0);
        mis = ppc_bc_fwd(c, 4, 0, PPC_EQ);
        if (kind == FPM_STFD) ppc_stfdx(c, s->ioF0, 12, 9);
        else if (kind == FPM_STFIW) ppc_stfiwx(c, s->ioF0, 12, 9);
        else
        {
            ppc_stfsx(c, s->ioF0, 12, 9);
            if (s->ioF1)
            {
                ppc_addi(c, 11, 9, 4);
                ppc_stfsx(c, s->ioF1, 12, 11);
            }
        }
        join = ppc_b_fwd(c);
        ppc_patch_here(c, mis);
        if (kind == FPM_STFD) ppc_stfd(c, s->ioF0, o, JR_JIT);
        else if (kind == FPM_STFIW)
        {
            ppc_addi(c, 6, JR_JIT, o);
            ppc_stfiwx(c, s->ioF0, 0, 6);
        }
        else
        {
            ppc_stfs(c, s->ioF0, o, JR_JIT);
            if (s->ioF1) ppc_stfs(c, s->ioF1, o + 4, JR_JIT);
        }
        ppc_lwz(c, 11, o, JR_JIT);
        ppc_stwx(c, 11, 12, 9);
        if (s->ioSize == 8)
        {
            ppc_lwz(c, 11, o + 4, JR_JIT);
            ppc_addi(c, 6, 9, 4);
            ppc_stwx(c, 11, 12, 6);
        }
        ppc_patch_here(c, join);
    }
    else if (s->ioSize == 1) ppc_stbx(c, s->ioHi, 12, 9);
    else if (s->ioSize == 2) ppc_sthx(c, s->ioHi, 12, 9);
    else
    {
        ppc_stwx(c, s->ioHi, 12, 9);
        if (s->ioSize == 8)
        {
            ppc_addi(c, 11, 9, 4);
            ppc_stwx(c, s->ioLo, 12, 11);
        }
    }
    ppc_addi(c, 9, 9, (s32)s->ioSize);
    ppc_stw(c, 9, len, JR_JIT);
#if defined(CX_JIT_ABI_ELFV1)
    ppc_li64(c, 11, (u64)(uintptr_t)&g->j->sys->gpu.gatherCount);
#else
    ppc_li32u(c, 11, (u32)(uintptr_t)&g->j->sys->gpu.gatherCount);
#endif
    ppc_lwz(c, 11, 0, 11);
    ppc_add(c, 11, 11, 9);
    ppc_lwz(c, 6, (s32)offsetof(CxJit, gatherLimit), JR_JIT);
    ppc_cmplw(c, 0, 11, 6);
    {
        u32 full = ppc_bc_fwd(c, 4, 0, PPC_LT);
        off = (s32)((const u8 *)resume - (const u8 *)(c->buf + c->pos));
        ppc_put(c, 0x48000000u | ((u32)off & 0x03FFFFFCu));
        ppc_patch_here(c, full);
    }
    ppc_li(c, 0, 1);
    ppc_stw(c, 0, (s32)offsetof(CxJit, gatherFull), JR_JIT);
    toSlow = ppc_b_fwd(c);
    ppc_patch_here(c, notGather);
    return toSlow;
}

static u32 s_passWords[CX_JIT_MAX_INSNS];
static u32 s_passLen, s_passBodyWords;

static u32 cold_end(const CxJit *j)
{
    u32 e = j->memSize - 65536;
    if (j->coldCapKb && j->coldBase + (j->coldCapKb << 10) < e) e = j->coldBase + (j->coldCapKb << 10);
    return e;
}

static int compile_pass(CxJit *j, CxJitBlock *b, Gen *g, u32 pc, u32 phys, int final, u32 caLen)
{
    CxPpcCode *c = &g->c;
    u64 tStage = j->clock ? j->clock() : 0;
    const u8 *ram = j->sys->bus.ram;
    u32 n, k, nNative = 0, nHelper = 0, nLive = j->staticRegs ? 0 : g->nLiveIn;
    u32 spc = pc, sphys = phys, o = 0;
    u32 bodyWords = 0;
    u32 coldWords = 0, *hotBuf, *coldBuf = NULL;
    s32 exitStub;
    int ownStub = 0;
    u32 checkAt = 0xFFFFFFFFu, evBranch = 0;
    int coldOverflow = 0;
    CxPpcCode hot;
    int ended = 0;
    struct
    {
        u32 n, nSeg, segPc[CX_JIT_MAX_SEG], segPhys[CX_JIT_MAX_SEG], segLen[CX_JIT_MAX_SEG], evAt;
    } loopA;
    u32 idleGet = 0;
    u32 idleLen = j->noIdle ? 0 : idle_loop_len(ram, phys, pc, j->idleCalls, &idleGet);
    u32 cacheReg = 0;
    s32 cacheStep = 0;
    int cacheLoop = !idleLen && j->cacheLoops && is_cache_loop(ram + phys, pc, &cacheReg, &cacheStep);
    u32 specialPos = 0;
    u32 hleTable = 0;
    int hleConcat = final && j->hle && (j->hleMask & 1) && !idleLen && !cacheLoop && !j->fpinMask && j->checkStores != 1 &&
                    (j->sys->cpu.msr & CX_MSR_DR) && cx_jit_std_map(j) && hle_concat_match(ram + phys, pc, &hleTable) &&
                    (hleTable & 0x3FFFFFFFu) + 8 <= CX_RAM_ALLOC;
    int hleM44 = final && j->hle && (j->hleMask & 4194304) && !idleLen && !cacheLoop && !j->fpinMask && j->checkStores != 1 &&
                 (j->sys->cpu.msr & CX_MSR_DR) && cx_jit_std_map(j) && hle_words_match(ram + phys, pc, s_m44, 37);
    int hleThp = final && j->hle && (j->hleMask & 8) && g_cxThpOn && !idleLen && !cacheLoop && (j->sys->cpu.msr & CX_MSR_DR) &&
                 cx_jit_std_map(j) && phys + 640 <= CX_RAM_SIZE && cx_thp_match(ram + phys, 640);
    int hleThpOld = !hleThp && final && j->hle && (j->hleMask & 8) && g_cxThpOn && !idleLen && !cacheLoop &&
                    (j->sys->cpu.msr & CX_MSR_DR) && cx_jit_std_map(j) && phys + 64 <= CX_RAM_SIZE &&
                    cx_thp_old_match(ram + phys, 64);
    int hleMemcpy = final && j->hle && (j->hleMask & 16) && !idleLen && !cacheLoop && (j->sys->cpu.msr & CX_MSR_DR) &&
                    cx_jit_std_map(j) && hle_words_match(ram + phys, pc, s_memcpy, 20);
    int hleSqrt = final && j->hle && (j->hleMask & 32) && !idleLen && !cacheLoop && (j->sys->cpu.msr & CX_MSR_DR) &&
                  cx_jit_std_map(j) && phys + 137 * 4 <= CX_RAM_SIZE && cx_load_be32(ram + phys) == s_sqrt[0] &&
                  sqrt_match(ram + phys);
    int hleDiv64 = final && j->hle && (j->hleMask & 32768) && !idleLen && !cacheLoop && (j->sys->cpu.msr & CX_MSR_DR) &&
                   cx_jit_std_map(j) && phys < CX_RAM_SIZE ? cx_div64_match(ram + phys, CX_RAM_SIZE - phys) : 0;
    s32 yBits = 0, yLock = 0;
    u32 yQueues = 0;
    const void *rcFn = final && g_cxRecomp && !idleLen && !cacheLoop && j->checkStores != 1 && (j->sys->cpu.msr & CX_MSR_DR) &&
                       cx_jit_std_map(j) ? cx_rc_match(j, ram, phys, pc) : NULL;
    int hleWait = 0;
    if (final && g_cxWaitLoops && !idleLen && !cacheLoop && j->checkStores != 1 && (j->sys->cpu.msr & CX_MSR_DR) && cx_jit_std_map(j) &&
        phys + 16 <= CX_RAM_SIZE)
    {
        const CxWaitLoop *w;
        for (w = g_cxWaitLoops; w->pc && !hleWait; w++)
            hleWait = w->pc == pc && cx_load_be32(ram + phys) == w->words[0] && cx_load_be32(ram + phys + 4) == w->words[1] &&
                      cx_load_be32(ram + phys + 8) == w->words[2] && cx_load_be32(ram + phys + 12) == w->words[3];
    }
    int hleYield = final && (g_cxYieldIdle || j->yieldAuto) && !idleLen && !cacheLoop && (j->sys->cpu.msr & CX_MSR_DR) && cx_jit_std_map(j) &&
                   hle_yield_match(ram, phys, pc, &yBits, &yLock, &yQueues);
    int hlePosMtx = !hleConcat && final && j->hle && (j->hleMask & 2) && !idleLen && !cacheLoop && j->checkStores != 1 &&
                    (j->sys->cpu.msr & CX_MSR_DR) && cx_jit_std_map(j) && j->sys->cpu.fastFpu == 2 &&
                    hle_words_match(ram + phys, pc, s_gxLoadPosMtxImm, 20);
    int hleTexMtx = !hleConcat && !hlePosMtx && final && j->hle && (j->hleMask & 4) && !idleLen && !cacheLoop && j->checkStores != 1 &&
                    (j->sys->cpu.msr & CX_MSR_DR) && cx_jit_std_map(j) && j->sys->cpu.fastFpu == 2 &&
                    hle_words_match(ram + phys, pc, s_gxLoadTexMtxImm, 45);
    int hleSplit = !hleConcat && !hlePosMtx && !hleTexMtx && final && j->hle && (j->hleMask & 64) && !idleLen && !cacheLoop &&
                   j->checkStores != 1 && (j->sys->cpu.msr & CX_MSR_DR) && cx_jit_std_map(j) && j->sys->cpu.fastFpu == 2 &&
                   phys + 33 * 4 <= CX_RAM_SIZE ? hle_split_match(ram, phys, pc) : -1;
    s8 live[RC_COUNT];
    memcpy(live, g->liveIn, sizeof(live));
    {
        u64 tz = j->clock ? j->clock() : 0;
        memset(g, 0, offsetof(Gen, slow));
        if (j->clock) j->stats.ticksReset += j->clock() - tz;
    }
    g->j = j;
    g->blockPc = pc;
    g->blk = b;
    g->hcr = j->hostCr0;
    g->hpGuest = -1;
    rc_reset_pins(g);
    g->fpscrMode = j->sys->cpu.fpscr & 0xFC;
    g->recordLive = !final;
    g->leafOk = j->leafJoins && j->joins && !idleLen && !cacheLoop && !j->noChain && !j->loopCopy;
    g->exactRet = idleGet != 0 || j->exactRet;
    if (final && j->joins && s_passNSeg && !idleLen && !cacheLoop && !j->noChain && !j->loopCopy)
    {
        u32 i, len = s_passSegLen[0], base = s_passSegPc[0], last = len ? s_passWords[len - 1] : 0;
        int beyond = j->joinResume && s_passNSeg == 1 && len && len <= s_passLen &&
                     (((last >> 26) == 18 && !(last & 1)) || ((last >> 26) == 19 && (((last >> 1) & 0x3FF) == 16 || ((last >> 1) & 0x3FF) == 528) &&
                      ((last >> 21) & 0x14) == 0x14 && !(last & 1)));
        g->joinsOn = 1;
        g->segJoinable = 1;
        for (i = 0; i < len && i < s_passLen; i++)
        {
            u32 w = s_passWords[i], t, ipc = base + 4 * i;
            if ((w >> 26) != 16 || (w & 3)) continue;
            t = ipc + (u32)(s32)(s16)(w & 0xFFFC);
            if (beyond && t >= base + 4 * len && (t >> 12) == (base >> 12))
            {
                if (!pc_in(g->joinFwd, g->nJoinFwd, t)) g->joinFwd[g->nJoinFwd++] = t;
                continue;
            }
            if (t == base || t - base >= 4 * len) continue;
            if (t > ipc) { if (!pc_in(g->joinFwd, g->nJoinFwd, t)) g->joinFwd[g->nJoinFwd++] = t; }
            else if (!pc_in(g->joinBack, g->nJoinBack, t)) g->joinBack[g->nJoinBack++] = t;
        }
    }
    if (!final) s_passNSeg = 0;
    g->icBase = j->insnCountNext;
    g->fpAssumed = j->fpCtx && (j->sys->cpu.msr & CX_MSR_FP);
    g->stdMap = (j->sys->cpu.msr & CX_MSR_DR) && cx_jit_std_map(j);
    g->codeVm = (j->sys->cpu.msr & CX_MSR_IR) && !(j->sys->cpu.ibat[pc >> CX_BAT_SHIFT] & CX_BAT_VALID);
    g->fm = j->fastMem && j->sys->bus.ram && (j->sys->bus.ram == g_cxWindow || j->sys->bus.ram == g_cxWindow2) && g->stdMap && j->fmTab &&
            j->fmCount + MAX_SLOW <= j->fmCap;
    g->fmBlock = g->fm;
    g->r1hKeep = j->r1hOn;
    if (final && caLen) ca_liveness(g, s_passWords, caLen);
    if (final && !j->fcLru)
    {
        g->fw = s_passWords;
        g->fwLen = s_passLen;
    }
    g->nSeg = 1;
    g->segPc[0] = pc;
    g->segPhys[0] = phys;
    c->buf = (u32 *)(j->mem + j->memUsed);
    c->pos = 0;
    c->cap = (j->coldBase - j->memUsed) / 4;
    c->overflow = 0;
    if (final)
    {
        s8 at[RC_COUNT];
        u8 placed[RC_COUNT], hinted[RC_COUNT];
        u32 i, pass;
        for (k = 0; k < 12; k++) b->entryGuest[k] = -1;
        for (k = 0; k < RC_COUNT; k++)
        {
            at[k] = pinned(g, k) ? j->pin[k] : -1;
            hinted[k] = 0;
        }
        for (i = 0; i < nLive; i++)
        {
            placed[i] = 0;
            for (k = 0; k < RC_COUNT; k++)
                if (pinned(g, k) && j->pin[k] == live[i]) placed[i] = 1;
            if (placed[i] || !j->entryHintSet) continue;
            for (k = 0; k < RC_COUNT; k++)
                if (j->entryHint[k] == live[i] && at[k] < 0)
                {
                    at[k] = live[i];
                    placed[i] = 1;
                    hinted[k] = 1;
                    break;
                }
        }
        for (i = 0; i < nLive; i++)
        {
            if (placed[i]) continue;
            for (k = 0; k < RC_COUNT && at[k] >= 0; k++) {}
            at[k] = live[i];
        }
        b->nEntryLoads = 0;
        for (pass = 0; pass < 2; pass++)
            for (k = 0; k < RC_COUNT; k++)
            {
                if (at[k] < 0 || pinned(g, k) || hinted[k] != (pass == 0)) continue;
                ppc_lwz(c, RC_FIRST + k, rc_off(at[k]), JR_CPU);
                b->entryLoad[b->nEntryLoads++] = (s8)k;
            }
        for (k = 0; k < RC_COUNT; k++)
        {
            if (at[k] < 0) continue;
            g->rs.guest[k] = at[k];
            g->lastUse[k] = ++g->tick;
            b->entryGuest[k] = at[k];
        }
        b->bodyLinked = c->buf + c->pos;
        if (j->entryCheck)
        {
            checkAt = c->pos;
            evBranch = event_within(c, 0, j->hintSlow ? 14 : 12);
        }
        if (j->codePrefetch && s_passBodyWords > 8)
        {
            uintptr_t at = (uintptr_t)(c->buf + c->pos), end = (uintptr_t)(c->buf + s_passBodyWords + 8);
            uintptr_t line = at & ~(uintptr_t)127;
            u32 k;
#if defined(CX_JIT_ABI_ELFV1)
            ppc_li64(c, 11, (u64)line);
#else
            ppc_li32u(c, 11, (u32)line);
#endif
            for (k = 1; k <= j->codePrefetch && line + 128 * k < end; k++)
            {
                ppc_li(c, 0, (s32)(128 * k));
                ppc_dcbt(c, 11, 0);
            }
        }
        if (idleLen) store_cur(g, 0);
        if (j->profStamp)
        {
#if defined(CX_JIT_ABI_XBOX)
            ppc_li32u(c, 0, (u32)(uintptr_t)b);
#else
            ppc_li64(c, 0, (u64)(uintptr_t)b);
#endif
            store_ptr(c, 0, (s32)offsetof(CxJit, profBlock), JR_JIT);
        }
    }
    if (j->profBlocks && final)
    {
        if (pc == j->profPc) memset(j->profInsn, 0, sizeof(j->profInsn));
        ppc_put(c, 0x7C0C42E6u);
        load_ptr(c, 12, (s32)offsetof(CxJit, profPrev), JR_JIT);
        ppc_ld(c, 11, (s32)offsetof(CxJit, profLast), JR_JIT);
        ppc_subf(c, 11, 11, 0);
        ppc_ld(c, 9, 0, 12);
        ppc_add(c, 9, 9, 11);
        ppc_std(c, 9, 0, 12);
        ppc_std(c, 0, (s32)offsetof(CxJit, profLast), JR_JIT);
#if defined(CX_JIT_ABI_XBOX)
        ppc_li32u(c, 12, (u32)(uintptr_t)&b->profTicks);
#else
        ppc_li64(c, 12, (u64)(uintptr_t)&b->profTicks);
#endif
        store_ptr(c, 12, (s32)offsetof(CxJit, profPrev), JR_JIT);
        ppc_ld(c, 9, 8, 12);
        ppc_addi(c, 9, 9, 1);
        ppc_std(c, 9, 8, 12);
    }
    specialPos = c->pos;
    if (cacheLoop && g_cxGpuFlush && (((cx_load_be32(ram + phys) >> 1) & 0x3FF) == 54 || ((cx_load_be32(ram + phys) >> 1) & 0x3FF) == 86))
        emit_hle_c(g, pc, (u64)(uintptr_t)cx_jit_hle_flushloop);
    else if (cacheLoop) emit_cache_loop(g, cacheReg, cacheStep, cx_load_be32(ram + phys));
    if (hleThp) emit_hle_c(g, pc, (u64)(uintptr_t)cx_jit_hle_thp);
    if (hleThpOld)
    {
        static u32 seen;
        if (seen != pc) CX_INFO("[thp] older library decompression compiled at %08X", pc);
        seen = pc;
        emit_hle_c(g, pc, (u64)(uintptr_t)cx_jit_hle_thp_old);
    }
    if (hleMemcpy) emit_hle_c(g, pc, (u64)(uintptr_t)cx_jit_hle_memcpy);
    if (hleSqrt) emit_hle_c(g, pc, (u64)(uintptr_t)cx_jit_hle_sqrt);
    if (hleDiv64)
    {
        static int (*const fns[4])(CxJit *, u32, u32) = { cx_jit_hle_div2u, cx_jit_hle_div2i, cx_jit_hle_mod2u, cx_jit_hle_mod2i };
        emit_hle_c_ret(g, pc, (u64)(uintptr_t)fns[hleDiv64 - 1]);
    }
    if (final && j->hle && (j->hleMask & 2048) && !idleLen && !cacheLoop && (j->sys->cpu.msr & CX_MSR_DR) && cx_jit_std_map(j) && !g_cxWii &&
        phys < CX_RAM_SIZE && cx_load_be32(ram + phys) == 0x7C0802A6u && cx_load_be32(ram + phys + 8) == 0x9421FFE0u)
    {
        int m = cx_jit_mutex_match(ram + phys, CX_RAM_SIZE - phys);
        if (m) emit_hle_c_ret(g, pc, (u64)(uintptr_t)(m == 1 ? cx_jit_hle_oslock : cx_jit_hle_osunlock));
    }
    if (final && j->hle && (j->hleMask & 1024) && !idleLen && !cacheLoop && (j->sys->cpu.msr & CX_MSR_DR) && cx_jit_std_map(j) && !g_cxWii)
    {
        u32 nw;
        const u32 *lw = cx_jit_loop_simpyuv_words(&nw);
        if (phys + nw * 4 <= CX_RAM_SIZE && cx_load_be32(ram + phys) == lw[0] && hle_words_match(ram + phys, pc, lw, nw))
            emit_hle_c(g, pc, (u64)(uintptr_t)cx_jit_hle_loop_simpyuv);
    }
    if (final && j->hle && (j->hleMask & 4096) && !idleLen && !cacheLoop && (j->sys->cpu.msr & CX_MSR_DR) && cx_jit_std_map(j) && !g_cxWii)
    {
        u32 nw;
        const u32 *lw = cx_jit_loop_g4qskin_words(&nw);
        if (phys + nw * 4 <= CX_RAM_SIZE && cx_load_be32(ram + phys) == lw[0] && hle_words_match(ram + phys, pc, lw, nw))
            emit_hle_c(g, pc, (u64)(uintptr_t)cx_jit_hle_loop_g4qskin);
    }
    if (final && j->hle && (j->hleMask & 65536) && !idleLen && !cacheLoop && (j->sys->cpu.msr & CX_MSR_DR) && cx_jit_std_map(j) && !g_cxWii)
    {
        u32 nw;
        const u32 *lw = cx_jit_loop_mhemit_words(&nw);
        u32 k = 0;
        if (pc - 0x80000000u == phys && phys + nw * 4 <= CX_RAM_SIZE && cx_load_be32(ram + phys) == lw[0])
            for (k = 1; k < nw && cx_load_be32(ram + phys + 4 * k) == lw[k]; k++) {}
        if (k == nw && nw) emit_hle_c(g, pc, (u64)(uintptr_t)cx_jit_hle_loop_mhemit);
    }
    if (final && j->hle && (j->hleMask & 524288) && !idleLen && !cacheLoop && (j->sys->cpu.msr & CX_MSR_DR) && cx_jit_std_map(j) && !g_cxWii)
    {
        u32 nw;
        const u32 *lw = cx_jit_loop_ggsquad_words(&nw);
        if (phys + nw * 4 <= CX_RAM_SIZE && cx_load_be32(ram + phys) == lw[0] && hle_words_match(ram + phys, pc, lw, nw))
        {
            cx_jit_ggsquad_at(pc, ram + phys);
            emit_hle_c(g, pc, (u64)(uintptr_t)cx_jit_hle_loop_ggsquad);
        }
    }
    if (final && j->hle && (j->hleMask & 134217728) && !j->secondary && !idleLen && !cacheLoop && (j->sys->cpu.msr & CX_MSR_DR) && cx_jit_std_map(j) && g_cxWii)
    {
        int which = cx_jit_names_match(ram, phys);
        if (which) emit_hle_c_ret(g, pc, (u64)(uintptr_t)(which == 1 ? cx_jit_hle_names_prefix : cx_jit_hle_names_list));
    }
    if (final && j->hle && (j->hleMask & 2097152) && !idleLen && !cacheLoop && (j->sys->cpu.msr & CX_MSR_DR) && cx_jit_std_map(j) && !g_cxWii &&
        phys >= 0x4C && phys + 16 <= CX_RAM_SIZE && cx_load_be32(ram + phys) == 0x81210008u && cx_load_be32(ram + phys + 4) == 0x80090000u)
    {
        u32 nw;
        const u32 *lw = cx_jit_loop_barnfind_words(0, &nw);
        if (phys >= 0x4C && phys - 0x4C + nw * 4 <= CX_RAM_SIZE && hle_words_match(ram + phys - 0x4C, pc - 0x4C, lw, nw))
        {
            cx_jit_barnfind_at(pc - 0x4C, ram + phys - 0x4C);
            emit_hle_c(g, pc, (u64)(uintptr_t)cx_jit_hle_loop_barnfind);
        }
    }
    if (final && j->hle && (j->hleMask & 1048576) && !idleLen && !cacheLoop && (j->sys->cpu.msr & CX_MSR_DR) && cx_jit_std_map(j) && !g_cxWii)
    {
        u32 nw, hd, v;
        const u32 *lw;
        for (v = 0; (lw = cx_jit_loop_criyuv_words(v, &nw, &hd)) != NULL; v++)
            if (pc - 0x80000000u == phys && phys >= hd && phys - hd + nw * 4 <= CX_RAM_SIZE && cx_load_be32(ram + phys) == lw[hd / 4] &&
                cx_jit_criyuv_match(ram + phys - hd, v))
            {
                emit_hle_c(g, pc, (u64)(uintptr_t)cx_jit_hle_loop_g8syuv);
                break;
            }
        lw = cx_jit_loop_criyuv3_words(&nw, &hd);
        if (pc - 0x80000000u == phys && phys >= hd && phys - hd + nw * 4 <= CX_RAM_SIZE && cx_load_be32(ram + phys) == lw[hd / 4] &&
            cx_jit_criyuv3_match(ram + phys - hd))
            emit_hle_c(g, pc, (u64)(uintptr_t)cx_jit_hle_loop_criyuv3);
    }
    if (final && j->hle && (j->hleMask & 8388608) && !idleLen && !cacheLoop && (j->sys->cpu.msr & CX_MSR_DR) && cx_jit_std_map(j) && !g_cxWii)
    {
        u32 nw;
        const u32 *lw = cx_jit_criidct_words(&nw);
        if (pc - 0x80000000u == phys && phys + nw * 4 <= CX_RAM_SIZE && cx_load_be32(ram + phys) == lw[0] && cx_jit_criidct_match(ram + phys, 1))
            emit_hle_c(g, pc, (u64)(uintptr_t)cx_jit_hle_criidct);
    }
    if (final && j->hle && (j->hleMask & 16777216) && !idleLen && !cacheLoop && (j->sys->cpu.msr & CX_MSR_DR) && cx_jit_std_map(j) && !g_cxWii &&
        pc - 0x80000000u == phys && phys < CX_RAM_SIZE && cx_jit_vp6_match(ram + phys, (CX_RAM_SIZE - phys) / 4) >= 0)
        emit_hle_c_ret(g, pc, (u64)(uintptr_t)cx_jit_hle_vp6);
    if (final && j->hle && (j->hleMask & 33554432) && !idleLen && !cacheLoop && (j->sys->cpu.msr & CX_MSR_DR) && cx_jit_std_map(j) && g_cxWii &&
        pc - 0x80000000u == phys && phys < CX_RAM_SIZE && cx_axfx_reverb_match(ram + phys, CX_RAM_SIZE - phys))
    {
        CX_INFO("[jit] the SDK's reverb at %08X runs natively", pc);
        emit_hle_c_ret(g, pc, (u64)(uintptr_t)cx_jit_hle_axfx);
    }
    if (final && j->hle && (j->hleMask & 67108864) && !idleLen && !cacheLoop && (j->sys->cpu.msr & CX_MSR_DR) && cx_jit_std_map(j) && !g_cxWii &&
        pc - 0x80000000u == phys && phys < CX_RAM_SIZE)
    {
        int whole, kind = cx_jit_taz_match(j, pc, &whole);
        if (kind >= 0)
        {
            static u32 seen[16];
            if (kind < 16 && seen[kind] != pc) CX_INFO("[jit] Taz: Wanted's routine %d at %08X runs natively", kind, pc), seen[kind] = pc;
            if (whole) emit_hle_c_ret(g, pc, (u64)(uintptr_t)cx_jit_taz_fn(kind));
            else emit_hle_c(g, pc, (u64)(uintptr_t)cx_jit_taz_fn(kind));
        }
    }
    if (final && j->hle && (j->hleMask & 262144) && !idleLen && !cacheLoop && (j->sys->cpu.msr & CX_MSR_DR) && cx_jit_std_map(j) && !g_cxWii)
    {
        u32 nw;
        const u32 *lw = cx_jit_loop_mhskin_words(&nw);
        if (pc - 0x80000000u == phys && phys + nw * 4 <= CX_RAM_SIZE && cx_load_be32(ram + phys) == lw[0] && cx_load_be32(ram + phys + 4) == lw[1] &&
            cx_load_be32(ram + phys + 8) == lw[2])
            emit_hle_c(g, pc, (u64)(uintptr_t)cx_jit_hle_loop_mhskin);
    }
    if (final && j->hle && (j->hleMask & 131072) && !idleLen && !cacheLoop && (j->sys->cpu.msr & CX_MSR_DR) && cx_jit_std_map(j) && !g_cxWii)
    {
        u32 nw;
        const u32 *lw = cx_jit_loop_ggsbox_words(&nw);
        if (phys + nw * 4 <= CX_RAM_SIZE && cx_load_be32(ram + phys) == lw[0] && hle_words_match(ram + phys, pc, lw, nw))
            emit_hle_c(g, pc, (u64)(uintptr_t)cx_jit_hle_loop_ggsbox);
    }
    if (final && j->hle && (j->hleMask & (8192 | 16384)) && !idleLen && !cacheLoop && (j->sys->cpu.msr & CX_MSR_DR) && cx_jit_std_map(j) && !g_cxWii)
    {
        static int (*const fn[4])(CxJit *, u32, u32) = { cx_jit_hle_loop_wrwater_v, cx_jit_hle_loop_wrwater_h, cx_jit_hle_loop_wrwater_d,
                                                         cx_jit_hle_loop_wrwater_i };
        u32 first = cx_load_be32(ram + phys);
        int pass;
        for (pass = 0; pass < 4; pass++)
        {
            u32 nw;
            const u32 *lw = cx_jit_loop_wrwater_words(pass, &nw);
            if (!(j->hleMask & (pass == 3 ? 16384u : 8192u))) continue;
            if (first == lw[0] && phys + nw * 4 <= CX_RAM_SIZE && hle_words_match(ram + phys, pc, lw, nw))
            {
                emit_hle_c(g, pc, (u64)(uintptr_t)fn[pass]);
                break;
            }
        }
    }
    if (final && j->hle && g_cxDrawSpan[0] && (pc == g_cxDrawSpan[0] || pc == g_cxDrawSpan[3]) && !j->secondary && !idleLen && !cacheLoop)
        emit_hle_c(g, pc, (u64)(uintptr_t)cx_jit_hle_drawskip);
    if (final && j->hle && g_cxDrawSkip && !g_cxDrawSpan[0] && !idleLen && !cacheLoop && (j->sys->cpu.msr & CX_MSR_DR) && cx_jit_std_map(j) && !g_cxWii &&
        phys + 21 * 4 <= CX_RAM_SIZE && cx_load_be32(ram + phys + 12) == s_fpcDwHandler[3] && drawskip_match(ram + phys, pc))
        emit_hle_c(g, pc, (u64)(uintptr_t)cx_jit_hle_drawskip);
    if (final && j->hle && g_cxDrawHold && !j->secondary && !idleLen && !cacheLoop && phys + 4 * g_cxDrawHold[0] <= CX_RAM_SIZE &&
        cx_load_be32(ram + phys) == g_cxDrawHold[1] && drawhold_match(ram + phys))
        emit_hle_c(g, pc, (u64)(uintptr_t)cx_jit_hle_drawhold);
    if (final && j->hle && g_cxDrawPrep && !j->secondary && !idleLen && !cacheLoop && phys + 4 <= CX_RAM_SIZE && drawprep_match(j, ram, phys, pc))
        emit_hle_c_ret(g, pc, (u64)(uintptr_t)cx_jit_hle_drawprep);
    if (final && j->hle && g_cxDrawFill && !j->secondary && !idleLen && !cacheLoop && phys + 4 <= CX_RAM_SIZE && drawfill_match(ram, phys, pc))
        emit_hle_c(g, pc, (u64)(uintptr_t)cx_jit_hle_drawfill);
    if (final && j->hle && (g_cxDrawFn || g_cxDrawFnPc) && !j->secondary && !idleLen && !cacheLoop && phys + 4 <= CX_RAM_SIZE &&
        (g_cxDrawFnPc ? pc == g_cxDrawFnPc : drawfn_match(ram, phys)) && (j->drawFnAt = pc) != 0)
        emit_hle_c(g, pc, (u64)(uintptr_t)(g_cxDrawStep && !g_cxDrawFnPc ? cx_jit_hle_stepwait : cx_jit_hle_drawskip));
    if (final && j->hle && g_cxDrawFn && g_cxDrawStep && !g_cxDrawFnPc && !j->secondary && !idleLen && !cacheLoop && phys >= 0x3000 + g_cxDrawStep &&
        phys + 4 <= CX_RAM_SIZE && drawfn_match(ram, phys - g_cxDrawStep))
        emit_hle_c(g, pc, (u64)(uintptr_t)cx_jit_hle_stepskip);
    if (final && g_cxCore2On && !idleLen && !cacheLoop)
    {
        int kind = cx_core2_hook_kind(j, pc);
        if (kind == 1) emit_hle_c_ret(g, pc, (u64)(uintptr_t)cx_jit_hle_core2);
        else if (kind) emit_hle_c(g, pc, (u64)(uintptr_t)cx_jit_hle_core2);
    }
    if (final && g_cxSplitOn && !idleLen && !cacheLoop && cx_split_hook_kind(j, pc))
        emit_hle_c(g, pc, (u64)(uintptr_t)cx_jit_hle_split);
    if (final && g_cxPhaseN && !j->secondary && !idleLen && !cacheLoop && cx_jit_phasemark_pc(pc))
        emit_hle_c(g, pc, (u64)(uintptr_t)cx_jit_hle_phasemark);
    if (final && g_cxSkipFn[0] && !idleLen && !cacheLoop &&
        (pc == g_cxSkipFn[0] || pc == g_cxSkipFn[1] || pc == g_cxSkipFn[2] || pc == g_cxSkipFn[3]))
        emit_hle_c(g, pc, (u64)(uintptr_t)cx_jit_hle_skipfn);
    if (final && j->hle && (j->hleMask & 512) && !idleLen && !cacheLoop && (j->sys->cpu.msr & CX_MSR_DR) && cx_jit_std_map(j) &&
        !g_cxWii && phys + 35 * 4 <= CX_RAM_SIZE && cx_load_be32(ram + phys) == s_ndJudge[0] && ndjudge_match(ram + phys, pc))
        emit_hle_c_ret(g, pc, (u64)(uintptr_t)cx_jit_hle_ndjudge);
    if (final && j->hle && (j->hleMask & 256) && !idleLen && !cacheLoop && (j->sys->cpu.msr & CX_MSR_DR) && cx_jit_std_map(j) &&
        hle_words_match(ram + phys, pc, s_mk5b564, 88))
        emit_hle_c(g, pc, (u64)(uintptr_t)cx_jit_hle_mk5b564);
    if (rcFn) emit_hle_c(g, pc, (u64)(uintptr_t)rcFn);
    if (hleWait) emit_hle_c(g, pc, (u64)(uintptr_t)cx_jit_hle_wait);
    if (final && g_cxWatchPc == pc && !idleLen && !cacheLoop) emit_hle_c(g, pc, (u64)(uintptr_t)cx_jit_watch);
    if (hleYield)
    {
        j->yieldBitsOff = yBits;
        j->yieldLockOff = yLock;
        j->yieldQueues = yQueues;
        emit_hle_c(g, pc, (u64)(uintptr_t)cx_jit_hle_yield);
    }
    if (hleConcat) emit_hle_concat(g, hleTable, 51);
    else if (hleM44) emit_hle_m44(g);
    else if (hlePosMtx) emit_hle_loadmtx(g, 20, 0);
    else if (hleTexMtx) emit_hle_loadmtx(g, 29, 1);
    else if (hleSplit >= 0) emit_hle_split(g, hleSplit == HLE_SPLIT_TEX ? 40 : 28, hleSplit);
    if (final) b->special = idleLen || cacheLoop || c->pos != specialPos;
    g->loopMode = final && j->loopCopy && !idleLen && !cacheLoop && !j->noChain ? 1 : 0;
    if (j->clock) { u64 tN = j->clock(); j->stats.cpTicks[final ? 1 : 0][0] += tN - tStage; tStage = tN; }
    for (;;)
    {
    for (n = 0; n < (j->maxInsns ? j->maxInsns : CX_JIT_MAX_INSNS) && !ended; n++, o++)
    {
        u32 ipc = spc + o * 4, op;
        g->insn = n;
        g->insnTick = g->tick;
        g->segLen[g->nSeg - 1] = o;
        if (o && !(ipc & 0xFFF)) break;
        if (g->nSlow + SLOW_PER_INSN > MAX_SLOW) break;
        if (n && c->pos + g->slowWords + INSN_WORDS > BLOCK_WORDS) break;
        if (g->nSeg == 1 && n && n >= idleLen && !(j->prof && j->traceFollow) && !j->noStopAtBlock && cx_jit_block_at(j, ipc, phys + n * 4)) break;
        if (j->prof && cx_jit_prof_total(j, ipc)) g->profFrom = ipc;
        op = cx_load_be32(ram + sphys + o * 4);
        g->words[n] = op;
        if (g->joinsOn && g->segJoinable && n) join_label(g, ipc);
        g->insnAt[n] = c->pos;
        g->pc = ipc;
        g->insnSlow = g->nSlow;
        g->fm = g->fmBlock && ((op >> 26) >= 32 || (op >> 26) == 31 || (op >> 26) == 4) && !cx_jit_fm_learned(j, ipc);
        if (final && j->insnCount && g->icBase + n < j->insnCountCap)
        {
            ppc_li64(c, 12, (u64)(uintptr_t)&j->insnCount[g->icBase + n]);
            ppc_ld(c, 11, 0, 12);
            ppc_addi(c, 11, 11, 1);
            ppc_std(c, 11, 0, 12);
        }
        if (final && j->profBlocks && pc == j->profPc)
        {
            ppc_put(c, 0x7C0C42E6u);
            load_ptr(c, 12, (s32)offsetof(CxJit, profPrev), JR_JIT);
            ppc_ld(c, 11, (s32)offsetof(CxJit, profLast), JR_JIT);
            ppc_subf(c, 11, 11, 0);
            ppc_ld(c, 9, 0, 12);
            ppc_add(c, 9, 9, 11);
            ppc_std(c, 9, 0, 12);
            ppc_std(c, 0, (s32)offsetof(CxJit, profLast), JR_JIT);
#if defined(CX_JIT_ABI_XBOX)
            ppc_li32u(c, 12, (u32)(uintptr_t)&j->profInsn[n]);
#else
            ppc_li64(c, 12, (u64)(uintptr_t)&j->profInsn[n]);
#endif
            store_ptr(c, 12, (s32)offsetof(CxJit, profPrev), JR_JIT);
        }
        if (is_block_end(op))
        {
            int r = j->noNative ? 0 : emit_branch(g, op);
            if (r == 3)
            {
                nNative++;
                g->segLeaf = g->followJoin;
                g->segJoinable = g->followJoin && g->joinsOn;
                if (g->followJoin)
                {
                    u32 t;
                    for (t = 0; t < g->nFollowJoinT; t++)
                        if (!pc_in(g->joinFwd, g->nJoinFwd, g->followJoinT[t]) && g->nJoinFwd < CX_JIT_MAX_INSNS)
                            g->joinFwd[g->nJoinFwd++] = g->followJoinT[t];
                    g->j->stats.leafJoins++;
                }
                g->followJoin = 0;
                g->segLen[g->nSeg - 1] = o + 1;
                spc = g->followPc;
                sphys = g->followPhys;
                g->segPc[g->nSeg] = spc;
                g->segPhys[g->nSeg] = sphys;
                g->segLen[g->nSeg] = 0;
                g->nSeg++;
                o = 0xFFFFFFFFu;
                continue;
            }
            if (r == 2)
            {
                nNative++;
                continue;
            }
            ended = 1;
            if (r)
            {
                u32 t;
                nNative++;
                if (j->joinResume && g->joinsOn && g->segJoinable && g->nSeg < CX_JIT_MAX_SEG && n + 2 < CX_JIT_MAX_INSNS &&
                    c->pos + g->slowWords + 2 * INSN_WORDS < BLOCK_WORDS && g->nSlow + 2 * SLOW_PER_INSN <= MAX_SLOW &&
                    (t = join_next_target(g, ipc)) != 0)
                {
                    u32 pageBase = (sphys + o * 4) & ~0xFFFu;
                    g->segLen[g->nSeg - 1] = o + 1;
                    spc = t;
                    sphys = pageBase | (t & 0xFFFu);
                    g->segPc[g->nSeg] = spc;
                    g->segPhys[g->nSeg] = sphys;
                    g->segLen[g->nSeg] = 0;
                    g->nSeg++;
                    g->segLeaf = 0;
                    o = 0xFFFFFFFFu;
                    join_resume(g, t, ram + pageBase);
                    ended = 0;
                }
                continue;
            }
            if (op == 0x44000002u && cx_jit_syscall_hle_ok(j))
                emit_interp_fn(g, (u64)(uintptr_t)cx_jit_syscall);
            else
                emit_interp(g);
            nHelper++;
            exit_branch(g, ppc_b_fwd(c));
            continue;
        }
        if (final && j->padNops)
        {
            u32 pk;
            for (pk = 0; pk < j->padNops; pk++)
                if (j->padFp) ppc_fmr(c, 10 + (pk & 3), 0);
                else ppc_nop(c);
        }
        if (j->storeFwd) fwd_pre(g, op);
        if (!j->noNative && emit_native(g, op))
        {
            if (g->r1hKeep) r1h_after(g, op);
            if (j->storeFwd) fwd_post(g, op);
            fc_dup(g);
            if (j->staticRegs) rc_spill(g, j->staticRegs >= 2);
            g->pending++;
            nNative++;
            if (g->stopAfter)
            {
                exit_to(g, ipc + 4);
                ended = 1;
            }
        }
        else
        {
            emit_interp(g);
            if (g->r1hKeep) r1h_after(g, op);
            nHelper++;
        }
    }
    g->segLen[g->nSeg - 1] = o;
    if (!ended) exit_to(g, spc + o * 4);
    if (g->loopMode != 3) break;
    if (j->clock) { u64 tN = j->clock(); j->stats.cpTicks[final ? 1 : 0][1] += tN - tStage; tStage = tN; }
    loopA.n = n;
    loopA.nSeg = g->nSeg;
    memcpy(loopA.segPc, g->segPc, sizeof(loopA.segPc));
    memcpy(loopA.segPhys, g->segPhys, sizeof(loopA.segPhys));
    memcpy(loopA.segLen, g->segLen, sizeof(loopA.segLen));
    g->loopHead = c->pos;
    for (k = 0; k < g->nLoopJumps; k++)
    {
        s32 off = (s32)(c->pos - g->loopJumps[k]) * 4;
        c->buf[g->loopJumps[k]] = 0x48000000u | ((u32)off & 0x03FFFFFCu);
    }
    g->nLoopJumps = 0;
    loopA.evAt = event_within(c, (s32)n, 12);
    g->rs = g->loopS;
    g->pending = 0;
    g->kmask = 0;
    g->hpGuest = -1;
    g->single = 0;
    g->nFwd = 0;
    g->lrKnown = 0;
    g->fusePc = 0;
    g->fdup = 0;
    g->fpOk = g->loopFpOk;
    g->fpscrOk = g->loopFpscrOk;
    g->lsqeOk = g->loopLsqeOk;
    g->gqrOk = g->loopGqrOk;
    g->nSeg = 1;
    g->segLen[0] = 0;
    spc = pc;
    sphys = phys;
    o = 0;
    ended = 0;
    g->loopMode = 2;
    j->stats.loopCopies++;
    }
    if (g->loopMode == 2)
    {
        ppc_patch_here(c, loopA.evAt);
        g->rs = g->loopS;
        g->pending = 0;
        exit_to(g, pc);
        n = loopA.n;
        g->nSeg = loopA.nSeg;
        memcpy(g->segPc, loopA.segPc, sizeof(loopA.segPc));
        memcpy(g->segPhys, loopA.segPhys, sizeof(loopA.segPhys));
        memcpy(g->segLen, loopA.segLen, sizeof(loopA.segLen));
    }
    g->loopMode = 0;
    g->lrKnown = 0;
    for (k = 0; k < g->nLate; k++) emit_return_point(g, g->latePc[k]);
    bodyWords = c->pos;
    for (k = 0; k < g->nJoin; k++) join_stub(g, &g->join[k], n);
    for (k = 0; k < g->nTail; k++)
    {
        const Gen::TailExit *t = &g->tail[k];
        s32 off = (s32)(c->pos - t->at) * 4;
        if (off > 32767) c->overflow = 1;
        ppc_patch_here(c, t->at);
        g->rs = t->rs;
        g->pending = t->pending;
        if (t->indirect) exit_to_reg(g, 3);
        else exit_to(g, t->target);
    }
    for (k = 0; k < g->nSlow; k++)
    {
        g->slow[k].trampAt = 0xFFFFFFFFu;
        if (g->slow[k].fm && (j->dense & CX_JIT_DENSE_FMSTUB) && j->memSize <= CX_JIT_MAX_MEM) continue;
        if (!g->slow[k].fm) ppc_patch_here(c, g->slow[k].branchAt);
        g->slow[k].trampAt = c->pos;
        ppc_put(c, 0x48000000u);
    }
    b->idle = ended && idleLen && ((g->nSeg == 1 && !idleGet && n == idleLen) ||
                                   (g->nSeg == 3 && idleGet && n == idleLen + idleGet && g->segPc[0] == pc));
    b->idleCall = b->idle && idleGet;
    if (final && b->idleCall) j->stats.idleCallLoops++;

    exitStub = (s32)c->pos;
    if ((j->dense & CX_JIT_DENSE_EXITSTUB) && !b->idle && j->exitStubAt != 0xFFFFFFFFu)
    {
        s32 at0 = (s32)(((u8 *)c->buf - j->mem) / 4), to = (s32)j->exitStubAt - at0;
        int ok = 1;
        for (k = 0; k < g->nExits && ok; k++)
        {
            u32 at = g->exits[k] & ~EXIT_R3;
            s32 off = (to + ((g->exits[k] & EXIT_R3) ? 1 : 0) - (s32)at) * 4;
            if ((c->buf[at] >> 26) == 16 && (off < -32768 || off > 32767)) ok = 0;
        }
        if (ok) exitStub = to;
    }
    if (exitStub == (s32)c->pos)
    {
        s32 off = (s32)((u8 *)(b->idle ? j->rtExitSlow : j->rtExit) - (u8 *)(c->buf + c->pos));
        ownStub = !b->idle;
        ppc_put(c, 0x48000000u | ((u32)off & 0x03FFFFFCu));
        off = (s32)((u8 *)(b->idle ? j->rtExitSlowR3 : j->rtExitR3) - (u8 *)(c->buf + c->pos));
        ppc_put(c, 0x48000000u | ((u32)off & 0x03FFFFFCu));
    }
    for (k = 0; k < g->nPoly; k++)
    {
        Gen::LinkRec *r;
        s32 off;
        if (g->nLinkRec >= sizeof(g->linkRec) / sizeof(g->linkRec[0]))
        {
            c->overflow = 1;
            break;
        }
        ppc_patch_here(c, g->polyBne[k]);
        off = (s32)((u8 *)j->rtPolyReq - (u8 *)(c->buf + c->pos));
        ppc_put(c, 0x48000001u | ((u32)off & 0x03FFFFFCu));
        r = &g->linkRec[g->nLinkRec++];
        *r = g->linkRec[g->polyRec[k]];
        r->at = c->pos;
        ppc_put(c, 0);
        ppc_put(c, 0);
    }
    if (checkAt != 0xFFFFFFFFu)
    {
        s32 off;
        c->buf[checkAt] |= (j->lateEvents ? 1 : n) & 0xFFFF;
        ppc_patch_here(c, evBranch);
        ppc_lis(c, 3, (s32)(s16)(pc >> 16));
        ppc_ori(c, 3, 3, pc & 0xFFFF);
        off = (s32)((u8 *)j->rtExitR3 - (u8 *)(c->buf + c->pos));
        ppc_put(c, 0x48000000u | ((u32)off & 0x03FFFFFCu));
    }
    for (k = 0; k < g->nExits; k++)
    {
        u32 at = g->exits[k] & ~EXIT_R3;
        s32 off = (exitStub + ((g->exits[k] & EXIT_R3) ? 1 : 0) - (s32)at) * 4;
        if ((c->buf[at] >> 26) == 16)
        {
            if (off < -32768 || off > 32767) c->overflow = 1;
            c->buf[at] = (c->buf[at] & ~0xFFFCu) | ((u32)off & 0xFFFCu);
        }
        else c->buf[at] = (c->buf[at] & ~0x03FFFFFCu) | ((u32)off & 0x03FFFFFCu);
    }
    if (j->clock) { u64 tN = j->clock(); j->stats.cpTicks[final ? 1 : 0][2] += tN - tStage; tStage = tN; }
    hot = *c;
    hotBuf = hot.buf;
    c->buf = (u32 *)(j->mem + j->coldUsed);
    c->pos = 0;
    c->cap = (cold_end(j) - j->coldUsed) / 4;
    c->overflow = 0;
    for (k = 0; k < g->nSlow; k++)
    {
        Slow *s = &g->slow[k];
        CxJitSlowDesc d;
        CxJitSlowMap mp;
        u32 i, dkind, dmap;
        s->coldAt = (u32)((u8 *)(c->buf + c->pos) - j->mem) / 4;
        if (s->trampAt != 0xFFFFFFFFu)
        {
            s32 off = (s32)((u8 *)(c->buf + c->pos) - (u8 *)(hotBuf + s->trampAt));
            hotBuf[s->trampAt] = 0x48000000u | ((u32)off & 0x03FFFFFCu);
        }
        if (s->fifoFix)
        {
            const s32 o = (s32)offsetof(CxJit, fpScratch);
            s32 off;
            if (s->fifoKind == FPM_STFD) ppc_stfd(c, s->fifoF0, o, JR_JIT);
            else if (s->fifoKind == FPM_STFIW)
            {
                ppc_addi(c, 6, JR_JIT, o);
                ppc_stfiwx(c, s->fifoF0, 0, 6);
            }
            else
            {
                ppc_stfs(c, s->fifoF0, o, JR_JIT);
                if (s->fifoF1) ppc_stfs(c, s->fifoF1, o + 4, JR_JIT);
            }
            ppc_lwz(c, 11, o, JR_JIT);
            ppc_stwx(c, 11, 12, 9);
            if (s->fifoSize == 8)
            {
                ppc_lwz(c, 11, o + 4, JR_JIT);
                ppc_addi(c, 6, 9, 4);
                ppc_stwx(c, 11, 12, 6);
            }
            off = (s32)((u8 *)(hotBuf + s->fifoJoin) - (u8 *)(c->buf + c->pos));
            ppc_put(c, 0x48000000u | ((u32)off & 0x03FFFFFCu));
            continue;
        }
        if (s->fcmpNan)
        {
            s32 off;
            ppc_fmr(c, 1, s->fcmpA);
            ppc_fmr(c, 2, s->fcmpB);
            ppc_mr(c, 3, JR_CPU);
            ppc_li(c, 4, (s32)s->fcmpOrdered);
            call_c_kind(g, (const void *)cx_jit_fcmp_nan, 1);
            ppc_lis(c, 0, s->fcmpField ? 0x0100 : 0x1000);
            ppc_put(c, 0x7C100120u | (0u << 21) | ((0x80u >> s->fcmpField) << 12));
            off = (s32)((u8 *)(hotBuf + s->fcmpJoin) - (u8 *)(c->buf + c->pos));
            ppc_put(c, 0x48000000u | ((u32)off & 0x03FFFFFCu));
            continue;
        }
        if (s->fifoFull)
        {
            ppc_li(c, 0, 1);
            ppc_stw(c, 0, (s32)offsetof(CxJit, gatherFull), JR_JIT);
        }
        if (final) j->stats.coldStubs++;
        if (s->l1Kind)
        {
            u32 src = s->l1Kind == 1 ? 3 : s->l1Reg, notL1, l1At = c->pos;
            s32 off;
            if (j->diag && s->l1Kind == 1)
            {
                ppc_ld(c, 4, (s32)offsetof(CxJit, l1StubRuns), JR_JIT);
                ppc_addi(c, 4, 4, 1);
                ppc_std(c, 4, (s32)offsetof(CxJit, l1StubRuns), JR_JIT);
            }
            ppc_rlwinm(c, 0, src, 15, 17, 31);
            ppc_cmplwi(c, 0, 0, 0xE0000000u >> 17);
            notL1 = ppc_bc_fwd(c, 4, 0, PPC_EQ);
            ppc_rlwinm(c, 4, src, 0, 15, 31);
            ppc_oris(c, 4, 4, (u32)(j->sys->bus.l1 - j->sys->bus.ram) >> 16);
            if (s->l1Kind == 2) ppc_add(c, JR_HP, 4, JR_RAM);
            off = (s32)((u8 *)(hotBuf + s->l1Join) - (u8 *)(c->buf + c->pos));
            ppc_put(c, 0x48000000u | ((u32)off & 0x03FFFFFCu));
            ppc_patch_here(c, notL1);
            if (s->l1Kind == 1 && j->vmTab)
            {
                u32 notVm, nearEnd;
                ppc_rlwinm(c, 0, 3, 0, 20, 31);
                ppc_cmplwi(c, 0, 0, 0xFF8);
                nearEnd = ppc_bc_fwd(c, 12, 0, PPC_GT);
                if (j->diag)
                {
                    ppc_ld(c, 4, (s32)offsetof(CxJit, vmStubRuns), JR_JIT);
                    ppc_addi(c, 4, 4, 1);
                    ppc_std(c, 4, (s32)offsetof(CxJit, vmStubRuns), JR_JIT);
                }
                load_ptr(c, 4, (s32)offsetof(CxJit, vmTab), JR_JIT);
                ppc_rlwinm(c, 0, 3, 22, 10, 29);
                ppc_lwzx(c, 4, 4, 0);
                if (s->l1Store)
                    ppc_rlwinm(c, 0, 4, 0, 31, 31);
                ppc_cmplwi(c, 0, s->l1Store ? 0 : 4, 0);
                notVm = ppc_bc_fwd(c, 12, 0, PPC_EQ);
                ppc_rlwimi(c, 4, 3, 0, 20, 31);
                off = (s32)((u8 *)(hotBuf + s->l1Join) - (u8 *)(c->buf + c->pos));
                ppc_put(c, 0x48000000u | ((u32)off & 0x03FFFFFCu));
                ppc_patch_here(c, notVm);
                ppc_patch_here(c, nearEnd);
            }
            if (final) j->stats.coldWordsL1 += c->pos - l1At;
        }
        if (s->zeroHp) ppc_li(c, JR_HP, 0);
        if (s->eaReg >= 0) ppc_addi(c, 3, (u32)s->eaReg, s->eaOff);
        memset(&d, 0, sizeof(d));
        memset(&mp, 0, sizeof(mp));
        d.pc = s->pc;
        d.pending = (u16)s->pending;
        d.index = (u16)s->index;
        d.blk = (u16)(g->blk - j->blocks);
        if (s->pending > 0xFFFF || s->index > 0xFFFF || (u32)(g->blk - j->blocks) > 0xFFFF)
        {
            c->overflow = 1;
            break;
        }
        for (i = 0; i < 12; i++) mp.bGuest[i] = mp.rGuest[i] = -1;
        for (i = 0; i < 20; i++) mp.bFguest[i] = mp.rFguest[i] = -1;
        for (i = 0; i < RC_COUNT; i++)
        {
            mp.bGuest[i] = s->atBranch.guest[i];
            mp.rGuest[i] = s->exitAfter ? -1 : s->atResume.guest[i];
        }
        for (i = 0; i < FC_COUNT; i++)
        {
            mp.bFguest[i] = s->atBranch.fguest[i];
            mp.rFguest[i] = s->exitAfter ? -1 : s->atResume.fguest[i];
        }
        mp.bDirty = s->atBranch.dirty | j->pinMask;
        mp.bFdirty = s->atBranch.fdirty | j->fpinMask;
        dmap = cx_jit_slow_map(j, &mp);
        if (dmap == 0xFFFFFFFFu)
        {
            c->overflow = 1;
            break;
        }
        if (s->exitAfter) dkind = CX_SLOW_EXIT;
        else if (s->ioLoad)
        {
            dkind = CX_SLOW_LOAD;
            d.io = (u16)(s->ioLoad | (s->ioDest << 8));
        }
        else if (s->fifoFull)
        {
            dkind = CX_SLOW_STORE;
            d.io = (u16)s->fifoSize;
        }
        else if (s->ioSize)
        {
            u32 toSlow;
            dkind = CX_SLOW_STORE;
            d.io = (u16)s->ioSize;
            toSlow = emit_gather_inline(g, s, hotBuf + s->resumeAt);
            if (s->ioFp)
            {
                u32 kind = s->ioFp - 1;
                const s32 o = (s32)offsetof(CxJit, fpScratch);
                if (kind == FPM_STFD)
                {
                    ppc_stfd(c, s->ioF0, o, JR_JIT);
                    ppc_lwz(c, 8, o, JR_JIT);
                    ppc_lwz(c, 10, o + 4, JR_JIT);
                }
                else if (kind == FPM_STFIW)
                {
                    ppc_addi(c, 9, JR_JIT, o);
                    ppc_put(c, (31u << 26) | (s->ioF0 << 21) | (0u << 16) | (9u << 11) | (983u << 1));
                    ppc_lwz(c, 8, o, JR_JIT);
                }
                else
                {
                    ppc_stfs(c, s->ioF0, o, JR_JIT);
                    ppc_lwz(c, 8, o, JR_JIT);
                    if (s->ioF1)
                    {
                        ppc_stfs(c, s->ioF1, o + 4, JR_JIT);
                        ppc_lwz(c, 10, o + 4, JR_JIT);
                    }
                }
            }
            else
            {
                if (s->ioHi != 8) ppc_mr(c, 8, s->ioHi);
                if (s->ioSize == 8 && s->ioLo != 10) ppc_mr(c, 10, s->ioLo);
            }
            ppc_patch_here(c, toSlow);
        }
        else dkind = CX_SLOW_INTERP;
        if (s->leaveAfter && !s->exitAfter) dkind |= CX_SLOW_LEAVE;
        d.mapKind = dmap | dkind << 20;
        {
            s32 off = (s32)((u8 *)j->rtSlow - (u8 *)(c->buf + c->pos));
            ppc_put(c, 0x48000001u | ((u32)off & 0x03FFFFFCu));
        }
        if (c->pos + CX_SLOW_DESC_WORDS + 1 > c->cap)
        {
            c->overflow = 1;
            break;
        }
        memcpy(c->buf + c->pos, &d, sizeof(d));
        c->pos += CX_SLOW_DESC_WORDS;
        if (final) j->stats.coldWordsDesc += CX_SLOW_DESC_WORDS;
        if ((s->fifoFull || j->fifoKeepSlow) && !j->rtSlowReload)
        {
            ppc_lwz(c, 9, (s32)offsetof(CxJit, gatherLen), JR_JIT);
            load_ptr(c, 12, (s32)offsetof(CxJit, gatherPtr), JR_JIT);
        }
        {
            const u32 *to = s->exitAfter ? hotBuf + exitStub : hotBuf + s->resumeAt;
            s32 off = (s32)((const u8 *)to - (const u8 *)(c->buf + c->pos));
            ppc_put(c, 0x48000000u | ((u32)off & 0x03FFFFFCu));
        }
    }
    for (k = 0; k < g->nLinkRec; k++)
    {
        Gen::LinkRec *r = &g->linkRec[k];
        u32 i;
        if (c->pos & 1) ppc_put(c, 0);
        if (c->pos + CX_JIT_LINK_DATA_WORDS > c->cap)
        {
            c->overflow = 1;
            break;
        }
        hotBuf[r->at] = (u32)((u8 *)(c->buf + c->pos) - j->mem);
        for (i = 0; i < CX_JIT_LINK_DATA_WORDS; i++) c->buf[c->pos++] = r->w[i];
    }
    if (j->clock) { u64 tN = j->clock(); j->stats.cpTicks[final ? 1 : 0][3] += tN - tStage; tStage = tN; }
    coldWords = c->pos;
    coldOverflow = c->overflow;
    if (final && !c->overflow)
    {
        j->stats.coldBlocks++;
        j->stats.coldWords += coldWords;
        j->stats.coldWordsLink += (u64)g->nLinkRec * CX_JIT_LINK_DATA_WORDS;
    }
    coldBuf = c->buf;
    *c = hot;
    if (coldOverflow) c->overflow = 1;
    if (c->overflow) return -1;
    if (j->clock) { u64 tN = j->clock(); j->stats.cpTicks[final ? 1 : 0][4] += tN - tStage; tStage = tN; }
    if (!final)
    {
        memcpy(s_passWords, g->words, sizeof(s_passWords));
        s_passLen = n;
        s_passNSeg = g->nSeg;
        for (k = 0; k < g->nSeg; k++)
        {
            s_passSegPc[k] = g->segPc[k];
            s_passSegPhys[k] = g->segPhys[k];
            s_passSegLen[k] = g->segLen[k];
        }
        s_passBodyWords = bodyWords;
        return (int)n;
    }
    if (j->dumpFile)
    {
        FILE *f = (FILE *)j->dumpFile;
        u32 w;
        fprintf(f, "block %08X %u %llX %u %u ", pc, n, (unsigned long long)(uintptr_t)c->buf, c->pos, bodyWords);
        for (w = 0; w < n; w++) fprintf(f, "%u%c", g->insnAt[w], w + 1 == n ? ' ' : ',');
        for (w = 0; w < g->nSeg; w++) fprintf(f, "%s%08X:%u", w ? ";" : "s=", g->segPc[w], g->segLen[w]);
        fprintf(f, " cold=%u ic=%u\n", coldWords, j->insnCount ? g->icBase : 0xFFFFFFFFu);
        for (w = 0; w < n; w++) fprintf(f, "%08X%c", g->words[w], w + 1 == n ? '\n' : ' ');
        for (w = 0; w < c->pos; w++) fprintf(f, "%08X%c", c->buf[w], w + 1 == c->pos ? '\n' : ' ');
        fflush(f);
    }
    if (j->insnCount) j->insnCountNext = g->icBase + n;
    b->fpAssumed = (u32)g->fpAssumed;
    b->insns = n;
    b->firstInsns = g->segLen[0];
    b->nSeg = g->nSeg - 1;
    for (k = 1; k < g->nSeg; k++)
    {
        b->segPhys[k - 1] = g->segPhys[k];
        b->segPc[k - 1] = g->segPc[k];
        b->segInsns[k - 1] = g->segLen[k];
    }
    if (b->nSeg) j->stats.followed += b->nSeg;
    b->body = c->buf;
    if (g->nRet)
    {
        const CxGekko *cpu = &j->sys->cpu;
        u32 gen = ((cpu->msr & CX_MSR_IR) && !(cpu->ibat[pc >> CX_BAT_SHIFT] & CX_BAT_VALID))
                      ? 0xFFFFFFFFu : cx_jit_ctx(j, cpu);
        if (gen != 0xFFFFFFFFu)
            for (k = 0; k < g->nRet; k++)
            {
                CxJitRet *e = &j->retArr[(g->retPc[k] >> 2) & (CX_JIT_RET_SIZE - 1)];
                e->pc = g->retPc[k];
                e->gen = gen;
                e->host = (u64)(uintptr_t)(c->buf + g->retAt[k]);
                j->stats.retPoints++;
            }
    }
    for (k = 0; k < g->nSlow; k++)
    {
        const Slow *s = &g->slow[k];
        u32 base = (u32)((u8 *)c->buf - j->mem) / 4;
        if (!s->fm || j->fmCount >= j->fmCap) continue;
        j->fmTab[4 * j->fmCount] = base + s->branchAt;
        j->fmTab[4 * j->fmCount + 1] = base + s->resumeAt;
        j->fmTab[4 * j->fmCount + 2] = s->trampAt != 0xFFFFFFFFu ? base + s->trampAt : s->coldAt;
        j->fmTab[4 * j->fmCount + 3] = s->gpc;
        j->fmCount++;
    }
    if (j->flushIcache)
    {
        u64 tf = j->clock ? j->clock() : 0;
        j->flushIcache(c->buf, c->pos * 4);
        if (coldWords) j->flushIcache(coldBuf, coldWords * 4);
        if (j->clock) j->stats.ticksIcache += j->clock() - tf;
    }
    if (ownStub) j->exitStubAt = (u32)((u8 *)c->buf - j->mem) / 4 + (u32)exitStub;
    j->memUsed += (c->pos * 4 + 15) & ~15u;
    j->memUsed += j->gapWords * 4;
    j->coldUsed += (coldWords * 4 + 15) & ~15u;
    j->stats.codeBytes += (c->pos + coldWords) * 4;
    j->stats.blocksCompiled++;
    j->stats.nativeInsns += nNative;
    j->stats.helperInsns += nHelper;
    if (j->clock) { u64 tN = j->clock(); j->stats.cpTicks[final ? 1 : 0][5] += tN - tStage; tStage = tN; }
    return (int)n;
}

volatile int g_cxJitCompiling;

static CxJitBlock *jit_compile(CxJit *j, u32 pc, u32 phys);
CxJitBlock *cx_jit_compile(CxJit *j, u32 pc, u32 phys)
{
    CxJitBlock *b;
    void (*lock)(CxJit *, int) = g_cxJitLock;
    if (lock) lock(j, 1);
    g_cxJitCompiling = 1;
    b = jit_compile(j, pc, phys);
    g_cxJitCompiling = 0;
    if (lock) lock(j, 0);
    return b;
}

static CxJitBlock *jit_compile(CxJit *j, u32 pc, u32 phys)
{
    s_down = j->downCount;
    static Gen gen;
    CxJitBlock *b;
    if (j->memUsed + 32768 > j->coldBase || j->coldUsed + 65536 > cold_end(j) ||
        j->slowMapCount + 1024 > j->slowMapCap) return NULL;
    b = cx_jit_new_block(j, pc, phys);
    if (!b) return NULL;
    gen.nLiveIn = 0;
    int n0, n1;
    u64 t0 = j->clock ? j->clock() : 0, t1, t2;
    s_nBackKnow = 0;
    s_backOff = 0;
    n0 = compile_pass(j, b, &gen, pc, phys, 0, 0);
    t1 = j->clock ? j->clock() : 0;
    {
        u32 caLen = n0 < 0 ? 0 : (u32)n0;
        int tries = 0;
        s_backBad = 0;
        n1 = n0 < 0 ? -1 : compile_pass(j, b, &gen, pc, phys, 1, caLen);
        for (;;)
        {
            if (n1 >= 0 && s_backBad)
            {
                if (++tries >= 2) s_backOff = 1;
                j->stats.joinKnowRetries++;
            }
            else if (n1 >= 0 && caLen && gen.caNeed && (u32)n1 <= gen.caNeed) caLen = 0;
            else break;
            s_backBad = 0;
            n1 = compile_pass(j, b, &gen, pc, phys, 1, caLen);
        }
    }
    t2 = j->clock ? j->clock() : 0;
    j->stats.ticksPass0 += t1 - t0;
    j->stats.ticksPass1 += t2 - t1;
    j->stats.compiles++;
    if (n1 < 0)
    {
        j->blockCount--;
        return NULL;
    }
    cx_jit_add_block(j, b);
    if (j->clock) j->stats.ticksAdd += j->clock() - t2;
    return b;
}
