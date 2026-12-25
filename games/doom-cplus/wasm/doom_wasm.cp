/*
 * doom_wasm.cp — WebAssembly wrapper for doom-cplus (the BLOOM Episode 1 port).
 *
 * The pure engine (src/doom_engine.cp, no SDL) is lowered to C by
 * web/build-wasm.sh and included here. The page fetches shareware doom1.wad
 * and writes it straight into the engine's own WAD buffer through cp_wad_ptr(),
 * then calls cp_load_wad(); no embedded copy is needed in the wasm.
 *
 * Exports: cp_init, cp_reset, cp_frame(dt, held, pressed), cp_fb, cp_w, cp_h,
 * cp_hash, cp_wad_ptr, cp_load_wad, cp_mode, cp_level, cp_tic, cp_px, cp_py,
 * cp_pa, cp_hp, cp_audio_ptr, cp_audio_frames.
 */
#include <stdint.h>
#include <string.h>
#include "game_keys.h"

#define main doom_native_main
#include CP_LOWERED_SOURCE
#undef main

#define DOOM_TIC_SECONDS (1.0f / 35.0f)

static uint32_t doom_wad_ok = 0;
static uint32_t doom_pending = 0;
static float doom_accum = 0.0f;

/* game_keys.h bits -> doom_engine.cp key bits (doom_tick's `keys` mask). */
static uint32_t doom_engine_keys(uint32_t k) {
    uint32_t out = 0;
    if (k & (CPK_UP | CPK_W)) { out |= 1u; }
    if (k & (CPK_DOWN | CPK_S)) { out |= 2u; }
    if (k & CPK_LEFT) { out |= 4u; }
    if (k & CPK_RIGHT) { out |= 8u; }
    if (k & CPK_A) { out |= 16u; }
    if (k & CPK_D) { out |= 32u; }
    if (k & (CPK_CTRL | CPK_ENTER | CPK_Y)) { out |= 64u; }
    if (k & (CPK_SPACE | CPK_N)) { out |= 128u; }
    if (k & CPK_SHIFT) { out |= 256u; }
    if (k & CPK_1) { out |= 512u; }
    if (k & CPK_2) { out |= 1024u; }
    if (k & CPK_3) { out |= 1536u; }
    if (k & CPK_4) { out |= 2048u; }
    if (k & CPK_5) { out |= 2560u; }
    if (k & CPK_TAB) { out |= 4096u; }
    return out;
}

__attribute__((export_name("cp_w"))) int cp_wasm_w(void) { return DOOM_W; }
__attribute__((export_name("cp_h"))) int cp_wasm_h(void) { return DOOM_H; }

__attribute__((export_name("cp_wad_ptr"))) uint8_t *cp_wasm_wad_ptr(void) {
    return (uint8_t *)&g.wad[0];
}

__attribute__((export_name("cp_load_wad"))) int cp_wasm_load_wad(uint32_t size) {
    if (size < 12u || size > DOOM_WAD_MAX) { return -1; }
    if (memcmp(g.wad, "IWAD", 4) != 0) { return -2; }
    g.n = 0;
    doom_pending = 0;
    doom_accum = 0.0f;
    doom_wad_ok = 1;
    return 0;
}

__attribute__((export_name("cp_init"))) int cp_wasm_init(void) {
    return doom_wad_ok ? DOOM_W * DOOM_H : 0;
}

__attribute__((export_name("cp_reset"))) void cp_wasm_reset(void) {
    g.n = 0;
    doom_pending = 0;
    doom_accum = 0.0f;
}

__attribute__((export_name("cp_frame"))) void cp_wasm_frame(float dt, uint32_t held, uint32_t pressed) {
    if (!doom_wad_ok) { return; }
    doom_pending |= pressed;
    if (dt > 0.1f) { dt = 0.1f; }
    if (dt < 0.0f) { dt = 0.0f; }
    doom_accum += dt;
    uint32_t eng = doom_engine_keys(held | doom_pending);
    int ran = 0;
    while (doom_accum >= DOOM_TIC_SECONDS) {
        doom_accum -= DOOM_TIC_SECONDS;
        doom_tick(eng, 0.0f);
        ran = 1;
    }
    if (ran) { doom_pending = 0; }
}

__attribute__((export_name("cp_fb"))) const uint8_t *cp_wasm_fb(void) {
    return (const uint8_t *)g.out;
}

__attribute__((export_name("cp_hash"))) uint32_t cp_wasm_hash(void) {
    uint32_t h = 2166136261u;
    const uint32_t *p = g.out;
    for (int i = 0; i < DOOM_W * DOOM_H; i++) {
        h ^= p[i];
        h *= 16777619u;
    }
    return h;
}

__attribute__((export_name("cp_mode"))) uint32_t cp_wasm_mode(void) { return doom_mode(); }
__attribute__((export_name("cp_level"))) uint32_t cp_wasm_level(void) { return doom_level(); }
__attribute__((export_name("cp_tic"))) uint32_t cp_wasm_tic(void) { return doom_tic(); }

__attribute__((export_name("cp_px"))) float cp_wasm_px(void) {
    float x = 0.0f, y = 0.0f, a = 0.0f;
    int32_t hp = 0;
    doom_player(&x, &y, &a, &hp);
    return x;
}
__attribute__((export_name("cp_py"))) float cp_wasm_py(void) {
    float x = 0.0f, y = 0.0f, a = 0.0f;
    int32_t hp = 0;
    doom_player(&x, &y, &a, &hp);
    return y;
}
__attribute__((export_name("cp_pa"))) float cp_wasm_pa(void) {
    float x = 0.0f, y = 0.0f, a = 0.0f;
    int32_t hp = 0;
    doom_player(&x, &y, &a, &hp);
    return a;
}
__attribute__((export_name("cp_hp"))) int32_t cp_wasm_hp(void) {
    float x = 0.0f, y = 0.0f, a = 0.0f;
    int32_t hp = 0;
    doom_player(&x, &y, &a, &hp);
    return hp;
}

__attribute__((export_name("cp_audio_ptr"))) const float *cp_wasm_audio_ptr(void) {
    return doom_audio();
}
__attribute__((export_name("cp_audio_frames"))) int cp_wasm_audio_frames(void) {
    return DOOM_AUDIO_FRAMES;
}
