/*
 * frank-castle — the game's input: a PS1 digital pad from the keyboard and the
 * gamepads (frank-sdk reads them; the bindings are the settings'), and from
 * the console for the test scripts.
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

void Input_Init(void);
/* once a frame, in the game */
void Input_Poll(void);
/* the PS1 pad's buttons held (libetc's PADL and PADR bits) */
uint32_t Input_PadBits(void);
/* F12, a gamepad's Home or Select+Start (or "~C menu~") since the last call */
bool Input_MenuRequested(void);
/* F9: skip the opening */
bool Input_SkipRequested(void);
/* after a menu: nothing until all is released */
void Input_Swallow(void);

/* a keyboard key's (HID usage) and a pad button's name */
const char *Input_KeyName(int key);
const char *Input_PadName(int button);
