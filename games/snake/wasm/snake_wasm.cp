/*
 * snake_wasm.c — WebAssembly wrapper for snake.
 * Exports: cp_init(), cp_reset(), cp_frame(dt, held, pressed), cp_fb(),
 *          cp_w(), cp_h(), cp_hash(), cp_sound().
 */
#include <stdint.h>
#include <string.h>
#include "game_keys.h"

#define main cp_native_main
#include CP_LOWERED_SOURCE
#undef main

int snake_core_init(void);
void snake_core_reset(void);
void snake_core_frame(float dt, unsigned held, unsigned pressed);
const uint8_t *snake_core_fb(void);
int snake_core_w(void);
int snake_core_h(void);
unsigned snake_core_hash(void);
int snake_core_sound(void);

__attribute__((export_name("cp_init"))) int cp_wasm_init(void) { return snake_core_init(); }
__attribute__((export_name("cp_reset"))) void cp_wasm_reset(void) { snake_core_reset(); }
__attribute__((export_name("cp_frame"))) void cp_wasm_frame(float dt, unsigned held, unsigned pressed) {
    snake_core_frame(dt, held, pressed);
}
__attribute__((export_name("cp_fb"))) const uint8_t *cp_wasm_fb(void) { return snake_core_fb(); }
__attribute__((export_name("cp_w"))) int cp_wasm_w(void) { return snake_core_w(); }
__attribute__((export_name("cp_h"))) int cp_wasm_h(void) { return snake_core_h(); }
__attribute__((export_name("cp_hash"))) unsigned cp_wasm_hash(void) { return snake_core_hash(); }
__attribute__((export_name("cp_sound"))) int cp_wasm_sound(void) { return snake_core_sound(); }
