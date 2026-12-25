/*
 * maze3d_wasm.c — WebAssembly wrapper for maze-3d.
 * Exports: cp_init(), cp_reset(), cp_frame(dt, held, pressed), cp_fb(),
 *          cp_w(), cp_h(), cp_hash(), cp_sound().
 */
#include <stdint.h>
#include <string.h>
#include "game_keys.h"

#define main cp_native_main
#include CP_LOWERED_SOURCE
#undef main

int maze3d_core_init(void);
void maze3d_core_reset(void);
void maze3d_core_frame(float dt, unsigned held, unsigned pressed);
const uint8_t *maze3d_core_fb(void);
int maze3d_core_w(void);
int maze3d_core_h(void);
unsigned maze3d_core_hash(void);
int maze3d_core_sound(void);

__attribute__((export_name("cp_init"))) int cp_wasm_init(void) { return maze3d_core_init(); }
__attribute__((export_name("cp_reset"))) void cp_wasm_reset(void) { maze3d_core_reset(); }
__attribute__((export_name("cp_frame"))) void cp_wasm_frame(float dt, unsigned held, unsigned pressed) {
    maze3d_core_frame(dt, held, pressed);
}
__attribute__((export_name("cp_fb"))) const uint8_t *cp_wasm_fb(void) { return maze3d_core_fb(); }
__attribute__((export_name("cp_w"))) int cp_wasm_w(void) { return maze3d_core_w(); }
__attribute__((export_name("cp_h"))) int cp_wasm_h(void) { return maze3d_core_h(); }
__attribute__((export_name("cp_hash"))) unsigned cp_wasm_hash(void) { return maze3d_core_hash(); }
__attribute__((export_name("cp_sound"))) int cp_wasm_sound(void) { return maze3d_core_sound(); }
