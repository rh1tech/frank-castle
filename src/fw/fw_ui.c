/*
 * frank-castle — the menus in the firmware's flow (see fw_ui.h), and the
 * settings they show.
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include "fw_ui.h"

#include <stdio.h>
#include <string.h>

#include "castle_audio.h"
#include "castle_video.h"
#include "frank/audio.h"
#include "frank/input.h"
#include "frank/platform.h"
#include "frank/video.h"
#include "fw_cfg.h"
#include "fw_input.h"
#include "fw_main.h"
#include "hardware/clocks.h"
#include "hardware/structs/qmi.h"
#include "pico/stdlib.h"
#include "ui/ingame.h"
#include "ui/page.h"
#include "ui/settings_ui.h"
#include "ui/ui_core.h"
#include "ui/welcome.h"

#define BOARD FRANK_BOARD_ID
#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))

/* ---- the firmware's own settings ---- */

#define APPLIED(name) \
    static int get_##name(void) { return fw_cfg.name; } \
    static void set_##name(int v) { fw_cfg.name = v; fw_cfg_apply(); }
APPLIED(scanlines)
APPLIED(show_fps)
APPLIED(effects)
APPLIED(volume)

static const int mem_mhz[] = {66, 84, 100, 126, 168};
static int index_of(const int *a, int n, int v) {
    for (int i = 0; i < n; i++)
        if (a[i] == v) return i;
    return n - 1;
}
static int get_psram(void) { return index_of(mem_mhz, 5, fw_cfg.psram_mhz); }
static void set_psram(int v) { fw_cfg.psram_mhz = mem_mhz[v]; }
static bool psram_ok(int v) { return mem_mhz[v] <= fw_cfg_psram_top(); }
static int get_flash(void) { return index_of(mem_mhz, 5, fw_cfg.flash_mhz); }
static void set_flash(int v) { fw_cfg.flash_mhz = mem_mhz[v]; }
static bool flash_ok(int v) { return mem_mhz[v] <= fw_cfg_flash_top(); }
static void reset_clocks(void) { fw_cfg_default_clocks(); }
static void set_audio(int v) { fw_cfg.audio = v; }
/* the outputs this board has. The HAT by its board file, not by asking the
 * bus: its I2C pins may be the PS/2 port (Z0), probed while it runs. */
static bool audio_ok(int v) {
    switch (v) {
    case FW_AUDIO_AUTO: return true;
    case FW_AUDIO_HDMI: return frank_audio_available(FRANK_AUDIO_HDMI);
    case FW_AUDIO_SPEAKER: return frank_audio_available(FRANK_AUDIO_SPEAKER);
    case FW_AUDIO_HEADPHONES: return frank_audio_available(FRANK_AUDIO_HEADPHONES);
#ifdef FRANK_HAS_AUDIO_HAT
    case FW_AUDIO_HAT: return true;
#endif
    default: return false;
    }
}
/* an output this board has not (the card's ini written by another) shows as AUTO, which is what plays; the ini
 * keeps it until another is chosen */
static int get_audio(void) { return audio_ok(fw_cfg.audio) ? fw_cfg.audio : FW_AUDIO_AUTO; }
static const char *version_text(void) {
    static char buf[48];
    snprintf(buf, sizeof buf, "v%s  \xC2\xB7  %s", FRANK_VERSION, BOARD);
    return buf;
}
static const char *clocks_text(void) {
    static char buf[48];
    const unsigned sys = (unsigned)(clock_get_hz(clk_sys) / 1000000);
    const unsigned m1 = (qmi_hw->m[1].timing & QMI_M1_TIMING_CLKDIV_BITS) >> QMI_M1_TIMING_CLKDIV_LSB;
    const unsigned m0 = (qmi_hw->m[0].timing & QMI_M0_TIMING_CLKDIV_BITS) >> QMI_M0_TIMING_CLKDIV_LSB;
    snprintf(buf, sizeof buf, "%u / %u / %u MHz", sys, m1 ? sys / m1 : 0, m0 ? sys / m0 : 0);
    return buf;
}

/* ---- the items ---- */

static const char *const audio_opts[] = {"Board", "HDMI", "Speaker", "Headphones", "HAT"};
static const char *const mem_opts[] = {"66 MHz", "84 MHz", "100 MHz", "126 MHz", "168 MHz"};
static const char *const fx_opts[] = {"Full", "Reduced when slow", "Reduced"};

#define CLOCK_HELP " From the next start (the board restarts on leaving Settings). A start that hangs comes back at the safe clocks."

static const si_item_t picture[] = {
    {"Scan lines", SI_INT, 0, 10, .get = get_scanlines, .set = set_scanlines,
     .help = "A tube TV's look: how dark the line between each two lines of the picture is. 0: none."},
    {"Big effects", SI_RADIO, 0, 2, fx_opts, .get = get_effects, .set = set_effects,
     .help = "Light, fog and fades over the whole screen. Reduced: every other line of them, where the game would run slow, or always."},
    {"FPS counter", SI_BOOL, .get = get_show_fps, .set = set_show_fps, .help = "Pictures a second, top right."},
};

static const si_item_t sound[] = {
    {"Output", SI_RADIO, 0, 4, audio_opts, NULL, audio_ok, .get = get_audio, .set = set_audio,
     .help = "Board: its DAC, a HAT or PWM (the picture plain DVI). HDMI: in the cable. Speaker, Headphones: the "
             "board's codec. From leaving the menu. DEL held at power-on: Board."},
    {"Volume", SI_INT, 0, 10, .get = get_volume, .set = set_volume, .help = "Everything the game plays. Its own settings mix the music and the effects."},
};

static void keys_default(void) { fw_cfg_default_keys(); }
static void pad_default(void) { fw_cfg_default_pad(); }

#define KEY(i, label) {label, SI_KEY, .var = &fw_cfg.key[i][0], .help = "Enter, then the new key. Arrows, Enter, Esc and F12 always work in these menus."}
static const si_item_t keyboard[] = {
    KEY(0, "Up"), KEY(1, "Down"), KEY(2, "Left"), KEY(3, "Right"),
    KEY(4, "Cross: jump"), KEY(5, "Square: right hand"), KEY(6, "Circle: left hand"), KEY(7, "Triangle: back dash"),
    KEY(8, "L1: mist"), KEY(9, "R1: bat"), KEY(10, "L2: relics"), KEY(11, "R2: wolf"), KEY(12, "Start: menu"), KEY(13, "Select: map"),
    {"Default keys", SI_ACTION, .run = keys_default, .help = "Arrows, X Z C S, A D, Q E, Enter, Tab."},
};
#define PAD(i, label) {label, SI_PAD, .var = &fw_cfg.pad[i], .help = "A, then the new button. The left stick is the D-pad too. Home, or Select and Start: the firmware's menu."}
static const si_item_t gamepad[] = {
    PAD(0, "Up"), PAD(1, "Down"), PAD(2, "Left"), PAD(3, "Right"),
    PAD(4, "Cross: jump"), PAD(5, "Square: right hand"), PAD(6, "Circle: left hand"), PAD(7, "Triangle: back dash"),
    PAD(8, "L1: mist"), PAD(9, "R1: bat"), PAD(10, "L2: relics"), PAD(11, "R2: wolf"), PAD(12, "Start: menu"), PAD(13, "Select: map"),
    {"Default buttons", SI_ACTION, .run = pad_default, .help = "As on the console's own pad."},
};

static const si_item_t system_items[] = {
    {"PSRAM clock", SI_RADIO, 0, 4, mem_opts, NULL, psram_ok, .get = get_psram, .set = set_psram,
     .help = "At most: the game's memory (the board's top by default)." CLOCK_HELP},
    {"Flash clock", SI_RADIO, 0, 4, mem_opts, NULL, flash_ok, .get = get_flash, .set = set_flash,
     .help = "At most: the firmware's memory (the board's top by default)." CLOCK_HELP},
    {"Default clocks", SI_ACTION, .run = reset_clocks, .help = "The board's own memory speeds, from the next start."},
    {"Welcome screen", SI_BOOL, .var = &fw_cfg.welcome, .help = "The castle when the board starts."},
    {"Clocks now", SI_INFO, .text = clocks_text, .help = "CPU, PSRAM and flash, as they run."},
    {"Version", SI_INFO, .text = version_text, .help = "FRANK Castle: Castlevania: Symphony of the Night on the RP2350. rh1.tech"},
};

static const si_cat_t cats[] = {
    {"Picture", picture, COUNT(picture), NULL},
    {"Sound", sound, COUNT(sound), NULL},
    {"Keyboard", keyboard, COUNT(keyboard), NULL},
    {"Gamepad", gamepad, COUNT(gamepad), NULL},
    {"System", system_items, COUNT(system_items), NULL},
};
static int key_from_hid(int hid) { return hid == 0x45 ? 0 : hid; }   /* F12 stays the menu's */

/* a key given to a button: the one that had it takes the old one */
static void bind_key(const si_item_t *it, int key) {
    for (int i = 0; i < FW_BUTTONS; i++) {
        if (&fw_cfg.key[i][0] == it->var) continue;
        if (fw_cfg.key[i][1] == key) fw_cfg.key[i][1] = 0;
        if (fw_cfg.key[i][0] == key) fw_cfg.key[i][0] = *it->var;
    }
    it->var[1] = 0;
    it->var[0] = key;
}
static void bind_pad(const si_item_t *it, int button) {
    if (button == __builtin_ctz(FRANK_PAD_HOME)) return;   /* the firmware's menu */
    for (int i = 0; i < FW_BUTTONS; i++)
        if (fw_cfg.pad[i] == button) fw_cfg.pad[i] = *it->var;
    *it->var = button;
}

/* ---- the settings screen ---- */

static void run_settings(int first) {
    const int psram = fw_cfg.psram_mhz, flash = fw_cfg.flash_mhz;
    static const settings_ui_ctx_t ctx = {
        .board = BOARD, .version = FRANK_VERSION, .cats = cats, .ncats = COUNT(cats),
        .key_name = Input_KeyName, .key_from_hid = key_from_hid, .bind = bind_key,
        .pad_name = Input_PadName, .bind_pad = bind_pad,
    };
    settings_ui_run(&ctx, first);
    printf("settings: %s\n", fw_cfg_save() ? "saved" : "NOT saved");
    fw_cfg_apply();
    if (fw_cfg.psram_mhz != psram || fw_cfg.flash_mhz != flash) {
        printf("settings: new clocks, restarting\n");
        fw_quit(NULL);
    }
}

/* ---- before the game ---- */

void fw_ui_init(void) {
    ui_init();
    fw_inject_init();
}

static void screen_on(void) {
    static const uint32_t black[256];
    Video_SetUiPalette(black);
    Video_WaitVblank();
    Video_SetUi(ui_hal_fb());
}

bool fw_ui_page_up;

static void loading_page(void) {
    theme_load_palette();
    gfx_target(ui_back);
    page_draw(BOARD, FRANK_VERSION);
    text_draw_center(&font_title, GFX_W / 2, 240, "Loading", RAMP_ACCENT);
    text_level_max(9);
    text_draw_center(&font_small, GFX_W / 2, UI_FOOTER_Y + 30, "F12 in the game: menu and settings", RAMP_CHROME);
    text_level_max(15);
    gfx_target(NULL);
    ui_mouse_show(false);
    ui_show(0);
    ui_present();
    ui_fade_in(8);
    fw_ui_page_up = true;
}

/* the game's first GPU command: black until its first frame, not its VRAM
 * half drawn */
void fw_ui_handover(void) {
    fw_ui_page_up = false;
    Video_HoldBlack(true);
    Video_SetUi(NULL);
}

void fw_ui_start(const char *notice, bool welcome) {
    screen_on();
    fw_cfg_boot_ok();   /* the menus are up: the clocks work */
    if (welcome && (fw_cfg.welcome || notice)) {
        if (welcome_run(BOARD, FRANK_VERSION, clocks_text(), notice)) {
            run_settings(0);
            fw_cfg_open_audio();
        }
    }
    loading_page();
}

void fw_ui_error(const char *title, const char *line1, const char *line2, const char *hint, bool (*ready)(void)) {
    printf("%s: %s %s\n", title, line1, line2 ? line2 : "");
    screen_on();
    fw_cfg_boot_ok();
    theme_load_palette();
    gfx_target(ui_back);
    page_draw(BOARD, FRANK_VERSION);
    text_draw_center(&font_title, GFX_W / 2, 180, title, RAMP_ACCENT);
    text_draw_center(&font_body, GFX_W / 2, 230, line1, RAMP_TEXT);
    if (line2) text_draw_center(&font_body, GFX_W / 2, 256, line2, RAMP_TEXT);
    if (hint) text_draw_center(&font_small, GFX_W / 2, UI_FOOTER_Y + 30, hint, RAMP_CHROME);
    gfx_target(NULL);
    ui_mouse_show(false);
    ui_show(0);
    ui_present();
    ui_fade_in(12);
    ui_input_flush();
    for (uint32_t n = 1;; n++) {
        ui_hal_wait_vblank();
        const uint32_t in = ui_input(NULL);
        if (in & ~UI_BTN_MOUSE || ui_clicked) fw_quit(NULL);
        if (ready && n % 60 == 0 && ready()) fw_quit(NULL);
    }
}

/* ---- over the game ---- */

static void ingame(void) {
    static uint8_t *shot;   /* PSRAM, kept */
    static uint8_t rgb[256][3] UI_PSRAM_BSS;
    if (!shot) shot = ui_hal_alloc(SHOT_W * SHOT_H);
    if (!shot) return;
    Audio_Pause(true);
    Video_Shot(shot, rgb);
    screen_on();
    const ingame_ctx_t ic = {.shot = shot, .rgb = (const uint8_t (*)[3])rgb};
    for (;;) {
        const ig_result_t r = ingame_menu(&ic);
        if (r == IG_QUIT) fw_quit(NULL);
        if (r == IG_RESUME) break;
        run_settings(0);
    }
    Video_SetUi(NULL);
    fw_cfg_open_audio();
    Audio_Pause(false);
    Input_Swallow();
}

void fw_ui_frame(void) {
    frank_watchdog_feed();
    frank_crumb_tick();
    fw_console_poll();
    fw_cfg_dvi_check();
    if (fw_ui_page_up) fw_ui_handover();   /* a frame without a GPU command */
    Video_HoldBlack(false);                /* the game's frame is complete */
    Input_Poll();
    if (Input_SkipRequested()) fw_skip_opening();
    if (Input_MenuRequested()) ingame();
}
