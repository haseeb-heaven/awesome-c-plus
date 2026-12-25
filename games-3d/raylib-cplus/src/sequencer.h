/*
 * sequencer.h — an 8-track, 16-step step sequencer that synthesizes its audio
 * from scratch (square/triangle/sine/noise voices, no samples) and can render
 * to a 16-bit mono 44.1 kHz WAV. Deterministic: noise comes from an xorshift
 * PRNG seeded every render.
 */
#ifndef SEQUENCER_H
#define SEQUENCER_H

#include <stdint.h>
#include <stdio.h>
#include <math.h>
#include <string.h>
#include <stdlib.h>

#define SEQ_TRACKS 8
#define SEQ_STEPS 16
#define SEQ_SR 44100
#define SEQ_STEP_SAMPLES 5512   /* 16th note at ~120 BPM */

typedef struct {
    const char *name;
    int wave;          /* 0 square, 1 triangle, 2 sine, 3 kick, 4 snare, 5 hat, 6 blip, 7 pad */
    uint8_t pattern[SEQ_STEPS];
    float amp;
} SeqTrack;

static inline SeqTrack seq_make_track(int t) {
    static const uint8_t lead[SEQ_STEPS]  = {69, 0,72, 0,74, 0,72, 0,69, 0,67, 0,69, 0, 0, 0};
    static const uint8_t bass[SEQ_STEPS]  = {45, 0,45, 0,52, 0,45, 0,48, 0,48, 0,43, 0,43, 0};
    static const uint8_t arp[SEQ_STEPS]   = {81,84,88,84,81,84,88,93,81,84,88,84,79,83,86,83};
    static const uint8_t pad[SEQ_STEPS]   = {57, 0, 0, 0, 0, 0, 0, 0,60, 0, 0, 0, 0, 0, 0, 0};
    static const uint8_t kick[SEQ_STEPS]  = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
    static const uint8_t snare[SEQ_STEPS] = {0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0};
    static const uint8_t hat[SEQ_STEPS]   = {0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1};
    static const uint8_t blip[SEQ_STEPS]  = {0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 2};
    static const char *names[SEQ_TRACKS] = {"LEAD", "BASS", "ARP", "PAD", "KICK", "SNARE", "HAT", "BLIP"};
    SeqTrack tr;
    tr.name = names[t];
    tr.wave = t;
    tr.amp = 0.22f;
    if (t == 0) memcpy(tr.pattern, lead, SEQ_STEPS);
    else if (t == 1) memcpy(tr.pattern, bass, SEQ_STEPS);
    else if (t == 2) { memcpy(tr.pattern, arp, SEQ_STEPS); tr.amp = 0.14f; }
    else if (t == 3) { memcpy(tr.pattern, pad, SEQ_STEPS); tr.amp = 0.2f; }
    else if (t == 4) { memcpy(tr.pattern, kick, SEQ_STEPS); tr.amp = 0.85f; }
    else if (t == 5) { memcpy(tr.pattern, snare, SEQ_STEPS); tr.amp = 0.55f; }
    else if (t == 6) { memcpy(tr.pattern, hat, SEQ_STEPS); tr.amp = 0.28f; }
    else { memcpy(tr.pattern, blip, SEQ_STEPS); tr.amp = 0.3f; }
    return tr;
}
static inline float seq_note_hz(int note) { return 440.0f * powf(2.0f, (float)(note - 69) / 12.0f); }

static inline void seq_synth_voice(int wave, int note, float amp, float *buf, int n, uint32_t *rng) {
    float f = seq_note_hz(note);
    float prev_noise = 0;
    for (int i = 0; i < n; i++) {
        float t = (float)i / (float)SEQ_SR;
        float s = 0;
        if (wave == 0) {           /* square, 25% duty, plucky decay */
            float ph = fmodf(t * f, 1.0f);
            s = (ph < 0.25f ? 1.0f : -1.0f) * amp * expf(-t * 7.0f);
        } else if (wave == 1) {    /* triangle bass */
            float ph = fmodf(t * f, 1.0f);
            s = (4.0f * fabsf(ph - 0.5f) - 1.0f) * amp * expf(-t * 4.0f);
        } else if (wave == 2) {    /* sine arp, short */
            s = sinf(6.2831853f * f * t) * amp * expf(-t * 14.0f);
        } else if (wave == 3) {    /* kick: pitch-swept sine */
            float fr = 45.0f + 120.0f * expf(-t * 28.0f);
            s = sinf(6.2831853f * fr * t) * amp * expf(-t * 16.0f);
        } else if (wave == 4) {    /* snare: noise + body */
            *rng ^= *rng << 13; *rng ^= *rng >> 17; *rng ^= *rng << 5;
            float nz = (float)(int32_t)(*rng >> 8) / 8388608.0f;
            s = (nz * 0.7f + sinf(6.2831853f * 180.0f * t) * 0.5f) * amp * expf(-t * 20.0f) * 0.6f;
        } else if (wave == 5) {    /* hat: high-passed noise */
            *rng ^= *rng << 13; *rng ^= *rng >> 17; *rng ^= *rng << 5;
            float nz = (float)(int32_t)(*rng >> 8) / 8388608.0f;
            float hp = nz - prev_noise; prev_noise = nz;
            s = hp * amp * expf(-t * 85.0f) * 0.35f;
        } else if (wave == 6) {    /* blip */
            s = sinf(6.2831853f * f * t) * amp * expf(-t * 30.0f);
        } else {                   /* pad: slow sine pad */
            s = (sinf(6.2831853f * f * t) + 0.4f * sinf(6.2831853f * f * 1.5f * t)) * amp * expf(-t * 1.5f) * 0.5f;
        }
        buf[i] += s;
    }
}

/* Render one 16-step bar (SEQ_STEPS * SEQ_STEP_SAMPLES samples) of 16-bit mono audio. */
static inline void seq_render_bar(const SeqTrack *tracks, int16_t *out, int bar, int *first_step_hits) {
    uint32_t rng = 0xC0FFEE01u + (uint32_t)bar * 7919u;
    int total = SEQ_STEPS * SEQ_STEP_SAMPLES;
    float *mix = (float *)calloc((size_t)total, sizeof(float));
    if (!mix) return;
    for (int i = 0; i < total; i++) out[i] = 0;
    if (first_step_hits) for (int t = 0; t < SEQ_TRACKS; t++) first_step_hits[t] = 0;
    for (int tr = 0; tr < SEQ_TRACKS; tr++) {
        for (int s = 0; s < SEQ_STEPS; s++) {
            int note = tracks[tr].pattern[s];
            if (note == 0) continue;
            if (first_step_hits) first_step_hits[tr]++;
            int len = SEQ_STEP_SAMPLES;
            if (tracks[tr].wave == 7) len = SEQ_STEP_SAMPLES * 2;
            if (tracks[tr].wave == 5) len = SEQ_STEP_SAMPLES / 2;
            if (tracks[tr].wave == 4) len = SEQ_STEP_SAMPLES;
            if (s * SEQ_STEP_SAMPLES + len > total) len = total - s * SEQ_STEP_SAMPLES;
            if (len <= 0) continue;
            int wv = tracks[tr].wave;
            int midi = (wv >= 3 && wv <= 6) ? 69 : note;
            seq_synth_voice(wv, midi, tracks[tr].amp, mix + s * SEQ_STEP_SAMPLES, len, &rng);
            if (first_step_hits) first_step_hits[tr] = first_step_hits[tr];
        }
    }
    for (int i = 0; i < total; i++) {
        float v = mix[i] * 0.55f;
        if (v > 0.98f) v = 0.98f;
        if (v < -0.98f) v = -0.98f;
        out[i] = (int16_t)(v * 32000.0f);
    }
    free(mix);
}

static inline int seq_write_wav(const char *path, const int16_t *samples, int n) {
    FILE *f = fopen(path, "wb");
    if (!f) return 0;
    uint32_t data = (uint32_t)n * 2u;
    uint32_t riff = 36u + data;
    uint32_t fmt_len = 16, sr = SEQ_SR, byterate = SEQ_SR * 2, sr_align = 2;
    uint16_t fmt = 1, ch = 1, bits = 16;
    fwrite("RIFF", 1, 4, f); fwrite(&riff, 4, 1, f); fwrite("WAVE", 1, 4, f);
    fwrite("fmt ", 1, 4, f); fwrite(&fmt_len, 4, 1, f); fwrite(&fmt, 2, 1, f); fwrite(&ch, 2, 1, f);
    fwrite(&sr, 4, 1, f); fwrite(&byterate, 4, 1, f); fwrite(&sr_align, 2, 1, f); fwrite(&bits, 2, 1, f);
    fwrite("data", 1, 4, f); fwrite(&data, 4, 1, f);
    fwrite(samples, 2, (size_t)n, f);
    fclose(f);
    return 1;
}
#endif
