/*
 * frank-castle — the logo: Castlevania in bevelled violet letters on its red
 * plate, after the game's title; "Frank" and "Symphony of the Night" in
 * blackletter (tools/mklogo.py makes the pixels).
 *
 * Its colours are the palette's last LOGO_COLORS entries (theme.h's
 * LOGO_BASE): castlelogo_palette() sets them in pal_master.
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#pragma once

typedef enum { LOGO_CASTLE_BIG, LOGO_FRANK_BIG, LOGO_NIGHT_BIG, LOGO_CASTLE_SMALL, LOGO_FRANK_SMALL, LOGO_NIGHT_SMALL } castlelogo_t;

void castlelogo_palette(void);
int castlelogo_width(castlelogo_t which);
int castlelogo_height(castlelogo_t which);
/* with its top left at x, y, into the current target (gfx.h) */
void castlelogo_draw(int x, int y, castlelogo_t which);
