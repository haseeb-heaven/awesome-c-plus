/*
 * workload.cp — a deterministic CPU-bound C+ workload for trying cprof.
 *
 *   bash build.sh && ./dist/cprof-macos-arm64 run --tree --flamegraph /tmp/flame.svg -- ./workload 40
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <cplus/cplus.h>

__attribute__((noinline)) static uint64_t mix_hash(uint64_t n) {
    uint64_t s = 0x9e3779b97f4a7c15ULL;
    for (uint64_t i = 0; i < n; i++) {
        s ^= s >> 30;
        s *= 0xbf58476d1ce4e5b9ULL;
        s ^= s >> 27;
        s ^= i;
    }
    return s;
}

__attribute__((noinline)) static uint64_t fib(uint64_t n) {
    if (n < 2) return n;
    return fib(n - 1) + fib(n - 2);
}

__attribute__((noinline)) static uint64_t insertion_sort(unsigned *a, int n) {
    for (int i = 1; i < n; i++) {
        unsigned key = a[i];
        int j = i - 1;
        while (j >= 0 && a[j] > key) {
            a[j + 1] = a[j];
            j--;
        }
        a[j + 1] = key;
    }
    uint64_t sum = 0;
    for (int i = 0; i < n; i++) sum += a[i];
    return sum;
}

int main(int argc, char **argv) {
    int rounds = argc > 1 ? atoi(argv[1]) : 25;
    unsigned buf[512];
    uint64_t acc = 0;
    for (int i = 0; i < 512; i++) buf[i] = (unsigned)(i * 2654435761u) % 4099u;
    for (int r = 0; r < rounds; r++) {
        acc ^= mix_hash(200000);
        acc ^= fib(23);
        buf[0] = (unsigned)(acc & 4095u);
        acc += insertion_sort(buf, 512);
    }
    printf("%llu\n", (unsigned long long)acc);
    return 0;
}
