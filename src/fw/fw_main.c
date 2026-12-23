/*
 * frank-castle — the start (see fw_main.h), then the decomp's own main()
 * (third_party/sotn-decomp/src/pc/main.c, built as sotn_main). Extra
 * command-line arguments for it, e.g. "--stage nz0", can be put in
 * /castle/args.txt.
 *
 * The clocks at power-on, the flash's Quad Enable, the PSRAM and the heap
 * are frank-sdk's (its constructor, before main).
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include "fw_main.h"

#include <game.h>
#include <stdio.h>
#include <string.h>

#include "castle_audio.h"
#include "castle_video.h"
#include "cd_fatfs.h"
#include "disc_provider.h"
#include "ff.h"
#include "diskio.h"   /* after ff.h: its types */
#include "frank/platform.h"
#include "frank/storage.h"
#include "frank/video.h"
#include "fw_cfg.h"
#include "fw_input.h"
#include "fw_ui.h"
#include "pico/stdlib.h"
#include "psx_video.h"

extern int sotn_main(int argc, char *argv[]);

/* SOTN draws a frame, calls VSync and only then flips to it, so at vblank
 * psyz's display area still points at the buffer about to be redrawn. Its
 * g_CurrentBuffer->disp is always the last completed frame. */
bool Psyz_DisplayOrigin(int *x, int *y) {
    GpuBuffer *b = g_CurrentBuffer;
    if (!b || b->disp.disp.w == 0) return false;
    *x = b->disp.disp.x;
    *y = b->disp.disp.y;
    return true;
}

static void core1_main(void) {
    frank_cyccnt_enable();   /* core 1's own, for the perf log's cycles */
    psxv_start();
    Video_StreamInit();
    PsxVideo_Core1Loop();
}

/* ---- over a restart ---- */

static struct {
    uint32_t mark;           /* an error for the menus to show */
    uint32_t skip;           /* F9 */
    char text[120];
} note __attribute__((section(".uninitialized_data.castle_note")));
#define NOTE_ERROR 0x50455252u
#define NOTE_SKIP 0x5c1b0f09u

void fw_quit(const char *error) {
    if (error) {
        printf("FATAL: %s\n", error);
        snprintf(note.text, sizeof note.text, "%s", error);
        note.mark = NOTE_ERROR;
    }
    stdio_flush();
    frank_reboot_clean(false);
    for (;;) tight_loop_contents();
}

void fw_skip_opening(void) {
    if (g_GameState == Game_Play && g_StageId != STAGE_ST0) {
        printf("F9: nothing to skip here (stage 0x%02x)\n", (unsigned)g_StageId);
        return;
    }
    printf("F9: restarting into the Castle Entrance\n");
    note.skip = NOTE_SKIP;
    fw_quit(NULL);
}

/* The game walked into an area whose stage is not built yet (sim_pc.c). */
void Platform_StageMissing(const char *name) {
    static char msg[64];
    snprintf(msg, sizeof msg, "The stage '%s' is not in this build.", name);
    fw_quit(msg);
}

/* ---- the card and the disc ---- */

/* a card in the slot, by one quick probe (13 ms without one) */
static bool card_in(void) { return !(disk_initialize(0) & STA_NOINIT); }

static char cue[160];
static bool find_cue(void) {
    FFDIR dir;
    FILINFO fi;
    if (f_opendir(&dir, "/castle") != FR_OK) return false;
    bool found = false;
    while (!found && f_readdir(&dir, &fi) == FR_OK && fi.fname[0]) {
        const size_t n = strlen(fi.fname);
        if (fi.fname[0] == '.' || n <= 4 || (strcmp(fi.fname + n - 4, ".cue") && strcmp(fi.fname + n - 4, ".CUE"))) continue;
        snprintf(cue, sizeof cue, "/castle/%s", fi.fname);
        found = true;
    }
    f_closedir(&dir);
    return found;
}

/* ---- the game's arguments ---- */

/* Test scripts: "~ARGS <arguments>~" within ~1.5 s of boot replaces the
 * game's arguments for this run (e.g. "~ARGS --stage no0~"), and goes past
 * the welcome screen. Bench builds (the USB console) only. */
static bool console_args(char *buf, size_t len) {
#if CASTLE_BENCH
    static const char tag[] = "~ARGS ";
    size_t pos = 0, n = 0;
    const absolute_time_t end = make_timeout_time_ms(1500);
    printf("~ARGS?\n");      /* senders wait for this */
    while (!time_reached(end)) {
        const int ch = getchar_timeout_us(1000);
        if (ch < 0) continue;
        if (pos < sizeof tag - 1) {
            pos = ch == tag[pos] ? pos + 1 : (ch == tag[0]);
            frank_console_feed(ch);
            continue;
        }
        if (ch == '~') {
            buf[n] = 0;
            printf("args from the console: %s\n", buf);
            return true;
        }
        if (n + 1 < len) buf[n++] = (char)ch;
    }
#endif
    (void)buf, (void)len;
    return false;
}

/* true: they came from the console or F9, straight into the game */
static bool read_args(char *buf, size_t len) {
    FIL f;
    UINT got = 0;
    const bool skip = note.skip == NOTE_SKIP;
    note.skip = 0;
    if (skip) {
        snprintf(buf, len, "--stage no3");
        return true;
    }
    if (console_args(buf, len)) return true;
    if (f_open(&f, "/castle/args.txt", FA_READ) == FR_OK) {
        f_read(&f, buf, (UINT)len - 1, &got);
        f_close(&f);
        buf[got] = 0;
    } else {
        snprintf(buf, len, "%s", CASTLE_ARGS);
    }
    return false;
}

int main(void) {
    frank_init("FRANK Castle", FRANK_VERSION);
    const uint32_t mark = note.mark;
    note.mark = 0;
    note.text[sizeof note.text - 1] = 0;

    /* the card first: the settings may change the clocks, which has to
     * happen before the picture and the sound start */
    FRESULT fr = card_in() ? frank_sd_mount() : FR_NOT_READY;
    if (fr == FR_OK && fw_cfg_boot()) {
        f_unmount("");
        fr = frank_sd_mount();
    }
    if (!frank_psram_size()) {
        printf("no PSRAM answered: the game needs it\n");
        for (;;) {
            frank_watchdog_feed();
            frank_console_poll(NULL, NULL);
            sleep_ms(10);
        }
    }
    PsxVideo_Init();
    /* HDMI only when the sound goes to it: the menus are plain DVI too, or a
     * DVI monitor that refuses the data islands shows nothing before the game */
    frank_video_set_dvi(fw_cfg.audio != FW_AUDIO_HDMI);
    frank_launch_core1(core1_main);
    fw_ui_init();
    Input_Init();
    if (fr != FR_OK)
        fw_ui_error("No SD card", "The SD card did not mount.", "Put in a FAT32 or exFAT card with the game's disc in /castle.",
                    "Goes on by itself once the card is in", card_in);
    if (mark == NOTE_ERROR) fw_ui_error("The game stopped", note.text, NULL, "Any key restarts the board", NULL);
    fw_cfg_apply();
    if (!find_cue())
        fw_ui_error("No game disc", "Copy the USA disc, SLUS-00067 (a .cue and its .bin files,", "MODE2/2352), into /castle on the card.",
                    "Any key tries again", NULL);
    /* SD cards occasionally drop out right after a warm reset: mount again */
    for (int attempt = 0; !DiscProvider_Mount(&cd_fatfs_backend, cue); attempt++) {
        if (attempt == 3)
            fw_ui_error("The disc cannot be read", cue, "It has to be the USA disc, SLUS-00067, as MODE2/2352 .bin files.", "Any key tries again", NULL);
        printf("disc mount failed, mounting the card again (%d)\n", attempt + 1);
        sleep_ms(200u << attempt);
        f_unmount("");
        disk_initialize(0);
        frank_sd_mount();
    }
    printf("disc: %s\n", cue);

    static char args[256];
    static char *argv[16] = {"sotn", "--disk", cue};
    int argc = 3;
    const bool straight = read_args(args, sizeof args);
    for (char *tok = strtok(args, " \t\r\n"); tok && argc < 15; tok = strtok(NULL, " \t\r\n")) argv[argc++] = tok;

    fw_cfg_open_audio();
    fw_ui_start(fw_clocks_reverted ? "Clocks reset: the last start failed" : NULL, !straight);
    Audio_Pause(false);

    printf("starting game:");
    for (int i = 0; i < argc; i++) printf(" %s", argv[i]);
    printf("\n");
    const int r = sotn_main(argc, argv);
    static char msg[48];
    snprintf(msg, sizeof msg, "The game stopped (exit code %d).", r);
    fw_quit(msg);
}
