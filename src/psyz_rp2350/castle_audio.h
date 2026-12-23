/*
 * frank-castle — the sound output (audio.c), for the firmware's own code.
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * https://github.com/rh1tech/frank-castle
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef CASTLE_AUDIO_H
#define CASTLE_AUDIO_H

#include <stdbool.h>
#include <stdint.h>

void Audio_SetGain(uint32_t gain); /* 0..256 */
void Audio_Pause(bool on);
/* a frank_audio_out_t (frank/audio.h), at once; from core 0 */
void Audio_SetOutput(int out);

extern volatile uint32_t audio_underruns, audio_hdmi_underruns;

#endif
