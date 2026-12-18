// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_core2.h"

#include <stdlib.h>
#include <string.h>

#include "../common/cx_atomic.h"
#include "../common/cx_endian.h"
#include "../common/cx_fenv.h"
#include "../common/cx_log.h"
#include "../cpu/cx_gekko.h"
#include "../hw/cx_hw.h"
#include "../jit/cx_jit.h"

int g_cxCore2On;
CxCore2Stats g_cxCore2Stats;

static const u32 SENTINEL = 0x81FFFF00u, HELPER_SENTINEL = 0x81FFFF10u, STACK_TOP = 0x81FFF000u;
static const u32 PRIVATE_EA = 0x81FE0000u, BAT_BLOCKS = 1u << (32 - CX_BAT_SHIFT);
enum { JOBQ = 8, IOQ = 256, SLICE = 4096, POLL = 2000 };
static const u64 AHEAD = 2 * SLICE;

struct IoReq
{
    u32 addr, value;
    int size, write;
};

struct Lock2
{
    volatile u32 flag[2], turn;
};

struct Core2
{
    CxSystem *sys;
    CxSystem *sysB;
    CxCore2Config cfg;
    CxCore2Platform plat;
    CxGekko helper;
    CxGekko jobs[JOBQ];
    volatile u32 jobWr, jobDone;
    IoReq io[IOQ];
    volatile u32 ioWr, ioRd;
    CxGekko callCpu;
    volatile u32 callReq, callDone;
    Lock2 ee;
    volatile u32 heldB;
    Lock2 compile;
    volatile u32 quit, running;
    volatile u64 bCycles;
    u32 errVector, errPc;
    u32 *ibat, *dbat;
    u32 batGen;
};
static Core2 s_c;

static CxGekko *core_a(void) { return &s_c.sys->cpu; }
static CxGekko *core_b(void) { return &s_c.sysB->cpu; }
static void pause_once(void) { if (s_c.plat.yield) s_c.plat.yield(s_c.plat.user); }
static void run_call(void);
static void service_io(void);

static void copy_bats(const CxGekko *a)
{
    memcpy(s_c.ibat, a->ibat, BAT_BLOCKS * sizeof(u32));
    memcpy(s_c.dbat, a->dbat, BAT_BLOCKS * sizeof(u32));
    s_c.ibat[PRIVATE_EA >> CX_BAT_SHIFT] = (PRIVATE_EA & 0x01FFFFFFu) | CX_BAT_VALID;
    s_c.dbat[PRIVATE_EA >> CX_BAT_SHIFT] = (PRIVATE_EA & 0x01FFFFFFu) | CX_BAT_VALID;
    s_c.batGen = a->batGen + 1;
}

static void watch(u32 *n, const char *where)
{
    static int s_dumped;
    CxGekko *b = core_b();
    if (++*n % 20000000u || s_dumped >= 4) return;
    s_dumped++;
    CX_WARN("[core2] stuck in %s: A pc %08X lr %08X msr %04X cycles %llu next %llu exc %X, B pc %08X lr %08X msr %04X, helper pc %08X, "
            "lock A %u B %u turn %u heldB %u, jobs %u/%u, io %u/%u, calls %u/%u", where, s_c.sys->cpu.pc, s_c.sys->cpu.lr,
            s_c.sys->cpu.msr & 0xFFFF, (unsigned long long)s_c.sys->cpu.cycles, (unsigned long long)s_c.sys->cpu.sched.next,
            s_c.sys->cpu.exceptions, b->pc, b->lr, b->msr & 0xFFFF, s_c.helper.pc, s_c.ee.flag[0], s_c.ee.flag[1], s_c.ee.turn,
            s_c.heldB, s_c.jobDone, s_c.jobWr, s_c.ioRd, s_c.ioWr, s_c.callDone, s_c.callReq);
}

static void lock_acquire(Lock2 *l, int me)
{
    int other = 1 - me;
    u32 w = 0;
    l->flag[me] = 1;
    l->turn = (u32)other;
    cx_sync();
    while (l->flag[other] && l->turn == (u32)other && !s_c.quit)
    {
        if (l == &s_c.ee && me == 0)
        {
            g_cxCore2Stats.lockSpinsA++;
            service_io();
            if (s_c.callReq != s_c.callDone) run_call();
            watch(&w, "A: lock");
        }
        else if (l == &s_c.ee)
        {
            g_cxCore2Stats.lockSpinsB++;
            watch(&w, "B: lock");
        }
        else watch(&w, me ? "B: compile lock" : "A: compile lock");
        pause_once();
        cx_sync();
    }
    cx_lwsync();
}

static void lock_release(Lock2 *l, int me)
{
    cx_lwsync();
    l->flag[me] = 0;
}

static void compile_lock(CxJit *j, int on)
{
    int me = s_c.sysB && j == s_c.sysB->jit;
    if (on) lock_acquire(&s_c.compile, me);
    else lock_release(&s_c.compile, me);
}

static void service_io(void)
{
    CxBus *bus = &s_c.sys->bus;
    while (s_c.ioRd != s_c.ioWr)
    {
        IoReq *r;
        cx_lwsync();
        r = &s_c.io[s_c.ioRd % IOQ];
        if (r->write) cx_bus_write_io(bus, r->addr, r->value, r->size);
        else r->value = cx_bus_read_io(bus, r->addr, r->size);
        cx_lwsync();
        s_c.ioRd = s_c.ioRd + 1;
    }
}

static u32 io_post(u32 addr, u32 value, int size, int write)
{
    u32 n = s_c.ioWr;
    IoReq *r;
    {
        u32 w = 0;
        while (n - s_c.ioRd >= IOQ && !s_c.quit)
        {
            watch(&w, "B: hardware queue full");
            pause_once();
        }
    }
    r = &s_c.io[n % IOQ];
    r->addr = addr;
    r->value = value;
    r->size = size;
    r->write = write;
    cx_lwsync();
    s_c.ioWr = n + 1;
    if (write)
    {
        g_cxCore2Stats.ioWrites++;
        return 0;
    }
    g_cxCore2Stats.ioReads++;
    {
        u32 w = 0;
        while ((s32)(s_c.ioRd - (n + 1)) < 0 && !s_c.quit)
        {
            watch(&w, "B: hardware read");
            pause_once();
        }
    }
    cx_lwsync();
    return r->value;
}

static u32 post_read(void *ctx, u32 addr, int size)
{
    (void)ctx;
    return io_post(addr, 0, size, 0);
}

static void post_write(void *ctx, u32 addr, u32 value, int size)
{
    (void)ctx;
    io_post(addr, value, size, 1);
}

static void run_call(void)
{
    CxGekko *h = &s_c.helper;
    u8 *ram = s_c.sys->bus.ram;
    u32 ret, sched = s_c.cfg.rescheduleAddr & 0x01FFFFFFu;
    cx_lwsync();
    *h = s_c.callCpu;
    h->bus = &s_c.sys->bus;
    h->ibat = s_c.ibat;
    h->dbat = s_c.dbat;
    cx_sched_init(&h->sched);
    h->onEvent = NULL;
    h->eventCtx = NULL;
    h->exceptions = 0;
    h->stop = 0;
    h->msr |= CX_MSR_FP;
    ret = h->lr;
    h->lr = HELPER_SENTINEL;
    h->npc = h->pc;
    if (sched) cx_store_be32(ram + sched, cx_load_be32(ram + sched) + 1);
    {
        u32 w = 0;
        while (h->pc != HELPER_SENTINEL && !s_c.quit)
        {
            cx_gekko_run(h, SLICE);
            if (w++ == 100000)
            {
                w = 20000000u - 1;
                watch(&w, "A: helper call");
                break;
            }
        }
        if (h->pc != HELPER_SENTINEL) g_cxCore2Stats.errors++;
    }
    if (sched) cx_store_be32(ram + sched, cx_load_be32(ram + sched) - 1);
    h->lr = ret;
    memcpy(s_c.callCpu.gpr, h->gpr, sizeof(h->gpr));
    memcpy(s_c.callCpu.ps0, h->ps0, sizeof(h->ps0));
    memcpy(s_c.callCpu.ps1, h->ps1, sizeof(h->ps1));
    s_c.callCpu.cr = h->cr;
    s_c.callCpu.xer = h->xer;
    s_c.callCpu.ctr = h->ctr;
    s_c.callCpu.fpscr = h->fpscr;
    g_cxCore2Stats.calls++;
    cx_lwsync();
    s_c.callDone = s_c.callReq;
}

void cx_core2_service(CxGekko *c)
{
    u32 w = 0;
    if (!g_cxCore2On || c != core_a()) return;
    service_io();
    if (s_c.callReq != s_c.callDone && (c->msr & CX_MSR_EE)) run_call();
    while (s_c.jobDone != s_c.jobWr && c->cycles > s_c.bCycles + AHEAD && (c->msr & CX_MSR_EE) && !s_c.quit)
    {
        g_cxCore2Stats.aheadSpins++;
        service_io();
        if (s_c.callReq != s_c.callDone) run_call();
        watch(&w, "A: ahead of B");
        pause_once();
    }
}

u64 cx_core2_stop_at(CxGekko *c, u64 end)
{
    if (c != core_a()) return end;
    if (s_c.jobWr == s_c.jobDone && s_c.ioWr == s_c.ioRd && s_c.callReq == s_c.callDone) return end;
    {
        u32 poll = s_c.plat.pollCycles ? s_c.plat.pollCycles : POLL;
        return c->cycles + poll < end ? c->cycles + poll : end;
    }
}

static void call_on_a(CxGekko *b)
{
    u32 ret = b->lr;
    s_c.callCpu = *b;
    cx_lwsync();
    s_c.callReq = s_c.callReq + 1;
    {
        u32 w = 0;
        while (s_c.callDone != s_c.callReq && !s_c.quit)
        {
            watch(&w, "B: call");
            pause_once();
        }
    }
    cx_lwsync();
    memcpy(b->gpr, s_c.callCpu.gpr, sizeof(b->gpr));
    memcpy(b->ps0, s_c.callCpu.ps0, sizeof(b->ps0));
    memcpy(b->ps1, s_c.callCpu.ps1, sizeof(b->ps1));
    b->cr = s_c.callCpu.cr;
    b->xer = s_c.callCpu.xer;
    b->ctr = s_c.callCpu.ctr;
    b->fpscr = s_c.callCpu.fpscr;
    b->lr = ret;
    b->pc = b->npc = ret;
}

static void run_job(const CxGekko *j)
{
    CxGekko *b = core_b();
    CxBus *bus = b->bus;
    if (s_c.batGen != j->batGen + 1) copy_bats(j);
    *b = *j;
    b->bus = bus;
    b->ibat = s_c.ibat;
    b->dbat = s_c.dbat;
    cx_sched_init(&b->sched);
    b->onEvent = NULL;
    b->eventCtx = NULL;
    b->exceptions = 0;
    b->stop = 0;
    b->reserve = 0;
    b->msr |= CX_MSR_FP;
    b->lr = SENTINEL;
    b->gpr[1] = STACK_TOP;
    b->npc = b->pc;
    cx_fenv_set_ni((int)((b->fpscr >> 2) & 1));
    if (!(b->msr & CX_MSR_EE))
    {
        lock_acquire(&s_c.ee, 1);
        s_c.heldB = 1;
    }
    s_c.bCycles = b->cycles;
    while (b->pc != SENTINEL && !s_c.quit)
    {
        cx_system_run(s_c.sysB, SLICE);
        s_c.bCycles = b->cycles;
    }
    if (!(b->msr & CX_MSR_EE))
    {
        s_c.heldB = 0;
        lock_release(&s_c.ee, 1);
        b->msr |= CX_MSR_EE;
        g_cxCore2Stats.errors++;
    }
}

void cx_core2_worker(void)
{
    s_c.running = 1;
    while (!s_c.quit)
    {
        u32 d = s_c.jobDone;
        if (d == s_c.jobWr)
        {
            if (s_c.plat.idle) s_c.plat.idle(s_c.plat.user);
            else pause_once();
            continue;
        }
        cx_lwsync();
        run_job(&s_c.jobs[d % JOBQ]);
        cx_lwsync();
        s_c.jobDone = d + 1;
    }
    cx_lwsync();
    s_c.running = 0;
}

static int wait_step(CxGekko *a, int sync)
{
    static u32 s_w;
    u64 bt;
    if (s_c.jobDone == s_c.jobWr || s_c.quit)
    {
        cx_lwsync();
        return 0;
    }
    if (!(a->msr & CX_MSR_EE))
    {
        if (sync) g_cxCore2Stats.syncOff++;
        else g_cxCore2Stats.errors++;
        return 0;
    }
    if (sync) g_cxCore2Stats.syncWaits++;
    else g_cxCore2Stats.waits++;
    service_io();
    if (s_c.callReq != s_c.callDone) run_call();
    bt = s_c.bCycles;
    if (bt > a->sched.next) bt = a->sched.next;
    if (bt > a->cycles) a->cycles = bt;
    else
    {
        g_cxCore2Stats.waitSpins++;
        watch(&s_w, "A: wait for jobs");
        pause_once();
    }
    return 1;
}

static int post_job(CxGekko *c, u32 pc)
{
    u32 k, n;
    for (k = 0; k < s_c.cfg.jobCount; k++)
        if (pc == s_c.cfg.jobPc[k] && c->lr == s_c.cfg.jobLr[k]) break;
    if (k == s_c.cfg.jobCount) return 0;
    n = s_c.jobWr;
    {
        u32 w = 0;
        while (n - s_c.jobDone >= JOBQ && !s_c.quit)
        {
            watch(&w, "A: job queue full");
            cx_core2_service(c);
            pause_once();
        }
    }
    s_c.jobs[n % JOBQ] = *c;
    s_c.jobs[n % JOBQ].pc = pc;
    if (n == s_c.jobDone) s_c.bCycles = c->cycles;
    cx_lwsync();
    s_c.jobWr = n + 1;
    if (s_c.plat.wake) s_c.plat.wake(s_c.plat.user);
    g_cxCore2Stats.jobs++;
    c->pc = c->npc = c->lr;
    c->cycles += 8;
    return 1;
}

static int is_sync(u32 pc)
{
    u32 k;
    for (k = 0; k < s_c.cfg.rangeCount; k++)
        if (pc >= s_c.cfg.syncLo[k] && pc < s_c.cfg.syncHi[k] && !(pc >= s_c.cfg.ownLo && pc < s_c.cfg.ownHi))
            return cx_load_be32(s_c.sys->bus.ram + (pc & 0x01FFFFFFu)) != 0x4E800020u;
    for (k = 0; k < s_c.cfg.syncCount; k++)
        if (pc == s_c.cfg.syncPc[k]) return 1;
    return 0;
}

static int is_unsafe(u32 pc)
{
    u32 k;
    for (k = 0; k < s_c.cfg.unsafeCount; k++)
        if (pc == s_c.cfg.unsafePc[k]) return 1;
    return 0;
}

int cx_core2_pc(CxGekko *c)
{
    u32 pc = c->pc;
    if (c == core_a())
    {
        if (s_c.ioRd != s_c.ioWr || s_c.callReq != s_c.callDone ||
            (s_c.jobDone != s_c.jobWr && c->cycles > s_c.bCycles + AHEAD))
            cx_core2_service(c);
        if (post_job(c, pc)) return 1;
        if (pc == s_c.cfg.waitPc || is_sync(pc)) return wait_step(c, pc != s_c.cfg.waitPc);
        return 0;
    }
    if (c == core_b() && is_unsafe(pc))
    {
        call_on_a(c);
        return 1;
    }
    return 0;
}

int cx_core2_hook_kind(CxJit *j, u32 pc)
{
    u32 k;
    if (j == s_c.sys->jit)
    {
        for (k = 0; k < s_c.cfg.jobCount; k++)
            if (pc == s_c.cfg.jobPc[k]) return 1;
        return pc == s_c.cfg.waitPc || is_sync(pc) ? 2 : 0;
    }
    if (s_c.sysB && j == s_c.sysB->jit) return is_unsafe(pc) ? 1 : pc == SENTINEL ? 2 : 0;
    return 0;
}

int cx_core2_hook(CxGekko *c, u32 pc)
{
    if (c == core_a())
    {
        u32 k;
        if (post_job(c, pc)) return 1;
        for (k = 0; k < s_c.cfg.jobCount; k++)
            if (pc == s_c.cfg.jobPc[k]) return 0;
        if ((pc == s_c.cfg.waitPc || is_sync(pc)) && wait_step(c, pc != s_c.cfg.waitPc))
        {
            c->pc = c->npc = pc;
            return 1;
        }
        return 0;
    }
    if (c == core_b())
    {
        if (pc == SENTINEL)
        {
            c->pc = c->npc = SENTINEL;
            c->stop = 1;
            return 1;
        }
        if (is_unsafe(pc))
        {
            c->pc = pc;
            call_on_a(c);
            return 1;
        }
    }
    return 0;
}

void cx_core2_ee(CxGekko *c, u32 oldMsr)
{
    (void)oldMsr;
    if (c == core_a())
    {
        if (!(c->msr & CX_MSR_EE)) lock_acquire(&s_c.ee, 0);
        else lock_release(&s_c.ee, 0);
    }
    else if (c == core_b())
    {
        if (!(c->msr & CX_MSR_EE))
        {
            lock_acquire(&s_c.ee, 1);
            s_c.heldB = 1;
        }
        else
        {
            s_c.heldB = 0;
            lock_release(&s_c.ee, 1);
        }
    }
}

int cx_core2_irq_ok(CxGekko *c)
{
    if (c != core_a() || !s_c.heldB) return 1;
    g_cxCore2Stats.irqHeld++;
    return 0;
}

int cx_core2_exception(CxGekko *c, u32 vector, u32 srr0)
{
    if (c == core_a()) return 0;
    if (c != core_b() && c != &s_c.helper) return 0;
    if (vector == 0xC00)
    {
        c->pc = c->npc = srr0;
        return 1;
    }
    g_cxCore2Stats.errors++;
    s_c.errVector = vector;
    s_c.errPc = c->pc;
    c->pc = c->npc = c == core_b() ? SENTINEL : HELPER_SENTINEL;
    return 1;
}

int cx_core2_begin(CxSystem *s, const CxCore2Config *cfg, const CxCore2Platform *plat)
{
    u32 *ibat = s_c.ibat, *dbat = s_c.dbat, k;
    CxSystem *sysB = s_c.sysB;
    CxBus *bus;
    if (g_cxCore2On) return -1;
    memset(&s_c, 0, sizeof(s_c));
    memset(&g_cxCore2Stats, 0, sizeof(g_cxCore2Stats));
    s_c.ibat = ibat ? ibat : (u32 *)malloc(BAT_BLOCKS * sizeof(u32));
    s_c.dbat = dbat ? dbat : (u32 *)malloc(BAT_BLOCKS * sizeof(u32));
    s_c.sysB = sysB ? sysB : (CxSystem *)malloc(sizeof(CxSystem));
    if (!s_c.ibat || !s_c.dbat || !s_c.sysB) return -1;
    s_c.sys = s;
    s_c.cfg = *cfg;
    s_c.plat = *plat;
    memcpy(s_c.sysB, s, sizeof(CxSystem));
    s_c.sysB->jit = NULL;
    bus = &s_c.sysB->bus;
    bus->codeMap = NULL;
    bus->onCodeWrite = NULL;
    bus->codeCtx = NULL;
    for (k = 0; k < CX_MMIO_BLOCKS; k++)
    {
        bus->mmio[k].read = post_read;
        bus->mmio[k].write = post_write;
        bus->mmio[k].ctx = NULL;
    }
    bus->efb.read = post_read;
    bus->efb.write = post_write;
    bus->efb.ctx = NULL;
    s_c.sysB->cpu.bus = bus;
    cx_sched_init(&s_c.sysB->cpu.sched);
    s_c.sysB->cpu.onEvent = NULL;
    s_c.sysB->cpu.eventCtx = NULL;
    copy_bats(&s->cpu);
    s_c.sysB->cpu.ibat = s_c.ibat;
    s_c.sysB->cpu.dbat = s_c.dbat;
    cx_store_be32(s->bus.ram + (SENTINEL & 0x01FFFFFFu), 0x48000000u);
    cx_store_be32(s->bus.ram + (HELPER_SENTINEL & 0x01FFFFFFu), 0x48000000u);
    s_c.ee.flag[0] = (s->cpu.msr & CX_MSR_EE) ? 0 : 1;
    if (s->jit && plat->execMem)
    {
        CxJit *a = s->jit, *b;
        if (cx_jit_init_secondary(s_c.sysB, plat->execMem, plat->execSize, plat->flushIcache))
        {
            CX_WARN("[core2] no recompiler for core B: off");
            return -1;
        }
        b = s_c.sysB->jit;
        b->hle = 0;
        b->pollSkip = 0;
        b->rfiNative = 0;
        b->eeHook = 1;
        b->fastMem = plat->noFastMemB ? 0 : a->fastMem;
        b->niFlush = a->niFlush;
        if (!(plat->testB & 2)) b->fpscrNative = a->fpscrNative;
        b->downCount = a->downCount;
        b->clock = NULL;
        if (plat->testB & 1)
        {
            b->leafMax = 0;
            b->leafJoins = 0;
            b->joins = 0;
            b->followJumps = 0;
        }
        if (plat->testB & 4) b->noIdle = 1;
        if (plat->testB & 2)
        {
            b->fpscrNative = 0;
            b->estNative = 0;
            b->fpEnNative = 0;
            b->qScale = 0;
        }
        cx_jit_reset(b);
        g_cxJitLock = compile_lock;
    }
    if (s->jit)
    {
        s->jit->eeHook = 1;
        s->jit->rfiNative = 0;
    }
    cx_lwsync();
    g_cxCore2On = 1;
    if (s->jit) cx_jit_reset(s->jit);
    CX_INFO("[core2] on: %u job functions, wait at %08X, %u calls run by core A, core B %s", cfg->jobCount, cfg->waitPc,
            cfg->unsafeCount, s_c.sysB->jit ? "recompiled" : "interpreted");
    return 0;
}

void cx_core2_end(void)
{
    if (!g_cxCore2On) return;
    s_c.quit = 1;
    cx_sync();
    if (s_c.plat.wake) s_c.plat.wake(s_c.plat.user);
    while (s_c.running) pause_once();
    if (s_c.heldB)
    {
        s_c.heldB = 0;
        lock_release(&s_c.ee, 1);
    }
    g_cxCore2On = 0;
    g_cxJitLock = NULL;
    if (s_c.sysB->jit) cx_jit_free(s_c.sysB);
    if (s_c.sys->jit)
    {
        s_c.sys->jit->eeHook = 0;
        cx_jit_reset(s_c.sys->jit);
    }
    CX_INFO("[core2] off: %llu jobs, %llu waits (%llu spins), sync waits %llu (%llu with interrupts off), io %llu writes %llu reads, %llu calls, lock spins A %llu B %llu, "
            "interrupts held %llu, ahead spins %llu, errors %llu (last exception %03X at %08X)",
            (unsigned long long)g_cxCore2Stats.jobs, (unsigned long long)g_cxCore2Stats.waits,
            (unsigned long long)g_cxCore2Stats.waitSpins, (unsigned long long)g_cxCore2Stats.syncWaits,
            (unsigned long long)g_cxCore2Stats.syncOff, (unsigned long long)g_cxCore2Stats.ioWrites,
            (unsigned long long)g_cxCore2Stats.ioReads, (unsigned long long)g_cxCore2Stats.calls,
            (unsigned long long)g_cxCore2Stats.lockSpinsA, (unsigned long long)g_cxCore2Stats.lockSpinsB,
            (unsigned long long)g_cxCore2Stats.irqHeld, (unsigned long long)g_cxCore2Stats.aheadSpins, (unsigned long long)g_cxCore2Stats.errors, s_c.errVector, s_c.errPc);
}

int cx_core2_config_for(const char *gameId, CxCore2Config *cfg)
{
    static const u32 smsUnsafe[] = {
        0x8034280C, 0x80342874,
        0x80346190, 0x80346258,
        0x80346710, 0x803467EC, 0x80346924,
        0x80346A00, 0x80346AD4,
        0x803483A8, 0x803483E8, 0x803488DC,
        0x8034890C, 0x80348948, 0x80348A68,
        0x80348B4C, 0x80348D08, 0x80348E48,
        0x80348EE8, 0x80349170, 0x803492E0,
        0x803493CC
    };
    u32 k;
    memset(cfg, 0, sizeof(*cfg));
    if (strncmp(gameId, "GMSE01", 6)) return 0;
    cfg->jobPc[0] = 0x80315FC0; cfg->jobLr[0] = 0x80311250;
    cfg->jobPc[1] = 0x803141D8; cfg->jobLr[1] = 0x8031128C;
    cfg->jobPc[2] = 0x80314160; cfg->jobLr[2] = 0x803112A0;
    cfg->jobCount = 3;
    cfg->waitPc = 0x80311220;
    for (k = 0; k < sizeof(smsUnsafe) / sizeof(smsUnsafe[0]); k++) cfg->unsafePc[k] = smsUnsafe[k];
    cfg->unsafeCount = k;
    cfg->rescheduleAddr = 0x8040E808;
    {
        static const u32 smsSync[] = {
            0x8031D518, 0x8031D470,
            0x80316EF4,
            0x8031DA48,
            0x8030D330, 0x8030D314,
            0x803060E8
        };
        for (k = 0; k < sizeof(smsSync) / sizeof(smsSync[0]); k++) cfg->syncPc[k] = smsSync[k];
        cfg->syncCount = k;
        cfg->syncLo[0] = 0x802FFF9C;
        cfg->syncHi[0] = 0x8031E244;
        cfg->syncLo[1] = 0x800129C4;
        cfg->syncHi[1] = 0x8001D7B4;
        cfg->syncLo[2] = 0x802B9D34;
        cfg->syncHi[2] = 0x802BC56C;
        cfg->rangeCount = 3;
        cfg->ownLo = 0x80311170;
        cfg->ownHi = 0x803112D0;
    }
    return 1;
}

int cx_core2_code_ok(CxSystem *s)
{
    const u8 *ram = s->bus.ram;
    return cx_load_be32(ram + 0x00311170) == 0x7C0802A6u && cx_load_be32(ram + 0x0031121C) == 0x4803503Du &&
           cx_load_be32(ram + 0x0031124C) == 0x48004D75u && cx_load_be32(ram + 0x00311288) == 0x48002F51u &&
           cx_load_be32(ram + 0x0031129C) == 0x48002EC5u;
}
