/*
 * doom_wasm.c — WebAssembly wrapper for doom-cplus.
 *
 * The C+ source is lowered to C (`c+ --emit-c`) and included into this
 * translation unit, so the wasm build calls the exact same game_init /
 * game_step / game_render code as the native window. Build: web/build-wasm.sh.
 *
 * Exports: cp_init(), cp_reset(), cp_frame(dt, held, pressed),
 *          cp_fb() -> RGBA8888 bytes, cp_w(), cp_h(), cp_hash().
 */
#include <stdint.h>
#include <string.h>
#include "game_keys.h"

#define main cp_native_main
#include CP_LOWERED_SOURCE
#undef main

static Game *g_game;
static Framebuffer g_fb;
static uint8_t g_rgba[W * H * 4];
static int g_ready;

static void flush_rgba(void) {
    uint32_t *p = g_fb.px;
    int n = W * H;
    for (int i = 0; i < n; i++) {
        uint32_t c = p[i];
        g_rgba[i * 4 + 0] = (uint8_t)((c >> 16) & 255);
        g_rgba[i * 4 + 1] = (uint8_t)((c >> 8) & 255);
        g_rgba[i * 4 + 2] = (uint8_t)(c & 255);
        g_rgba[i * 4 + 3] = 255;
    }
}

__attribute__((export_name("cp_init"))) int cp_wasm_init(void) {
    if (g_ready) return W * H;
    build_textures();
    g_game = (Game *)malloc(sizeof(Game));
    if (!g_game) return 0;
    game_init(g_game);
    if (!fb_init(&g_fb, W, H)) return 0;
    g_ready = 1;
    game_render(g_game, &g_fb);
    flush_rgba();
    return W * H;
}

__attribute__((export_name("cp_reset"))) void cp_wasm_reset(void) {
    if (g_ready) game_init(g_game);
}

__attribute__((export_name("cp_frame"))) void cp_wasm_frame(float dt, unsigned held, unsigned pressed) {
    if (!g_ready && !cp_wasm_init()) return;
    if (pressed & CPK_R) game_init(g_game);
    Input in;
    in.mf = (float)(((held & (CPK_W | CPK_UP)) ? 1 : 0) - ((held & (CPK_S | CPK_DOWN)) ? 1 : 0));
    in.ms = (float)(((held & CPK_D) ? 1 : 0) - ((held & CPK_A) ? 1 : 0));
    in.turn = (float)(((held & CPK_RIGHT) ? 1 : 0) - ((held & CPK_LEFT) ? 1 : 0));
    in.shoot = (held & (CPK_SPACE | CPK_E)) ? 1 : 0;
    in.run = (held & CPK_SHIFT) ? 1 : 0;
    game_step(g_game, dt, in.mf, in.ms, in.turn, in.shoot, in.run);
    game_render(g_game, &g_fb);
    flush_rgba();
}

__attribute__((export_name("cp_fb"))) const uint8_t *cp_wasm_fb(void) { return g_rgba; }
__attribute__((export_name("cp_w"))) int cp_wasm_w(void) { return W; }
__attribute__((export_name("cp_h"))) int cp_wasm_h(void) { return H; }
__attribute__((export_name("cp_hash"))) unsigned cp_wasm_hash(void) { return g_ready ? fb_hash(&g_fb) : 0u; }
