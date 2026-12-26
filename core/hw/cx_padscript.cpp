// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_padscript.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cx_hw.h"

static void fail(char *err, u32 size, const char *fmt, ...)
{
    va_list ap;
    if (!err || !size) return;
    va_start(ap, fmt);
#if defined(_MSC_VER) && _MSC_VER < 1900
    _vsnprintf(err, size - 1, fmt, ap);
#else
    vsnprintf(err, size - 1, fmt, ap);
#endif
    va_end(ap);
    err[size - 1] = 0;
}

static const struct
{
    const char *name;
    u16 bit;
} s_keys[] = {
    { "LEFT", 0x0001 }, { "RIGHT", 0x0002 }, { "DOWN", 0x0004 }, { "UP", 0x0008 }, { "Z", 0x0010 },
    { "R", 0x0020 }, { "L", 0x0040 }, { "A", 0x0100 }, { "B", 0x0200 }, { "X", 0x0400 }, { "Y", 0x0800 },
    { "START", 0x1000 }, { "HOME", 0x8000 },
};

static int parse_keys(CxPadEvent *e, const char *k, size_t len, char *err, u32 errSize)
{
    while (len)
    {
        size_t n = 0, i;
        char tok[16];
        while (n < len && k[n] != '+') n++;
        if (n >= sizeof(tok))
        {
            fail(err, errSize, "key too long");
            return -1;
        }
        memcpy(tok, k, n);
        tok[n] = 0;
        if (!strcmp(tok, "-") || !n)
            ;
        else if (tok[1] == 'X' && tok[2] == '=' && (tok[0] == 'S' || tok[0] == 'C'))
            *(tok[0] == 'S' ? &e->stickX : &e->cX) = (u8)atoi(tok + 3);
        else if (tok[1] == 'Y' && tok[2] == '=' && (tok[0] == 'S' || tok[0] == 'C'))
            *(tok[0] == 'S' ? &e->stickY : &e->cY) = (u8)atoi(tok + 3);
        else
        {
            for (i = 0; i < sizeof(s_keys) / sizeof(s_keys[0]); i++)
                if (!strcmp(tok, s_keys[i].name)) break;
            if (i == sizeof(s_keys) / sizeof(s_keys[0]))
            {
                fail(err, errSize, "unknown key '%s'", tok);
                return -1;
            }
            e->buttons |= s_keys[i].bit;
        }
        k += n;
        len -= n;
        if (len)
        {
            k++;
            len--;
        }
    }
    return 0;
}

int cx_padscript_parse(CxPadScript *s, const char *text, char *err, u32 errSize)
{
    const char *p = text;
    s->count = 0;
    if (err && errSize) err[0] = 0;
    while (*p)
    {
        const char *colon, *end;
        CxPadEvent e;
        char *num;
        while (*p == ';' || *p == ' ' || *p == ',' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        if (!*p) break;
        end = p;
        while (*end && *end != ';' && *end != ' ' && *end != ',' && *end != '\t' && *end != '\r' && *end != '\n') end++;
        colon = (const char *)memchr(p, ':', (size_t)(end - p));
        if (!colon)
        {
            fail(err, errSize, "event without ':' at '%.12s'", p);
            return -1;
        }
        memset(&e, 0, sizeof(e));
        e.stickX = e.stickY = e.cX = e.cY = 0x80;
        e.frame = (u32)strtoul(p, &num, 10);
        if (num != colon)
        {
            fail(err, errSize, "bad frame number at '%.12s'", p);
            return -1;
        }
        if (parse_keys(&e, colon + 1, (size_t)(end - colon - 1), err, errSize)) return -1;
        if (s->count == CX_PADSCRIPT_MAX)
        {
            fail(err, errSize, "more than %d events", CX_PADSCRIPT_MAX);
            return -1;
        }
        if (s->count && e.frame < s->ev[s->count - 1].frame)
        {
            fail(err, errSize, "frames must not go back (%u)", e.frame);
            return -1;
        }
        s->ev[s->count++] = e;
        p = end;
    }
    return 0;
}

void cx_padscript_apply(const CxPadScript *s, u64 frame, CxPadState *pad)
{
    const CxPadEvent *e = NULL;
    u32 i;
    for (i = 0; i < s->count && s->ev[i].frame <= frame; i++) e = &s->ev[i];
    if (!e) return;
    pad->buttons = e->buttons;
    pad->stickX = e->stickX;
    pad->stickY = e->stickY;
    pad->cX = e->cX;
    pad->cY = e->cY;
    pad->trigL = (e->buttons & 0x0040) ? 255 : 0;
    pad->trigR = (e->buttons & 0x0020) ? 255 : 0;
    pad->analogA = (e->buttons & 0x0100) ? 255 : 0;
    pad->analogB = (e->buttons & 0x0200) ? 255 : 0;
}
