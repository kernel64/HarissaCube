// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_game_names.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>
#if !defined(_MSC_VER)
#include <strings.h>
#define _snprintf snprintf
#define _strnicmp strncasecmp
#endif

enum { NAME_MAX_FATX = 42 };

static size_t clean_name(const char *in, char *tmp, size_t size)
{
    const char *base = in, *p;
    size_t n = 0;
    for (p = in; *p; p++)
        if (*p == '/' || *p == '\\') base = p + 1;
    for (p = base; *p && n < size - 1; p++)
    {
        unsigned char ch = (unsigned char)*p;
        tmp[n++] = (ch < 32 || ch > 126 || strchr("<>:\"|*?,+;=", ch)) ? '_' : (char)ch;
    }
    tmp[n] = 0;
    return n;
}

static size_t ext_len(const char *s, size_t n)
{
    const char *dot = strrchr(s, '.');
    if (!dot || (size_t)(s + n - dot) > 6) return 0;
    return (size_t)(s + n - dot);
}

void cx_fatx_name_v1(const char *in, char *out, size_t size, size_t reserve)
{
    char tmp[256];
    size_t n = clean_name(in, tmp, sizeof(tmp)), ext, keep;
    const char *dot = strrchr(tmp, '.');
    ext = dot ? strlen(dot) : 0;
    keep = n > NAME_MAX_FATX - reserve ? NAME_MAX_FATX - reserve - ext : n - ext;
    if (keep + ext + 1 > size) keep = size - ext - 1;
    memcpy(out, tmp, keep);
    memcpy(out + keep, dot ? dot : "", ext + 1);
}

static int is_language_group(const char *open, const char *close)
{
    const char *p = open + 1;
    int codes = 0;
    while (p < close)
    {
        if (p + 2 > close || !isupper((unsigned char)p[0]) || !islower((unsigned char)p[1])) return 0;
        codes++;
        p += 2;
        if (p == close) break;
        if (*p != ',' && *p != '_') return 0;
        p++;
    }
    return codes >= 2;
}

static size_t drop_languages(char *s)
{
    char *open = s;
    while ((open = strchr(open, '(')) != NULL)
    {
        char *close = strchr(open, ')');
        if (!close) break;
        if (is_language_group(open, close))
        {
            char *from = open > s && open[-1] == ' ' ? open - 1 : open;
            memmove(from, close + 1, strlen(close + 1) + 1);
            open = from;
        }
        else
            open = close + 1;
    }
    return strlen(s);
}

void cx_fatx_name(const char *in, char *out, size_t size, size_t reserve)
{
    char tmp[256], body[256], ext[8], tail[64], head[256], name[256];
    size_t n = clean_name(in, tmp, sizeof(tmp)), e = ext_len(tmp, n), limit = NAME_MAX_FATX - reserve, bodyLen, tailAt, k;
    unsigned hash = 2166136261u;
    if (n <= limit)
    {
        _snprintf(out, size, "%s", tmp);
        out[size - 1] = 0;
        return;
    }
    memcpy(ext, tmp + n - e, e + 1);
    memcpy(body, tmp, n - e);
    body[n - e] = 0;
    bodyLen = drop_languages(body);
    if (bodyLen + e <= limit)
    {
        _snprintf(out, size, "%s%s", body, ext);
        out[size - 1] = 0;
        return;
    }
    tailAt = bodyLen;
    for (;;)
    {
        size_t at = tailAt, open;
        while (at > 0 && body[at - 1] == ' ') at--;
        if (at == 0 || body[at - 1] != ')') break;
        open = at - 1;
        while (open > 0 && body[open] != '(') open--;
        if (body[open] != '(' || bodyLen - open > 20) break;
        tailAt = open;
    }
    _snprintf(tail, sizeof(tail), "%s", body + tailAt);
    tail[sizeof(tail) - 1] = 0;
    for (k = 0; k < tailAt; k++) head[k] = body[k];
    head[tailAt] = 0;
    while (tailAt > 0 && head[tailAt - 1] == ' ') head[--tailAt] = 0;
    for (k = 0; k < n; k++) hash = (hash ^ (unsigned char)tmp[k]) * 16777619u;
    {
        size_t room = limit - e - 5 - (tail[0] ? strlen(tail) + 1 : 0);
        if ((long)room < 4)
        {
            tail[0] = 0;
            room = limit - e - 5;
        }
        if (strlen(head) > room) head[room] = 0;
        k = strlen(head);
        while (k > 0 && head[k - 1] == ' ') head[--k] = 0;
        _snprintf(name, sizeof(name), "%s~%04X%s%s%s", head, (hash ^ (hash >> 16)) & 0xFFFF, tail[0] ? " " : "", tail, ext);
        name[sizeof(name) - 1] = 0;
    }
    _snprintf(out, size, "%s", name);
    out[size - 1] = 0;
}

int cx_name_disc(const char *name, char *stem, size_t stemSize)
{
    char tmp[256];
    const char *base = name, *p;
    size_t n, e, k, o;
    int disc = -1;
    char *g, *end;
    for (p = name; *p; p++)
        if (*p == '/' || *p == '\\') base = p + 1;
    _snprintf(tmp, sizeof(tmp), "%s", base);
    tmp[sizeof(tmp) - 1] = 0;
    n = strlen(tmp);
    e = ext_len(tmp, n);
    tmp[n - e] = 0;
    for (g = tmp; (g = strchr(g, '(')) != NULL; g++)
    {
        if ((_strnicmp(g + 1, "Disc ", 5) && _strnicmp(g + 1, "Disk ", 5)) || !isdigit((unsigned char)g[6])) continue;
        disc = 0;
        for (end = g + 6; isdigit((unsigned char)*end); end++) disc = disc * 10 + (*end - '0');
        if (*end != ')' || disc < 1)
        {
            disc = -1;
            continue;
        }
        disc--;
        memmove(g, end + 1, strlen(end + 1) + 1);
        break;
    }
    if (!stem || !stemSize) return disc;
    drop_languages(tmp);
    for (k = 0, o = 0; tmp[k] && o + 1 < stemSize; k++)
    {
        char c = (char)tolower((unsigned char)tmp[k]);
        if (c == '_') c = ' ';
        if (c == ' ' && (o == 0 || stem[o - 1] == ' ')) continue;
        stem[o++] = c;
    }
    while (o > 0 && stem[o - 1] == ' ') o--;
    stem[o] = 0;
    return disc;
}
