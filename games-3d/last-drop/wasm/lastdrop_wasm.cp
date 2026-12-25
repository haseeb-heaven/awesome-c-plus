/*
 * lastdrop_wasm.c — WebAssembly wrapper for last-drop.
 * Exports: cp_init(), cp_reset(), cp_frame(dt, held, pressed), cp_fb(), cp_w(), cp_h(), cp_hash().
 * W/S move, A/D strafe, arrows turn, SPACE/F fire, SHIFT run, R restart.
 */
#include <stdint.h>
#include <string.h>
#include "game_keys.h"
#include "fb_rgba.h"

#define main cp_native_main
#include CP_LOWERED_SOURCE
#undef main

static Game *g_game;
static Framebuffer g_fb;
static uint8_t g_rgba[W * H * 4];
static int g_ready;

__attribute__((export_name("cp_init"))) int cp_wasm_init(void) {
    if (g_ready) return W * H;
    g_game = (Game *)malloc(sizeof(Game));
    if (!g_game) return 0;
    game_init(g_game);
    if (!fb_init(&g_fb, W, H)) return 0;
    g_ready = 1;
    game_render(g_game, &g_fb);
    cp_flush_rgba(g_fb.px, W * H, g_rgba);
    return W * H;
}

__attribute__((export_name("cp_reset"))) void cp_wasm_reset(void) {
    if (g_ready) game_init(g_game);
}

__attribute__((export_name("cp_frame"))) void cp_wasm_frame(float dt, unsigned held, unsigned pressed) {
    if (!g_ready && !cp_wasm_init()) return;
    if (pressed & CPK_R) game_init(g_game);
    float mf = (float)(((held & (CPK_W | CPK_UP)) ? 1 : 0) - ((held & (CPK_S | CPK_DOWN)) ? 1 : 0));
    float ms = (float)(((held & CPK_D) ? 1 : 0) - ((held & CPK_A) ? 1 : 0));
    float turn = (float)(((held & CPK_RIGHT) ? 1 : 0) - ((held & CPK_LEFT) ? 1 : 0));
    int shoot = (held & (CPK_SPACE | CPK_E)) ? 1 : 0;
    int run = (held & CPK_SHIFT) ? 1 : 0;
    game_step(g_game, dt, mf, ms, turn, shoot, run);
    game_render(g_game, &g_fb);
    cp_flush_rgba(g_fb.px, W * H, g_rgba);
}

__attribute__((export_name("cp_fb"))) const uint8_t *cp_wasm_fb(void) { return g_rgba; }
__attribute__((export_name("cp_w"))) int cp_wasm_w(void) { return W; }
__attribute__((export_name("cp_h"))) int cp_wasm_h(void) { return H; }
__attribute__((export_name("cp_hash"))) unsigned cp_wasm_hash(void) { return g_ready ? fb_hash(&g_fb) : 0u; }
