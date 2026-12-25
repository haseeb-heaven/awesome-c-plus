/*
 * ttt_wasm — WebAssembly canvas wrapper for tic-tac-toe.
 *
 * Exports: cp_init(), cp_reset(), cp_frame(dt, held, pressed), cp_pointer(x, y, down),
 *          cp_fb(), cp_w(), cp_h(), cp_hash(), cp_sound(), plus state getters.
 * The lowered source is src/core.cp on top of the same src/game.hp that drives
 * the native SDL3 window, so the drawn board, animations, AI and scoreboard are
 * identical in the browser.
 */
#include <stdint.h>
#include <string.h>
#include "game_keys.h"

#define main cp_native_main
#include CP_LOWERED_SOURCE
#undef main

__attribute__((export_name("cp_init"))) int cp_wasm_init(void) { return ttt_core_init(); }
__attribute__((export_name("cp_reset"))) void cp_wasm_reset(void) { ttt_core_reset(); }
__attribute__((export_name("cp_frame"))) void cp_wasm_frame(float dt, unsigned held, unsigned pressed) {
    ttt_core_frame(dt, held, pressed);
}
__attribute__((export_name("cp_pointer"))) void cp_wasm_pointer(int x, int y, int down) {
    ttt_core_pointer(x, y, down);
}
__attribute__((export_name("cp_fb"))) const uint8_t *cp_wasm_fb(void) { return ttt_core_fb(); }
__attribute__((export_name("cp_w"))) int cp_wasm_w(void) { return ttt_core_w(); }
__attribute__((export_name("cp_h"))) int cp_wasm_h(void) { return ttt_core_h(); }
__attribute__((export_name("cp_hash"))) unsigned cp_wasm_hash(void) { return ttt_core_hash(); }
__attribute__((export_name("cp_sound"))) int cp_wasm_sound(void) { return ttt_core_sound(); }
__attribute__((export_name("cp_state"))) int cp_wasm_state(void) { return ttt_core_state(); }
__attribute__((export_name("cp_wins"))) int cp_wasm_wins(void) { return ttt_core_wins(); }
__attribute__((export_name("cp_draws"))) int cp_wasm_draws(void) { return ttt_core_draws(); }
__attribute__((export_name("cp_losses"))) int cp_wasm_losses(void) { return ttt_core_losses(); }
__attribute__((export_name("cp_difficulty"))) int cp_wasm_difficulty(void) { return ttt_core_difficulty(); }
