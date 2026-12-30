/*
 * neon_breakout_wasm.c — WebAssembly wrapper for neon-breakout.
 * Exports: cp_init(), cp_reset(), cp_frame(dt, held, pressed), cp_fb(),
 *          cp_w(), cp_h(), cp_hash(), cp_sound(), cp_score().
 */
#include <stdint.h>
#include <string.h>
#include "game_keys.h"

#define main cp_native_main
#include CP_LOWERED_SOURCE
#undef main

int nb_core_init(void);
void nb_core_reset(void);
void nb_core_frame(float dt, unsigned held, unsigned pressed);
const uint8_t *nb_core_fb(void);
int nb_core_w(void);
int nb_core_h(void);
unsigned nb_core_hash(void);
int nb_core_sound(void);
int nb_core_score(void);

__attribute__((export_name("cp_init"))) int cp_wasm_init(void) { return nb_core_init(); }
__attribute__((export_name("cp_reset"))) void cp_wasm_reset(void) { nb_core_reset(); }
__attribute__((export_name("cp_frame"))) void cp_wasm_frame(float dt, unsigned held, unsigned pressed) {
    nb_core_frame(dt, held, pressed);
}
__attribute__((export_name("cp_fb"))) const uint8_t *cp_wasm_fb(void) { return nb_core_fb(); }
__attribute__((export_name("cp_w"))) int cp_wasm_w(void) { return nb_core_w(); }
__attribute__((export_name("cp_h"))) int cp_wasm_h(void) { return nb_core_h(); }
__attribute__((export_name("cp_hash"))) unsigned cp_wasm_hash(void) { return nb_core_hash(); }
__attribute__((export_name("cp_sound"))) int cp_wasm_sound(void) { return nb_core_sound(); }
__attribute__((export_name("cp_score"))) int cp_wasm_score(void) { return nb_core_score(); }
