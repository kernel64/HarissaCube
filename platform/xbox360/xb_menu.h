// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#ifndef XB_MENU_H
#define XB_MENU_H

#include <xtl.h>

#include "xb_config.h"

#define UI_MENU_MAX 16

struct UiMenu
{
    char title[128];
    char label[UI_MENU_MAX][96];
    char value[UI_MENU_MAX][64];
    int count, sel;
    char footer[192];
    int page;
};
enum { UI_PAGE_LIST = 0, UI_PAGE_CONTROLS };

void UiMenuClear(UiMenu *m, const char *title, const char *footer);
int UiMenuAdd(UiMenu *m, const char *label, const char *value);
void UiMenuDraw(const UiMenu *m);
void UiMenuNavigate(UiMenu *m, WORD down);

enum { SET_NONE = 0, SET_CHANGED, SET_BACK, SET_SAVE_ALL, SET_SAVE_GAME, SET_LANGUAGE, SET_ART_ALL };
void SettingsBuild(UiMenu *m, const Config *c, int perGame);
int SettingsInput(UiMenu *m, Config *c, int perGame, WORD down);
void SettingsSetLangFile(const char *path);
void SettingsScreen(IDirect3DDevice9 *dev, Config *c, const char *path);
extern int g_settingsTest;
extern int g_menuWiiGame;
extern int g_artAllAsked;

int LanguageScreen(IDirect3DDevice9 *dev, int initial, int firstStart);
void LanguageChange(Config *c, int lang);

void AboutDraw(void);
void AboutScreen(IDirect3DDevice9 *dev);

int ConfirmQuit(IDirect3DDevice9 *dev);

#endif
