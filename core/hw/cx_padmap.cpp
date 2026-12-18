// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_padmap.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cx_hw.h"

struct SrcInfo { const char *name, *label; };
static const SrcInfo s_src[CX_SRC_COUNT] = {
    { "xa", "A" }, { "xb", "B" }, { "xx", "X" }, { "xy", "Y" }, { "lb", "LB" }, { "rb", "RB" }, { "lt", "LT" }, { "rt", "RT" },
    { "start", "START" }, { "dup", "D-pad up" }, { "ddown", "D-pad down" }, { "dleft", "D-pad left" }, { "dright", "D-pad right" },
    { "ls", "Left stick click" }, { "rs", "Right stick click" },
    { "lup", "Left stick up" }, { "ldown", "Left stick down" }, { "lleft", "Left stick left" }, { "lright", "Left stick right" },
    { "rup", "Right stick up" }, { "rdown", "Right stick down" }, { "rleft", "Right stick left" }, { "rright", "Right stick right" },
};

struct GcInfo { const char *name, *label; u16 bit; };
static const GcInfo s_gc[CX_GC_COUNT] = {
    { "a", "A", 0x0100 }, { "b", "B", 0x0200 }, { "x", "X", 0x0400 }, { "y", "Y", 0x0800 }, { "z", "Z", 0x0010 },
    { "start", "START", 0x1000 }, { "l", "L", 0x0040 }, { "r", "R", 0x0020 },
    { "dup", "D-pad up", 0x0008 }, { "ddown", "D-pad down", 0x0004 }, { "dleft", "D-pad left", 0x0001 }, { "dright", "D-pad right", 0x0002 },
};

#define BIT(s) (1u << (s))

void cx_padmap_default(CxPadMap *m)
{
    memset(m, 0, sizeof(*m));
    m->src[CX_GC_A] = BIT(CX_SRC_A);
    m->src[CX_GC_B] = BIT(CX_SRC_B);
    m->src[CX_GC_X] = BIT(CX_SRC_X);
    m->src[CX_GC_Y] = BIT(CX_SRC_Y);
    m->src[CX_GC_Z] = BIT(CX_SRC_RB);
    m->src[CX_GC_START] = BIT(CX_SRC_START);
    m->src[CX_GC_L] = BIT(CX_SRC_LT);
    m->src[CX_GC_R] = BIT(CX_SRC_RT);
    m->src[CX_GC_DUP] = BIT(CX_SRC_DUP);
    m->src[CX_GC_DDOWN] = BIT(CX_SRC_DDOWN);
    m->src[CX_GC_DLEFT] = BIT(CX_SRC_DLEFT);
    m->src[CX_GC_DRIGHT] = BIT(CX_SRC_DRIGHT);
    m->stick = CX_STICK_LEFT;
    m->cstick = CX_STICK_RIGHT;
    m->deadzone = CX_PAD_DEADZONE_DEFAULT;
    m->range = CX_PAD_RANGE_DEFAULT;
}

int cx_padmap_is_default(const CxPadMap *m)
{
    CxPadMap d;
    int i;
    cx_padmap_default(&d);
    for (i = 0; i < CX_GC_COUNT; i++)
        if (m->src[i] != d.src[i]) return 0;
    return m->stick == d.stick && m->cstick == d.cstick && m->deadzone == d.deadzone && m->range == d.range && m->invert == d.invert;
}

u32 cx_padmap_sources(const CxPadInput *in)
{
    static const u16 buttons[] = { CX_XB_A, CX_XB_B, CX_XB_X, CX_XB_Y, CX_XB_LEFT_SHOULDER, CX_XB_RIGHT_SHOULDER };
    const int t = CX_PAD_STICK_THRESHOLD;
    u32 s = 0;
    int i;
    for (i = 0; i < 6; i++)
        if (in->buttons & buttons[i]) s |= BIT(CX_SRC_A + i);
    if (in->lt > CX_PAD_TRIGGER_THRESHOLD) s |= BIT(CX_SRC_LT);
    if (in->rt > CX_PAD_TRIGGER_THRESHOLD) s |= BIT(CX_SRC_RT);
    if (in->buttons & CX_XB_START) s |= BIT(CX_SRC_START);
    if (in->buttons & CX_XB_DPAD_UP) s |= BIT(CX_SRC_DUP);
    if (in->buttons & CX_XB_DPAD_DOWN) s |= BIT(CX_SRC_DDOWN);
    if (in->buttons & CX_XB_DPAD_LEFT) s |= BIT(CX_SRC_DLEFT);
    if (in->buttons & CX_XB_DPAD_RIGHT) s |= BIT(CX_SRC_DRIGHT);
    if (in->buttons & CX_XB_LEFT_THUMB) s |= BIT(CX_SRC_LTHUMB);
    if (in->buttons & CX_XB_RIGHT_THUMB) s |= BIT(CX_SRC_RTHUMB);
    if (in->ly > t) s |= BIT(CX_SRC_LUP);
    if (in->ly < -t) s |= BIT(CX_SRC_LDOWN);
    if (in->lx < -t) s |= BIT(CX_SRC_LLEFT);
    if (in->lx > t) s |= BIT(CX_SRC_LRIGHT);
    if (in->ry > t) s |= BIT(CX_SRC_RUP);
    if (in->ry < -t) s |= BIT(CX_SRC_RDOWN);
    if (in->rx < -t) s |= BIT(CX_SRC_RLEFT);
    if (in->rx > t) s |= BIT(CX_SRC_RRIGHT);
    return s;
}

static u8 stick_axis(int x, int dead, int range)
{
    int max = 127 * range / 100;
    if (max > 127) max = 127;
    if (max < 1) max = 1;
    if (dead < 0) dead = 0;
    if (dead > 32000) dead = 32000;
    if (x > -dead && x < dead) return 128;
    x = x > 0 ? (x - dead) * max / (32767 - dead) : (x + dead) * max / (32768 - dead);
    x = x > max ? max : x < -max ? -max : x;
    return (u8)(128 + x);
}

static void stick(const CxPadMap *m, const CxPadInput *in, int which, u8 *x, u8 *y)
{
    if (which == CX_STICK_LEFT)
    {
        *x = stick_axis(in->lx, m->deadzone, m->range);
        *y = stick_axis(in->ly, m->deadzone, m->range);
    }
    else if (which == CX_STICK_RIGHT)
    {
        *x = stick_axis(in->rx, m->deadzone, m->range);
        *y = stick_axis(in->ry, m->deadzone, m->range);
    }
    else if (which == CX_STICK_DPAD)
    {
        int max = 127 * m->range / 100, dx = 0, dy = 0;
        if (max > 127) max = 127;
        if (in->buttons & CX_XB_DPAD_LEFT) dx--;
        if (in->buttons & CX_XB_DPAD_RIGHT) dx++;
        if (in->buttons & CX_XB_DPAD_DOWN) dy--;
        if (in->buttons & CX_XB_DPAD_UP) dy++;
        if (dx && dy) max = max * 7 / 10;
        *x = (u8)(128 + dx * max);
        *y = (u8)(128 + dy * max);
    }
    else
        *x = *y = 128;
}

static u8 trigger(u32 srcMask, u32 active, const CxPadInput *in)
{
    int v = 0;
    if ((srcMask & BIT(CX_SRC_LT)) && in->lt > v) v = in->lt;
    if ((srcMask & BIT(CX_SRC_RT)) && in->rt > v) v = in->rt;
    if (active & srcMask & ~(BIT(CX_SRC_LT) | BIT(CX_SRC_RT))) v = 255;
    return (u8)v;
}

void cx_padmap_apply(const CxPadMap *m, const CxPadInput *in, CxPadState *out)
{
    u32 s = cx_padmap_sources(in);
    u16 b = 0;
    int i;
    if (m->stick == CX_STICK_DPAD) s &= ~(BIT(CX_SRC_DUP) | BIT(CX_SRC_DDOWN) | BIT(CX_SRC_DLEFT) | BIT(CX_SRC_DRIGHT));
    for (i = 0; i < CX_GC_COUNT; i++)
        if (i != CX_GC_L && i != CX_GC_R && (s & m->src[i])) b |= s_gc[i].bit;
    out->trigL = trigger(m->src[CX_GC_L], s, in);
    out->trigR = trigger(m->src[CX_GC_R], s, in);
    if (out->trigL > CX_PAD_CLICK) b |= s_gc[CX_GC_L].bit;
    if (out->trigR > CX_PAD_CLICK) b |= s_gc[CX_GC_R].bit;
    out->buttons = b;
    stick(m, in, m->stick, &out->stickX, &out->stickY);
    stick(m, in, m->cstick == CX_STICK_DPAD ? CX_STICK_NONE : m->cstick, &out->cX, &out->cY);
    if (m->invert & CX_INVERT_X) out->stickX = (u8)(256 - out->stickX);
    if (m->invert & CX_INVERT_Y) out->stickY = (u8)(256 - out->stickY);
    out->analogA = (b & s_gc[CX_GC_A].bit) ? 255 : 0;
    out->analogB = (b & s_gc[CX_GC_B].bit) ? 255 : 0;
}

const char *cx_padmap_source_name(int src) { return src >= 0 && src < CX_SRC_COUNT ? s_src[src].name : ""; }
const char *cx_padmap_source_label(int src) { return src >= 0 && src < CX_SRC_COUNT ? s_src[src].label : ""; }
const char *cx_padmap_gc_name(int gc) { return gc >= 0 && gc < CX_GC_COUNT ? s_gc[gc].name : ""; }
const char *cx_padmap_gc_label(int gc) { return gc >= 0 && gc < CX_GC_COUNT ? s_gc[gc].label : ""; }

int cx_padmap_parse_sources(const char *text, u32 *mask)
{
    u32 m = 0;
    int any = 0;
    while (*text)
    {
        char tok[16];
        int n = 0, i;
        while (*text == ',' || *text == ' ' || *text == '\t' || *text == '+') text++;
        while (*text && *text != ',' && *text != ' ' && *text != '\t' && *text != '+')
        {
            char ch = *text++;
            if (ch >= 'A' && ch <= 'Z') ch = (char)(ch - 'A' + 'a');
            if (n < (int)sizeof(tok) - 1) tok[n++] = ch;
        }
        tok[n] = 0;
        if (!n) continue;
        if (!strcmp(tok, "none")) { any = 1; continue; }
        for (i = 0; i < CX_SRC_COUNT; i++)
            if (!strcmp(tok, s_src[i].name)) { m |= BIT(i); any = 1; break; }
    }
    if (!any) return -1;
    *mask = m;
    return 0;
}

void cx_padmap_format_sources(u32 mask, char *out, int size)
{
    int i, len = 0;
    if (size <= 0) return;
    out[0] = 0;
    for (i = 0; i < CX_SRC_COUNT; i++)
    {
        int n;
        if (!(mask & BIT(i))) continue;
        n = (int)strlen(s_src[i].name);
        if (len + (len ? 1 : 0) + n >= size) break;
        if (len) out[len++] = ',';
        memcpy(out + len, s_src[i].name, n + 1);
        len += n;
    }
    if (!len && size > 4) strcpy(out, "none");
}

static int parse_int(const char *text, int lo, int hi, int *out)
{
    char *end;
    long v = strtol(text, &end, 10);
    if (end == text) return 0;
    while (*end == ' ' || *end == '\t') end++;
    if (*end || v < lo || v > hi) return 0;
    *out = (int)v;
    return 1;
}

static int parse_stick(const char *value, int *out)
{
    if (!strcmp(value, "left")) *out = CX_STICK_LEFT;
    else if (!strcmp(value, "right")) *out = CX_STICK_RIGHT;
    else if (!strcmp(value, "dpad")) *out = CX_STICK_DPAD;
    else if (!strcmp(value, "none")) *out = CX_STICK_NONE;
    else return 0;
    return 1;
}

static const struct { const char *name, *label; } s_wii[CX_WII_SLOTS] = {
    { "a", "A" }, { "b", "B" }, { "1", "1" }, { "2", "2" }, { "plus", "+" }, { "minus", "-" }, { "home", "HOME" },
    { "up", "Up" }, { "down", "Down" }, { "left", "Left" }, { "right", "Right" }, { "shake", "Shake" },
    { "c", "C" }, { "z", "Z" }, { "nshake", "Nunchuk shake" },
    { "cc_a", "a" }, { "cc_b", "b" }, { "cc_x", "x" }, { "cc_y", "y" }, { "cc_l", "L" }, { "cc_r", "R" },
    { "cc_zl", "ZL" }, { "cc_zr", "ZR" }, { "cc_plus", "+" }, { "cc_minus", "-" }, { "cc_home", "HOME" },
    { "cc_up", "Up" }, { "cc_down", "Down" }, { "cc_left", "Left" }, { "cc_right", "Right" },
};
static const char *const s_wiiExt[CX_WII_EXT_COUNT] = { "none", "nunchuk", "classic" };

void cx_wiimap_default(CxPadMap *m, int sideways)
{
    memset(m, 0, sizeof(*m));
    if (sideways)
    {
        m->src[CX_WII_2] = BIT(CX_SRC_A);
        m->src[CX_WII_1] = BIT(CX_SRC_X) | BIT(CX_SRC_B);
        m->src[CX_WII_A] = BIT(CX_SRC_Y);
        m->src[CX_WII_B] = BIT(CX_SRC_LB);
        m->src[CX_WII_MINUS] = BIT(CX_SRC_LT);
    }
    else
    {
        m->src[CX_WII_A] = BIT(CX_SRC_A);
        m->src[CX_WII_B] = BIT(CX_SRC_RT);
        m->src[CX_WII_1] = BIT(CX_SRC_X);
        m->src[CX_WII_2] = BIT(CX_SRC_Y);
        m->src[CX_WII_MINUS] = BIT(CX_SRC_LTHUMB);
    }
    m->src[CX_WII_PLUS] = BIT(CX_SRC_START);
    m->src[CX_WII_HOME] = BIT(CX_SRC_RTHUMB);
    m->src[CX_WII_UP] = BIT(CX_SRC_DUP) | BIT(CX_SRC_LUP);
    m->src[CX_WII_DOWN] = BIT(CX_SRC_DDOWN) | BIT(CX_SRC_LDOWN);
    m->src[CX_WII_LEFT] = BIT(CX_SRC_DLEFT) | BIT(CX_SRC_LLEFT);
    m->src[CX_WII_RIGHT] = BIT(CX_SRC_DRIGHT) | BIT(CX_SRC_LRIGHT);
    m->src[CX_WII_SHAKE] = BIT(CX_SRC_RB);
    m->src[CX_WII_NC] = BIT(CX_SRC_LB);
    m->src[CX_WII_NZ] = BIT(CX_SRC_LT);
    m->src[CX_WII_NSHAKE] = BIT(CX_SRC_B);
    m->src[CX_WII_CC_B] = BIT(CX_SRC_A);
    m->src[CX_WII_CC_A] = BIT(CX_SRC_B);
    m->src[CX_WII_CC_Y] = BIT(CX_SRC_X);
    m->src[CX_WII_CC_X] = BIT(CX_SRC_Y);
    m->src[CX_WII_CC_L] = BIT(CX_SRC_LT);
    m->src[CX_WII_CC_R] = BIT(CX_SRC_RT);
    m->src[CX_WII_CC_ZL] = BIT(CX_SRC_LB);
    m->src[CX_WII_CC_ZR] = BIT(CX_SRC_RB);
    m->src[CX_WII_CC_PLUS] = BIT(CX_SRC_START);
    m->src[CX_WII_CC_MINUS] = BIT(CX_SRC_LTHUMB);
    m->src[CX_WII_CC_HOME] = BIT(CX_SRC_RTHUMB);
    m->src[CX_WII_CC_UP] = BIT(CX_SRC_DUP);
    m->src[CX_WII_CC_DOWN] = BIT(CX_SRC_DDOWN);
    m->src[CX_WII_CC_LEFT] = BIT(CX_SRC_DLEFT);
    m->src[CX_WII_CC_RIGHT] = BIT(CX_SRC_DRIGHT);
    m->stick = CX_STICK_RIGHT;
    m->cstick = CX_STICK_LEFT;
    m->tilt = CX_STICK_NONE;
    m->deadzone = CX_PAD_DEADZONE_DEFAULT;
    m->range = CX_PAD_RANGE_DEFAULT;
}

int cx_wiimap_is_default(const CxPadMap *m, int sideways)
{
    CxPadMap d;
    int i;
    cx_wiimap_default(&d, sideways);
    for (i = 0; i < CX_WII_SLOTS; i++)
        if (m->src[i] != d.src[i]) return 0;
    return m->stick == d.stick && m->cstick == d.cstick && m->invert == d.invert && m->ptrAbs == d.ptrAbs && m->tilt == d.tilt;
}

static u8 wii_axis(int v, int dead)
{
    int a = v < 0 ? -v : v, r;
    if (a <= dead) return 128;
    r = (a - dead) * 127 / (32767 - dead);
    if (r > 127) r = 127;
    return (u8)(v < 0 ? 128 - r : 128 + r);
}

static s16 tilt_axis(int v, int dead)
{
    int a = v < 0 ? -v : v, r;
    if (a <= dead) return 0;
    r = (a - dead) * 32767 / (32767 - dead);
    if (r > 32767) r = 32767;
    return (s16)(v < 0 ? -r : r);
}

static void wii_stick(const CxPadInput *in, int which, int dead, u8 *x, u8 *y)
{
    *x = *y = 128;
    if (which == CX_STICK_LEFT) *x = wii_axis(in->lx, dead), *y = wii_axis(in->ly, dead);
    else if (which == CX_STICK_RIGHT) *x = wii_axis(in->rx, dead), *y = wii_axis(in->ry, dead);
}

void cx_wiimap_apply(const CxPadMap *m, const CxPadInput *in, int ext, CxWiiInput *out)
{
    u32 active = cx_padmap_sources(in), r = 0;
    int i, dead = m->deadzone > 0 ? m->deadzone : CX_PAD_DEADZONE_DEFAULT;
    if (m->stick == CX_STICK_LEFT || (ext == CX_WII_EXT_NUNCHUK && m->cstick == CX_STICK_LEFT))
        active &= ~(BIT(CX_SRC_LUP) | BIT(CX_SRC_LDOWN) | BIT(CX_SRC_LLEFT) | BIT(CX_SRC_LRIGHT));
    if (m->stick == CX_STICK_RIGHT || (ext == CX_WII_EXT_NUNCHUK && m->cstick == CX_STICK_RIGHT))
        active &= ~(BIT(CX_SRC_RUP) | BIT(CX_SRC_RDOWN) | BIT(CX_SRC_RLEFT) | BIT(CX_SRC_RRIGHT));
    if (ext != CX_WII_EXT_CLASSIC && m->tilt == CX_STICK_LEFT)
        active &= ~(BIT(CX_SRC_LUP) | BIT(CX_SRC_LDOWN) | BIT(CX_SRC_LLEFT) | BIT(CX_SRC_LRIGHT));
    if (ext != CX_WII_EXT_CLASSIC && m->tilt == CX_STICK_RIGHT)
        active &= ~(BIT(CX_SRC_RUP) | BIT(CX_SRC_RDOWN) | BIT(CX_SRC_RLEFT) | BIT(CX_SRC_RRIGHT));
    for (i = 0; i < CX_WII_SLOTS; i++)
        if (m->src[i] & active) r |= BIT(i);
    if (ext == CX_WII_EXT_CLASSIC) r &= ~(BIT(CX_WII_COUNT) - 1);
    memset(out, 0, sizeof(*out));
    out->valid = 1;
    out->buttons = r;
    out->ext = ext;
    if (m->stick == CX_STICK_LEFT) out->px = in->lx, out->py = in->ly;
    else if (m->stick == CX_STICK_RIGHT) out->px = in->rx, out->py = in->ry;
    if ((out->px < 0 ? -out->px : out->px) < dead && (out->py < 0 ? -out->py : out->py) < dead) out->px = out->py = 0;
    if (m->invert & CX_INVERT_X) out->px = (s16)(out->px == -32768 ? 32767 : -out->px);
    if (m->invert & CX_INVERT_Y) out->py = (s16)(out->py == -32768 ? 32767 : -out->py);
    wii_stick(in, m->cstick, dead, &out->nx, &out->ny);
    wii_stick(in, CX_STICK_LEFT, dead, &out->lx, &out->ly);
    wii_stick(in, CX_STICK_RIGHT, dead, &out->rx, &out->ry);
    out->lt = in->lt;
    out->rt = in->rt;
    out->ptrAbs = (u8)(m->ptrAbs != 0);
    if (ext != CX_WII_EXT_CLASSIC && (m->tilt == CX_STICK_LEFT || m->tilt == CX_STICK_RIGHT))
    {
        out->tx = tilt_axis(m->tilt == CX_STICK_LEFT ? in->lx : in->rx, dead);
        out->ty = tilt_axis(m->tilt == CX_STICK_LEFT ? in->ly : in->ry, dead);
    }
}

const char *cx_wiimap_name(int b) { return b >= 0 && b < CX_WII_SLOTS ? s_wii[b].name : ""; }
const char *cx_wiimap_label(int b) { return b >= 0 && b < CX_WII_SLOTS ? s_wii[b].label : ""; }
const char *cx_wiimap_ext_name(int ext) { return ext >= 0 && ext < CX_WII_EXT_COUNT ? s_wiiExt[ext] : "none"; }

int cx_wiimap_ext_parse(const char *value)
{
    int i;
    for (i = 0; i < CX_WII_EXT_COUNT; i++)
        if (!strcmp(value, s_wiiExt[i])) return i;
    return -1;
}

int cx_wiimap_parse_key(CxPadMap *m, const char *key, const char *value, int sideways)
{
    int i, v;
    if (strncmp(key, "wmap", 4)) return 0;
    if (!strcmp(key, "wmap"))
    {
        if (!strcmp(value, "default")) cx_wiimap_default(m, sideways);
        return 1;
    }
    if (key[4] != '_') return 0;
    key += 5;
    if (!strcmp(key, "pointer"))
    {
        if (parse_stick(value, &v) && v != CX_STICK_DPAD) m->stick = v;
        return 1;
    }
    if (!strcmp(key, "nstick"))
    {
        if (parse_stick(value, &v) && v != CX_STICK_DPAD) m->cstick = v;
        return 1;
    }
    if (!strcmp(key, "tilt"))
    {
        if (parse_stick(value, &v) && v != CX_STICK_DPAD) m->tilt = v;
        return 1;
    }
    if (!strcmp(key, "pointer_mode"))
    {
        if (!strcmp(value, "absolute")) m->ptrAbs = 1;
        else if (!strcmp(value, "relative")) m->ptrAbs = 0;
        return 1;
    }
    if (!strcmp(key, "invert"))
    {
        if (!strcmp(value, "none")) m->invert = 0;
        else if (!strcmp(value, "x")) m->invert = CX_INVERT_X;
        else if (!strcmp(value, "y")) m->invert = CX_INVERT_Y;
        else if (!strcmp(value, "xy")) m->invert = CX_INVERT_X | CX_INVERT_Y;
        return 1;
    }
    for (i = 0; i < CX_WII_SLOTS; i++)
        if (!strcmp(key, s_wii[i].name))
        {
            cx_padmap_parse_sources(value, &m->src[i]);
            return 1;
        }
    return 0;
}

int cx_padmap_parse_key(CxPadMap *m, const char *key, const char *value)
{
    int i;
    if (strncmp(key, "map", 3)) return 0;
    if (!strcmp(key, "map"))
    {
        if (!strcmp(value, "default")) cx_padmap_default(m);
        return 1;
    }
    if (key[3] != '_') return 0;
    key += 4;
    if (!strcmp(key, "stick")) { parse_stick(value, &m->stick); return 1; }
    if (!strcmp(key, "cstick"))
    {
        int v;
        if (parse_stick(value, &v) && v != CX_STICK_DPAD) m->cstick = v;
        return 1;
    }
    if (!strcmp(key, "invert"))
    {
        if (!strcmp(value, "none")) m->invert = 0;
        else if (!strcmp(value, "x")) m->invert = CX_INVERT_X;
        else if (!strcmp(value, "y")) m->invert = CX_INVERT_Y;
        else if (!strcmp(value, "xy")) m->invert = CX_INVERT_X | CX_INVERT_Y;
        return 1;
    }
    if (!strcmp(key, "deadzone")) { parse_int(value, 0, 32000, &m->deadzone); return 1; }
    if (!strcmp(key, "range")) { parse_int(value, 50, 150, &m->range); return 1; }
    for (i = 0; i < CX_GC_COUNT; i++)
        if (!strcmp(key, s_gc[i].name))
        {
            cx_padmap_parse_sources(value, &m->src[i]);
            return 1;
        }
    return 0;
}
