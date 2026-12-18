// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_wii.h"
#include "cx_wii_internal.h"

#include <stdio.h>
#include <string.h>

#include "../common/cx_log.h"
#include "../hw/cx_hw.h"
#include "../hw/cx_dvd_model.h"
#include "../system/cx_diag.h"

enum
{
    IPC_OPEN = 1, IPC_CLOSE, IPC_READ, IPC_WRITE, IPC_SEEK, IPC_IOCTL, IPC_IOCTLV,
    IOS_OK = 0, IOS_EACCES = -1, IOS_EINVAL = -4, IOS_ENOENT = -6,
    FS_EINVAL = -101, FS_EEXIST = -105, FS_ENOENT = -106,
    NO_REPLY = 0x7FFFFFFF,
    FDS = 32,
    DEFAULT_DELAY = 4000
    , STUB_DELAY = 48000
};

enum DevKind { DEV_NONE = 0, DEV_FILE, DEV_FS, DEV_ES, DEV_DI, DEV_STM_IMM, DEV_STM_EVENT, DEV_BT, DEV_STUB };

struct Fd
{
    int kind;
    char name[64];
    FILE *f;
    u32 mode;
    long pos;
};

static Fd s_fd[FDS];
static u32 s_logged;
static u32 s_stmHook;
static u32 s_diError;

static u8 *mem(CxSystem *s, u32 a) { return cx_ram(s, a); }
static u32 rd(CxSystem *s, u32 a) { return cx_load_be32(mem(s, a)); }
static void wr(CxSystem *s, u32 a, u32 v) { cx_store_be32(mem(s, a), v); }

static void read_path(CxSystem *s, u32 a, char *out, u32 size)
{
    u32 i;
    for (i = 0; i + 1 < size; i++)
    {
        out[i] = (char)*mem(s, a + i);
        if (!out[i]) break;
    }
    out[i < size ? i : size - 1] = 0;
}

static void note(const char *what, const char *name, u32 req, u32 a, u32 b)
{
    if (s_logged++ < 300) CX_INFO("[ios] %s %s 0x%X (%08X %08X)", what, name, req, a, b);
}

u32 cx_wii_ios_parts(CxWiiStatePart *out)
{
    out[0].p = s_fd;
    out[0].size = (u32)sizeof(s_fd);
    out[1].p = &s_stmHook;
    out[1].size = (u32)sizeof(s_stmHook);
    out[2].p = &s_diError;
    out[2].size = (u32)sizeof(s_diError);
    return 3;
}

void cx_wii_ios_before_save(void)
{
    int i;
    for (i = 0; i < FDS; i++)
        if (s_fd[i].f)
        {
            fflush(s_fd[i].f);
        }
}

void cx_wii_ios_before_load(void)
{
    int i;
    for (i = 0; i < FDS; i++)
        if (s_fd[i].f)
        {
            fclose(s_fd[i].f);
            s_fd[i].f = NULL;
        }
}

void cx_wii_ios_after_load(void)
{
    int i;
    for (i = 0; i < FDS; i++)
    {
        Fd *d = &s_fd[i];
        d->f = NULL;
        if (d->kind == DEV_FILE)
        {
            char host[300];
            if (!cx_wii_nand_host(d->name, host, sizeof(host))) d->f = fopen(host, (d->mode & 2) ? "r+b" : "rb");
            if (d->f) setvbuf(d->f, NULL, _IONBF, 0);
            else CX_WARN("[ios] state load: %s cannot be opened again", d->name);
        }
    }
}

void cx_wii_ios_reset(void)
{
    int i;
    cx_wii_bt_reset();
    for (i = 0; i < FDS; i++)
    {
        if (s_fd[i].f) fclose(s_fd[i].f);
        memset(&s_fd[i], 0, sizeof(s_fd[i]));
    }
    s_logged = 0;
    s_stmHook = 0;
    g_wii.partOpen = 0;
}

static int dev_kind(const char *p)
{
    static const char *stubs[] = { "/dev/usb/oh1", "/dev/net/kd/request", "/dev/net/kd/time", "/dev/net/ncd/manage",
                                   "/dev/net/ip/top", "/dev/net/wd/command", "/dev/sha", "/dev/aes", "/dev/usb/kbd",
                                   "/dev/usb/hid", "/dev/usb/ven", "/dev/usb/oh0", "/dev/sdio/slot0", "/dev/sdio/slot1", "/dev/wl0",
                                   "/dev/usb/oh1/57e/305", "/dev/net/ssl", "/dev/listen", "/dev/dolphin", NULL };
    int i;
    if (!strcmp(p, "/dev/fs")) return DEV_FS;
    if (!strcmp(p, "/dev/es")) return DEV_ES;
    if (!strcmp(p, "/dev/di")) return DEV_DI;
    if (!strcmp(p, "/dev/stm/immediate")) return DEV_STM_IMM;
    if (!strcmp(p, "/dev/stm/eventhook")) return DEV_STM_EVENT;
    if (!strcmp(p, "/dev/usb/oh1/57e/305")) return DEV_BT;
    for (i = 0; stubs[i]; i++)
        if (!strcmp(p, stubs[i])) return DEV_STUB;
    return DEV_NONE;
}

static s32 do_open(CxSystem *s, u32 addr)
{
    char path[64];
    u32 mode = rd(s, addr + 0x10);
    int fd, kind;
    read_path(s, rd(s, addr + 0x0C), path, sizeof(path));
    for (fd = 0; fd < FDS && s_fd[fd].kind; fd++) {}
    if (fd == FDS) return -5;
    kind = path[0] == '/' && strncmp(path, "/dev/", 5) ? DEV_FILE : dev_kind(path);
    if (kind == DEV_NONE)
    {
        note("open (unknown device)", path, mode, 0, 0);
        {
            u32 sp = s->cpu.gpr[1], k;
            char buf[200];
            int len = _snprintf(buf, sizeof(buf), "lr %08X:", s->cpu.lr);
            for (k = 0; k < 10 && (sp & 0xFE000000u) == 0x80000000u && len < (int)sizeof(buf) - 10; k++)
            {
                len += _snprintf(buf + len, sizeof(buf) - len, " %08X", rd(s, sp + 4));
                sp = rd(s, sp);
            }
            buf[sizeof(buf) - 1] = 0;
            if (s_logged < 300) CX_INFO("[ios]   called from %s", buf);
        }
        return IOS_ENOENT;
    }
    if (kind == DEV_FILE)
    {
        char host[300];
        FILE *f;
        if (cx_wii_nand_host(path, host, sizeof(host))) return FS_ENOENT;
        f = fopen(host, (mode & 2) ? "r+b" : "rb");
        if (!f)
        {
            note("open (no such file)", path, mode, 0, 0);
            return FS_ENOENT;
        }
        setvbuf(f, NULL, _IONBF, 0);
        s_fd[fd].f = f;
        s_fd[fd].pos = 0;
    }
    s_fd[fd].kind = kind;
    s_fd[fd].mode = mode;
    strncpy(s_fd[fd].name, path, sizeof(s_fd[fd].name) - 1);
    if (s_logged++ < 300) CX_INFO("[ios] open %s (mode %u) -> fd %d", path, mode, fd);
    return fd;
}

static s32 fs_ioctl(CxSystem *s, u32 req, u32 in, u32 inSize, u32 out, u32 outSize)
{
    char path[64], host[300];
    FILE *f;
    (void)inSize;
    switch (req)
    {
    case 2:
        if (outSize >= 0x1C)
        {
            memset(mem(s, out), 0, 0x1C);
            wr(s, out, 0x4000);
            wr(s, out + 4, 0x5DEC);
            wr(s, out + 0x10, 0x146B);
        }
        return IOS_OK;
    case 3:
        read_path(s, in + 6, path, sizeof(path));
        if (cx_wii_nand_host(path, host, sizeof(host))) return IOS_EINVAL;
        strcat(host, "/x");
        cx_wii_nand_mkdirs(host);
        return IOS_OK;
    case 5:
        return IOS_OK;
    case 6:
        read_path(s, in, path, sizeof(path));
        if (cx_wii_nand_host(path, host, sizeof(host))) return FS_ENOENT;
        if (cx_wii_nand_kind(host) == CX_NAND_NONE)
        {
            note("fs GetAttr (none)", path, req, 0, 0);
            return FS_ENOENT;
        }
        if (outSize >= 0x4C)
        {
            memset(mem(s, out), 0, 0x4C);
            wr(s, out, 0x1000);
            strncpy((char *)mem(s, out + 6), path, 63);
            mem(s, out)[0x46] = 3;
            mem(s, out)[0x47] = 3;
            mem(s, out)[0x48] = 3;
        }
        return IOS_OK;
    case 7:
        read_path(s, in, path, sizeof(path));
        if (cx_wii_nand_host(path, host, sizeof(host))) return FS_EINVAL;
        if (cx_wii_nand_kind(host) == CX_NAND_NONE) return FS_ENOENT;
        return cx_wii_nand_remove(host) ? IOS_EACCES : IOS_OK;
    case 8:
    {
        char p2[64], h2[300];
        read_path(s, in, path, sizeof(path));
        read_path(s, in + 0x40, p2, sizeof(p2));
        if (cx_wii_nand_host(path, host, sizeof(host)) || cx_wii_nand_host(p2, h2, sizeof(h2))) return IOS_EINVAL;
        cx_wii_nand_mkdirs(h2);
        remove(h2);
        return rename(host, h2) ? FS_ENOENT : IOS_OK;
    }
    case 9:
        read_path(s, in + 6, path, sizeof(path));
        if (cx_wii_nand_host(path, host, sizeof(host))) return IOS_EINVAL;
        f = fopen(host, "rb");
        if (f)
        {
            fclose(f);
            return FS_EEXIST;
        }
        cx_wii_nand_mkdirs(host);
        f = fopen(host, "wb");
        if (!f) return IOS_EACCES;
        fclose(f);
        return IOS_OK;
    case 0x0B:
        return IOS_EINVAL;
    case 0x0D:
        return IOS_OK;
    }
    note("fs ioctl (not handled)", "/dev/fs", req, in, out);
    return IOS_OK;
}

struct ListCtx
{
    CxSystem *s;
    u32 max, out, outSize, used, n;
};

static void list_name(void *ctx, const char *name, int isDir, u32 size)
{
    ListCtx *l = (ListCtx *)ctx;
    u32 len = (u32)strlen(name);
    (void)isDir;
    (void)size;
    if (l->n >= l->max || len > 12 || l->used + len + 1 > l->outSize) return;
    memcpy(mem(l->s, l->out + l->used), name, len + 1);
    l->used += len + 1;
    l->n++;
}

struct UsageCtx
{
    const char *host;
    u32 clusters, inodes;
};

static void usage_entry(void *ctx, const char *name, int isDir, u32 size)
{
    UsageCtx *u = (UsageCtx *)ctx;
    u->inodes++;
    if (!isDir)
    {
        u->clusters += (size + 0x3FFF) / 0x4000;
        return;
    }
    {
        char sep = strchr(u->host, '\\') ? '\\' : '/', p[300];
        UsageCtx sub;
        _snprintf(p, sizeof(p), "%s%c%s", u->host, sep, name);
        p[sizeof(p) - 1] = 0;
        sub.host = p;
        sub.clusters = sub.inodes = 0;
        cx_wii_nand_list(p, usage_entry, &sub);
        u->clusters += sub.clusters;
        u->inodes += sub.inodes;
    }
}

static s32 fs_ioctlv(CxSystem *s, u32 req, u32 nIn, u32 nIo, u32 vec)
{
    char path[64];
    (void)nIo;
    switch (req)
    {
    case 4:
        read_path(s, rd(s, vec), path, sizeof(path));
    {
        char host[300];
        ListCtx lc;
        int k;
        note("fs ReadDirectory", path, nIn, 0, 0);
        if (cx_wii_nand_host(path, host, sizeof(host))) return FS_EINVAL;
        k = cx_wii_nand_kind(host);
        if (k == CX_NAND_NONE) return FS_ENOENT;
        if (k != CX_NAND_DIR) return FS_EINVAL;
        memset(&lc, 0, sizeof(lc));
        lc.s = s;
        if (nIn == 1)
        {
            wr(s, rd(s, vec + 8), cx_wii_nand_list(host, NULL, NULL));
            return IOS_OK;
        }
        lc.max = rd(s, rd(s, vec + 8));
        lc.out = rd(s, vec + 16);
        lc.outSize = rd(s, vec + 20);
        cx_wii_nand_list(host, list_name, &lc);
        wr(s, rd(s, vec + 24), lc.n);
        return IOS_OK;
    }
    case 0x0C:
    {
        char host[300];
        read_path(s, rd(s, vec), path, sizeof(path));
        note("fs GetUsage", path, nIn, 0, 0);
        UsageCtx uc;
        int k;
        if (cx_wii_nand_host(path, host, sizeof(host))) return FS_EINVAL;
        k = cx_wii_nand_kind(host);
        if (k == CX_NAND_NONE) return FS_ENOENT;
        if (k != CX_NAND_DIR) return FS_EINVAL;
        uc.clusters = 0;
        uc.inodes = 1;
        uc.host = host;
        cx_wii_nand_list(host, usage_entry, &uc);
        wr(s, rd(s, vec + 8), uc.clusters);
        wr(s, rd(s, vec + 16), uc.inodes);
        return IOS_OK;
    }
    }
    note("fs ioctlv (not handled)", "/dev/fs", req, nIn, nIo);
    return IOS_OK;
}

static s32 kd_ioctl(CxSystem *s, int time, u32 req, u32 in, u32 out, u32 outSize)
{
    static u32 rtc;
    (void)in;
    if (outSize >= 4) wr(s, out, 0);
    if (time)
    {
        if (req == 0x17 && in) rtc = rd(s, in);
        if ((req == 0x14 || req == 0x18) && outSize >= 12)
        {
            u32 t = (u32)(s->cpu.cycles / g_cxCpuHz) + (req == 0x14 ? rtc : 0);
            wr(s, out + 4, 0);
            wr(s, out + 8, t);
        }
        return IOS_OK;
    }
    switch (req)
    {
    case 0x06:
    case 0x10:
        if (outSize >= 8) wr(s, out + 4, 0);
        break;
    case 0x0F:
        if (outSize >= 16)
        {
            char host[300];
            u8 cfg[0x18];
            FILE *f;
            memset(cfg, 0, sizeof(cfg));
            if (!cx_wii_nand_host("/shared2/wc24/nwc24msg.cfg", host, sizeof(host)) && (f = fopen(host, "rb")) != NULL)
            {
                if (fread(cfg, 1, sizeof(cfg), f) != sizeof(cfg)) memset(cfg, 0, sizeof(cfg));
                fclose(f);
            }
            memcpy(mem(s, out + 4), cfg + 8, 8);
            memcpy(mem(s, out + 12), cfg + 0x14, 4);
        }
        break;
    default: break;
    }
    return IOS_OK;
}

static u8 s_tikView[0xD8];
static int s_tikOk;

static u8 s_tmdView[0x60 + 16 * 128];
static u32 s_tmdViewSize;

void cx_wii_es_set_tmd(const u8 *tmd, u32 size)
{
    u32 n, i;
    s_tmdViewSize = 0;
    if (size < 0x1E4) return;
    n = cx_load_be16(tmd + 0x1DE);
    if (n > 128 || 0x1E4 + n * 0x24 > size) return;
    memcpy(s_tmdView, tmd + 0x180, 0x58);
    memcpy(s_tmdView + 0x58, tmd + 0x1DC, 4);
    for (i = 0; i < n; i++) memcpy(s_tmdView + 0x5C + i * 16, tmd + 0x1E4 + i * 0x24, 16);
    s_tmdViewSize = 0x5C + n * 16;
}

void cx_wii_es_set_ticket(const u8 *tik)
{
    memset(s_tikView, 0, sizeof(s_tikView));
    s_tikView[3] = tik[0x1BC];
    memcpy(s_tikView + 4, tik + 0x1D0, 0x2A4 - 0x1D0);
    s_tikOk = 1;
}

static s32 es_ioctlv(CxSystem *s, u32 req, u32 nIn, u32 nIo, u32 vec)
{
    u32 o0 = rd(s, vec + nIn * 8);
    switch (req)
    {
    case 0x20:
        wr(s, o0, (u32)(g_wii.titleId >> 32));
        wr(s, o0 + 4, (u32)g_wii.titleId);
        return IOS_OK;
    case 0x1D:
    case 0x31:
    {
        char p[64];
        u32 hi = rd(s, rd(s, vec)), lo = rd(s, rd(s, vec) + 4);
        _snprintf(p, sizeof(p), "/title/%08x/%08x/data", hi, lo);
        p[sizeof(p) - 1] = 0;
        memcpy(mem(s, o0), p, strlen(p) + 1);
        return IOS_OK;
    }
    case 0x16:
        if (nIo > 1) wr(s, rd(s, vec + (nIn + 1) * 8), 0);
        return IOS_OK;
    case 0x0E:
        wr(s, o0, 0);
        return IOS_OK;
    case 0x12:
    case 0x13:
    {
        u32 in0 = rd(s, vec);
        u64 t = ((u64)rd(s, in0) << 32) | rd(s, in0 + 4);
        u32 n = t == g_wii.titleId && s_tikOk ? 1 : 0;
        if (req == 0x12) { wr(s, o0, n); return IOS_OK; }
        o0 = rd(s, vec + nIn * 8);
        if (n && rd(s, rd(s, vec + 8)) >= 1) memcpy(mem(s, o0), s_tikView, sizeof(s_tikView));
        return IOS_OK;
    }
    case 0x14:
    case 0x15:
    case 0x19:
    case 0x1A:
    {
        int own = req >= 0x19;
        if (!own)
        {
            u32 in0 = rd(s, vec);
            own = (((u64)rd(s, in0) << 32) | rd(s, in0 + 4)) == g_wii.titleId;
        }
        if (!own || !s_tmdViewSize) return -106;
        if (req == 0x14 || req == 0x19) { wr(s, o0, s_tmdViewSize); return IOS_OK; }
        if (rd(s, rd(s, vec + 8)) < s_tmdViewSize) return -1017;
        memcpy(mem(s, o0), s_tmdView, s_tmdViewSize);
        return IOS_OK;
    }
    case 0x1B:
        if (!s_tikOk) return -1017;
        memcpy(mem(s, o0), s_tikView, sizeof(s_tikView));
        return IOS_OK;
    }
    note("es ioctlv (not handled)", "/dev/es", req, nIn, nIo);
    return IOS_OK;
}

int g_cxWiiDiTiming = 1;
static u32 s_diDelay, s_diBytes;

static void di_time(CxSystem *s, u64 pos, u32 len)
{
    u64 d;
    if (!g_cxWiiDiTiming) return;
    if (g_cxDiscSpeed)
        d = cx_dvd_model_read(s->cpu.cycles, cx_hz(), pos, len, 1, g_wii.partInfo.dataOffset);
    else
        d = (u64)g_cxCpuHz / 2000 + (u64)len * g_cxCpuHz / 8000000;
    s_diDelay = d > 0x7FFFFFFF ? 0x7FFFFFFF : (u32)d;
    s_diBytes = len;
}

static s32 di_read(CxSystem *s, u32 in, u32 out, u32 outSize, int raw)
{
    u32 len = rd(s, in + 4), p32 = rd(s, in + 8), end = p32 + (len >> 2);
    u64 pos = (u64)p32 << 2;
    if (len > outSize) return 0x80;
    if (raw)
    {
        if (p32 <= 0x14000 && end <= 0x14000)
        {
            if (cx_disc_read(g_wii.disc, pos, mem(s, out), len)) return 0x20;
        }
        else if ((p32 >= 0x460A0000u && end <= 0x460A0008u) || (p32 >= 0x7ED40000u && end <= 0x7ED40008u))
        {
            if (pos + len > cx_disc_size(g_wii.disc) || cx_disc_read(g_wii.disc, pos, mem(s, out), len))
            {
                s_diError = 0x00052100;
                return 2;
            }
        }
        else
        {
            CX_WARN("[ios] di UnencryptedRead at %llX (%u bytes): outside the allowed ranges", (unsigned long long)pos, len);
            return 0x20;
        }
        if (g_cxIosLog) CX_INFO("[ios] di UnencryptedRead %llX, %u bytes", (unsigned long long)pos, len);
    }
    else
    {
        if (!g_wii.partOpen || cx_disc_read(g_wii.part, pos, mem(s, out), len)) return 0x20;
        di_time(s, pos, len);
        if (g_cxIosLog) CX_INFO("[ios] di Read %llX, %u bytes to %08X", (unsigned long long)pos, len, out);
    }
    cx_bus_code_written(&s->bus, out & g_cxRamMask, len);
    return 1;
}

static s32 di_ioctl(CxSystem *s, u32 req, u32 in, u32 inSize, u32 out, u32 outSize)
{
    (void)inSize;
    if (req == 0xE0)
    {
        if (outSize >= 4) wr(s, out, s_diError);
        s_diError = 0;
        return 1;
    }
    s_diError = 0;
    switch (req)
    {
    case 0x12:
        if (outSize >= 0x20)
        {
            memset(mem(s, out), 0, 0x20);
            wr(s, out, 0x00000002);
            wr(s, out + 4, 0x20060526);
            wr(s, out + 8, 0x41000000);
        }
        return 1;
    case 0x70:
        if (outSize < 0x20 || cx_disc_read(g_wii.disc, 0, mem(s, out), 0x20)) return 0x20;
        return 1;
    case 0x71: return di_read(s, in, out, outSize, 0);
    case 0x8D: return di_read(s, in, out, outSize, 1);
    case 0x7A: case 0x88: case 0x95: case 0x96:
        if (outSize >= 4) wr(s, out, req == 0x88 ? 0x2 : 0);
        return 1;
    case 0x8C:
        g_wii.partOpen = 0;
        return 1;
    case 0x79: case 0x7E: case 0x7F: case 0x85: case 0x86: case 0x87: case 0x89: case 0x8A: case 0xAB: case 0xD2:
        return 1;
    case 0xDA:
        if (outSize < 0x40) return 0x80;
        memset(mem(s, out), 0, 0x40);
        *mem(s, out + 0x33) = 1;
        return 1;
    case 0xA4:
        s_diError = 0x00052000;
        return 2;
    case 0x83:
        if (outSize >= 4) wr(s, out, 0);
        return 1;
    }
    note("di ioctl (not handled)", "/dev/di", req, in, out);
    return 1;
}

static s32 di_ioctlv(CxSystem *s, u32 req, u32 nIn, u32 nIo, u32 vec)
{
    if (req == 0x8B && nIn == 3 && nIo == 2)
    {
        u32 cmd = rd(s, vec), tmd = rd(s, vec + 24), tmdSize = rd(s, vec + 28), err = rd(s, vec + 32);
        u64 off = (u64)rd(s, cmd + 4) << 2;
        u32 n = g_wii.partInfo.tmdSize < tmdSize ? g_wii.partInfo.tmdSize : tmdSize;
        if (off != g_wii.partInfo.offset)
        {
            CX_WARN("[ios] di OpenPartition at %llX: not the game partition (%llX)", (unsigned long long)off,
                    (unsigned long long)g_wii.partInfo.offset);
            return 0x20;
        }
        if (cx_disc_read(g_wii.disc, g_wii.partInfo.tmdOffset, mem(s, tmd), n)) return 0x20;
        wr(s, err, 0);
        g_wii.partOpen = 1;
        CX_INFO("[ios] di OpenPartition %llX: TMD %u bytes", (unsigned long long)off, n);
        return 1;
    }
    note("di ioctlv (not handled)", "/dev/di", req, nIn, nIo);
    return 1;
}

static s32 file_rw(CxSystem *s, Fd *d, u32 buf, u32 size, int write)
{
    size_t n;
    if (!d->f) return IOS_EINVAL;
    if (fseek(d->f, d->pos, SEEK_SET)) return -101;
    if (write)
    {
        if (!(d->mode & 2)) return -102;
        n = fwrite(mem(s, buf), 1, size, d->f);
        fflush(d->f);
    }
    else
    {
        n = fread(mem(s, buf), 1, size, d->f);
        cx_bus_code_written(&s->bus, buf & g_cxRamMask, (u32)n);
    }
    d->pos += (long)n;
    return (s32)n;
}

static long file_size(FILE *f)
{
    long end;
    if (fseek(f, 0, SEEK_END)) return 0;
    end = ftell(f);
    return end < 0 ? 0 : end;
}

int g_cxIosLog;

static s32 execute(CxSystem *s, u32 addr, u32 *delay);

s32 cx_wii_ios_execute(CxSystem *s, u32 addr, u32 *delay)
{
    u32 cmd = rd(s, addr), fdn = rd(s, addr + 8), req = rd(s, addr + 0x0C);
    char name[64];
    s32 r;
    name[0] = 0;
    if (fdn < FDS) strcpy(name, s_fd[fdn].name);
    r = execute(s, addr, delay);
    if (g_cxIosLog)
    {
        if (cmd == IPC_OPEN) CX_INFO("[ios] #%u open -> %d", cmd, r);
        else CX_INFO("[ios] cmd %u fd %u %s req 0x%X -> %d", cmd, fdn, name, cmd >= IPC_IOCTL ? req : 0, r);
    }
    return r;
}

static s32 execute(CxSystem *s, u32 addr, u32 *delay)
{
    u32 cmd = rd(s, addr), fdn = rd(s, addr + 8);
    Fd *d = fdn < FDS ? &s_fd[fdn] : NULL;
    *delay = DEFAULT_DELAY;
    if (cmd == IPC_OPEN) return do_open(s, addr);
    if (!d || !d->kind)
    {
        note("request on a closed fd", "", cmd, fdn, 0);
        return IOS_EINVAL;
    }
    switch (cmd)
    {
    case IPC_CLOSE:
        if (d->f) fclose(d->f);
        memset(d, 0, sizeof(*d));
        return IOS_OK;
    case IPC_READ:
        if (d->kind == DEV_FILE) return file_rw(s, d, rd(s, addr + 0x0C), rd(s, addr + 0x10), 0);
        note("read", d->name, rd(s, addr + 0x10), 0, 0);
        return IOS_OK;
    case IPC_WRITE:
        if (d->kind == DEV_FILE) return file_rw(s, d, rd(s, addr + 0x0C), rd(s, addr + 0x10), 1);
        note("write", d->name, rd(s, addr + 0x10), 0, 0);
        return (s32)rd(s, addr + 0x10);
    case IPC_SEEK:
        if (d->kind == DEV_FILE && d->f)
        {
            u32 off = rd(s, addr + 0x0C), whence = rd(s, addr + 0x10);
            long size = file_size(d->f), base = whence == 1 ? d->pos : whence == 2 ? size : 0, np;
            if (whence > 2) return -101;
            np = base + (long)(s32)off;
            if (np < 0 || np > size) return -101;
            d->pos = np;
            return (s32)np;
        }
        return IOS_EINVAL;
    case IPC_IOCTL:
    {
        u32 req = rd(s, addr + 0x0C), in = rd(s, addr + 0x10), inSize = rd(s, addr + 0x14);
        u32 out = rd(s, addr + 0x18), outSize = rd(s, addr + 0x1C);
        switch (d->kind)
        {
        case DEV_FS: return fs_ioctl(s, req, in, inSize, out, outSize);
        case DEV_DI:
        {
            s32 r;
            s_diDelay = 0;
            r = di_ioctl(s, req, in, inSize, out, outSize);
            if (s_diDelay)
            {
                *delay = s_diDelay;
                cx_wii_ipc_disc_read(s, addr, s_diBytes);
            }
            return r;
        }
        case DEV_FILE:
            if (req == 0x0B && d->f && outSize >= 8)
            {
                long end = file_size(d->f), pos = d->pos;
                wr(s, out, (u32)end);
                wr(s, out + 4, (u32)pos);
                return IOS_OK;
            }
            break;
        case DEV_STM_EVENT:
            if (req == 0x1000)
            {
                s_stmHook = addr;
                return NO_REPLY;
            }
            break;
        case DEV_STM_IMM:
            if (req == 0x2001 || req == 0x2003)
                cx_diag_halt(s, req == 0x2001 ? "STM hot reset" : "STM power off");
            return IOS_OK;
        default: break;
        }
        note("ioctl", d->name, req, in, out);
        if (!strncmp(d->name, "/dev/net/kd/", 12)) return kd_ioctl(s, d->name[12] == 't', req, in, out, outSize);
        if (!strcmp(d->name, "/dev/usb/kbd") && req == 0) return NO_REPLY;
        if (d->kind == DEV_STUB) *delay = STUB_DELAY;
        return IOS_OK;
    }
    case IPC_IOCTLV:
    {
        u32 req = rd(s, addr + 0x0C), nIn = rd(s, addr + 0x10), nIo = rd(s, addr + 0x14), vec = rd(s, addr + 0x18);
        switch (d->kind)
        {
        case DEV_FS: return fs_ioctlv(s, req, nIn, nIo, vec);
        case DEV_ES: return es_ioctlv(s, req, nIn, nIo, vec);
        case DEV_DI: return di_ioctlv(s, req, nIn, nIo, vec);
        case DEV_BT: return cx_wii_bt_ioctlv(s, addr, req, nIn, nIo, vec);
        default: break;
        }
        note("ioctlv", d->name, req, nIn, nIo);
        return IOS_OK;
    }
    }
    note("unknown command", d->name, cmd, 0, 0);
    return IOS_EINVAL;
}
