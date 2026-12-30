/* sysbench — Native CPU & Memory Micro-Benchmark Suite in Modern C+ (port of Goose sysbench).
 *
 * Runs four self-verifying computational benchmarks (Prime Sieve, Mandelbrot,
 * Int64 Sort, Memory Hash Throughput) and displays either a colorized ANSI
 * terminal report with proportional Unicode bars or structured JSON (--json).
 */
#include <cplus/cplus.h>
#include <inttypes.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* ------------------------------------------------------------------ */
/* Goose stdlib hashing + splitmix64 RNG                               */
/* ------------------------------------------------------------------ */

static uint64_t sb_rotl(uint64_t x, int k) {
    return (x << k) | (x >> (64 - k));
}

static uint64_t sb_hash_mix(uint64_t x) {
    uint64_t h = x * 11400714819323198485ULL;
    h = h ^ (h >> 32);
    return h;
}

static uint64_t sb_hash_le64(const uint8_t *s, size_t at) {
    uint64_t w = 0;
    for (int k = 7; k >= 0; k--) w = (w << 8) | (uint64_t)s[at + (size_t)k];
    return w;
}

static uint64_t sb_hash_le32(const uint8_t *s, size_t at) {
    uint64_t w = 0;
    for (int k = 3; k >= 0; k--) w = (w << 8) | (uint64_t)s[at + (size_t)k];
    return w;
}

static uint64_t sb_hash_lanes(const uint8_t *s, size_t base, size_t n) {
    uint64_t h = (uint64_t)n * 11400714819323198485ULL;
    uint64_t g = h ^ 0x9E3779B97F4A7C15ULL;
    size_t i = 0;
    while (i < n - 24) {
        h = (h ^ sb_hash_le64(s, base + i)) * 11400714819323198485ULL;
        h = sb_rotl(h, 29);
        g = (g ^ sb_hash_le64(s, base + i + 8)) * 11400714819323198485ULL;
        g = sb_rotl(g, 29);
        i += 16;
    }
    h = h ^ sb_rotl(g, 31);
    while (i < n - 8) {
        h = (h ^ sb_hash_le64(s, base + i)) * 11400714819323198485ULL;
        h = sb_rotl(h, 29);
        i += 8;
    }
    h = (h ^ sb_hash_le64(s, base + n - 8)) * 11400714819323198485ULL;
    h = (h ^ (h >> 32)) * 15485907386658061715ULL;
    return h ^ (h >> 32);
}

static uint64_t sb_hash_range(const uint8_t *s, size_t base, size_t n) {
    if (n > 24) return sb_hash_lanes(s, base, n);
    uint64_t h = (uint64_t)n * 11400714819323198485ULL;
    uint64_t w = 0;
    if (n > 8) {
        size_t i = 0;
        while (i < n - 8) {
            h = (h ^ sb_hash_le64(s, base + i)) * 11400714819323198485ULL;
            h = sb_rotl(h, 29);
            i += 8;
        }
        w = sb_hash_le64(s, base + n - 8);
    } else if (n >= 4) {
        w = sb_hash_le32(s, base) | (sb_hash_le32(s, base + n - 4) << 32);
    } else if (n > 0) {
        w = (uint64_t)s[base] | ((uint64_t)s[base + (n >> 1)] << 8) |
            ((uint64_t)s[base + n - 1] << 16);
    }
    h = (h ^ w) * 11400714819323198485ULL;
    h = (h ^ (h >> 32)) * 15485907386658061715ULL;
    return h ^ (h >> 32);
}

static uint64_t sb_hash(const uint8_t *s, size_t n) {
    return sb_hash_range(s, 0, n);
}

static uint64_t sb_hash_combine(uint64_t seed, uint64_t h) {
    return seed ^ (h + 11400714819323198485ULL + (seed << 6) + (seed >> 2));
}

static uint64_t sb_rand_u64(uint64_t *state) {
    uint64_t next = *state + 11400714819323198485ULL;
    *state = next;
    uint64_t z = next;
    z = (z ^ (z >> 30)) * 13787848793156543929ULL;
    z = (z ^ (z >> 27)) * 10723151780598845931ULL;
    return z ^ (z >> 31);
}

static int64_t sb_rand_int(uint64_t *state, int64_t n) {
    uint64_t m = (uint64_t)n;
    uint64_t x = sb_rand_u64(state);
    if (x < m) {
        uint64_t t = ((~m) + 1ULL) % m;
        while (x < t) x = sb_rand_u64(state);
    }
    return (int64_t)(x % m);
}

static int64_t sb_rand_range(uint64_t *state, int64_t size) {
    return sb_rand_int(state, size);
}

static int64_t sb_clock_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000LL + (int64_t)ts.tv_nsec;
}

/* ------------------------------------------------------------------ */
/* Benchmark workloads                                                 */
/* ------------------------------------------------------------------ */

struct SbResult {
    char name[48];
    double elapsed_ms;
    double rate;
    char unit[24];
    uint64_t checksum;
};

static int64_t sb_bench_sieve(int64_t limit, double *elapsed_ms) {
    int64_t t0 = sb_clock_ns();
    uint8_t *is_comp = (uint8_t *)calloc((size_t)limit + 1, 1);
    if (!is_comp) {
        *elapsed_ms = 0.0;
        return 0;
    }
    int64_t count = 0;
    int64_t p = 2;
    while (p * p <= limit) {
        if (!is_comp[p]) {
            int64_t m = p * p;
            while (m <= limit) {
                is_comp[m] = 1;
                m += p;
            }
        }
        p++;
    }
    int64_t i = 2;
    while (i <= limit) {
        if (!is_comp[i]) count++;
        i++;
    }
    double dt = (double)(sb_clock_ns() - t0) / 1000000.0;
    free(is_comp);
    *elapsed_ms = dt;
    return count;
}

static int64_t sb_bench_mandelbrot(int64_t dim, int64_t max_iter, double *elapsed_ms) {
    int64_t t0 = sb_clock_ns();
    int64_t total_iters = 0;
    double inv_dim = 1.0 / (double)dim;
    for (int64_t py = 0; py < dim; py++) {
        double cy = -1.2 + 2.4 * ((double)py * inv_dim);
        for (int64_t px = 0; px < dim; px++) {
            double cx = -2.0 + 2.6 * ((double)px * inv_dim);
            double zx = 0.0;
            double zy = 0.0;
            int64_t it = 0;
            while (it < max_iter) {
                double zx2 = zx * zx;
                double zy2 = zy * zy;
                if (zx2 + zy2 > 4.0) break;
                zy = 2.0 * zx * zy + cy;
                zx = zx2 - zy2 + cx;
                it++;
            }
            total_iters += it;
        }
    }
    double dt = (double)(sb_clock_ns() - t0) / 1000000.0;
    *elapsed_ms = dt;
    return total_iters;
}

static void sb_quicksort(int64_t *a, int64_t lo, int64_t hi) {
    if (lo >= hi) return;
    int64_t pivot = a[(lo + hi) / 2];
    int64_t i = lo;
    int64_t j = hi;
    while (i <= j) {
        while (a[i] < pivot) i++;
        while (a[j] > pivot) j--;
        if (i <= j) {
            int64_t tmp = a[i];
            a[i] = a[j];
            a[j] = tmp;
            i++;
            j--;
        }
    }
    if (lo < j) sb_quicksort(a, lo, j);
    if (i < hi) sb_quicksort(a, i, hi);
}

static bool sb_bench_sort(int64_t n, uint64_t *checksum, double *elapsed_ms) {
    int64_t *xs = (int64_t *)malloc(sizeof(int64_t) * (size_t)n);
    if (!xs) {
        *elapsed_ms = 0.0;
        *checksum = 0;
        return false;
    }
    uint64_t rng = 0xCAFEBABE12345678ULL;
    for (int64_t i = 0; i < n; i++) xs[i] = sb_rand_range(&rng, 1000000000LL);
    int64_t t0 = sb_clock_ns();
    sb_quicksort(xs, 0, n - 1);
    double dt = (double)(sb_clock_ns() - t0) / 1000000.0;
    uint64_t acc = 0;
    bool ok = true;
    int64_t prev = xs[0];
    for (int64_t i = 0; i < n; i++) {
        if (xs[i] < prev) ok = false;
        prev = xs[i];
        if (i % 1024 == 0) {
            acc = sb_hash_combine(acc, sb_hash_mix((uint64_t)xs[i]));
        }
    }
    free(xs);
    *checksum = acc;
    *elapsed_ms = dt;
    return ok;
}

static void sb_bench_memhash(int64_t bytes_total, uint64_t *checksum, double *elapsed_ms) {
    uint8_t *buf = (uint8_t *)malloc((size_t)bytes_total);
    if (!buf) {
        *checksum = 0;
        *elapsed_ms = 0.0;
        return;
    }
    for (int64_t i = 0; i < bytes_total; i++) {
        buf[i] = (uint8_t)(((uint64_t)i * 131ULL + 17ULL) & 255ULL);
    }
    int64_t t0 = sb_clock_ns();
    uint64_t h = 0x9E3779B97F4A7C15ULL;
    int64_t chunk = 4096;
    int64_t pos = 0;
    while (pos + chunk <= bytes_total) {
        h = sb_hash_combine(h, sb_hash_range(buf, (size_t)pos, (size_t)chunk));
        pos += chunk;
    }
    double dt = (double)(sb_clock_ns() - t0) / 1000000.0;
    free(buf);
    *checksum = h;
    *elapsed_ms = dt;
}

static void sb_fmt_dec1(double v, char *out, size_t cap) {
    int64_t scaled = (int64_t)llround(v * 10.0);
    int64_t whole = scaled / 10;
    int64_t frac = scaled % 10;
    if (frac < 0) frac = -frac;
    snprintf(out, cap, "%lld.%lld", (long long)whole, (long long)frac);
}

static void sb_pad_right(const char *s, int width, char *out, size_t cap) {
    size_t n = strlen(s);
    size_t p = 0;
    for (size_t i = 0; i < n && p + 1 < cap; i++) out[p++] = s[i];
    while ((int)p < width && p + 1 < cap) out[p++] = ' ';
    out[p] = '\0';
}

static void sb_pad_left(const char *s, int width, char *out, size_t cap) {
    int n = (int)strlen(s);
    int spaces = width - n;
    size_t p = 0;
    while (spaces > 0 && p + 1 < cap) {
        out[p++] = ' ';
        spaces--;
    }
    for (size_t i = 0; s[i] && p + 1 < cap; i++) out[p++] = s[i];
    out[p] = '\0';
}

static char *sb_make_bar(double frac, int width, bool use_color, char *out, size_t cap) {
    double f = frac;
    if (f < 0.05) f = 0.05;
    if (f > 1.0) f = 1.0;
    int filled = (int)llround(f * (double)width);
    size_t p = 0;
    if (use_color) {
        const char *pre = "\x1b[38;2;80;220;180m";
        size_t n = strlen(pre);
        if (p + n < cap) {
            memcpy(out + p, pre, n);
            p += n;
        }
    }
    for (int i = 0; i < filled && p + 4 < cap; i++) {
        out[p++] = (char)0xE2;
        out[p++] = (char)0x96;
        out[p++] = (char)0x88;
    }
    if (use_color) {
        const char *mid = "\x1b[38;2;70;80;100m";
        size_t n = strlen(mid);
        if (p + n < cap) {
            memcpy(out + p, mid, n);
            p += n;
        }
    }
    int rem = width - filled;
    while (rem > 0 && p + 4 < cap) {
        out[p++] = (char)0xE2;
        out[p++] = (char)0x96;
        out[p++] = (char)0x91;
        rem--;
    }
    if (use_color) {
        const char *suf = "\x1b[0m";
        size_t n = strlen(suf);
        if (p + n < cap) {
            memcpy(out + p, suf, n);
            p += n;
        }
    }
    out[p] = '\0';
    return out;
}

static int sb_run_suite(bool quick, struct SbResult *results) {
    double ms = 0.0;
    int64_t sieve_n = quick ? 200000 : 2000000;
    int64_t primes = sb_bench_sieve(sieve_n, &ms);
    int64_t expected = quick ? 17984 : 148933;
    if (primes != expected) {
        fprintf(stderr, "prime sieve count mismatch: %lld\n", (long long)primes);
        return -1;
    }
    double sec = ms / 1000.0;
    if (sec < 0.0001) sec = 0.0001;
    snprintf(results[0].name, sizeof(results[0].name), "Prime Sieve (%lldK)",
             (long long)(sieve_n / 1000));
    results[0].elapsed_ms = ms;
    results[0].rate = ((double)sieve_n / 1000000.0) / sec;
    snprintf(results[0].unit, sizeof(results[0].unit), "M nums/s");
    results[0].checksum = (uint64_t)primes;

    int64_t mandel_dim = quick ? 256 : 512;
    int64_t mandel_iters = sb_bench_mandelbrot(mandel_dim, 80, &ms);
    sec = ms / 1000.0;
    if (sec < 0.0001) sec = 0.0001;
    snprintf(results[1].name, sizeof(results[1].name), "Mandelbrot (%lldx%lld)",
             (long long)mandel_dim, (long long)mandel_dim);
    results[1].elapsed_ms = ms;
    results[1].rate = ((double)mandel_iters / 1000000.0) / sec;
    snprintf(results[1].unit, sizeof(results[1].unit), "M iter/s");
    results[1].checksum = (uint64_t)mandel_iters;

    int64_t sort_n = quick ? 50000 : 250000;
    uint64_t sort_hash = 0;
    bool sort_ok = sb_bench_sort(sort_n, &sort_hash, &ms);
    if (!sort_ok) {
        fprintf(stderr, "sort invariant failed\n");
        return -1;
    }
    sec = ms / 1000.0;
    if (sec < 0.0001) sec = 0.0001;
    snprintf(results[2].name, sizeof(results[2].name), "Quicksort (%lldK i64)",
             (long long)(sort_n / 1000));
    results[2].elapsed_ms = ms;
    results[2].rate = ((double)sort_n / 1000000.0) / sec;
    snprintf(results[2].unit, sizeof(results[2].unit), "M keys/s");
    results[2].checksum = sort_hash;

    int64_t mem_mb = quick ? 2 : 8;
    uint64_t mem_hash = 0;
    sb_bench_memhash(mem_mb * 1024 * 1024, &mem_hash, &ms);
    sec = ms / 1000.0;
    if (sec < 0.0001) sec = 0.0001;
    snprintf(results[3].name, sizeof(results[3].name), "Mem Hash (%lld MB)", (long long)mem_mb);
    results[3].elapsed_ms = ms;
    results[3].rate = (double)mem_mb / sec;
    snprintf(results[3].unit, sizeof(results[3].unit), "MB/s");
    results[3].checksum = mem_hash;
    return 4;
}

static int sb_run_tests(void) {
    struct SbResult a[4];
    struct SbResult b[4];
    if (sb_run_suite(true, a) != 4) {
        fprintf(stderr, "expected 4 benchmark results\n");
        return 1;
    }
    if (a[0].checksum != 17984) {
        fprintf(stderr, "quick sieve count must be 17984\n");
        return 1;
    }
    if (a[1].checksum <= 100000) {
        fprintf(stderr, "mandelbrot iterations too low\n");
        return 1;
    }
    if (sb_run_suite(true, b) != 4) {
        fprintf(stderr, "expected 4 benchmark results\n");
        return 1;
    }
    if (a[2].checksum != b[2].checksum) {
        fprintf(stderr, "sort checksum must be deterministic\n");
        return 1;
    }
    if (a[3].checksum != b[3].checksum) {
        fprintf(stderr, "memhash checksum must be deterministic\n");
        return 1;
    }
    printf("PASS sysbench (4/4 micro-benchmarks verified)\n");
    printf("\n");
    return 0;
}

int main(int argc, char **argv) {
    bool quick = false;
    bool json_out = false;
    bool no_color = false;
    bool test_mode = false;
    bool show_help = false;

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--quick") == 0 || strcmp(a, "-q") == 0) quick = true;
        else if (strcmp(a, "--json") == 0) json_out = true;
        else if (strcmp(a, "--no-color") == 0) no_color = true;
        else if (strcmp(a, "--test") == 0) test_mode = true;
        else if (strcmp(a, "--help") == 0 || strcmp(a, "-h") == 0) show_help = true;
    }

    if (show_help) {
        printf("sysbench - Native Goose CPU & Memory Micro-Benchmark Suite\n\n\n");
        printf("Usage: sysbench [--quick] [--json] [--no-color] [--test] [--help]\n");
        printf("\n");
        return 0;
    }
    if (test_mode) return sb_run_tests();

    struct SbResult res[4];
    if (sb_run_suite(quick, res) != 4) return 1;

    if (json_out) {
        printf("{\"mode\":\"%s\",\"results\":[", quick ? "quick" : "full");
        printf("\n");
        for (int i = 0; i < 4; i++) {
            if (i > 0) {
                printf(",");
                printf("\n");
            }
            char ms_s[32], rate_s[32];
            sb_fmt_dec1(res[i].elapsed_ms, ms_s, sizeof(ms_s));
            sb_fmt_dec1(res[i].rate, rate_s, sizeof(rate_s));
            printf("{\"name\":\"%s\",\"elapsed_ms\":%s,\"rate\":%s,\"unit\":\"%s\"}",
                   res[i].name, ms_s, rate_s, res[i].unit);
            printf("\n");
        }
        printf("]}");
        printf("\n");
        printf("\n");
        return 0;
    }

    const char *c_title = no_color ? "" : "\x1b[1;38;2;110;210;255m";
    const char *c_dim = no_color ? "" : "\x1b[38;2;140;150;170m";
    const char *c_num = no_color ? "" : "\x1b[1;38;2;255;210;90m";
    const char *c_reset = no_color ? "" : "\x1b[0m";

    double max_ms = 0.1;
    double total_ms = 0.0;
    for (int i = 0; i < 4; i++) {
        if (res[i].elapsed_ms > max_ms) max_ms = res[i].elapsed_ms;
        total_ms += res[i].elapsed_ms;
    }

    printf("%s=== Goose Native SysBench (%s Suite) ===%s\n", c_title,
           quick ? "Quick" : "Full", c_reset);
    printf("\n");
    printf("%sWorkload                  Time (ms)   Throughput          Profile%s\n", c_dim,
           c_reset);
    printf("\n");
    printf("%s----------------------------------------------------------------------%s\n",
           c_dim, c_reset);
    printf("\n");

    for (int i = 0; i < 4; i++) {
        char name_col[64];
        char ms_s[32];
        char rate_str[64];
        char rate_col[80];
        char bar[512];
        sb_pad_right(res[i].name, 24, name_col, sizeof(name_col));
        sb_fmt_dec1(res[i].elapsed_ms, ms_s, sizeof(ms_s));
        char ms_col[64];
        sb_pad_left(ms_s, 8, ms_col, sizeof(ms_col));
        char rate_s[32];
        sb_fmt_dec1(res[i].rate, rate_s, sizeof(rate_s));
        snprintf(rate_str, sizeof(rate_str), "%s %s", rate_s, res[i].unit);
        sb_pad_left(rate_str, 17, rate_col, sizeof(rate_col));
        sb_make_bar(res[i].elapsed_ms / max_ms, 18, !no_color, bar, sizeof(bar));
        printf("%s  %s%s%s  %s  %s\n", name_col, c_num, ms_col, c_reset, rate_col, bar);
        printf("\n");
    }

    printf("%s----------------------------------------------------------------------%s\n",
           c_dim, c_reset);
    printf("\n");
    char total_s[32];
    sb_fmt_dec1(total_ms, total_s, sizeof(total_s));
    printf("Total elapsed: %s%s ms%s   All mathematical invariants verified.\n", c_num, total_s,
           c_reset);
    printf("\n");
    return 0;
}
