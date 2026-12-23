/*
 * frank-castle — the welcome screen (see welcome.h): the castle on its rock
 * against a great moon, its windows lit, clouds and mist about it and bats
 * round its towers: one still picture; the logo over it as on the game's title.
 *
 * ui_bg holds the letters and the text over C_HOLE; the scene is put
 * together in PSRAM (320x240, each pixel 2x2) and drawn into the
 * holes (spans[]: where they are).
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include "welcome.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "castlelogo.h"
#include "ui_core.h"

/* the scene's colours, in the art entries */
#define T_SKY 0
#define N_SKY 30
#define T_MOON 30
#define N_MOON 12
#define T_STONE 42          /* the castle, dark to the moon's light on an edge */
#define N_STONE 10
#define T_MIST 52
#define N_MIST 12
#define T_LAMP 64
#define N_LAMP 5
#define T_BAT 69
#define C_HOLE (ART_BASE + 87)

#define LOGO_X ((GFX_W - 454) / 2)
#define LOGO_Y 34
#define FRANK_X (LOGO_X + 132)
#define FRANK_Y 18
#define NIGHT_X (LOGO_X + 124)
#define NIGHT_Y (LOGO_Y + 184)
#define NOTICE_Y 290
#define FOOT1_Y 444
#define FOOT2_Y 464
#define FRAMES 600
#define COLS (GFX_W / 2)
#define ROWS (GFX_H / 2)
#define MOON_X 166
#define MOON_Y 166
#define MOON_R 41

static uint32_t hash2(int x, int y) {
    uint32_t h = (uint32_t)x * 0x8DA6B343u ^ (uint32_t)y * 0xD8163841u;
    h ^= h >> 13;
    h *= 0x85EBCA6Bu;
    return h ^ (h >> 16);
}
static int lim(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static const uint8_t bayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};

static uint8_t sky[ROWS][COLS] UI_PSRAM_BSS;       /* in sixteenths of a tone of the sky's; 254, 255: moon or castle */
static uint8_t still[ROWS][COLS] UI_PSRAM_BSS;     /* what those are */
static uint8_t cloud[ROWS][512] UI_PSRAM_BSS;      /* long banks, coming round at 512 */
static uint8_t pic[ROWS][COLS] UI_PSRAM_BSS;       /* the frame */
static int8_t wave[256];                            /* a sine, 127 high */
#define LAMPS 64
static struct { uint8_t x, y, h; } lamp[LAMPS];
static int nlamps;

/* ---- the castle ---- */

static void stone(int x, int y, int tone16) {
    if ((unsigned)x >= COLS || (unsigned)y >= ROWS) return;
    sky[y][x] = 255;
    still[y][x] = (uint8_t)(T_STONE + lim((tone16 + bayer[y & 3][x & 3]) >> 4, 0, N_STONE - 1));
}

static void window(int x, int y, int h) {
    if (nlamps < LAMPS) lamp[nlamps].x = (uint8_t)x, lamp[nlamps].y = (uint8_t)y, lamp[nlamps++].h = (uint8_t)h;
}

/* a wall from y0 to the rock, its courses faint, the moon on its near edge */
static void wall(int x0, int x1, int y0, int y1, bool teeth) {
    const int near = abs(x0 - MOON_X) < abs(x1 - MOON_X) ? x0 : x1 - 1;
    for (int x = x0; x < x1; x++) {
        const int top = y0 - (teeth && (x - x0) % 4 < 2 ? 2 : 0);
        for (int y = top; y < y1; y++)
            stone(x, y, 26 + (x == near ? 52 : 0) + ((y - y0) % 5 == 4 ? -10 : 0) + (int)(hash2(x >> 1, y / 5) % 10) - (y - y0) / 6);
    }
}

/* a tower with a slate spire of `roof`, a finial on it, and small ones at its corners */
static void tower(int cx, int half, int top, int foot, int roof) {
    wall(cx - half, cx + half, top, foot, false);
    for (int k = 0; k < roof; k++) {
        const float f = (float)k / roof;                /* bell shaped */
        const int w = (int)lroundf((half + 1.6f) * f * (0.55f + 0.45f * f));
        for (int i = -w; i <= w; i++) stone(cx + i, top - roof + k, 14 + (abs(i) == w && (i < 0) == (cx > MOON_X) ? 56 : 0));
    }
    for (int k = 1; k < 6; k++) stone(cx, top - roof - k, 20);
    stone(cx - 1, top - roof - 3, 20), stone(cx + 1, top - roof - 3, 20);
    for (int i = -half - 1; i <= half; i++) stone(cx + i, top, 60), stone(cx + i, top + 1, 8);
    if (half >= 5)
        for (int s = -1; s <= 1; s += 2)
            for (int k = 0; k < 9; k++)
                for (int i = -k / 5; i <= k / 5; i++) stone(cx + s * half + i, top - 8 + k, 22);
}

static void buttress(int x0, int y0, int x1, int y1) {   /* a flying one: a thin arc between towers */
    for (int x = x0; x <= x1; x++) {
        const float u = (float)(x - x0) / (x1 - x0);
        const int y = (int)(y0 + (y1 - y0) * u - 5 * sinf(u * 3.1416f));
        stone(x, y, 52), stone(x, y + 1, 18), stone(x, y + 2, 10);
    }
}

static int rock(int x) {                                /* its top at x */
    const float u = (x - 160) / 160.0f, a = fabsf(u);
    float y = a < 0.40f ? 196 + 8 * a : 199.2f + (a - 0.40f) * 44;
    y += 2.4f * sinf(x * 0.21f) * a + 1.8f * sinf(x * 0.47f + 1) * a;
    return (int)y;
}

static void build(void) {
    for (int i = 0; i < 256; i++) wave[i] = (int8_t)lroundf(127 * sinf(i * 6.2832f / 256));
    for (int y = 0; y < ROWS; y++)
        for (int x = 0; x < COLS; x++) {
            const float dx = (x - MOON_X) / 118.0f, dy = (y - MOON_Y) / 84.0f, f = (float)y / ROWS;
            const float halo = expf(-(dx * dx + dy * dy) * 1.5f);
            sky[y][x] = (uint8_t)lim((int)(40 * f + 150 * halo + 4), 0, 230);
            if (y < 170 && hash2(x, y) % 540 == 0) sky[y][x] = (uint8_t)(150 + hash2(y, x) % 90);
            const float mx = x - MOON_X, my = y - MOON_Y, d = sqrtf(mx * mx + my * my);
            if (d < MOON_R) {
                /* seas and craters, in soft blots */
                static const int8_t blot[7][3] = {{-14, -12, 13}, {6, -20, 9}, {17, -3, 11}, {-22, 8, 9}, {-3, 6, 10}, {12, 17, 8}, {-9, 24, 7}};
                float v = 0.96f - 0.20f * (d / MOON_R) * (d / MOON_R);
                for (int k = 0; k < 7; k++) {
                    const float bx = mx - blot[k][0], by = my - blot[k][1], b = 1 - sqrtf(bx * bx + by * by) / blot[k][2];
                    if (b > 0) v -= 0.24f * (b < 0.5f ? b * 2 : 1);
                }
                sky[y][x] = 254;
                still[y][x] = (uint8_t)(T_MOON + lim(((int)(v * N_MOON * 16) + bayer[y & 3][x & 3] - 8) >> 4, 0, N_MOON - 1));
            }
        }
    for (int y = 0; y < ROWS; y++)
        for (int x = 0; x < 512; x++) {
            const float a = x * 6.2832f / 512, k = y * 0.16f;
            float v = sinf(a * 2 + k) + 0.7f * sinf(a * 5 - k * 1.7f + 2) + 0.5f * sinf(a * 11 + k * 2.7f) + 0.35f * sinf(a * 23 - k * 4.1f);
            cloud[y][x] = (uint8_t)lim((int)((v + 0.2f) * 34), 0, 96);
        }
    /* the far towers first, then the keep, then the walls before it */
    nlamps = 0;
    tower(96, 4, 168, 204, 20), tower(232, 4, 164, 204, 22), tower(112, 3, 158, 204, 18), tower(218, 3, 172, 204, 16);
    buttress(116, 172, 130, 164), buttress(196, 164, 216, 176);
    wall(128, 204, 172, 204, true);
    tower(134, 6, 156, 204, 24), tower(199, 6, 150, 204, 26);
    wall(146, 188, 156, 204, true);
    tower(152, 4, 142, 204, 20), tower(182, 4, 146, 204, 18);
    tower(167, 8, 134, 204, 0);
    for (int k = 0; k < 30; k++) {                      /* the throne room's crooked top, over its stair */
        const int w = (int)(9.6f * (k / 30.0f) * (0.4f + 0.6f * k / 30.0f)), off = (int)(3 * sinf(k * 0.10f));
        for (int i = -w; i <= w; i++) stone(167 + off + i, 105 + k, 14 + (i == -w || i == w ? 44 : 0));
    }
    for (int k = 1; k < 7; k++) stone(167, 105 - k, 20);
    wall(76, 146, 186, 208, true), wall(188, 250, 184, 208, true);
    tower(80, 5, 178, 210, 17), tower(246, 5, 174, 210, 19);
    for (int x = 0; x < COLS; x++)
        for (int y = rock(x); y < ROWS; y++) {
            const int d = y - rock(x), face = (int)(hash2((x + y / 3) >> 2, y >> 3) % 26);
            stone(x, y, (d < 1 ? 62 : 30) + face - d / 2 - abs(x - 160) / 9);
        }
    for (int x = 0; x < COLS; x++) {                    /* dead firs at the sides */
        if (abs(x - 160) < 92 || hash2(x, 77) % 6) continue;
        const int h = 8 + (int)(hash2(x, 5) % 15), base = rock(x) + 2;
        for (int k = 0; k < h; k++)
            for (int i = -(k * (k % 3 + 1)) / 9; i <= (k * (k % 3 + 1)) / 9; i++) stone(x + i, base - h + k, 4);
    }
    static const uint8_t lights[][3] = {{167, 142, 5}, {163, 142, 4}, {171, 142, 4}, {152, 150, 4}, {182, 154, 4}, {134, 164, 4}, {199, 158, 4},
                                        {199, 170, 4}, {134, 178, 4}, {112, 166, 3}, {218, 180, 3}, {96, 176, 3}, {232, 172, 3}, {80, 184, 4},
                                        {246, 180, 4}, {158, 170, 5}, {164, 170, 5}, {170, 170, 5}, {176, 170, 5}, {152, 184, 3}, {182, 184, 3},
                                        {104, 194, 3}, {120, 194, 3}, {212, 192, 3}, {228, 192, 3}, {164, 188, 6}, {167, 187, 7}, {170, 188, 6}};
    for (unsigned i = 0; i < sizeof lights / 3; i++) window(lights[i][0], lights[i][1], lights[i][2]);
}

/* ---- what moves ---- */

static void put(int x, int y, int c) {
    if ((unsigned)x < COLS && (unsigned)y < ROWS) pic[y][x] = (uint8_t)c;
}

/* a bat, `s` its half span: wings bent at the wrist, beating */
static void bat(int x, int y, int s, uint32_t at, int seed) {
    const int beat = wave[(at / 2 + (unsigned)seed * 61) & 255];
    for (int k = 0; k <= s; k++) {
        const int bend = k * 2 < s ? k : s - k;
        const int dy = -bend * 2 / 3 - k * beat / 190 + (k * 2 < s ? 0 : (k * 2 - s) / 4);
        const int thick = 1 + (s - k) / 3 - (k % 3 == 2);
        for (int j = 0; j <= thick; j++) put(x - k, y + dy + j, T_BAT), put(x + k, y + dy + j, T_BAT);
    }
    put(x - 1, y - 2, T_BAT), put(x + 1, y - 2, T_BAT), put(x, y - 1, T_BAT);
    for (int j = 0; j < 2 + s / 4; j++) put(x, y + j, T_BAT);
}

static void bats(uint32_t at) {
    for (int i = 0; i < 13; i++) {                      /* round the towers */
        const unsigned p = at / (17 + (unsigned)i % 5 * 4) + (unsigned)i * 41;
        const int r = 34 + i * 7;
        bat(MOON_X + wave[p & 255] * r / 127 * (i & 1 ? 1 : -1), 146 + wave[(p + 64) & 255] * (7 + i) / 127 + wave[(p * 3 + (unsigned)i * 30) & 255] / 30 - i,
            2 + i % 3, at, i);
    }
    for (int i = 0; i < 4; i++) {                       /* and past us, one after another */
        const float f = fmodf(at / 5600.0f + i * 0.27f, 1);
        const int side = i & 1 ? 1 : -1;
        bat(160 + (int)(side * (f * 210 - 16)), 190 - (int)(118 * f * f) - (int)(26 * f) + wave[(at / 9 + (unsigned)i * 70) & 255] / 24, 3 + (int)(f * 17), at, i * 3);
    }
}

static void compose(uint32_t at) {
    const unsigned drift = at / 90, low = at / 46;
    for (int y = 0; y < ROWS; y++) {
        ui_hal_pace();
        /* the mist lies about the rock's foot */
        const int depth = y < 176 ? 0 : lim((y - 176) * 5, 0, 150) - lim((y - 212) * 4, 0, 90);
        for (int x = 0; x < COLS; x++) {
            const int b = bayer[y & 3][x & 3], s = sky[y][x];
            int c;
            if (s < 254) {
                c = T_SKY + lim(((s + cloud[y][(x + drift) & 511]) * N_SKY / 21 + b) >> 4, 0, N_SKY - 1);
            } else {
                c = still[y][x];
                if (s == 254) {                         /* thin cloud over the moon */
                    const int v = cloud[y][(x + drift) & 511] - 44;
                    if (v > 0) c = T_MOON + lim(c - T_MOON - ((v / 2 + b) >> 4) - v / 20, 0, N_MOON - 1);
                }
            }
            if (depth) {
                const int m = (cloud[(y * 2) % ROWS][(x + low) & 511] + cloud[y][(x * 2 + 900 - low * 2 / 3) & 511]) * depth >> 8;
                if (m > 24 + b * 2) c = T_MIST + lim((m + b - 20) >> 3, 0, N_MIST - 1);
            }
            pic[y][x] = (uint8_t)c;
        }
    }
    for (int i = 0; i < nlamps; i++) {
        const int f = N_LAMP - 1 - (int)(hash2(i, (int)(at / 130)) % 5 == 0) - (int)(hash2(i * 7, (int)(at / 700)) % 7 == 0);
        for (int j = 0; j < lamp[i].h; j++) {
            put(lamp[i].x, lamp[i].y + j, T_LAMP + lim(f - (j == 0), 0, N_LAMP - 1));
            if (lamp[i].h > 3) put(lamp[i].x + 1, lamp[i].y + j, T_LAMP + lim(f - 1 - (j == 0), 0, N_LAMP - 1));
        }
    }
    bats(at);
}

/* ---- onto the screen ---- */

/* the holes of each line, from x0 to x1 (pixels): the letters' lines have
 * many; what does not fit stays as it was drawn last */
#define SPANS 64
typedef struct { uint8_t n; int16_t x[SPANS][2]; } spans_t;
static spans_t spans[GFX_H] UI_PSRAM_BSS;

static void find_spans(void) {
    for (int y = 0; y < GFX_H; y++) {
        const uint8_t *p = ui_bg + y * GFX_W;
        spans_t *s = &spans[y];
        s->n = 0;
        for (int x = 0; x < GFX_W && s->n < SPANS;) {
            while (x < GFX_W && p[x] != C_HOLE) x++;
            const int x0 = x;
            while (x < GFX_W && p[x] == C_HOLE) x++;
            if (x > x0) s->x[s->n][0] = (int16_t)x0, s->x[s->n++][1] = (int16_t)x;
        }
    }
}

static void show(uint8_t *fb) {
    uint8_t line[GFX_W];
    for (int r = 0; r < ROWS; r++) {
        for (int x = 0; x < COLS; x++) line[2 * x] = line[2 * x + 1] = (uint8_t)(ART_BASE + pic[r][x]);
        for (int k = 0; k < 2; k++) {
            ui_hal_pace();
            const spans_t *s = &spans[2 * r + k];
            uint8_t *d = fb + (2 * r + k) * GFX_W;
            for (int i = 0; i < s->n; i++) memcpy(d + s->x[i][0], line + s->x[i][0], (size_t)(s->x[i][1] - s->x[i][0]));
        }
    }
}

static void ramp(int base, int n, const uint32_t *stops, int nstops) {
    for (int i = 0; i < n; i++) {
        const int pos = i * (nstops - 1) * 256 / (n - 1), k = pos >> 8, f = pos & 255;
        pal_set(ART_BASE + base + i, pal_mix(stops[k], stops[k + 1 < nstops ? k + 1 : k], f));
    }
}
#define RAMP(base, n, ...) do { static const uint32_t s_[] = {__VA_ARGS__}; ramp(base, n, s_, (int)(sizeof s_ / 4)); } while (0)

static void palette(void) {
    theme_load_palette();
    RAMP(T_SKY, N_SKY, 0x05030C, 0x120C2C, 0x241A4C, 0x40306C, 0x64509C, 0x9880C8);
    RAMP(T_MOON, N_MOON, 0x5C4C88, 0x9C8CB4, 0xD8CCCC, 0xFFF8E0);
    RAMP(T_STONE, N_STONE, 0x040308, 0x0E0A1C, 0x1E1734, 0x3C3060, 0x7C68A8);
    RAMP(T_MIST, N_MIST, 0x181230, 0x2C2450, 0x4C4078, 0x7868A4);
    RAMP(T_LAMP, N_LAMP, 0x7C1804, 0xE84008, 0xFF9428, 0xFFE088);
    pal_set(ART_BASE + T_BAT, 0x020104);
    pal_set(C_HOLE, 0);
}

/* ---- text over it: outlined ---- */

static void outlined_center(const font_t *f, int y, const char *s, uint8_t r) {
    const int w = text_width(f, s, -1), x = GFX_W / 2 - w / 2;
    for (int dy = -2; dy <= 2; dy++)
        for (int dx = -2; dx <= 2; dx++)
            if (dx * dx + dy * dy <= 5 && (dx || dy)) text_draw(f, x + dx, y + dy, s, RAMP_SHADOW);
    text_draw(f, x, y, s, r);
}

bool welcome_run(const char *board, const char *version, const char *clocks, const char *notice) {
    palette();
    build();
    memset(ui_bg, C_HOLE, GFX_W * GFX_H);
    gfx_target(ui_bg);
    castlelogo_draw(FRANK_X, FRANK_Y, LOGO_FRANK_BIG);
    castlelogo_draw(NIGHT_X, NIGHT_Y, LOGO_NIGHT_BIG);
    castlelogo_draw(LOGO_X, LOGO_Y, LOGO_CASTLE_BIG);
    if (notice) outlined_center(&font_bold, NOTICE_Y, notice, RAMP_ACCENT);
    outlined_center(&font_bold, FOOT1_Y - 24, "F12, or Home on a gamepad: settings", RAMP_TEXT);
    /* the version, the board and its clocks, and the author, at the foot */
    char foot[96];
    snprintf(foot, sizeof foot, "v%s  \xC2\xB7  %s  \xC2\xB7  %s", version, board, clocks);
    outlined_center(&font_small, FOOT1_Y, foot, RAMP_TEXT);
    outlined_center(&font_small, FOOT2_Y, "\xC2\xA9 2026 Mikhail Matveev, https://rh1.tech", RAMP_TEXT);
    gfx_target(NULL);
    /* one still picture: nothing is drawn while it shows, so the scanout has
     * the memory to itself */
    find_spans();
    ui_restore();
    compose(3000);
    show(ui_back);
    ui_mouse_show(false);
    ui_show(0);
    ui_present();
    ui_input_flush();
    ui_fade_in(16);

    const uint32_t t0 = ui_hal_ms();
    uint32_t in = 0;
    while (ui_hal_ms() - t0 < FRAMES * 1000u / 60) {
        in = ui_input(NULL);
        if (in & UI_BTN_MOUSE && !ui_clicked) in &= ~UI_BTN_MOUSE;
        if (in) break;
        ui_hal_wait_vblank();
    }
    ui_fade_out(16);
    ui_mouse_show(true);
    return in & (UI_BTN_MENU | UI_BTN_START | UI_BTN_SELECT);
}
