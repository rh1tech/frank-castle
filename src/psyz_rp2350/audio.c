/*
 * frank-castle — psyz audio backend: SPU mixing, HDMI or I2S output.
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * https://github.com/rh1tech/frank-castle
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The game core runs the SPU emulator once per VSync (Audio_FrameFill), core 1
 * between its rasterizing (Audio_Core1Poll), and both push 44.1 kHz stereo
 * frames into the output's ring: frank-sdk's (frank_audio: the board's DAC,
 * codec, HAT or PWM), or for HDMI the same memory drained here, four frames
 * for each audio packet, by the HSTX IRQ on core 1.
 *
 * Psyz_SpuPullSamples() also advances the root counters, whose handlers are
 * the game's sound driver and must run on the game thread. Psyz_RcntAdd is
 * link-wrapped: calls made on core 1 only accumulate the tick count, and
 * Audio_DrainRcnt() replays them on core 0 at VSync.
 */

#include "castle_audio.h"
#include "frank/audio.h"
#include "frank/video.h"
#include "hstx_data_island_queue.h"

#include "hardware/sync.h"
#include "pico/stdlib.h"

#include <stdio.h>
#include <string.h>

extern void Psyz_AudioLock(void);
extern void Psyz_AudioUnlock(void);
extern void Psyz_SpuPullSamples(short *out, int num_frames);

#define SAMPLE_RATE 44100
#define RING_FRAMES FRANK_AUDIO_RING /* ~93 ms */
#define CHUNK 8          /* frames mixed per step: short, so scanout copies never wait long */

extern uint32_t frank_audio_ring_mem[RING_FRAMES]; /* packed L|R<<16: frank_audio's, HDMI's here */
#define ring frank_audio_ring_mem
static volatile uint32_t ring_wr, ring_rd;         /* HDMI's ends of it */
volatile uint32_t audio_underruns;
volatile uint32_t audio_chunk_max_us; /* worst mixing step (diagnostic) */
volatile uint32_t audio_peak;         /* loudest sample mixed since the last perf log */
volatile uint32_t audio_frame_us;     /* mixing time this frame (reset at VSync) */
volatile uint32_t audio_mix_us[2], audio_mix_frames[2]; /* mixing time and frames by core (perf log) */
static bool audio_running;

/* ---- root counter ticks from core 1, replayed on core 0 ---- */

extern void __real_Psyz_RcntAdd(int n);
static volatile int32_t pending_rcnt;

void __wrap_Psyz_RcntAdd(int n) {
    if (get_core_num() == 1) {
        __atomic_fetch_add(&pending_rcnt, n, __ATOMIC_RELAXED);
    } else {
        __real_Psyz_RcntAdd(n);
    }
}

void Audio_DrainRcnt(void) {
    int32_t n = pending_rcnt;
    if (!n) return;
    __atomic_fetch_sub(&pending_rcnt, n, __ATOMIC_SEQ_CST);
    __real_Psyz_RcntAdd(n);
}

/* ---- Outputs ---- */

/* The volume (gain/256) goes in as the frames are written; paused, nothing is
 * mixed and the sound driver's ticks stand still: what is in the ring plays
 * out, and the music resumes where it stopped. */
static volatile uint32_t audio_gain = 256;
static volatile bool audio_paused = true;   /* until an output is open */
static volatile bool on_hdmi;
volatile uint32_t audio_hdmi_underruns;

void Audio_SetGain(uint32_t gain) { audio_gain = gain > 256 ? 256 : gain; }
void Audio_Pause(bool on) {
    /* the lock: core 1 may be in the middle of a chunk */
    Psyz_AudioLock();
    audio_paused = on;
    audio_running = false;
    Psyz_AudioUnlock();
}

/* frames waiting to be played */
static inline uint32_t __attribute__((always_inline)) level_now(void) {
    return on_hdmi ? ring_wr - ring_rd : RING_FRAMES - frank_audio_free();
}
uint32_t __not_in_flash_func(Audio_Level)(void) { return level_now(); }

static inline void __attribute__((always_inline)) ring_put(const short *s, uint32_t n) {
    const int32_t gain = (int32_t)audio_gain;
    uint32_t peak = audio_peak;
    if (audio_running && !level_now()) audio_underruns++;
    uint32_t block[CHUNK];
    for (uint32_t at = 0; at < n;) {
        const uint32_t k = n - at < CHUNK ? n - at : CHUNK;
        for (uint32_t i = 0; i < k; i++) {
            int32_t l = s[2 * (at + i)], r = s[2 * (at + i) + 1];
            const uint32_t m = (uint32_t)(l < 0 ? -l : l) | (uint32_t)(r < 0 ? -r : r);
            if (m > peak) peak = m;
            if (gain < 256) l = (l * gain) >> 8, r = (r * gain) >> 8;
            block[i] = (uint16_t)l | (uint32_t)(uint16_t)r << 16;
        }
        if (on_hdmi) {
            const uint32_t wr = ring_wr;
            for (uint32_t i = 0; i < k; i++) ring[(wr + i) & (RING_FRAMES - 1)] = block[i];
            __dmb();
            ring_wr = wr + k;
        } else {
            frank_audio_write(block, k);
        }
        at += k;
    }
    audio_peak = peak;
    audio_running = true;
}

/* HDMI: the HSTX IRQ (core 1) takes the next audio packet's four frames.
 * It runs as fast as the HDMI clock: 44.1 kHz, from the same crystal. */
static void __not_in_flash_func(hdmi_source)(uint32_t frames[4]) {
    const uint32_t rd = ring_rd, avail = on_hdmi ? ring_wr - rd : 0;
    const uint32_t n = avail < 4 ? avail : 4;
    for (uint32_t i = 0; i < n; i++) frames[i] = ring[(rd + i) & (RING_FRAMES - 1)];
    for (uint32_t i = n; i < 4; i++) frames[i] = 0;
    if (n < 4 && audio_running) audio_hdmi_underruns++;
    __dmb();
    ring_rd = rd + n;
}

/* the output out (FRANK_AUDIO_*), or the board's where it has none of the
 * kind; the sound is paused while it changes */
void Audio_SetOutput(int out) {
    static int opened = -1;
    if (out == opened) return;
    const bool was_paused = audio_paused && opened >= 0;
    Audio_Pause(true);
    on_hdmi = false;
    if (opened < 0) hstx_di_queue_set_audio_source(hdmi_source);
    int got = opened < 0 ? frank_audio_init((frank_audio_out_t)out, SAMPLE_RATE)
                         : frank_audio_switch((frank_audio_out_t)out, SAMPLE_RATE);
    if (got < 0) got = frank_audio_switch(FRANK_AUDIO_AUTO, SAMPLE_RATE);
    if (got < 0) got = frank_audio_switch(FRANK_AUDIO_HDMI, SAMPLE_RATE);
    ring_wr = ring_rd;   /* empty; the reader stands still while on_hdmi is false */
    __dmb();
    on_hdmi = got == FRANK_AUDIO_HDMI;
    opened = out;
    Audio_Pause(was_paused);
}

/* Game core. Mixing is spread so it never sits on the frame's critical
 * path: DrawSync mixes in small steps for as long as core 1 is still
 * drawing (time the game would only spend waiting), and VSync tops up only
 * when the ring runs low. The root counter handlers (the sound driver) fire
 * on the game thread, as they should. */
#define AUDIO_HIGH 3584 /* ~81 ms: DrawSync fills up to here while waiting */
#define AUDIO_LOW 1536  /* ~35 ms: below this VSync tops up */

/* Mix up to maxn (<= 256) frames if the ring holds fewer than target.
 * Returns true if it mixed. */
static bool fill_step_n(uint32_t target, uint32_t maxn) {
    static short buf[256 * 2];
    extern volatile bool psyz_audio_ready;
    if (!psyz_audio_ready || audio_paused) return false;
    uint32_t level = level_now();
    if (level >= target) return false;
    uint32_t n = target - level;
    if (n > maxn) n = maxn;
    uint32_t t0 = time_us_32();
    /* the lock also covers the ring write: core 1 mixes too (Audio_Core1Poll) */
    Psyz_AudioLock();
    level = level_now();
    if (level >= target) {
        Psyz_AudioUnlock();
        return false;
    }
    if (n > target - level) n = target - level;
    Psyz_SpuPullSamples(buf, (int)n);
    audio_frame_us += time_us_32() - t0;
    audio_mix_us[0] += time_us_32() - t0;
    audio_mix_frames[0] += n;
    ring_put(buf, n);
    Psyz_AudioUnlock();
    return true;
}

bool Audio_FillStep(uint32_t target) { return fill_step_n(target, 256); }

/* VSync: emergency top-up only (the DrawSync wait normally keeps it full). */
void Audio_FrameFill(void) {
    if (level_now() >= AUDIO_LOW || audio_paused) return;
    extern void Psyz_CdPrefetch(void);
    Psyz_CdPrefetch(); /* read music sectors first: mixing must not hit the card */
    while (Audio_FillStep(AUDIO_LOW + 512)) {
    }
}

/* DrawSync, while core 1 is still busy: one step towards AUDIO_HIGH. */
bool Audio_IdleFill(void) { return Audio_FillStep(AUDIO_HIGH); }

/* DrawSync, before core 0 helps rasterize: about a frame of audio over the
 * VSync threshold, so the frame never needs VSync's emergency top-up. */
bool Audio_PreHelpFill(void) { return Audio_FillStep(AUDIO_LOW + 1024); }

/* While helping, when core 0 has nothing to draw: a short step (~0.25 ms)
 * towards AUDIO_HIGH, so it is back for the next command soon. */
bool Audio_HelpIdleFill(void) { return fill_step_n(AUDIO_HIGH, 64); }

/* Core 1 with nothing to draw: one chunk towards AUDIO_HIGH, so core 0
 * seldom has to mix before it helps rasterize. Music it needs comes from
 * the read-ahead only (Psyz_CdReadAllowed). */
bool __not_in_flash_func(Audio_Core1IdlePoll)(void) {
    if (level_now() >= AUDIO_HIGH) return false;
    extern bool Audio_Core1Poll(void);
    return Audio_Core1Poll();
}

/* Mix one chunk if the ring has room. Returns true if it did work. */
bool __not_in_flash_func(Audio_Core1Poll)(void) {
    static short tmp[CHUNK * 2];
    extern volatile bool psyz_audio_ready;
    extern bool Psyz_AudioTryLock(void);
    if (!psyz_audio_ready || audio_paused || RING_FRAMES - level_now() < CHUNK) return false;
    if (!Psyz_AudioTryLock()) return false; /* game thread is in the SPU */
    uint32_t t0 = time_us_32();
    if (audio_paused || RING_FRAMES - level_now() < CHUNK) { /* core 0 filled it meanwhile */
        Psyz_AudioUnlock();
        return false;
    }
    Psyz_SpuPullSamples(tmp, CHUNK);
    uint32_t dt = time_us_32() - t0;
    if (dt > audio_chunk_max_us) audio_chunk_max_us = dt;
    audio_mix_us[1] += dt;
    audio_mix_frames[1] += CHUNK;
    ring_put(tmp, CHUNK);
    Psyz_AudioUnlock();
    return true;
}
