// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_aes.h"

#include <string.h>

static u8 s_sbox[256], s_inv[256];
static u32 s_td0[256];
static volatile int s_ready;

static u8 gmul(u8 a, u8 b)
{
    u8 p = 0;
    while (b)
    {
        if (b & 1) p ^= a;
        a = (u8)((a << 1) ^ (a & 0x80 ? 0x1B : 0));
        b >>= 1;
    }
    return p;
}

static void aes_init(void)
{
    int i;
    if (s_ready) return;
    for (i = 0; i < 256; i++)
    {
        u8 inv = 0, x, s;
        int j;
        if (i)
            for (j = 1; j < 256; j++)
                if (gmul((u8)i, (u8)j) == 1)
                {
                    inv = (u8)j;
                    break;
                }
        x = inv;
        s = (u8)(x ^ (u8)((x << 1) | (x >> 7)) ^ (u8)((x << 2) | (x >> 6)) ^ (u8)((x << 3) | (x >> 5)) ^
                 (u8)((x << 4) | (x >> 4)) ^ 0x63);
        s_sbox[i] = s;
        s_inv[s] = (u8)i;
    }
    for (i = 0; i < 256; i++)
    {
        u8 s = s_inv[i];
        s_td0[i] = ((u32)gmul(s, 0x0E) << 24) | ((u32)gmul(s, 0x09) << 16) | ((u32)gmul(s, 0x0D) << 8) | gmul(s, 0x0B);
    }
    s_ready = 1;
}

static inline u32 ror8(u32 v) { return (v >> 8) | (v << 24); }
static inline u32 ror16(u32 v) { return (v >> 16) | (v << 16); }
static inline u32 ror24(u32 v) { return (v >> 24) | (v << 8); }
static inline u32 ld32(const u8 *p) { return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3]; }
static inline void st32(u8 *p, u32 v)
{
    p[0] = (u8)(v >> 24);
    p[1] = (u8)(v >> 16);
    p[2] = (u8)(v >> 8);
    p[3] = (u8)v;
}

void cx_aes_set_key(CxAesKey *k, const u8 key[16])
{
    static const u8 rcon[10] = { 0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80, 0x1B, 0x36 };
    int i, r, j;
    aes_init();
    for (i = 0; i < 4; i++) k->ek[i] = ld32(key + 4 * i);
    for (i = 4; i < 44; i++)
    {
        u32 t = k->ek[i - 1];
        if ((i & 3) == 0)
            t = (((u32)s_sbox[(t >> 16) & 0xFF] << 24) | ((u32)s_sbox[(t >> 8) & 0xFF] << 16) |
                 ((u32)s_sbox[t & 0xFF] << 8) | s_sbox[t >> 24]) ^
                ((u32)rcon[i / 4 - 1] << 24);
        k->ek[i] = k->ek[i - 4] ^ t;
    }
    for (r = 0; r <= 10; r++)
        for (j = 0; j < 4; j++) k->rk[r * 4 + j] = k->ek[(10 - r) * 4 + j];
    for (i = 4; i < 40; i++)
    {
        u32 w = k->rk[i];
        k->rk[i] = s_td0[s_sbox[w >> 24]] ^ ror8(s_td0[s_sbox[(w >> 16) & 0xFF]]) ^ ror16(s_td0[s_sbox[(w >> 8) & 0xFF]]) ^
                   ror24(s_td0[s_sbox[w & 0xFF]]);
    }
}

void cx_aes_cbc_decrypt(const CxAesKey *k, const u8 iv[16], const u8 *in, u8 *out, u32 len)
{
    const u32 *td = s_td0;
    const u8 *si = s_inv;
    u32 v0 = ld32(iv), v1 = ld32(iv + 4), v2 = ld32(iv + 8), v3 = ld32(iv + 12);
    u32 b;
    for (b = 0; b + 16 <= len; b += 16)
    {
        const u32 *rk = k->rk;
        u32 c0 = ld32(in + b), c1 = ld32(in + b + 4), c2 = ld32(in + b + 8), c3 = ld32(in + b + 12);
        u32 s0 = c0 ^ rk[0], s1 = c1 ^ rk[1], s2 = c2 ^ rk[2], s3 = c3 ^ rk[3];
        u32 t0, t1, t2, t3;
        int r;
        for (r = 1; r < 10; r++)
        {
            rk += 4;
            t0 = td[s0 >> 24] ^ ror8(td[(s3 >> 16) & 0xFF]) ^ ror16(td[(s2 >> 8) & 0xFF]) ^ ror24(td[s1 & 0xFF]) ^ rk[0];
            t1 = td[s1 >> 24] ^ ror8(td[(s0 >> 16) & 0xFF]) ^ ror16(td[(s3 >> 8) & 0xFF]) ^ ror24(td[s2 & 0xFF]) ^ rk[1];
            t2 = td[s2 >> 24] ^ ror8(td[(s1 >> 16) & 0xFF]) ^ ror16(td[(s0 >> 8) & 0xFF]) ^ ror24(td[s3 & 0xFF]) ^ rk[2];
            t3 = td[s3 >> 24] ^ ror8(td[(s2 >> 16) & 0xFF]) ^ ror16(td[(s1 >> 8) & 0xFF]) ^ ror24(td[s0 & 0xFF]) ^ rk[3];
            s0 = t0;
            s1 = t1;
            s2 = t2;
            s3 = t3;
        }
        rk += 4;
        t0 = ((u32)si[s0 >> 24] << 24) ^ ((u32)si[(s3 >> 16) & 0xFF] << 16) ^ ((u32)si[(s2 >> 8) & 0xFF] << 8) ^ si[s1 & 0xFF];
        t1 = ((u32)si[s1 >> 24] << 24) ^ ((u32)si[(s0 >> 16) & 0xFF] << 16) ^ ((u32)si[(s3 >> 8) & 0xFF] << 8) ^ si[s2 & 0xFF];
        t2 = ((u32)si[s2 >> 24] << 24) ^ ((u32)si[(s1 >> 16) & 0xFF] << 16) ^ ((u32)si[(s0 >> 8) & 0xFF] << 8) ^ si[s3 & 0xFF];
        t3 = ((u32)si[s3 >> 24] << 24) ^ ((u32)si[(s2 >> 16) & 0xFF] << 16) ^ ((u32)si[(s1 >> 8) & 0xFF] << 8) ^ si[s0 & 0xFF];
        st32(out + b, t0 ^ rk[0] ^ v0);
        st32(out + b + 4, t1 ^ rk[1] ^ v1);
        st32(out + b + 8, t2 ^ rk[2] ^ v2);
        st32(out + b + 12, t3 ^ rk[3] ^ v3);
        v0 = c0;
        v1 = c1;
        v2 = c2;
        v3 = c3;
    }
}

static u8 xtime(u8 a) { return (u8)((a << 1) ^ (a & 0x80 ? 0x1B : 0)); }

void cx_aes_cbc_encrypt(const CxAesKey *k, const u8 iv[16], const u8 *in, u8 *out, u32 len)
{
    u8 prev[16], s[16];
    u32 b;
    int i, r, c;
    aes_init();
    memcpy(prev, iv, 16);
    for (b = 0; b + 16 <= len; b += 16)
    {
        for (i = 0; i < 16; i++) s[i] = (u8)(in[b + i] ^ prev[i] ^ (u8)(k->ek[i / 4] >> (24 - 8 * (i & 3))));
        for (r = 1; r <= 10; r++)
        {
            u8 t[16];
            for (c = 0; c < 4; c++)
                for (i = 0; i < 4; i++) t[c * 4 + i] = s_sbox[s[((c + i) & 3) * 4 + i]];
            if (r < 10)
                for (c = 0; c < 4; c++)
                {
                    u8 a0 = t[c * 4], a1 = t[c * 4 + 1], a2 = t[c * 4 + 2], a3 = t[c * 4 + 3], x = (u8)(a0 ^ a1 ^ a2 ^ a3);
                    t[c * 4] = (u8)(a0 ^ x ^ xtime((u8)(a0 ^ a1)));
                    t[c * 4 + 1] = (u8)(a1 ^ x ^ xtime((u8)(a1 ^ a2)));
                    t[c * 4 + 2] = (u8)(a2 ^ x ^ xtime((u8)(a2 ^ a3)));
                    t[c * 4 + 3] = (u8)(a3 ^ x ^ xtime((u8)(a3 ^ a0)));
                }
            for (i = 0; i < 16; i++) s[i] = (u8)(t[i] ^ (u8)(k->ek[r * 4 + i / 4] >> (24 - 8 * (i & 3))));
        }
        memcpy(out + b, s, 16);
        memcpy(prev, s, 16);
    }
}
