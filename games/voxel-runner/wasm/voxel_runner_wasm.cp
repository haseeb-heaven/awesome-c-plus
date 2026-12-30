/*
 * voxel_runner_wasm.c — WebAssembly wrapper for voxel-runner.
 * Exports: cp_init(), cp_reset(), cp_frame(dt, held, pressed), cp_fb(),
 *          cp_w(), cp_h(), cp_hash(), cp_sound(), cp_score().
 */
#include <stdint.h>
#include <string.h>
#include "game_keys.h"

#define main cp_native_main
#include CP_LOWERED_SOURCE
#undef main

int vr_core_init(void);
void vr_core_reset(void);
void vr_core_frame(float dt, unsigned held, unsigned pressed);
const uint8_t *vr_core_fb(void);
int vr_core_w(void);
int vr_core_h(void);
unsigned vr_core_hash(void);
int vr_core_sound(void);
int vr_core_score(void);

__attribute__((export_name("cp_init"))) int cp_wasm_init(void) { return vr_core_init(); }
__attribute__((export_name("cp_reset"))) void cp_wasm_reset(void) { vr_core_reset(); }
__attribute__((export_name("cp_frame"))) void cp_wasm_frame(float dt, unsigned held, unsigned pressed) {
    vr_core_frame(dt, held, pressed);
}
__attribute__((export_name("cp_fb"))) const uint8_t *cp_wasm_fb(void) { return vr_core_fb(); }
__attribute__((export_name("cp_w"))) int cp_wasm_w(void) { return vr_core_w(); }
__attribute__((export_name("cp_h"))) int cp_wasm_h(void) { return vr_core_h(); }
__attribute__((export_name("cp_hash"))) unsigned cp_wasm_hash(void) { return vr_core_hash(); }
__attribute__((export_name("cp_sound"))) int cp_wasm_sound(void) { return vr_core_sound(); }
__attribute__((export_name("cp_score"))) int cp_wasm_score(void) { return vr_core_score(); }
