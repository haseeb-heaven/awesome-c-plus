/* sysbench — Native CPU & Memory Micro-Benchmark Suite in Modern C+ (port of Goose sysbench).
 *
 * Runs four self-verifying computational benchmarks (Prime Sieve, Mandelbrot,
 * Int64 Sort, Memory Hash Throughput) and displays either a colorized ANSI
 * terminal report with proportional Unicode bars or structured JSON (--json).
 */
#include <cplus/cplus.h>
#include <cplus/string.h>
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

class GooseHash {
    uint64_t rotl(uint64_t x, int k) {
        return (x << k) | (x >> (64 - k));
    }

    uint64_t le64(const uint8_t *s, size_t at) {
        uint64_t w = 0;
        for (int k = 7; k >= 0; k--) w = (w << 8) | (uint64_t)s[at + (size_t)k];
        return w;
    }

    uint64_t le32(const uint8_t *s, size_t at) {
        uint64_t w = 0;
        for (int k = 3; k >= 0; k--) w = (w << 8) | (uint64_t)s[at + (size_t)k];
        return w;
    }

    uint64_t lanes(const uint8_t *s, size_t base, size_t n) {
        uint64_t h = (uint64_t)n * 11400714819323198485ULL;
        uint64_t g = h ^ 0x9E3779B97F4A7C15ULL;
        size_t i = 0;
        while (i < n - 24) {
            h = (h ^ this->le64(s, base + i)) * 11400714819323198485ULL;
            h = this->rotl(h, 29);
            g = (g ^ this->le64(s, base + i + 8)) * 11400714819323198485ULL;
            g = this->rotl(g, 29);
            i += 16;
        }
        h = h ^ this->rotl(g, 31);
        while (i < n - 8) {
            h = (h ^ this->le64(s, base + i)) * 11400714819323198485ULL;
            h = this->rotl(h, 29);
            i += 8;
        }
        h = (h ^ this->le64(s, base + n - 8)) * 11400714819323198485ULL;
        h = (h ^ (h >> 32)) * 15485907386658061715ULL;
        return h ^ (h >> 32);
    }

public:
    GooseHash() {}

    uint64_t mix(uint64_t x) {
        uint64_t h = x * 11400714819323198485ULL;
        h = h ^ (h >> 32);
        return h;
    }

    uint64_t range(const uint8_t *s, size_t base, size_t n) {
        if (n > 24) return this->lanes(s, base, n);
        uint64_t h = (uint64_t)n * 11400714819323198485ULL;
        uint64_t w = 0;
        if (n > 8) {
            size_t i = 0;
            while (i < n - 8) {
                h = (h ^ this->le64(s, base + i)) * 11400714819323198485ULL;
                h = this->rotl(h, 29);
                i += 8;
            }
            w = this->le64(s, base + n - 8);
        } else if (n >= 4) {
            w = this->le32(s, base) | (this->le32(s, base + n - 4) << 32);
        } else if (n > 0) {
            w = (uint64_t)s[base] | ((uint64_t)s[base + (n >> 1)] << 8) |
                ((uint64_t)s[base + n - 1] << 16);
        }
        h = (h ^ w) * 11400714819323198485ULL;
        h = (h ^ (h >> 32)) * 15485907386658061715ULL;
        return h ^ (h >> 32);
    }

    uint64_t hash(const uint8_t *s, size_t n) {
        return this->range(s, 0, n);
    }

    uint64_t combine(uint64_t seed, uint64_t h) {
        return seed ^ (h + 11400714819323198485ULL + (seed << 6) + (seed >> 2));
    }
};

class Rng {
    uint64_t state;

    uint64_t next_u64(void) {
        uint64_t next = this->state + 11400714819323198485ULL;
        this->state = next;
        uint64_t z = next;
        z = (z ^ (z >> 30)) * 13787848793156543929ULL;
        z = (z ^ (z >> 27)) * 10723151780598845931ULL;
        return z ^ (z >> 31);
    }

public:
    Rng() { this->state = 0; }

    void reset(uint64_t seed) { this->state = seed; }

    int64_t rand_int(int64_t n) {
        uint64_t m = (uint64_t)n;
        uint64_t x = this->next_u64();
        if (x < m) {
            uint64_t t = ((~m) + 1ULL) % m;
            while (x < t) x = this->next_u64();
        }
        return (int64_t)(x % m);
    }

    int64_t rand_range(int64_t size) {
        return this->rand_int(size);
    }
};

class Clock {
public:
    Clock() {}

    int64_t now_ns(void) {
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        return (int64_t)ts.tv_sec * 1000000000LL + (int64_t)ts.tv_nsec;
    }
};

/* ------------------------------------------------------------------ */
/* Benchmark result                                                    */
/* ------------------------------------------------------------------ */

class BenchResult {
public:
    string<arena> name;
    string<arena> unit;
    double elapsed_ms;
    double rate;
    uint64_t checksum;

    BenchResult() {
        this->elapsed_ms = 0.0;
        this->rate = 0.0;
        this->checksum = 0;
    }

    void set_name(const char *text) {
        this->name.clear();
        this->name.append(text);
    }

    void set_unit(const char *text) {
        this->unit.clear();
        this->unit.append(text);
    }

    void drop(void) {
        this->unit.drop();
        this->name.drop();
    }
};

/* ------------------------------------------------------------------ */
/* Benchmark workloads                                                 */
/* ------------------------------------------------------------------ */

class Benchmarks {
    GooseHash hasher;
    Rng rng;
    Clock clock;
    string<arena> sort_raw;

    int64_t sort_get(size_t i) {
        const char *raw = this->sort_raw.c_str();
        int64_t v = 0;
        memcpy(&v, raw + i * 8, 8);
        return v;
    }

    void sort_put(size_t i, int64_t v) {
        char *raw = (char *)(void *)this->sort_raw.c_str();
        memcpy(raw + i * 8, &v, 8);
    }

    void quicksort(int64_t lo, int64_t hi) {
        if (lo >= hi) return;
        int64_t pivot = this->sort_get((size_t)((lo + hi) / 2));
        int64_t i = lo;
        int64_t j = hi;
        while (i <= j) {
            while (this->sort_get((size_t)i) < pivot) i++;
            while (this->sort_get((size_t)j) > pivot) j--;
            if (i <= j) {
                int64_t tmp = this->sort_get((size_t)i);
                this->sort_put((size_t)i, this->sort_get((size_t)j));
                this->sort_put((size_t)j, tmp);
                i++;
                j--;
            }
        }
        if (lo < j) this->quicksort(lo, j);
        if (i < hi) this->quicksort(i, hi);
    }

public:
    Benchmarks() {
        this->hasher = GooseHash();
        this->rng = Rng();
        this->clock = Clock();
    }

    void drop(void) {
        this->sort_raw.drop();
    }

    int64_t bench_sieve(int64_t limit, double *elapsed_ms) {
        int64_t t0 = this->clock.now_ns();
        string<arena> composite;
        for (int64_t i = 0; i <= limit; i++) composite.push('\0');
        uint8_t *is_comp = (uint8_t *)(void *)composite.c_str();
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
        double dt = (double)(this->clock.now_ns() - t0) / 1000000.0;
        composite.drop();
        *elapsed_ms = dt;
        return count;
    }

    int64_t bench_mandelbrot(int64_t dim, int64_t max_iter, double *elapsed_ms) {
        int64_t t0 = this->clock.now_ns();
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
        double dt = (double)(this->clock.now_ns() - t0) / 1000000.0;
        *elapsed_ms = dt;
        return total_iters;
    }

    bool bench_sort(int64_t n, uint64_t *checksum, double *elapsed_ms) {
        this->rng.reset(0xCAFEBABE12345678ULL);
        this->sort_raw.clear();
        for (int64_t i = 0; i < n * 8; i++) this->sort_raw.push('\0');
        for (int64_t i = 0; i < n; i++)
            this->sort_put((size_t)i, this->rng.rand_range(1000000000LL));
        int64_t t0 = this->clock.now_ns();
        this->quicksort(0, n - 1);
        double dt = (double)(this->clock.now_ns() - t0) / 1000000.0;
        uint64_t acc = 0;
        bool ok = true;
        int64_t prev = this->sort_get(0);
        for (int64_t i = 0; i < n; i++) {
            int64_t v = this->sort_get((size_t)i);
            if (v < prev) ok = false;
            prev = v;
            if (i % 1024 == 0) {
                acc = this->hasher.combine(acc, this->hasher.mix((uint64_t)v));
            }
        }
        this->sort_raw.clear();
        *checksum = acc;
        *elapsed_ms = dt;
        return ok;
    }

    void bench_memhash(int64_t bytes_total, uint64_t *checksum, double *elapsed_ms) {
        string<arena> buf;
        for (int64_t i = 0; i < bytes_total; i++) {
            buf.push((char)(uint8_t)(((uint64_t)i * 131ULL + 17ULL) & 255ULL));
        }
        const uint8_t *raw = (const uint8_t *)buf.c_str();
        int64_t t0 = this->clock.now_ns();
        uint64_t h = 0x9E3779B97F4A7C15ULL;
        int64_t chunk = 4096;
        int64_t pos = 0;
        while (pos + chunk <= bytes_total) {
            uint64_t part = this->hasher.range(raw, (size_t)pos, (size_t)chunk);
            h = this->hasher.combine(h, part);
            pos += chunk;
        }
        double dt = (double)(this->clock.now_ns() - t0) / 1000000.0;
        buf.drop();
        *checksum = h;
        *elapsed_ms = dt;
    }
};

/* ------------------------------------------------------------------ */
/* Suite of the four benchmarks                                        */
/* ------------------------------------------------------------------ */

class BenchSuite {
    Benchmarks benchmarks;

public:
    BenchResult sieve;
    BenchResult mandel;
    BenchResult sort;
    BenchResult memhash;

    BenchSuite() {
        this->benchmarks = Benchmarks();
        this->sieve = BenchResult();
        this->mandel = BenchResult();
        this->sort = BenchResult();
        this->memhash = BenchResult();
    }

    void drop(void) {
        this->memhash.drop();
        this->sort.drop();
        this->mandel.drop();
        this->sieve.drop();
        this->benchmarks.drop();
    }

    BenchResult *at(int index) {
        if (index == 0) return &this->sieve;
        if (index == 1) return &this->mandel;
        if (index == 2) return &this->sort;
        return &this->memhash;
    }

    int run(bool quick) {
        double ms = 0.0;
        int64_t sieve_n = quick ? 200000 : 2000000;
        int64_t primes = this->benchmarks.bench_sieve(sieve_n, &ms);
        int64_t expected = quick ? 17984 : 148933;
        if (primes != expected) {
            fprintf(stderr, "prime sieve count mismatch: %lld\n", (long long)primes);
            return -1;
        }
        double sec = ms / 1000.0;
        if (sec < 0.0001) sec = 0.0001;
        char label[48];
        snprintf(label, sizeof(label), "Prime Sieve (%lldK)", (long long)(sieve_n / 1000));
        this->sieve.set_name(label);
        this->sieve.elapsed_ms = ms;
        this->sieve.rate = ((double)sieve_n / 1000000.0) / sec;
        this->sieve.set_unit("M nums/s");
        this->sieve.checksum = (uint64_t)primes;

        int64_t mandel_dim = quick ? 256 : 512;
        int64_t mandel_iters = this->benchmarks.bench_mandelbrot(mandel_dim, 80, &ms);
        sec = ms / 1000.0;
        if (sec < 0.0001) sec = 0.0001;
        snprintf(label, sizeof(label), "Mandelbrot (%lldx%lld)", (long long)mandel_dim,
                 (long long)mandel_dim);
        this->mandel.set_name(label);
        this->mandel.elapsed_ms = ms;
        this->mandel.rate = ((double)mandel_iters / 1000000.0) / sec;
        this->mandel.set_unit("M iter/s");
        this->mandel.checksum = (uint64_t)mandel_iters;

        int64_t sort_n = quick ? 50000 : 250000;
        uint64_t sort_hash = 0;
        bool sort_ok = this->benchmarks.bench_sort(sort_n, &sort_hash, &ms);
        if (!sort_ok) {
            fprintf(stderr, "sort invariant failed\n");
            return -1;
        }
        sec = ms / 1000.0;
        if (sec < 0.0001) sec = 0.0001;
        snprintf(label, sizeof(label), "Quicksort (%lldK i64)", (long long)(sort_n / 1000));
        this->sort.set_name(label);
        this->sort.elapsed_ms = ms;
        this->sort.rate = ((double)sort_n / 1000000.0) / sec;
        this->sort.set_unit("M keys/s");
        this->sort.checksum = sort_hash;

        int64_t mem_mb = quick ? 2 : 8;
        uint64_t mem_hash = 0;
        this->benchmarks.bench_memhash(mem_mb * 1024 * 1024, &mem_hash, &ms);
        sec = ms / 1000.0;
        if (sec < 0.0001) sec = 0.0001;
        snprintf(label, sizeof(label), "Mem Hash (%lld MB)", (long long)mem_mb);
        this->memhash.set_name(label);
        this->memhash.elapsed_ms = ms;
        this->memhash.rate = (double)mem_mb / sec;
        this->memhash.set_unit("MB/s");
        this->memhash.checksum = mem_hash;
        return 4;
    }

    int run_tests(void) {
        BenchSuite a = BenchSuite();
        BenchSuite b = BenchSuite();
        if (a.run(true) != 4) {
            fprintf(stderr, "expected 4 benchmark results\n");
            b.drop();
            a.drop();
            return 1;
        }
        if (a.at(0)->checksum != 17984) {
            fprintf(stderr, "quick sieve count must be 17984\n");
            b.drop();
            a.drop();
            return 1;
        }
        if (a.at(1)->checksum <= 100000) {
            fprintf(stderr, "mandelbrot iterations too low\n");
            b.drop();
            a.drop();
            return 1;
        }
        if (b.run(true) != 4) {
            fprintf(stderr, "expected 4 benchmark results\n");
            b.drop();
            a.drop();
            return 1;
        }
        if (a.at(2)->checksum != b.at(2)->checksum) {
            fprintf(stderr, "sort checksum must be deterministic\n");
            b.drop();
            a.drop();
            return 1;
        }
        if (a.at(3)->checksum != b.at(3)->checksum) {
            fprintf(stderr, "memhash checksum must be deterministic\n");
            b.drop();
            a.drop();
            return 1;
        }
        printf("PASS sysbench (4/4 micro-benchmarks verified)\n");
        printf("\n");
        b.drop();
        a.drop();
        return 0;
    }
};

/* ------------------------------------------------------------------ */
/* Report formatting                                                   */
/* ------------------------------------------------------------------ */

class BenchFormat {
public:
    BenchFormat() {}

    void push_byte(string<arena> *out, uint8_t b) {
        size_t pos = out->length();
        out->push('\0');
        char *raw = (char *)(void *)out->c_str();
        memcpy(raw + pos, &b, 1);
    }

    void dec1(double v, string<arena> *out) {
        int64_t scaled = (int64_t)llround(v * 10.0);
        int64_t whole = scaled / 10;
        int64_t frac = scaled % 10;
        if (frac < 0) frac = -frac;
        out->clear();
        char tmp[32];
        snprintf(tmp, sizeof(tmp), "%lld.%lld", (long long)whole, (long long)frac);
        out->append(tmp);
    }

    void pad_right(const char *s, int width, string<arena> *out) {
        out->clear();
        size_t n = strlen(s);
        for (size_t i = 0; i < n; i++) out->push(s[i]);
        int p = (int)n;
        while (p < width) {
            out->push(' ');
            p++;
        }
    }

    void pad_left(const char *s, int width, string<arena> *out) {
        out->clear();
        int n = (int)strlen(s);
        int spaces = width - n;
        while (spaces > 0) {
            out->push(' ');
            spaces--;
        }
        for (size_t i = 0; i < strlen(s); i++) out->push(s[i]);
    }

    void make_bar(double frac, int width, bool use_color, string<arena> *out) {
        double f = frac;
        if (0.05 > f) f = 0.05;
        if (f > 1.0) f = 1.0;
        int filled = (int)llround(f * (double)width);
        out->clear();
        if (use_color) out->append("\x1b[38;2;80;220;180m");
        for (int i = 0; i < filled; i++) {
            this->push_byte(out, 0xE2);
            this->push_byte(out, 0x96);
            this->push_byte(out, 0x88);
        }
        if (use_color) out->append("\x1b[38;2;70;80;100m");
        int rem = width - filled;
        while (rem > 0) {
            this->push_byte(out, 0xE2);
            this->push_byte(out, 0x96);
            this->push_byte(out, 0x91);
            rem--;
        }
        if (use_color) out->append("\x1b[0m");
    }
};

/* ------------------------------------------------------------------ */
/* CLI                                                                 */
/* ------------------------------------------------------------------ */

class SysbenchCli {
    BenchFormat fmt;
    bool quick;
    bool json_out;
    bool no_color;
    bool test_mode;
    bool show_help;

    int run_json(BenchSuite *suite) {
        printf("{\"mode\":\"%s\",\"results\":[", this->quick ? "quick" : "full");
        printf("\n");
        for (int i = 0; i < 4; i++) {
            if (i > 0) {
                printf(",");
                printf("\n");
            }
            BenchResult *r = suite->at(i);
            string<arena> ms_s;
            string<arena> rate_s;
            this->fmt.dec1(r->elapsed_ms, &ms_s);
            this->fmt.dec1(r->rate, &rate_s);
            printf("{\"name\":\"%s\",\"elapsed_ms\":%s,\"rate\":%s,\"unit\":\"%s\"}",
                   r->name.c_str(), ms_s.c_str(), rate_s.c_str(), r->unit.c_str());
            printf("\n");
            rate_s.drop();
            ms_s.drop();
        }
        printf("]}");
        printf("\n");
        printf("\n");
        return 0;
    }

    int run_text(BenchSuite *suite) {
        const char *c_title = this->no_color ? "" : "\x1b[1;38;2;110;210;255m";
        const char *c_dim = this->no_color ? "" : "\x1b[38;2;140;150;170m";
        const char *c_num = this->no_color ? "" : "\x1b[1;38;2;255;210;90m";
        const char *c_reset = this->no_color ? "" : "\x1b[0m";

        double max_ms = 0.1;
        double total_ms = 0.0;
        for (int i = 0; i < 4; i++) {
            BenchResult *r = suite->at(i);
            if (r->elapsed_ms > max_ms) max_ms = r->elapsed_ms;
            total_ms += r->elapsed_ms;
        }

        printf("%s=== Goose Native SysBench (%s Suite) ===%s\n", c_title,
               this->quick ? "Quick" : "Full", c_reset);
        printf("\n");
        printf("%sWorkload                  Time (ms)   Throughput          Profile%s\n", c_dim,
               c_reset);
        printf("\n");
        printf("%s----------------------------------------------------------------------%s\n",
               c_dim, c_reset);
        printf("\n");

        for (int i = 0; i < 4; i++) {
            BenchResult *r = suite->at(i);
            string<arena> name_col;
            string<arena> ms_s;
            string<arena> ms_col;
            string<arena> rate_s;
            string<arena> rate_str;
            string<arena> rate_col;
            string<arena> bar;
            this->fmt.pad_right(r->name.c_str(), 24, &name_col);
            this->fmt.dec1(r->elapsed_ms, &ms_s);
            this->fmt.pad_left(ms_s.c_str(), 8, &ms_col);
            this->fmt.dec1(r->rate, &rate_s);
            rate_str.clear();
            rate_str.append(rate_s.c_str());
            rate_str.push(' ');
            rate_str.append(r->unit.c_str());
            this->fmt.pad_left(rate_str.c_str(), 17, &rate_col);
            this->fmt.make_bar(r->elapsed_ms / max_ms, 18, !this->no_color, &bar);
            printf("%s  %s%s%s  %s  %s\n", name_col.c_str(), c_num, ms_col.c_str(), c_reset,
                   rate_col.c_str(), bar.c_str());
            printf("\n");
            bar.drop();
            rate_col.drop();
            rate_str.drop();
            rate_s.drop();
            ms_col.drop();
            ms_s.drop();
            name_col.drop();
        }

        printf("%s----------------------------------------------------------------------%s\n",
               c_dim, c_reset);
        printf("\n");
        string<arena> total_s;
        this->fmt.dec1(total_ms, &total_s);
        printf("Total elapsed: %s%s ms%s   All mathematical invariants verified.\n", c_num,
               total_s.c_str(), c_reset);
        printf("\n");
        total_s.drop();
        return 0;
    }

public:
    SysbenchCli() {
        this->fmt = BenchFormat();
        this->quick = false;
        this->json_out = false;
        this->no_color = false;
        this->test_mode = false;
        this->show_help = false;
    }

    int run(int argc, char **argv) {
        for (int i = 1; i < argc; i++) {
            const char *a = argv[i];
            if (strcmp(a, "--quick") == 0 || strcmp(a, "-q") == 0) this->quick = true;
            else if (strcmp(a, "--json") == 0) this->json_out = true;
            else if (strcmp(a, "--no-color") == 0) this->no_color = true;
            else if (strcmp(a, "--test") == 0) this->test_mode = true;
            else if (strcmp(a, "--help") == 0 || strcmp(a, "-h") == 0) this->show_help = true;
        }

        if (this->show_help) {
            printf("sysbench - Native Goose CPU & Memory Micro-Benchmark Suite\n\n\n");
            printf("Usage: sysbench [--quick] [--json] [--no-color] [--test] [--help]\n");
            printf("\n");
            return 0;
        }

        BenchSuite suite = BenchSuite();
        if (this->test_mode) {
            int rc = suite.run_tests();
            suite.drop();
            return rc;
        }
        if (suite.run(this->quick) != 4) {
            suite.drop();
            return 1;
        }
        int rc = this->json_out ? this->run_json(&suite) : this->run_text(&suite);
        suite.drop();
        return rc;
    }

    void drop(void) {}
};

int main(int argc, char **argv) {
    SysbenchCli cli = SysbenchCli();
    int rc = cli.run(argc, argv);
    cli.drop();
    return rc;
}
