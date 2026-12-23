/*
 * frank-castle — the firmware's own settings (see fw_cfg.h): plain
 * key=value lines in frank-castle.ini at the root of the SD card. Without one,
 * 1.00's /castle/castle.cfg is read: the same names for the bindings.
 *
 * The clocks: the image starts at the safe ones, FRANK_CPU_MHZ (378) / 66 / 66 MHz. The game
 * runs at 504 MHz only; that and the settings' memory speeds (the board's own top ones by default) are put to work here, before the picture and the sound start,
 * and the PSRAM is tested at them. A clock that does not work must not lock
 * the board out: while a start with them is on trial, watchdog scratch 3
 * says so and the watchdog is short; the menus coming up end the trial. A
 * start that hangs or crashes before then comes back with the mark set, and
 * the memories go to their safe speeds, as after a failed PSRAM test. DEL held
 * at power-on (frank-sdk: DVI) puts the sound back on the board's output and
 * the clocks back to their defaults.
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "fw_cfg.h"

#include "ff.h"
#include "castle_audio.h"
#include "castle_video.h"
#include "frank/audio.h"
#include "frank/input.h"
#include "frank/platform.h"
#include "pico/stdlib.h"
#include "hardware/clocks.h"
#include "hardware/vreg.h"
#include "hardware/watchdog.h"
#include "hardware/xip_cache.h"
#include "frank/psram.h"
#include "frank/video.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define INI_PATH "/frank-castle.ini"
#define OLD_PATH "/castle/castle.cfg"

fw_cfg_t fw_cfg;
bool fw_clocks_reverted;

static bool guard_armed;

static const char *const audio_names[FW_AUDIO_COUNT] = {"auto", "hdmi", "speaker", "headphones", "hat"};

/* the settings: their names in the ini, their limits, their defaults; those
 * with names for their values */
static const struct { const char *name; int *var; int lo, hi, def; const char *const *names; } items[] = {
    {"psram_mhz", &fw_cfg.psram_mhz, 0, 200, 0},
    {"flash_mhz", &fw_cfg.flash_mhz, 0, 200, 0},
    {"show_fps", &fw_cfg.show_fps, 0, 1, 0},
    {"scanlines", &fw_cfg.scanlines, 0, 10, 0},
    {"effects", &fw_cfg.effects, 0, 2, 1},
    {"audio", &fw_cfg.audio, 0, FW_AUDIO_COUNT - 1, 0, audio_names},
    {"volume", &fw_cfg.volume, 0, 10, 10},
    {"welcome", &fw_cfg.welcome, 0, 1, 1},
};
#define ITEMS (sizeof items / sizeof items[0])

/* the bindings: the names in the ini, a keyboard's keys, a gamepad's button */
const char *const fw_button_id[FW_BUTTONS] = {"up", "down", "left", "right", "cross", "square", "circle", "triangle",
                                              "l1", "r1", "l2", "r2", "start", "select"};
static const uint8_t def_key[FW_BUTTONS][2] = {
    {0x52}, {0x51}, {0x50}, {0x4F}, {0x1B /* X */}, {0x1D /* Z */}, {0x06 /* C */}, {0x16 /* S */},
    {0x04 /* A */}, {0x07 /* D */}, {0x14 /* Q */}, {0x08 /* E */}, {0x28 /* Enter */}, {0x2B, 0x2C /* Tab, Space */}};
#define BIT_OF(m) ((int8_t)__builtin_ctz(m))
static const int8_t def_pad[FW_BUTTONS] = {
    BIT_OF(FRANK_PAD_UP), BIT_OF(FRANK_PAD_DOWN), BIT_OF(FRANK_PAD_LEFT), BIT_OF(FRANK_PAD_RIGHT),
    BIT_OF(FRANK_PAD_SOUTH), BIT_OF(FRANK_PAD_WEST), BIT_OF(FRANK_PAD_EAST), BIT_OF(FRANK_PAD_NORTH),
    BIT_OF(FRANK_PAD_L1), BIT_OF(FRANK_PAD_R1), BIT_OF(FRANK_PAD_L2), BIT_OF(FRANK_PAD_R2),
    BIT_OF(FRANK_PAD_START), BIT_OF(FRANK_PAD_SELECT)};

void fw_cfg_default_keys(void) {
    for (int i = 0; i < FW_BUTTONS; i++) fw_cfg.key[i][0] = def_key[i][0], fw_cfg.key[i][1] = def_key[i][1];
}
void fw_cfg_default_pad(void) {
    for (int i = 0; i < FW_BUTTONS; i++) fw_cfg.pad[i] = def_pad[i];
}

/* "key_cross", "1b,00"; "pad_cross", "4" */
static void read_binding(const char *name, const char *v) {
    for (int i = 0; i < FW_BUTTONS; i++) {
        if (strcmp(name + 4, fw_button_id[i])) continue;
        unsigned a = 0, b = 0;
        if (name[0] == 'k' && sscanf(v, "%x,%x", &a, &b) >= 1) fw_cfg.key[i][0] = (int)(a & 255), fw_cfg.key[i][1] = (int)(b & 255);
        if (name[0] == 'p') fw_cfg.pad[i] = atoi(v) >= 0 && atoi(v) <= BIT_OF(FRANK_PAD_HOME) ? atoi(v) : -1;
    }
}

static void load(void) {
    for (unsigned k = 0; k < ITEMS; k++) *items[k].var = items[k].def;
    fw_cfg_default_clocks();
    fw_cfg_default_keys();
    fw_cfg_default_pad();
    FIL f;
    if (f_open(&f, INI_PATH, FA_READ) != FR_OK && f_open(&f, OLD_PATH, FA_READ) != FR_OK) return;
    char line[96];
    while (f_gets(line, sizeof line, &f)) {
        char *v = strchr(line, '=');
        if (!v) continue;
        *v++ = 0;
        v[strcspn(v, "\r\n")] = 0;
        if (!strncmp(line, "key_", 4) || !strncmp(line, "pad_", 4)) {
            read_binding(line, v);
            continue;
        }
        for (unsigned k = 0; k < ITEMS; k++) {
            if (strcmp(line, items[k].name)) continue;
            int n = atoi(v);
            if (items[k].names) {
                n = items[k].def;
                for (int i = items[k].lo; i <= items[k].hi; i++)
                    if (!strcmp(v, items[k].names[i])) n = i;
            }
            *items[k].var = n < items[k].lo ? items[k].lo : n > items[k].hi ? items[k].hi : n;
        }
    }
    f_close(&f);
}

static bool write(void) {
    FIL f;
    if (f_open(&f, INI_PATH, FA_WRITE | FA_CREATE_ALWAYS) != FR_OK) return false;
    for (unsigned k = 0; k < ITEMS; k++) {
        const int v = *items[k].var;
        if (items[k].names) f_printf(&f, "%s=%s\n", items[k].name, items[k].names[v]);
        else f_printf(&f, "%s=%d\n", items[k].name, v);
    }
    for (int i = 0; i < FW_BUTTONS; i++) f_printf(&f, "key_%s=%02x,%02x\n", fw_button_id[i], fw_cfg.key[i][0], fw_cfg.key[i][1]);
    for (int i = 0; i < FW_BUTTONS; i++) f_printf(&f, "pad_%s=%d\n", fw_button_id[i], fw_cfg.pad[i]);
    return f_close(&f) == FR_OK;
}

bool fw_cfg_save(void) { return write(); }

// the memories' tops: the board file's (its tuned speeds), 133 / 66 without
int fw_cfg_psram_top(void) {
#ifdef FRANK_BOARD_PSRAM_MHZ
    return FRANK_BOARD_PSRAM_MHZ;
#else
    return 133;
#endif
}
int fw_cfg_flash_top(void) {
#ifdef FRANK_BOARD_FLASH_MHZ
    return FRANK_BOARD_FLASH_MHZ;
#else
    return 66;
#endif
}

void fw_cfg_default_clocks(void) {
    fw_cfg.psram_mhz = fw_cfg_psram_top();   // the game lives there: every MHz counts
    fw_cfg.flash_mhz = fw_cfg_flash_top();
}

static void safe_clocks(void) {
    fw_cfg.psram_mhz = fw_cfg.flash_mhz = FW_MEM_SAFE;
}

// frank-sdk sets voltage, flash timing and the clock in a safe order; the
// board file's flash read delay at its own clock and flash speed, the rule's
// at any other
static void set_clocks(int cpu, int psram, int flash) {
    const unsigned v = cpu >= 444 ? VREG_VOLTAGE_1_65 : VREG_VOLTAGE_1_50;
    int rx = -1;
#if defined(FRANK_BOARD_FLASH_RXDELAY) && defined(FRANK_BOARD_FLASH_MHZ)
    if (cpu == FRANK_BOARD_CPU_MHZ && flash >= FRANK_BOARD_FLASH_MHZ) rx = FRANK_BOARD_FLASH_RXDELAY;
#endif
    xip_cache_clean_all();   // nothing written back to the PSRAM at the new timing but new data
    if (!frank_clocks_apply((unsigned)cpu, v, (unsigned)flash, rx)) printf("clocks: %d MHz cannot be made\n", cpu);
    frank_psram_retime((unsigned)psram);
    frank_console_reclock();
}

// a pattern and its inverse over a block of the PSRAM, past the cache
#define TEST_BYTES (256u * 1024u)
static bool psram_test(void) {
    uint32_t *buf = frank_psram_malloc(TEST_BYTES);
    if (!buf) return true;   // nothing to test with
    volatile uint32_t *u = (volatile uint32_t *)((uintptr_t)buf - FRANK_PSRAM_BASE + FRANK_PSRAM_NOCACHE);
    bool ok = true;
    for (uint32_t inv = 0; inv < 2 && ok; inv++) {
        for (unsigned i = 0; i < TEST_BYTES / 4; i++) u[i] = (i * 0x9E3779B9u + 0x5A5A0F0Fu) ^ -inv;
        for (unsigned i = 0; i < TEST_BYTES / 4 && ok; i++) ok = u[i] == ((i * 0x9E3779B9u + 0x5A5A0F0Fu) ^ -inv);
    }
    xip_cache_invalidate_range((uintptr_t)buf - XIP_BASE, TEST_BYTES);
    free(buf);
    return ok;
}

// watchdog scratch 3 (frank-sdk keeps 0, 5 and 6): a start on trial
#define SCRATCH 3
#define TRYING 0x43560001u   // "CV"


// a restart that was asked for (the console's, picotool's by it) is no hang,
// whenever it comes (linked with --wrap)
void __real_frank_reboot_clean(bool bootsel);
void __wrap_frank_reboot_clean(bool bootsel) {
    watchdog_hw->scratch[SCRATCH] = 0;
    __real_frank_reboot_clean(bootsel);
}

// "~C audio auto|hdmi|speaker|headphones|hat~": the sound output from the
// next start, saved (the bench)
static void cmd_audio(const char *args) {
    int k = 0;
    while (k < FW_AUDIO_COUNT && strcmp(args, audio_names[k])) k++;
    if (!strcmp(args, "analog")) k = FW_AUDIO_AUTO;
    if (k == FW_AUDIO_COUNT) {
        printf("audio: %s (audio auto|hdmi|speaker|headphones|hat)\n", audio_names[fw_cfg.audio]);
        return;
    }
    fw_cfg.audio = k;
    printf("audio: %s from the next start, %s\n", audio_names[k], write() ? "saved" : "NOT saved");
}

// the bench, without a keyboard or a board that hangs: "~C dvi~" is DEL at
// power-on (frank-sdk's forced DVI); "~C hang~" restarts as a start that
// hung at the chosen clocks would
static void cmd_dvi(const char *a) {
    (void)a;
    frank_video_force_dvi();
}
static void cmd_hang(const char *a) {
    (void)a;
    printf("hang: restarting with the trial mark set\n");
    watchdog_hw->scratch[SCRATCH] = TRYING;
    __real_frank_reboot_clean(false);
}

/* "cfg NAME VALUE [save]": a setting as in the ini, now; saved with a restart */
static void cmd_cfg(const char *a) {
    char name[20], what[8] = "";
    int v;
    if (sscanf(a, "%19s %d %7s", name, &v, what) < 2) return;
    for (unsigned k = 0; k < ITEMS; k++)
        if (!strcmp(name, items[k].name)) *items[k].var = v < items[k].lo ? items[k].lo : v > items[k].hi ? items[k].hi : v;
    if (!strcmp(what, "save")) {
        write();
        frank_reboot_clean(false);
    }
    fw_cfg_apply();
}

bool fw_cfg_boot(void) {
    const uint32_t mark = watchdog_hw->scratch[SCRATCH];
    watchdog_hw->scratch[SCRATCH] = 0;
    load();
    frank_console_add("cfg", cmd_cfg, "NAME VALUE [save]: a setting of frank-castle.ini, now; saved, with a restart");
    frank_console_add("audio", cmd_audio, "auto|hdmi|speaker|headphones|hat: the sound output from the next start (saved)");
    frank_console_add("dvi", cmd_dvi, "as DEL held at power-on: DVI, the sound and clocks to their defaults (saved)");
    frank_console_add("hang", cmd_hang, "restart as a start that hung at the chosen clocks (the bench)");
    if (fw_cfg.psram_mhz > fw_cfg_psram_top()) fw_cfg.psram_mhz = fw_cfg_psram_top();
    if (fw_cfg.flash_mhz > fw_cfg_flash_top()) fw_cfg.flash_mhz = fw_cfg_flash_top();
    if (mark == TRYING) {
        printf("clocks: the last start at %d / %d / %d MHz did not finish: back to %d / %d / %d\n", FW_CPU_MHZ,
               fw_cfg.psram_mhz, fw_cfg.flash_mhz, FW_CPU_MHZ, FW_MEM_SAFE, FW_MEM_SAFE);
        safe_clocks();
        fw_clocks_reverted = true;
        write();
    }
    watchdog_hw->scratch[SCRATCH] = TRYING;   // a hang from here: the safe clocks next time
    frank_watchdog_start(8000);
    guard_armed = true;
    set_clocks(FW_CPU_MHZ, fw_cfg.psram_mhz, fw_cfg.flash_mhz);
    if (!psram_test()) {
        printf("clocks: the PSRAM failed its test at %d MHz: back to %d / %d / %d\n", fw_cfg.psram_mhz,
               FW_CPU_MHZ, FW_MEM_SAFE, FW_MEM_SAFE);
        set_clocks(FW_CPU_MHZ, FW_MEM_SAFE, FW_MEM_SAFE);
        safe_clocks();
        fw_clocks_reverted = true;
        write();
    }
    printf("clocks: %lu / %d / %d MHz (CPU / PSRAM / flash at most)\n", (unsigned long)(clock_get_hz(clk_sys) / 1000000),
           fw_cfg.psram_mhz, fw_cfg.flash_mhz);
    return true;   // the SD card's SPI clock moved: mount it again
}

// DEL held at power-on (frank-sdk forced DVI): the sound on the board's
// output and the clocks at their defaults from the next start, saved, so the
// next boots start in DVI too
void fw_cfg_dvi_check(void) {
    static bool done;
    if (done || !frank_video_dvi_forced()) return;
    done = true;
    fw_cfg.audio = FW_AUDIO_AUTO;
    fw_cfg_default_clocks();
    printf("DEL at power-on: DVI, the sound on the board's output, the clocks %d / %d / %d MHz: %s\n", FW_CPU_MHZ,
           fw_cfg.psram_mhz, fw_cfg.flash_mhz, write() ? "saved" : "NOT saved");
}

void fw_cfg_boot_ok(void) {
    frank_boot_ok();  // frank-sdk's boot guard: this boot counts as good
    if (!guard_armed) return;
    guard_armed = false;
    watchdog_hw->scratch[SCRATCH] = 0;   // the clocks work
    frank_watchdog_start(16000);  // the platform's period again
}

void fw_cfg_apply(void) {
    Video_SetScanlines(fw_cfg.scanlines);
    video_show_fps = fw_cfg.show_fps;
    Platform_SetFxMode(fw_cfg.effects);
    /* roughly even loudness steps */
    static const uint16_t gain[11] = {0, 3, 10, 23, 41, 64, 92, 125, 164, 207, 256};
    Audio_SetGain(gain[fw_cfg.volume]);
}

void fw_cfg_open_audio(void) {
    static const uint8_t out[FW_AUDIO_COUNT] = {FRANK_AUDIO_AUTO, FRANK_AUDIO_HDMI, FRANK_AUDIO_SPEAKER,
                                                FRANK_AUDIO_HEADPHONES, FRANK_AUDIO_HAT};
    Audio_SetOutput(out[fw_cfg.audio]);
}
