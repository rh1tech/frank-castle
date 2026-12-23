/*
 * frank-castle — the menus in the firmware's flow: the welcome screen and the
 * loading page before the game, the menu over the paused game (F12, a pad's
 * Home), the settings from either.
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

/* the screens' memory, the console's ~C k~ (once, after the video) */
void fw_ui_init(void);
/* The welcome screen (when set, or asked for by a notice) and the settings
 * if they are wanted there; then the loading page: the game starts */
void fw_ui_start(const char *notice, bool welcome);
/* the loading page is up; the game's first GPU command takes it away */
extern bool fw_ui_page_up;
void fw_ui_handover(void);
/* A page that says what is wrong; a key restarts the board, and so does
 * `ready` once it is true (asked once a second) */
void fw_ui_error(const char *title, const char *line1, const char *line2, const char *hint, bool (*ready)(void))
    __attribute__((noreturn));
/* Once a frame, in the game's VSync: the watchdog, the console, input; the
 * menu over the paused game (F12, a pad's Home or Select+Start) */
void fw_ui_frame(void);

/* ---- ui_hal_pico.c ---- */
void fw_inject_init(void);
uint32_t fw_inject_pad(void);   /* the pad bits ~C k~ holds now */
uint32_t fw_pads(void);         /* every pad's FRANK_PAD_* bits, the left stick as the D-pad */

/* ---- fw_input.c ---- */
void fw_console_poll(void);
