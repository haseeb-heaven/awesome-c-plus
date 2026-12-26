/*
 * formula_wasm.cp — WebAssembly wrapper for the 3D formula-cplus (Formula Blood).
 *
 * The lowered desktop core (formula_core.cp: the same game.hp / ui.hp /
 * render.hp / physics.hp sources the native binary runs) is included below;
 * this file only replaces the SDL3 window loop from src/main.cp:
 *
 *   cp_init()                    build circuit 0, game state and the meshes
 *   cp_reset()                   back to the title screen
 *   cp_frame(dt, held, pressed)  key bitmask -> Pad, one game_update(), render
 *   cp_fb()/cp_w()/cp_h()        960x540 RGBA8888 framebuffer for the canvas
 *   cp_hash()                    FNV-1a of the framebuffer (tests)
 *   cp_mode()/cp_speed()         mode (0 title, 1 garage, 2 grid, 3 race, 4 done)
 *                                and the player's speed in km/h for the HUD
 *
 * Controls match the native game: W/Up throttle, S/Down brake, A/D or Left/Right
 * steer, Shift ERS boost, C camera, P pit call, R reset to track, F assists,
 * Esc pause/back, Enter/Space confirm in menus.
 * Not built for wasm: src/audio.hp (SDL3 audio stream) — the browser is silent.
 */
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdlib.h>
#include "game_keys.h"
#include "fb_rgba.h"

#define main cp_native_main
#include CP_LOWERED_SOURCE
#undef main

/* The lowered body has the C+ #defines expanded to their values; keep the
 * few names the wrapper needs here (see src/render.hp and src/game.hp). */
#define FB_W 960
#define FB_H 540
#define FB_M_GARAGE 1
#define FB_M_GRID 2
#define FB_M_RACE 3

static Game g_game;
static TriMesh g_world;
static TriMesh g_scratch;
static uint32_t *g_px;
static uint8_t g_rgba[FB_W * FB_H * 4];
static int g_ready;

static Pad wasm_pad(unsigned held, unsigned pressed) {
    Pad p = pad0();
    if (pressed & CPK_ESC) p.back = 1;
    if (pressed & (CPK_ENTER | CPK_SPACE)) p.ok = 1;
    if (pressed & (CPK_UP | CPK_W)) p.up = 1;
    if (pressed & (CPK_DOWN | CPK_S)) p.down = 1;
    if (pressed & (CPK_LEFT | CPK_A)) p.left = 1;
    if (pressed & (CPK_RIGHT | CPK_D)) p.right = 1;
    if (pressed & CPK_C) p.view = 1;
    if (pressed & CPK_R) p.reset = 1;
    if (pressed & CPK_P) p.pit = 1;
    if (pressed & CPK_F) p.kind = 1;
    if (pressed & CPK_Q) p.level = 1;
    if (pressed & CPK_E) p.aid = 1;
    float steer = 0.0f;
    if (held & (CPK_A | CPK_LEFT)) steer += 1.0f;
    if (held & (CPK_D | CPK_RIGHT)) steer -= 1.0f;
    p.steer = steer;
    p.gas = (held & (CPK_W | CPK_UP)) ? 1.0f : 0.0f;
    p.brake = (held & (CPK_S | CPK_DOWN)) ? 1.0f : 0.0f;
    p.boost = (held & CPK_SHIFT) ? 1 : 0;
    return p;
}

__attribute__((export_name("cp_init"))) int cp_wasm_init(void) {
    if (g_ready) return FB_W * FB_H;
    g_px = (uint32_t *)malloc((size_t)FB_W * FB_H * sizeof(uint32_t));
    if (g_px == NULL) return 0;
    g_world = TriMesh_ctor(260000);
    g_scratch = TriMesh_ctor(8192);
    if (g_world.t == NULL || g_scratch.t == NULL) return 0;
    memset(g_px, 0, (size_t)FB_W * FB_H * sizeof(uint32_t));
    game_init(&g_game);
    g_game.circuit = 0;
    game_load_circuit(&g_game, &g_world, g_game.circuit);
    g_ready = 1;
    game_render(&g_game, &g_world, &g_scratch, g_px, 1.0f / 60.0f);
    cp_flush_rgba(g_px, FB_W * FB_H, g_rgba);
    return FB_W * FB_H;
}

__attribute__((export_name("cp_reset"))) void cp_wasm_reset(void) {
    if (!g_ready) return;
    game_init(&g_game);
    g_game.circuit = 0;
    game_load_circuit(&g_game, &g_world, g_game.circuit);
    game_render(&g_game, &g_world, &g_scratch, g_px, 1.0f / 60.0f);
    cp_flush_rgba(g_px, FB_W * FB_H, g_rgba);
}

__attribute__((export_name("cp_frame"))) void cp_wasm_frame(float dt, unsigned held, unsigned pressed) {
    if (!g_ready && !cp_wasm_init()) return;
    if (dt < 0.0001f) dt = 0.0001f;
    if (dt > 0.05f) dt = 0.05f;
    Pad p = wasm_pad(held, pressed);
    /* Same loop order as the SDL3 window in src/main.cp. */
    game_update(&g_game, p, dt, &g_world);
    if (g_game.start_req) { g_game.start_req = 0; game_start_session(&g_game, &g_world); }
    if (g_game.mode == FB_M_GARAGE && g_game.built != g_game.circuit) game_load_circuit(&g_game, &g_world, g_game.circuit);
    if ((g_game.mode == FB_M_RACE || g_game.mode == FB_M_GRID) && g_game.built != g_game.circuit) game_load_circuit(&g_game, &g_world, g_game.circuit);
    game_render(&g_game, &g_world, &g_scratch, g_px, dt);
    cp_flush_rgba(g_px, FB_W * FB_H, g_rgba);
}

__attribute__((export_name("cp_fb"))) const uint8_t *cp_wasm_fb(void) { return g_rgba; }
__attribute__((export_name("cp_w"))) int cp_wasm_w(void) { return FB_W; }
__attribute__((export_name("cp_h"))) int cp_wasm_h(void) { return FB_H; }

__attribute__((export_name("cp_hash"))) unsigned cp_wasm_hash(void) {
    uint32_t h = 2166136261u;
    const size_t n = sizeof(g_rgba);
    for (size_t i = 0; i < n; i += 7) {
        h ^= g_rgba[i];
        h *= 16777619u;
    }
    return (unsigned)h;
}

__attribute__((export_name("cp_mode"))) int cp_wasm_mode(void) { return g_ready ? g_game.mode : 0; }

/* Test hooks: the player's heading, lateral track offset and steering sign. */
__attribute__((export_name("cp_yaw"))) float cp_wasm_yaw(void) {
    if (!g_ready || g_game.race.n_cars <= 0) return 0.0f;
    return g_game.race.cars[0].car.yaw;
}
__attribute__((export_name("cp_lat"))) float cp_wasm_lat(void) {
    if (!g_ready || g_game.race.n_cars <= 0) return 0.0f;
    return g_game.race.cars[0].car.lat;
}
__attribute__((export_name("cp_turn"))) float cp_wasm_turn(void) {
    if (!g_ready) return 0.0f;
    return g_game.turn;
}

__attribute__((export_name("cp_speed"))) int cp_wasm_speed(void) {
    if (!g_ready || g_game.race.n_cars <= 0) return 0;
    float v = machine_speed(&g_game.race.cars[0].car);
    if (v < 0.0f) v = -v;
    return (int)(v * 3.6f + 0.5f);
}
