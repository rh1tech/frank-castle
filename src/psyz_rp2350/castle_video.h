/*
 * frank-castle — the picture (video.c), for the firmware's own code.
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * https://github.com/rh1tech/frank-castle
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef CASTLE_VIDEO_H
#define CASTLE_VIDEO_H

#include <stdbool.h>
#include <stdint.h>

void PsxVideo_Init(void);                 /* before core 1 starts */
void Video_StreamInit(void);              /* on core 1, after psxv_start() */
void PsxVideo_Core1Loop(void);

bool Video_WaitVblank(void);              /* false: none in 50 ms */
void Video_HoldBlack(bool on);
void Video_SetScanlines(int strength);    /* 0: none .. 10 */
extern bool video_show_fps;
void Platform_SetFxMode(int mode);        /* 0 full, 1 reduced when slow, 2 reduced */

/* the menus' 640x480 palette screen in PSRAM (NULL: the game's picture) and
 * its colours, 0x00RRGGBB, from the next vertical blank */
void Video_SetUi(const uint8_t *fb);
void Video_SetUiPalette(const uint32_t *rgb);
void Video_PsramPace(void);               /* between rows drawn there: the scanout goes first */
/* the paused game's frame, 320x240 with its colours */
void Video_Shot(uint8_t *shot, uint8_t (*rgb)[3]);

#endif
