/*
 * burn.cp — deterministic CPU-burn fixture for the cprof test-suite.
 *
 * Two workloads with a known 2:1 time ratio:
 *   work_alpha -> burn_leaf_a  (called 8 times per round, heavier inner loop)
 *   work_beta  -> burn_leaf_b  (called 4 times per round, lighter inner loop)
 *
 * Usage: burn [rounds]      (default 12 ≈ 0.7 s on an Apple Silicon Mac)
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <cplus/cplus.h>

__attribute__((noinline)) static uint64_t burn_leaf_a(uint64_t n) {
    uint64_t s = 0;
    for (uint64_t i = 0; i < n; i++) {
        s += i * i ^ (s >> 3);
    }
    return s;
}

__attribute__((noinline)) static uint64_t burn_leaf_b(uint64_t n) {
    uint64_t s = 1;
    for (uint64_t i = 0; i < n; i++) {
        s = s * 6364136223846793005ULL + 1442695040888963407ULL;
    }
    return s;
}

__attribute__((noinline)) static uint64_t work_alpha(uint64_t n) {
    uint64_t s = 0;
    for (int k = 0; k < 8; k++) s += burn_leaf_a(n);
    return s;
}

__attribute__((noinline)) static uint64_t work_beta(uint64_t n) {
    uint64_t s = 0;
    for (int k = 0; k < 4; k++) s += burn_leaf_b(n);
    return s;
}

int main(int argc, char **argv) {
    long rounds = argc > 1 ? atol(argv[1]) : 12;
    volatile uint64_t acc = 0;
    for (long r = 0; r < rounds; r++) {
        acc += work_alpha(400000);
        acc += work_beta(400000);
    }
    printf("%llu\n", (unsigned long long)acc);
    return 0;
}
