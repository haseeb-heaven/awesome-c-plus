/*
 * crow_wasm.c — WebAssembly wrapper for crow-flock's boids renderer.
 * Exports: cp_init(), cp_reset(), cp_frame(dt, held, pressed), cp_fb(), cp_w(), cp_h(), cp_hash().
 * G toggles the spatial grid, SPACE pauses, R reseeds, +/- add/remove 256 boids.
 */
#include <stdint.h>
#include <string.h>
#include "game_keys.h"
#include "fb_rgba.h"

#define main cp_native_main
#include CP_LOWERED_SOURCE
#undef main

static Flock *g_flock;
static Arena g_arena;
static uint8_t g_buf[ARENA_CAP];
static Framebuffer g_fb;
static uint8_t g_rgba[W * H * 4];
static int g_ready, g_grid, g_paused;

__attribute__((export_name("cp_init"))) int cp_wasm_init(void) {
    if (g_ready) return W * H;
    g_flock = (Flock *)malloc(sizeof(Flock));
    if (!g_flock) return 0;
    arena_attach(&g_arena, g_buf, ARENA_CAP);
    if (!fb_init(&g_fb, W, H)) return 0;
    flock_init(g_flock, 2048, 0xC0FFEE11u);
    g_ready = 1;
    render_flock(g_flock, &g_fb, 0, 60.0);
    cp_flush_rgba(g_fb.px, W * H, g_rgba);
    return W * H;
}

__attribute__((export_name("cp_reset"))) void cp_wasm_reset(void) {
    if (g_ready) flock_init(g_flock, 2048, 0xC0FFEE11u);
}

__attribute__((export_name("cp_frame"))) void cp_wasm_frame(float dt, unsigned held, unsigned pressed) {
    (void)held;
    if (!g_ready && !cp_wasm_init()) return;
    if (pressed & CPK_G) g_grid = !g_grid;
    if (pressed & CPK_SPACE) g_paused = !g_paused;
    if (pressed & CPK_R) flock_init(g_flock, g_flock->n, 0xC0FFEE11u);
    if (pressed & CPK_PLUS) {
        int n = g_flock->n + 256;
        if (n > MAX_BOIDS) n = MAX_BOIDS;
        flock_init(g_flock, n, 123u);
    }
    if (pressed & CPK_MINUS) {
        int n = g_flock->n - 256;
        if (n < 256) n = 256;
        flock_init(g_flock, n, 123u);
    }
    if (!g_paused) flock_step(g_flock, &g_arena, dt, 0);
    render_flock(g_flock, &g_fb, g_grid, 60.0);
    cp_flush_rgba(g_fb.px, W * H, g_rgba);
}

__attribute__((export_name("cp_fb"))) const uint8_t *cp_wasm_fb(void) { return g_rgba; }
__attribute__((export_name("cp_w"))) int cp_wasm_w(void) { return W; }
__attribute__((export_name("cp_h"))) int cp_wasm_h(void) { return H; }
__attribute__((export_name("cp_hash"))) unsigned cp_wasm_hash(void) { return g_ready ? fb_hash(&g_fb) : 0u; }
__attribute__((export_name("cp_boids"))) int cp_wasm_boids(void) { return g_ready ? g_flock->n : 0; }
