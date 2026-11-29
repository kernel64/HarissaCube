// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#include "cx_sched.h"

static void recompute(CxScheduler *s)
{
    int i;
    s->next = CX_NEVER;
    for (i = 0; i < CX_EV_COUNT; i++)
        if (s->when[i] < s->next) s->next = s->when[i];
}

void cx_sched_init(CxScheduler *s)
{
    int i;
    for (i = 0; i < CX_EV_COUNT; i++) s->when[i] = CX_NEVER;
    s->next = CX_NEVER;
}

void cx_sched_set(CxScheduler *s, int ev, u64 when)
{
    s->when[ev] = when;
    recompute(s);
}

void cx_sched_cancel(CxScheduler *s, int ev)
{
    s->when[ev] = CX_NEVER;
    recompute(s);
}

int cx_sched_pop_due(CxScheduler *s, u64 now)
{
    int i, best = -1;
    if (s->next > now) return -1;
    for (i = 0; i < CX_EV_COUNT; i++)
        if (s->when[i] <= now && (best < 0 || s->when[i] < s->when[best])) best = i;
    if (best >= 0)
    {
        s->when[best] = CX_NEVER;
        recompute(s);
    }
    return best;
}
