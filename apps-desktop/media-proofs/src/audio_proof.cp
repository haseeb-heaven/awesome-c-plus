/* C+ media proof: audio decode + playback through stdlib/audio.hp.
 *
 * Library: miniaudio (public domain / MIT-0), vendored in third_party/miniaudio
 * and wrapped by stdlib/audio.hp.  miniaudio's built-in decoders cover WAV,
 * MP3, FLAC and Ogg Vorbis, so no extra codec library is needed.
 *
 * Proof: synthesise a 440 Hz tone to WAV, decode it with audio_decoder,
 * measure the peak of the decoded samples, then load/play it on the engine.
 * Playback uses miniaudio's silent null backend so the check is deterministic
 * and needs no audio hardware.
 *
 *   sh examples/apps/build.sh audio_proof
 *   ./out/audio_proof
 */
#include <stdio.h>
#include <string.h>
#include "stdlib/error.hp"
#include "stdlib/audio.hp"

#define RATE 22050u
#define SECONDS 1u
#define FRAMES (RATE * SECONDS)

static void put_u16(unsigned char *p, unsigned int value) {
    p[0] = (unsigned char)(value & 0xffu);
    p[1] = (unsigned char)((value >> 8) & 0xffu);
}

static void put_u32(unsigned char *p, unsigned int value) {
    p[0] = (unsigned char)(value & 0xffu);
    p[1] = (unsigned char)((value >> 8) & 0xffu);
    p[2] = (unsigned char)((value >> 16) & 0xffu);
    p[3] = (unsigned char)((value >> 24) & 0xffu);
}

/* 16-bit mono PCM sine, written with stdio so the proof has no extra deps. */
static int write_tone(const char *path, unsigned int hz) {
    unsigned char *buffer;
    size_t total = 44u + (size_t)FRAMES * 2u;
    unsigned int i;
    FILE *out;
    int ok;

    buffer = (unsigned char *)malloc(total);
    if (buffer == NULL)
        return 0;
    memcpy(buffer, "RIFF", 4);
    put_u32(buffer + 4, 36u + FRAMES * 2u);
    memcpy(buffer + 8, "WAVEfmt ", 8);
    put_u32(buffer + 16, 16u);
    put_u16(buffer + 20, 1u);
    put_u16(buffer + 22, 1u);
    put_u32(buffer + 24, RATE);
    put_u32(buffer + 28, RATE * 2u);
    put_u16(buffer + 32, 2u);
    put_u16(buffer + 34, 16u);
    memcpy(buffer + 36, "data", 4);
    put_u32(buffer + 40, FRAMES * 2u);
    for (i = 0; i < FRAMES; i++) {
        double t = (double)i / (double)RATE;
        double phase = t * (double)hz;
        double frac = phase - (double)(unsigned long long)phase;
        double value = (frac < 0.5 ? 1.0 : -1.0) * 0.35;
        short sample = (short)(value * 32767.0);
        put_u16(buffer + 44u + (size_t)i * 2u,
                (unsigned int)(unsigned short)sample);
    }

    out = fopen(path, "wb");
    if (out == NULL) {
        free(buffer);
        return 0;
    }
    ok = fwrite(buffer, 1, total, out) == total ? 1 : 0;
    fclose(out);
    free(buffer);
    return ok;
}

int main(void) {
    const char *path = "out/audio_proof.wav";
    error err = error();
    audio_context ctx = audio_context(1, &err);
    audio_decoder dec;
    audio_engine engine;
    audio_sound sound;
    float samples[4096];
    unsigned long long frames = 0;
    unsigned long long total = 0;
    float peak = 0.0f;
    int played = 0;
    int engine_ready = 0;
    unsigned long long i;

    if (!write_tone(path, 440u)) {
        print("AUDIO_PROOF fail=write-wav");
        return 1;
    }

    dec = audio_decoder(path, &err);
    if (!dec.valid()) {
        print("AUDIO_PROOF fail=decode", err.what());
        return 2;
    }
    while ((frames = dec.read(samples, 4096, &err)) > 0) {
        for (i = 0; i < frames; i++) {
            float magnitude = samples[i] < 0.0f ? -samples[i] : samples[i];
            if (magnitude > peak)
                peak = magnitude;
        }
        total += frames;
    }

    engine = audio_engine(ctx.native(), &err);
    if (engine.valid()) {
        engine_ready = 1;
        sound = engine.load(path, &err);
        if (sound.valid() && sound.play(&err) == STDLIB_OK) {
            audio_sleep_ms(60);
            /* run() reached here only after play() returned STDLIB_OK. */
            played = 1;
            sound.stop(&err);
        }
        sound.drop();
        engine.drop();
    }

    print("AUDIO_PROOF rate=", dec.sample_rate(), " channels=", dec.channels(),
          " decoded=", total, " expected=", (unsigned long long)FRAMES,
          " peak=", (int)(peak * 100.0f), " engine=", engine_ready,
          " played=", played, " wav_bytes=", (unsigned long long)(44u + FRAMES * 2u));

    dec.drop();
    ctx.drop();
    return (total == (unsigned long long)FRAMES && peak > 0.2f && played) ? 0 : 3;
}
