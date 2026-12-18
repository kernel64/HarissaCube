// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_gekko.h"
#include "../common/cx_endian.h"
#include "../common/cx_log.h"
#include "../mem/cx_bus.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int g_cxSpanProf;
u64 g_cxSpanGx;

namespace
{
enum
{
    SP_DEPTH = 24,
    SP_NODES = 1 << 17,
    SP_HASH = 1 << 18,
    SP_THREADS = 24,
    SP_STACK = 256,
    SP_SEED = 48,
    SP_LIST = 4096
};

struct Node
{
    u32 parent, site, target;
    u32 depth;
    u64 insns, gx, entries;
    u64 tInsns, tGx;
};

struct Frame
{
    u32 node, ret, r1;
    int exc;
    int prevExc;
};

struct Thread
{
    u32 id, root;
    int depth, excTop;
    u64 insns, gx;
    Frame st[SP_STACK];
};

Node *s_nodes;
u32 *s_hash;
u32 s_nNodes;
Thread *s_threads;
u32 s_nThreads;
Thread *s_cur;
int s_active, s_done, s_full;
u64 s_from, s_count, s_startFrame, s_frames, s_base, s_last;
int s_seen;
u64 s_gxSeen, s_insns, s_lostThreads;
u32 s_word, s_pc;
char s_out[260];

u32 node_get(u32 parent, u32 site, u32 target)
{
    u32 h = (parent * 2654435761u ^ site * 40503u ^ target * 2246822519u) & (SP_HASH - 1), n;
    while ((n = s_hash[h]) != 0)
    {
        const Node *e = &s_nodes[n];
        if (e->parent == parent && e->site == site && e->target == target) return n;
        h = (h + 1) & (SP_HASH - 1);
    }
    if (s_nNodes == SP_NODES)
    {
        s_full = 1;
        return parent;
    }
    n = s_nNodes++;
    s_nodes[n].parent = parent;
    s_nodes[n].site = site;
    s_nodes[n].target = target;
    s_nodes[n].depth = s_nodes[parent].depth + 1;
    s_hash[h] = n;
    return n;
}

u32 cur_node(const Thread *t);
void push(Thread *t, u32 node, u32 ret, u32 r1, int exc);

void seed_stack(Thread *t, const CxGekko *c)
{
    const u8 *ram = c->bus->ram;
    u32 sp[SP_SEED], ret[SP_SEED], n = 0, s = c->gpr[1], node = t->root;
    while (n < SP_SEED && (s & 0xFE000003u) == 0x80000000u)
    {
        u32 up = cx_load_be32(ram + (s & 0x01FFFFFFu));
        if ((up & 0xFE000003u) != 0x80000000u || up <= s) break;
        sp[n] = up;
        ret[n] = cx_load_be32(ram + (up & 0x01FFFFFFu) + 4);
        n++;
        s = up;
    }
    while (n--)
    {
        u32 site = ret[n] - 4, target = 0xFFFFFFFDu, w;
        if ((ret[n] & 0xFE000003u) != 0x80000000u) continue;
        w = cx_load_be32(ram + (site & 0x01FFFFFFu));
        if ((w & 0xFC000003u) == 0x48000001u)
        {
            u32 d = w & 0x03FFFFFCu;
            if (d & 0x02000000u) d -= 0x04000000u;
            target = site + d;
        }
        if (s_nodes[node].depth < SP_DEPTH) node = node_get(node, site, target);
        push(t, node, ret[n], sp[n], 0);
    }
}

Thread *thread_get(u32 id, const CxGekko *c)
{
    u32 k;
    for (k = 0; k < s_nThreads; k++)
        if (s_threads[k].id == id) return &s_threads[k];
    if (s_nThreads == SP_THREADS)
    {
        s_lostThreads++;
        return &s_threads[0];
    }
    {
        Thread *t = &s_threads[s_nThreads++];
        memset(t, 0, sizeof(*t));
        t->id = id;
        t->root = node_get(0, id, 0xFFFFFFFFu);
        t->excTop = -1;
        if (id) seed_stack(t, c);
        return t;
    }
}

u32 cur_node(const Thread *t) { return t->depth ? t->st[t->depth - 1].node : t->root; }

void push(Thread *t, u32 node, u32 ret, u32 r1, int exc)
{
    Frame *f;
    if (t->depth == SP_STACK) return;
    f = &t->st[t->depth];
    f->node = node;
    f->ret = ret;
    f->r1 = r1;
    f->exc = exc;
    f->prevExc = t->excTop;
    if (exc) t->excTop = t->depth;
    t->depth++;
}

void start(u64 frame)
{
    s_nodes = (Node *)calloc(SP_NODES, sizeof(Node));
    s_hash = (u32 *)calloc(SP_HASH, sizeof(u32));
    s_threads = (Thread *)calloc(SP_THREADS, sizeof(Thread));
    if (!s_nodes || !s_hash || !s_threads)
    {
        g_cxSpanProf = 0;
        return;
    }
    s_nNodes = 1;
    s_nThreads = 0;
    s_cur = NULL;
    s_startFrame = frame;
    s_gxSeen = g_cxSpanGx;
    s_insns = 0;
    s_active = 1;
}

int by_site(const void *a, const void *b)
{
    const Node *x = &s_nodes[*(const u32 *)a], *y = &s_nodes[*(const u32 *)b];
    if (x->site != y->site) return x->site < y->site ? -1 : 1;
    return x->target < y->target ? -1 : x->target > y->target;
}

double pct(u64 a, u64 b) { return b ? 100.0 * (double)a / (double)b : 0.0; }

u32 children(u32 node, u32 *list)
{
    u32 k, n = 0;
    for (k = 1; k < s_nNodes; k++)
        if (s_nodes[k].parent == node && k != node && n < SP_LIST) list[n++] = k;
    qsort(list, n, sizeof(u32), by_site);
    return n;
}

int window(const u32 *list, u32 n, u64 need, u32 *first, u32 *last)
{
    u32 a = 0, b, best = 0xFFFFFFFFu;
    u64 sum = 0;
    int found = 0;
    for (b = 0; b < n; b++)
    {
        sum += s_nodes[list[b]].tGx;
        while (a < b && sum - s_nodes[list[a]].tGx >= need) sum -= s_nodes[list[a++]].tGx;
        if (sum >= need && s_nodes[list[b]].site - s_nodes[list[a]].site < best)
        {
            best = s_nodes[list[b]].site - s_nodes[list[a]].site;
            *first = a;
            *last = b;
            found = 1;
        }
    }
    return found;
}
}

void cx_spanprof_init(const char *out, u64 fromFrame, u64 frames)
{
    strncpy(s_out, out ? out : "spanprof.txt", sizeof(s_out) - 1);
    s_out[sizeof(s_out) - 1] = 0;
    s_from = fromFrame;
    s_count = frames ? frames : 1;
    s_active = s_done = s_full = s_seen = 0;
    g_cxSpanGx = 0;
    g_cxSpanProf = 1;
}

void cx_spanprof_vi(u64 frame)
{
    if (s_done) return;
    if (!s_active)
    {
        if (!s_seen || frame < s_last || frame > s_last + 100) s_base = frame;
        s_seen = 1;
        s_last = frame;
        if (frame >= s_base + s_from) start(frame);
        return;
    }
    s_frames = frame - s_startFrame;
    if (s_frames >= s_count) cx_spanprof_report();
}

void cx_spanprof_exception(CxGekko *c, u32 srr0)
{
    Thread *t;
    if (!s_active) return;
    t = thread_get(cx_load_be32(c->bus->ram + 0xE4), c);
    push(t, node_get(t->root, 0xE0000000u | (c->pc & 0xFFFFu), 0xFFFFFFFEu), srr0, c->gpr[1], 1);
}

void cx_spanprof_before(CxGekko *c, u32 w)
{
    s_word = w;
    s_pc = c->pc;
    if (s_active)
    {
        u32 id = cx_load_be32(c->bus->ram + 0xE4);
        Thread *t = s_cur && s_cur->id == id ? s_cur : thread_get(id, c);
        s_cur = t;
        while (t->excTop >= 0 && c->pc == t->st[t->excTop].ret && c->gpr[1] == t->st[t->excTop].r1)
        {
            int e = t->excTop;
            t->excTop = t->st[e].prevExc;
            t->depth = e;
        }
    }
}

void cx_spanprof_after(CxGekko *c)
{
    u32 w = s_word, op = w >> 26, xo = (w >> 1) & 1023, node;
    int lk = (int)(w & 1), branch = op == 18 || op == 16 || (op == 19 && (xo == 16 || xo == 528));
    Thread *t = s_cur;
    if (!s_active || !t) return;
    node = cur_node(t);
    s_insns++;
    t->insns++;
    s_nodes[node].insns++;
    if (g_cxSpanGx != s_gxSeen)
    {
        u64 n = g_cxSpanGx - s_gxSeen;
        u32 leaf = s_nodes[node].depth < SP_DEPTH ? node_get(node, s_pc, 0) : node;
        s_gxSeen = g_cxSpanGx;
        s_nodes[leaf].gx += n;
        t->gx += n;
    }
    if (!branch) return;
    if (lk && c->pc != s_pc + 4)
    {
        u32 child = s_nodes[node].depth < SP_DEPTH ? node_get(node, s_pc, c->pc) : node;
        if (child != node) s_nodes[child].entries++;
        push(t, child, s_pc + 4, c->gpr[1], 0);
        return;
    }
    if (op == 19 && xo == 16 && !lk)
    {
        int d, low = t->excTop + 1;
        if (low < t->depth - 8) low = t->depth - 8;
        for (d = t->depth - 1; d >= low; d--)
            if (t->st[d].ret == c->pc && t->st[d].r1 == c->gpr[1])
            {
                t->depth = d;
                break;
            }
    }
}

static void tree(FILE *fp, u32 node, u64 total, u64 frames, int level)
{
    u32 kids[24], n = 0, k;
    for (k = 1; k < s_nNodes; k++)
        if (s_nodes[k].parent == node && k != node && s_nodes[k].tGx * 20 >= total && n < 24) kids[n++] = k;
    qsort(kids, n, sizeof(u32), by_site);
    for (k = 0; k < n; k++)
    {
        const Node *e = &s_nodes[kids[k]];
        if (e->target) fprintf(fp, "%*s%08X -> %08X: %5.1f%% of the bytes, %llu insns a frame, %.2f entries\n", 2 * level, "", e->site, e->target,
                               pct(e->tGx, total), (unsigned long long)(e->tInsns / frames), (double)e->entries / (double)frames);
        else fprintf(fp, "%*s%08X store: %5.1f%% of the bytes\n", 2 * level, "", e->site, pct(e->tGx, total));
        if (level < SP_DEPTH + 2) tree(fp, kids[k], total, frames, level + 1);
    }
}

static void write_report(FILE *fp, u32 *list)
{
    u32 k, cur, n;
    u64 total, frames = s_frames ? s_frames : 1, thInsns, busy = s_insns;
    static const int shares[3] = { 90, 95, 99 };
    for (k = 0; k < s_nNodes; k++)
    {
        s_nodes[k].tInsns = s_nodes[k].insns;
        s_nodes[k].tGx = s_nodes[k].gx;
    }
    for (k = s_nNodes - 1; k >= 1; k--)
    {
        s_nodes[s_nodes[k].parent].tInsns += s_nodes[k].tInsns;
        s_nodes[s_nodes[k].parent].tGx += s_nodes[k].tGx;
    }
    total = s_nodes[0].tGx;
    fprintf(fp, "span profile: %llu VI frames, %llu instructions (%llu a frame), %llu gather pipe bytes (%llu a frame), %u paths%s\n",
            (unsigned long long)s_frames, (unsigned long long)s_insns, (unsigned long long)(s_insns / frames),
            (unsigned long long)total, (unsigned long long)(total / frames), s_nNodes, s_full ? " (TABLE FULL)" : "");
    if (s_lostThreads) fprintf(fp, "more than %d threads: %llu lookups charged to the first\n", SP_THREADS, (unsigned long long)s_lostThreads);
    for (k = 0; k < s_nThreads; k++)
        if (!s_threads[k].id) busy -= s_threads[k].insns;
    if (!busy) busy = 1;
    for (k = 0; k < s_nThreads; k++)
        fprintf(fp, "thread %08X: %5.1f%% of the instructions (%llu a frame), %5.1f%% of the bytes\n", s_threads[k].id,
                pct(s_threads[k].insns, s_insns), (unsigned long long)(s_threads[k].insns / frames), pct(s_threads[k].gx, total));
    if (!total)
    {
        fprintf(fp, "no byte written to the gather pipe in the window\n");
        return;
    }
    fprintf(fp, "\nthe paths with 5%% of the bytes or more (FFFFFFFF a thread, FFFFFFFD a call by pointer seen from the stack, FFFFFFFE an exception):\n");
    tree(fp, 0, total, frames, 1);
    fprintf(fp, "\nthe path that holds 95%% of the bytes (site -> function: bytes, instructions a frame with what it calls, entries a frame):\n");
    cur = 0;
    for (;;)
    {
        u32 best = 0;
        for (k = 1; k < s_nNodes; k++)
            if (s_nodes[k].parent == cur && k != cur && s_nodes[k].tGx * 100 >= total * 95 && s_nodes[k].target) best = k;
        if (!best) break;
        cur = best;
        fprintf(fp, "  %*s%08X -> %08X: %5.2f%%, %llu insns (%4.1f%% of all), %.2f entries\n", (int)s_nodes[cur].depth, "", s_nodes[cur].site,
                s_nodes[cur].target, pct(s_nodes[cur].tGx, total), (unsigned long long)(s_nodes[cur].tInsns / frames),
                pct(s_nodes[cur].tInsns, s_insns), (double)s_nodes[cur].entries / (double)frames);
    }
    thInsns = s_insns;
    for (k = cur; k && s_nodes[k].parent; k = s_nodes[k].parent) {}
    for (n = 0; n < s_nThreads; n++)
        if (s_threads[n].root == k) thInsns = s_threads[n].insns;
    n = children(cur, list);
    fprintf(fp, "\nfunction %08X (entered %.2f times a frame; its own level: %llu insns a frame), %u places:\n", s_nodes[cur].target,
            (double)s_nodes[cur].entries / (double)frames, (unsigned long long)(s_nodes[cur].insns / frames), n);
    for (k = 0; k < n; k++)
    {
        const Node *e = &s_nodes[list[k]];
        if (e->tGx * 1000 < total && e->tInsns * 1000 < s_insns) continue;
        if (e->target) fprintf(fp, "  %08X bl %08X: %6.2f%% of the bytes, %9llu insns a frame (%4.1f%%), %.2f calls\n", e->site, e->target,
                               pct(e->tGx, total), (unsigned long long)(e->tInsns / frames), pct(e->tInsns, s_insns), (double)e->entries / (double)frames);
        else fprintf(fp, "  %08X store   : %6.2f%% of the bytes\n", e->site, pct(e->tGx, total));
    }
    for (k = 0; k < 3; k++)
    {
        u32 a = 0, b = 0, j;
        u64 gx = 0, ins = 0;
        if (!window(list, n, (total * (u64)shares[k] + 99) / 100, &a, &b))
        {
            fprintf(fp, "span for %d%%: none in this function\n", shares[k]);
            continue;
        }
        for (j = a; j <= b; j++)
        {
            gx += s_nodes[list[j]].tGx;
            ins += s_nodes[list[j]].tInsns;
        }
        if (b > a && s_nodes[list[a]].site == s_nodes[list[b]].site)
            fprintf(fp, "(one call by pointer: the %u places below are the functions it calls, by address)\n", b - a + 1);
        fprintf(fp, "span for %d%%: %08X-%08X (%u places): %.2f%% of the bytes, %llu insns a frame = %.1f%% of the instructions outside the idle loop, %.1f%% of its thread\n",
                shares[k], s_nodes[list[a]].site, s_nodes[list[b]].site + 4, b - a + 1, pct(gx, total), (unsigned long long)(ins / frames),
                pct(ins, busy), pct(ins, thInsns));
    }
}

void cx_spanprof_report(void)
{
    FILE *fp;
    u32 *list;
    char line[400];
    if (s_done || !s_active) return;
    s_done = 1;
    s_active = 0;
    g_cxSpanProf = 0;
    fp = fopen(s_out, "w");
    list = (u32 *)malloc(SP_LIST * sizeof(u32));
    if (!fp || !list)
    {
        printf("SPANPROF: cannot write %s\n", s_out);
        CX_WARN("[span] cannot write %s", s_out);
        if (fp) fclose(fp);
        free(list);
        return;
    }
    write_report(fp, list);
    fclose(fp);
    free(list);
    printf("SPANPROF: %llu frames, %llu instructions, %u paths -> %s\n", (unsigned long long)s_frames, (unsigned long long)s_insns,
           s_nNodes, s_out);
    fp = fopen(s_out, "r");
    if (!fp) return;
    while (fgets(line, sizeof(line), fp))
    {
        size_t n = strlen(line);
        while (n && (line[n - 1] == 10 || line[n - 1] == 13)) line[--n] = 0;
        if (n) CX_INFO("[span] %s", line);
    }
    fclose(fp);
}
