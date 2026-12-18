// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "xb_config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void trim(char *s)
{
    size_t n = strlen(s);
    while (n && (s[n - 1] == '\r' || s[n - 1] == '\n' || s[n - 1] == ' ' || s[n - 1] == '\t')) s[--n] = 0;
}

int g_cfgAutoExt;
int g_cfgFps30Avail;

void ConfigDefaults(Config *c)
{
    int i;
    memset(c, 0, sizeof(*c));
    c->jit = 1;
    c->audioMs = 150;
    c->showFps = 0;
    c->debugPanel = 0;
    c->stretch = 0;
    c->zoom = 100;
    c->filter = 0;
    c->brightness = 0;
    c->vsync = 1;
    c->texFilter = c->fxaa = c->sharpen = c->blur = c->screen = 0;
    c->stateSlot = 1;
    c->rumble = 1;
    c->artDownload = 1;
    c->logMode = 2;
    for (i = 0; i < 4; i++) cx_padmap_default(&c->padMap[i]);
    c->wiiSideways = 1;
    for (i = 0; i < 4; i++) cx_wiimap_default(&c->wiiMap[i], 1);
    for (i = 0; i < 4; i++) c->wiiExtAuto[i] = 1;
}

static void set_wii_ext(Config *c, int i, const char *v)
{
    int e = cx_wiimap_ext_parse(v);
    if (!strcmp(v, "auto"))
    {
        c->wiiExtAuto[i] = 1;
        c->wiiExt[i] = g_cfgAutoExt;
    }
    else if (e >= 0)
    {
        c->wiiExtAuto[i] = 0;
        c->wiiExt[i] = e;
    }
}

int ConfigParseFile(Config *c, const char *path)
{
    char line[512];
    size_t pl = strlen(path);
    int testIni = pl >= 15 && !strcmp(path + pl - 15, "harissacube.ini");
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    while (fgets(line, sizeof(line), f))
    {
        char *eq = strchr(line, '=');
        trim(line);
        if (line[0] == '#' || line[0] == ';' || !eq) continue;
        *eq = 0;
        if (!strcmp(line, "cpu")) c->jit = strcmp(eq + 1, "interp") != 0;
        else if (!strcmp(line, "jit")) c->jit = atoi(eq + 1) != 0;
        else if (!strcmp(line, "audioms")) c->audioMs = atoi(eq + 1);
        else if (!strcmp(line, "showfps")) c->showFps = atoi(eq + 1);
        else if (!strcmp(line, "debug")) c->debugPanel = atoi(eq + 1) != 0;
        else if (!strcmp(line, "stretch")) c->stretch = atoi(eq + 1);
        else if (!strcmp(line, "widescreen")) c->widescreen = atoi(eq + 1);
        else if (!strcmp(line, "zoom")) c->zoom = atoi(eq + 1);
        else if (!strcmp(line, "posx")) c->offsetX = atoi(eq + 1);
        else if (!strcmp(line, "posy")) c->offsetY = atoi(eq + 1);
        else if (!strcmp(line, "filter")) c->filter = atoi(eq + 1);
        else if (!strcmp(line, "brightness")) c->brightness = atoi(eq + 1);
        else if (!strcmp(line, "vsync")) c->vsync = atoi(eq + 1);
        else if (!strcmp(line, "fps30")) c->fps30 = atoi(eq + 1) != 0;
        else if (!strcmp(line, "rtskip")) c->rtSkip = atoi(eq + 1);
        else if (!strcmp(line, "cpuclock")) c->cpuClock = atoi(eq + 1);
        else if (!strcmp(line, "discspeed")) { int m = ConfigDiscSpeed(eq + 1); if (m >= 0) c->discSpeed = m; }
        else if (!strcmp(line, "texfilter")) c->texFilter = atoi(eq + 1);
        else if (!strcmp(line, "fxaa")) c->fxaa = atoi(eq + 1);
        else if (!strcmp(line, "sharpen")) c->sharpen = atoi(eq + 1);
        else if (!strcmp(line, "blur")) c->blur = atoi(eq + 1);
        else if (!strcmp(line, "screen")) c->screen = atoi(eq + 1);
        else if (!strcmp(line, "stateslot")) c->stateSlot = atoi(eq + 1);
        else if (!strcmp(line, "artdownload")) c->artDownload = atoi(eq + 1) != 0;
        else if (!strcmp(line, "log")) { int m = ConfigLogMode(eq + 1); if (m >= 0) c->logMode = m; }
        else if (!strcmp(line, "list")) { int m = ConfigListFilter(eq + 1); if (m >= 0) c->listFilter = m; }
        else if (!strcmp(line, "view")) { int m = ConfigListView(eq + 1); if (m >= 0) c->listView = m; }
        else if (!strcmp(line, "rumble")) c->rumble = atoi(eq + 1);
        else if (!strcmp(line, "lang")) { strncpy(c->lang, eq + 1, sizeof(c->lang) - 1); c->lang[sizeof(c->lang) - 1] = 0; }
        else if (!strncmp(line, "map", 3)) cx_padmap_parse_key(&c->padMap[0], line, eq + 1);
        else if (line[0] == 'p' && line[1] >= '2' && line[1] <= '4' && line[2] == '_' && !strncmp(line + 3, "map", 3))
            cx_padmap_parse_key(&c->padMap[line[1] - '1'], line + 3, eq + 1);
        else if (!strcmp(line, "wii_sideways")) c->wiiSideways = atoi(eq + 1) != 0;
        else if (!strcmp(line, "wii_acc") || (testIni && !strcmp(line, "wii_ext"))) set_wii_ext(c, 0, eq + 1);
        else if (line[0] == 'p' && line[1] >= '2' && line[1] <= '4' && !strcmp(line + 2, "_wii_acc")) set_wii_ext(c, line[1] - '1', eq + 1);
        else if (!strncmp(line, "wmap", 4))
            cx_wiimap_parse_key(&c->wiiMap[0], line, eq + 1, c->wiiSideways && c->wiiExt[0] == CX_WII_EXT_NONE);
        else if (line[0] == 'p' && line[1] >= '2' && line[1] <= '4' && line[2] == '_' && !strncmp(line + 3, "wmap", 4))
            cx_wiimap_parse_key(&c->wiiMap[line[1] - '1'], line + 3, eq + 1,
                                c->wiiSideways && c->wiiExt[line[1] - '1'] == CX_WII_EXT_NONE);
    }
    fclose(f);
    ConfigNormalize(c);
    return 1;
}

void ConfigNormalize(Config *c)
{
    if (c->audioMs < 50) c->audioMs = 50;
    if (c->audioMs > 500) c->audioMs = 500;
    if (c->showFps < 0 || c->showFps > 3) c->showFps = 0;
    c->stretch = c->stretch ? 1 : 0;
    c->widescreen = c->widescreen ? 1 : 0;
    if (c->widescreen) c->stretch = 1;
    if (c->zoom < 80) c->zoom = 80;
    if (c->zoom > 140) c->zoom = 140;
    if (c->offsetX < -160) c->offsetX = -160;
    if (c->offsetX > 160) c->offsetX = 160;
    if (c->offsetY < -120) c->offsetY = -120;
    if (c->offsetY > 120) c->offsetY = 120;
    if (c->brightness < 0 || c->brightness > 2) c->brightness = 0;
    if (c->vsync < 0 || c->vsync > 2) c->vsync = 1;
    if (c->rtSkip < -1 || c->rtSkip > 9) c->rtSkip = 0;
    if (c->cpuClock < 0 || c->cpuClock > 100) c->cpuClock = 0;
    else if (c->cpuClock && c->cpuClock < 10) c->cpuClock = 10;
    if (c->logMode < 0 || c->logMode > 2) c->logMode = 2;
    c->discSpeed = c->discSpeed == 1 ? 1 : 0;
    if (c->listFilter < 0 || c->listFilter > 2) c->listFilter = 0;
    if (c->listView < 0 || c->listView > 1) c->listView = 0;
    if (c->texFilter < 0 || c->texFilter > 2) c->texFilter = 0;
    c->filter = c->filter ? 1 : 0;
    c->fxaa = c->fxaa ? 1 : 0;
    if (c->sharpen < 0 || c->sharpen > 2) c->sharpen = 0;
    if (c->blur < 0 || c->blur > 2) c->blur = 0;
    if (c->screen < 0 || c->screen > 5) c->screen = 0;
    if (c->sharpen && c->blur) c->blur = 0;
    if (c->screen == 2 || c->screen == 3) c->fxaa = c->sharpen = c->blur = 0;
    if (c->stateSlot < 1 || c->stateSlot > 9) c->stateSlot = 1;
    c->wiiSideways = c->wiiSideways ? 1 : 0;
    {
        int i;
        for (i = 0; i < 4; i++)
        {
            int side;
            if (c->wiiExtAuto[i]) c->wiiExt[i] = g_cfgAutoExt;
            if (c->wiiExt[i] < 0 || c->wiiExt[i] >= CX_WII_EXT_COUNT) c->wiiExt[i] = CX_WII_EXT_NONE;
            side = c->wiiSideways && c->wiiExt[i] == CX_WII_EXT_NONE;
            if (cx_wiimap_is_default(&c->wiiMap[i], !side)) cx_wiimap_default(&c->wiiMap[i], side);
        }
    }
}

int ConfigWriteMenuKeys(const Config *c, const char *path, int withLang)
{
    FILE *f = fopen(path, "w");
    int i;
    if (!f) return 0;
    fprintf(f, "# Written by the HarissaCube menu\ncpu=%s\naudioms=%d\nshowfps=%d\n", c->jit ? "jit" : "interp", c->audioMs, c->showFps);
    fprintf(f, "stretch=%d\nzoom=%d\nposx=%d\nposy=%d\nbrightness=%d\nvsync=%d\nrumble=%d\n", c->stretch, c->zoom, c->offsetX,
            c->offsetY, c->brightness, c->vsync, c->rumble);
    fprintf(f, "widescreen=%d\nartdownload=%d\ndebug=%d\nfps30=%d\nrtskip=%d\ncpuclock=%d\n", c->widescreen, c->artDownload, c->debugPanel,
            c->fps30, c->rtSkip, c->cpuClock);
    fprintf(f, "discspeed=%s\n", c->discSpeed ? "accurate" : "fast");
    fprintf(f, "texfilter=%d\nfilter=%d\nfxaa=%d\nsharpen=%d\nblur=%d\nscreen=%d\n", c->texFilter, c->filter, c->fxaa, c->sharpen,
            c->blur, c->screen);
    for (i = 0; i < 4; i++)
    {
        static const char *const sticks[CX_STICK_COUNT] = { "left", "right", "dpad", "none" };
        const CxPadMap *m = &c->padMap[i];
        char pre[8];
        int k;
        pre[0] = 0;
        if (i) sprintf(pre, "p%d_", i + 1);
        fprintf(f, "%smap=default\n", pre);
        if (cx_padmap_is_default(m)) continue;
        for (k = 0; k < CX_GC_COUNT; k++)
        {
            char src[256];
            cx_padmap_format_sources(m->src[k], src, sizeof(src));
            fprintf(f, "%smap_%s=%s\n", pre, cx_padmap_gc_name(k), src);
        }
        fprintf(f, "%smap_stick=%s\n%smap_cstick=%s\n%smap_deadzone=%d\n%smap_range=%d\n", pre,
                sticks[m->stick >= 0 && m->stick < CX_STICK_COUNT ? m->stick : 0], pre,
                sticks[m->cstick >= 0 && m->cstick < CX_STICK_COUNT ? m->cstick : 1], pre, m->deadzone, pre, m->range);
        fprintf(f, "%smap_invert=%s\n", pre, m->invert == 3 ? "xy" : m->invert == 2 ? "y" : m->invert == 1 ? "x" : "none");
    }
    fprintf(f, "wii_sideways=%d\n", c->wiiSideways);
    for (i = 0; i < 4; i++)
    {
        const CxPadMap *m = &c->wiiMap[i];
        char pre[8];
        int k;
        pre[0] = 0;
        if (i) sprintf(pre, "p%d_", i + 1);
        fprintf(f, "%swii_acc=%s\n%swmap=default\n", pre, c->wiiExtAuto[i] ? "auto" : cx_wiimap_ext_name(c->wiiExt[i]), pre);
        if (cx_wiimap_is_default(m, c->wiiSideways && c->wiiExt[i] == CX_WII_EXT_NONE)) continue;
        for (k = 0; k < CX_WII_SLOTS; k++)
        {
            char src[256];
            cx_padmap_format_sources(m->src[k], src, sizeof(src));
            fprintf(f, "%swmap_%s=%s\n", pre, cx_wiimap_name(k), src);
        }
        {
            static const char *const sticks[CX_STICK_COUNT] = { "left", "right", "dpad", "none" };
            fprintf(f, "%swmap_pointer=%s\n%swmap_nstick=%s\n", pre,
                    sticks[m->stick >= 0 && m->stick < CX_STICK_COUNT ? m->stick : 1], pre,
                    sticks[m->cstick >= 0 && m->cstick < CX_STICK_COUNT ? m->cstick : 0]);
            fprintf(f, "%swmap_invert=%s\n", pre, m->invert == 3 ? "xy" : m->invert == 2 ? "y" : m->invert == 1 ? "x" : "none");
            fprintf(f, "%swmap_pointer_mode=%s\n", pre, m->ptrAbs ? "absolute" : "relative");
            fprintf(f, "%swmap_tilt=%s\n", pre, m->tilt == CX_STICK_LEFT ? "left" : m->tilt == CX_STICK_RIGHT ? "right" : "none");
        }
    }
    if (withLang) fprintf(f, "log=%s\n", ConfigLogName(c->logMode));
    if (withLang) fprintf(f, "list=%s\n", ConfigListName(c->listFilter));
    if (withLang) fprintf(f, "view=%s\n", ConfigViewName(c->listView));
    if (withLang && c->lang[0]) fprintf(f, "lang=%s\n", c->lang);
    fclose(f);
    return 1;
}

int ConfigWriteKey(const char *path, const char *key, const char *value)
{
    static char in[16384], out[16384 + 64];
    size_t len = 0, used = 0, pos = 0, kl = strlen(key);
    int found = 0;
    FILE *f = fopen(path, "rb");
    if (f)
    {
        len = fread(in, 1, sizeof(in), f);
        fclose(f);
        if (len == sizeof(in)) return 0;
    }
    while (pos < len)
    {
        size_t end = pos;
        while (end < len && in[end] != '\n') end++;
        if (end < len) end++;
        if (end - pos > kl && !memcmp(in + pos, key, kl) && in[pos + kl] == '=')
        {
            if (!found) used += sprintf(out + used, "%s=%s\n", key, value);
            found = 1;
        }
        else
        {
            memcpy(out + used, in + pos, end - pos);
            used += end - pos;
            if (end == len && out[used - 1] != '\n') out[used++] = '\n';
        }
        pos = end;
    }
    if (!found) used += sprintf(out + used, "%s=%s\n", key, value);
    f = fopen(path, "wb");
    if (!f) return 0;
    if (fwrite(out, 1, used, f) != used)
    {
        fclose(f);
        return 0;
    }
    fclose(f);
    return 1;
}

int ConfigWriteLang(const char *path, const char *code) { return ConfigWriteKey(path, "lang", code); }

int ConfigLogMode(const char *v)
{
    if (!strcmp(v, "full") || !strcmp(v, "0")) return 0;
    if (!strcmp(v, "errors") || !strcmp(v, "1")) return 1;
    if (!strcmp(v, "off") || !strcmp(v, "2")) return 2;
    return -1;
}

const char *ConfigLogName(int mode) { return mode == 1 ? "errors" : mode == 2 ? "off" : "full"; }

int ConfigListFilter(const char *v)
{
    if (!_strnicmp(v, "all", 3)) return 0;
    if (!_strnicmp(v, "gc", 2)) return 1;
    if (!_strnicmp(v, "wii", 3)) return 2;
    return -1;
}

const char *ConfigListName(int filter) { return filter == 1 ? "gc" : filter == 2 ? "wii" : "all"; }

int ConfigListView(const char *v)
{
    if (!_strnicmp(v, "covers", 6) || !strcmp(v, "0")) return 0;
    if (!_strnicmp(v, "list", 4) || !strcmp(v, "1")) return 1;
    return -1;
}

const char *ConfigViewName(int view) { return view == 1 ? "list" : "covers"; }

int ConfigDiscSpeed(const char *v)
{
    if (!_strnicmp(v, "fast", 4) || !strcmp(v, "0")) return 0;
    if (!_strnicmp(v, "accurate", 8) || !strcmp(v, "1")) return 1;
    return -1;
}
