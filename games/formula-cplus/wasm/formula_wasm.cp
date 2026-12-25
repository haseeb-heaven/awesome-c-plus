/*
 * formula_wasm.c — WebAssembly wrapper for formula-cplus.
 * Exports: cp_init(), cp_reset(), cp_frame(dt, held, pressed), cp_fb(), cp_w(), cp_h(), cp_hash().
 * SPACE toggles the autopilot, R restarts the race.
 */
#include <stdint.h>
#include <string.h>
#include "game_keys.h"
#include "fb_rgba.h"

#define main cp_native_main
#include CP_LOWERED_SOURCE
#undef main

static Track *g_track;
static Race *g_race;
static Framebuffer g_fb;
static uint8_t g_rgba[W * H * 4];
static int g_ready, g_auto = 1;

__attribute__((export_name("cp_init"))) int cp_wasm_init(void) {
    if (g_ready) return W * H;
    g_track = (Track *)malloc(sizeof(Track));
    g_race = (Race *)malloc(sizeof(Race));
    if (!g_track || !g_race) return 0;
    build_track(g_track, 0);
    race_init(g_race, g_track, 2, 0xC0FFEE12u);
    if (!fb_init(&g_fb, W, H)) return 0;
    g_ready = 1;
    render_race(g_race, g_track, &g_fb, 0);
    cp_flush_rgba(g_fb.px, W * H, g_rgba);
    return W * H;
}

__attribute__((export_name("cp_reset"))) void cp_wasm_reset(void) {
    if (g_ready) race_init(g_race, g_track, 2, 0xC0FFEE12u);
}

__attribute__((export_name("cp_frame"))) void cp_wasm_frame(float dt, unsigned held, unsigned pressed) {
    if (!g_ready && !cp_wasm_init()) return;
    if (pressed & CPK_SPACE) g_auto = !g_auto;
    if (pressed & CPK_R) race_init(g_race, g_track, 2, 0xC0FFEE12u);
    float in_accel = 1.0f, in_lat = 0.0f;
    if (!g_auto) {
        int up = (held & (CPK_W | CPK_UP)) ? 1 : 0;
        int down = (held & (CPK_S | CPK_DOWN)) ? 1 : 0;
        in_accel = up ? 1.0f : (down ? -1.0f : 0.4f);
        in_lat = (float)(((held & (CPK_D | CPK_RIGHT)) ? 1 : 0) - ((held & (CPK_A | CPK_LEFT)) ? 1 : 0));
    }
    race_step(g_race, g_track, dt, 0, in_accel, in_lat, g_auto);
    render_race(g_race, g_track, &g_fb, 0);
    cp_flush_rgba(g_fb.px, W * H, g_rgba);
}

__attribute__((export_name("cp_fb"))) const uint8_t *cp_wasm_fb(void) { return g_rgba; }
__attribute__((export_name("cp_w"))) int cp_wasm_w(void) { return W; }
__attribute__((export_name("cp_h"))) int cp_wasm_h(void) { return H; }
__attribute__((export_name("cp_hash"))) unsigned cp_wasm_hash(void) { return g_ready ? fb_hash(&g_fb) : 0u; }
__attribute__((export_name("cp_autopilot"))) int cp_wasm_autopilot(void) { return g_auto; }
