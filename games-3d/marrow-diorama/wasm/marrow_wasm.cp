/*
 * marrow_wasm.c — WebAssembly wrapper for marrow-diorama.
 * Exports: cp_init(), cp_reset(), cp_frame(dt, held, pressed), cp_fb(), cp_w(), cp_h(), cp_hash().
 * Arrows orbit, Q/E zoom, W/A/S/D pan, SPACE places a block, X removes, 1-4 pick a block, R regenerates.
 */
#include <stdint.h>
#include <string.h>
#include "game_keys.h"
#include "fb_rgba.h"

#define main cp_native_main
#include CP_LOWERED_SOURCE
#undef main

static Diode *g_d;
static uint8_t g_rgba[W * H * 4];
static int g_ready;

__attribute__((export_name("cp_init"))) int cp_wasm_init(void) {
    if (g_ready) return W * H;
    g_d = (Diode *)malloc(sizeof(Diode));
    if (!g_d) return 0;
    diorama_init(g_d);
    g_ready = 1;
    diorama_frame(g_d);
    cp_flush_rgba(g_d->fb.px, W * H, g_rgba);
    return W * H;
}

__attribute__((export_name("cp_reset"))) void cp_wasm_reset(void) {
    if (g_ready) { world_init(&g_d->world, 0xD10A0001u); g_d->placed = 0; g_d->removed = 0; }
}

__attribute__((export_name("cp_frame"))) void cp_wasm_frame(float dt, unsigned held, unsigned pressed) {
    (void)dt;
    if (!g_ready && !cp_wasm_init()) return;
    int edit = 0;
    if (pressed & CPK_LEFT) g_d->cam.yaw -= 0.12f;
    if (pressed & CPK_RIGHT) g_d->cam.yaw += 0.12f;
    if (pressed & CPK_UP) g_d->cam.pitch += 0.07f;
    if (pressed & CPK_DOWN) g_d->cam.pitch -= 0.07f;
    if (pressed & CPK_Q) g_d->cam.dist *= 0.9f;
    if (pressed & CPK_E) g_d->cam.dist *= 1.1f;
    if (pressed & CPK_W) { g_d->cam.tx += cosf(g_d->cam.yaw) * 2.0f; g_d->cam.ty += sinf(g_d->cam.yaw) * 2.0f; }
    if (pressed & CPK_S) { g_d->cam.tx -= cosf(g_d->cam.yaw) * 2.0f; g_d->cam.ty -= sinf(g_d->cam.yaw) * 2.0f; }
    if (pressed & CPK_A) { g_d->cam.tx += sinf(g_d->cam.yaw) * 2.0f; g_d->cam.ty -= cosf(g_d->cam.yaw) * 2.0f; }
    if (pressed & CPK_D) { g_d->cam.tx -= sinf(g_d->cam.yaw) * 2.0f; g_d->cam.ty += cosf(g_d->cam.yaw) * 2.0f; }
    if (pressed & CPK_1) { g_d->selected = BRICK; edit = 1; }
    if (pressed & CPK_2) { g_d->selected = GOLD; edit = 1; }
    if (pressed & CPK_3) { g_d->selected = WOOD; edit = 1; }
    if (pressed & CPK_4) { g_d->selected = LEAF; edit = 1; }
    if (pressed & CPK_SPACE) {
        if (place_block(&g_d->world, &g_d->cam, g_d->selected)) g_d->placed++;
        else if (remove_block(&g_d->world, &g_d->cam)) g_d->removed++;
        edit = 1;
    }
    if (pressed & CPK_X) { if (remove_block(&g_d->world, &g_d->cam)) g_d->removed++; edit = 1; }
    if (pressed & CPK_R) { world_init(&g_d->world, 0xD10A0001u); g_d->placed = 0; g_d->removed = 0; edit = 1; }
    if (edit) {
        arena_rebuild_all(&g_d->world, &g_d->arena, &g_d->faces, &g_d->verts, &g_d->bytes, &g_d->mesh_hash);
        arena_rebuild(&g_d->world, &g_d->arena, 5);
    }
    if (g_d->cam.pitch < 0.12f) g_d->cam.pitch = 0.12f;
    if (g_d->cam.pitch > 1.45f) g_d->cam.pitch = 1.45f;
    if (g_d->cam.dist < 8.0f) g_d->cam.dist = 8.0f;
    if (g_d->cam.dist > 80.0f) g_d->cam.dist = 80.0f;
    /* hold arrows / QE to orbit continuously */
    if (held & CPK_LEFT) g_d->cam.yaw -= 0.03f;
    if (held & CPK_RIGHT) g_d->cam.yaw += 0.03f;
    diorama_frame(g_d);
    cp_flush_rgba(g_d->fb.px, W * H, g_rgba);
}

__attribute__((export_name("cp_fb"))) const uint8_t *cp_wasm_fb(void) { return g_rgba; }
__attribute__((export_name("cp_w"))) int cp_wasm_w(void) { return W; }
__attribute__((export_name("cp_h"))) int cp_wasm_h(void) { return H; }
__attribute__((export_name("cp_hash"))) unsigned cp_wasm_hash(void) { return g_ready ? fb_hash(&g_d->fb) : 0u; }
