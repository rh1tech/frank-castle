/*
 * frank-castle — the start: the card and its settings, the clocks, the
 * picture, the menus, the game's disc; and the end: the board restarts.
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#pragma once

/* the end; with an error, the next start shows it */
void __attribute__((noreturn)) fw_quit(const char *error);
/* F9 (debug): from the title or the prologue straight to the Castle Entrance,
 * by a restart */
void fw_skip_opening(void);
