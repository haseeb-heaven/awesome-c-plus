/* devbox — Developer Swiss-Army CLI in Modern C+ (port of Goose devbox).
 *
 * Subcommands:
 *   devbox uuid [--v4|--v7] [-n COUNT]
 *   devbox pass [-l LENGTH] [-n COUNT] [--no-symbols]
 *   devbox b64 encode <text> | decode <text>
 *   devbox hash <text>
 *   devbox stats <file>
 *   devbox demo | --test | --help
 *
 * The 64-bit hash and the RNG are ported from the Goose stdlib, and the UUIDv4 /
 * UUIDv7 layout follows RFC 9562, so output matches the Goose original.
 */
#include <cplus/cplus.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <time.h>
#include <unistd.h>

/* ------------------------------------------------------------------ */
/* Goose stdlib hashing (stdlib/std.goose)                             */
/* ------------------------------------------------------------------ */

static uint64_t dv_rotl(uint64_t x, int k) {
    return (x << k) | (x >> (64 - k));
}

static uint64_t dv_hash_mix(uint64_t x) {
    uint64_t h = x * 11400714819323198485ULL;
    h = h ^ (h >> 32);
    return h;
}

static uint64_t dv_hash_le64(const uint8_t *s, size_t i) {
    uint64_t w = 0;
    for (int k = 7; k >= 0; k--) {
        w = (w << 8) | (uint64_t)s[i + (size_t)k];
    }
    return w;
}

static uint64_t dv_hash_le32(const uint8_t *s, size_t i) {
    uint64_t w = 0;
    for (int k = 3; k >= 0; k--) {
        w = (w << 8) | (uint64_t)s[i + (size_t)k];
    }
    return w;
}

static uint64_t dv_hash_lanes(const uint8_t *s, size_t n) {
    uint64_t h = (uint64_t)n * 11400714819323198485ULL;
    uint64_t g = h ^ 0x9E3779B97F4A7C15ULL;
    size_t i = 0;
    while (i < n - 24) {
        h = (h ^ dv_hash_le64(s, i)) * 11400714819323198485ULL;
        h = dv_rotl(h, 29);
        g = (g ^ dv_hash_le64(s, i + 8)) * 11400714819323198485ULL;
        g = dv_rotl(g, 29);
        i += 16;
    }
    h = h ^ dv_rotl(g, 31);
    while (i < n - 8) {
        h = (h ^ dv_hash_le64(s, i)) * 11400714819323198485ULL;
        h = dv_rotl(h, 29);
        i += 8;
    }
    h = (h ^ dv_hash_le64(s, n - 8)) * 11400714819323198485ULL;
    h = (h ^ (h >> 32)) * 15485907386658061715ULL;
    return h ^ (h >> 32);
}

static uint64_t dv_hash(const uint8_t *s, size_t n) {
    if (n > 24) return dv_hash_lanes(s, n);
    uint64_t h = (uint64_t)n * 11400714819323198485ULL;
    uint64_t w = 0;
    if (n > 8) {
        size_t i = 0;
        while (i < n - 8) {
            h = (h ^ dv_hash_le64(s, i)) * 11400714819323198485ULL;
            h = dv_rotl(h, 29);
            i += 8;
        }
        w = dv_hash_le64(s, n - 8);
    } else if (n >= 4) {
        w = dv_hash_le32(s, 0) | (dv_hash_le32(s, n - 4) << 32);
    } else if (n > 0) {
        w = (uint64_t)s[0] | ((uint64_t)s[n >> 1] << 8) | ((uint64_t)s[n - 1] << 16);
    }
    h = (h ^ w) * 11400714819323198485ULL;
    h = (h ^ (h >> 32)) * 15485907386658061715ULL;
    return h ^ (h >> 32);
}

static CPLUS_NULLABLE char *dv_hex_u64(uint64_t v) {
    static const char hex[] = "0123456789abcdef";
    char *out = (char *)malloc(17);
    if (!out) return (char *)0;
    int shift = 60;
    int i = 0;
    while (shift >= 0) {
        out[i++] = hex[(v >> shift) & 15];
        shift -= 4;
    }
    out[16] = '\0';
    return out;
}

/* ------------------------------------------------------------------ */
/* splitmix64 RNG fallback (stdlib/std.goose rng)                      */
/* ------------------------------------------------------------------ */

struct DvRng {
    uint64_t state;
};

static uint64_t dv_rand_u64(struct DvRng *r) {
    uint64_t next = r->state + 11400714819323198485ULL;
    r->state = next;
    uint64_t z = next;
    z = (z ^ (z >> 30)) * 13787848793156543929ULL;
    z = (z ^ (z >> 27)) * 10723151780598845931ULL;
    return z ^ (z >> 31);
}

static uint64_t dv_seed(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    uint64_t v = (uint64_t)ts.tv_nsec ^ ((uint64_t)ts.tv_sec << 32) ^
                 ((uint64_t)getpid() << 16) ^ (uint64_t)(uintptr_t)&ts;
    return dv_hash_mix(v);
}

static bool dv_random_bytes(uint8_t *dst, size_t n) {
    size_t off = 0;
    while (off < n) {
        size_t chunk = n - off;
        if (chunk > 256) chunk = 256;
        if (getentropy(dst + off, chunk) != 0) break;
        off += chunk;
    }
    if (off == n) return true;
    struct DvRng r = { dv_seed() };
    for (size_t i = off; i < n; i++) dst[i] = (uint8_t)(dv_rand_u64(&r) & 255);
    return false;
}

/* ------------------------------------------------------------------ */
/* Base64 (stdlib/base64.goose)                                        */
/* ------------------------------------------------------------------ */

static uint8_t dv_b64_symbol(uint8_t b) {
    static const char tbl[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    return (uint8_t)tbl[b & 63];
}

static uint8_t dv_b64_value(uint8_t c) {
    if (c >= 'A' && c <= 'Z') return (uint8_t)(c - 'A');
    if (c >= 'a' && c <= 'z') return (uint8_t)(c - 'a' + 26);
    if (c >= '0' && c <= '9') return (uint8_t)(c - '0' + 52);
    if (c == '+') return 62;
    if (c == '/') return 63;
    return 255;
}

struct DvBuf {
    uint8_t *bytes;
    size_t count;
    size_t cap;
};

static void dv_buf_init(struct DvBuf *b) {
    b->bytes = (uint8_t *)0;
    b->count = 0;
    b->cap = 0;
}

static void dv_buf_drop(struct DvBuf *b) {
    free(b->bytes);
    b->bytes = (uint8_t *)0;
    b->count = 0;
    b->cap = 0;
}

static bool dv_buf_reserve(struct DvBuf *b, size_t extra) {
    size_t need = b->count + extra + 1;
    if (need <= b->cap) return true;
    size_t cap = b->cap == 0 ? 64 : b->cap;
    while (cap < need) cap *= 2;
    uint8_t *tmp = (uint8_t *)realloc(b->bytes, cap);
    if (!tmp) return false;
    b->bytes = tmp;
    b->cap = cap;
    return true;
}

static void dv_buf_clear(struct DvBuf *b) {
    b->count = 0;
    if (b->bytes) b->bytes[0] = 0;
}

static bool dv_buf_push(struct DvBuf *b, uint8_t c) {
    if (!dv_buf_reserve(b, 1)) return false;
    b->bytes[b->count++] = c;
    b->bytes[b->count] = 0;
    return true;
}

static bool dv_b64_encode(struct DvBuf *out, const uint8_t *src, size_t n) {
    size_t rem = n % 3;
    size_t tail = rem == 0 ? 0 : 4;
    if (!dv_buf_reserve(out, n / 3 * 4 + tail)) return false;
    size_t i = 0;
    while (i + 3 <= n) {
        uint8_t a = src[i], b = src[i + 1], c = src[i + 2];
        dv_buf_push(out, dv_b64_symbol(a >> 2));
        dv_buf_push(out, dv_b64_symbol((uint8_t)(((a & 3) << 4) | (b >> 4))));
        dv_buf_push(out, dv_b64_symbol((uint8_t)(((b & 15) << 2) | (c >> 6))));
        dv_buf_push(out, dv_b64_symbol(c & 63));
        i += 3;
    }
    if (n - i == 1) {
        uint8_t s0 = src[i];
        dv_buf_push(out, dv_b64_symbol((uint8_t)(s0 >> 2)));
        dv_buf_push(out, dv_b64_symbol((uint8_t)((s0 & 3) << 4)));
        dv_buf_push(out, '=');
        dv_buf_push(out, '=');
    } else if (n - i == 2) {
        uint8_t s0 = src[i];
        uint8_t s1 = src[i + 1];
        dv_buf_push(out, dv_b64_symbol((uint8_t)(s0 >> 2)));
        dv_buf_push(out, dv_b64_symbol((uint8_t)(((s0 & 3) << 4) | (s1 >> 4))));
        dv_buf_push(out, dv_b64_symbol((uint8_t)((s1 & 15) << 2)));
        dv_buf_push(out, '=');
    }
    return true;
}

static bool dv_b64_decode(struct DvBuf *out, const uint8_t *src, size_t n) {
    if (n % 4 != 0) return false;
    size_t padding = 0;
    if (n > 0 && src[n - 1] == '=') {
        padding = (n >= 2 && src[n - 2] == '=') ? 2 : 1;
    }
    size_t body_len = n - (padding > 0 ? 4 : 0);
    size_t tail_start = body_len;
    size_t tail_len = n - padding - body_len;
    size_t cap = body_len / 4 * 3 + (tail_len > 0 ? tail_len - 1 : 0);
    if (!dv_buf_reserve(out, cap)) return false;
    uint8_t seen = 0;
    size_t i = 0;
    while (i + 4 <= body_len) {
        uint8_t a = dv_b64_value(src[i]);
        uint8_t b = dv_b64_value(src[i + 1]);
        uint8_t c = dv_b64_value(src[i + 2]);
        uint8_t d = dv_b64_value(src[i + 3]);
        seen |= (uint8_t)(a | b | c | d);
        dv_buf_push(out, (uint8_t)(((a & 63) << 2) | ((b & 63) >> 4)));
        dv_buf_push(out, (uint8_t)(((b & 15) << 4) | ((c & 63) >> 2)));
        dv_buf_push(out, (uint8_t)(((c & 3) << 6) | (d & 63)));
        i += 4;
    }
    bool valid = seen != 255;
    if (valid && tail_len >= 2) {
        uint8_t a = dv_b64_value(src[tail_start]);
        uint8_t b = dv_b64_value(src[tail_start + 1]);
        uint8_t c = (tail_len == 3) ? dv_b64_value(src[tail_start + 2]) : 0;
        if ((uint8_t)(a | b | c) == 255) {
            valid = false;
        } else {
            dv_buf_push(out, (uint8_t)(((a & 63) << 2) | ((b & 63) >> 4)));
            if (tail_len == 3) dv_buf_push(out, (uint8_t)(((b & 15) << 4) | ((c & 63) >> 2)));
        }
    }
    if (!valid) dv_buf_clear(out);
    return valid;
}

/* ------------------------------------------------------------------ */
/* Password generator                                                  */
/* ------------------------------------------------------------------ */

static CPLUS_NULLABLE char *dv_gen_password(size_t length, bool use_symbols, double *entropy) {
    const char *alpha = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    const char *syms = "!@#$%^&*-_+=?";
    size_t alen = strlen(alpha);
    size_t slen = use_symbols ? strlen(syms) : 0;
    size_t m = alen + slen;
    size_t limit = 256 - (256 % m);
    uint8_t *blob = (uint8_t *)malloc((length + 1) + (length * 2 + 1));
    if (!blob) return (char *)0;
    char *pw = (char *)blob;
    uint8_t *rnd = blob + length + 1;
    if (length > 0) dv_random_bytes(rnd, length * 2);
    size_t idx = 0;
    size_t out = 0;
    while (out < length) {
        if (idx >= length * 2) {
            dv_random_bytes(rnd, length * 2);
            idx = 0;
        }
        uint8_t b = rnd[idx++];
        if (b < limit) {
            size_t ci = b % m;
            pw[out++] = ci < alen ? alpha[ci] : syms[ci - alen];
        }
    }
    pw[length] = '\0';
    if (entropy) *entropy = (double)length * (use_symbols ? 6.22 : 5.95);
    return pw;
}

/* ------------------------------------------------------------------ */
/* UUID v4 / v7                                                        */
/* ------------------------------------------------------------------ */

struct DvUuid7 {
    uint64_t last_ms;
    uint64_t counter;
    uint64_t rng;
    bool seeded;
};

static struct DvUuid7 g_uuid7 = { 0, 0, 0, false };

static uint64_t dv_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000);
}

static uint64_t dv_uuid7_mix(uint64_t *state) {
    uint64_t next = *state + 11400714819323198485ULL;
    *state = next;
    uint64_t z = next;
    z = (z ^ (z >> 30)) * 13787848793156543929ULL;
    z = (z ^ (z >> 27)) * 10723151780598845931ULL;
    return z ^ (z >> 31);
}

static void dv_format_uuid(const uint8_t b[16], char out[37]) {
    static const char hex[] = "0123456789abcdef";
    size_t p = 0;
    for (int i = 0; i < 16; i++) {
        if (i == 4 || i == 6 || i == 8 || i == 10) out[p++] = '-';
        out[p++] = hex[b[i] >> 4];
        out[p++] = hex[b[i] & 15];
    }
    out[36] = '\0';
}

static void dv_uuid4(uint8_t b[16]) {
    dv_random_bytes(b, 16);
    b[6] = (uint8_t)((b[6] & 0x0f) | 0x40);
    b[8] = (uint8_t)((b[8] & 0x3f) | 0x80);
}

static bool dv_uuid7(uint8_t b[16]) {
    const uint64_t RESEED_MASK = 0x1ffffffffffULL;
    const uint64_t MAX_COUNTER = 0x3ffffffffffULL;
    if (!g_uuid7.seeded) {
        uint64_t seed = 0;
        dv_random_bytes((uint8_t *)&seed, sizeof(seed));
        g_uuid7.rng = seed;
        g_uuid7.seeded = true;
    }
    uint64_t ms = dv_now_ms();
    if (ms > g_uuid7.last_ms) {
        g_uuid7.counter = dv_uuid7_mix(&g_uuid7.rng) & RESEED_MASK;
        g_uuid7.last_ms = ms;
    } else {
        g_uuid7.counter = g_uuid7.counter + 1;
        if (g_uuid7.counter > MAX_COUNTER) {
            g_uuid7.last_ms += 1;
            g_uuid7.counter = dv_uuid7_mix(&g_uuid7.rng) & RESEED_MASK;
        }
    }
    uint64_t c = g_uuid7.counter;
    uint64_t t = g_uuid7.last_ms;
    for (int i = 0; i < 6; i++) b[5 - i] = (uint8_t)((t >> (8 * i)) & 0xff);
    b[6] = (uint8_t)(0x70 | ((c >> 38) & 0x0f));
    b[7] = (uint8_t)((c >> 30) & 0xff);
    b[8] = (uint8_t)(0x80 | ((c >> 24) & 0x3f));
    b[9] = (uint8_t)((c >> 16) & 0xff);
    b[10] = (uint8_t)((c >> 8) & 0xff);
    b[11] = (uint8_t)(c & 0xff);
    dv_random_bytes(&b[12], 4);
    return true;
}

/* ------------------------------------------------------------------ */
/* File stats                                                          */
/* ------------------------------------------------------------------ */

struct DvFileStats {
    int64_t bytes;
    int64_t lines;
    int64_t words;
    int64_t longest_line;
    int64_t non_ascii;
};

static struct DvFileStats dv_analyze_bytes(const uint8_t *data, size_t n) {
    struct DvFileStats st = { (int64_t)n, 0, 0, 0, 0 };
    if (n == 0) return st;
    int64_t cur_line = 0;
    bool in_word = false;
    st.lines = 1;
    for (size_t i = 0; i < n; i++) {
        uint8_t b = data[i];
        if (b >= 128) st.non_ascii++;
        if (b == '\n') {
            if (cur_line > st.longest_line) st.longest_line = cur_line;
            cur_line = 0;
            if (i + 1 < n) st.lines++;
            in_word = false;
        } else {
            cur_line++;
            bool is_ws = (b == ' ' || b == '\t' || b == '\r');
            if (is_ws) {
                in_word = false;
            } else if (!in_word) {
                st.words++;
                in_word = true;
            }
        }
    }
    if (cur_line > st.longest_line) st.longest_line = cur_line;
    return st;
}

/* ------------------------------------------------------------------ */
/* Goose-style line output (print appends its own newline)             */
/* ------------------------------------------------------------------ */

static void dv_gp(const char *s) {
    fputs(s, stdout);
    fputc('\n', stdout);
}

static long long dv_parse_int(const char *s, bool *ok) {
    *ok = false;
    if (!s || !*s) return 0;
    const char *p = s;
    bool neg = false;
    if (*p == '-' || *p == '+') {
        neg = (*p == '-');
        p++;
    }
    if (!*p) return 0;
    long long v = 0;
    while (*p) {
        if (*p < '0' || *p > '9') return 0;
        v = v * 10 + (*p - '0');
        p++;
    }
    *ok = true;
    return neg ? -v : v;
}

static void dv_print_help(void) {
    dv_gp("devbox - Developer Swiss-Army CLI in Goose\n\n");
    dv_gp("Commands:\n");
    dv_gp("  uuid [--v4|--v7] [-n COUNT]        Generate RFC 9562 UUIDs\n");
    dv_gp("  pass [-l LEN] [-n COUNT] [--no-symbols]  Generate secure passwords\n");
    dv_gp("  b64 encode <text> | decode <text>  Base64 encode or decode\n");
    dv_gp("  hash <text>                        64-bit Goose hash in hex\n");
    dv_gp("  stats <file>                       Analyze file lines/words/bytes\n");
    dv_gp("  demo                               Showcase all tools in one view\n");
    dv_gp("  --test                             Run self-tests\n");
}

static bool dv_check(bool ok, const char *msg) {
    if (!ok) {
        fprintf(stderr, "FAIL: %s\n", msg);
        return false;
    }
    return true;
}

static int dv_run_tests(void) {
    uint8_t u4b[16];
    dv_uuid4(u4b);
    char s4[37];
    dv_format_uuid(u4b, s4);
    if (!dv_check(strlen(s4) == 36 && s4[14] == '4', "invalid UUIDv4 format")) return 1;

    uint8_t u7b[16];
    bool ok7 = dv_uuid7(u7b);
    char s7[37];
    dv_format_uuid(u7b, s7);
    if (!dv_check(ok7 && strlen(s7) == 36 && s7[14] == '7', "invalid UUIDv7 format")) return 1;

    const uint8_t *msg = (const uint8_t *)"Goose systems language 2026!";
    size_t mlen = strlen((const char *)msg);
    struct DvBuf enc, dec;
    dv_buf_init(&enc);
    dv_buf_init(&dec);
    dv_b64_encode(&enc, msg, mlen);
    bool dec_ok = dv_b64_decode(&dec, enc.bytes, enc.count);
    bool ok_b64 = dec_ok && dec.count == mlen && memcmp(dec.bytes, msg, mlen) == 0;
    dv_buf_drop(&enc);
    dv_buf_drop(&dec);
    if (!dv_check(ok_b64, "base64 roundtrip mismatch")) return 1;

    double ent1 = 0.0, ent2 = 0.0;
    CPLUS_NULLABLE char *pw1 = dv_gen_password(20, true, &ent1);
    CPLUS_NULLABLE char *pw2 = dv_gen_password(16, false, &ent2);
    bool ok_pw = pw1 && pw2 && strlen(pw1) == 20 && ent1 > 100.0 &&
                 strlen(pw2) == 16 && ent2 > 80.0;
    free(pw1);
    free(pw2);
    if (!dv_check(ok_pw, "password length/entropy mismatch")) return 1;

    uint64_t h1 = dv_hash((const uint8_t *)"heaven_goose", 12);
    uint64_t h2 = dv_hash((const uint8_t *)"heaven_goose", 12);
    if (!dv_check(h1 == h2, "hash must be deterministic 16-hex")) return 1;

    const char *sample = "alpha beta\ngamma\n";
    struct DvFileStats st = dv_analyze_bytes((const uint8_t *)sample, strlen(sample));
    if (!dv_check(st.bytes == 17 && st.lines == 2 && st.words == 3 && st.longest_line == 10,
                  "file stats mismatch")) return 1;

    dv_gp("PASS devbox (UUIDv4, UUIDv7, Base64, Password, Hash, Stats)\n");
    return 0;
}

static int dv_run_demo(bool use_color) {
    const char *c_hdr = use_color ? "\x1b[1;38;2;120;210;255m" : "";
    const char *c_lbl = use_color ? "\x1b[38;2;150;235;165m" : "";
    const char *c_dim = use_color ? "\x1b[38;2;140;150;170m" : "";
    const char *rst = use_color ? "\x1b[0m" : "";
    char line[512];

    snprintf(line, sizeof(line), "%s=== devbox — Goose Developer Toolkit ===%s\n\n", c_hdr, rst);
    dv_gp(line);

    uint8_t b[16];
    char u4[37], u7[37];
    dv_uuid4(b);
    dv_format_uuid(b, u4);
    dv_uuid7(b);
    dv_format_uuid(b, u7);
    snprintf(line, sizeof(line), "%s$ devbox uuid --v4%s  -> %s\n", c_lbl, rst, u4);
    dv_gp(line);
    snprintf(line, sizeof(line), "%s$ devbox uuid --v7%s  -> %s\n", c_lbl, rst, u7);
    dv_gp(line);

    double ent = 0.0;
    CPLUS_NULLABLE char *pw = dv_gen_password(24, true, &ent);
    long long bits = (long long)(ent + 0.5);
    snprintf(line, sizeof(line), "%s$ devbox pass -l 24%s -> %s%s (~%lld bits entropy)%s\n",
             c_lbl, rst, pw ? pw : "", c_dim, bits, rst);
    dv_gp(line);
    free(pw);

    const char *sample = "Heaven Goose Toolkit";
    struct DvBuf enc;
    dv_buf_init(&enc);
    dv_b64_encode(&enc, (const uint8_t *)sample, strlen(sample));
    snprintf(line, sizeof(line), "%s$ devbox b64 encode%s -> %s\n", c_lbl, rst,
             (const char *)(enc.bytes ? enc.bytes : (const uint8_t *)""));
    dv_gp(line);
    dv_buf_drop(&enc);

    char *hx = dv_hex_u64(dv_hash((const uint8_t *)sample, strlen(sample)));
    snprintf(line, sizeof(line), "%s$ devbox hash%s       -> 0x%s\n", c_lbl, rst, hx ? hx : "");
    dv_gp(line);
    free(hx);

    const char *code = "fn main() {\n    print(\"Hello from Goose!\");\n}\n";
    struct DvFileStats st = dv_analyze_bytes((const uint8_t *)code, strlen(code));
    snprintf(line, sizeof(line),
             "%s$ devbox stats%s      -> %lld lines, %lld words, %lld bytes (max width %lld)\n",
             c_lbl, rst, (long long)st.lines, (long long)st.words, (long long)st.bytes,
             (long long)st.longest_line);
    dv_gp(line);
    return 0;
}

static CPLUS_NULLABLE char *dv_read_file(const char *path, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    CPLUS_NULLABLE char *data = (char *)0;
    size_t got = 0;
    if (f != (FILE *)0) {
        long sz = -1;
        if (fseek(f, 0, SEEK_END) == 0) sz = ftell(f);
        if (sz >= 0) {
            rewind(f);
            data = (char *)malloc((size_t)sz + 1);
            if (data != (char *)0) got = fread(data, 1, (size_t)sz, f);
        }
        fclose(f);
    }
    if (data != (char *)0) {
        data[got] = '\0';
        *out_len = got;
    }
    return data;
}

int main(int argc, char **argv) {
    bool no_color = false;
    const char **filtered = (const char **)malloc(sizeof(char *) * (size_t)(argc + 1));
    if (!filtered) return 1;
    int nf = 0;
    for (int i = 0; i < argc; i++) {
        if (i == 0) continue;
        if (strcmp(argv[i], "--no-color") == 0) no_color = true;
        else filtered[nf++] = argv[i];
    }

    if (nf == 0 || strcmp(filtered[0], "--help") == 0 || strcmp(filtered[0], "-h") == 0) {
        dv_print_help();
        free(filtered);
        return 0;
    }

    const char *cmd = filtered[0];
    if (strcmp(cmd, "--test") == 0) {
        int rc = dv_run_tests();
        free(filtered);
        return rc;
    }
    if (strcmp(cmd, "demo") == 0) {
        int rc = dv_run_demo(!no_color);
        free(filtered);
        return rc;
    }

    const char *c_ok = no_color ? "" : "\x1b[1;38;2;120;230;160m";
    const char *c_rst = no_color ? "" : "\x1b[0m";

    if (strcmp(cmd, "uuid") == 0) {
        bool use_v7 = false;
        long long count = 1;
        int i = 1;
        while (i < nf) {
            if (strcmp(filtered[i], "--v7") == 0) use_v7 = true;
            else if (strcmp(filtered[i], "--v4") == 0) use_v7 = false;
            else if (strcmp(filtered[i], "-n") == 0 && i + 1 < nf) {
                bool ok = false;
                long long n = dv_parse_int(filtered[i + 1], &ok);
                if (ok && n > 0 && n <= 100) count = n;
                i++;
            }
            i++;
        }
        for (long long k = 0; k < count; k++) {
            uint8_t b[16];
            char s[37];
            if (use_v7) {
                if (!dv_uuid7(b)) {
                    fputs("error: uuid7 clock failed\n", stderr);
                    free(filtered);
                    return 1;
                }
            } else {
                dv_uuid4(b);
            }
            dv_format_uuid(b, s);
            char line[80];
            snprintf(line, sizeof(line), "%s%s%s\n", c_ok, s, c_rst);
            dv_gp(line);
        }
        free(filtered);
        return 0;
    }

    if (strcmp(cmd, "pass") == 0) {
        long long length = 20;
        long long count = 1;
        bool syms = true;
        int i = 1;
        while (i < nf) {
            if (strcmp(filtered[i], "--no-symbols") == 0) syms = false;
            else if (strcmp(filtered[i], "-l") == 0 && i + 1 < nf) {
                bool ok = false;
                long long n = dv_parse_int(filtered[i + 1], &ok);
                if (ok && n >= 4 && n <= 256) length = n;
                i++;
            } else if (strcmp(filtered[i], "-n") == 0 && i + 1 < nf) {
                bool ok = false;
                long long n = dv_parse_int(filtered[i + 1], &ok);
                if (ok && n > 0 && n <= 50) count = n;
                i++;
            }
            i++;
        }
        for (long long k = 0; k < count; k++) {
            double ent = 0.0;
            CPLUS_NULLABLE char *pw = dv_gen_password((size_t)length, syms, &ent);
            if (!pw) {
                free(filtered);
                return 1;
            }
            long long bits = (long long)(ent + 0.5);
            char *line = (char *)malloc(strlen(pw) + 64);
            if (line) {
                sprintf(line, "%s%s%s  (%lld bits)\n", c_ok, pw, c_rst, bits);
                dv_gp(line);
                free(line);
            }
            free(pw);
        }
        free(filtered);
        return 0;
    }

    if (strcmp(cmd, "b64") == 0) {
        if (nf < 3) {
            fputs("usage: devbox b64 <encode|decode> <text>\n", stderr);
            free(filtered);
            return 2;
        }
        const char *mode = filtered[1];
        const char *payload = filtered[2];
        struct DvBuf out;
        dv_buf_init(&out);
        if (strcmp(mode, "encode") == 0) {
            dv_b64_encode(&out, (const uint8_t *)payload, strlen(payload));
            const uint8_t *odata = out.bytes;
            size_t olen = out.count;
            if (odata != (const uint8_t *)0 && olen > 0) fwrite(odata, 1, olen, stdout);
            fputc('\n', stdout);
            fputc('\n', stdout);
            dv_buf_drop(&out);
            free(filtered);
            return 0;
        }
        if (strcmp(mode, "decode") == 0) {
            if (!dv_b64_decode(&out, (const uint8_t *)payload, strlen(payload))) {
                fputs("error: invalid base64 input\n", stderr);
                dv_buf_drop(&out);
                free(filtered);
                return 1;
            }
            const uint8_t *odata = out.bytes;
            size_t olen = out.count;
            if (odata != (const uint8_t *)0 && olen > 0) fwrite(odata, 1, olen, stdout);
            fputc('\n', stdout);
            fputc('\n', stdout);
            dv_buf_drop(&out);
            free(filtered);
            return 0;
        }
        fputs("error: expected encode or decode\n", stderr);
        dv_buf_drop(&out);
        free(filtered);
        return 2;
    }

    if (strcmp(cmd, "hash") == 0) {
        if (nf < 2) {
            fputs("usage: devbox hash <text>\n", stderr);
            free(filtered);
            return 2;
        }
        CPLUS_NULLABLE char *hx = dv_hex_u64(dv_hash((const uint8_t *)filtered[1], strlen(filtered[1])));
        char line[64];
        snprintf(line, sizeof(line), "0x%s\n", hx ? hx : "");
        dv_gp(line);
        free(hx);
        free(filtered);
        return 0;
    }

    if (strcmp(cmd, "stats") == 0) {
        if (nf < 2) {
            fputs("usage: devbox stats <file>\n", stderr);
            free(filtered);
            return 2;
        }
        size_t len = 0;
        CPLUS_NULLABLE char *data = dv_read_file(filtered[1], &len);
        if (!data) {
            fprintf(stderr, "error: cannot read %s\n", filtered[1]);
            free(filtered);
            return 1;
        }
        struct DvFileStats st = dv_analyze_bytes((const uint8_t *)data, len);
        free(data);
        char *line = (char *)malloc(strlen(filtered[1]) + 160);
        if (line) {
            sprintf(line, "file: %s\n", filtered[1]);
            dv_gp(line);
            sprintf(line,
                    "bytes: %lld  lines: %lld  words: %lld  max_line: %lld  non_ascii: %lld\n",
                    (long long)st.bytes, (long long)st.lines, (long long)st.words,
                    (long long)st.longest_line, (long long)st.non_ascii);
            dv_gp(line);
            free(line);
        }
        free(filtered);
        return 0;
    }

    fprintf(stderr, "unknown command: %s\n", cmd);
    free(filtered);
    return 2;
}
