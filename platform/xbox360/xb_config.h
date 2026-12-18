// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#ifndef XB_CONFIG_H
#define XB_CONFIG_H

#include "../../core/common/cx_types.h"
#include "../../core/hw/cx_padmap.h"

struct Config
{
    int jit;
    int audioMs;
    int showFps;
    int debugPanel;
    int stretch;
    int widescreen;
    int zoom;
    int offsetX, offsetY;
    int brightness;
    int vsync;
    int fps30;
    int cpuClock;
    int rtSkip;
    int discSpeed;
    int texFilter;
    int filter;
    int fxaa;
    int sharpen;
    int blur;
    int screen;
    int stateSlot;
    int rumble;
    int artDownload;
    int logMode;
    int listFilter;
    int listView;
    char lang[8];
    CxPadMap padMap[4];
    int wiiSideways;
    CxPadMap wiiMap[4];
    int wiiExt[4];
    int wiiExtAuto[4];
};
extern int g_cfgAutoExt;
extern int g_cfgFps30Avail;

void ConfigDefaults(Config *c);
int ConfigParseFile(Config *c, const char *path);
void ConfigNormalize(Config *c);
int ConfigWriteMenuKeys(const Config *c, const char *path, int withLang);
int ConfigWriteLang(const char *path, const char *code);
int ConfigWriteKey(const char *path, const char *key, const char *value);
int ConfigLogMode(const char *v);
const char *ConfigLogName(int mode);
int ConfigListFilter(const char *v);
const char *ConfigListName(int filter);
int ConfigListView(const char *v);
const char *ConfigViewName(int view);
int ConfigDiscSpeed(const char *v);

#endif
