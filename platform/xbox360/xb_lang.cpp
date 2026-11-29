// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#define XB_LANG_DEFINE_TABLES
#include "xb_lang.h"

#include <string.h>
#include <xtl.h>

#include "../../core/hw/cx_padmap.h"

static int s_lang = LANG_EN;

const char *TrIn(int lang, int id)
{
    if (lang < 0 || lang >= LANG_COUNT) lang = LANG_EN;
    if (id < 0 || id >= T_COUNT) return "";
    return s_langText[lang][id];
}

const char *Tr(int id) { return TrIn(s_lang, id); }
int LangGet(void) { return s_lang; }
void LangSet(int lang) { s_lang = lang >= 0 && lang < LANG_COUNT ? lang : LANG_EN; }
int LangRtl(void) { return s_lang == LANG_AR; }
const char *LangCode(int lang) { return s_langCode[lang >= 0 && lang < LANG_COUNT ? lang : LANG_EN]; }

int LangFromCode(const char *code)
{
    int i;
    for (i = 0; i < LANG_COUNT; i++)
        if (!_stricmp(code, s_langCode[i])) return i;
    return -1;
}

int LangFromConsole(void)
{
    switch (XGetLanguage())
    {
    case XC_LANGUAGE_SPANISH: return LANG_ES;
    case XC_LANGUAGE_GERMAN: return LANG_DE;
    case XC_LANGUAGE_FRENCH: return LANG_FR;
    case XC_LANGUAGE_PORTUGUESE: return LANG_PT;
    case XC_LANGUAGE_RUSSIAN: return LANG_RU;
    }
    return LANG_EN;
}

const char *TrGc(int gc)
{
    switch (gc)
    {
    case CX_GC_DUP: return Tr(T_GC_DUP);
    case CX_GC_DDOWN: return Tr(T_GC_DDOWN);
    case CX_GC_DLEFT: return Tr(T_GC_DLEFT);
    case CX_GC_DRIGHT: return Tr(T_GC_DRIGHT);
    }
    return cx_padmap_gc_label(gc);
}

const char *TrSource(int src)
{
    switch (src)
    {
    case CX_SRC_DUP: return Tr(T_SRC_DUP);
    case CX_SRC_DDOWN: return Tr(T_SRC_DDOWN);
    case CX_SRC_DLEFT: return Tr(T_SRC_DLEFT);
    case CX_SRC_DRIGHT: return Tr(T_SRC_DRIGHT);
    case CX_SRC_LTHUMB: return Tr(T_SRC_LS);
    case CX_SRC_RTHUMB: return Tr(T_SRC_RS);
    case CX_SRC_LUP: return Tr(T_SRC_LUP);
    case CX_SRC_LDOWN: return Tr(T_SRC_LDOWN);
    case CX_SRC_LLEFT: return Tr(T_SRC_LLEFT);
    case CX_SRC_LRIGHT: return Tr(T_SRC_LRIGHT);
    case CX_SRC_RUP: return Tr(T_SRC_RUP);
    case CX_SRC_RDOWN: return Tr(T_SRC_RDOWN);
    case CX_SRC_RLEFT: return Tr(T_SRC_RLEFT);
    case CX_SRC_RRIGHT: return Tr(T_SRC_RRIGHT);
    }
    return cx_padmap_source_label(src);
}
