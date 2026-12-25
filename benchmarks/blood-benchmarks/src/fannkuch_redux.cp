/* CLBG fannkuch-redux — strict 1:1 port of benches/clbg-kernels/fannkuch-redux.
 * Fixed-size arrays hold N <= 4096 (the benchmark default is N = 10). */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "cplus/cplus.h"

#define MAX_N 4096ULL

int main(int argc, char **argv) {
    uint64_t n = (argc > 1) ? strtoull(argv[1], NULL, 10) : 10ULL;
    if (n == 0 || n > MAX_N) {
        fprintf(stderr, "error: N out of range (max %llu): %llu\n", (unsigned long long)MAX_N, (unsigned long long)n);
        return 2;
    }
    uint64_t perm[MAX_N], perm1[MAX_N], count[MAX_N];
    for (uint64_t k = 0; k < n; k++) {
        perm[k] = 0;
        perm1[k] = k;
        count[k] = 0;
    }

    int64_t max_flips = 0;
    uint64_t perm_count = 0;
    int64_t checksum = 0;
    uint64_t r = n;

    for (;;) {
        while (r != 1) {
            count[r - 1] = r;
            r--;
        }
        for (uint64_t i = 0; i < n; i++) perm[i] = perm1[i];
        int64_t flips = 0;
        for (;;) {
            uint64_t k = perm[0];
            if (k == 0) break;
            uint64_t k2 = (k + 1) >> 1;
            for (uint64_t i = 0; i < k2; i++) {
                uint64_t tmp = perm[i];
                perm[i] = perm[k - i];
                perm[k - i] = tmp;
            }
            flips++;
        }
        if (flips > max_flips) max_flips = flips;
        if ((perm_count & 1) == 0) checksum += flips;
        else checksum -= flips;

        for (;;) {
            if (r == n) {
                printf("%lld\nPfannkuchen(%llu) = %lld\n",
                       (long long)checksum, (unsigned long long)n, (long long)max_flips);
                return 0;
            }
            uint64_t perm0 = perm1[0];
            uint64_t i = 0;
            while (i < r) {
                uint64_t j = i + 1;
                perm1[i] = perm1[j];
                i = j;
            }
            perm1[r] = perm0;
            count[r]--;
            if (count[r] > 0) break;
            r++;
        }
        perm_count++;
    }
}
