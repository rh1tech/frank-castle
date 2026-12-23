/*
 * frank-castle — the settings (F12): key=value lines in frank-castle.ini at the
 * root of the SD card, and the clocks among them.
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define FW_BUTTONS 14       /* a PS1 pad's: up down left right cross square circle triangle L1 R1 L2 R2 start select */
extern const char *const fw_button_id[FW_BUTTONS];

typedef struct {
    int psram_mhz;          /* the PSRAM's top speed: 66 (safe) .. the board's */
    int flash_mhz;          /* the flash's, the same */
    int show_fps;
    int scanlines;          /* 0 none .. 10 */
    int effects;            /* 0 full, 1 reduced when slow, 2 reduced */
    int audio;              /* the sound output, FW_AUDIO_* */
    int volume;             /* 0..10 */
    int welcome;            /* the welcome screen at boot */
    int key[FW_BUTTONS][2]; /* the keyboard's keys (HID usages), 0: none */
    int pad[FW_BUTTONS];    /* the gamepads' button (a FRANK_PAD_* bit's number), -1: none */
} fw_cfg_t;

/* the sound output (frank-sdk): auto (a HAT, the DAC or PWM, as it finds
 * them; plain DVI in the HDMI cable), HDMI, or a codec's */
enum { FW_AUDIO_AUTO, FW_AUDIO_HDMI, FW_AUDIO_SPEAKER, FW_AUDIO_HEADPHONES, FW_AUDIO_HAT, FW_AUDIO_COUNT };

extern fw_cfg_t fw_cfg;
extern bool fw_clocks_reverted;       /* the last start with the chosen clocks failed */

#define FW_CPU_MHZ 504    /* the game needs it: no other clock */
#define FW_MEM_SAFE 66

/* read; the clocks put to work (true: mount the SD card again) */
bool fw_cfg_boot(void);
void fw_cfg_default_clocks(void);
int fw_cfg_psram_top(void), fw_cfg_flash_top(void);
void fw_cfg_dvi_check(void);          /* DEL at power-on: the defaults back, saved */
void fw_cfg_boot_ok(void);            /* the menus are up: the clocks are proven */
bool fw_cfg_save(void);
void fw_cfg_apply(void);              /* the picture's and the sound's volume, at once */
void fw_cfg_open_audio(void);         /* the sound output chosen */
void fw_cfg_default_keys(void), fw_cfg_default_pad(void);
