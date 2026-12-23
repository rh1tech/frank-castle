/*
 * frank-castle — the game's input (see fw_input.h)
 *
 * On the console a letter presses a button for a few frames (tools/uart.py),
 * "~C pad BITS FRAMES~" holds exactly these PS1 bits (tools/castle_cmd.py),
 * and what is no command of the firmware's goes to the game's own
 * (third_party/sotn-decomp/src/pc/debug_cmd.c).
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include "fw_input.h"

#include <stdio.h>
#include <string.h>

#include "frank/input.h"
#include "frank/platform.h"
#include "fw_cfg.h"
#include "fw_ui.h"

/* the PS1 pad's bits, in fw_button_id's order */
static const uint8_t bit_of[FW_BUTTONS] = {12, 14, 15, 13, 6, 7, 5, 4, 2, 3, 0, 1, 11, 8};

static bool menu_request, skip_request, swallow;
static uint32_t pads, pads_was;

/* ---- the console ---- */

#define HOLD 6
static uint8_t hold[16];
static unsigned cmd_bits, cmd_frames;
static char game_cmd[96];
static bool game_cmd_ready;

static void on_char(int ch) {
    static const struct { char c; uint8_t bit; } map[] = {
        {'w', 12}, {'s', 14}, {'a', 15}, {'d', 13},   /* d-pad */
        {'x', 6}, {'z', 7}, {'c', 5}, {'v', 4},       /* cross square circle triangle */
        {'q', 2}, {'e', 3}, {'1', 0}, {'3', 1},       /* L1 R1 L2 R2 */
        {'\r', 11}, {'\n', 11}, {'p', 11},            /* start */
        {' ', 8}, {'o', 8},                           /* select */
    };
    static bool in_tilde;                             /* "~...~" is a command, not keys */
    if (ch == '~') in_tilde = !in_tilde;
    /* once a script talks in commands, letters are never keys: a "~" lost on
     * the wire would turn a command's text into presses */
    if (in_tilde || ch == '~' || frank_scripted) return;
    for (unsigned i = 0; i < sizeof map / sizeof map[0]; i++)
        if (map[i].c == (char)ch) hold[map[i].bit] = HOLD;
}

static void on_cmd(const char *line) {
    if (game_cmd_ready) return;
    snprintf(game_cmd, sizeof game_cmd, "%s", line);
    game_cmd_ready = true;
}

/* the game's side of it (debug_cmd.c) */
int Platform_DebugCmdLine(char *out, int n) {
    if (!game_cmd_ready) return 0;
    snprintf(out, (size_t)n, "%s", game_cmd);
    game_cmd_ready = false;
    return 1;
}

void fw_console_poll(void) { frank_console_poll(on_char, on_cmd); }

static void cmd_pad(const char *a) {
    unsigned b, n;
    if (sscanf(a, "%x %u", &b, &n) == 2) cmd_bits = b, cmd_frames = n;
}
static void cmd_menu(const char *a) { (void)a, menu_request = true; }

/* ---- the frame ---- */

void Input_Init(void) {
    frank_input_init();
    frank_console_add("pad", cmd_pad, "BITS FRAMES: hold these PS1 pad bits (hex)");
    frank_console_add("menu", cmd_menu, "the menu over the game, as F12");
}

void Input_Poll(void) {
    frank_input_poll();
    frank_key_t ev;
    while (frank_input_key(&ev)) {
        if (!ev.down) continue;
        if (ev.key == 0x45) menu_request = true;      /* F12 */
        if (ev.key == 0x42) skip_request = true;      /* F9 */
    }
    pads_was = pads;
    pads = fw_pads();
    const uint32_t chord = FRANK_PAD_START | FRANK_PAD_SELECT;
    if ((pads & FRANK_PAD_HOME & ~pads_was) || ((pads & chord) == chord && (pads_was & chord) != chord)) menu_request = true;
}

bool Input_MenuRequested(void) {
    const bool r = menu_request;
    menu_request = false;
    return r;
}
bool Input_SkipRequested(void) {
    const bool r = skip_request;
    skip_request = false;
    return r;
}
void Input_Swallow(void) { swallow = true, menu_request = skip_request = false; }

uint32_t Input_PadBits(void) {
    uint32_t bits = 0, typed = 0;
    for (int i = 0; i < FW_BUTTONS; i++) {
        const int *k = fw_cfg.key[i], p = fw_cfg.pad[i];
        if ((k[0] && frank_input_key_held((uint8_t)k[0])) || (k[1] && frank_input_key_held((uint8_t)k[1])) ||
            (p >= 0 && (pads >> p & 1)))
            bits |= 1u << bit_of[i];
    }
    if (swallow) {
        if (bits | pads) bits = 0;
        else swallow = false;
    }
    if (cmd_frames) cmd_frames--, typed = cmd_bits;
    for (int b = 0; b < 16; b++)
        if (hold[b]) hold[b]--, typed |= 1u << b;
    return bits | typed;
}

/* ---- names ---- */

const char *Input_KeyName(int k) {
    static const char *const named[] = {
        [0x28] = "Enter", [0x29] = "Esc", [0x2A] = "Backspace", [0x2B] = "Tab", [0x2C] = "Space",
        [0x2D] = "-", [0x2E] = "=", [0x2F] = "[", [0x30] = "]", [0x31] = "\\", [0x33] = ";",
        [0x34] = "'", [0x35] = "`", [0x36] = ",", [0x37] = ".", [0x38] = "/", [0x39] = "Caps Lock",
        [0x49] = "Insert", [0x4A] = "Home", [0x4B] = "Page Up", [0x4C] = "Delete", [0x4D] = "End",
        [0x4E] = "Page Down", [0x4F] = "\xE2\x96\xB6", [0x50] = "\xE2\x97\x80", [0x51] = "\xE2\x96\xBC", [0x52] = "\xE2\x96\xB2",
        [0x54] = "Pad /", [0x55] = "Pad *", [0x56] = "Pad -", [0x57] = "Pad +", [0x58] = "Pad Enter", [0x63] = "Pad .",
    };
    static const char *const mods[8] = {"Ctrl", "Shift", "Alt", "Win", "Right Ctrl", "Right Shift", "Right Alt", "Right Win"};
    static char buf[10];
    if (!k) return "\xE2\x80\x93";
    if (k >= 0x04 && k <= 0x1D) snprintf(buf, sizeof buf, "%c", 'A' + k - 0x04);
    else if (k >= 0x1E && k <= 0x27) snprintf(buf, sizeof buf, "%d", (k - 0x1D) % 10);
    else if (k >= 0x3A && k <= 0x45) snprintf(buf, sizeof buf, "F%d", k - 0x39);
    else if (k >= 0x59 && k <= 0x62) snprintf(buf, sizeof buf, "Pad %d", (k - 0x58) % 10);
    else if (k >= 0xE0 && k <= 0xE7) return mods[k - 0xE0];
    else if (k < (int)(sizeof named / sizeof named[0]) && named[k]) return named[k];
    else snprintf(buf, sizeof buf, "#%02X", k & 255);
    return buf;
}

const char *Input_PadName(int b) {
    static const char *const names[] = {"D-pad up", "D-pad down", "D-pad left", "D-pad right", "A", "B", "X", "Y",
                                        "L1", "R1", "L2", "R2", "Start", "Select", "L3", "R3", "Home"};
    return b >= 0 && b < (int)(sizeof names / sizeof names[0]) ? names[b] : "\xE2\x80\x93";
}
