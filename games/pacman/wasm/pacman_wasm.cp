/*
 * pacman_wasm.c — WebAssembly wrapper for pacman.
 * Exports: cp_init(), cp_reset(), cp_frame(dt, held, pressed), cp_fb(),
 *          cp_w(), cp_h(), cp_hash(), cp_sound().
 */
#include <stdint.h>
#include <string.h>
#include "game_keys.h"

#define main cp_native_main
#include CP_LOWERED_SOURCE
#undef main

int pac_core_init(void);
void pac_core_reset(void);
void pac_core_frame(float dt, unsigned held, unsigned pressed);
const uint8_t *pac_core_fb(void);
int pac_core_w(void);
int pac_core_h(void);
unsigned pac_core_hash(void);
int pac_core_sound(void);
int pac_core_score(void);
int pac_core_state(void);

__attribute__((export_name("cp_init"))) int cp_wasm_init(void) { return pac_core_init(); }
__attribute__((export_name("cp_reset"))) void cp_wasm_reset(void) { pac_core_reset(); }
__attribute__((export_name("cp_frame"))) void cp_wasm_frame(float dt, unsigned held, unsigned pressed) {
    pac_core_frame(dt, held, pressed);
}
__attribute__((export_name("cp_fb"))) const uint8_t *cp_wasm_fb(void) { return pac_core_fb(); }
__attribute__((export_name("cp_w"))) int cp_wasm_w(void) { return pac_core_w(); }
__attribute__((export_name("cp_h"))) int cp_wasm_h(void) { return pac_core_h(); }
__attribute__((export_name("cp_hash"))) unsigned cp_wasm_hash(void) { return pac_core_hash(); }
__attribute__((export_name("cp_sound"))) int cp_wasm_sound(void) { return pac_core_sound(); }
__attribute__((export_name("cp_score"))) int cp_wasm_score(void) { return pac_core_score(); }
__attribute__((export_name("cp_state"))) int cp_wasm_state(void) { return pac_core_state(); }
