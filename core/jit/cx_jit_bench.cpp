// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_jit_bench.h"

#include <math.h>
#include <string.h>

#include "cx_jit.h"
#include "cx_ppc_emit.h"
#include "../common/cx_endian.h"
#include "../common/cx_log.h"
#include "../cpu/cx_gekko.h"
#include "../hw/cx_hw.h"

static u32 i_add(u32 d, u32 a, u32 b) { return 0x7C000214u | d << 21 | a << 16 | b << 11; }
static u32 i_xor(u32 a, u32 s, u32 b) { return 0x7C000278u | s << 21 | a << 16 | b << 11; }
static u32 i_rlwinm(u32 a, u32 s, u32 sh, u32 mb, u32 me) { return 0x54000000u | s << 21 | a << 16 | sh << 11 | mb << 6 | me << 1; }
static u32 i_addi(u32 d, u32 a, s32 imm) { return 0x38000000u | d << 21 | a << 16 | ((u32)imm & 0xFFFF); }
static u32 i_cmpwi(u32 crf, u32 a, s32 imm) { return 0x2C000000u | crf << 23 | a << 16 | ((u32)imm & 0xFFFF); }
static u32 i_beq(u32 crf, s32 disp) { return 0x41800000u | (crf * 4 + 2) << 16 | ((u32)disp & 0xFFFC); }
static u32 i_b(s32 disp) { return 0x48000000u | ((u32)disp & 0x03FFFFFC); }
static u32 i_bl(s32 disp) { return i_b(disp) | 1; }
static const u32 I_BLR = 0x4E800020u, I_BCTRL = 0x4E800421u;
static u32 i_mtctr(u32 s) { return 0x7C0903A6u | s << 21; }
static u32 i_mtlr(u32 s) { return 0x7C0803A6u | s << 21; }
static u32 i_mflr(u32 d) { return 0x7C0802A6u | d << 21; }
static u32 i_lwz(u32 d, s32 off, u32 a) { return 0x80000000u | d << 21 | a << 16 | ((u32)off & 0xFFFF); }
static u32 i_stw(u32 s, s32 off, u32 a) { return 0x90000000u | s << 21 | a << 16 | ((u32)off & 0xFFFF); }
static u32 i_stwu(u32 s, s32 off, u32 a) { return 0x94000000u | s << 21 | a << 16 | ((u32)off & 0xFFFF); }
static u32 i_lwzx(u32 d, u32 a, u32 b) { return 0x7C00002Eu | d << 21 | a << 16 | b << 11; }
static u32 i_stwx(u32 s, u32 a, u32 b) { return 0x7C00012Eu | s << 21 | a << 16 | b << 11; }
static u32 i_psq_l(u32 d, s32 off, u32 a, u32 w, u32 i) { return 0xE0000000u | d << 21 | a << 16 | w << 15 | i << 12 | ((u32)off & 0xFFF); }
static u32 i_psq_st(u32 s, s32 off, u32 a, u32 w, u32 i) { return 0xF0000000u | s << 21 | a << 16 | w << 15 | i << 12 | ((u32)off & 0xFFF); }
static u32 i_ps_madd(u32 d, u32 a, u32 c, u32 b) { return 0x1000003Au | d << 21 | a << 16 | b << 11 | c << 6; }
static u32 i_ps_add(u32 d, u32 a, u32 b) { return 0x1000002Au | d << 21 | a << 16 | b << 11; }
static u32 i_fmadd(u32 d, u32 a, u32 c, u32 b) { return 0xFC00003Au | d << 21 | a << 16 | b << 11 | c << 6; }
static u32 i_lfs(u32 d, s32 off, u32 a) { return 0xC0000000u | d << 21 | a << 16 | ((u32)off & 0xFFFF); }
static u32 i_stfs(u32 s, s32 off, u32 a) { return 0xD0000000u | s << 21 | a << 16 | ((u32)off & 0xFFFF); }
static u32 i_fadds(u32 d, u32 a, u32 b) { return 0xEC00002Au | d << 21 | a << 16 | b << 11; }

enum { CODE = 0x80003000u, FUNC = 0x80003800u, DATA = 0x80100000u, STACK = 0x80200000u };

struct Asm
{
    CxSystem *s;
    u32 pc;
};

static void put(Asm *a, u32 w)
{
    cx_store_be32(a->s->bus.ram + (a->pc & CX_RAM_MASK), w);
    a->pc += 4;
}

static void back(Asm *a) { put(a, i_b((s32)CODE - (s32)a->pc)); }

static u32 p_int48(Asm *a)
{
    u32 k;
    for (k = 0; k < 12; k++)
    {
        put(a, i_add(5, 5, 9));
        put(a, i_rlwinm(6, 6, 1, 0, 31));
        put(a, i_xor(7, 7, 10));
        put(a, i_addi(8, 8, 1));
    }
    back(a);
    return 49;
}

static u32 p_int4(Asm *a)
{
    put(a, i_add(5, 5, 9));
    put(a, i_rlwinm(6, 6, 1, 0, 31));
    put(a, i_xor(7, 7, 10));
    put(a, i_addi(8, 8, 1));
    back(a);
    return 5;
}

static u32 cmp_loop(Asm *a, u32 crf)
{
    u32 k;
    for (k = 0; k < 12; k++)
    {
        put(a, i_cmpwi(crf, 9, -1));
        put(a, i_beq(crf, 8));
        put(a, i_addi(5, 5, 1));
    }
    back(a);
    return 37;
}
static u32 p_cmp(Asm *a) { return cmp_loop(a, 0); }
static u32 p_cmp7(Asm *a) { return cmp_loop(a, 7); }

static u32 p_ldst(Asm *a)
{
    u32 k;
    for (k = 0; k < 12; k++)
    {
        put(a, i_lwz(6, (s32)(8 * k), 4));
        put(a, i_addi(6, 6, 1));
        put(a, i_stw(6, (s32)(8 * k + 4), 4));
    }
    back(a);
    return 37;
}

static u32 p_ldstx(Asm *a)
{
    u32 k;
    for (k = 0; k < 12; k++)
    {
        put(a, i_lwzx(6, 4, 11));
        put(a, i_addi(6, 6, 1));
        put(a, i_stwx(6, 4, 13));
    }
    back(a);
    return 37;
}

static u32 p_call(Asm *a)
{
    put(a, i_bl((s32)FUNC - (s32)a->pc));
    put(a, i_addi(5, 5, 1));
    back(a);
    a->pc = FUNC;
    put(a, i_addi(6, 6, 1));
    put(a, I_BLR);
    return 5;
}

static u32 p_callframe(Asm *a)
{
    put(a, i_bl((s32)FUNC - (s32)a->pc));
    put(a, i_addi(5, 5, 1));
    back(a);
    a->pc = FUNC;
    put(a, i_mflr(0));
    put(a, i_stw(0, 4, 1));
    put(a, i_stwu(1, -16, 1));
    put(a, i_addi(6, 6, 1));
    put(a, i_lwz(0, 20, 1));
    put(a, i_addi(1, 1, 16));
    put(a, i_mtlr(0));
    put(a, I_BLR);
    return 11;
}

static u32 p_bctrl(Asm *a)
{
    put(a, i_mtctr(12));
    put(a, I_BCTRL);
    put(a, i_addi(5, 5, 1));
    back(a);
    a->pc = FUNC;
    put(a, i_addi(6, 6, 1));
    put(a, I_BLR);
    return 6;
}

static u32 p_bchain(Asm *a)
{
    u32 k;
    for (k = 0; k < 4; k++)
    {
        a->pc = CODE + 0x100 * k;
        put(a, i_addi(5 + k, 5 + k, 1));
        put(a, i_b(k == 3 ? (s32)CODE - (s32)a->pc : 0x100 - 4));
    }
    return 8;
}

static u32 madd_loop(Asm *a, int loadC, int dbl)
{
    u32 k;
    if (loadC) put(a, i_psq_l(6, 0, 4, 0, 0));
    for (k = 0; k < 12; k++)
    {
        u32 r = 1 + (k & 3);
        put(a, dbl ? i_fmadd(r, 5, 6, r) : i_ps_madd(r, 5, 6, r));
    }
    back(a);
    return loadC ? 14 : 13;
}
static u32 p_madd(Asm *a) { return madd_loop(a, 0, 0); }
static u32 p_maddl(Asm *a) { return madd_loop(a, 1, 0); }
static u32 p_fmadd(Asm *a) { return madd_loop(a, 0, 1); }

static u32 p_psadd(Asm *a)
{
    u32 k;
    for (k = 0; k < 12; k++)
    {
        u32 r = 1 + (k & 3);
        put(a, i_ps_add(r, r, 5));
    }
    back(a);
    return 13;
}

static u32 p_lfs(Asm *a)
{
    u32 k;
    for (k = 0; k < 4; k++)
    {
        put(a, i_lfs(1, (s32)(8 * k), 4));
        put(a, i_fadds(1, 1, 5));
        put(a, i_stfs(1, (s32)(8 * k + 4), 4));
    }
    back(a);
    return 13;
}

static u32 p_psq(Asm *a)
{
    u32 k;
    for (k = 0; k < 4; k++)
    {
        put(a, i_psq_l(1, (s32)(16 * k), 4, 0, 0));
        put(a, i_ps_add(1, 1, 5));
        put(a, i_psq_st(1, (s32)(16 * k + 8), 4, 0, 0));
    }
    back(a);
    return 13;
}

static u32 p_psqq(Asm *a)
{
    u32 k;
    for (k = 0; k < 4; k++)
    {
        put(a, i_psq_l(1, (s32)(16 * k), 4, 0, 2));
        put(a, i_ps_add(1, 1, 5));
        put(a, i_psq_st(1, (s32)(16 * k + 8), 4, 0, 2));
    }
    back(a);
    return 13;
}

static u32 p_psqu8(Asm *a)
{
    u32 k;
    for (k = 0; k < 4; k++)
    {
        put(a, i_psq_l(1, (s32)(16 * k), 4, 0, 3));
        put(a, i_ps_add(1, 1, 5));
        put(a, i_psq_st(1, (s32)(16 * k + 8), 4, 0, 3));
    }
    back(a);
    return 13;
}

struct Pattern
{
    const char *name;
    u32 (*write)(Asm *a);
};

static const Pattern s_patterns[] = {
    { "int48", p_int48 },
    { "int4", p_int4 },
    { "cmp_cr0", p_cmp },
    { "cmp_cr7", p_cmp7 },
    { "ldst", p_ldst },
    { "ldstx", p_ldstx },
    { "call_leaf", p_call },
    { "call_frame", p_callframe },
    { "bctrl", p_bctrl },
    { "b_chain", p_bchain },
    { "ps_madd", p_madd },
    { "ps_madd_lc", p_maddl },
    { "fmadd", p_fmadd },
    { "ps_add", p_psadd },
    { "lfs_stfs", p_lfs },
    { "psq", p_psq },
    { "psq_s16", p_psqq },
    { "psq_u8", p_psqu8 },
};

static void setup(CxSystem *s, const Pattern *p, u32 *insns)
{
    CxGekko *c = &s->cpu;
    Asm a;
    u32 k;
    memset(s->bus.ram + (CODE & CX_RAM_MASK), 0, 0x1000);
    for (k = 0; k < 256; k++)
    {
        cx_store_be32(s->bus.ram + (DATA & CX_RAM_MASK) + 4 * k, 0x3F800000u + k * 0x100);
        cx_store_be32(s->bus.ram + (STACK & CX_RAM_MASK) - 512 + 4 * k, 0);
    }
    a.s = s;
    a.pc = CODE;
    *insns = p->write(&a);
    memset(c->gpr, 0, sizeof(c->gpr));
    memset(c->ps0, 0, sizeof(c->ps0));
    memset(c->ps1, 0, sizeof(c->ps1));
    c->cr = 0;
    c->xer = 0;
    c->lr = 0;
    c->ctr = 0;
    c->fpscr = 0;
    c->msr = CX_MSR_FP | CX_MSR_IR | CX_MSR_DR | CX_MSR_RI;
    c->spr[CX_SPR_HID2] = 0xE0000000u;
    for (k = 0; k < 8; k++) c->spr[CX_SPR_GQR0 + k] = 0;
    c->spr[CX_SPR_GQR0 + 2] = 0x00070007u;
    c->spr[CX_SPR_GQR0 + 3] = 0x06040604u;
    c->spr[CX_SPR_IBAT0U] = 0x80001FFFu;
    c->spr[CX_SPR_IBAT0U + 1] = 0x00000002;
    c->spr[CX_SPR_DBAT0U] = 0x80001FFFu;
    c->spr[CX_SPR_DBAT0U + 1] = 0x00000002;
    c->spr[CX_SPR_DBAT0U + 2] = 0xC0001FFFu;
    c->spr[CX_SPR_DBAT0U + 3] = 0x0000002A;
    cx_gekko_update_bats(c);
    c->gpr[1] = STACK;
    c->gpr[4] = DATA;
    c->gpr[9] = 0;
    c->gpr[10] = 0x5A5A1234u;
    c->gpr[11] = 0x40;
    c->gpr[12] = FUNC;
    c->gpr[13] = 0x44;
    {
        u64 one = 0x3FF000001AD7F29Bull, c6 = 0x3FEFFF2E48E8A71Eull;
        c->ps0[5] = c->ps1[5] = one;
        c->ps0[6] = c->ps1[6] = c6;
    }
    c->fastFpu = 1;
    c->pc = CODE;
    c->exceptions = 0;
    c->stop = 0;
    cx_sched_init(&c->sched);
}

static int same_state(const CxGekko *x, const CxGekko *y)
{
    return !memcmp(x->gpr, y->gpr, sizeof(x->gpr)) && !memcmp(x->ps0, y->ps0, sizeof(x->ps0)) &&
           !memcmp(x->ps1, y->ps1, sizeof(x->ps1)) && x->cr == y->cr && x->xer == y->xer && x->lr == y->lr &&
           x->ctr == y->ctr && x->pc == y->pc && x->cycles == y->cycles;
}

static int guest_bench(CxSystem *s, u64 (*clock)(void), double cyclesPerTick, u64 guestCycles, const char *only);

struct HostPattern
{
    const char *name;
    void (*unit)(CxPpcCode *c, u32 k, u64 here);
};

#define U(name, body) static void name(CxPpcCode *c, u32 k, u64 here) { (void)k; (void)here; body; }
U(d_rlwinm, ppc_rlwinm(c, 5, 5, 1, 0, 31))
U(d_clrlwi, ppc_rlwinm(c, 5, 5, 0, 1, 31); ppc_addi(c, 5, 5, 1))
U(d_clrldi, ppc_clrldi(c, 5, 5, 32); ppc_addi(c, 5, 5, 1))
U(d_extsh, ppc_extsh(c, 5, 5))
U(d_extsb, ppc_extsb(c, 5, 5))
U(d_extsw, ppc_extsw(c, 5, 5))
U(d_slw, ppc_slw(c, 5, 5, 6))
U(d_srw, ppc_srw(c, 5, 5, 6))
U(d_sraw, ppc_sraw(c, 5, 5, 6))
U(d_srawi, ppc_srawi(c, 5, 5, 1))
U(d_rlwnm, ppc_put(c, (23u << 26) | (5u << 21) | (5u << 16) | (6u << 11) | (0u << 6) | (31u << 1)))
U(d_cntlzw, ppc_put(c, (31u << 26) | (5u << 21) | (5u << 16) | (26u << 1)))
U(d_mullw, ppc_mullw(c, 5, 5, 5))
U(d_mulhwu, ppc_mulhwu(c, 5, 5, 5))
U(d_mulli, ppc_mulli(c, 5, 5, 3))
U(d_divw, ppc_divw(c, 5, 5, 12))
U(d_addc, ppc_put(c, ppc_x(5, 5, 6, 10, 0)))
U(d_adde, ppc_put(c, ppc_x(5, 5, 6, 138, 0)))
U(d_addze, ppc_put(c, ppc_x(5, 5, 0, 202, 0)))
U(d_subfic, ppc_subfic(c, 5, 5, 7))
U(d_li32, ppc_lis(c, 5, 0x1234); ppc_ori(c, 5, 5, 0x5678); ppc_add(c, 6, 6, 5))
U(d_ld, ppc_ld(c, 7, 128, 7))
U(d_lwzu, ppc_put(c, ppc_d(33, 5, 7, 0)))
U(d_stwu, ppc_put(c, ppc_d(37, 5, 7, 0)))
U(d_lfsu, ppc_put(c, ppc_d(49, 1, 7, 0)))
static void t_lwz(CxPpcCode *c, u32 k, u64 here) { (void)here; ppc_lwz(c, 5 + (k & 1), (s32)(256 + 4 * k), 4); }
static void t_lhz(CxPpcCode *c, u32 k, u64 here) { (void)here; ppc_lhz(c, 5 + (k & 1), (s32)(256 + 4 * k), 4); }
static void t_lha(CxPpcCode *c, u32 k, u64 here) { (void)here; ppc_lha(c, 5 + (k & 1), (s32)(256 + 4 * k), 4); }
static void t_lbz(CxPpcCode *c, u32 k, u64 here) { (void)here; ppc_lbz(c, 5 + (k & 1), (s32)(256 + 4 * k), 4); }
static void t_lwzx(CxPpcCode *c, u32 k, u64 here) { (void)k; (void)here; ppc_lwzx(c, 5 + (k & 1), 4, 9); }
static void t_lhax(CxPpcCode *c, u32 k, u64 here) { (void)k; (void)here; ppc_lhax(c, 5 + (k & 1), 4, 9); }
static void t_lwa(CxPpcCode *c, u32 k, u64 here) { (void)here; ppc_lwa(c, 5 + (k & 1), (s32)(256 + 4 * k), 4); }
U(u_lhause, ppc_lha(c, 5, 256, 4); ppc_add(c, 6, 6, 5))
U(u_lhzext, ppc_lhz(c, 5, 256, 4); ppc_extsh(c, 5, 5); ppc_add(c, 6, 6, 5))
static void t_stw(CxPpcCode *c, u32 k, u64 here) { (void)here; ppc_stw(c, 5, (s32)(512 + 4 * k), 4); }
static void t_sth(CxPpcCode *c, u32 k, u64 here) { (void)here; ppc_sth(c, 5, (s32)(512 + 4 * k), 4); }
static void t_stb(CxPpcCode *c, u32 k, u64 here) { (void)here; ppc_stb(c, 5, (s32)(512 + 4 * k), 4); }
static void t_stwx(CxPpcCode *c, u32 k, u64 here) { (void)k; (void)here; ppc_stwx(c, 5, 4, 9); }
static void t_lfs(CxPpcCode *c, u32 k, u64 here) { (void)here; ppc_lfs(c, 4 + (k & 3), (s32)(800 + 8 * (k & 1)), 4); }
static void t_lfd(CxPpcCode *c, u32 k, u64 here) { (void)here; ppc_lfd(c, 4 + (k & 3), (s32)(800 + 8 * (k & 1)), 4); }
static void t_stfs(CxPpcCode *c, u32 k, u64 here) { (void)here; ppc_stfs(c, 1, (s32)(1024 + 4 * k), 4); }
static void t_stfd(CxPpcCode *c, u32 k, u64 here) { (void)here; ppc_stfd(c, 1, (s32)(1024 + 8 * k), 4); }
static void t_stfiwx(CxPpcCode *c, u32 k, u64 here) { (void)k; (void)here; ppc_stfiwx(c, 1, 0, 4); }
U(d_fmr, ppc_fmr(c, 1, 1))
U(d_fabs, ppc_fabs(c, 1, 1))
U(d_fneg, ppc_fneg(c, 1, 1))
U(d_fsel, ppc_put(c, ppc_a(63, 1, 1, 2, 3, 23)))
U(d_fadd, ppc_fadd(c, 1, 1, 2))
U(d_fadds, ppc_fadds(c, 1, 1, 2))
U(d_fmuls, ppc_fmuls(c, 1, 1, 2))
U(d_frsp, ppc_frsp(c, 1, 1))
static void t_fctiwz(CxPpcCode *c, u32 k, u64 here) { (void)here; ppc_fctiwz(c, 4 + (k & 3), 1); }
U(d_fdivs, ppc_fdivs(c, 1, 1, 2))
U(u_stfslfs, ppc_stfs(c, 1, 0, 4); ppc_lfs(c, 1, 0, 4))
U(t_cror, ppc_put(c, (19u << 26) | (21u << 21) | (22u << 16) | (23u << 11) | (449u << 1)))
U(t_crxor, ppc_put(c, (19u << 26) | (21u << 21) | (21u << 16) | (21u << 11) | (193u << 1)))
U(t_mfxer, ppc_put(c, 0x7CA102A6u))
U(t_mtxer, ppc_put(c, 0x7CC103A6u))
U(t_mtctr, ppc_mtctr(c, 6))
U(t_dcbt, ppc_dcbt(c, 4, 0))
U(t_cmpbc, ppc_cmpw(c, 6, 5, 6); ppc_put(c, (16u << 26) | (4u << 21) | (26u << 16) | 4u))
#undef U

static void h_empty(CxPpcCode *c, u32 k, u64 here) { (void)c; (void)k; (void)here; }
static void h_addchain(CxPpcCode *c, u32 k, u64 here) { (void)k; (void)here; ppc_addi(c, 5, 5, 1); }
static void h_cmpbc(CxPpcCode *c, u32 k, u64 here)
{
    (void)k; (void)here;
    ppc_cmpwi(c, 0, 6, -1);
    ppc_put(c, 0x41820008u);
    ppc_addi(c, 5, 5, 1);
}
static void h_cmpcr(CxPpcCode *c, u32 k, u64 here)
{
    (void)k; (void)here;
    ppc_cmpwi(c, 0, 6, -1);
    ppc_put(c, 0x7C000026u | (1u << 20) | (0x80u << 12));
    ppc_rlwinm(c, 0, 0, 0, 0, 2);
    ppc_rlwinm(c, 9, 10, 29, 3, 3);
    ppc_or(c, 0, 0, 9);
    ppc_rlwimi(c, 8, 0, 0, 0, 3);
    ppc_put(c, (21u << 26) | (8u << 21) | (7u << 16) | (2u << 6) | (2u << 1) | 1);
    ppc_put(c, 0x41820008u);
    ppc_addi(c, 5, 5, 1);
}
static void h_mfocrf(CxPpcCode *c, u32 k, u64 here) { (void)k; (void)here; ppc_put(c, 0x7C000026u | (1u << 20) | (0x80u << 12)); }
static void h_mfocrf_use(CxPpcCode *c, u32 k, u64 here)
{
    (void)k; (void)here;
    ppc_cmpwi(c, 0, 6, -1);
    ppc_put(c, 0x7C000026u | (1u << 20) | (0x80u << 12));
    ppc_add(c, 5, 5, 0);
}
static void h_mfcr(CxPpcCode *c, u32 k, u64 here) { (void)k; (void)here; ppc_mfcr(c, 0); }
static void h_mtocrf(CxPpcCode *c, u32 k, u64 here) { (void)k; (void)here; ppc_put(c, 0x7C100120u | (6u << 21) | (0x01u << 12)); }
static void h_mtcrf_all(CxPpcCode *c, u32 k, u64 here) { (void)k; (void)here; ppc_mtcrf(c, 0x03, 6); }
static void h_crbranch(CxPpcCode *c, u32 k, u64 here)
{
    (void)k; (void)here;
    ppc_put(c, (21u << 26) | (8u << 21) | (7u << 16) | (2u << 6) | (2u << 1) | 1);
    ppc_put(c, 0x41820008u);
    ppc_addi(c, 5, 5, 1);
}
static void h_rlwcmp(CxPpcCode *c, u32 k, u64 here)
{
    (void)k; (void)here;
    ppc_rlwinm(c, 7, 8, 0, 2, 2);
    ppc_cmplwi(c, 0, 7, 0);
    ppc_put(c, 0x41820008u);
    ppc_addi(c, 5, 5, 1);
}
static void h_mtocrfbc(CxPpcCode *c, u32 k, u64 here)
{
    (void)k; (void)here;
    ppc_put(c, 0x7C100120u | (8u << 21) | (0x02u << 12));
    ppc_put(c, 0x41800008u | (26u << 16));
    ppc_addi(c, 5, 5, 1);
}
static void h_andibc(CxPpcCode *c, u32 k, u64 here)
{
    (void)k; (void)here;
    ppc_andi_(c, 7, 8, 0x20);
    ppc_put(c, 0x41820008u);
    ppc_addi(c, 5, 5, 1);
}
static void h_cmpmat(CxPpcCode *c, u32 k, u64 here)
{
    (void)k; (void)here;
    ppc_extsw(c, 9, 6);
    ppc_extsw(c, 12, 10);
    ppc_subf(c, 7, 12, 9);
    ppc_subf(c, 0, 9, 12);
    ppc_rldicl(c, 7, 7, 1, 63);
    ppc_rldicl(c, 0, 0, 1, 63);
    ppc_rlwinm(c, 7, 7, 3, 0, 31);
    ppc_rlwimi(c, 7, 0, 2, 29, 29);
    ppc_add(c, 5, 5, 7);
}
static void h_btaken(CxPpcCode *c, u32 k, u64 here)
{
    (void)k; (void)here;
    ppc_put(c, 0x48000008u);
    ppc_nop(c);
    ppc_addi(c, 5, 5, 1);
}
static void h_linknow(CxPpcCode *c, u32 k, u64 here)
{
    (void)k; (void)here;
    ppc_addi(c, 9, 9, 2);
    ppc_std(c, 9, 0, 4);
    ppc_li(c, 3, 0x3100);
    ppc_oris(c, 3, 3, 0x8000);
    ppc_stw(c, 3, 8, 4);
    ppc_ld(c, 6, 64, 4);
    ppc_addi(c, 7, 9, 2);
    ppc_cmpld(c, 0, 7, 6);
    ppc_put(c, 0x41810008u);
    ppc_std(c, 7, 16, 4);
    ppc_stw(c, 3, 24, 4);
    ppc_li(c, 0, 0);
    ppc_stw(c, 0, 28, 4);
    ppc_li(c, 7, 0x1234);
    ppc_oris(c, 7, 7, 0x8000);
    ppc_stw(c, 7, 32, 4);
}
static void h_linklean(CxPpcCode *c, u32 k, u64 here)
{
    (void)k; (void)here;
    ppc_addi(c, 9, 9, 2);
    ppc_cmpld(c, 0, 9, 12);
    ppc_put(c, 0x41810008u);
    ppc_nop(c);
}
static void h_lhs(CxPpcCode *c, u32 k, u64 here) { (void)k; (void)here; ppc_stw(c, 5, 0, 4); ppc_lwz(c, 5, 0, 4); ppc_addi(c, 5, 5, 1); }
static void h_lhs_other(CxPpcCode *c, u32 k, u64 here) { (void)k; (void)here; ppc_stw(c, 5, 0, 4); ppc_lwz(c, 6, 8, 4); }
static void h_lhs_dw(CxPpcCode *c, u32 k, u64 here) { (void)k; (void)here; ppc_stw(c, 5, 0, 4); ppc_lwz(c, 6, 4, 4); }
static void h_lhs_dw_use(CxPpcCode *c, u32 k, u64 here) { (void)k; (void)here; ppc_stw(c, 5, 0, 4); ppc_lwz(c, 6, 4, 4); ppc_add(c, 5, 5, 6); }
static void h_lhs_4k(CxPpcCode *c, u32 k, u64 here) { (void)k; (void)here; ppc_stw(c, 5, 0, 4); ppc_lwz(c, 6, 4096, 4); }
static void h_stores(CxPpcCode *c, u32 k, u64 here) { (void)here; ppc_stw(c, 5, (s32)(4 * k), 4); }
static void h_st_lines(CxPpcCode *c, u32 k, u64 here) { (void)here; ppc_stw(c, 5, (s32)(128 * k), 4); }
static void h_stfd_pair1(CxPpcCode *c, u32 k, u64 here) { (void)here; ppc_stfd(c, 1, (s32)(16 * k), 4); ppc_stfd(c, 2, (s32)(16 * k + 8), 4); }
static void h_stfd_pair2(CxPpcCode *c, u32 k, u64 here) { (void)here; ppc_stfd(c, 1, (s32)(8 * k), 4); ppc_stfd(c, 2, (s32)(8 * k + 2048), 4); }
static void h_stw16(CxPpcCode *c, u32 k, u64 here)
{
    u32 i;
    (void)k; (void)here;
    for (i = 0; i < 16; i++) ppc_stw(c, 5, (s32)(128 * i + 4 * k), 4);
}
static void h_loads(CxPpcCode *c, u32 k, u64 here) { (void)here; ppc_lwz(c, 6 + (k & 3), (s32)(256 + 4 * k), 4); }
static void h_bctr(CxPpcCode *c, u32 k, u64 here)
{
    u32 start = c->pos;
    (void)k;
    ppc_li64(c, 9, here + 32);
    while (c->pos - start < 6) ppc_nop(c);
    ppc_mtctr(c, 9);
    ppc_bctr(c);
}
static void h_bctr_lhs(CxPpcCode *c, u32 k, u64 here)
{
    u32 start = c->pos;
    (void)k;
    ppc_li64(c, 9, here + 40);
    while (c->pos - start < 6) ppc_nop(c);
    ppc_std(c, 9, 0, 4);
    ppc_ld(c, 9, 0, 4);
    ppc_mtctr(c, 9);
    ppc_bctr(c);
}
static void h_loaduse(CxPpcCode *c, u32 k, u64 here)
{
    (void)here;
    ppc_lwz(c, 6, (s32)(256 + 4 * (k & 7)), 4);
    ppc_add(c, 5, 5, 6);
}
static void h_loadsep(CxPpcCode *c, u32 k, u64 here)
{
    (void)here;
    ppc_lwz(c, 6, (s32)(256 + 4 * (k & 7)), 4);
    ppc_addi(c, 7, 7, 1);
    ppc_addi(c, 8, 8, 1);
    ppc_add(c, 5, 5, 6);
}
static void h_pairdep(CxPpcCode *c, u32 k, u64 here)
{
    (void)k; (void)here;
    ppc_addi(c, 5, 5, 1);
    ppc_add(c, 5, 5, 9);
    ppc_addi(c, 5, 5, 1);
    ppc_add(c, 5, 5, 9);
}
static void h_pairind(CxPpcCode *c, u32 k, u64 here)
{
    (void)k; (void)here;
    ppc_addi(c, 5, 5, 1);
    ppc_addi(c, 7, 7, 1);
    ppc_add(c, 5, 5, 9);
    ppc_add(c, 7, 7, 9);
}
static void h_callret(CxPpcCode *c, u32 k, u64 here)
{
    (void)k; (void)here;
    ppc_put(c, 0x48000009u);
    ppc_put(c, 0x48000008u);
    ppc_blr(c);
}
static void h_callret_mtlr(CxPpcCode *c, u32 k, u64 here)
{
    u32 start = c->pos;
    (void)k;
    ppc_li64(c, 9, here + 28);
    while (c->pos - start < 6) ppc_nop(c);
    ppc_put(c, 0x48000009u);
    ppc_put(c, 0x4800000Cu);
    ppc_mtlr(c, 9);
    ppc_blr(c);
}
static void h_mtlr_blr(CxPpcCode *c, u32 k, u64 here)
{
    u32 start = c->pos;
    (void)k;
    ppc_li64(c, 9, here + 32);
    while (c->pos - start < 6) ppc_nop(c);
    ppc_mtlr(c, 9);
    ppc_blr(c);
}
static void h_fpchain(CxPpcCode *c, u32 k, u64 here) { (void)k; (void)here; ppc_put(c, ppc_a(63, 1, 1, 3, 2, 29)); }
static void h_fpchain_fmr(CxPpcCode *c, u32 k, u64 here)
{
    (void)k; (void)here;
    ppc_put(c, ppc_a(63, 12, 1, 3, 2, 29));
    ppc_fmr(c, 1, 12);
}
static void h_fpindep(CxPpcCode *c, u32 k, u64 here) { (void)here; ppc_put(c, ppc_a(63, 4 + k, 4 + k, 3, 2, 29)); }
static void h_fpsingle(CxPpcCode *c, u32 k, u64 here) { (void)k; (void)here; ppc_put(c, ppc_a(59, 1, 1, 3, 2, 29)); }
static void h_frsp(CxPpcCode *c, u32 k, u64 here) { (void)k; (void)here; ppc_put(c, ppc_a(63, 12, 1, 3, 2, 29)); ppc_frsp(c, 1, 12); }
static void h_fplhs(CxPpcCode *c, u32 k, u64 here) { (void)k; (void)here; ppc_stfd(c, 1, 0, 4); ppc_lfd(c, 1, 0, 4); }
static void h_fp2int(CxPpcCode *c, u32 k, u64 here) { (void)k; (void)here; ppc_stfd(c, 1, 0, 4); ppc_ld(c, 5, 0, 4); ppc_add(c, 6, 6, 5); }

static void h_fctiw_now(CxPpcCode *c, u32 k, u64 here)
{
    u32 at;
    (void)k; (void)here;
    ppc_fctiwz(c, 0, 1);
    ppc_addi(c, 9, 4, 2048 + 4);
    ppc_stfiwx(c, 0, 0, 9);
    ppc_lwz(c, 5, 2048 + 4, 4);
    ppc_lis(c, 7, (s32)(s16)0xFFF8);
    ppc_cmpwi(c, 0, 5, 0);
    at = ppc_bc_fwd(c, 4, 0, PPC_EQ);
    ppc_stfd(c, 1, 2048 + 8, 4);
    ppc_lwz(c, 6, 2048 + 8, 4);
    ppc_rlwinm(c, 6, 6, 1, 31, 31);
    ppc_or(c, 7, 7, 6);
    ppc_patch_here(c, at);
    ppc_stw(c, 7, 2048, 4);
    ppc_lfd(c, 12, 2048, 4);
    ppc_stfd(c, 12, 2304, 4);
}
static void h_fctiw_new(CxPpcCode *c, u32 k, u64 here)
{
    u32 at;
    (void)k; (void)here;
    ppc_fctiwz(c, 12, 1);
    ppc_fabs(c, 0, 1);
    ppc_fcmpu(c, 0, 0, 2);
    at = ppc_bc_fwd(c, 12, 0, PPC_LT);
    ppc_patch_here(c, at);
    ppc_stfd(c, 12, 2304, 4);
}
static void h_fctiw_stfd(CxPpcCode *c, u32 k, u64 here)
{
    u32 at;
    (void)k; (void)here;
    ppc_fctiwz(c, 12, 1);
    ppc_fabs(c, 0, 1);
    ppc_fcmpu(c, 0, 0, 2);
    at = ppc_bc_fwd(c, 12, 0, PPC_LT);
    ppc_lis(c, 7, (s32)(s16)0xFFF8);
    ppc_stfd(c, 12, 2048, 4);
    ppc_stw(c, 7, 2048, 4);
    ppc_lfd(c, 12, 2048, 4);
    ppc_patch_here(c, at);
    ppc_stfd(c, 12, 2304, 4);
}
static void h_fctiw_stfiwx(CxPpcCode *c, u32 k, u64 here)
{
    u32 at;
    (void)k; (void)here;
    ppc_fctiwz(c, 12, 1);
    ppc_fabs(c, 0, 1);
    ppc_fcmpu(c, 0, 0, 2);
    at = ppc_bc_fwd(c, 12, 0, PPC_LT);
    ppc_lis(c, 7, (s32)(s16)0xFFF8);
    ppc_addi(c, 9, 4, 2048 + 4);
    ppc_stfiwx(c, 12, 0, 9);
    ppc_stw(c, 7, 2048, 4);
    ppc_lfd(c, 12, 2048, 4);
    ppc_patch_here(c, at);
    ppc_stfd(c, 12, 2304, 4);
}

static void h_force25_now(CxPpcCode *c, u32 k, u64 here)
{
    (void)k; (void)here;
    ppc_lfd(c, 0, 816, 4);
    ppc_lfd(c, 9, 824, 4);
    ppc_lfd(c, 10, 832, 4);
    ppc_fmul(c, 4, 1, 0);
    ppc_fsub(c, 5, 4, 1);
    ppc_fsub(c, 6, 4, 5);
    ppc_fabs(c, 7, 1);
    ppc_fsub(c, 8, 7, 9);
    ppc_put(c, ppc_a(63, 6, 8, 6, 1, 23));
    ppc_fsub(c, 8, 10, 7);
    ppc_put(c, ppc_a(63, 6, 8, 6, 1, 23));
    ppc_fmuls(c, 1, 3, 6);
    ppc_fmr(c, 1, 2);
}
static void h_force25_frsp(CxPpcCode *c, u32 k, u64 here)
{
    u32 at;
    (void)k; (void)here;
    ppc_frsp(c, 0, 1);
    ppc_fcmpu(c, 0, 0, 1);
    at = ppc_bc_fwd(c, 4, 0, PPC_EQ);
    ppc_patch_here(c, at);
    ppc_fmuls(c, 1, 3, 1);
    ppc_fmr(c, 1, 2);
}

static const HostPattern s_host[] = {
    { "h_empty", h_empty },
    { "h_addchain", h_addchain },
    { "h_cmpbc", h_cmpbc },
    { "h_cmpcr", h_cmpcr },
    { "h_mfocrf", h_mfocrf },
    { "h_mfocrf_use", h_mfocrf_use },
    { "h_mfcr", h_mfcr },
    { "h_mtocrf", h_mtocrf },
    { "h_mtcrf2", h_mtcrf_all },
    { "h_crbranch", h_crbranch },
    { "h_rlwcmp", h_rlwcmp },
    { "h_mtocrfbc", h_mtocrfbc },
    { "h_andibc", h_andibc },
    { "h_cmpmat", h_cmpmat },
    { "h_btaken", h_btaken },
    { "h_linknow", h_linknow },
    { "h_linklean", h_linklean },
    { "h_lhs", h_lhs },
    { "h_lhs_other", h_lhs_other },
    { "h_lhs_4k", h_lhs_4k },
    { "h_lhs_dw", h_lhs_dw },
    { "h_lhs_dw_use", h_lhs_dw_use },
    { "h_stores", h_stores },
    { "h_st_lines", h_st_lines },
    { "h_stfd_pair1", h_stfd_pair1 },
    { "h_stfd_pair2", h_stfd_pair2 },
    { "h_stw16", h_stw16 },
    { "h_loads", h_loads },
    { "h_bctr", h_bctr },
    { "h_bctr_lhs", h_bctr_lhs },
    { "h_loaduse", h_loaduse },
    { "h_loadsep", h_loadsep },
    { "h_pairdep", h_pairdep },
    { "h_pairind", h_pairind },
    { "h_callret", h_callret },
    { "h_callret_mtlr", h_callret_mtlr },
    { "h_mtlr_blr", h_mtlr_blr },
    { "h_fpchain", h_fpchain },
    { "h_fpchain_fmr", h_fpchain_fmr },
    { "h_fpindep", h_fpindep },
    { "h_fpsingle", h_fpsingle },
    { "h_frsp", h_frsp },
    { "h_fplhs", h_fplhs },
    { "h_fp2int", h_fp2int },
    { "h_fctiw_now", h_fctiw_now },
    { "h_fctiw_new", h_fctiw_new },
    { "h_fctiw_stfd", h_fctiw_stfd },
    { "h_fctiw_stfiwx", h_fctiw_stfiwx },
    { "h_force25_now", h_force25_now },
    { "h_force25_frsp", h_force25_frsp },
    { "h_d_rlwinm", d_rlwinm },
    { "h_d_clrlwi", d_clrlwi },
    { "h_d_clrldi", d_clrldi },
    { "h_d_extsh", d_extsh },
    { "h_d_extsb", d_extsb },
    { "h_d_extsw", d_extsw },
    { "h_d_slw", d_slw },
    { "h_d_srw", d_srw },
    { "h_d_sraw", d_sraw },
    { "h_d_srawi", d_srawi },
    { "h_d_rlwnm", d_rlwnm },
    { "h_d_cntlzw", d_cntlzw },
    { "h_d_mullw", d_mullw },
    { "h_d_mulhwu", d_mulhwu },
    { "h_d_mulli", d_mulli },
    { "h_d_divw", d_divw },
    { "h_d_addc", d_addc },
    { "h_d_adde", d_adde },
    { "h_d_addze", d_addze },
    { "h_d_subfic", d_subfic },
    { "h_d_li32", d_li32 },
    { "h_d_ld", d_ld },
    { "h_d_lwzu", d_lwzu },
    { "h_d_stwu", d_stwu },
    { "h_d_lfsu", d_lfsu },
    { "h_t_lwz", t_lwz },
    { "h_t_lhz", t_lhz },
    { "h_t_lha", t_lha },
    { "h_t_lbz", t_lbz },
    { "h_t_lwzx", t_lwzx },
    { "h_t_lhax", t_lhax },
    { "h_t_lwa", t_lwa },
    { "h_u_lhause", u_lhause },
    { "h_u_lhzext", u_lhzext },
    { "h_t_stw", t_stw },
    { "h_t_sth", t_sth },
    { "h_t_stb", t_stb },
    { "h_t_stwx", t_stwx },
    { "h_t_lfs", t_lfs },
    { "h_t_lfd", t_lfd },
    { "h_t_stfs", t_stfs },
    { "h_t_stfd", t_stfd },
    { "h_t_stfiwx", t_stfiwx },
    { "h_d_fmr", d_fmr },
    { "h_d_fabs", d_fabs },
    { "h_d_fneg", d_fneg },
    { "h_d_fsel", d_fsel },
    { "h_d_fadd", d_fadd },
    { "h_d_fadds", d_fadds },
    { "h_d_fmuls", d_fmuls },
    { "h_d_frsp", d_frsp },
    { "h_t_fctiwz", t_fctiwz },
    { "h_d_fdivs", d_fdivs },
    { "h_u_stfslfs", u_stfslfs },
    { "h_t_cror", t_cror },
    { "h_t_crxor", t_crxor },
    { "h_t_mfxer", t_mfxer },
    { "h_t_mtxer", t_mtxer },
    { "h_t_mtctr", t_mtctr },
    { "h_t_dcbt", t_dcbt },
    { "h_t_cmpbc", t_cmpbc },
};

static int host_bench(CxSystem *s, u64 (*clock)(void), double cyclesPerTick, const char *only)
{
    CxJit *j = s->jit;
    static u64 buf[1024];
    const u32 iters = 200000, reps = 8;
    double base = 0;
    u32 p, n = sizeof(s_host) / sizeof(s_host[0]);
    for (p = 0; p < n; p++)
    {
        CxPpcCode cc, *c = &cc;
        u32 k, loop, *code;
        u64 t0, t1;
        double per;
        if (only && strcmp(only, "h_") && !strstr(s_host[p].name, only) && p) continue;
        code = (u32 *)(j->mem + j->memSize - 65536);
        c->buf = code;
        c->pos = 0;
        c->cap = 65536 / 4;
        c->overflow = 0;
        ppc_mflr(c, 11);
        ppc_mr(c, 10, 3);
        ppc_li(c, 5, 0);
        ppc_li(c, 6, 0);
        ppc_li(c, 8, 0);
        ppc_li(c, 9, 0);
        ppc_li(c, 12, -1);
        ppc_mr(c, 7, 4);
        ppc_std(c, 4, 128, 4);
        ppc_lfd(c, 1, 800, 4);
        ppc_lfd(c, 2, 800, 4);
        ppc_lfd(c, 3, 808, 4);
        {
            ppc_li(c, 0, -1);
            ppc_std(c, 0, 64, 4);
        }
        loop = c->pos;
        for (k = 0; k < reps; k++) s_host[p].unit(c, k, (u64)(uintptr_t)(code + c->pos));
        ppc_addi(c, 10, 10, -1);
        ppc_cmpwi(c, 7, 10, 0);
        ppc_put(c, (16u << 26) | (4u << 21) | (30u << 16) | ((u32)((s32)(loop - c->pos) * 4) & 0xFFFC));
        ppc_mtlr(c, 11);
        ppc_blr(c);
        if (c->overflow) return -1;
        if (j->flushIcache) j->flushIcache(code, c->pos * 4);
        {
#if defined(CX_JIT_ABI_ELFV1)
            static u64 desc[3];
            typedef void (*Fn)(u32 n, void *b);
            Fn fn;
            desc[0] = (u64)(uintptr_t)code;
            desc[1] = ((const u64 *)(uintptr_t)&cx_jit_bench)[1];
            desc[2] = 0;
            fn = (Fn)(void *)desc;
#else
            typedef void (*Fn)(u32 n, void *b);
            Fn fn = (Fn)(void *)code;
#endif
            buf[100] = 0x3FF0000000000000ull;
            buf[101] = 0x3FE0000000000000ull;
            buf[102] = 0x41B0000001000000ull;
            buf[103] = 0x03F0000000000000ull;
            buf[104] = 0x7E70000000000000ull;
            fn(1000, buf);
            t0 = clock();
            fn(iters, buf);
            t1 = clock();
        }
        per = (double)(t1 - t0) * cyclesPerTick / (double)iters;
        if (p == 0) base = per;
        CX_INFO("[jitbench] %-14s %6.1f cycles per unit (%5.1f per loop)", s_host[p].name, (per - base) / reps, per);
    }
    return 0;
}

static void tr_bench(CxSystem *s, u64 (*clock)(void), double cyclesPerTick)
{
    CxJit *j = s->jit;
    const u32 region = 512u << 10, lines = region / 128;
    static u32 order[4096];
    static u64 buf[64];
    u32 *base, mode;
    if (j->memSize < 4 * region) return;
    base = (u32 *)(j->mem + j->memSize - 2 * region);
    for (mode = 0; mode < 4; mode++)
    {
        CxPpcCode cc, *c = &cc;
        u32 n = mode == 0 ? 128 : lines, k, i, iters = mode == 0 ? 20000 : 600, *stub;
        u64 t0, t1;
        double per;
        static const char *names[4] = { "h_tr_l1i", "h_tr_l2_random", "h_tr_l2_inorder", "h_tr_l2_straight" };
        for (k = 0; k < n; k++) order[k] = k;
        if (mode == 1)
        {
            u32 x = 12345;
            for (k = n - 1; k > 0; k--)
            {
                u32 r, t;
                x = x * 1103515245u + 12345u;
                r = (x >> 8) % (k + 1);
                t = order[k];
                order[k] = order[r];
                order[r] = t;
            }
        }
        stub = base + region / 4;
        c->buf = stub;
        c->pos = 0;
        c->cap = 4096;
        c->overflow = 0;
        ppc_mflr(c, 11);
        ppc_mr(c, 10, 3);
        k = c->pos;
        ppc_put(c, 0x48000000u | ((u32)((u8 *)(base + 32 * order[0]) - (u8 *)(stub + c->pos)) & 0x03FFFFFCu));
        i = c->pos;
        ppc_addi(c, 10, 10, -1);
        ppc_cmpwi(c, 7, 10, 0);
        ppc_put(c, (16u << 26) | (4u << 21) | (30u << 16) | ((u32)((s32)(k - c->pos) * 4) & 0xFFFC));
        ppc_mtlr(c, 11);
        ppc_blr(c);
        for (k = 0; k < n; k++)
        {
            CxPpcCode bc, *b = &bc;
            u32 at = order[k], w;
            b->buf = base + 32 * at;
            b->pos = 0;
            b->cap = 32;
            b->overflow = 0;
            if (mode == 3)
            {
                for (w = 0; w < 32; w++) ppc_addi(b, 5, 5, 1);
                continue;
            }
            for (w = 0; w < 8; w++) ppc_addi(b, 5, 5, 1);
            {
                u32 *to = k + 1 < n ? base + 32 * order[k + 1] : stub + i;
                ppc_put(b, 0x48000000u | ((u32)((u8 *)to - (u8 *)(b->buf + b->pos)) & 0x03FFFFFCu));
            }
        }
        if (mode == 3)
        {
            CxPpcCode bc, *b = &bc;
            b->buf = base + 32 * (n - 1) + 31;
            b->pos = 0;
            b->cap = 1;
            b->overflow = 0;
            ppc_put(b, 0x48000000u | ((u32)((u8 *)(stub + i) - (u8 *)b->buf) & 0x03FFFFFCu));
        }
        if (j->flushIcache)
        {
            j->flushIcache(base, (mode == 0 ? 128 * 128 : region));
            j->flushIcache(stub, c->pos * 4);
        }
        {
#if defined(CX_JIT_ABI_ELFV1)
            static u64 desc[3];
            typedef void (*Fn)(u32 n, void *b);
            Fn fn;
            desc[0] = (u64)(uintptr_t)stub;
            desc[1] = ((const u64 *)(uintptr_t)&cx_jit_bench)[1];
            desc[2] = 0;
            fn = (Fn)(void *)desc;
#else
            typedef void (*Fn)(u32 n, void *b);
            Fn fn = (Fn)(void *)stub;
#endif
            fn(4, buf);
            t0 = clock();
            fn(iters, buf);
            t1 = clock();
        }
        per = (double)(t1 - t0) * cyclesPerTick / ((double)iters * n);
        CX_INFO("[jitbench] %-16s %6.1f cycles per line (%u lines)", names[mode], per, n);
    }
}

static u64 gekko_fctiw(double b, int mode)
{
    u64 bits;
    double r;
    u32 v;
    memcpy(&bits, &b, 8);
    if (b != b) v = 0x80000000u;
    else
    {
        if (mode == 1) r = b < 0 ? ceil(b) : floor(b);
        else
        {
            double big = (bits >> 63) ? -4503599627370496.0 : 4503599627370496.0;
            r = (b < 0 ? -b : b) >= 4503599627370496.0 ? b : (b + big) - big;
        }
        if (r >= 2147483648.0) v = 0x7FFFFFFFu;
        else if (r < -2147483648.0) v = 0x80000000u;
        else v = (u32)(s32)r;
    }
    return 0xFFF8000000000000ull | v | ((v == 0 && (bits >> 63)) ? 0x100000000ull : 0);
}

static void fctiw_probe(CxSystem *s)
{
    static const u64 in[] = {
        0x0000000000000000ull, 0x8000000000000000ull, 0x3FD3333333333333ull, 0xBFD3333333333333ull,
        0x3FE0000000000000ull, 0xBFE0000000000000ull, 0x3FE6666666666666ull, 0xBFE6666666666666ull,
        0x3FF0000000000000ull, 0xBFF0000000000000ull, 0x3FF8000000000000ull, 0xBFF8000000000000ull,
        0x4004000000000000ull, 0xC004000000000000ull, 0x40FE240B33333333ull, 0xC0FE240B33333333ull,
        0x41DFFFFFFFC00000ull, 0x41E0000000000000ull, 0xC1E0000000000000ull, 0xC1E0000000200000ull,
        0x7E37E43C8800759Cull, 0xFE37E43C8800759Cull, 0x7FF0000000000000ull, 0xFFF0000000000000ull,
        0x7FF8000000000000ull, 0xFFF8000000000000ull, 0x7FF4000000000000ull, 0x0000000000000001ull,
        0x8000000000000001ull, 0x3FEFFFFFFFFFFFFFull, 0xBFEFFFFFFFFFFFFFull };
    const u32 n = sizeof(in) / sizeof(in[0]);
    static u64 buf[3 * 64];
    CxJit *j = s->jit;
    CxPpcCode cc, *c = &cc;
    u32 *code = (u32 *)(j->mem + j->memSize - 65536), i, bad = 0;
    c->buf = code;
    c->pos = 0;
    c->cap = 65536 / 4;
    c->overflow = 0;
    for (i = 0; i < n; i++)
    {
        ppc_lfd(c, 1, (s32)(8 * i), 4);
        ppc_fctiwz(c, 2, 1);
        ppc_stfd(c, 2, (s32)(8 * (64 + i)), 4);
        ppc_put(c, (63u << 26) | (2u << 21) | (1u << 11) | (14u << 1));
        ppc_stfd(c, 2, (s32)(8 * (128 + i)), 4);
    }
    ppc_blr(c);
    if (j->flushIcache) j->flushIcache(code, c->pos * 4);
    for (i = 0; i < n; i++) buf[i] = in[i];
    {
#if defined(CX_JIT_ABI_ELFV1)
        static u64 desc[3];
        typedef void (*Fn)(u32 n, void *b);
        Fn fn;
        desc[0] = (u64)(uintptr_t)code;
        desc[1] = ((const u64 *)(uintptr_t)&cx_jit_bench)[1];
        desc[2] = 0;
        fn = (Fn)(void *)desc;
#else
        typedef void (*Fn)(u32 n, void *b);
        Fn fn = (Fn)(void *)code;
#endif
        fn(0, buf);
    }
    for (i = 0; i < n; i++)
    {
        double d;
        u64 ez, ew;
        memcpy(&d, &in[i], 8);
        ez = gekko_fctiw(d, 1);
        ew = gekko_fctiw(d, 0);
        if (buf[64 + i] != ez || buf[128 + i] != ew) bad++;
        CX_INFO("[jitbench] fctiwprobe %016llX: fctiwz host %016llX gekko %016llX%s | fctiw host %016llX gekko %016llX%s",
                (unsigned long long)in[i], (unsigned long long)buf[64 + i], (unsigned long long)ez, buf[64 + i] == ez ? "" : " DIFF",
                (unsigned long long)buf[128 + i], (unsigned long long)ew, buf[128 + i] == ew ? "" : " DIFF");
    }
    CX_INFO("[jitbench] fctiwprobe: %u of %u inputs differ from the Gekko", bad, n);
}

int cx_jit_bench(CxSystem *s, u64 (*clock)(void), double cyclesPerTick, u64 guestCycles, const char *only)
{
    if (s->jit && only && !strcmp(only, "h_fctiwprobe"))
    {
        fctiw_probe(s);
        return 0;
    }
    if (s->jit && only && !strcmp(only, "h_tr"))
    {
        tr_bench(s, clock, cyclesPerTick);
        return 0;
    }
    if (s->jit && (!only || !strncmp(only, "h_", 2) || !strcmp(only, "all")))
    {
        if (only && !strcmp(only, "all")) only = NULL;
        CX_INFO("[jitbench] host sequences: Xenon cycles per unit (8 units per loop, the empty loop subtracted)");
        host_bench(s, clock, cyclesPerTick, only);
        if (only && !strncmp(only, "h_", 2)) return 0;
    }
    return guest_bench(s, clock, cyclesPerTick, guestCycles, only);
}

static int guest_bench(CxSystem *s, u64 (*clock)(void), double cyclesPerTick, u64 guestCycles, const char *only)
{
    static CxGekko ref;
    CxGekko *c = &s->cpu;
    u32 k, n = sizeof(s_patterns) / sizeof(s_patterns[0]);
    int bad = 0;
    if (!s->jit) return -1;
    CX_INFO("[jitbench] host cycles per guest instruction (and per loop iteration), %llu guest cycles each",
            (unsigned long long)guestCycles);
    for (k = 0; k < n; k++)
    {
        const Pattern *p = &s_patterns[k];
        u32 insns;
        u64 t0, t1, c0, warm = guestCycles / 10;
        double perInsn;
        int ok;
        if (only && !strstr(p->name, only)) continue;
        cx_jit_reset(s->jit);
        s->jit->stepUntil = 0;
        setup(s, p, &insns);
        c->cycles = 0;
        cx_jit_run(s, warm);
        t0 = clock();
        c0 = c->cycles;
        cx_jit_run(s, guestCycles);
        t1 = clock();
        perInsn = (double)(t1 - t0) * cyclesPerTick / (double)(c->cycles - c0);
        memcpy(&ref, c, sizeof(ref));
        setup(s, p, &insns);
        c->cycles = 0;
        cx_gekko_run(c, warm + guestCycles);
        ok = same_state(c, &ref);
        if (!ok)
        {
            u32 r;
            bad++;
            for (r = 0; r < 32; r++)
                if (c->gpr[r] != ref.gpr[r] || c->ps0[r] != ref.ps0[r] || c->ps1[r] != ref.ps1[r])
                    CX_WARN("[jitbench] %s: r%u %08X/%08X f%u %016llX/%016llX", p->name, r, ref.gpr[r], c->gpr[r], r,
                            (unsigned long long)ref.ps0[r], (unsigned long long)c->ps0[r]);
            CX_WARN("[jitbench] %s: pc %08X/%08X cycles %llu/%llu cr %08X/%08X lr %08X/%08X ctr %08X/%08X", p->name,
                    ref.pc, c->pc, (unsigned long long)ref.cycles, (unsigned long long)c->cycles, ref.cr, c->cr, ref.lr,
                    c->lr, ref.ctr, c->ctr);
        }
        CX_INFO("[jitbench] %-11s %6.1f per insn, %7.1f per iteration (%u insns)%s", p->name, perInsn,
                perInsn * insns, insns, ok ? "" : "  STATE DIFFERS FROM THE INTERPRETER");
    }
    cx_jit_reset(s->jit);
    return bad;
}
