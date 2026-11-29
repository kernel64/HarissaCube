// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#ifndef CX_SCHED_H
#define CX_SCHED_H

#include "../common/cx_types.h"

enum CxEvent
{
    CX_EV_DEC = 0,
    CX_EV_VI,
    CX_EV_DI,
    CX_EV_SI,
    CX_EV_AI,
    CX_EV_DSP_INT,
    CX_EV_ARAM,
    CX_EV_AUDIO_DMA,
    CX_EV_PE,
    CX_EV_CARD_A,
    CX_EV_CARD_B,
    CX_EV_STOP,
    CX_EV_COUNT
};

#define CX_NEVER 0xFFFFFFFFFFFFFFFFull

struct CxScheduler
{
    u64 when[CX_EV_COUNT];
    u64 next;
};

void cx_sched_init(CxScheduler *s);
void cx_sched_set(CxScheduler *s, int ev, u64 when);
void cx_sched_cancel(CxScheduler *s, int ev);
int cx_sched_pop_due(CxScheduler *s, u64 now);

#endif
