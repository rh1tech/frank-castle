/*
 * frank-castle — the logo (see castlelogo.h)
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include "castlelogo.h"

#include <stdint.h>

#include "fonts/logo_pixels.h"
#include "gfx.h"
#include "palette.h"
#include "theme.h"

#define TONES 8   /* of each ramp */

static void ramp_n(int base, const uint32_t *stops, int nstops) {
    for (int i = 0; i < TONES; i++) {
        const int pos = i * (nstops - 1) * 256 / (TONES - 1), k = pos >> 8;
        pal_set(base + i, pal_mix(stops[k], stops[k + 1 < nstops ? k + 1 : k], pos & 255));
    }
}

void castlelogo_palette(void) {
    static const uint32_t violet[] = {0x1C1436, 0x40306C, 0x54418A, 0x8C6CC8, 0xD0B4FF};
    static const uint32_t plate[] = {0x4C0400, 0xB40800, 0xF00800, 0xFF4800, 0xFFA040};
    static const uint32_t silver[] = {0x6C5890, 0xA894C8, 0xDCD4F0, 0xFFFFFF};
    ramp_n(LOGO_BASE, violet, 5);
    ramp_n(LOGO_BASE + TONES, plate, 5);
    ramp_n(LOGO_BASE + 2 * TONES, silver, 4);
}

static const struct {
    const uint8_t *px;
    int w, h;
} logos[] = {
    [LOGO_CASTLE_BIG] = {castle_big_px, CASTLE_BIG_W, CASTLE_BIG_H},
    [LOGO_FRANK_BIG] = {frank_big_px, FRANK_BIG_W, FRANK_BIG_H},
    [LOGO_NIGHT_BIG] = {night_big_px, NIGHT_BIG_W, NIGHT_BIG_H},
    [LOGO_CASTLE_SMALL] = {castle_small_px, CASTLE_SMALL_W, CASTLE_SMALL_H},
    [LOGO_FRANK_SMALL] = {frank_small_px, FRANK_SMALL_W, FRANK_SMALL_H},
    [LOGO_NIGHT_SMALL] = {night_small_px, NIGHT_SMALL_W, NIGHT_SMALL_H},
};

int castlelogo_width(castlelogo_t l) { return logos[l].w; }
int castlelogo_height(castlelogo_t l) { return logos[l].h; }

void castlelogo_draw(int x0, int y0, castlelogo_t l) {
    uint8_t *fb = gfx_target_buf();
    const int w = logos[l].w;
    for (int y = 0; y < logos[l].h; y++) {
        if ((unsigned)(y0 + y) >= GFX_H) continue;
        for (int x = 0; x < w; x++) {
            const int v = logos[l].px[y * w + x];
            if (!v || (unsigned)(x0 + x) >= GFX_W) continue;
            fb[(y0 + y) * GFX_W + x0 + x] = v == 1 ? C_BLACK : (uint8_t)(LOGO_BASE + v - 2);
        }
    }
}
