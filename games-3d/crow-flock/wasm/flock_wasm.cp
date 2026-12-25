/*
 * flock_wasm.cp — freestanding WebAssembly build of flock_core.h.
 * Compiled with: clang --target=wasm32 -nostdlib (see build.sh).
 * Exports: flock_init(n, seed), flock_step(dt), flock_hash(), flock_avg_neighbors(),
 * flock_pair_checks(), flock_arena_used(). The state hash matches the native
 * binary for the same seed and step count (verified by tests/crow-flock).
 */
#include "../src/flock_core.h"

#ifdef __wasm__
void *memset(void *dst, int c, size_t n) {
    unsigned char *d = (unsigned char *)dst;
    for (size_t i = 0; i < n; i++) d[i] = (unsigned char)c;
    return dst;
}
#endif

static Flock g_flock;
static Arena g_arena;
static uint8_t g_buf[ARENA_CAP];

__attribute__((export_name("flock_init"))) int wasm_flock_init(int n, unsigned int seed) {
    arena_attach(&g_arena, g_buf, ARENA_CAP);
    flock_init(&g_flock, n, seed);
    return g_flock.n;
}
__attribute__((export_name("flock_step"))) void wasm_flock_step(float dt) {
    flock_step(&g_flock, &g_arena, dt, 0);
}
__attribute__((export_name("flock_hash"))) unsigned int wasm_flock_hash(void) { return flock_state_hash(&g_flock); }
__attribute__((export_name("flock_avg_neighbors"))) float wasm_avg_neighbors(void) { return g_flock.avg_neighbors; }
__attribute__((export_name("flock_pair_checks"))) unsigned int wasm_pair_checks(void) { return g_flock.pair_checks; }
__attribute__((export_name("flock_arena_used"))) unsigned int wasm_arena_used(void) { return (unsigned int)g_arena.used; }
