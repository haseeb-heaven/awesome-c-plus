/* rapidhash V3 latency-chain hash benchmark — C+ driver.
 * Mirrors benches/smhasher3-hash/{c/main.c,blood/main.blood} in anomalyco/blood-benchmarks:
 *   smhasher3_hash verify
 *   smhasher3_hash bench <len_bytes> <iters>
 * In bench mode each iteration feeds the previous hash h back as both the seed
 * and the buffer offset (h & 255), so independent hashes cannot overlap. */
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cplus/cplus.h"
#include "rapidhash_cp.h"

static void make_buf(uint8_t *buf, uint64_t len) {
    uint8_t tile[4096];
    for (uint64_t j = 0; j < 4096; j++) {
        tile[j] = (uint8_t)((j * 131u + 17u) & 0xffu);
    }
    uint64_t full = len >> 12;
    for (uint64_t k = 0; k < full; k++) {
        memcpy(buf + (k << 12), tile, 4096);
    }
    uint64_t rem = len & 4095u;
    if (rem > 0) {
        memcpy(buf + (full << 12), tile, rem);
    }
}

static int run_verify(void) {
    const uint64_t max_len = 1048576;
    uint8_t *buf = (uint8_t *)malloc(max_len);
    if (buf == NULL) return 1;
    make_buf(buf, max_len);
    const uint64_t seeds[3] = {0ULL, 1ULL, 0x9e3779b97f4a7c15ULL};
    const uint64_t extras[2] = {65536, 1048576};
    uint64_t xor_all = 0;
    uint64_t sum_all = 0;

    for (int si = 0; si < 3; si++) {
        uint64_t seed = seeds[si];
        for (uint64_t n = 0; n <= 4096; n++) {
            uint64_t h = rapidhash_with_seed(buf, n, seed);
            xor_all ^= h;
            sum_all += h;
            if (n <= 256) {
                printf("s=%016" PRIx64 " n=%llu h=%016" PRIx64 "\n", seed, (unsigned long long)n, h);
            }
        }
        for (int ei = 0; ei < 2; ei++) {
            uint64_t n = extras[ei];
            uint64_t h = rapidhash_with_seed(buf, n, seed);
            xor_all ^= h;
            sum_all += h;
            printf("s=%016" PRIx64 " n=%llu h=%016" PRIx64 "\n", seed, (unsigned long long)n, h);
        }
    }
    printf("xor=%016" PRIx64 " sum=%016" PRIx64 "\n", xor_all, sum_all);
    free(buf);
    return 0;
}

static int run_bench(uint64_t len, uint64_t iters) {
    uint8_t *buf = (uint8_t *)malloc(len + 256);
    if (buf == NULL) return 1;
    make_buf(buf, len + 256);
    uint64_t h = 0x123456789abcdef0ULL;
    for (uint64_t it = 0; it < iters; it++) {
        uint64_t off = h & 255u;
        h = rapidhash_with_seed(buf + off, len, h);
    }
    printf("%016" PRIx64 "\n", h);
    free(buf);
    return 0;
}

static int parse_u64(const char *s, uint64_t *out) {
    if (s == NULL) return 0;
    const char *p = s;
    if (*p < '0' || *p > '9') return 0;
    uint64_t v = 0;
    while (*p != '\0') {
        if (*p < '0' || *p > '9') return 0;
        uint64_t d = (uint64_t)(*p - '0');
        if (v > (UINT64_MAX - d) / 10) return 0;
        v = v * 10 + d;
        p++;
    }
    *out = v;
    return 1;
}

int main(int argc, char **argv) {
    const char *a1 = argc > 1 ? *(argv + 1) : "";
    const char *a2 = argc > 2 ? *(argv + 2) : "";
    const char *a3 = argc > 3 ? *(argv + 3) : "";
    if (argc >= 2 && strcmp(a1, "verify") == 0) return run_verify();
    if (argc >= 4 && strcmp(a1, "bench") == 0) {
        uint64_t len = 0, iters = 0;
        if (!parse_u64(a2, &len) || !parse_u64(a3, &iters) || iters == 0) {
            fprintf(stderr, "usage: smhasher3_hash bench <len_bytes> <iters>\n");
            return 2;
        }
        return run_bench(len, iters);
    }
    fprintf(stderr, "usage: smhasher3_hash verify | bench <len_bytes> <iters>\n");
    return 2;
}
