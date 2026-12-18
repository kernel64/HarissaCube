// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_div64.h"

static const u32 s_div2u[59] = {
    0x2C030000u, 0x7C600034u, 0x7C890034u, 0x40820008u, 0x38090020u, 0x2C050000u, 0x7CA90034u, 0x7CCA0034u,
    0x40820008u, 0x392A0020u, 0x7C004800u, 0x21400040u, 0x418100B0u, 0x39290001u, 0x21290040u, 0x7C004A14u,
    0x7D295050u, 0x7D2903A6u, 0x2C090020u, 0x38E9FFE0u, 0x41800010u, 0x7C683C30u, 0x38E00000u, 0x48000018u,
    0x7C884C30u, 0x20E90020u, 0x7C673830u, 0x7D083B78u, 0x7C674C30u, 0x2C000020u, 0x3120FFE0u, 0x41800010u,
    0x7C834830u, 0x38800000u, 0x48000018u, 0x7C630030u, 0x21200020u, 0x7C894C30u, 0x7C634B78u, 0x7C840030u,
    0x3940FFFFu, 0x30E70000u, 0x7C842114u, 0x7C631914u, 0x7D084114u, 0x7CE73914u, 0x7C064010u, 0x7D253911u,
    0x41800010u, 0x7C080378u, 0x7D274B78u, 0x300A0001u, 0x4200FFD8u, 0x7C842114u, 0x7C631914u, 0x4E800020u,
    0x38800000u, 0x38600000u, 0x4E800020u,
};
static const u32 s_div2i[78] = {
    0x9421FFF0u, 0x54690001u, 0x4182000Cu, 0x20840000u, 0x7C630190u, 0x91210008u, 0x54AA0001u, 0x4182000Cu,
    0x20C60000u, 0x7CA50190u, 0x9141000Cu, 0x2C030000u, 0x7C600034u, 0x7C890034u, 0x40820008u, 0x38090020u,
    0x2C050000u, 0x7CA90034u, 0x7CCA0034u, 0x40820008u, 0x392A0020u, 0x7C004800u, 0x21400040u, 0x418100CCu,
    0x39290001u, 0x21290040u, 0x7C004A14u, 0x7D295050u, 0x7D2903A6u, 0x2C090020u, 0x38E9FFE0u, 0x41800010u,
    0x7C683C30u, 0x38E00000u, 0x48000018u, 0x7C884C30u, 0x20E90020u, 0x7C673830u, 0x7D083B78u, 0x7C674C30u,
    0x2C000020u, 0x3120FFE0u, 0x41800010u, 0x7C834830u, 0x38800000u, 0x48000018u, 0x7C630030u, 0x21200020u,
    0x7C894C30u, 0x7C634B78u, 0x7C840030u, 0x3940FFFFu, 0x30E70000u, 0x7C842114u, 0x7C631914u, 0x7D084114u,
    0x7CE73914u, 0x7C064010u, 0x7D253911u, 0x41800010u, 0x7C080378u, 0x7D274B78u, 0x300A0001u, 0x4200FFD8u,
    0x7C842114u, 0x7C631914u, 0x81210008u, 0x8141000Cu, 0x7D275279u, 0x41820010u, 0x2C090000u, 0x20840000u,
    0x7C630190u, 0x4800000Cu, 0x38800000u, 0x38600000u, 0x38210010u, 0x4E800020u,
};
static const u32 s_mod2u[57] = {
    0x2C030000u, 0x7C600034u, 0x7C890034u, 0x40820008u, 0x38090020u, 0x2C050000u, 0x7CA90034u, 0x7CCA0034u,
    0x40820008u, 0x392A0020u, 0x7C004800u, 0x21400040u, 0x418100B0u, 0x39290001u, 0x21290040u, 0x7C004A14u,
    0x7D295050u, 0x7D2903A6u, 0x2C090020u, 0x38E9FFE0u, 0x41800010u, 0x7C683C30u, 0x38E00000u, 0x48000018u,
    0x7C884C30u, 0x20E90020u, 0x7C673830u, 0x7D083B78u, 0x7C674C30u, 0x2C000020u, 0x3120FFE0u, 0x41800010u,
    0x7C834830u, 0x38800000u, 0x48000018u, 0x7C630030u, 0x21200020u, 0x7C894C30u, 0x7C634B78u, 0x7C840030u,
    0x3940FFFFu, 0x30E70000u, 0x7C842114u, 0x7C631914u, 0x7D084114u, 0x7CE73914u, 0x7C064010u, 0x7D253911u,
    0x41800010u, 0x7C080378u, 0x7D274B78u, 0x300A0001u, 0x4200FFD8u, 0x7D044378u, 0x7CE33B78u, 0x4E800020u,
    0x4E800020u,
};
static const u32 s_mod2i[67] = {
    0x2F830000u, 0x409C000Cu, 0x20840000u, 0x7C630190u, 0x2C050000u, 0x4080000Cu, 0x20C60000u, 0x7CA50190u,
    0x2C030000u, 0x7C600034u, 0x7C890034u, 0x40820008u, 0x38090020u, 0x2C050000u, 0x7CA90034u, 0x7CCA0034u,
    0x40820008u, 0x392A0020u, 0x7C004800u, 0x21400040u, 0x418100ACu, 0x39290001u, 0x21290040u, 0x7C004A14u,
    0x7D295050u, 0x7D2903A6u, 0x2C090020u, 0x38E9FFE0u, 0x41800010u, 0x7C683C30u, 0x38E00000u, 0x48000018u,
    0x7C884C30u, 0x20E90020u, 0x7C673830u, 0x7D083B78u, 0x7C674C30u, 0x2C000020u, 0x3120FFE0u, 0x41800010u,
    0x7C834830u, 0x38800000u, 0x48000018u, 0x7C630030u, 0x21200020u, 0x7C894C30u, 0x7C634B78u, 0x7C840030u,
    0x3940FFFFu, 0x30E70000u, 0x7C842114u, 0x7C631914u, 0x7D084114u, 0x7CE73914u, 0x7C064010u, 0x7D253911u,
    0x41800010u, 0x7C080378u, 0x7D274B78u, 0x300A0001u, 0x4200FFD8u, 0x7D044378u, 0x7CE33B78u, 0x409C000Cu,
    0x20840000u, 0x7C630190u, 0x4E800020u,
};

static const u32 *const s_fn[4] = { s_div2u, s_div2i, s_mod2u, s_mod2i };
static const u32 s_len[4] = { 59, 78, 57, 67 };

const u32 *cx_div64_words(int kind, u32 *count)
{
    if (kind < 1 || kind > 4) return 0;
    if (count) *count = s_len[kind - 1];
    return s_fn[kind - 1];
}

int cx_div64_match(const u8 *code, u32 room)
{
    u32 w0, k, i;
    if (room < 4) return 0;
    w0 = cx_load_be32(code);
    for (k = 0; k < 4; k++)
    {
        if (w0 != s_fn[k][0] || room < 4 * s_len[k]) continue;
        for (i = 1; i < s_len[k] && cx_load_be32(code + 4 * i) == s_fn[k][i]; i++) {}
        if (i == s_len[k]) return (int)k + 1;
    }
    return 0;
}

static u32 clz64(u64 x)
{
    u32 n = 0;
    if (!x) return 64;
    while (!(x >> 63)) { x <<= 1; n++; }
    return n;
}

int cx_div64_run(CxGekko *c, int kind)
{
    u64 a = ((u64)c->gpr[3] << 32) | c->gpr[4], b = ((u64)c->gpr[5] << 32) | c->gpr[6], r, ua = a, ub = b;
    int sgn = kind == 2 || kind == 4, na = sgn && (s64)a < 0, nb = sgn && (s64)b < 0;
    u32 turns;
    if (!b) return 0;
    if (na) ua = 0 - ua;
    if (nb) ub = 0 - ub;
    turns = clz64(ub) >= clz64(ua) ? clz64(ub) - clz64(ua) + 1 : 0;
    if (kind <= 2) r = ua / ub;
    else r = ua % ub;
    if ((kind == 2 && na != nb) || (kind == 4 && na)) r = 0 - r;
    c->gpr[3] = (u32)(r >> 32);
    c->gpr[4] = (u32)r;
    c->pc = c->npc = c->lr;
    c->cycles += 30 + 9 * (u64)turns;
    return 1;
}
