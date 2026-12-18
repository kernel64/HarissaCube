// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_wia_codecs.h"

#include <stdlib.h>
#include <string.h>

static u32 s_bzCrc[256];

static void bz_crc_init(void)
{
    u32 i, j;
    if (s_bzCrc[1]) return;
    for (i = 0; i < 256; i++)
    {
        u32 c = i << 24;
        for (j = 0; j < 8; j++) c = c & 0x80000000u ? (c << 1) ^ 0x04C11DB7u : c << 1;
        s_bzCrc[i] = c;
    }
}

enum { BZ_MAX_GROUPS = 6, BZ_MAX_ALPHA = 258, BZ_MAX_SELECTORS = 18002, BZ_MAX_LEN = 20, BZ_FAST = 10 };

struct CxBzTable
{
    u32 first[BZ_MAX_LEN + 2], count[BZ_MAX_LEN + 2], base[BZ_MAX_LEN + 2];
    u16 perm[BZ_MAX_ALPHA];
    u16 fast[1 << BZ_FAST];
};

static void bz_table(CxBzTable *t, const u8 *len, u32 alpha)
{
    u32 l, i, code = 0, k = 0;
    memset(t->count, 0, sizeof(t->count));
    memset(t->fast, 0, sizeof(t->fast));
    for (i = 0; i < alpha; i++) t->count[len[i]]++;
    for (l = 1; l <= BZ_MAX_LEN; l++)
    {
        u32 c = code;
        t->first[l] = code;
        t->base[l] = k;
        for (i = 0; i < alpha; i++)
            if (len[i] == l)
            {
                t->perm[k++] = (u16)i;
                if (l <= BZ_FAST)
                {
                    u32 lo = c << (BZ_FAST - l), n = 1u << (BZ_FAST - l), j;
                    for (j = 0; j < n && lo + j < (1u << BZ_FAST); j++) t->fast[lo + j] = (u16)((i << 5) | l);
                }
                c++;
            }
        code = (code + t->count[l]) << 1;
    }
}

int cx_bz2_decode(const u8 *in, u32 inSize, u8 *out, u32 cap, u32 *outLen)
{
    const u8 *ip = in + 4, *iend = in + inSize;
    u64 bb = 0;
    int bn = 0, over = 0;
    u32 blockMax, o = 0;
    u32 *tt;
    u8 *sel;
    CxBzTable *tables;
    int rc = -1;
    *outLen = 0;
    if (inSize < 4 || in[0] != 'B' || in[1] != 'Z' || in[2] != 'h' || in[3] < '1' || in[3] > '9') return -1;
    bz_crc_init();
#define BZ_FILL(N)                       \
    while (bn < (N))                     \
    {                                    \
        bb <<= 8;                        \
        if (ip < iend)                   \
            bb |= *ip++;                 \
        else                             \
            over = 1;                    \
        bn += 8;                         \
    }
#define BZ_GET(N, OUT)                                         \
    {                                                          \
        BZ_FILL(N)                                             \
        bn -= (N);                                             \
        OUT = (u32)(bb >> bn) & ((1u << (N)) - 1);             \
    }
    blockMax = (u32)(in[3] - '0') * 100000;
    tt = (u32 *)malloc(blockMax * sizeof(u32));
    sel = (u8 *)malloc(BZ_MAX_SELECTORS);
    tables = (CxBzTable *)malloc(BZ_MAX_GROUPS * sizeof(CxBzTable));
    if (!tt || !sel || !tables) goto done;
    for (;;)
    {
        u32 m1, m2, crc, c16, origPtr, used, i, j, nInUse = 0, alpha, nGroups, nSelectors, nblock = 0, groupNo,
            groupPos, t, tPos, run = 0, last = 0x100, c = 0xFFFFFFFFu, b1;
        u8 inUse[256], seqToUnseq[256], yy[256], lens[BZ_MAX_GROUPS][BZ_MAX_ALPHA];
        u32 unzftab[256], cftab[257];
        int sym;
        const CxBzTable *tab;
        BZ_GET(24, m1);
        BZ_GET(24, m2);
        if (over) goto done;
        if (m1 == 0x177245 && m2 == 0x385090)
        {
            BZ_GET(16, c16);
            BZ_GET(16, c16);
            rc = over ? -1 : 0;
            goto done;
        }
        if (m1 != 0x314159 || m2 != 0x265359) goto done;
        BZ_GET(16, crc);
        BZ_GET(16, c16);
        crc = (crc << 16) | c16;
        BZ_GET(1, b1);
        if (b1) goto done;
        BZ_GET(24, origPtr);
        BZ_GET(16, used);
        memset(inUse, 0, sizeof(inUse));
        for (i = 0; i < 16; i++)
            if (used & (0x8000u >> i))
            {
                u32 u;
                BZ_GET(16, u);
                for (j = 0; j < 16; j++)
                    if (u & (0x8000u >> j)) inUse[i * 16 + j] = 1;
            }
        for (i = 0; i < 256; i++)
            if (inUse[i]) seqToUnseq[nInUse++] = (u8)i;
        if (!nInUse) goto done;
        alpha = nInUse + 2;
        BZ_GET(3, nGroups);
        BZ_GET(15, nSelectors);
        if (nGroups < 2 || nGroups > BZ_MAX_GROUPS || nSelectors < 1) goto done;
        {
            u8 pos[BZ_MAX_GROUPS];
            for (i = 0; i < nGroups; i++) pos[i] = (u8)i;
            for (i = 0; i < nSelectors; i++)
            {
                u8 v;
                j = 0;
                for (;;)
                {
                    BZ_GET(1, b1);
                    if (!b1) break;
                    if (++j >= nGroups || over) goto done;
                }
                v = pos[j];
                for (; j > 0; j--) pos[j] = pos[j - 1];
                pos[0] = v;
                if (i < BZ_MAX_SELECTORS) sel[i] = v;
            }
            if (nSelectors > BZ_MAX_SELECTORS) nSelectors = BZ_MAX_SELECTORS;
        }
        for (t = 0; t < nGroups; t++)
        {
            u32 cur;
            BZ_GET(5, cur);
            for (i = 0; i < alpha; i++)
            {
                for (;;)
                {
                    if (cur < 1 || cur > BZ_MAX_LEN || over) goto done;
                    BZ_GET(1, b1);
                    if (!b1) break;
                    BZ_GET(1, b1);
                    if (!b1)
                        cur++;
                    else
                        cur--;
                }
                lens[t][i] = (u8)cur;
            }
            bz_table(&tables[t], lens[t], alpha);
        }
        for (i = 0; i < 256; i++)
        {
            yy[i] = (u8)i;
            unzftab[i] = 0;
        }
        groupNo = 0;
        groupPos = 0;
        tab = tables;
#define BZ_NEXT()                                                       \
    do                                                                  \
    {                                                                   \
        u32 code_, e_;                                                  \
        if (groupPos == 0)                                              \
        {                                                               \
            if (groupNo >= nSelectors) goto done;                       \
            tab = &tables[sel[groupNo++]];                              \
            groupPos = 50;                                              \
        }                                                               \
        groupPos--;                                                     \
        BZ_FILL(BZ_MAX_LEN)                                             \
        code_ = (u32)(bb >> (bn - BZ_MAX_LEN)) & ((1u << BZ_MAX_LEN) - 1); \
        e_ = tab->fast[code_ >> (BZ_MAX_LEN - BZ_FAST)];                \
        if (e_)                                                         \
        {                                                               \
            bn -= (int)(e_ & 31);                                       \
            sym = (int)(e_ >> 5);                                       \
        }                                                               \
        else                                                            \
        {                                                               \
            u32 l_;                                                     \
            sym = -1;                                                   \
            for (l_ = BZ_FAST + 1; l_ <= BZ_MAX_LEN; l_++)              \
            {                                                           \
                u32 cc_ = code_ >> (BZ_MAX_LEN - l_);                   \
                if (cc_ - tab->first[l_] < tab->count[l_])              \
                {                                                       \
                    sym = tab->perm[tab->base[l_] + cc_ - tab->first[l_]]; \
                    bn -= (int)l_;                                      \
                    break;                                              \
                }                                                       \
            }                                                           \
            if (sym < 0) goto done;                                     \
        }                                                               \
    } while (0)
        BZ_NEXT();
        for (;;)
        {
            if ((u32)sym == nInUse + 1) break;
            if (sym <= 1)
            {
                u32 es = 0, n = 1;
                u8 uc;
                do
                {
                    if (n > 0x200000) goto done;
                    es += sym == 0 ? n : 2 * n;
                    n <<= 1;
                    BZ_NEXT();
                } while (sym <= 1);
                uc = seqToUnseq[yy[0]];
                unzftab[uc] += es;
                if (es > blockMax - nblock) goto done;
                while (es--) tt[nblock++] = uc;
                continue;
            }
            {
                u32 nn = (u32)sym - 1;
                u8 uc;
                if (nn >= nInUse || nblock >= blockMax) goto done;
                uc = yy[nn];
                memmove(yy + 1, yy, nn);
                yy[0] = uc;
                uc = seqToUnseq[uc];
                unzftab[uc]++;
                tt[nblock++] = uc;
            }
            BZ_NEXT();
        }
#undef BZ_NEXT
        if (origPtr >= nblock) goto done;
        cftab[0] = 0;
        for (i = 0; i < 256; i++) cftab[i + 1] = cftab[i] + unzftab[i];
        for (i = 0; i < nblock; i++)
        {
            u32 uc = tt[i] & 0xFF;
            tt[cftab[uc]] |= i << 8;
            cftab[uc]++;
        }
        tPos = tt[origPtr] >> 8;
        for (i = 0; i < nblock; i++)
        {
            u32 ch, k, n;
            tPos = tt[tPos];
            ch = tPos & 0xFF;
            tPos >>= 8;
            if (run == 4)
            {
                n = ch;
                run = 0;
                ch = last;
            }
            else
            {
                n = 1;
                if (ch == last)
                    run++;
                else
                {
                    last = ch;
                    run = 1;
                }
            }
            if (n > cap - o) goto done;
            for (k = 0; k < n; k++)
            {
                out[o++] = (u8)ch;
                c = (c << 8) ^ s_bzCrc[(c >> 24) ^ ch];
            }
        }
        if (~c != crc) goto done;
    }
#undef BZ_GET
#undef BZ_FILL
done:
    free(tt);
    free(sel);
    free(tables);
    *outLen = o;
    return rc;
}

enum
{
    LZ_IS_MATCH = 0,
    LZ_IS_REP = 192,
    LZ_IS_REPG0 = 204,
    LZ_IS_REPG1 = 216,
    LZ_IS_REPG2 = 228,
    LZ_IS_REP0LONG = 240,
    LZ_POS_SLOT = 432,
    LZ_SPEC_POS = 688,
    LZ_ALIGN = 803,
    LZ_LEN = 819,
    LZ_REPLEN = 1333,
    LZ_LITERAL = 1847
};

struct CxLzma
{
    u16 *probs;
    u32 numProbs;
    u32 lc, lp, pb;
    u32 state, rep0, rep1, rep2, rep3, remLen;
    const u8 *in;
    u32 inSize, inPos, range, code;
    int over;
};

CxLzma *cx_lzma_new(void)
{
    return (CxLzma *)calloc(1, sizeof(CxLzma));
}

void cx_lzma_free(CxLzma *s)
{
    if (!s) return;
    free(s->probs);
    free(s);
}

static void lz_reset(CxLzma *s)
{
    u32 i;
    for (i = 0; i < s->numProbs; i++) s->probs[i] = 1024;
    s->state = s->rep0 = s->rep1 = s->rep2 = s->rep3 = s->remLen = 0;
}

int cx_lzma_init(CxLzma *s, u8 props)
{
    u32 d = props, n;
    if (d >= 9 * 5 * 5) return -1;
    s->lc = d % 9;
    d /= 9;
    s->pb = d / 5;
    s->lp = d % 5;
    n = LZ_LITERAL + (0x300u << (s->lc + s->lp));
    if (n != s->numProbs)
    {
        free(s->probs);
        s->probs = (u16 *)malloc(n * sizeof(u16));
        s->numProbs = s->probs ? n : 0;
        if (!s->probs) return -1;
    }
    lz_reset(s);
    return 0;
}

int cx_lzma_begin(CxLzma *s, const u8 *in, u32 inSize)
{
    int i;
    s->in = in;
    s->inSize = inSize;
    s->inPos = 5;
    s->over = 0;
    s->range = 0xFFFFFFFFu;
    s->code = 0;
    if (inSize < 5 || in[0] != 0) return -1;
    for (i = 1; i < 5; i++) s->code = (s->code << 8) | in[i];
    return s->code == s->range ? -1 : 0;
}

#define LZ_NORM                                                     \
    if (range < (1u << 24))                                         \
    {                                                               \
        range <<= 8;                                                \
        code <<= 8;                                                 \
        if (ip < iend)                                              \
            code |= *ip++;                                          \
        else                                                        \
            over = 1;                                               \
    }

#define LZ_BIT(P, BIT)                                              \
    {                                                               \
        u16 *pp_ = (P);                                             \
        u32 pv_ = *pp_, bound_ = (range >> 11) * pv_;               \
        u32 m_ = (u32)(((u64)code - bound_) >> 32);                 \
        range = (bound_ & m_) | ((range - bound_) & ~m_);           \
        code -= bound_ & ~m_;                                       \
        *pp_ = (u16)(pv_ + ((((2048 - pv_) >> 5)) & m_) - ((pv_ >> 5) & ~m_)); \
        BIT = ~m_ & 1;                                              \
        LZ_NORM                                                     \
    }

#define LZ_TREE(P, N, OUT)                                          \
    {                                                               \
        u16 *tp_ = (P);                                             \
        u32 m_ = 1, i_, b_;                                         \
        for (i_ = 0; i_ < (N); i_++)                                \
        {                                                           \
            LZ_BIT(tp_ + m_, b_);                                   \
            m_ = (m_ << 1) + b_;                                    \
        }                                                           \
        OUT = m_ - (1u << (N));                                     \
    }

#define LZ_TREE_REV(P, N, OUT)                                      \
    {                                                               \
        u16 *tp_ = (P);                                             \
        u32 m_ = 1, i_, b_, sym_ = 0;                               \
        for (i_ = 0; i_ < (N); i_++)                                \
        {                                                           \
            LZ_BIT(tp_ + m_, b_);                                   \
            m_ = (m_ << 1) + b_;                                    \
            sym_ |= b_ << i_;                                       \
        }                                                           \
        OUT = sym_;                                                 \
    }

#define LZ_LEN(P, OUT)                                              \
    {                                                               \
        u16 *lp_ = (P);                                             \
        u32 c_;                                                     \
        LZ_BIT(lp_, c_);                                            \
        if (!c_)                                                    \
            LZ_TREE(lp_ + 2 + posState * 8, 3, OUT)                 \
        else                                                        \
        {                                                           \
            LZ_BIT(lp_ + 1, c_);                                    \
            if (!c_)                                                \
            {                                                       \
                LZ_TREE(lp_ + 130 + posState * 8, 3, OUT);          \
                OUT += 8;                                           \
            }                                                       \
            else                                                    \
            {                                                       \
                LZ_TREE(lp_ + 258, 8, OUT);                         \
                OUT += 16;                                          \
            }                                                       \
        }                                                           \
    }

static u32 lz_copy(u8 *out, u32 p, u32 dist, u32 n)
{
    u8 *d = out + p;
    const u8 *src = d - dist - 1;
    u32 i;
    if (dist == 0)
    {
        u8 b = src[0];
        memset(d, b, n);
        return b;
    }
    if (dist < 4)
    {
        u8 pat[4];
        u32 per = dist + 1, k = 0;
        for (i = 0; i < per; i++) pat[i] = src[i];
        for (i = 0; i < n; i++)
        {
            d[i] = pat[k];
            if (++k == per) k = 0;
        }
        return d[n - 1];
    }
    for (i = 0; i < n; i++) d[i] = src[i];
    return d[n - 1];
}

int cx_lzma_run(CxLzma *s, u8 *out, u32 *pos, u32 end)
{
    u16 *probs = s->probs;
    const u32 pbMask = (1u << s->pb) - 1, lpMask = (1u << s->lp) - 1, lc = s->lc;
    u32 p = *pos, range = s->range, code = s->code, state = s->state;
    u32 rep0 = s->rep0, rep1 = s->rep1, rep2 = s->rep2, rep3 = s->rep3;
    u32 prev = p ? out[p - 1] : 0;
    const u8 *ip = s->in + s->inPos, *iend = s->in + s->inSize;
    int over = s->over, rc = 0;
    if (s->remLen && p < end)
    {
        u32 n = end - p < s->remLen ? end - p : s->remLen;
        prev = lz_copy(out, p, rep0, n);
        p += n;
        s->remLen -= n;
    }
    while (p < end && !over)
    {
        u32 posState = p & pbMask, bit, len;
        LZ_BIT(probs + LZ_IS_MATCH + (state << 4) + posState, bit);
        if (!bit)
        {
            u32 sym = 1;
            u16 *lit = probs + LZ_LITERAL + 0x300 * (((p & lpMask) << lc) + (prev >> (8 - lc)));
            if (state >= 7)
            {
                u32 mb;
                if (rep0 >= p)
                {
                    rc = -1;
                    break;
                }
                mb = out[p - rep0 - 1];
                do
                {
                    u32 mbit = (mb >> 7) & 1;
                    mb <<= 1;
                    LZ_BIT(lit + ((1 + mbit) << 8) + sym, bit);
                    sym = (sym << 1) | bit;
                    if (mbit != bit) break;
                } while (sym < 0x100);
            }
            while (sym < 0x100)
            {
                LZ_BIT(lit + sym, bit);
                sym = (sym << 1) | bit;
            }
            prev = sym & 0xFF;
            out[p++] = (u8)prev;
            state = state < 4 ? 0 : state < 10 ? state - 3 : state - 6;
            continue;
        }
        LZ_BIT(probs + LZ_IS_REP + state, bit);
        if (bit)
        {
            if (p == 0)
            {
                rc = -1;
                break;
            }
            LZ_BIT(probs + LZ_IS_REPG0 + state, bit);
            if (!bit)
            {
                LZ_BIT(probs + LZ_IS_REP0LONG + (state << 4) + posState, bit);
                if (!bit)
                {
                    if (rep0 >= p)
                    {
                        rc = -1;
                        break;
                    }
                    state = state < 7 ? 9 : 11;
                    prev = out[p - rep0 - 1];
                    out[p++] = (u8)prev;
                    continue;
                }
            }
            else
            {
                u32 dist;
                LZ_BIT(probs + LZ_IS_REPG1 + state, bit);
                if (!bit)
                    dist = rep1;
                else
                {
                    LZ_BIT(probs + LZ_IS_REPG2 + state, bit);
                    if (!bit)
                        dist = rep2;
                    else
                    {
                        dist = rep3;
                        rep3 = rep2;
                    }
                    rep2 = rep1;
                }
                rep1 = rep0;
                rep0 = dist;
            }
            LZ_LEN(probs + LZ_REPLEN, len);
            state = state < 7 ? 8 : 11;
        }
        else
        {
            u32 lenState, slot, dist;
            rep3 = rep2;
            rep2 = rep1;
            rep1 = rep0;
            LZ_LEN(probs + LZ_LEN, len);
            state = state < 7 ? 7 : 10;
            lenState = len < 3 ? len : 3;
            LZ_TREE(probs + LZ_POS_SLOT + lenState * 64, 6, slot);
            if (slot < 4)
                dist = slot;
            else
            {
                u32 nd = (slot >> 1) - 1, extra;
                dist = (2 | (slot & 1)) << nd;
                if (slot < 14)
                {
                    LZ_TREE_REV(probs + LZ_SPEC_POS + dist - slot, nd, extra);
                    dist += extra;
                }
                else
                {
                    u32 k, direct = 0;
                    for (k = 0; k < nd - 4; k++)
                    {
                        u32 t;
                        range >>= 1;
                        code -= range;
                        t = 0 - (code >> 31);
                        code += range & t;
                        LZ_NORM
                        direct = (direct << 1) + (t + 1);
                    }
                    LZ_TREE_REV(probs + LZ_ALIGN, 4, extra);
                    dist += (direct << 4) + extra;
                }
            }
            rep0 = dist;
            if (dist == 0xFFFFFFFFu)
            {
                rc = 1;
                break;
            }
        }
        len += 2;
        if (rep0 >= p)
        {
            rc = -1;
            break;
        }
        {
            u32 n = end - p < len ? end - p : len;
            prev = lz_copy(out, p, rep0, n);
            p += n;
            s->remLen = len - n;
        }
    }
    s->range = range;
    s->code = code;
    s->state = state;
    s->rep0 = rep0;
    s->rep1 = rep1;
    s->rep2 = rep2;
    s->rep3 = rep3;
    s->inPos = (u32)(ip - s->in);
    s->over = over;
    *pos = p;
    if (rc < 0 || over) return -1;
    return rc;
}

#undef LZ_NORM
#undef LZ_BIT
#undef LZ_TREE
#undef LZ_TREE_REV
#undef LZ_LEN

int cx_lzma2_decode(const u8 *in, u32 inSize, u8 *out, u32 cap, u32 *outLen)
{
    CxLzma *s = cx_lzma_new();
    u32 i = 0, o = 0;
    int haveProps = 0, rc = -1;
    *outLen = 0;
    if (!s) return -1;
    for (;;)
    {
        u32 c, un, pk, mode;
        if (i >= inSize) break;
        c = in[i++];
        if (c == 0)
        {
            rc = 0;
            break;
        }
        if (c == 1 || c == 2)
        {
            u32 n;
            if (inSize - i < 2) break;
            n = ((u32)in[i] << 8 | in[i + 1]) + 1;
            i += 2;
            if (n > inSize - i || n > cap - o) break;
            memcpy(out + o, in + i, n);
            i += n;
            o += n;
            continue;
        }
        if (c < 0x80 || inSize - i < 4) break;
        un = ((c & 0x1F) << 16) + ((u32)in[i] << 8 | in[i + 1]) + 1;
        pk = ((u32)in[i + 2] << 8 | in[i + 3]) + 1;
        i += 4;
        mode = (c >> 5) & 3;
        if (mode >= 2)
        {
            u32 pr;
            if (i >= inSize) break;
            pr = in[i++];
            if (cx_lzma_init(s, (u8)pr) || s->lc + s->lp > 4) break;
            haveProps = 1;
        }
        else if (!haveProps)
            break;
        else if (mode == 1)
            lz_reset(s);
        if (pk > inSize - i || un > cap - o || cx_lzma_begin(s, in + i, pk)) break;
        if (cx_lzma_run(s, out, &o, o + un) != 0) break;
        i += pk;
    }
    cx_lzma_free(s);
    *outLen = o;
    return rc;
}

int cx_purge_decode(const u8 *in, u32 inSize, u8 *out, u32 outSize)
{
    u32 i = 0, o = 0;
    if (inSize < 20) return -1;
    inSize -= 20;
    while (i < inSize)
    {
        u32 off, size;
        if (inSize - i < 8) return -1;
        off = ((u32)in[i] << 24) | ((u32)in[i + 1] << 16) | ((u32)in[i + 2] << 8) | in[i + 3];
        size = ((u32)in[i + 4] << 24) | ((u32)in[i + 5] << 16) | ((u32)in[i + 6] << 8) | in[i + 7];
        i += 8;
        if (off < o || off > outSize || size > outSize - off || size > inSize - i) return -1;
        memset(out + o, 0, off - o);
        memcpy(out + off, in + i, size);
        i += size;
        o = off + size;
    }
    memset(out + o, 0, outSize - o);
    return 0;
}
