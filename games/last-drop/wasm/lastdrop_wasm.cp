/*
 * lastdrop_wasm — WebAssembly wrapper for last-drop (slingshot port).
 *
 * Exports: cp_init(), cp_reset(), cp_frame(dt, held, pressed), cp_drag(ax, az, down),
 *          cp_fb(), cp_w(), cp_h(), cp_hash(), plus state getters for the page HUD.
 * THROWS: drag the pointer back from the drop and let go to fling yourself; on the
 * keyboard W/A/S/D aims and holding SPACE pulls, releasing SPACE fires. Release as
 * the heartbeat ring touches the drop for a perfect (harder, free) strike. R restarts.
 * The lowered source is src/core.hp (no platform includes), so the same 3D arena,
 * blood flood, three bosses and synth run in the browser canvas.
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
static float g_drag_x, g_drag_z;
static int g_drag_down, g_drag_was_down;
static float g_kb_charge, g_kb_x = 0.0f, g_kb_z = -1.0f;
static int g_kb_held;

__attribute__((export_name("cp_init"))) int cp_wasm_init(void) {
    if (g_ready) return W * H;
    g_game = (Game *)malloc(sizeof(Game));
    if (!g_game) return 0;
    Game_init(g_game);
    if (!fb_init(&g_fb, W, H)) return 0;
    g_ready = 1;
    Game_render(g_game, &g_fb);
    cp_flush_rgba(g_fb.pixels(), W * H, g_rgba);
    return W * H;
}

__attribute__((export_name("cp_reset"))) void cp_wasm_reset(void) {
    if (g_ready) Game_init(g_game);
}

/* pointer drag from the page: (ax, az) is the pull vector in drop space, |v| <= 1 */
__attribute__((export_name("cp_drag"))) void cp_wasm_drag(float ax, float az, int down) {
    g_drag_x = ax;
    g_drag_z = az;
    g_drag_down = down ? 1 : 0;
}

__attribute__((export_name("cp_frame"))) void cp_wasm_frame(float dt, unsigned held, unsigned pressed) {
    if (!g_ready && !cp_wasm_init()) return;
    if (pressed & CPK_R) Game_init(g_game);
    Input inp;
    memset(&inp, 0, sizeof(inp));
    if (g_drag_down) {
        float m = sqrtf(g_drag_x * g_drag_x + g_drag_z * g_drag_z);
        if (m > 0.06f) {
            if (m > 1.0f) { g_drag_x /= m; g_drag_z /= m; }
            inp.held = 1;
            inp.ax = g_drag_x;
            inp.az = g_drag_z;
        }
    } else if (g_drag_was_down) {
        inp.released = 1;
    }
    if (!inp.held && !inp.released) {
        float kx = (float)((held & (CPK_D | CPK_RIGHT)) ? 1 : 0) - (float)((held & (CPK_A | CPK_LEFT)) ? 1 : 0);
        float kz = (float)((held & (CPK_S | CPK_DOWN)) ? 1 : 0) - (float)((held & (CPK_W | CPK_UP)) ? 1 : 0);
        if (kx != 0.0f || kz != 0.0f) {
            float m = sqrtf(kx * kx + kz * kz);
            g_kb_x = kx / m;
            g_kb_z = kz / m;
        }
        if (held & CPK_SPACE) {
            g_kb_charge += dt * 0.95f;
            if (g_kb_charge > 1.0f) g_kb_charge = 1.0f;
            g_kb_held = 1;
            inp.held = 1;
            inp.ax = g_kb_x * g_kb_charge;
            inp.az = g_kb_z * g_kb_charge;
        } else if (g_kb_held) {
            g_kb_held = 0;
            g_kb_charge = 0.0f;
            inp.released = 1;
        }
    }
    g_drag_was_down = g_drag_down;
    Game_step(g_game, dt, inp);
    g_game->event_count = 0;
    Game_render(g_game, &g_fb);
    cp_flush_rgba(g_fb.pixels(), W * H, g_rgba);
}

__attribute__((export_name("cp_fb"))) const uint8_t *cp_wasm_fb(void) { return g_rgba; }
__attribute__((export_name("cp_w"))) int cp_wasm_w(void) { return W; }
__attribute__((export_name("cp_h"))) int cp_wasm_h(void) { return H; }
__attribute__((export_name("cp_hash"))) unsigned cp_wasm_hash(void) { return g_ready ? fb_hash(&g_fb) : 0u; }

/* HUD readouts (scaled to ints so the page never worries about f32 ABI) */
__attribute__((export_name("cp_stage"))) int cp_wasm_stage(void) { return g_ready ? g_game->stage + 1 : 0; }
__attribute__((export_name("cp_state"))) int cp_wasm_state(void) { return g_ready ? g_game->state : 0; }
__attribute__((export_name("cp_blood"))) int cp_wasm_blood(void) { return g_ready ? (int)(g_game->vol + 0.5f) : 0; }
__attribute__((export_name("cp_kills"))) int cp_wasm_kills(void) { return g_ready ? g_game->kills : 0; }
__attribute__((export_name("cp_litres"))) int cp_wasm_litres(void) { return g_ready ? (int)(g_game->spill_litres / 10.0f) : 0; }
__attribute__((export_name("cp_flood"))) int cp_wasm_flood(void) { return g_ready ? (int)(g_game->pool_max * 100.0f) : 0; }
__attribute__((export_name("cp_surge"))) int cp_wasm_surge(void) { return g_ready ? (int)(g_game->surge * 100.0f) : 0; }
