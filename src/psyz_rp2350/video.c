/*
 * frank-castle — psyz video backend: PS1 display state, HDMI scanout, VSync.
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * https://github.com/rh1tech/frank-castle
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The game double-buffers inside VRAM and tells the GPU which rectangle to
 * show (GP1 display area + display mode). Scanout reads that rectangle
 * straight from the VRAM model in PSRAM: for every source row a DMA copies the
 * pixels into an SRAM line buffer one row ahead of the beam, and the HSTX
 * line callback only hands that buffer over (or a copy: scan lines, the frame
 * counter). 256/320/368-wide modes are
 * pixel-doubled to 640 by the HSTX DMA; 512/640-wide modes are shown 1:1.
 * Display parameters are latched at vblank, so a frame never tears.
 *
 * The firmware's menus are a 640x480 screen of palette pixels in PSRAM, put
 * through the same ring: a row lands at the tail of its slot and is turned
 * into 15 bits in place.
 */

#include <psyz.h>
#include <psyz/video.h>
#include "draw.h"
#include "vram_pitch.h"
#include "psx_video.h"
#include "castle_video.h"
#include "font_digits.h"
#include "frank/platform.h"

#include "pico/stdlib.h"
#include "hardware/dma.h"
#include "hardware/sync.h"
#include "hardware/structs/xip_aux.h"
#include "hardware/structs/xip_ctrl.h"
#include "hardware/xip_cache.h"

#include <stdio.h>
#include <string.h>

#define VRAM_W 1024
#define VRAM_H 512
#define OUT_W 640
#define OUT_H 480

extern u16 g_PsxVram[VRAM_PITCH * VRAM_H];
#define vram g_PsxVram

/* ---- display state written by the game (core 0) ---- */
static volatile int disp_x, disp_y;
static volatile int disp_w = 256, disp_h = 240;
static volatile bool disp_on = true;

/* ---- latched at vblank, read by the scanout (core 1 IRQ) ---- */
static volatile int frame_x, frame_y, frame_w = 256;
static volatile bool frame_on;
static volatile bool frame_native;   /* 512/640 modes: one VRAM pixel per output pixel */
static volatile int frame_copy_px;   /* pixels copied from VRAM per row */
static volatile int frame_src_x;     /* VRAM x of the first copied pixel */
static volatile int frame_pad;       /* black pixels before the copied ones */
/* 368/384 modes fill the 640 output columns like a TV does: the row lands at
 * the tail of its ring slot and is widened in place, nearest neighbour.
 * Safe in place: output pixel j reads tail pixel xmap[j] >= j. */
static volatile bool frame_expand;
static uint16_t xmap[OUT_W];
/* when the frame is held in an SRAM framebuffer slot (gpu_fast.c) */
static const u16 *volatile frame_sram;
/* The menus' screen (src/ui), shown instead of the game while set. Latched at
 * vblank like any display change. */
static const uint8_t *volatile ui_fb;
static const uint8_t *volatile frame_ui;     /* latched */
static volatile int frame_rows = OUT_H / 2;
static uint16_t ui_pal[2][256] __attribute__((aligned(4)));
static volatile int ui_pal_front, ui_pal_pending = -1;
/* black, from SRAM, whatever VRAM holds (Video_HoldBlack) */
static volatile bool hold_black;
volatile uint32_t scan_sram, scan_psram; /* latches by source (diagnostic) */
static volatile int frame_sram_stride, frame_sram_r0, frame_sram_r1;

/* Ring of line buffers filled by the core 1 main loop (PsxVideo_Core1Loop)
 * a few source rows ahead of the beam. The copy is done by the CPU through the
 * XIP cache, never by DMA: all DMA channels share one bus master, and a PSRAM
 * read stalled behind the game's own traffic would also stall the HSTX
 * channel and break HDMI timing. The HSTX IRQ only touches SRAM. */
#define NBUF 14
static uint16_t line_buf[NBUF][OUT_W] __attribute__((aligned(4)));
static uint16_t black_line[OUT_W / 2] __attribute__((aligned(4)));
static volatile uint32_t vblank_count;
volatile uint32_t psxv_late_by[8];
volatile uint32_t psxv_late_band[8]; /* late rows by 32-row band (perf log) */
volatile int psxv_beam_row;    /* source row being shown, -1 in vblank */
volatile int psxv_fill_row;    /* next source row the loop will copy */
#define beam_row psxv_beam_row
#define fill_row psxv_fill_row
static volatile uint32_t frame_seq;
static volatile bool latch_request; /* display changed by the game */
volatile uint32_t psxv_late_rows; /* rows not copied in time (diagnostic) */

/* Like the PS1, a display change made during vblank (games flip right after
 * VSync returns) applies to the frame about to be shown; one made later
 * waits for the next vblank. The core 1 loop does the re-latch. */
void Draw_DisplayEnable(unsigned int on) {
    disp_on = on != 0;
    latch_request = true;
}

void Draw_DisplayArea(unsigned int x, unsigned int y) {
    disp_x = (int)(x & 1023);
    disp_y = (int)(y & 511);
    latch_request = true;
}

void Draw_DisplayHorizontalRange(unsigned int start, unsigned int end) {
    (void)start;
    (void)end;
}

void Draw_DisplayVerticalRange(unsigned int start, unsigned int end) {
    (void)start;
    (void)end;
}

void Draw_SetDisplayMode(DisplayMode *mode) {
    static const int widths[4] = {256, 320, 512, 640};
    disp_w = mode->horizontal_resolution_368 ? 368 : widths[mode->horizontal_resolution & 3];
    disp_h = mode->vertical_resolution ? 480 : 240;
    latch_request = true;
}

void Draw_PutDispEnv(DISPENV *disp) { (void)disp; }

/* ------------------------------------------------------------------ */
/* Scanout (core 1)                                                    */
/* ------------------------------------------------------------------ */

/* A game may know better than the GP1 display area which buffer is complete
 * (SOTN flips with PutDispEnv only after VSync returns, often after active
 * video has begun). Return true and the origin to override. */
bool __attribute__((weak)) Psyz_DisplayOrigin(int *x, int *y) {
    (void)x;
    (void)y;
    return false;
}

/* Display origin supplied by the game (Psyz_DisplayOrigin), sampled on the
 * game core at VSync: the scanout IRQ must not run flash code or touch
 * PSRAM, a stall there desyncs the HDMI DMA. */
static volatile int game_disp_x, game_disp_y;
static volatile bool game_disp_valid;

static void stream_drop(void);
static void __not_in_flash_func(latch_frame)(void) {
    const uint8_t *ui = ui_fb;
    frame_ui = ui;
    frame_rows = ui ? OUT_H : OUT_H / 2;
    int w = ui ? OUT_W : disp_w;
    int ox = disp_x, oy = disp_y;
    if (game_disp_valid) {
        ox = game_disp_x;
        oy = game_disp_y;
    }
    if (ui) ox = oy = 0;
    frame_on = ui ? true : disp_on && !hold_black;
    frame_x = ox & (VRAM_W - 1);
    frame_y = oy & (VRAM_H - 1);
    frame_w = w;
    frame_expand = w == 368 || w == 384;
    frame_native = w >= 512 || frame_expand;
    int out = frame_native ? OUT_W : OUT_W / 2;
    frame_copy_px = w > out ? out : w;
    frame_src_x = frame_x + (w > out ? (w - out) / 2 : 0);
    if (frame_src_x + frame_copy_px > VRAM_W) frame_copy_px = VRAM_W - frame_src_x;
    frame_pad = frame_expand ? (out - frame_copy_px) & ~1 : (out - frame_copy_px) / 2;
    static int xmap_w;
    if (frame_expand && xmap_w != frame_copy_px) {
        xmap_w = frame_copy_px;
        for (int j = 0; j < OUT_W; j++) xmap[j] = (uint16_t)(frame_pad + j * xmap_w / OUT_W);
    }
    /* ring rows keep black borders: clear them whenever the geometry changes */
    static int last_pad = -1, last_px = -1;
    static bool was_ui;      /* its rows fill the slots, borders and all */
    const bool left_ui = was_ui && !ui;
    was_ui = ui != NULL;
    if (left_ui) stream_drop();   /* one of them on its way would land after the clearing */
    if (frame_pad != last_pad || frame_copy_px != last_px || left_ui) {
        uint32_t *p = (uint32_t *)line_buf;
        for (unsigned i = 0; i < sizeof(line_buf) / 4; i++) p[i] = 0;
        last_pad = frame_pad;
        last_px = frame_copy_px;
    }
    extern bool Gpu_ScanoutSource(int x, int y, const u16 **row0, int *stride, int *r0, int *r1);
    const u16 *base;
    int stride, r0, r1;
    extern volatile uint32_t scan_sram, scan_psram;
    if (!ui && Gpu_ScanoutSource(frame_x, frame_y, &base, &stride, &r0, &r1)) {
        scan_sram++;
        frame_sram = frame_w == 256 ? base : NULL; /* picture + right margin (PSXV_LINE_DOUBLE_LM) */
        frame_sram_stride = stride;
        frame_sram_r0 = r0;
        frame_sram_r1 = r1;
    } else {
        scan_psram++;
        frame_sram = NULL;
    }
}

static void __not_in_flash_func(on_vsync)(void) {
    vblank_count++;
    if (ui_pal_pending >= 0) ui_pal_front = ui_pal_pending, ui_pal_pending = -1;
    latch_request = false;
    latch_frame();
    beam_row = -1;
    fill_row = 0;
    frame_seq++;
}

/* ---- over the picture: scan lines and the frame counter ---- */

static volatile int dark = 16;               /* a doubled row's second line, in sixteenths */
static volatile int fps_w;                   /* the counter's width in pixels, 0: none */
static uint32_t fps_bits[FPS_FONT_H];        /* "60": two digits, the leftmost pixel in bit 31 */
#define NOVER 2                              /* the DMA reads a line up to two after the callback */
static uint32_t over_buf[NOVER][OUT_W / 2] __attribute__((section(".scratch_x.over_buf")));   /* its free half */

void Video_SetScanlines(int strength) { dark = 16 - strength * 14 / 10; }

/* `src` through the scan lines and the counter, into a buffer of ours. n
 * pixels, the picture's right edge at `right`; `wide`: a pixel per output
 * pixel, so the digits are two wide */
static const uint16_t *__not_in_flash_func(overlay)(const uint16_t *src, uint32_t out_line, int n, int right, bool wide) {
    static uint32_t next;
    uint32_t *dst = over_buf[next];
    next = (next + 1) % NOVER;
    const uint32_t *s = (const uint32_t *)src;
    const uint32_t k = out_line & 1 ? (uint32_t)dark : 16;
    if (k == 16) {
        for (int i = 0; i < n / 2; i++) dst[i] = s[i];
    } else {
        for (int i = 0; i < n / 2; i++) {
            const uint32_t c = s[i];
            dst[i] = ((c & 0x001F001Fu) * k >> 4 & 0x001F001Fu) | ((c >> 5 & 0x001F001Fu) * k >> 4 & 0x001F001Fu) << 5 |
                     ((c >> 10 & 0x001F001Fu) * k >> 4 & 0x001F001Fu) << 10;
        }
    }
    const int row = (int)(out_line >> 1) - FPS_Y, w = fps_w;
    if (w && row >= 0 && row <= FPS_FONT_H) {
        uint16_t *d = (uint16_t *)dst;
        const uint32_t ink = row < FPS_FONT_H ? fps_bits[row] : 0, shade = row ? fps_bits[row - 1] >> 1 : 0;
        const int z = wide ? 2 : 1, x0 = right - (w + 4) * z;
        for (int x = 0; x <= w; x++) {
            const uint32_t b = 0x80000000u >> x;
            if (!((ink | shade) & b)) continue;
            const uint16_t c = ink & b ? 0x7FFF : 0;
            d[x0 + x * z] = c;
            if (wide) d[x0 + x * z + 1] = c;
        }
    }
    return (const uint16_t *)dst;
}

static void __not_in_flash_func(on_line)(uint32_t out_line, psxv_line_t *line) {
    if (!frame_on) {
        line->pixels = black_line;
        line->mode = PSXV_LINE_DOUBLE;
        return;
    }
    const bool ui = frame_ui != NULL;
    int row = (int)(ui ? out_line : out_line >> 1);
    beam_row = row;
    const bool over = !ui && ((dark != 16 && (out_line & 1)) || (fps_w && (uint32_t)(row - FPS_Y) <= FPS_FONT_H));
    line->mode = frame_native ? PSXV_LINE_NATIVE : PSXV_LINE_DOUBLE;
    const u16 *sram = frame_sram;
    if (sram && row >= frame_sram_r0 && row < frame_sram_r1) {
        /* straight from the SRAM framebuffer: no copy, no deadline. Its rows
         * hold the picture and the right margin; the HSTX sends the left one */
        line->pixels = sram + row * frame_sram_stride;
        line->mode = PSXV_LINE_DOUBLE_LM;
        if (over) line->pixels = overlay(line->pixels, out_line, (OUT_W - PSXV_LM_OUT) / 2, 256, false);
        return;
    }
    if (row >= fill_row) { /* shows whatever the slot held */
        extern volatile uint8_t gpu_c1_state;
        psxv_late_rows++;
        psxv_late_by[gpu_c1_state & 7]++;
        psxv_late_band[(row >> 6) & 7]++;
    }
    line->pixels = line_buf[row % NBUF];
    if (over) line->pixels = overlay(line->pixels, out_line, frame_native ? OUT_W : OUT_W / 2, frame_native ? OUT_W : (OUT_W / 2 + frame_w) / 2, frame_native);
}

/* Core 0: the menus' screen from the next vblank on, NULL: the game again.
 * Returns once the scanout has taken it. */
void Video_SetUi(const uint8_t *fb) {
    if (ui_fb == fb) return;
    ui_fb = fb;
    latch_request = true;
    Video_WaitVblank();
}

/* Core 0, between rows drawn in the menus: back-to-back PSRAM accesses starve
 * core 1's row fetches. Wait while the ring's lead over the beam is short. */
void Video_PsramPace(void) {
    const uint32_t t0 = time_us_32();
    while (frame_ui && beam_row >= 0 && fill_row < frame_rows && fill_row - beam_row < NBUF - 6 && time_us_32() - t0 < 400)
        tight_loop_contents();
}

bool Video_WaitVblank(void) {
    const uint32_t v = vblank_count;
    const absolute_time_t end = make_timeout_time_ms(50);
    while (vblank_count == v && !time_reached(end)) tight_loop_contents();
    return vblank_count != v;
}

void Video_SetUiPalette(const uint32_t *rgb) {
    const absolute_time_t until = make_timeout_time_ms(50);
    while (ui_pal_pending >= 0 && !time_reached(until)) tight_loop_contents();
    const int n = ui_pal_front ^ 1;
    for (int i = 0; i < 256; i++)
        ui_pal[n][i] = (uint16_t)((rgb[i] >> 19 & 31) | (rgb[i] >> 11 & 31) << 5 | (rgb[i] >> 3 & 31) << 10);
    __dmb();
    ui_pal_pending = n;
}

/* Core 0, the game paused: its frame as 320x240 palette pixels (the paused
 * menu's backdrop). The colours by 4 bits a channel, the 255 most seen kept;
 * the others get the nearest. */
void Video_Shot(uint8_t *shot, uint8_t (*rgb)[3]) {
    uint16_t row16[320];
    static uint16_t count[4096] __attribute__((section(".psram_bss.shot")));
    static uint32_t sum[4096][3] __attribute__((section(".psram_bss.shot")));
    static uint8_t index[4096] __attribute__((section(".psram_bss.shot")));
    memset(count, 0, sizeof count);
    memset(sum, 0, sizeof sum);
    memset(rgb, 0, 256 * 3);
    const int w = frame_w, pw = w == 512 ? 256 : w > 320 ? 320 : w, pad = (320 - pw) / 2;
    uint8_t kept[256][3];
    int n = 1;
    for (int pass = 0; pass < 2; pass++) {
        for (int y = 0; y < 240; y++) {
            const bool in_sram = frame_sram && y >= frame_sram_r0 && y < frame_sram_r1;
            const u16 *src = in_sram ? frame_sram + y * frame_sram_stride : vram + ((frame_y + y) & (VRAM_H - 1)) * VRAM_PITCH;
            for (int x = 0; x < 320; x++) {
                const int px = x - pad;
                if (px < 0 || px >= pw || !disp_on) {
                    row16[x] = 0;
                } else {
                    const int sx = px * w / pw;
                    row16[x] = in_sram ? src[sx] : src[(frame_x + sx) & (VRAM_W - 1)];
                }
            }
            for (int x = 0; x < 320; x++) {
                const unsigned c = row16[x], red = c & 31, g = c >> 5 & 31, b = c >> 10 & 31;
                const unsigned cell = (red >> 1) << 8 | (g >> 1) << 4 | b >> 1;
                if (pass) shot[y * 320 + x] = index[cell];
                else if (count[cell] < 65535) count[cell]++, sum[cell][0] += red, sum[cell][1] += g, sum[cell][2] += b;
            }
        }
        if (pass) break;
        memset(index, 0, sizeof index);
        for (unsigned limit = 32768; limit && n < 256; limit /= 2)   /* the most seen first, by halves */
            for (int k = 0; k < 4096 && n < 256; k++) {
                if (count[k] < limit || index[k]) continue;
                for (int i = 0; i < 3; i++) kept[n][i] = rgb[n][i] = (uint8_t)(sum[k][i] * 255 / (31 * count[k]));
                index[k] = (uint8_t)n++;
            }
        for (int k = 0; k < 4096; k++) {
            if (!count[k] || index[k]) continue;
            int best = 1 << 30;
            for (int i = 1; i < n; i++) {
                const int dr = (k >> 8) * 17 - kept[i][0], dg = (k >> 4 & 15) * 17 - kept[i][1], db = (k & 15) * 17 - kept[i][2];
                const int d = dr * dr + dg * dg + db * db;
                if (d < best) best = d, index[k] = (uint8_t)i;
            }
        }
    }
}

/* Core 0: black until released (the game's start-up, between the loading
 * page and its first frame: VRAM half drawn) */
void Video_HoldBlack(bool on) {
    if (hold_black == on) return;
    hold_black = on;
    latch_request = true;
}

void PsxVideo_Init(void) {
    psxv_init();
    psxv_set_mode(OUT_W, OUT_H);
    psxv_set_audio_sample_rate(44100);
    psxv_set_line_callback(on_line);
    psxv_set_vsync_callback(on_vsync);
}

/* The HSTX DMA reads a ring slot up to two output lines after on_line handed
 * it over, so filling stays NBUF-3 rows ahead at most: never refill a slot
 * that may still be in flight. */
#define FILL_AHEAD (NBUF - 3)

/* Rows scanned out of PSRAM are fetched by the XIP stream engine: it reads
 * in long QSPI bursts into a FIFO that a DREQ-paced DMA channel drains into
 * the ring. Reading through the cache costs one QSPI transaction per 8-byte
 * line and kept core 1 busy ~40% of the time in the 512-wide title mode;
 * the stream leaves core 1 free to rasterize. A DMA reading PSRAM directly
 * would stall the DMA master (and the HSTX channels) on every access, the
 * FIFO never does. One row is in flight at a time. */
static int stream_ch = -1;
static volatile int stream_row = -1; /* row in flight, -1: idle */
static uint32_t stream_row_seq;
volatile uint32_t psxv_stream_rows;

/* The channel is configured once (stream_setup); a transfer only sets the
 * destination and length: the rasterizer starts ~1500 row fetches a frame
 * on the title screen. */
static void stream_setup(void) {
    dma_channel_config c = dma_channel_get_default_config(stream_ch);
    channel_config_set_transfer_data_size(&c, DMA_SIZE_32);
    channel_config_set_read_increment(&c, false);
    channel_config_set_write_increment(&c, true);
    channel_config_set_dreq(&c, DREQ_XIP_STREAM);
    dma_channel_configure(stream_ch, &c, NULL, &xip_aux_hw->stream, 0, false);
}

static inline void stream_start(const uint32_t *src, uint32_t *dst, uint32_t words) {
    dma_channel_set_write_addr(stream_ch, dst, false);
    dma_channel_set_trans_count(stream_ch, words, false);
    xip_ctrl_hw->stream_addr = (uint32_t)(uintptr_t)src;
    xip_ctrl_hw->stream_ctr = words;
    dma_channel_start(stream_ch);
}

volatile uint32_t psxv_stream_rescues;

static void __not_in_flash_func(stream_abort)(void) {
    dma_channel_abort(stream_ch);
    xip_ctrl_hw->stream_ctr = 0;
    /* leftover words would be read first by the next stream */
    while (!(xip_ctrl_hw->stat & XIP_STAT_FIFO_EMPTY_BITS)) (void)xip_aux_hw->stream;
}

static void __not_in_flash_func(stream_drop)(void) {
    if (stream_row < 0) return;
    stream_abort();
    stream_row = -1;
}

/* Core 1, before the scanout loop starts: claim a channel and check that
 * the stream engine really reads the PSRAM window on this board. */
void Video_StreamInit(void) {
    static uint32_t probe[64] __attribute__((aligned(4)));
    uint32_t *ps = (uint32_t *)&vram[511 * VRAM_PITCH]; /* last VRAM row, unused at boot */
    uint32_t *ps_unc = (uint32_t *)((uintptr_t)ps + (0x15000000u - 0x11000000u));
    xip_cache_clean_range((uintptr_t)ps - XIP_BASE, sizeof(probe));
    xip_cache_invalidate_range((uintptr_t)ps - XIP_BASE, sizeof(probe));
    for (int i = 0; i < 64; i++) ps_unc[i] = 0xA5000000u ^ (uint32_t)i * 0x01010101u;
    stream_ch = dma_claim_unused_channel(false);
    if (stream_ch < 0) return;
    stream_setup();
    stream_start(ps, probe, 64);
    absolute_time_t t = make_timeout_time_us(1000);
    while (dma_channel_is_busy(stream_ch) && !time_reached(t)) tight_loop_contents();
    bool ok = !dma_channel_is_busy(stream_ch);
    for (int i = 0; ok && i < 64; i++) ok = probe[i] == (0xA5000000u ^ (uint32_t)i * 0x01010101u);
    for (int i = 0; i < 64; i++) ps_unc[i] = 0;
    printf("scanout: XIP stream %s\n", ok ? "ok" : "FAILED, using CPU copies");
    if (!ok) {
        dma_channel_abort(stream_ch);
        xip_ctrl_hw->stream_ctr = 0;
        dma_channel_unclaim(stream_ch);
        stream_ch = -1;
    }
}

static inline void __attribute__((always_inline)) expand_row(uint16_t *line) {
    for (int j = 0; j < OUT_W; j += 4) {
        uint16_t a = line[xmap[j]], b = line[xmap[j + 1]], c = line[xmap[j + 2]], d = line[xmap[j + 3]];
        line[j] = a; line[j + 1] = b; line[j + 2] = c; line[j + 3] = d;
    }
}

/* 640 palette pixels at the slot's tail into the 15-bit row, in place: the
 * front is written no sooner than its pixels were read */
static void __not_in_flash_func(ui_row)(uint16_t *line, const uint32_t *src) {
    const uint16_t *p = ui_pal[ui_pal_front];
    uint32_t *dst = (uint32_t *)line;
    for (int i = 0; i < OUT_W / 4; i++) {
        const uint32_t s = src[i];
        dst[2 * i] = p[s & 0xff] | (uint32_t)p[(s >> 8) & 0xff] << 16;
        dst[2 * i + 1] = p[(s >> 16) & 0xff] | (uint32_t)p[s >> 24] << 16;
    }
}
#define UI_TAIL(line) ((uint32_t *)(void *)((uint8_t *)(line) + OUT_W))

/* The scanout row in flight has landed: account for it. */
static inline void stream_retire(void) {
    /* a vblank during the transfer restarted the frame: drop the row */
    if (stream_row_seq == frame_seq && fill_row == stream_row) {
        uint16_t *line = line_buf[stream_row % NBUF];
        if (frame_ui) ui_row(line, UI_TAIL(line));
        else if (frame_expand) expand_row(line);
        fill_row = stream_row + 1;
    }
    stream_row = -1;
}

/* The rasterizer (core 1, like the scanout) borrows the stream engine to
 * fetch 8/15bpp texture rows into SRAM in one burst instead of a cache miss
 * per 8 bytes. One transfer at a time: a texture fetch waits for a scanout
 * row in flight, the scanout waits for a texture row (a few us). */
static bool tex_inflight;

volatile uint32_t tex_wait_us, tex_fetches; /* diagnostic */
bool __not_in_flash_func(Video_TexFetch)(const void *src, void *dst, uint32_t words) {
    if (stream_ch < 0) return false;
    uint32_t t0 = time_us_32();
    while (dma_channel_is_busy(stream_ch)) tight_loop_contents();
    tex_wait_us += time_us_32() - t0;
    tex_fetches++;
    if (stream_row >= 0) stream_retire();
    tex_inflight = true;
    stream_start((const uint32_t *)src, (uint32_t *)dst, words);
    return true;
}

void __not_in_flash_func(Video_TexWait)(void) {
    if (!tex_inflight) return;
    uint32_t t0 = time_us_32();
    while (dma_channel_is_busy(stream_ch)) tight_loop_contents();
    tex_wait_us += time_us_32() - t0;
    tex_inflight = false;
}

/* fill_one() for the menus' screen: a row a line, twice the game's rate. The
 * next row is on its way while the last one goes through the palette; a row
 * the beam has passed is left out, so that one delay costs a few rows and
 * not the rest of the frame. */
static bool __not_in_flash_func(ui_fill)(void) {
    const uint32_t seq = frame_seq;
    int done = -1;
    if (stream_row >= 0) {
        const uint32_t t0 = time_us_32();
        while (dma_channel_is_busy(stream_ch)) {
            if (stream_row_seq == seq && stream_row > beam_row + 5) return false;
            if (stream_row_seq != frame_seq) {
                stream_abort();
                stream_row = -1;
                break;
            }
            if (stream_row <= beam_row + 2 && time_us_32() - t0 > 12) {
                /* core 0 draws without a pause, and its accesses go before
                 * the stream's: the rest by the CPU, which gets its turn */
                const uint32_t left = dma_channel_hw_addr(stream_ch)->transfer_count & 0xFFFFu;
                stream_abort();
                const uint32_t *src = (const uint32_t *)(frame_ui + stream_row * OUT_W);
                uint32_t *dst = UI_TAIL(line_buf[stream_row % NBUF]);
                for (uint32_t i = OUT_W / 4 - left; i < OUT_W / 4; i++) dst[i] = src[i];
                psxv_stream_rescues++;
                break;
            }
        }
        if (stream_row >= 0 && stream_row_seq == seq && fill_row == stream_row) done = stream_row;
        stream_row = -1;
    }
    int row = done >= 0 ? done + 1 : fill_row;
    if (row <= beam_row + 1 && beam_row >= 0) row = beam_row + 2;
    const bool more = frame_on && row < frame_rows && row <= beam_row + FILL_AHEAD;
    if (more) {
        const uint32_t *src = (const uint32_t *)(frame_ui + row * OUT_W);
        if (stream_ch < 0) {
            ui_row(line_buf[row % NBUF], src);
            if (seq == frame_seq) fill_row = row + 1;
            return true;
        }
        xip_cache_clean_range((uintptr_t)src - XIP_BASE, OUT_W);
        if (tex_inflight) {
            while (dma_channel_is_busy(stream_ch)) tight_loop_contents();
            tex_inflight = false;
        }
        stream_row = row;
        stream_row_seq = seq;
        stream_start(src, UI_TAIL(line_buf[row % NBUF]), OUT_W / 4);
    }
    if (done >= 0) ui_row(line_buf[done % NBUF], UI_TAIL(line_buf[done % NBUF]));
    if (seq == frame_seq) fill_row = more ? row : done >= 0 ? done + 1 : fill_row;
    return more || done >= 0;
}

/* Copy the next scanout row into the ring if the beam needs it. Returns
 * false when the ring is far enough ahead (or nothing is shown, or the
 * row in flight has not landed yet). */
static inline bool __attribute__((always_inline)) fill_one(void) {
    if (__builtin_expect(frame_ui != NULL, 0)) return ui_fill();
    if (stream_row >= 0) {
        /* the beam is about to reach the row in flight: wait for it rather
         * than issue more PSRAM reads that would starve the stream further */
        while (dma_channel_is_busy(stream_ch)) {
            if (stream_row_seq != frame_seq) {
                /* a row of the previous frame: drop it, row 0 is due */
                stream_abort();
                stream_row = -1;
                break;
            }
            if (stream_row > beam_row + 3) return false;
            if (stream_row <= beam_row + 2) {
                /* About to be shown. Stop issuing PSRAM reads: with core 1
                 * idle the stream gets the QMI and lands in a few tens of us,
                 * cheaper than copying the row by CPU. Rescue only a stream
                 * that is still stuck after 40 us. */
                uint32_t t0 = time_us_32();
                while (dma_channel_is_busy(stream_ch) && time_us_32() - t0 < 40) tight_loop_contents();
                if (!dma_channel_is_busy(stream_ch)) break;
                stream_abort();
                psxv_stream_rescues++;
                stream_row = -1;
                break;
            }
        }
        if (stream_row < 0) goto copy;
        stream_retire();
    }
copy:;
    uint32_t seq = frame_seq;
    int row = fill_row;
    if (!frame_on || row >= frame_rows || row > beam_row + FILL_AHEAD) return false;
    bool urgent = row <= beam_row + 2;
    if (frame_sram && row >= frame_sram_r0 && row < frame_sram_r1) {
        /* the line callback reads this row straight from SRAM */
        if (seq == frame_seq) fill_row = row + 1;
        return true;
    }
    const uint32_t *src = (const uint32_t *)&vram[((frame_y + row) & (VRAM_H - 1)) * VRAM_PITCH + frame_src_x];
    uint16_t *dst16 = &line_buf[row % NBUF][frame_pad];
    const int n = frame_copy_px;
    if (stream_ch >= 0 && !urgent && !(((uintptr_t)src | (uintptr_t)dst16) & 3)) {
        /* the stream bypasses the cache: commit any pending writes first */
        xip_cache_clean_range((uintptr_t)src - XIP_BASE, (uint32_t)n * 2);
        if (tex_inflight) { /* a texture row is still coming in */
            while (dma_channel_is_busy(stream_ch)) tight_loop_contents();
            tex_inflight = false;
        }
        stream_row = row;
        stream_row_seq = seq;
        psxv_stream_rows++;
        stream_start(src, (uint32_t *)dst16, (uint32_t)n / 2);
        return true;
    }
    if (!(((uintptr_t)src | (uintptr_t)dst16) & 3)) {
        /* 8 words per step: back-to-back PSRAM reads keep the QMI busy */
        uint32_t *dst = (uint32_t *)dst16;
        int w = n / 2, i = 0;
        for (; i + 8 <= w; i += 8) {
            uint32_t a = src[i], b = src[i + 1], c = src[i + 2], d = src[i + 3];
            uint32_t e = src[i + 4], f = src[i + 5], g = src[i + 6], h = src[i + 7];
            dst[i] = a; dst[i + 1] = b; dst[i + 2] = c; dst[i + 3] = d;
            dst[i + 4] = e; dst[i + 5] = f; dst[i + 6] = g; dst[i + 7] = h;
        }
        for (; i < w; i++) dst[i] = src[i];
    } else {
        const uint16_t *s16 = (const uint16_t *)src;
        for (int i = 0; i < n; i++) dst16[i] = s16[i];
    }
    if (frame_expand) expand_row(line_buf[row % NBUF]);
    /* a vblank in the middle of the copy restarts the frame */
    if (seq == frame_seq) fill_row = row + 1;
    return true;
}

/* Core 1, from inside long work (big primitives, slot copies): keep the
 * ring ahead of the beam so wide modes scanned from PSRAM never show stale
 * rows. Cheap when nothing is due (see Video_ScanPoll in video.h). */
void __not_in_flash_func(Video_ScanFill)(void) {
    while (fill_one()) {
    }
}

/* psyz's XA decoder, between sound groups: a whole sector is ~1 ms of
 * work, longer than the ring's lead in the wide modes scanned from PSRAM.
 * Core 1 mixes too, so keep the scanout fed from there. */
void __not_in_flash_func(Psyz_AudioYield)(void) {
    if (get_core_num() == 1 && fill_row <= beam_row + 10 && fill_row < 240) Video_ScanFill();
}

/* Core 1, between rows of a slot flush: the flush's back-to-back PSRAM
 * writes would starve the stream, so bring the ring fully up to date (and
 * wait for the row in flight) before every flush row. */
void __not_in_flash_func(Video_ScanSync)(void) {
    for (;;) {
        while (fill_one()) {
        }
        if (stream_row < 0) return;
        if (stream_row_seq != frame_seq || stream_row > beam_row + 6) return;
        while (dma_channel_is_busy(stream_ch)) tight_loop_contents();
    }
}

/* Core 1 thread: keep the ring filled ahead of the beam. The HSTX DMA reads a
 * slot up to two output lines after on_line handed it over, so the loop stays
 * NBUF-3 rows ahead at most: never refill a slot that may still be in flight. */
void __not_in_flash_func(PsxVideo_Core1Loop)(void) {
    while (1) {
        if (latch_request && beam_row < 0) {
            /* Still in vblank: show the new display area this very frame.
             * No line IRQ runs during vblank, so this needs no locking, and
             * core 1 IRQs must never be masked: the HSTX ping-pong DMA
             * cannot tolerate a missed interrupt. */
            latch_request = false;
            latch_frame();
            fill_row = 0;
            frame_seq++;
        }
        if (!fill_one()) {
            /* scanout is ahead (or idle): rasterize */
            extern bool Gpu_Core1Work(uint32_t budget_us);
            extern bool Audio_Core1IdlePoll(void);
            if (!Gpu_Core1Work(150) && !Audio_Core1IdlePoll()) tight_loop_contents();
        }
    }
}

/* ------------------------------------------------------------------ */
/* VSync / timing (core 0)                                             */
/* ------------------------------------------------------------------ */

static PsyzVsyncMode vsync_mode = PSYZ_VSYNC_AUTO;
static uint64_t last_vsync_us;
volatile uint32_t psxv_vsync_ret_us; /* time_us_32 when VSync last returned */
static uint32_t vsync_entry_at_us, vsync_late, vsync_calls; /* timeline (perf log) */
static uint64_t vsync_entry_us;
static uint32_t wait_late, wait_late_vsync_us; /* reached the vblank wait after the vblank */
static uint32_t late_log[8][19];
/* vblank pacing (perf log): vblanks per frame 0/1/2/3+, frames whose vblank
 * passed before the wait, time waiting and in Gpu_FlushHandOff */
static uint32_t vb_hist[4], vb_passed_before_wait, vb_at_ret, vb_wait_us, vb_handoff_us;
static uint32_t vram_at_ret, shadow_at_ret; /* gpu_vram_us/gpu_shadow_us at the last VSync return */ /* late frames: VSync entry, DrawSync return, core 1 drain, mixing us, SD sectors */


/* Frame statistics, logged every 2 s: game time per frame excluding the
 * vsync wait, worst frame, and frames actually presented per second. */
static uint64_t stat_t0, stat_work_us, stat_spu_us;
extern volatile uint32_t psxv_resyncs;
extern volatile uint32_t gpu_prim_us, gpu_vram_us, gpu_prims, gpu_shadow_us, audio_underruns, audio_chunk_max_us;
extern volatile uint32_t audio_hdmi_underruns, psxv_irq_max_us;
extern uint32_t Audio_Level(void);
static uint32_t stat_frames, stat_worst_us;

/* "~VERB~" on the UART: full diagnostics in the perf log (they take long
 * enough to print to cost a frame or two per report) */
#define PV(...) do { if (frank_verbose) printf(__VA_ARGS__); } while (0)

static void frame_stats(uint64_t work_us) {
    stat_work_us += work_us;
    if (work_us > stat_worst_us) stat_worst_us = (uint32_t)work_us;
    stat_frames++;
    uint64_t now = time_us_64();
    if (!stat_t0) {
        stat_t0 = now;
    } else if (now - stat_t0 >= 2000000) {
        printf("[perf] %lu fps, game %lu us avg / %lu worst | raster %lu us (%lu prims) vram %lu us shadow %lu us spu %lu us | late rows %lu, audio underruns %lu/%lu hdmi, level %lu, irq max %lu us, mix step max %lu us, scan sram/psram %lu/%lu, disp %d,%d mode %dx%d, hdmi resyncs %lu\n",
               (unsigned long)(stat_frames * 1000000ull / (now - stat_t0)),
               (unsigned long)(stat_work_us / stat_frames), (unsigned long)stat_worst_us,
               (unsigned long)(gpu_prim_us / stat_frames), (unsigned long)(gpu_prims / stat_frames),
               (unsigned long)(gpu_vram_us / stat_frames), (unsigned long)(gpu_shadow_us / stat_frames),
               (unsigned long)(stat_spu_us / stat_frames),
               (unsigned long)psxv_late_rows, (unsigned long)audio_underruns,
               (unsigned long)audio_hdmi_underruns, (unsigned long)Audio_Level(), (unsigned long)psxv_irq_max_us,
               (unsigned long)audio_chunk_max_us, (unsigned long)scan_sram, (unsigned long)scan_psram,
               frame_x, frame_y, frame_w, disp_h, (unsigned long)psxv_resyncs);
        scan_sram = scan_psram = 0;
        extern void Gpu_DebugArea(int *a);
        int a[6];
        Gpu_DebugArea(a);
        extern volatile uint32_t gpu_flush_cause[5];
        extern volatile uint32_t gpu_fence_us;
        extern volatile uint32_t psxv_irq_us, gpu_busy_us;
        PV("[perf] gpu fence wait %lu us/frame, core1: hdmi irq %lu%%, gpu work %lu%%\n",
               (unsigned long)(gpu_fence_us / stat_frames), (unsigned long)(psxv_irq_us / 20000),
               (unsigned long)(gpu_busy_us / 20000));
        {
            extern volatile uint32_t help_cmds, help_frames, help_wait_sync_us, help_wait_full_us,
                help_draw_us, help_start_us, help_idle_us, help_lag_us;
            uint32_t hf = help_frames ? help_frames : 1;
            PV("[perf] help: %lu frames, %lu prims/frame, core 0 draws %lu us/frame from %lu us; "
               "core 1 waits for it %lu us (sync) %lu us (ring full), core 0 idle %lu us, finishes %lu us after core 1 per frame\n",
               (unsigned long)help_frames, (unsigned long)(help_cmds / hf), (unsigned long)(help_draw_us / hf),
               (unsigned long)(help_start_us / hf), (unsigned long)(help_wait_sync_us / hf),
               (unsigned long)(help_wait_full_us / hf), (unsigned long)(help_idle_us / hf),
               (unsigned long)(help_lag_us / hf));
            help_idle_us = help_lag_us = 0;
            extern volatile uint32_t help_sync_n[7], help_sync_us[7], help_upload_free, help_deferred;
            extern volatile uint32_t clut_old_saves;
            PV("[perf] help: %lu uploads/frame skipped the wait, %lu kept the old palette row for core 0\n",
               (unsigned long)(help_upload_free / hf), (unsigned long)(clut_old_saves / hf));
            clut_old_saves = 0;
            {
                extern volatile int16_t wait_log[4][8];
                for (int k = 0; k < 4; k++)
                    PV("[perf] waited: site %d rect %d,%d %dx%d, %d commands behind, core 0 top rows %d %d\n",
                       wait_log[k][0], wait_log[k][1], wait_log[k][2], wait_log[k][3], wait_log[k][4],
                       wait_log[k][5], wait_log[k][6], wait_log[k][7]);
                extern volatile int16_t fp_hit_log[4][8];
                for (int k = 0; k < 4; k++)
                    PV("[perf] upload %d,%d %dx%d waited: it hits %d,%d..%d,%d\n", fp_hit_log[k][0], fp_hit_log[k][1],
                       fp_hit_log[k][2], fp_hit_log[k][3], fp_hit_log[k][4], fp_hit_log[k][5], fp_hit_log[k][6],
                       fp_hit_log[k][7]);
            }
            help_upload_free = 0;
            PV("[perf] help syncs n/us per frame: flush %lu/%lu load %lu/%lu alloc %lu/%lu clear %lu/%lu move %lu/%lu upload %lu/%lu\n",
               (unsigned long)(help_sync_n[0] / hf), (unsigned long)(help_sync_us[0] / hf),
               (unsigned long)(help_sync_n[1] / hf), (unsigned long)(help_sync_us[1] / hf),
               (unsigned long)(help_sync_n[2] / hf), (unsigned long)(help_sync_us[2] / hf),
               (unsigned long)(help_sync_n[3] / hf), (unsigned long)(help_sync_us[3] / hf),
               (unsigned long)(help_sync_n[4] / hf), (unsigned long)(help_sync_us[4] / hf),
               (unsigned long)(help_sync_n[5] / hf), (unsigned long)(help_sync_us[5] / hf));
            PV("[perf] help: %lu writes/frame handed to core 0; core 1 waited for them %lu times, %lu us/frame\n",
               (unsigned long)(help_deferred / hf), (unsigned long)(help_sync_n[6] / hf),
               (unsigned long)(help_sync_us[6] / hf));
            help_deferred = 0;
            for (int k = 0; k < 7; k++) help_sync_n[k] = help_sync_us[k] = 0;
            help_cmds = help_frames = help_wait_sync_us = help_wait_full_us = help_draw_us = help_start_us = 0;
        }
        extern volatile uint32_t gpu_sync_at_us, gpu_drain_at_us, gpu_tl_frames;
        if (gpu_tl_frames)
            PV("[perf] timeline from VSync: DrawSync at %lu us, core 1 drained at %lu us, VSync entered at %lu us (avg), %lu late, %lu VSync / %lu DrawSync\n",
                   (unsigned long)(gpu_sync_at_us / gpu_tl_frames), (unsigned long)(gpu_drain_at_us / gpu_tl_frames),
                   (unsigned long)(vsync_entry_at_us / (vsync_calls ? vsync_calls : 1)), (unsigned long)vsync_late,
                   (unsigned long)vsync_calls, (unsigned long)gpu_tl_frames);
        extern volatile uint32_t gq_first_sum, gq_last_sum, gq_full_us;
        if (gpu_tl_frames)
            PV("[perf] queue: first command at %lu us, last at %lu us, ring full %lu us/frame\n",
               (unsigned long)(gq_first_sum / gpu_tl_frames), (unsigned long)(gq_last_sum / gpu_tl_frames),
               (unsigned long)(gq_full_us / gpu_tl_frames));
        gq_first_sum = gq_last_sum = gq_full_us = 0;
        if (psxv_late_band[0] | psxv_late_band[1] | psxv_late_band[2] | psxv_late_band[3] | psxv_late_band[4] |
            psxv_late_band[5] | psxv_late_band[6] | psxv_late_band[7]) {
            printf("[perf] late rows by band of 64: %lu %lu %lu %lu %lu %lu %lu %lu\n",
                   (unsigned long)psxv_late_band[0], (unsigned long)psxv_late_band[1], (unsigned long)psxv_late_band[2],
                   (unsigned long)psxv_late_band[3], (unsigned long)psxv_late_band[4], (unsigned long)psxv_late_band[5],
                   (unsigned long)psxv_late_band[6], (unsigned long)psxv_late_band[7]);
            for (int k = 0; k < 8; k++) psxv_late_band[k] = 0;
        }
        PV("[perf] vblanks per frame 0/1/2/3+: %lu/%lu/%lu/%lu, vblank already passed at the wait %lu, wait %lu us/frame, hand-off %lu us/frame\n",
           (unsigned long)vb_hist[0], (unsigned long)vb_hist[1], (unsigned long)vb_hist[2], (unsigned long)vb_hist[3],
           (unsigned long)vb_passed_before_wait, (unsigned long)(vb_wait_us / stat_frames), (unsigned long)(vb_handoff_us / stat_frames));
        for (int k = 0; k < 4; k++) vb_hist[k] = 0;
        vb_passed_before_wait = vb_wait_us = vb_handoff_us = 0;
        for (uint32_t k = 0; k < vsync_late && k < 8; k++)
            PV("[perf] late frame: VSync at %lu, DrawSync done %lu, core 1 drained %lu us, mixing %lu us, %lu SD sectors, raster %lu us, core-1 flush %lu us (%lu rows), vram ops %lu us, slot copies %lu us, slowest op kind %lu %lux%lu %lu us; DrawSync entered %lu, prefetch %lu, pre-help mix %lu, help %lu, late prefetch+idle mix %lu us\n",
                   (unsigned long)late_log[k][0], (unsigned long)late_log[k][1], (unsigned long)late_log[k][2],
                   (unsigned long)late_log[k][3], (unsigned long)late_log[k][4], (unsigned long)late_log[k][5],
                   (unsigned long)late_log[k][6], (unsigned long)late_log[k][7], (unsigned long)late_log[k][8],
                   (unsigned long)late_log[k][9], (unsigned long)late_log[k][10], (unsigned long)late_log[k][11],
                   (unsigned long)late_log[k][12], (unsigned long)late_log[k][13],
                   (unsigned long)late_log[k][14], (unsigned long)late_log[k][15], (unsigned long)late_log[k][16],
                   (unsigned long)late_log[k][17], (unsigned long)late_log[k][18]);
        if (wait_late)
            PV("[perf] %lu frames reached the vblank wait late, VSync work in them %lu us avg\n",
                   (unsigned long)wait_late, (unsigned long)(wait_late_vsync_us / wait_late));
        wait_late = wait_late_vsync_us = 0;
        vsync_entry_at_us = vsync_late = vsync_calls = 0;
        gpu_sync_at_us = gpu_drain_at_us = gpu_tl_frames = 0;
        extern volatile uint32_t gpu_class_us[12], gpu_class_n[12], gpu_class_px[12];
        {
            static const char *cls[12] = {"poly", "polyT", "polyTG", "line", "sprt", "tile",
                                          "poly~", "polyT~", "polyTG~", "line~", "sprt~", "tile~"};
            PV("[perf] raster us/frame by class:");
            for (int k = 0; k < 12; k++) {
                if (gpu_class_n[k])
                    PV(" %s %lu(%lu,%lupx)", cls[k], (unsigned long)(gpu_class_us[k] / stat_frames),
                           (unsigned long)(gpu_class_n[k] / stat_frames), (unsigned long)(gpu_class_px[k] / stat_frames));
                gpu_class_us[k] = gpu_class_n[k] = gpu_class_px[k] = 0;
            }
            PV("\n");
        }
        {
            extern unsigned soft_tri_setup_cyc, soft_tri_span_cyc, soft_tri_n;
            PV("[perf] triangles %u/frame: setup %u cycles each, spans %u cycles/frame\n",
                   soft_tri_n / stat_frames, soft_tri_n ? soft_tri_setup_cyc / soft_tri_n : 0,
                   soft_tri_span_cyc / stat_frames);
            soft_tri_n = soft_tri_setup_cyc = soft_tri_span_cyc = 0;
            extern volatile uint32_t audio_mix_us[2], audio_mix_frames[2];
            PV("[perf] audio mixing per frame: core 0 %lu us (%lu samples), core 1 %lu us (%lu samples)\n",
               (unsigned long)(audio_mix_us[0] / stat_frames), (unsigned long)(audio_mix_frames[0] / stat_frames),
               (unsigned long)(audio_mix_us[1] / stat_frames), (unsigned long)(audio_mix_frames[1] / stat_frames));
            audio_mix_us[0] = audio_mix_us[1] = audio_mix_frames[0] = audio_mix_frames[1] = 0;
            extern unsigned soft_tg_px[2][3];
            PV("[perf] textured gouraud px/frame along rows 4/8/15bpp %u/%u/%u, down columns %u/%u/%u\n",
               soft_tg_px[0][0] / stat_frames, soft_tg_px[0][1] / stat_frames, soft_tg_px[0][2] / stat_frames,
               soft_tg_px[1][0] / stat_frames, soft_tg_px[1][1] / stat_frames, soft_tg_px[1][2] / stat_frames);
            for (int k = 0; k < 6; k++) soft_tg_px[k / 3][k % 3] = 0;
            extern unsigned soft_tg_rd, soft_tg_rd2;
            PV("[perf] span_tg4 texture reads/frame: fixed row %u, varying %u\n", soft_tg_rd / stat_frames,
               soft_tg_rd2 / stat_frames);
            soft_tg_rd = soft_tg_rd2 = 0;
            extern volatile int soft_fx_reduce;
            extern volatile unsigned soft_fx_prims;
            extern int Platform_GetFxMode(void);
            PV("[perf] effects: mode %d, reduced now %d, %u primitives/frame drawn reduced\n", Platform_GetFxMode(),
               soft_fx_reduce, soft_fx_prims / stat_frames);
            soft_fx_prims = 0;
            extern volatile uint32_t gpu_psram_prims;
            extern volatile int16_t gpu_psram_area[4];
            PV("[perf] primitives drawn into PSRAM: %lu/frame, last area %d,%d..%d,%d\n",
               (unsigned long)(gpu_psram_prims / stat_frames), gpu_psram_area[0], gpu_psram_area[1],
               gpu_psram_area[2], gpu_psram_area[3]);
            gpu_psram_prims = 0;
            extern volatile uint16_t tex_flush_log[6];
            PV("[perf] last texture flush: tpage %x clut %x slot %d,%d %dx%d\n", tex_flush_log[0], tex_flush_log[1],
               tex_flush_log[2], tex_flush_log[3], tex_flush_log[4], tex_flush_log[5]);
            extern unsigned soft_col_sprites;
            PV("[perf] narrow sprites by columns: %u/frame\n", soft_col_sprites / stat_frames);
            soft_col_sprites = 0;
            extern unsigned soft_tex_copies;
            PV("[perf] texture copies to SRAM: %u/frame\n", soft_tex_copies / stat_frames);
            soft_tex_copies = 0;
            extern int soft_tg_log[24][7], soft_tg_logn;
            for (int k = 0; k < soft_tg_logn; k++)
                PV("[perf] tg tri tpage %x clut %x uv %d,%d..%d,%d box %d px\n", soft_tg_log[k][0], soft_tg_log[k][1],
                   soft_tg_log[k][2], soft_tg_log[k][3], soft_tg_log[k][4], soft_tg_log[k][5], soft_tg_log[k][6]);
            soft_tg_logn = 0;

        }
        {
            extern volatile uint32_t flush_maint_us, flush_copy_us, flush_rows_skipped;
            PV("[perf] slot flush: cache maintenance %lu us, copy %lu us, %lu segments unchanged per frame\n",
               (unsigned long)(flush_maint_us / stat_frames), (unsigned long)(flush_copy_us / stat_frames),
               (unsigned long)(flush_rows_skipped / stat_frames));
            flush_maint_us = flush_copy_us = flush_rows_skipped = 0;
        }
        PV("[perf] texture row fetches %lu/frame, waiting %lu us/frame\n", (unsigned long)(tex_fetches / stat_frames),
           (unsigned long)(tex_wait_us / stat_frames));
        tex_fetches = tex_wait_us = 0;
        {
            extern int soft_semi_log[6][5], soft_semi_logged;
            for (int k = 0; k < soft_semi_logged; k++)
                PV("[perf] big semi sprite: bpp %d %dx%d colour %06x abr %d\n", soft_semi_log[k][0],
                   soft_semi_log[k][1], soft_semi_log[k][2], soft_semi_log[k][3], soft_semi_log[k][4]);
        }
        extern volatile uint32_t ds_site_pc[8], ds_site_n[8], ds_site_us[8];
        for (int i = 0; i < 8 && ds_site_pc[i]; i++) {
            PV("[perf] DrawSync from %08lx: %lu calls, %lu us waited\n", (unsigned long)ds_site_pc[i],
                   (unsigned long)ds_site_n[i], (unsigned long)ds_site_us[i]);
            ds_site_n[i] = ds_site_us[i] = 0;
        }
        extern volatile uint32_t audio_peak;
        extern unsigned psyz_xa_sectors, psyz_xa_stride_hits;
        PV("[perf] audio peak %lu, XA sectors %u (stride hits %u)\n", (unsigned long)audio_peak,
               psyz_xa_sectors, psyz_xa_stride_hits);
        audio_peak = 0;
        extern volatile uint32_t psxv_stream_rescues;
        PV("[perf] stream rescues %lu, late rows by core-1 state idle/prim/flush/load/clear/vram: %lu/%lu/%lu/%lu/%lu/%lu\n", (unsigned long)psxv_stream_rescues,
               (unsigned long)psxv_late_by[0], (unsigned long)psxv_late_by[1], (unsigned long)psxv_late_by[2],
               (unsigned long)psxv_late_by[3], (unsigned long)psxv_late_by[4], (unsigned long)psxv_late_by[5]);
        extern volatile uint32_t gpu_fence_by[6];
        PV("[perf] fence by sync/display/load/store/reset/other %lu/%lu/%lu/%lu/%lu/%lu us/frame\n",
               (unsigned long)(gpu_fence_by[0] / stat_frames), (unsigned long)(gpu_fence_by[1] / stat_frames),
               (unsigned long)(gpu_fence_by[2] / stat_frames), (unsigned long)(gpu_fence_by[3] / stat_frames),
               (unsigned long)(gpu_fence_by[4] / stat_frames), (unsigned long)(gpu_fence_by[5] / stat_frames));
        for (int k = 0; k < 6; k++) gpu_fence_by[k] = 0;
        gpu_fence_us = 0;
        psxv_irq_us = 0;
        gpu_busy_us = 0;
        PV("[perf] slot flush tex/read/write/evict %lu/%lu/%lu/%lu, loads %lu\n",
               (unsigned long)gpu_flush_cause[0], (unsigned long)gpu_flush_cause[1],
               (unsigned long)gpu_flush_cause[2], (unsigned long)gpu_flush_cause[3],
               (unsigned long)gpu_flush_cause[4]);
        for (int k = 0; k < 5; k++) gpu_flush_cause[k] = 0;
        extern volatile int gpu_last_alloc[4];
        extern volatile int gpu_allocs[8][5], gpu_alloc_n;
        for (int k = 0; k < gpu_alloc_n; k++)
            PV("[perf] slot alloc %d,%d %dx%d x%d\n", gpu_allocs[k][0], gpu_allocs[k][1],
                   gpu_allocs[k][2], gpu_allocs[k][3], gpu_allocs[k][4]);
        gpu_alloc_n = 0;
        audio_chunk_max_us = 0;
        gpu_prim_us = gpu_vram_us = gpu_prims = gpu_shadow_us = 0;
        stat_spu_us = 0;
        stat_t0 = now;
        stat_frames = 0;
        stat_work_us = 0;
        stat_worst_us = 0;
    }
}

/* ---- reduced effects ----------------------------------------------------
 * Big semi-transparent primitives can draw half their rows (soft_raster:
 * soft_fx_reduce). Mode 0 never, 2 always, 1 (default) only where the game
 * runs late: about three late frames in a row turn it on, three seconds
 * with plenty of slack turn it off. For a settings menu: Platform_SetFxMode
 * / Platform_GetFxMode. */
static volatile int castle_fx_mode = 1;
static int fx_late, fx_calm;
void Platform_SetFxMode(int mode) { castle_fx_mode = mode < 0 ? 0 : mode > 2 ? 2 : mode; }
int Platform_GetFxMode(void) { return castle_fx_mode; }

/* VSync, game core: work_us is how long the frame took before it waited */
static void fx_frame(uint32_t work_us) {
    extern volatile int soft_fx_reduce, soft_fx_phase;
    /* the same rows are skipped every frame: steady stripes. Swapping the
     * halves each frame made every reduced effect flicker at 30 Hz. */
    soft_fx_phase = 0;
    if (castle_fx_mode != 1) {
        soft_fx_reduce = castle_fx_mode == 2;
        fx_late = fx_calm = 0;
        return;
    }
    /* only in the game's own 256-wide mode: the title and the 368/512-wide
     * menus run late in PSRAM, not in their effects */
    if (disp_w != 256) {
        soft_fx_reduce = 0;
        fx_late = fx_calm = 0;
        return;
    }
    if (!soft_fx_reduce) {
        fx_late = work_us > 16600 ? fx_late + 10 : fx_late > 0 ? fx_late - 1 : 0;
        if (fx_late >= 25) {
            soft_fx_reduce = 1;
            fx_late = fx_calm = 0;
        }
    } else {
        fx_calm = work_us < 13000 ? fx_calm + 1 : 0;
        if (fx_calm >= 180) {
            soft_fx_reduce = 0;
            fx_calm = 0;
        }
    }
}

/* the frame counter: frames in the last second */
bool video_show_fps;
static void fps_count(void) {
    static uint32_t t0, n;
    n++;
    const uint32_t now = time_us_32();
    if (now - t0 < 1000000) return;
    const uint32_t fps = (n * 1000000u + (now - t0) / 2) / (now - t0);
    t0 = now, n = 0;
    if (!video_show_fps) {
        fps_w = 0;
        return;
    }
    const uint32_t a = fps / 10 % 10, b = fps % 10;
    for (int r = 0; r < FPS_FONT_H; r++)
        fps_bits[r] = (uint32_t)fps_font[a][r] << 24 | (uint32_t)fps_font[b][r] << (24 - FPS_FONT_W);
    fps_w = 2 * FPS_FONT_W;
}

int Psyz_VideoVSync(int mode) {
    if (mode < 0) return (int)vblank_count;
    /* horizontal lines since the last vsync, 63.5 us each (NTSC) */
    int lines = (int)(((time_us_64() - last_vsync_us) * 2) / 127) & 0xFFFF;
    if (mode == 0) {
        vsync_entry_us = time_us_64();
        vsync_entry_at_us += time_us_32() - psxv_vsync_ret_us;
        fx_frame((uint32_t)(vsync_entry_us - last_vsync_us));
        vsync_calls++;
        if ((time_us_64() - last_vsync_us) > 16600) {
            extern volatile uint32_t gpu_last_sync_at, gpu_last_drain_at;
            if (vsync_late < 8) {
                late_log[vsync_late][0] = (uint32_t)(time_us_64() - last_vsync_us);
                late_log[vsync_late][1] = gpu_last_sync_at;
                late_log[vsync_late][2] = gpu_last_drain_at;
                extern volatile uint32_t audio_frame_us, sd_frame_reads;
                late_log[vsync_late][3] = audio_frame_us;
                late_log[vsync_late][4] = sd_frame_reads;
                extern volatile uint32_t frame_c1flush_us, frame_raster_us, frame_c1flush_rows;
                late_log[vsync_late][5] = frame_raster_us;
                late_log[vsync_late][6] = frame_c1flush_us;
                late_log[vsync_late][7] = frame_c1flush_rows;
                late_log[vsync_late][8] = gpu_vram_us - vram_at_ret;
                late_log[vsync_late][9] = gpu_shadow_us - shadow_at_ret;
                extern volatile uint32_t big_op_kind, big_op_w, big_op_h, big_op_us;
                late_log[vsync_late][10] = big_op_kind;
                late_log[vsync_late][11] = big_op_w;
                late_log[vsync_late][12] = big_op_h;
                late_log[vsync_late][13] = big_op_us;
                extern volatile uint32_t ds_phase_us[5];
                for (int k = 0; k < 5; k++) late_log[vsync_late][14 + k] = ds_phase_us[k];
            }
            vsync_late++;
        }
        extern void Gpu_FlushForDisplay(void);
        Gpu_FlushForDisplay();
        int gx, gy;
        if (Psyz_DisplayOrigin(&gx, &gy)) {
            game_disp_x = gx;
            game_disp_y = gy;
            game_disp_valid = true;
        }
        /* the SPU is mixed on core 1 (audio.c); its root counter ticks are
         * replayed here, on the game thread */
        extern void Audio_FrameFill(void);
        uint64_t t_spu = time_us_64();
        Audio_FrameFill();
        stat_spu_us += time_us_64() - t_spu;
        frame_stats(time_us_64() - last_vsync_us);
        {
            /* frames that reached the vblank wait too late: what VSync did */
            uint32_t at = (uint32_t)(time_us_64() - last_vsync_us);
            if (at > 16600) {
                wait_late++;
                wait_late_vsync_us += (uint32_t)(time_us_64() - vsync_entry_us);
            }
        }
        uint32_t vb_before_wait = vblank_count, t_wait = time_us_32();
        if (vsync_mode != PSYZ_VSYNC_LIMITLESS && vsync_mode != PSYZ_VSYNC_OFF) {
            /* wide modes: write the finished frame to PSRAM while waiting;
             * core 1 takes over whatever is left at the vblank */
            extern bool Gpu_FlushStep(void);
            uint32_t now = vblank_count;
            while (vblank_count == now)
                if (!Gpu_FlushStep()) tight_loop_contents();
        }
        vb_wait_us += time_us_32() - t_wait;
        uint32_t t_ho = time_us_32();
        extern void Gpu_FlushHandOff(void);
        Gpu_FlushHandOff();
        vb_handoff_us += time_us_32() - t_ho;
        {
            /* vblanks this frame took: from the previous return to now */
            uint32_t vb = vblank_count - vb_at_ret;
            vb_hist[vb > 3 ? 3 : vb]++;
            if (vb_before_wait != vb_at_ret) vb_passed_before_wait++;
            vb_at_ret = vblank_count;
        }
        last_vsync_us = time_us_64();
        psxv_vsync_ret_us = (uint32_t)last_vsync_us;
        fps_count();
        extern void fw_ui_frame(void);
        fw_ui_frame(); /* the watchdog, the console, input; F12's menu pauses here */
        {
            extern volatile uint32_t audio_frame_us, sd_frame_reads;
            audio_frame_us = sd_frame_reads = 0;
            extern volatile uint32_t frame_c1flush_us, frame_raster_us, frame_c1flush_rows;
            frame_c1flush_us = frame_raster_us = frame_c1flush_rows = 0;
            vram_at_ret = gpu_vram_us;
            extern volatile uint32_t big_op_us;
            big_op_us = 0;
            shadow_at_ret = gpu_shadow_us;
            extern volatile uint32_t ds_phase_us[5];
            for (int k = 0; k < 5; k++) ds_phase_us[k] = 0;
        }
    }
    return lines;
}

int Psyz_VideoSetVsyncMode(PsyzVsyncMode mode) {
    vsync_mode = mode;
    return 0;
}
PsyzVsyncMode Psyz_VideoGetVsyncMode(void) { return vsync_mode; }

int Psyz_VideoSetDitheringMode(PsyzDitherMode mode) {
    (void)mode;
    return 0;
}
PsyzDitherMode Psyz_VideoGetDitheringMode(void) { return PSYZ_DITHER_AUTO; }

int Psyz_VideoSetInternalResolution(unsigned multiplier) {
    return multiplier == 1 ? 0 : -1;
}
unsigned Psyz_VideoGetInternalResolution(void) { return 1; }

void Psyz_SetTitle(const char *str) { (void)str; }
