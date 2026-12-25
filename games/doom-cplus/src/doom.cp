/* C+ DOOM (episode one shareware) — SDL3 host for the ported bloom engine.
 *
 * Engine: app/doom/doom_engine.cp (port of R44VC0RP/bloom, GPL-2.0).
 * This host reads the user-supplied shareware doom1.wad, presents the 320x200
 * software framebuffer scaled to an SDL3 window, plays the engine's 35 Hz
 * stereo audio, and provides a deterministic proof/autoplay mode.
 */
#include "doom_engine.h"

#ifndef CPLUS_NULLABLE
#define CPLUS_NULLABLE
#endif

#include <SDL3/SDL.h>

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef uint8_t u8;
typedef uint32_t u32;

static unsigned long read_wad_file(const char *path, u8 *dst, unsigned long cap) {
    FILE *f = fopen(path, "rb");
    if (!f) { return 0; }
    unsigned long n = 0;
    if (fseek(f, 0, SEEK_END) == 0) {
        long sz = ftell(f);
        if (sz > 0 && (unsigned long)sz <= cap && fseek(f, 0, SEEK_SET) == 0) {
            if (fread(dst, 1, (size_t)sz, f) == (size_t)sz) { n = (unsigned long)sz; }
        }
    }
    fclose(f);
    return n;
}

static int wad_is_iwad(const u8 *wad, unsigned long n) {
    if (n < 12) { return 0; }
    return memcmp(wad, "IWAD", 4) == 0 && memcmp(wad + 4, "PWAD", 4) != 0;
}

static const char *find_wad(int argc, char **argv, char *buf, size_t cap) {
    for (int i = 1; i + 1 < argc; i++) {
        if (strcmp(argv[i], "--wad") == 0) { return argv[i + 1]; }
    }
    const char *env = getenv("DOOM_WAD");
    if (env && env[0]) { return env; }
    static const char *candidates[] = {
        "doom1.wad", "app/doom/doom1.wad", "../doom1.wad",
    };
    for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++) {
        FILE *f = fopen(candidates[i], "rb");
        if (f) {
            fclose(f);
            snprintf(buf, cap, "%s", candidates[i]);
            return buf;
        }
    }
    return "doom1.wad";
}

/* -- Proof mode ------------------------------------------------------------- */

static void write_ppm(const char *path) {
    const uint32_t *fb = doom_framebuffer();
    FILE *f = fopen(path, "wb");
    if (!f) { return; }
    fprintf(f, "P6\n320 200\n255\n");
    for (int i = 0; i < 320 * 200; i++) {
        uint32_t p = fb[i];
        u8 rgb[3];
        rgb[0] = (u8)(p & 255);
        rgb[1] = (u8)((p >> 8) & 255);
        rgb[2] = (u8)((p >> 16) & 255);
        if (fwrite(rgb, 1, 3, f) != 3) { fclose(f); return; }
    }
    fclose(f);
}

static double audio_peak(const float *aud, int frames) {
    double mx = 0.0;
    for (int i = 0; i < frames * 2; i++) {
        double v = fabs((double)aud[i]);
        if (v > mx) { mx = v; }
    }
    return mx;
}

static uint32_t sdl_scancode_key(int sc, bool down, uint32_t *held, uint32_t *tap) {
    (void)down;
    uint32_t bit = 0;
    switch (sc) {
        case SDL_SCANCODE_W: case SDL_SCANCODE_UP: bit = 1; break;
        case SDL_SCANCODE_S: case SDL_SCANCODE_DOWN: bit = 2; break;
        case SDL_SCANCODE_LEFT: bit = 4; break;
        case SDL_SCANCODE_RIGHT: bit = 8; break;
        case SDL_SCANCODE_A: bit = 16; break;
        case SDL_SCANCODE_D: bit = 32; break;
        case SDL_SCANCODE_F: case SDL_SCANCODE_RETURN: bit = 64; break;
        case SDL_SCANCODE_SPACE: case SDL_SCANCODE_E: bit = 128; break;
        case SDL_SCANCODE_LSHIFT: case SDL_SCANCODE_RSHIFT: bit = 256; break;
        case SDL_SCANCODE_1: bit = 512; break;
        case SDL_SCANCODE_2: bit = 1024; break;
        case SDL_SCANCODE_3: bit = 1536; break;
        case SDL_SCANCODE_4: bit = 2048; break;
        case SDL_SCANCODE_5: bit = 2560; break;
        case SDL_SCANCODE_TAB: case SDL_SCANCODE_M: bit = 4096; break;
        default: break;
    }
    (void)held;
    (void)tap;
    return bit;
}

/* Deterministic autoplay used by proof mode: the menu prelude mirrors the
 * page's skip, then the engine-resident bot supplies real key bits. */
static void proof_step(int step, uint32_t *keys_out, float *turn_out) {
    if (step < 84) {
        *keys_out = (step == 80 || step == 82) ? 64u : 0u;
        *turn_out = 0.0f;
        return;
    }
    doom_bot_think(keys_out, turn_out);
}

static int run_proof(const char *shot_path, const char *record_dir, int total_steps, int rec_start, int rec_end) {
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    double peak = 0.0;
    uint32_t audio_nonzero = 0;
    int recorded = 0;
    for (int step = 0; step < total_steps; step++) {
        uint32_t keys = 0;
        float turn = 0.0f;
        proof_step(step, &keys, &turn);
        doom_tick(keys, turn);
        double p = audio_peak(doom_audio(), DOOM_AUDIO_FRAMES);
        if (p > peak) { peak = p; }
        if (p > 0.0001) { audio_nonzero += 1; }
        if (record_dir && step >= rec_start && step < rec_end && (step % 2) == 0) {
            char path[512];
            snprintf(path, sizeof(path), "%s/f%04d.ppm", record_dir, recorded);
            write_ppm(path);
            recorded += 1;
        }
        if (shot_path && step == total_steps - 1) {
            write_ppm(shot_path);
        }
    }
    clock_gettime(CLOCK_MONOTONIC, &t1);
    double ms = (double)(t1.tv_sec - t0.tv_sec) * 1000.0 +
                (double)(t1.tv_nsec - t0.tv_nsec) / 1000000.0;
    float px = 0.0f, py = 0.0f, pa = 0.0f;
    int32_t hp = 0;
    doom_player(&px, &py, &pa, &hp);
    uint32_t kills = 0, total = 0, items = 0, secrets = 0, key = 0, own = 0;
    doom_stats(&kills, &total, &items, &secrets, &key, &own);
    uint32_t ticks = doom_tic();
    double fps = ms > 0.0 ? (double)total_steps / (ms / 1000.0) : 0.0;
    printf("DOOM_CPLUS proof tics=%u frames=%d map=%u mode=%u hp=%d kills=%u/%u items=%u secrets=%u audio_peak=%.4f audio_frames=%u ms=%.2f tps=%.1f x=%.1f y=%.1f a=%.3f\n",
           ticks, total_steps, doom_level(), doom_mode(), (int)hp, kills, total, items, secrets,
           peak, audio_nonzero, ms, fps, px, py, pa);
    fflush(stdout);
    return (ticks > 0 && (doom_mode() == 2 || doom_mode() == 3 || doom_mode() == 4)) ? 0 : 1;
}

/* -- Interactive SDL3 host --------------------------------------------------- */

static int run_interactive(int argc, char **argv, int run_frames) {
    (void)argc;
    (void)argv;
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO)) {
        fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
    SDL_Window *win = SDL_CreateWindow("C+ DOOM — Episode 1 (shareware)", 1280, 800, SDL_WINDOW_RESIZABLE);
    if (!win) {
        fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }
    SDL_Renderer *ren = SDL_CreateRenderer(win, NULL);
    if (!ren) {
        fprintf(stderr, "SDL_CreateRenderer failed: %s\n", SDL_GetError());
        SDL_DestroyWindow(win);
        SDL_Quit();
        return 1;
    }
    SDL_Texture *tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STREAMING,
                                         DOOM_W, DOOM_H);
    if (!tex) {
        fprintf(stderr, "SDL_CreateTexture failed: %s\n", SDL_GetError());
        SDL_DestroyRenderer(ren);
        SDL_DestroyWindow(win);
        SDL_Quit();
        return 1;
    }
    SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_NEAREST);

    SDL_AudioSpec spec;
    memset(&spec, 0, sizeof(spec));
    spec.format = SDL_AUDIO_F32;
    spec.channels = 2;
    spec.freq = 44100;
    SDL_AudioStream *stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
    if (stream) { SDL_ResumeAudioStreamDevice(stream); }

    SDL_SetWindowRelativeMouseMode(win, true);

    uint32_t held = 0;
    uint32_t tap = 0;
    float wheel_turn = 0.0f;
    bool running = true;
    int tics_done = 0;
    Uint64 next = SDL_GetPerformanceCounter();
    const double perf = (double)SDL_GetPerformanceFrequency();
    const double step_ns = 1.0 / 35.0;

    while (running) {
        if (run_frames > 0 && tics_done >= run_frames) { break; }
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_EVENT_QUIT) { running = false; }
            else if (ev.type == SDL_EVENT_KEY_DOWN) {
                uint32_t b = sdl_scancode_key(ev.key.scancode, true, &held, &tap);
                if (ev.key.scancode == SDL_SCANCODE_ESCAPE) { running = false; }
                if (b) { held |= b; tap |= b; }
            } else if (ev.type == SDL_EVENT_KEY_UP) {
                uint32_t b = sdl_scancode_key(ev.key.scancode, false, &held, &tap);
                if (b) { held &= ~b; }
            } else if (ev.type == SDL_EVENT_MOUSE_MOTION) {
                wheel_turn -= ev.motion.xrel * 0.0025f;
            } else if (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN && ev.button.button == SDL_BUTTON_LEFT) {
                held |= 64u;
                tap |= 64u;
            } else if (ev.type == SDL_EVENT_MOUSE_BUTTON_UP && ev.button.button == SDL_BUTTON_LEFT) {
                held &= ~64u;
            }
        }

        uint32_t keys = held | tap;
        float turn = wheel_turn;
        tap = 0;
        wheel_turn = 0.0f;
        doom_tick(keys, turn);
        tics_done++;

        SDL_UpdateTexture(tex, NULL, doom_framebuffer(), DOOM_W * 4);
        SDL_RenderClear(ren);
        int ww = 0, wh = 0;
        SDL_GetRenderOutputSize(ren, &ww, &wh);
        float sc = (float)ww / (float)DOOM_W;
        float sc2 = (float)wh / (float)DOOM_H;
        if (sc2 < sc) { sc = sc2; }
        SDL_FRect dst;
        dst.w = (float)DOOM_W * sc;
        dst.h = (float)DOOM_H * sc;
        dst.x = ((float)ww - dst.w) * 0.5f;
        dst.y = ((float)wh - dst.h) * 0.5f;
        SDL_RenderTexture(ren, tex, NULL, &dst);
        SDL_RenderPresent(ren);

        if (stream) {
            SDL_PutAudioStreamData(stream, doom_audio(), (int)(DOOM_AUDIO_FRAMES * 2 * sizeof(float)));
        }

        next += (Uint64)(perf * step_ns);
        Uint64 now = SDL_GetPerformanceCounter();
        if (next > now) {
            Uint64 wait_ns = (Uint64)((double)(next - now) / perf * 1000000000.0);
            SDL_DelayNS(wait_ns);
        } else if ((double)(now - next) / perf > 0.25) {
            next = now;
        }
    }
    (void)tics_done;

    if (stream) { SDL_DestroyAudioStream(stream); }
    SDL_DestroyTexture(tex);
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}

int main(int argc, char **argv) {
    bool proof = getenv("DOOM_PROOF") != NULL;
    const char * CPLUS_NULLABLE shot_path = NULL;
    const char * CPLUS_NULLABLE record_dir = NULL;
    int steps = 84 + 800;
    int rec_start = 84;
    int rec_end = 84 + 280;
    int run_frames = 0;
    uint32_t start_level = 0;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--proof") == 0) { proof = true; }
        else if (strcmp(argv[i], "--shot") == 0 && i + 1 < argc) { shot_path = argv[++i]; }
        else if (strcmp(argv[i], "--record") == 0 && i + 1 < argc) { record_dir = argv[++i]; }
        else if (strcmp(argv[i], "--steps") == 0 && i + 1 < argc) { steps = atoi(argv[++i]); }
        else if (strcmp(argv[i], "--level") == 0 && i + 1 < argc) { start_level = (uint32_t)atoi(argv[++i]); }
        else if (strcmp(argv[i], "--rec-start") == 0 && i + 1 < argc) { rec_start = atoi(argv[++i]); }
        else if (strcmp(argv[i], "--rec-end") == 0 && i + 1 < argc) { rec_end = atoi(argv[++i]); }
        else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc) { run_frames = atoi(argv[++i]); }
    }

    char wad_buf[1024];
    const char *wad_path = find_wad(argc, argv, wad_buf, sizeof(wad_buf));
    static u8 wad_data[DOOM_WAD_MAX];
    unsigned long wad_size = read_wad_file(wad_path, wad_data, sizeof(wad_data));
    if (wad_size == 0) {
        printf("DOOM_CPLUS SKIP doom1.wad not found (looked for %s; set DOOM_WAD or --wad PATH)\n", wad_path);
        fflush(stdout);
        return 3;
    }
    if (!wad_is_iwad(wad_data, wad_size)) {
        fprintf(stderr, "DOOM: %s is not an IWAD (expected shareware doom1.wad v1.9)\n", wad_path);
        return 2;
    }
    if (doom_load_wad(wad_data, wad_size) != 0) {
        fprintf(stderr, "DOOM: doom1.wad is too large (%lu bytes)\n", wad_size);
        return 2;
    }

    if (proof) {
        doom_bot_reset();
        if (start_level > 0) {
            doom_set_skill(2);
            doom_start_level(start_level, 1);
        }
        int prc = run_proof(shot_path, record_dir, steps, rec_start, rec_end);
        return prc;
    }
    return run_interactive(argc, argv, run_frames);
}
