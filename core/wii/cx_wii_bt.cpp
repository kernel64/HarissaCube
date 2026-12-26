// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_wii.h"
#include "cx_wii_internal.h"

#include <math.h>
#include <string.h>

#include "../common/cx_crc32.h"
#include "../common/cx_log.h"
#include "../hw/cx_hw.h"
#include "../hw/cx_padmap.h"
#include "cx_wii_crypt_tables.h"

enum
{
    EV_MAX = 64,
    EV_SIZE = 260,
    ACL_MAX = 96,
    ACL_SIZE = 64,
    PEND_MAX = 16,
    BT_DELAY = 20000,
    REMOTES = 4,
    HANDLE0 = 0x100,
    NO_REPLY_RESULT = 0x7FFFFFFF,
    EEPROM_SIZE = 0x4000
};

enum { CH_CTL = 0, CH_INT, CH_OTHER, CHANNELS };

struct Channel
{
    u16 psm, ours, host;
    u8 open;
    u8 sentReq;
    u8 ourCfgSent, ourCfgDone, hostCfgDone;
};

struct Remote
{
    int state;
    int authPending;
    Channel ch[CHANNELS];
    u8 mode, continuous;
    u8 leds, rumble;
    u8 irClock, irLogic;
    u8 spkOn, spkMute;
    u8 ext;
    u8 spkLogged;
    u8 keyDirty;
    u8 ft[8], sb[8];
    u8 lastReport[24];
    u32 lastLen;
    u32 shake, nshake;
    s32 adpcmPred, adpcmStep;
    float ptrX, ptrY;
    u8 extReg[256];
    u8 irReg[256];
    u8 spkReg[256];
    u8 eeprom[EEPROM_SIZE];
    int ready;
};

static u8 s_ev[EV_MAX][EV_SIZE];
static u32 s_evLen[EV_MAX];
static u32 s_evHead, s_evCount;
static u8 s_acl[ACL_MAX][ACL_SIZE];
static u32 s_aclLen[ACL_MAX];
static u32 s_aclHead, s_aclCount;
static u32 s_intr[PEND_MAX], s_intrCount;
static u32 s_bulk[PEND_MAX], s_bulkCount;
static u32 s_logged, s_modeLogged;
static u8 s_moreTold[4];
static u8 s_scan;
static u8 s_ident = 1;
static u32 s_fields;
static u64 s_tickNext = CX_NEVER, s_fieldAt;
static u32 s_tickPeriod, s_tickSub;
int g_cxWiiBtReports = 3;
static Remote s_rm[REMOTES];

static int more_reports(int n)
{
    const Remote *r = &s_rm[n];
    if (g_cxWiiMplus) return 1;
    if (!(g_cxWiiBtReports & 2)) return 0;
    return (g_cxWiiBtReports & 4) || ((r->mode == 0x33 || r->mode == 0x36 || r->mode == 0x37) && r->irClock && r->irLogic);
}

static CX_INLINE int reports_a_field(int n) { return !s_tickPeriod || !more_reports(n) ? 1 : (g_cxWiiBtReports & 8) ? 2 : 3; }

struct RemoteV1
{
    int state;
    int authPending;
    Channel ch[CHANNELS];
    u8 mode, continuous;
    u8 leds, ir, speaker;
    u8 rumble;
    u8 lastReport[24];
    u32 lastLen;
    u32 shake;
    u8 eeprom[EEPROM_SIZE];
    int ready;
};
static RemoteV1 s_rmV1[REMOTES];

enum { SPK_RING = 8192 };
static s16 s_spk[REMOTES][SPK_RING];
static u32 s_spkWr[REMOTES], s_spkRd[REMOTES];
static u32 s_spkRate[REMOTES];
static u32 s_spkVol[REMOTES];
static u32 s_spkPhase[REMOTES];

int g_cxWiimoteSideways = 1;
int g_cxWiiMplus;
int g_cxWiiGyroMap;
int g_cxWiiShake = 1;

struct ShakeMotion
{
    float pos, vel, acc;
};
static ShakeMotion s_shakeMo[REMOTES][2];

static double shake_stop(double v, double a, double j)
{
    double flip = v < 0 ? -1.0 : 1.0, v0 = v * flip, a0 = a * flip;
    double t0 = a0 / j, d0 = a0 * a0 * a0 / (3 * j * j) + a0 * v0 / j;
    double v1 = v0 + a0 * fabs(t0) - (t0 < 0 ? -1.0 : 1.0) * j * t0 * t0 / 2;
    double d1 = (v1 < 0 ? -1.0 : 1.0) * pow(fabs(v1), 1.5) / sqrt(j);
    return (d0 + d1) * flip;
}

static void shake_step(ShakeMotion *m, int held, float dt)
{
    const float half = 0.05f, quarter = 1.0f / 6.0f / 4.0f;
    float target = held ? half : 0.0f, apos = (float)fabs(m->pos), reach, jerk, offset, so, j, dp;
    if (target != 0 && (m->vel < 0 || m->pos / target > 0.5f)) target = -target;
    reach = apos > (float)fabs(target) ? apos : (float)fabs(target);
    if (reach == 0)
    {
        m->vel = m->acc = 0;
        return;
    }
    jerk = reach / (quarter * quarter * quarter);
    offset = target - m->pos;
    so = offset - (float)shake_stop(m->vel, m->acc, jerk);
    j = so > 0 ? jerk : so < 0 ? -jerk : 0;
    m->acc += j * dt;
    m->vel += m->acc * dt + j * dt * dt / 2;
    dp = m->vel * dt + m->acc * dt * dt / 2 + j * dt * dt * dt / 6;
    if (offset == 0 ? dp != 0 : dp / offset > 1.0f)
    {
        m->acc = m->vel = 0;
        m->pos = target;
    }
    else
        m->pos += dp;
}

static void shake_run(int n, u32 buttons, float dt)
{
    int steps = (int)(dt / 0.005f) + 1, i;
    for (i = 0; i < steps; i++)
    {
        shake_step(&s_shakeMo[n][0], (buttons >> CX_WII_SHAKE) & 1, dt / (float)steps);
        shake_step(&s_shakeMo[n][1], (buttons >> CX_WII_NSHAKE) & 1, dt / (float)steps);
    }
}

static u8 shake_byte(const ShakeMotion *m, int rest, int oneG)
{
    int v = rest + (int)floor(m->acc / 9.80665f * (float)oneG + 0.5f);
    return (u8)(v < 0 ? 0 : v > 255 ? 255 : v);
}

void cx_wii_shake_test(const u8 *held, u8 *acc, u32 n)
{
    ShakeMotion m;
    u32 i;
    int k;
    memset(&m, 0, sizeof(m));
    for (i = 0; i < n; i++)
    {
        for (k = 0; k < 4; k++) shake_step(&m, held[i] != 0, 1.0f / 240.0f);
        acc[i * 3] = acc[i * 3 + 1] = shake_byte(&m, 0x80, 0x1A);
        acc[i * 3 + 2] = shake_byte(&m, 0x9A, 0x1A);
    }
}

struct TiltMotion
{
    float ang[2], vel[2];
};
static TiltMotion s_tiltMo[REMOTES];
int g_cxWiiTiltDeg = 60;
int g_cxWiiTiltPad[4];

static void tilt_step(TiltMotion *m, const float *target, float dt)
{
    const float maxAcc = 7.0f * 7.0f * 6.2831853f;
    int i;
    for (i = 0; i < 2; i++)
    {
        float v = m->vel[i], stop = v * v / (2 * (v < 0 ? -maxAcc : maxAcc));
        float offset = target[i] - m->ang[i], so = offset - stop;
        float a = so > 0 ? maxAcc : so < 0 ? -maxAcc : 0, change;
        m->vel[i] += a * dt;
        change = m->vel[i] * dt + a * dt * dt / 2;
        if (fabsf(offset) < 0.0001f || change / offset > 1.0f)
        {
            m->vel[i] = (target[i] - m->ang[i]) / dt;
            m->ang[i] = target[i];
            if (fabsf(offset) < 0.0001f) m->vel[i] = 0;
        }
        else
            m->ang[i] += change;
    }
}

static void tilt_run(TiltMotion *m, int tx, int ty, float dt)
{
    float maxRad = (float)g_cxWiiTiltDeg * 0.0174532925f, t[2], fx = tx / 32767.0f, fy = ty / 32767.0f;
    int steps = (int)(dt / 0.005f) + 1, i;
    if (fx > 1) fx = 1;
    if (fx < -1) fx = -1;
    if (fy > 1) fy = 1;
    if (fy < -1) fy = -1;
    t[0] = fy * maxRad;
    t[1] = -fx * maxRad;
    for (i = 0; i < steps; i++) tilt_step(m, t, dt / (float)steps);
}

static int tilt_level(const TiltMotion *m)
{
    return m->ang[0] == 0 && m->ang[1] == 0 && m->vel[0] == 0 && m->vel[1] == 0;
}

static void tilt_gravity(const TiltMotion *m, int side, float *g)
{
    float p = m->ang[0], r = -m->ang[1];
    float x = sinf(r) * cosf(p), y = sinf(p), z = cosf(r) * cosf(p);
    if (side)
    {
        g[0] = y;
        g[1] = -x;
    }
    else
    {
        g[0] = x;
        g[1] = y;
    }
    g[2] = z;
}

static u32 accel10(float gs)
{
    int v = 0x200 + (int)floor(gs * 0x68 + 0.5f);
    return (u32)(v < 0 ? 0 : v > 1023 ? 1023 : v);
}

static void tilt_accel(const TiltMotion *m, const ShakeMotion *sh, int side, u32 *out)
{
    float g[3], sa = sh ? sh->acc / 9.80665f : 0.0f;
    int i;
    tilt_gravity(m, side, g);
    for (i = 0; i < 3; i++) out[i] = accel10(g[i] + sa);
}

void cx_wii_tilt_test(int sideways, const s16 *tx, const s16 *ty, u16 *acc, u32 n)
{
    TiltMotion m;
    u32 i, v[3];
    memset(&m, 0, sizeof(m));
    for (i = 0; i < n; i++)
    {
        tilt_run(&m, tx[i], ty[i], 1.0f / 60.0f);
        tilt_accel(&m, NULL, sideways, v);
        acc[i * 3] = (u16)v[0];
        acc[i * 3 + 1] = (u16)v[1];
        acc[i * 3 + 2] = (u16)v[2];
    }
}

struct MotionPlus
{
    u8 on;
    u8 timer;
    u8 pin;
    u8 pad;
    u8 reg[256];
};
static MotionPlus s_mp[REMOTES];
int g_cxWiiPtrWide = 110;

static float s_ptrVel[REMOTES][2];

static u8 s_extWait[REMOTES];

enum { MP_ACTIVATING = 0x00, MP_PREP_X = 0x02, MP_X_READY = 0x0E, MP_PREP_Y = 0x14, MP_Y_READY = 0x1A };

static const u8 s_mpX[64] = {
    0x00, 0x00, 0x44, 0x38, 0xB2, 0xC9, 0xBA, 0x61, 0xE2, 0x50, 0x9E, 0x53, 0x06, 0xBE, 0xA5, 0x35,
    0x0A, 0x81, 0xF0, 0x53, 0x7E, 0x70, 0x27, 0x62, 0xC5, 0xDF, 0xBE, 0x52, 0x13, 0x22, 0x72, 0xA3,
    0x28, 0x25, 0x1B, 0x7C, 0xB5, 0x48, 0xE4, 0xD5, 0x37, 0x45, 0x98, 0xC4, 0x5A, 0x16, 0x4F, 0x3D,
    0xDC, 0x81, 0x6A, 0x93, 0xD1, 0x24, 0xD8, 0x52, 0xB3, 0xD6, 0x1A, 0x39, 0x3A, 0x12, 0x00, 0x00,
};
static const u8 s_mpY0[64] = {
    0x00, 0x2E, 0x54, 0x27, 0x4E, 0x4F, 0x44, 0x4E, 0x45, 0x54, 0x4E, 0x49, 0x4E, 0x20, 0x54, 0x41,
    0x48, 0x57, 0x20, 0x53, 0x45, 0x4F, 0x44, 0x20, 0x4E, 0x49, 0x48, 0x50, 0x4C, 0x4F, 0x44, 0x00,
};
static const u8 s_mpY1[64] = {
    0xAA, 0x4B, 0xBA, 0xFD, 0xE9, 0xFE, 0xFF, 0x8A, 0x91, 0x0F, 0xA1, 0xEC, 0x60, 0xC6, 0x5C, 0xF8,
    0x46, 0x59, 0xE9, 0xA0, 0xC2, 0x73, 0xBD, 0x7F, 0xCF, 0x7C, 0xD6, 0x39, 0x32, 0x70, 0x45, 0x00,
    0x99, 0x4F, 0x87, 0xE0, 0x22, 0xFC, 0xCE, 0xF8, 0x8A, 0xBB, 0x87, 0x34, 0xD5, 0xC8, 0x08, 0x69,
    0xE1, 0xA9, 0x27, 0x2F, 0xEF, 0x81, 0xDE, 0x66, 0xAC, 0x33, 0x68, 0x1D, 0x58, 0xC3, 0x44, 0x2E,
};

static u32 rd(CxSystem *s, u32 a) { return cx_load_be32(cx_ram(s, a)); }

static void le16(u8 *p, u32 v)
{
    p[0] = (u8)v;
    p[1] = (u8)(v >> 8);
}

static u32 ld16(const u8 *p) { return p[0] | (p[1] << 8); }

static void bdaddr(u8 *p, int n)
{
    static const u8 base[6] = { 0x11, 0x02, 0x19, 0x79, 0x00, 0x00 };
    memcpy(p, base, 6);
    p[5] = (u8)n;
}

static int remote_of(const u8 *bd)
{
    u8 b[6];
    int i;
    for (i = 0; i < REMOTES; i++)
    {
        bdaddr(b, i);
        if (!memcmp(b, bd, 6)) return i;
    }
    return -1;
}

static int remote_of_handle(u32 h)
{
    h &= 0xFFF;
    return h >= HANDLE0 && h < HANDLE0 + REMOTES ? (int)(h - HANDLE0) : -1;
}

static void init_eeprom(Remote *r)
{
    static const u8 head[] = {
        0xA1, 0xAA, 0x8B, 0x99, 0xAE, 0x9E, 0x78, 0x30, 0xA7, 0x00, 0x00,
        0xA1, 0xAA, 0x8B, 0x99, 0xAE, 0x9E, 0x78, 0x30, 0xA7, 0x00, 0x00,
        0x80, 0x80, 0x80, 0x00, 0x9A, 0x9A, 0x9A, 0x00, 0x00, 0xA3,
        0x80, 0x80, 0x80, 0x00, 0x9A, 0x9A, 0x9A, 0x00, 0x00, 0xA3 };
    memset(r->eeprom, 0, sizeof(r->eeprom));
    memcpy(r->eeprom, head, sizeof(head));
}

u32 cx_wii_bt_parts(CxWiiStatePart *out, int version)
{
    u32 n = 0;
#define BT_PART(x) out[n].p = &(x), out[n].size = (u32)sizeof(x), n++
    BT_PART(s_ev);
    BT_PART(s_evLen);
    BT_PART(s_evHead);
    BT_PART(s_evCount);
    BT_PART(s_acl);
    BT_PART(s_aclLen);
    BT_PART(s_aclHead);
    BT_PART(s_aclCount);
    BT_PART(s_intr);
    BT_PART(s_intrCount);
    BT_PART(s_bulk);
    BT_PART(s_bulkCount);
    BT_PART(s_scan);
    BT_PART(s_ident);
    BT_PART(s_fields);
    if (version == 1) BT_PART(s_rmV1);
    else BT_PART(s_rm);
    if (version >= 3) BT_PART(s_mp);
#undef BT_PART
    return n;
}

void cx_wii_bt_from_v1(void)
{
    int i;
    for (i = 0; i < REMOTES; i++)
    {
        Remote *r = &s_rm[i];
        const RemoteV1 *o = &s_rmV1[i];
        memset(r, 0, sizeof(*r));
        r->state = o->state;
        r->authPending = o->authPending;
        memcpy(r->ch, o->ch, sizeof(r->ch));
        r->mode = o->mode;
        r->continuous = o->continuous;
        r->leds = o->leds;
        r->rumble = o->rumble;
        r->irClock = r->irLogic = o->ir;
        r->spkOn = o->speaker;
        r->ext = CX_WII_EXT_NONE;
        memcpy(r->lastReport, o->lastReport, sizeof(r->lastReport));
        r->lastLen = o->lastLen;
        r->shake = o->shake;
        r->adpcmStep = 127;
        memcpy(r->eeprom, o->eeprom, sizeof(r->eeprom));
        r->ready = o->ready;
        s_spkWr[i] = s_spkRd[i] = 0;
    }
}

void cx_wii_bt_mp_clear(void)
{
    memset(s_mp, 0, sizeof(s_mp));
    memset(s_ptrVel, 0, sizeof(s_ptrVel));
    memset(s_extWait, 0, sizeof(s_extWait));
}

void cx_wii_bt_reset(void)
{
    int i;
    memset(s_mp, 0, sizeof(s_mp));
    memset(s_ptrVel, 0, sizeof(s_ptrVel));
    memset(s_extWait, 0, sizeof(s_extWait));
    s_evHead = s_evCount = 0;
    s_aclHead = s_aclCount = 0;
    s_intrCount = s_bulkCount = 0;
    s_logged = s_modeLogged = 0;
    memset(s_moreTold, 0, sizeof(s_moreTold));
    s_scan = 0;
    s_fields = 0;
    s_tickNext = CX_NEVER;
    s_fieldAt = 0;
    s_tickPeriod = 0;
    memset(s_rm, 0, sizeof(s_rm));
    memset(s_shakeMo, 0, sizeof(s_shakeMo));
    memset(s_tiltMo, 0, sizeof(s_tiltMo));
    for (i = 0; i < REMOTES; i++)
    {
        s_rm[i].mode = 0x30;
        s_rm[i].adpcmStep = 127;
        init_eeprom(&s_rm[i]);
        s_spkWr[i] = s_spkRd[i] = 0;
    }
}

static u8 *push_event(u8 code, u32 paramLen)
{
    u8 *e;
    u32 k;
    if (s_evCount >= EV_MAX || paramLen + 2 > EV_SIZE)
    {
        if (s_logged++ < 200)
        {
            u32 i;
            CX_WARN("[bt] event queue full (%u pending event reads, %u ACL queued, %u ACL reads)", s_intrCount, s_aclCount, s_bulkCount);
            for (i = 0; i < 8 && i < s_evCount; i++) CX_INFO("[bt]   queued event %02X", s_ev[(s_evHead + i) % EV_MAX][0]);
        }
        return NULL;
    }
    k = (s_evHead + s_evCount) % EV_MAX;
    e = s_ev[k];
    s_evLen[k] = paramLen + 2;
    s_evCount++;
    memset(e, 0, EV_SIZE);
    e[0] = code;
    e[1] = (u8)paramLen;
    return e + 2;
}

static u8 *complete(u16 opcode, u32 dataLen)
{
    u8 *p = push_event(0x0E, 4 + dataLen);
    if (!p) return NULL;
    p[0] = 1;
    le16(p + 1, opcode);
    p[3] = 0;
    return p + 4;
}

static void status(u16 opcode)
{
    u8 *p = push_event(0x0F, 4);
    if (!p) return;
    p[0] = 0;
    p[1] = 1;
    le16(p + 2, opcode);
}

static u8 *link_event(u8 code, u32 len, int n)
{
    u8 *p = push_event(code, len);
    if (!p) return NULL;
    p[0] = 0;
    le16(p + 1, HANDLE0 + n);
    return p + 3;
}

static void channels_reset(Remote *r, int n)
{
    memset(r->ch, 0, sizeof(r->ch));
    r->ch[CH_CTL].psm = 0x11;
    r->ch[CH_CTL].ours = (u16)(0x40 + n * 4);
    r->ch[CH_INT].psm = 0x13;
    r->ch[CH_INT].ours = (u16)(0x41 + n * 4);
    r->ready = 0;
}

static void hci_command(const u8 *c, u32 len)
{
    u16 op;
    u8 *p;
    int n, i;
    if (len < 3) return;
    op = (u16)(c[0] | (c[1] << 8));
    c += 3;
    if (s_logged++ < 200 && g_cxIosLog) CX_INFO("[bt] HCI command %04X (%u bytes)", op, c[-1]);
    switch (op)
    {
    case 0x0401:
        status(op);
        p = push_event(0x01, 1);
        if (p) p[0] = 0;
        return;
    case 0x0402:
        complete(op, 0);
        return;
    case 0x0406:
        status(op);
        n = remote_of_handle(ld16(c));
        if (n >= 0)
        {
            p = link_event(0x05, 4, n);
            if (p) p[0] = c[2];
            s_rm[n].state = 0;
            channels_reset(&s_rm[n], n);
        }
        return;
    case 0x0409:
        status(op);
        n = remote_of(c);
        if (n < 0) return;
        if (c[6] == 0)
        {
            p = push_event(0x12, 8);
            if (p) { p[0] = 0; memcpy(p + 1, c, 6); p[7] = 0; }
        }
        p = push_event(0x03, 11);
        if (p)
        {
            p[0] = 0;
            le16(p + 1, HANDLE0 + n);
            memcpy(p + 3, c, 6);
            p[9] = 1;
            p[10] = 0;
        }
        s_rm[n].state = 2;
        channels_reset(&s_rm[n], n);
        CX_INFO("[bt] Wii Remote %d connected", n + 1);
        return;
    case 0x040A:
        status(op);
        n = remote_of(c);
        if (n >= 0)
        {
            p = push_event(0x03, 11);
            if (p) { p[0] = c[6] ? c[6] : 0x0F; memcpy(p + 3, c, 6); p[9] = 1; }
            s_rm[n].state = 0;
            CX_INFO("[bt] the host refused Wii Remote %d", n + 1);
        }
        return;
    case 0x040B:
    case 0x040C:
    case 0x040D:
    case 0x040E:
        p = complete(op, 6);
        if (p) memcpy(p, c, 6);
        n = remote_of(c);
        if (n >= 0 && s_rm[n].authPending)
        {
            s_rm[n].authPending = 0;
            link_event(0x06, 3, n);
        }
        return;
    case 0x040F:
        status(op);
        n = remote_of_handle(ld16(c));
        if (n >= 0)
        {
            p = link_event(0x1D, 5, n);
            if (p) le16(p, ld16(c + 2));
        }
        return;
    case 0x0411:
        status(op);
        n = remote_of_handle(ld16(c));
        if (n >= 0)
        {
            s_rm[n].authPending = 1;
            p = push_event(0x17, 6);
            if (p) bdaddr(p, n);
        }
        return;
    case 0x0413:
        status(op);
        n = remote_of_handle(ld16(c));
        if (n >= 0)
        {
            p = link_event(0x08, 4, n);
            if (p) p[0] = c[2];
        }
        return;
    case 0x0419:
        status(op);
        p = push_event(0x07, 255);
        if (p)
        {
            p[0] = 0;
            memcpy(p + 1, c, 6);
            strcpy((char *)p + 7, "Nintendo RVL-CNT-01");
        }
        return;
    case 0x041B:
        status(op);
        n = remote_of_handle(ld16(c));
        if (n >= 0)
        {
            static const u8 f[8] = { 0xBC, 0x02, 0x04, 0x38, 0x08, 0x00, 0x00, 0x00 };
            p = link_event(0x0B, 11, n);
            if (p) memcpy(p, f, 8);
        }
        return;
    case 0x041D:
        status(op);
        n = remote_of_handle(ld16(c));
        if (n >= 0)
        {
            p = link_event(0x0C, 8, n);
            if (p) { p[0] = 2; le16(p + 1, 0x000F); le16(p + 3, 0x0229); }
        }
        return;
    case 0x041F:
        status(op);
        n = remote_of_handle(ld16(c));
        if (n >= 0)
        {
            p = link_event(0x1C, 5, n);
            if (p) le16(p, 0x3818);
        }
        return;
    case 0x0803:
        status(op);
        n = remote_of_handle(ld16(c));
        if (n >= 0)
        {
            p = link_event(0x14, 6, n);
            if (p) { p[0] = 2; le16(p + 1, ld16(c + 2)); }
        }
        return;
    case 0x080D:
    case 0x0C37:
        p = complete(op, 2);
        if (p) le16(p, ld16(c));
        return;
    case 0x0C1A:
        s_scan = c[0];
        complete(op, 0);
        return;
    case 0x0C0D:
        p = push_event(0x15, 1 + REMOTES * 22);
        if (p)
        {
            p[0] = REMOTES;
            for (i = 0; i < REMOTES; i++)
            {
                bdaddr(p + 1 + i * 22, i);
                memset(p + 7 + i * 22, 0xA0 + i, 16);
            }
        }
        p = complete(op, 4);
        if (p) { le16(p, 255); le16(p + 2, REMOTES); }
        return;
    case 0x0C11:
        p = complete(op, 1);
        if (p) p[0] = c[0];
        return;
    case 0x0C12:
        p = complete(op, 2);
        return;
    case 0x1001:
        p = complete(op, 8);
        if (p) { p[0] = 2; le16(p + 1, 0); p[3] = 2; le16(p + 4, 0x000F); le16(p + 6, 0x430E); }
        return;
    case 0x1003:
        p = complete(op, 8);
        if (p) { p[0] = 0xFF; p[1] = 0xFF; p[2] = 0x8D; p[3] = 0xFE; p[4] = 0x9B; p[5] = 0xF9; p[6] = 0x00; p[7] = 0x80; }
        return;
    case 0x1005:
        p = complete(op, 7);
        if (p) { le16(p, 339); p[2] = 64; le16(p + 3, 10); le16(p + 5, 0); }
        return;
    case 0x1009:
        p = complete(op, 6);
        if (p) { p[0] = 0x11; p[1] = 0x22; p[2] = 0x33; p[3] = 0x09; p[4] = 0x1E; p[5] = 0x00; }
        return;
    case 0x0C14:
        complete(op, 248);
        return;
    case 0x0C25:
    case 0x0C38:
        complete(op, 2);
        return;
    default:
        complete(op, 0);
        return;
    }
}

static u8 *push_acl(int n, u16 cid, u32 len)
{
    u8 *a;
    u32 k;
    if (s_aclCount >= ACL_MAX || len + 8 > ACL_SIZE)
    {
        if (s_logged++ < 200) CX_WARN("[bt] ACL queue full");
        return NULL;
    }
    k = (s_aclHead + s_aclCount) % ACL_MAX;
    a = s_acl[k];
    if (g_cxIosLog && s_logged++ < 400) CX_INFO("[bt] ACL to host: cid %X, %u bytes", cid, len);
    s_aclLen[k] = len + 8;
    s_aclCount++;
    memset(a, 0, ACL_SIZE);
    le16(a, (HANDLE0 + n) | 0x2000);
    le16(a + 2, len + 4);
    le16(a + 4, len);
    le16(a + 6, cid);
    return a + 8;
}

static u8 *signal(int n, u8 code, u8 ident, u32 len)
{
    u8 *p = push_acl(n, 1, 4 + len);
    if (!p) return NULL;
    p[0] = code;
    p[1] = ident;
    le16(p + 2, len);
    return p + 4;
}

static Channel *chan_ours(Remote *r, u16 cid)
{
    int i;
    for (i = 0; i < CHANNELS; i++)
        if (r->ch[i].psm && r->ch[i].ours == cid) return &r->ch[i];
    return NULL;
}

static void send_config(int n, Channel *c)
{
    u8 *p = signal(n, 0x04, s_ident++, 8);
    if (!p) return;
    le16(p, c->host);
    le16(p + 2, 0);
    p[4] = 1;
    p[5] = 2;
    le16(p + 6, 185);
    c->ourCfgSent = 1;
}

static void check_ready(int n)
{
    Remote *r = &s_rm[n];
    Channel *a = &r->ch[CH_CTL], *b = &r->ch[CH_INT];
    if (!r->ready && a->ourCfgDone && a->hostCfgDone && b->ourCfgDone && b->hostCfgDone)
    {
        r->ready = 1;
        CX_INFO("[bt] Wii Remote %d ready", n + 1);
    }
}

static void l2cap_signal(int n, const u8 *d, u32 len)
{
    Remote *r = &s_rm[n];
    Channel *c;
    u8 *p;
    while (len >= 4)
    {
        u8 code = d[0], ident = d[1];
        u32 l = ld16(d + 2);
        const u8 *q = d + 4;
        if (l + 4 > len) break;
        switch (code)
        {
        case 0x02:
        {
            u16 psm = (u16)ld16(q), scid = (u16)ld16(q + 2);
            c = psm == 0x11 ? &r->ch[CH_CTL] : psm == 0x13 ? &r->ch[CH_INT] : &r->ch[CH_OTHER];
            if (c == &r->ch[CH_OTHER])
            {
                memset(c, 0, sizeof(*c));
                c->psm = psm;
                c->ours = (u16)(0x60 + n);
            }
            c->host = scid;
            c->open = 1;
            c->sentReq = 1;
            p = signal(n, 0x03, ident, 8);
            if (p) { le16(p, c->ours); le16(p + 2, scid); le16(p + 4, 0); le16(p + 6, 0); }
            if (g_cxIosLog) CX_INFO("[bt] remote %d: the host opens PSM %X", n + 1, psm);
            break;
        }
        case 0x03:
            c = chan_ours(r, (u16)ld16(q + 2));
            if (c && ld16(q + 4) == 0)
            {
                c->host = (u16)ld16(q);
                c->open = 1;
            }
            else if (c && ld16(q + 4) != 1)
                CX_WARN("[bt] remote %d: PSM %X refused (%u)", n + 1, c->psm, ld16(q + 4));
            break;
        case 0x04:
            c = chan_ours(r, (u16)ld16(q));
            p = signal(n, 0x05, ident, 6 + (l > 4 ? l - 4 : 0));
            if (p)
            {
                le16(p, c ? c->host : 0);
                le16(p + 2, 0);
                le16(p + 4, 0);
                if (l > 4) memcpy(p + 6, q + 4, l - 4);
            }
            if (c) c->hostCfgDone = 1;
            break;
        case 0x05:
            c = chan_ours(r, (u16)ld16(q));
            if (c) c->ourCfgDone = 1;
            break;
        case 0x06:
            c = chan_ours(r, (u16)ld16(q));
            p = signal(n, 0x07, ident, 4);
            if (p) { le16(p, ld16(q)); le16(p + 2, ld16(q + 2)); }
            if (c)
            {
                u16 psm = c->psm, ours = c->ours;
                memset(c, 0, sizeof(*c));
                c->psm = psm == 0x11 || psm == 0x13 ? psm : 0;
                c->ours = ours;
                c->sentReq = 1;
                r->ready = 0;
            }
            break;
        case 0x0A:
            p = signal(n, 0x0B, ident, 4);
            if (p) { le16(p, ld16(q)); le16(p + 2, 1); }
            break;
        default:
            break;
        }
        d += 4 + l;
        len -= 4 + l;
    }
    check_ready(n);
}

CxWiiInput g_cxWiiIn[4];
int g_cxWiiPtrAbs[4];
int g_cxWiiExt[4];

static const CxWiiInput *wii_in(CxSystem *s, int n)
{
    static CxWiiInput g;
    const CxPadState *pd = &s->pads[n];
    u16 gc = pd->buttons;
    u32 r = 0;
    int nunchuk = g_cxWiiExt[n] == CX_WII_EXT_NUNCHUK;
    if (g_cxWiiIn[n].valid) return &g_cxWiiIn[n];
    if ((gc & 0x0001) || (!nunchuk && pd->stickX < 0x50)) r |= 1u << CX_WII_LEFT;
    if ((gc & 0x0002) || (!nunchuk && pd->stickX > 0xB0)) r |= 1u << CX_WII_RIGHT;
    if ((gc & 0x0004) || (!nunchuk && pd->stickY < 0x50)) r |= 1u << CX_WII_DOWN;
    if ((gc & 0x0008) || (!nunchuk && pd->stickY > 0xB0)) r |= 1u << CX_WII_UP;
    if (g_cxWiimoteSideways && g_cxWiiExt[n] == CX_WII_EXT_NONE)
    {
        if (gc & 0x0100) r |= 1u << CX_WII_2;
        if (gc & (0x0200 | 0x0400)) r |= 1u << CX_WII_1;
        if (gc & 0x0800) r |= 1u << CX_WII_A;
    }
    else
    {
        if (gc & 0x0100) r |= 1u << CX_WII_A;
        if (gc & 0x0200) r |= 1u << CX_WII_B;
        if (gc & 0x0400) r |= 1u << CX_WII_1;
        if (gc & 0x0800) r |= 1u << CX_WII_2;
    }
    if (gc & 0x1000) r |= 1u << CX_WII_PLUS;
    if (gc & 0x0010) r |= 1u << (nunchuk ? CX_WII_NZ : CX_WII_MINUS);
    if (gc & 0x0040) r |= 1u << (nunchuk ? CX_WII_NC : CX_WII_HOME);
    if (gc & 0x0020) r |= 1u << CX_WII_SHAKE;
    if (gc & 0x8000) r |= 1u << CX_WII_HOME;
    memset(&g, 0, sizeof(g));
    g.buttons = r;
    g.ext = g_cxWiiExt[n];
    g.nx = g.ny = g.lx = g.ly = g.rx = g.ry = 128;
    if (nunchuk)
    {
        g.nx = pd->stickX;
        g.ny = pd->stickY;
    }
    g.px = (s16)((pd->cX - 128) * 256);
    g.py = (s16)((pd->cY - 128) * 256);
    g.ptrAbs = (u8)(g_cxWiiPtrAbs[n] != 0);
    if (g_cxWiiTiltPad[n] && g.ext != CX_WII_EXT_CLASSIC)
    {
        int tx = (pd->cX - 128) * 258, ty = (pd->cY - 128) * 258;
        g.tx = (s16)(tx > 32767 ? 32767 : tx < -32767 ? -32767 : tx);
        g.ty = (s16)(ty > 32767 ? 32767 : ty < -32767 ? -32767 : ty);
    }
    return &g;
}

static int sideways(const Remote *r) { return g_cxWiimoteSideways && r->ext == CX_WII_EXT_NONE; }

static void buttons_now(CxSystem *s, int n, u8 *b)
{
    u32 l = wii_in(s, n)->buttons;
#define WB(x) (l & (1u << (x)))
    b[0] = b[1] = 0;
    if (sideways(&s_rm[n]))
    {
        if (WB(CX_WII_LEFT)) b[0] |= 0x08;
        if (WB(CX_WII_RIGHT)) b[0] |= 0x04;
        if (WB(CX_WII_UP)) b[0] |= 0x02;
        if (WB(CX_WII_DOWN)) b[0] |= 0x01;
    }
    else
    {
        if (WB(CX_WII_LEFT)) b[0] |= 0x01;
        if (WB(CX_WII_RIGHT)) b[0] |= 0x02;
        if (WB(CX_WII_DOWN)) b[0] |= 0x04;
        if (WB(CX_WII_UP)) b[0] |= 0x08;
    }
    if (WB(CX_WII_PLUS)) b[0] |= 0x10;
    if (WB(CX_WII_2)) b[1] |= 0x01;
    if (WB(CX_WII_1)) b[1] |= 0x02;
    if (WB(CX_WII_B)) b[1] |= 0x04;
    if (WB(CX_WII_A)) b[1] |= 0x08;
    if (WB(CX_WII_MINUS)) b[1] |= 0x10;
    if (WB(CX_WII_HOME)) b[1] |= 0x80;
#undef WB
}

static u8 *input(int n, u8 id, u32 len)
{
    Remote *r = &s_rm[n];
    u8 *p;
    if (!r->ready) return NULL;
    p = push_acl(n, r->ch[CH_INT].host, 2 + len);
    if (!p) return NULL;
    p[0] = 0xA1;
    p[1] = id;
    return p + 2;
}

static int ext_pin(const Remote *r, int n);

static void send_status(CxSystem *s, int n)
{
    Remote *r = &s_rm[n];
    u8 *p = input(n, 0x20, 6);
    if (!p) return;
    buttons_now(s, n, p);
    p[2] = (u8)((r->leds << 4) | (r->irClock || r->irLogic ? 8 : 0) | (r->spkOn ? 4 : 0) | (ext_pin(r, n) ? 2 : 0));
    s_mp[n].pin = (u8)ext_pin(r, n);
    p[5] = 0xC0;
}

static void send_ack(CxSystem *s, int n, u8 report, u8 err)
{
    u8 *p = input(n, 0x22, 4);
    if (!p) return;
    buttons_now(s, n, p);
    p[2] = report;
    p[3] = err;
}

static u8 rotr8(u8 v, u8 n)
{
    n &= 7;
    return n ? (u8)((v >> n) | (v << (8 - n))) : v;
}

static void crypt_tables(Remote *r, const u8 *ra, const u8 *k, const u8 *a, const u8 *b)
{
    r->ft[0] = a[k[4]] ^ b[ra[3]], r->ft[1] = a[k[2]] ^ b[ra[5]], r->ft[2] = a[k[5]] ^ b[ra[7]], r->ft[3] = a[k[0]] ^ b[ra[2]];
    r->ft[4] = a[k[1]] ^ b[ra[4]], r->ft[5] = a[k[3]] ^ b[ra[9]], r->ft[6] = a[ra[0]] ^ b[ra[6]], r->ft[7] = a[ra[1]] ^ b[ra[8]];
    r->sb[0] = a[k[0]] ^ b[ra[1]], r->sb[1] = a[k[5]] ^ b[ra[4]], r->sb[2] = a[k[3]] ^ b[ra[0]], r->sb[3] = a[k[2]] ^ b[ra[9]];
    r->sb[4] = a[k[4]] ^ b[ra[7]], r->sb[5] = a[k[1]] ^ b[ra[8]], r->sb[6] = a[ra[3]] ^ b[ra[5]], r->sb[7] = a[ra[2]] ^ b[ra[6]];
}

static void crypt_key(Remote *r)
{
    static const u8 ans[7][6] = {
        { 0xA8, 0x77, 0xA6, 0xE0, 0xF7, 0x43 }, { 0x5A, 0x35, 0x85, 0xE2, 0x72, 0x97 }, { 0x8F, 0xB7, 0x1A, 0x62, 0x87, 0x38 },
        { 0x0D, 0x67, 0xC7, 0xBE, 0x4F, 0x3E }, { 0x20, 0x76, 0x37, 0x8F, 0x68, 0xB7 }, { 0xA9, 0x26, 0x3F, 0x2B, 0x10, 0xE3 },
        { 0x30, 0x7E, 0x90, 0x0E, 0x85, 0x0A },
    };
    const u8 *e = r->extReg + 0x40;
    u8 ra[10], k[6], t[10], g[6];
    int i, idx;
    for (i = 0; i < 10; i++) ra[i] = e[9 - i];
    for (i = 0; i < 6; i++) k[i] = e[15 - i];
    for (i = 0; i < 10; i++) t[i] = s_keygenSbox[ra[i]];
    for (idx = 0; idx < 7; idx++)
    {
        const u8 *n = ans[idx];
        g[0] = (u8)((u8)(rotr8(n[0] ^ t[5], t[2]) - t[9]) ^ t[4]);
        g[1] = (u8)((u8)(rotr8(n[1] ^ t[1], t[0]) - t[5]) ^ t[7]);
        g[2] = (u8)((u8)(rotr8(n[2] ^ t[6], t[8]) - t[2]) ^ t[0]);
        g[3] = (u8)((u8)(rotr8(n[3] ^ t[4], t[7]) - t[3]) ^ t[2]);
        g[4] = (u8)((u8)(rotr8(n[4] ^ t[1], t[6]) - t[3]) ^ t[4]);
        g[5] = (u8)((u8)(rotr8(n[5] ^ t[7], t[8]) - t[5]) ^ t[9]);
        if (!memcmp(g, k, 6))
        {
            crypt_tables(r, ra, k, s_sboxes[idx], s_sboxes[idx + 1]);
            return;
        }
    }
    crypt_tables(r, ra, k, s_fallbackA, s_fallbackB);
    for (i = 0; i < 8; i++)
    {
        r->ft[i] ^= 0x17;
        r->sb[i] ^= 0x17;
    }
}

static void ext_out(Remote *r, u8 *d, u32 a, u32 n)
{
    u32 i;
    if (r->extReg[0xF0] != 0xAA) return;
    if (r->keyDirty)
    {
        crypt_key(r);
        r->keyDirty = 0;
    }
    for (i = 0; i < n; i++, a++) d[i] = (u8)((u8)(d[i] - r->ft[a % 8]) ^ r->sb[a % 8]);
}

static void ext_checksum(u8 *cal)
{
    u8 sum = 0x55;
    int i;
    for (i = 0; i < 14; i++) sum = (u8)(sum + cal[i]);
    cal[14] = sum;
    cal[15] = (u8)(sum + 0x55);
}

static void ext_reset(Remote *r)
{
    static const u8 nunchuk[6] = { 0x00, 0x00, 0xA4, 0x20, 0x00, 0x00 }, classic[6] = { 0x00, 0x00, 0xA4, 0x20, 0x01, 0x01 };
    u8 *c = r->extReg + 0x20;
    memset(r->extReg, 0, sizeof(r->extReg));
    r->keyDirty = 1;
    if (r->ext == CX_WII_EXT_NUNCHUK)
    {
        static const u8 cal[14] = { 0x80, 0x80, 0x80, 0, 0xB3, 0xB3, 0xB3, 0, 0xE0, 0x20, 0x80, 0xE0, 0x20, 0x80 };
        memcpy(r->extReg + 0xFA, nunchuk, 6);
        memcpy(c, cal, 14);
    }
    else if (r->ext == CX_WII_EXT_CLASSIC)
    {
        static const u8 cal[14] = { 0xE1, 0x1F, 0x80, 0xE1, 0x1F, 0x80, 0xE1, 0x1F, 0x80, 0xE1, 0x1F, 0x80, 0, 0 };
        memcpy(r->extReg + 0xFA, classic, 6);
        memcpy(c, cal, 14);
    }
    ext_checksum(c);
}

static void ext_update(Remote *r, const CxWiiInput *in)
{
    u8 *d = r->extReg;
    u32 b = in->buttons;
    if (r->ext == CX_WII_EXT_NUNCHUK)
    {
        u8 az = 0xB3, ax = 0x80, ay = 0x80, bt = 0x03;
        if (g_cxWiiShake)
        {
            const ShakeMotion *m = &s_shakeMo[r - s_rm][1];
            ax = ay = shake_byte(m, 0x80, 0x33);
            az = shake_byte(m, 0xB3, 0x33);
        }
        else if (b & (1u << CX_WII_NSHAKE))
        {
            r->nshake++;
            ax = (r->nshake & 2) ? 0x30 : 0xD0;
            az = (r->nshake & 2) ? 0xFF : 0x40;
        }
        if (b & (1u << CX_WII_NZ)) bt &= ~1;
        if (b & (1u << CX_WII_NC)) bt &= ~2;
        d[0] = in->nx;
        d[1] = in->ny;
        d[2] = ax;
        d[3] = ay;
        d[4] = az;
        d[5] = bt;
    }
    else if (r->ext == CX_WII_EXT_CLASSIC)
    {
        static const struct { int slot; u16 bit; } map[] = {
            { CX_WII_CC_RIGHT, 0x0080 }, { CX_WII_CC_DOWN, 0x0040 }, { CX_WII_CC_L, 0x0020 }, { CX_WII_CC_MINUS, 0x0010 },
            { CX_WII_CC_HOME, 0x0008 }, { CX_WII_CC_PLUS, 0x0004 }, { CX_WII_CC_R, 0x0002 }, { CX_WII_CC_ZL, 0x8000 },
            { CX_WII_CC_B, 0x4000 }, { CX_WII_CC_Y, 0x2000 }, { CX_WII_CC_A, 0x1000 }, { CX_WII_CC_X, 0x0800 },
            { CX_WII_CC_ZR, 0x0400 }, { CX_WII_CC_LEFT, 0x0200 }, { CX_WII_CC_UP, 0x0100 },
        };
        u16 pressed = 0;
        u32 lx = in->lx >> 2, ly = in->ly >> 2, rx = in->rx >> 3, ry = in->ry >> 3, lt = in->lt >> 3, rt = in->rt >> 3;
        int i;
        for (i = 0; i < (int)(sizeof(map) / sizeof(map[0])); i++)
            if (b & (1u << map[i].slot)) pressed |= map[i].bit;
        if (b & (1u << CX_WII_CC_L)) lt = 31;
        if (b & (1u << CX_WII_CC_R)) rt = 31;
        d[0] = (u8)((lx & 0x3F) | ((rx >> 3) & 3) << 6);
        d[1] = (u8)((ly & 0x3F) | ((rx >> 1) & 3) << 6);
        d[2] = (u8)((ry & 0x1F) | ((lt >> 3) & 3) << 5 | (rx & 1) << 7);
        d[3] = (u8)((rt & 0x1F) | (lt & 7) << 5);
        d[4] = (u8)~pressed;
        d[5] = (u8)(~pressed >> 8);
    }
}

enum { MP_INACTIVE = 0, MP_ON_WAY, MP_OFF_WAY, MP_ACTIVE };
enum { MP_SWITCH_FIELDS = 2, MP_PREP_X_FIELDS = 30, MP_PREP_Y0_FIELDS = 2, MP_PREP_Y1_FIELDS = 30 };

static int mp_status(const MotionPlus *m)
{
    if (m->reg[0xFC] == (0x52 << 1)) return m->reg[0xF7] == MP_ACTIVATING ? MP_ON_WAY : MP_ACTIVE;
    return m->timer ? MP_OFF_WAY : MP_INACTIVE;
}

static void mp_reset(MotionPlus *m)
{
    static const u8 id[6] = { 0x00, 0x00, 0xA6, 0x20, 0x00, 0x05 };
    u8 *c = m->reg + 0x20;
    u32 crc;
    int i;
    memset(m->reg, 0, sizeof(m->reg));
    m->timer = 0;
    memcpy(m->reg + 0xFA, id, 6);
    for (i = 0; i < 2; i++)
    {
        u8 *b = c + i * 0x10;
        b[0] = b[2] = b[4] = 0x80;
        b[1] = b[3] = b[5] = 0x00;
        b[6] = 0x3C; b[7] = 0x00;
        b[8] = 0xC4; b[9] = 0x00;
        b[10] = 0x3C; b[11] = 0x00;
        b[12] = (u8)(i == 0 ? 1200 / 6 : 270 / 6);
    }
    c[0x0D] = 0x0B;
    c[0x1D] = 0xE9;
    crc = cx_crc32(0, c, 0x0E);
    crc = cx_crc32(crc, c + 0x10, 0x0E);
    c[0x0E] = (u8)(crc >> 24);
    c[0x0F] = (u8)(crc >> 16);
    c[0x1E] = (u8)(crc >> 8);
    c[0x1F] = (u8)crc;
}

static void mp_activate(MotionPlus *m)
{
    m->reg[0xFC] = 0x52 << 1;
    memset(m->reg, 0, 21);
    m->reg[0xF7] = MP_ACTIVATING;
    m->timer = MP_SWITCH_FIELDS;
}

static void mp_deactivate(MotionPlus *m)
{
    m->reg[0xFC] = 0x53 << 1;
    m->timer = MP_SWITCH_FIELDS;
}

static void mp_mode_write(MotionPlus *m)
{
    u8 mode = m->reg[0xFE];
    int st = mp_status(m);
    if (mode == 4 || mode == 5 || mode == 7)
    {
        if (st != MP_ACTIVE) mp_activate(m);
    }
    else if (st != MP_INACTIVE)
        mp_deactivate(m);
}

static int ext_pin(const Remote *r, int n)
{
    const MotionPlus *m = &s_mp[n];
    if (!m->on) return r->ext != 0;
    switch (mp_status(m))
    {
    case MP_ACTIVE: return 1;
    case MP_INACTIVE: return r->ext != 0;
    }
    return 0;
}

static void mp_field(Remote *r, int n)
{
    MotionPlus *m = &s_mp[n];
    u8 *d = m->reg;
    int conn = r->ext != 0;
    if (m->timer) m->timer--;
    if (!m->timer && mp_status(m) == MP_ON_WAY)
    {
        d[0xF7] = MP_PREP_X;
        m->timer = MP_PREP_X_FIELDS;
    }
    if (mp_status(m) != MP_ACTIVE) return;
    if (conn != (d[4] & 1))
    {
        if (conn)
        {
            r->extReg[0xF0] = 0x55;
            r->keyDirty = 1;
            d[0xF8] = r->extReg[0xFA];
            d[0xF6] = r->extReg[0xFE];
            d[0xF9] = r->extReg[0xFF];
            memcpy(d + 0x40, r->extReg + 0x20, 0x10);
        }
        d[4] = (u8)((d[4] & ~1) | conn);
    }
    if (m->timer) return;
    if (d[0xF7] == MP_PREP_X)
    {
        memcpy(d + 0x50, s_mpX, 64);
        d[0xF7] = MP_X_READY;
        if (g_cxIosLog) CX_INFO("[bt] remote %d: MotionPlus parameter x ready", n + 1);
    }
    else if (d[0xF7] == MP_PREP_Y)
    {
        memcpy(d + 0x50, d[0xF1] ? s_mpY1 : s_mpY0, 64);
        d[0xF7] = MP_Y_READY;
        if (g_cxIosLog) CX_INFO("[bt] remote %d: MotionPlus parameter y%d ready", n + 1, d[0xF1] ? 1 : 0);
    }
}

static void mp_gyro(int n, const CxWiiInput *in, u16 *val, u8 *slow)
{
    float sx = in->px / 32767.0f, sy = in->py / 32767.0f, rate = (in->buttons & (1u << CX_WII_SHAKE)) ? 900.0f : 120.0f;
    float rad[3];
    int i;
    rad[0] = -sy * (sy < 0 ? -sy : sy) * rate * 0.0174533f;
    rad[1] = 0;
    rad[2] = -sx * (sx < 0 ? -sx : sx) * rate * 0.0174533f;
    if ((in->ptrAbs || g_cxWiiPtrWide > 110) && !(in->buttons & (1u << CX_WII_SHAKE)))
    {
        rad[0] = -s_ptrVel[n][1] * 10.0f * 0.0174533f;
        rad[2] = -s_ptrVel[n][0] * 12.5f * 0.0174533f;
    }
    if (g_cxWiiGyroMap & 1) rad[0] = -rad[0];
    if (g_cxWiiGyroMap & 2) rad[2] = -rad[2];
    if (g_cxWiiGyroMap & 4) { rad[1] = rad[2]; rad[2] = 0; }
    if (g_cxWiiGyroMap & 8) rad[1] = -rad[1];
    for (i = 0; i < 3; i++)
    {
        const float slowScale = 249350.8f / 270.0f, fastScale = 249350.8f / 1200.0f;
        float a = rad[i] < 0 ? -rad[i] : rad[i];
        int sl = a < 4096.0f / slowScale;
        float v = rad[i] * (sl ? slowScale : fastScale);
        s32 q = (s32)(v < 0 ? v - 0.5f : v + 0.5f) + 8192;
        if (q < 0) q = 0;
        if (q > 16383) q = 16383;
        val[i] = (u16)q;
        slow[i] = (u8)sl;
    }
}

static void mp_prepare(Remote *r, int n, const CxWiiInput *in)
{
    MotionPlus *m = &s_mp[n];
    u8 *d = m->reg, mode = d[0xFE];
    int conn = d[4] & 1, mpData;
    if (mp_status(m) != MP_ACTIVE) return;
    mpData = !((d[5] >> 1) & 1);
    if (!mpData)
    {
        if ((mode == 5 || mode == 7) && r->ext)
        {
            u8 e[6];
            ext_update(r, in);
            memcpy(e, r->extReg, 6);
            ext_out(r, e, 0, 6);
            if (mode == 5)
            {
                u8 b5 = e[5];
                b5 = (u8)((b5 & ~0x40) | ((b5 >> 7) & 1) << 6);
                b5 = (u8)((b5 & ~0x80) | (e[4] & 1) << 7);
                b5 = (u8)((b5 & ~0x10) | ((b5 >> 3) & 1) << 4);
                b5 = (u8)((b5 & ~0x08) | ((b5 >> 1) & 1) << 3);
                b5 = (u8)((b5 & ~0x04) | (b5 & 1) << 2);
                e[5] = b5;
            }
            else
            {
                e[0] = (u8)((e[0] & ~1) | (e[5] & 1));
                e[1] = (u8)((e[1] & ~1) | ((e[5] >> 1) & 1));
            }
            memcpy(d, e, 6);
            d[5] &= ~2;
        }
        else
            mpData = 1;
    }
    if (mpData)
    {
        u16 v[3];
        u8 sl[3];
        mp_gyro(n, in, v, sl);
        d[0] = (u8)v[2];
        d[1] = (u8)v[1];
        d[2] = (u8)v[0];
        d[3] = (u8)(sl[0] | sl[2] << 1 | (v[2] >> 8) << 2);
        d[4] = (u8)(sl[1] << 1 | (v[1] >> 8) << 2);
        d[5] = (u8)(2 | (v[0] >> 8) << 2);
    }
    d[4] = (u8)((d[4] & ~1) | conn);
    d[5] &= ~1;
}

static void mp_write(Remote *r, int n, u32 slave, u32 a, const u8 *v, u32 sz)
{
    MotionPlus *m = &s_mp[n];
    u32 i;
    for (i = 0; i < sz && a + i < 256; i++) m->reg[a + i] = v[i];
    if (g_cxIosLog) CX_INFO("[bt] remote %d: MotionPlus write %02X at %02X (%s)", n + 1, v[0], a, slave == 0x53 ? "inactive" : "active");
    if (slave == 0x53)
    {
        if (a == 0xFE) mp_mode_write(m);
        return;
    }
    switch (a)
    {
    case 0xF0:
        mp_deactivate(m);
        if (r->ext)
        {
            for (i = 0; i < sz && 0xF0 + i < 256; i++) r->extReg[0xF0 + i] = v[i];
            r->keyDirty = 1;
        }
        break;
    case 0xF1:
        if (m->reg[0xF7] == MP_X_READY)
        {
            m->timer = m->reg[0xF1] ? MP_PREP_Y1_FIELDS : MP_PREP_Y0_FIELDS;
            m->reg[0xF7] = MP_PREP_Y;
        }
        break;
    case 0xFE:
        mp_mode_write(m);
        break;
    }
}

enum { CAM_W = 1024, CAM_H = 768 };

static void camera_points(const Remote *r, int *x, int *y, int *size)
{
    const float deg = 0.0174532925f, sep = 0.2f, dist = 2.0f, height = 0.1f;
    const float fovX = 42.0f * deg, ar = 4.0f / 3.0f, tanY = tanf(fovX / ar * 0.5f), zn = 0.001f, zf = 1000.0f;
    float a = 10.0f * deg * r->ptrY, b = 12.5f * deg * r->ptrX;
    float ca = cosf(a), sa = sinf(a), cb = cosf(b), sb = sinf(b);
    int i;
    for (i = 0; i < 2; i++)
    {
        float vx = i ? sep / 2 : -sep / 2, vy = -dist, vz = height;
        float y1 = ca * vy - sa * vz, z1 = sa * vy + ca * vz;
        float x2 = cb * vx - sb * y1, y2 = sb * vx + cb * y1, z2 = z1;
        float x3 = x2, y3 = -z2, z3 = y2;
        float cx = x3 / (ar * tanY), cy = y3 / tanY, cz = -(zf + zn) / (zf - zn) * z3 - 2 * zf * zn / (zf - zn), w = -z3;
        int px, py;
        x[i] = -1;
        if (cz < 0 || w <= 0) continue;
        px = (int)((1 - cx / w) * CAM_W / 2);
        py = (int)((1 - cy / w) * CAM_H / 2);
        if (px < 0 || py < 0 || px >= CAM_W || py >= CAM_H) continue;
        x[i] = px;
        y[i] = py;
        {
            int s = (int)(2.37f * powf(cz, -0.778f) + 0.5f);
            size[i] = s < 1 ? 1 : s > 15 ? 15 : s;
        }
    }
}

static void camera_bytes(const Remote *r, u8 *out, u32 len)
{
    int x[2], y[2], size[2], i, ok[2];
    memset(out, 0xFF, len);
    if (!(r->irClock && r->irLogic) || r->irReg[0x30] != 0x08) return;
    camera_points(r, x, y, size);
    for (i = 0; i < 2; i++) ok[i] = x[i] >= 0;
    if (len == 12 && r->irReg[0x33] == 3)
    {
        for (i = 0; i < 2; i++)
            if (ok[i])
            {
                out[3 * i] = (u8)x[i];
                out[3 * i + 1] = (u8)y[i];
                out[3 * i + 2] = (u8)(size[i] | ((x[i] >> 8) & 3) << 4 | ((y[i] >> 8) & 3) << 6);
            }
    }
    else if (len == 10 && r->irReg[0x33] == 1)
    {
        int px[2], py[2];
        for (i = 0; i < 2; i++)
        {
            px[i] = ok[i] ? x[i] : 0x3FF;
            py[i] = ok[i] ? y[i] : 0x3FF;
        }
        out[0] = (u8)px[0];
        out[1] = (u8)py[0];
        out[2] = (u8)(((px[1] >> 8) & 3) | ((py[1] >> 8) & 3) << 2 | ((px[0] >> 8) & 3) << 4 | ((py[0] >> 8) & 3) << 6);
        out[3] = (u8)px[1];
        out[4] = (u8)py[1];
    }
}

static s16 yamaha_nibble(Remote *r, u8 nib)
{
    static const s32 diff[16] = { 1, 3, 5, 7, 9, 11, 13, 15, -1, -3, -5, -7, -9, -11, -13, -15 };
    static const s32 scale[16] = { 230, 230, 230, 230, 307, 409, 512, 614, 230, 230, 230, 230, 307, 409, 512, 614 };
    s32 p = r->adpcmPred + r->adpcmStep * diff[nib] / 8;
    if (p < -32768) p = -32768;
    if (p > 32767) p = 32767;
    r->adpcmPred = p;
    r->adpcmStep = (r->adpcmStep * scale[nib]) >> 8;
    if (r->adpcmStep < 127) r->adpcmStep = 127;
    if (r->adpcmStep > 24576) r->adpcmStep = 24576;
    return (s16)p;
}

static void speaker_data(Remote *r, int n, const u8 *d, u32 len)
{
    u8 *g = r->spkReg;
    s16 smp[40];
    u32 k = 0, i, div;
    if (!r->spkOn || (g[1] & 1) || !(g[9] & 1)) return;
    if ((g[2] & 0xE0) == 0x00)
        for (i = 0; i < len; i++)
        {
            smp[k++] = yamaha_nibble(r, d[i] >> 4);
            smp[k++] = yamaha_nibble(r, d[i] & 0xF);
        }
    else if ((g[2] & 0xE0) == 0x40)
        for (i = 0; i < len; i++) smp[k++] = (s16)((s8)d[i] * 256);
    if (!k || !(g[8] & 1) || r->spkMute || (g[2] & 1)) return;
    if (!r->spkLogged)
    {
        r->spkLogged = 1;
        CX_INFO("[bt] Wii Remote %d speaker plays: format %02X, %u Hz, volume %u", n + 1, g[2], 12000000u / (g[3] | (g[4] << 8) ? g[3] | (g[4] << 8) : 0xFFFF), g[5]);
    }
    div = g[3] | (g[4] << 8);
    if (!div) div = 0xFFFF;
    s_spkRate[n] = 12000000u / div;
    s_spkVol[n] = g[5] >= 0x7F ? 256u : g[5] * 256u / 0x7F;
    for (i = 0; i < k; i++)
    {
        if (s_spkWr[n] - s_spkRd[n] >= SPK_RING) break;
        s_spk[n][s_spkWr[n]++ % SPK_RING] = smp[i];
    }
}

void cx_wii_speaker_mix(s32 *lr, int frames, u32 rate)
{
    int n, f;
    for (n = 0; n < REMOTES; n++)
    {
        u32 step;
        if (s_spkWr[n] == s_spkRd[n] || !s_spkRate[n] || !rate) continue;
        step = (u32)(((u64)s_spkRate[n] << 16) / rate);
        for (f = 0; f < frames && s_spkRd[n] != s_spkWr[n]; f++)
        {
            s32 v = s_spk[n][s_spkRd[n] % SPK_RING] * (s32)s_spkVol[n] >> 8;
            v = v * 3 / 4;
            lr[2 * f] += v;
            lr[2 * f + 1] += v;
            s_spkPhase[n] += step;
            s_spkRd[n] += s_spkPhase[n] >> 16;
            s_spkPhase[n] &= 0xFFFF;
            if ((s32)(s_spkWr[n] - s_spkRd[n]) < 0) s_spkRd[n] = s_spkWr[n];
        }
    }
}

static u8 *device_regs(Remote *r, u32 addr)
{
    MotionPlus *m = &s_mp[r - s_rm];
    switch ((addr >> 17) & 0x7F)
    {
    case 0x51: return r->spkReg;
    case 0x52:
        if (m->on)
        {
            int st = mp_status(m);
            if (st == MP_ACTIVE) return m->reg;
            if (st != MP_INACTIVE) return NULL;
        }
        return r->ext ? r->extReg : NULL;
    case 0x53: return m->on && mp_status(m) == MP_INACTIVE ? m->reg : NULL;
    case 0x58: return r->irReg;
    }
    return NULL;
}

static void read_memory(CxSystem *s, int n, const u8 *d)
{
    Remote *r = &s_rm[n];
    int reg = (d[0] & 0x04) != 0;
    u32 addr = (d[1] << 16) | (d[2] << 8) | d[3], size = (d[4] << 8) | d[5], off = 0;
    u8 *dev = reg ? device_regs(r, addr) : NULL;
    if (g_cxIosLog) CX_INFO("[bt] remote %d reads %s %06X, %u bytes", n + 1, reg ? "register" : "EEPROM", addr, size);
    if (reg && dev == r->extReg && r->ext) ext_update(r, wii_in(s, n));
    if (reg && dev == s_mp[n].reg && (addr & 0xFF) == 0) mp_prepare(r, n, wii_in(s, n));
    while (off < size)
    {
        u32 k = size - off > 16 ? 16 : size - off, i;
        u8 *p = input(n, 0x21, 21), err = 0;
        if (!p) return;
        buttons_now(s, n, p);
        if (!reg && (addr & 0xFFFF) + off + k > EEPROM_SIZE) err = 8;
        if (reg && !dev) err = 7;
        p[2] = (u8)(((k - 1) << 4) | err);
        p[3] = (u8)((addr + off) >> 8);
        p[4] = (u8)(addr + off);
        for (i = 0; i < k && !err; i++)
            p[5 + i] = reg ? dev[(addr + off + i) & 0xFF] : r->eeprom[(addr & 0xFFFF) + off + i];
        if (reg && dev == r->extReg && !err) ext_out(r, p + 5, (addr + off) & 0xFF, k);
        if (err) return;
        off += k;
    }
}

static void write_memory(CxSystem *s, int n, const u8 *d)
{
    Remote *r = &s_rm[n];
    u32 addr = (d[1] << 16) | (d[2] << 8) | d[3], sz = d[4] > 16 ? 16 : d[4], i;
    if (!(d[0] & 4))
    {
        u32 a = addr & 0xFFFF;
        if (a + sz <= EEPROM_SIZE) memcpy(r->eeprom + a, d + 5, sz);
        send_ack(s, n, 0x16, 0);
        return;
    }
    {
        u8 *dev = device_regs(r, addr);
        u32 a = addr & 0xFF;
        if (!dev)
        {
            send_ack(s, n, 0x16, 7);
            return;
        }
        if (dev == r->spkReg && a == 0)
            speaker_data(r, n, d + 5, sz);
        else if (dev == s_mp[n].reg)
            mp_write(r, n, (addr >> 17) & 0x7F, a, d + 5, sz);
        else
        {
            for (i = 0; i < sz && a + i < 256; i++) dev[a + i] = d[5 + i];
            if (dev == r->spkReg && a <= 7 && a + sz > 7 && (d[5 + 7 - a] & 0x02))
            {
                r->adpcmPred = 0;
                r->adpcmStep = 127;
            }
            if (dev == r->extReg && a < 0x50 && a + sz > 0x40) r->keyDirty = 1;
        }
    }
    send_ack(s, n, 0x16, 0);
}

static void output_report(CxSystem *s, int n, const u8 *d, u32 len)
{
    Remote *r = &s_rm[n];
    u8 id;
    int ack;
    if (len < 2) return;
    id = d[0];
    d++;
    len--;
    r->rumble = d[0] & 1;
    s->si.rumble[n] = r->rumble;
    ack = (d[0] & 2) != 0;
    switch (id)
    {
    case 0x10: break;
    case 0x11: r->leds = (u8)(d[0] >> 4); break;
    case 0x12:
        if (len >= 2)
        {
            r->continuous = (d[0] & 4) != 0;
            r->mode = d[1];
            r->lastLen = 0;
            if (g_cxIosLog || s_modeLogged++ < 12)
                CX_INFO("[bt] remote %d: report mode %02X%s, camera %s", n + 1, r->mode, r->continuous ? " continuous" : "",
                        r->irClock && r->irLogic ? "on" : "off");
        }
        break;
    case 0x13: r->irClock = (d[0] & 4) != 0; break;
    case 0x1A: r->irLogic = (d[0] & 4) != 0; break;
    case 0x14: r->spkOn = (d[0] & 4) != 0; break;
    case 0x19: r->spkMute = (d[0] & 4) != 0; break;
    case 0x15: send_status(s, n); return;
    case 0x16:
        if (len >= 21) write_memory(s, n, d);
        return;
    case 0x17:
        if (len >= 6) read_memory(s, n, d);
        return;
    case 0x18:
        if (len >= 2) speaker_data(r, n, d + 1, (u32)(d[0] >> 3) > len - 1 ? len - 1 : (u32)(d[0] >> 3));
        return;
    default:
        if (s_logged++ < 200) CX_INFO("[bt] remote %d: output report %02X not handled", n + 1, id);
        break;
    }
    if (ack) send_ack(s, n, id, 0);
}

static void l2cap_data(CxSystem *s, int n, Channel *c, const u8 *d, u32 len)
{
    if (!len) return;
    if (c->psm == 0x13)
    {
        if (d[0] == 0xA2) output_report(s, n, d + 1, len - 1);
    }
    else if (c->psm == 0x11)
    {
        u8 *p;
        if ((d[0] & 0xF0) == 0x50) output_report(s, n, d + 1, len - 1);
        p = push_acl(n, c->host, 1);
        if (p) p[0] = 0x00;
    }
    else if (s_logged++ < 200)
        CX_INFO("[bt] remote %d: %u bytes on PSM %X (not handled)", n + 1, len, c->psm);
}

static void acl_from_host(CxSystem *s, const u8 *a, u32 len)
{
    int n;
    u32 l2len, cid;
    u8 *p;
    if (len < 8) return;
    n = remote_of_handle(ld16(a));
    if (n < 0) return;
    l2len = ld16(a + 4);
    cid = ld16(a + 6);
    if (l2len + 8 > len) l2len = len - 8;
    if (g_cxIosLog && s_logged++ < 400) CX_INFO("[bt] ACL from host: cid %X, %u bytes, %02X %02X %02X", cid, l2len, a[8], a[9], a[10]);
    if (cid == 1) l2cap_signal(n, a + 8, l2len);
    else
    {
        Channel *c = chan_ours(&s_rm[n], (u16)cid);
        if (c) l2cap_data(s, n, c, a + 8, l2len);
    }
    p = push_event(0x13, 5);
    if (p) { p[0] = 1; le16(p + 1, HANDLE0 + n); le16(p + 3, 1); }
}

static void deliver(CxSystem *s)
{
    u32 i;
    while (s_evCount && s_intrCount)
    {
        u32 req = s_intr[0];
        u32 vec = rd(s, req + 0x18), nIn = rd(s, req + 0x10);
        u32 buf = rd(s, vec + nIn * 8), size = rd(s, vec + nIn * 8 + 4);
        u32 n = s_evLen[s_evHead];
        if (n > size) n = size;
        memcpy(cx_ram(s, buf), s_ev[s_evHead], n);
        s_evHead = (s_evHead + 1) % EV_MAX;
        s_evCount--;
        for (i = 1; i < s_intrCount; i++) s_intr[i - 1] = s_intr[i];
        s_intrCount--;
        cx_wii_ipc_reply(s, req, (s32)n, BT_DELAY);
    }
    while (s_aclCount && s_bulkCount)
    {
        u32 req = s_bulk[0];
        u32 vec = rd(s, req + 0x18), nIn = rd(s, req + 0x10);
        u32 buf = rd(s, vec + nIn * 8), size = rd(s, vec + nIn * 8 + 4);
        u32 n = s_aclLen[s_aclHead];
        if (n > size) n = size;
        memcpy(cx_ram(s, buf), s_acl[s_aclHead], n);
        s_aclHead = (s_aclHead + 1) % ACL_MAX;
        s_aclCount--;
        for (i = 1; i < s_bulkCount; i++) s_bulk[i - 1] = s_bulk[i];
        s_bulkCount--;
        cx_wii_ipc_reply(s, req, (s32)n, BT_DELAY);
    }
}

static void data_report(CxSystem *s, int n)
{
    Remote *r = &s_rm[n];
    const CxWiiInput *in = wii_in(s, n);
    u8 rep[24], *p;
    u32 len = 2, mode = r->mode, ir = 0, ext = 0;
    int accel = mode == 0x31 || mode == 0x33 || mode == 0x35 || mode == 0x37;
    float dt = 1.0f / (60.0f * reports_a_field(n));
    shake_run(n, in->buttons, dt);
    tilt_run(&s_tiltMo[n], in->ext == CX_WII_EXT_CLASSIC ? 0 : in->tx, in->ext == CX_WII_EXT_CLASSIC ? 0 : in->ty, dt);
    if (mode < 0x30 || mode > 0x3D) return;
    memset(rep, 0, sizeof(rep));
    buttons_now(s, n, rep);
    if (mode == 0x3D) len = 0;
    if (accel)
    {
        u8 ax = 0x80, ay = 0x80, az = 0x9A;
        if (g_cxWiiShake)
        {
            const ShakeMotion *m = &s_shakeMo[n][0];
            ax = ay = shake_byte(m, 0x80, 0x1A);
            az = shake_byte(m, 0x9A, 0x1A);
        }
        else if (in->buttons & (1u << CX_WII_SHAKE))
        {
            r->shake++;
            ax = (r->shake & 2) ? 0x20 : 0xE0;
            ay = (r->shake & 2) ? 0xE0 : 0x20;
            az = (r->shake & 2) ? 0xFF : 0x40;
        }
        if (!tilt_level(&s_tiltMo[n]))
        {
            u32 v[3];
            tilt_accel(&s_tiltMo[n], g_cxWiiShake ? &s_shakeMo[n][0] : NULL, sideways(r), v);
            ax = (u8)(v[0] >> 2);
            ay = (u8)(v[1] >> 2);
            az = (u8)(v[2] >> 2);
            rep[0] |= (u8)((v[0] & 3) << 5);
            rep[1] |= (u8)(((v[1] >> 1) & 1) << 5 | ((v[2] >> 1) & 1) << 6);
        }
        rep[len++] = ax;
        rep[len++] = ay;
        rep[len++] = az;
    }
    ir = mode == 0x33 ? 12 : (mode == 0x36 || mode == 0x37) ? 10 : 0;
    if (ir)
    {
        camera_bytes(r, rep + len, ir);
        len += ir;
    }
    ext = mode == 0x32 ? 8 : mode == 0x34 ? 19 : mode == 0x35 ? 16 : mode == 0x36 ? 9 : mode == 0x37 ? 6 : mode == 0x3D ? 21 : 0;
    if (ext)
    {
        MotionPlus *m = &s_mp[n];
        int st = m->on ? mp_status(m) : MP_INACTIVE;
        if (st == MP_ACTIVE)
        {
            mp_prepare(r, n, in);
            memcpy(rep + len, m->reg, ext);
        }
        else if (st != MP_INACTIVE)
            memset(rep + len, 0xFF, ext);
        else if (r->ext)
        {
            ext_update(r, in);
            memcpy(rep + len, r->extReg, ext);
            ext_out(r, rep + len, 0, ext);
        }
        len += ext;
    }
    if (len > sizeof(rep)) len = sizeof(rep);
    if (!r->continuous && !((g_cxWiiBtReports & 1) && (accel || ir)) && len == r->lastLen && !memcmp(rep, r->lastReport, len)) return;
    if (s_aclCount > 4) return;
    p = input(n, (u8)mode, len);
    if (p) memcpy(p, rep, len);
    memcpy(r->lastReport, rep, len);
    r->lastLen = len;
}

static int report_ready(CxSystem *s, int n)
{
    return s->pads[n].connected && s_rm[n].state == 2 && s_rm[n].ready;
}

u64 cx_wii_bt_next(void) { return s_tickNext; }

void cx_wii_bt_tick(CxSystem *s)
{
    int n;
    s_tickNext = CX_NEVER;
    for (n = 0; n < REMOTES; n++)
        if (report_ready(s, n) && more_reports(n) && (s_rm[n].continuous || (g_cxWiiBtReports & 1))) data_report(s, n);
    deliver(s);
    {
        u32 per = (g_cxWiiBtReports & 8) ? 2 : 3;
        if (++s_tickSub < per) s_tickNext = s_fieldAt + (u64)s_tickPeriod * s_tickSub / per;
    }
}

void cx_wii_bt_field(CxSystem *s)
{
    int n, waiting = 0;
    s_fields++;
    if (g_cxWiiMplus || (g_cxWiiBtReports & 2))
    {
        u64 d = s->cpu.cycles - s_fieldAt;
        s_tickPeriod = s_fieldAt && d < 100000000 ? (u32)d : 0;
        s_fieldAt = s->cpu.cycles;
        s_tickSub = 1;
        s_tickNext = CX_NEVER;
        for (n = 0; n < REMOTES; n++)
            if (s_tickPeriod && s_rm[n].mode && report_ready(s, n) && !(s_moreTold[n] & (1 << more_reports(n))))
            {
                s_moreTold[n] |= (u8)(1 << more_reports(n));
                CX_INFO("[bt] remote %d: %d report(s) a field (mode %02X, camera %s)", n + 1, reports_a_field(n), s_rm[n].mode,
                        s_rm[n].irClock && s_rm[n].irLogic ? "on" : "off");
            }
        for (n = 0; n < REMOTES; n++)
            if (s_tickPeriod && report_ready(s, n) && more_reports(n)) s_tickNext = s_fieldAt + s_tickPeriod / ((g_cxWiiBtReports & 8) ? 2 : 3);
    }
    for (n = 0; n < REMOTES; n++)
        if (s_rm[n].state == 1) waiting = 1;
    for (n = 0; n < REMOTES; n++)
    {
        Remote *r = &s_rm[n];
        if (!s->pads[n].connected) continue;
        if (r->state == 0)
        {
            if (!(s_scan & 2) || waiting || (s_fields & 31)) continue;
            u8 *p = push_event(0x04, 10);
            if (p)
            {
                bdaddr(p, n);
                p[6] = 0x04;
                p[7] = 0x25;
                p[8] = 0x00;
                p[9] = 1;
            }
            r->state = 1;
            waiting = 1;
            continue;
        }
        if (r->state != 2) continue;
        if (!r->ch[CH_CTL].sentReq)
        {
            u8 *p = signal(n, 0x02, s_ident++, 4);
            if (p) { le16(p, 0x11); le16(p + 2, r->ch[CH_CTL].ours); }
            r->ch[CH_CTL].sentReq = 1;
            continue;
        }
        if (r->ch[CH_CTL].open && !r->ch[CH_CTL].ourCfgSent) { send_config(n, &r->ch[CH_CTL]); continue; }
        if (r->ch[CH_CTL].open && !r->ch[CH_INT].sentReq)
        {
            u8 *p = signal(n, 0x02, s_ident++, 4);
            if (p) { le16(p, 0x13); le16(p + 2, r->ch[CH_INT].ours); }
            r->ch[CH_INT].sentReq = 1;
            continue;
        }
        if (r->ch[CH_INT].open && !r->ch[CH_INT].ourCfgSent) { send_config(n, &r->ch[CH_INT]); continue; }
        if (!r->ready) continue;
        {
            const CxWiiInput *in = wii_in(s, n);
            int want = in->ext >= 0 && in->ext < CX_WII_EXT_COUNT ? in->ext : 0;
            float px = in->px / 32767.0f, py = in->py / 32767.0f, k = 0.025f, ky = 0.025f, wide = g_cxWiiPtrWide / 100.0f, tall = 1.1f;
            int turn = g_cxWiiPtrWide > 110;
            if (turn) tall = wide * 1.25f;
            if (g_cxWiiMplus)
            {
                float sec = s_tickPeriod ? (float)s_tickPeriod / (float)cx_hz() : 1.0f / 60.0f;
                k = 120.0f * sec / 12.5f;
                ky = 120.0f * sec / 10.0f;
            }
            if (in->ptrAbs)
            {
                float sec = s_tickPeriod && g_cxWiiMplus ? (float)s_tickPeriod / (float)cx_hz() : 1.0f / 60.0f;
                float a = sec / (sec + 0.05f), ox = r->ptrX, oy = r->ptrY;
                r->ptrX += (px * (turn ? 2.0f : 1.0f) - r->ptrX) * a;
                r->ptrY += (py - r->ptrY) * a;
                s_ptrVel[n][0] = (r->ptrX - ox) / sec;
                s_ptrVel[n][1] = (r->ptrY - oy) / sec;
            }
            else
            {
                r->ptrX += px * (px < 0 ? -px : px) * k;
                r->ptrY += py * (py < 0 ? -py : py) * ky;
                s_ptrVel[n][0] = s_ptrVel[n][1] = 0;
            }
            if (turn && !in->ptrAbs)
            {
                float sec = s_tickPeriod ? (float)s_tickPeriod / (float)cx_hz() : 1.0f / 60.0f, dx = px * (px < 0 ? -px : px) * k, dy = py * (py < 0 ? -py : py) * ky;
                s_ptrVel[n][0] = (dx > 0 && r->ptrX > wide ? dx - (r->ptrX - wide) : dx < 0 && r->ptrX < -wide ? dx - (r->ptrX + wide) : dx) / sec;
                s_ptrVel[n][1] = (dy > 0 && r->ptrY > tall ? dy - (r->ptrY - tall) : dy < 0 && r->ptrY < -tall ? dy - (r->ptrY + tall) : dy) / sec;
            }
            if (r->ptrX < -wide) r->ptrX = -wide;
            if (r->ptrX > wide) r->ptrX = wide;
            if (r->ptrY < -tall) r->ptrY = -tall;
            if (r->ptrY > tall) r->ptrY = tall;
            MotionPlus *m = &s_mp[n];
            if (!!g_cxWiiMplus != m->on)
            {
                m->on = (u8)!!g_cxWiiMplus;
                mp_reset(m);
                m->pin = (u8)(r->ext != 0);
                CX_INFO("[bt] Wii Remote %d: MotionPlus %s", n + 1, m->on ? "plugged in" : "pulled out");
            }
            if (m->on)
            {
                if (want != r->ext)
                {
                    r->ext = (u8)want;
                    ext_reset(r);
                    CX_INFO("[bt] Wii Remote %d: %s behind the MotionPlus", n + 1, want == CX_WII_EXT_NUNCHUK ? "Nunchuk" : want == CX_WII_EXT_CLASSIC ? "Classic Controller" : "no extension");
                }
                mp_field(r, n);
                if (ext_pin(r, n) != m->pin)
                {
                    r->mode = 0;
                    send_status(s, n);
                    continue;
                }
            }
            else if (want != r->ext && r->ext && want)
            {
                r->ext = 0;
                ext_reset(r);
                r->mode = 0;
                s_extWait[n] = 30;
                CX_INFO("[bt] Wii Remote %d: extension pulled out (another one follows)", n + 1);
                send_status(s, n);
                continue;
            }
            else if (want != r->ext && !(s_extWait[n] && --s_extWait[n]))
            {
                r->ext = (u8)want;
                ext_reset(r);
                r->mode = 0;
                CX_INFO("[bt] Wii Remote %d: %s", n + 1, want == CX_WII_EXT_NUNCHUK ? "Nunchuk" : want == CX_WII_EXT_CLASSIC ? "Classic Controller" : "no extension");
                send_status(s, n);
                continue;
            }
        }
        data_report(s, n);
    }
    deliver(s);
    if (s_tickNext != CX_NEVER) cx_wii_ipc_schedule(s);
}

s32 cx_wii_bt_ioctlv(CxSystem *s, u32 addr, u32 req, u32 nIn, u32 nIo, u32 vec)
{
    if (req == 0 && nIn >= 6 && nIo >= 1)
    {
        u32 buf = rd(s, vec + nIn * 8), size = rd(s, vec + nIn * 8 + 4);
        u8 cmd[256];
        if (size > sizeof(cmd)) size = sizeof(cmd);
        memcpy(cmd, cx_ram(s, buf), size);
        hci_command(cmd, size);
        deliver(s);
        return (s32)size;
    }
    if ((req == 1 || req == 2) && nIn >= 2 && nIo >= 1)
    {
        u8 ep = *cx_ram(s, rd(s, vec));
        u32 buf = rd(s, vec + nIn * 8), size = rd(s, vec + nIn * 8 + 4);
        if (req == 2 && ep == 0x81)
        {
            if (s_intrCount >= PEND_MAX) return -4;
            s_intr[s_intrCount++] = addr;
            deliver(s);
            return NO_REPLY_RESULT;
        }
        if (req == 1 && ep == 0x82)
        {
            if (s_bulkCount >= PEND_MAX) return -4;
            s_bulk[s_bulkCount++] = addr;
            if (g_cxIosLog && s_logged++ < 400) CX_INFO("[bt] ACL read posted (%u)", s_bulkCount);
            deliver(s);
            return NO_REPLY_RESULT;
        }
        if (req == 1 && ep == 0x02)
        {
            u8 a[512];
            u32 k = size > sizeof(a) ? (u32)sizeof(a) : size;
            memcpy(a, cx_ram(s, buf), k);
            acl_from_host(s, a, k);
            deliver(s);
            return (s32)size;
        }
    }
    if (s_logged++ < 200) CX_INFO("[bt] request %u (%u in, %u out) not handled", req, nIn, nIo);
    return 0;
}
