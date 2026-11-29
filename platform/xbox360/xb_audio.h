// HarissaCube - GameCube and Wii emulator for the Xbox 360
// Copyright (C) 2026 Mohamed Aymen
// SPDX-License-Identifier: GPL-2.0-only
#ifndef XB_AUDIO_H
#define XB_AUDIO_H

#include "../../core/common/cx_types.h"

#define XB_AUDIO_DEFAULT_MS 500

int xb_audio_init(void);
void xb_audio_set_target_ms(int ms);
int xb_audio_target_ms(void);
void xb_audio_shutdown(void);
void xb_audio_set_stretch(int on);
void xb_audio_sink(void *user, const u8 *samples, u32 len, u32 rate);
void xb_audio_start_thread(int hw);
int xb_audio_queued_ms(void);

struct XbAudioStats { u32 buffers, underruns, fillMs, ratioPermille, playedHz, submittedHz, dropped; };
void xb_audio_stats(XbAudioStats *out, int reset);

#endif
