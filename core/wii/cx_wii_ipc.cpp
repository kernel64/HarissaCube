// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_wii.h"
#include "cx_wii_internal.h"

#include <string.h>

#include "../common/cx_log.h"
#include "../hw/cx_hw.h"

CxWiiState g_wii;
char g_cxNandRoot[260] = "nand";

enum
{
    IPC_BROADWAY = 0x40000000u,
    PI_WII_IPC = 0x4000,
    QUEUE = 64,
    TB_100 = 100 * CX_TB_DIVIDER
};

#define CX_EV_WII_IPC CX_EV_CARD_B

static struct
{
    u32 ppcMsg, armMsg;
    int x1, x2, y1, y2, iy1, iy2;
    u32 irqFlags, irqMask;
    u32 gpioOut, gpioDir;
    u32 req[QUEUE], reqHead, reqTail;
    u32 rep[QUEUE];
    u64 repWhen[QUEUE];
    u32 reps;
    u64 irqWhen;
    u32 logged;
} s_ipc;

static int ready(void);

static void schedule(CxSystem *s)
{
    u64 next = s_ipc.irqWhen;
    if (s_ipc.reps && s_ipc.repWhen[0] < next && (s_ipc.repWhen[0] > s->cpu.cycles || ready())) next = s_ipc.repWhen[0];
    if (cx_wii_bt_next() < next) next = cx_wii_bt_next();
    if (next == CX_NEVER) cx_sched_cancel(&s->cpu.sched, CX_EV_WII_IPC);
    else cx_sched_set(&s->cpu.sched, CX_EV_WII_IPC, next < s->cpu.cycles ? s->cpu.cycles : next);
}

static void irq_later(CxSystem *s, u64 delay)
{
    u64 t = s->cpu.cycles + delay;
    if (t < s_ipc.irqWhen) s_ipc.irqWhen = t;
    schedule(s);
}

static void update_interrupts(CxSystem *s)
{
    if ((s_ipc.y1 && s_ipc.iy1) || (s_ipc.y2 && s_ipc.iy2)) s_ipc.irqFlags |= IPC_BROADWAY;
    cx_pi_set_interrupt(s, PI_WII_IPC, (s_ipc.irqFlags & s_ipc.irqMask) != 0);
}

static int ready(void) { return !s_ipc.y1 && !s_ipc.y2 && !(s_ipc.irqFlags & IPC_BROADWAY); }

static u32 s_discAddr[8], s_discN;

static void update_ipc(CxSystem *s)
{
    if (!ready()) return;
    if (s_ipc.reqHead != s_ipc.reqTail)
    {
        u32 addr = s_ipc.req[s_ipc.reqHead++ % QUEUE], delay = 0;
        s32 result;
        s_ipc.x1 = 0;
        s_ipc.y2 = 1;
        irq_later(s, TB_100);
        result = cx_wii_ios_execute(s, addr, &delay);
        if (result != 0x7FFFFFFF) cx_wii_ipc_reply(s, addr, result, delay);
        return;
    }
    if (s_ipc.reps && s_ipc.repWhen[0] <= s->cpu.cycles)
    {
        u32 i;
        s_ipc.armMsg = s_ipc.rep[0];
        for (i = 1; i < s_ipc.reps; i++)
        {
            s_ipc.rep[i - 1] = s_ipc.rep[i];
            s_ipc.repWhen[i - 1] = s_ipc.repWhen[i];
        }
        s_ipc.reps--;
        for (i = 0; i < s_discN; i++)
            if (s_discAddr[i] == s_ipc.armMsg)
            {
                s_discAddr[i] = s_discAddr[--s_discN];
                cx_discstat_end(s);
                break;
            }
        s_ipc.y1 = 1;
        irq_later(s, TB_100);
    }
}

void cx_wii_ipc_disc_read(CxSystem *s, u32 addr, u32 bytes)
{
    if (s_discN >= 8) return;
    s_discAddr[s_discN++] = addr;
    cx_discstat_begin(s, bytes);
}

void cx_wii_ipc_reply(CxSystem *s, u32 addr, s32 result, u32 delay)
{
    u32 cmd = cx_load_be32(cx_ram(s, addr));
    u64 when = s->cpu.cycles + delay;
    u32 i;
    cx_store_be32(cx_ram(s, addr + 4), (u32)result);
    cx_store_be32(cx_ram(s, addr + 8), cmd);
    cx_store_be32(cx_ram(s, addr), 8);
    if (s_ipc.reps >= QUEUE)
    {
        CX_ERROR("[ipc] reply queue full");
        return;
    }
    for (i = s_ipc.reps; i > 0 && s_ipc.repWhen[i - 1] > when; i--)
    {
        s_ipc.rep[i] = s_ipc.rep[i - 1];
        s_ipc.repWhen[i] = s_ipc.repWhen[i - 1];
    }
    s_ipc.rep[i] = addr;
    s_ipc.repWhen[i] = when;
    s_ipc.reps++;
    schedule(s);
}

void cx_wii_ipc_schedule(CxSystem *s) { schedule(s); }

void cx_wii_event(CxSystem *s)
{
    if (cx_wii_bt_next() <= s->cpu.cycles) cx_wii_bt_tick(s);
    if (s->cpu.cycles >= s_ipc.irqWhen)
    {
        s_ipc.irqWhen = CX_NEVER;
        update_interrupts(s);
    }
    update_ipc(s);
    schedule(s);
}

static u32 ctrl_read(void)
{
    return (u32)(s_ipc.iy2 << 5 | s_ipc.iy1 << 4 | s_ipc.x2 << 3 | s_ipc.y1 << 2 | s_ipc.y2 << 1 | s_ipc.x1);
}

static u32 regs_read(void *ctx, u32 addr, int size)
{
    u32 off = addr & 0xFFFF, v = 0;
    (void)ctx;
    switch (off & ~3u)
    {
    case 0x00: v = s_ipc.ppcMsg; break;
    case 0x04: v = ctrl_read(); break;
    case 0x08: v = s_ipc.armMsg; break;
    case 0x30: v = s_ipc.irqFlags; break;
    case 0x34: v = s_ipc.irqMask; break;
    case 0x64: v = 0xFFFFFFFFu; break;
    case 0xC0: case 0xE0: v = s_ipc.gpioOut; break;
    case 0xC4: case 0xE4: v = s_ipc.gpioDir; break;
    case 0xC8: case 0xE8: v = 0x20; break;
    case 0x180: case 0x1CC: case 0x1D0: v = 0; break;
    case 0x194: v = 0xFFFFFFFFu; break;
    case 0x214: v = 0; break;
    default:
        if (s_ipc.logged++ < 64) CX_WARN("[wii] read of %08X (%d bytes): not handled", addr, size);
        break;
    }
    if (size == 4) return v;
    if (size == 2) return (v >> (16 - 8 * (off & 2))) & 0xFFFF;
    return (v >> (24 - 8 * (off & 3))) & 0xFF;
}

static void regs_write(void *ctx, u32 addr, u32 v, int size)
{
    CxSystem *s = (CxSystem *)ctx;
    u32 off = addr & 0xFFFF;
    if (size != 4 && s_ipc.logged++ < 64) CX_WARN("[wii] %d-byte write of %08X to %08X", size, v, addr);
    switch (off & ~3u)
    {
    case 0x00: s_ipc.ppcMsg = v; break;
    case 0x04:
        s_ipc.x1 = v & 1;
        s_ipc.x2 = (v >> 3) & 1;
        if (v & 4) s_ipc.y1 = 0;
        if (v & 2) s_ipc.y2 = 0;
        s_ipc.iy1 = (v >> 4) & 1;
        s_ipc.iy2 = (v >> 5) & 1;
        if (((v & 4) && s_ipc.iy1) || ((v & 2) && s_ipc.iy2)) s_ipc.irqFlags |= IPC_BROADWAY;
        if (s_ipc.x1)
        {
            if (s_ipc.reqTail - s_ipc.reqHead < QUEUE) s_ipc.req[s_ipc.reqTail++ % QUEUE] = s_ipc.ppcMsg;
            else CX_ERROR("[ipc] request queue full");
        }
        update_ipc(s);
        irq_later(s, 0);
        break;
    case 0x30:
        s_ipc.irqFlags &= ~v;
        update_ipc(s);
        irq_later(s, 0);
        break;
    case 0x34:
        s_ipc.irqMask = v;
        update_ipc(s);
        irq_later(s, 0);
        break;
    case 0xC0: case 0xE0: s_ipc.gpioOut = v; break;
    case 0xC4: case 0xE4: s_ipc.gpioDir = v; break;
    case 0x18: case 0x24: case 0x180: case 0x1CC: case 0x1D0: case 0x194: break;
    default:
        if (s_ipc.logged++ < 64) CX_WARN("[wii] write of %08X to %08X: not handled", v, addr);
        break;
    }
}

u32 cx_wii_ipc_parts(CxWiiStatePart *out)
{
    out[0].p = &s_ipc;
    out[0].size = (u32)sizeof(s_ipc);
    out[1].p = &g_wii.partInfo;
    out[1].size = (u32)sizeof(g_wii.partInfo);
    out[2].p = &g_wii.titleId;
    out[2].size = (u32)sizeof(g_wii.titleId);
    out[3].p = &g_wii.iosVersion;
    out[3].size = (u32)sizeof(g_wii.iosVersion);
    out[4].p = &g_wii.partOpen;
    out[4].size = (u32)sizeof(g_wii.partOpen);
    return 5;
}

void cx_wii_ipc_reset(CxSystem *s)
{
    memset(&s_ipc, 0, sizeof(s_ipc));
    s_discN = 0;
    g_cxDiscStat.active = 0;
    s_ipc.irqWhen = CX_NEVER;
    s_ipc.irqMask = IPC_BROADWAY;
    cx_sched_cancel(&s->cpu.sched, CX_EV_WII_IPC);
    cx_wii_ios_reset();
}

void cx_wii_ipc_boot_done(CxSystem *s)
{
    s_ipc.y2 = 1;
    irq_later(s, TB_100);
}

void cx_wii_init(CxSystem *s)
{
    g_cxWiiRegs.read = regs_read;
    g_cxWiiRegs.write = regs_write;
    g_cxWiiRegs.ctx = s;
    cx_wii_ipc_reset(s);
}

int cx_wii_disc_to_ram(CxSystem *s, u64 offset, u32 ramAddr, u32 len)
{
    u32 phys = ramAddr & 0x1FFFFFFFu;
    if (!g_wii.part || phys + len > g_cxRamAlloc || phys + len < phys) return -1;
    if ((phys >= CX_RAM_ALLOC && phys < CX_MEM2_BASE) || (phys < CX_RAM_ALLOC && phys + len > CX_RAM_ALLOC)) return -1;
    cx_bus_code_written(&s->bus, phys, len);
    return cx_disc_read(g_wii.part, offset, s->bus.ram + phys, len);
}

u32 cx_wii_state_parts(CxWiiStatePart *out, u32 max, int version)
{
    CxWiiStatePart p[64];
    u32 n = 0;
    n += cx_wii_ipc_parts(p + n);
    n += cx_wii_ios_parts(p + n);
    n += cx_wii_bt_parts(p + n, version);
    n += cx_ax_wii_parts(p + n);
    if (n > max) n = max;
    memcpy(out, p, n * sizeof(p[0]));
    return n;
}

void cx_wii_state_before_save(void) { cx_wii_ios_before_save(); }
void cx_wii_state_before_load(void) { cx_wii_ios_before_load(); }

void cx_wii_state_after_load(CxSystem *s, int version)
{
    (void)s;
    if (version == 1) cx_wii_bt_from_v1();
    if (version < 3) cx_wii_bt_mp_clear();
    cx_wii_ios_after_load();
}
