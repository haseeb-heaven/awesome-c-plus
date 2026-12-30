/*
 * super_goose_wasm.c — WebAssembly wrapper for super-goose.
 * Exports: cp_init(), cp_reset(), cp_frame(dt, held, pressed), cp_fb(),
 *          cp_w(), cp_h(), cp_hash(), cp_sound(), cp_score(), cp_world().
 */
#include <stdint.h>
#include <string.h>
#include "game_keys.h"

#define main cp_native_main
#include CP_LOWERED_SOURCE
#undef main

int sg_core_init(void);
void sg_core_reset(void);
void sg_core_frame(float dt, unsigned held, unsigned pressed);
const uint8_t *sg_core_fb(void);
int sg_core_w(void);
int sg_core_h(void);
unsigned sg_core_hash(void);
int sg_core_sound(void);
int sg_core_score(void);
int sg_core_world(void);

__attribute__((export_name("cp_init"))) int cp_wasm_init(void) { return sg_core_init(); }
__attribute__((export_name("cp_reset"))) void cp_wasm_reset(void) { sg_core_reset(); }
__attribute__((export_name("cp_frame"))) void cp_wasm_frame(float dt, unsigned held, unsigned pressed) {
    sg_core_frame(dt, held, pressed);
}
__attribute__((export_name("cp_fb"))) const uint8_t *cp_wasm_fb(void) { return sg_core_fb(); }
__attribute__((export_name("cp_w"))) int cp_wasm_w(void) { return sg_core_w(); }
__attribute__((export_name("cp_h"))) int cp_wasm_h(void) { return sg_core_h(); }
__attribute__((export_name("cp_hash"))) unsigned cp_wasm_hash(void) { return sg_core_hash(); }
__attribute__((export_name("cp_sound"))) int cp_wasm_sound(void) { return sg_core_sound(); }
__attribute__((export_name("cp_score"))) int cp_wasm_score(void) { return sg_core_score(); }
__attribute__((export_name("cp_world"))) int cp_wasm_world(void) { return sg_core_world(); }
