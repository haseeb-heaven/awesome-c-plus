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
#include <cplus/string.h>
#include <cplus/vector.h>
#include <inttypes.h>
#include <stdarg.h>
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

class GooseHash {
    uint64_t rotl(uint64_t x, int k) {
        return (x << k) | (x >> (64 - k));
    }

    uint64_t le64(const uint8_t *s, size_t i) {
        uint64_t w = 0;
        for (int k = 7; k >= 0; k--) w = (w << 8) | (uint64_t)s[i + (size_t)k];
        return w;
    }

    uint64_t le32(const uint8_t *s, size_t i) {
        uint64_t w = 0;
        for (int k = 3; k >= 0; k--) w = (w << 8) | (uint64_t)s[i + (size_t)k];
        return w;
    }

    uint64_t lanes(const uint8_t *s, size_t n) {
        uint64_t h = (uint64_t)n * 11400714819323198485ULL;
        uint64_t g = h ^ 0x9E3779B97F4A7C15ULL;
        size_t i = 0;
        while (i < n - 24) {
            h = (h ^ this->le64(s, i)) * 11400714819323198485ULL;
            h = this->rotl(h, 29);
            g = (g ^ this->le64(s, i + 8)) * 11400714819323198485ULL;
            g = this->rotl(g, 29);
            i += 16;
        }
        h = h ^ this->rotl(g, 31);
        while (i < n - 8) {
            h = (h ^ this->le64(s, i)) * 11400714819323198485ULL;
            h = this->rotl(h, 29);
            i += 8;
        }
        h = (h ^ this->le64(s, n - 8)) * 11400714819323198485ULL;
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

    uint64_t hash(const uint8_t *s, size_t n) {
        if (n > 24) return this->lanes(s, n);
        uint64_t h = (uint64_t)n * 11400714819323198485ULL;
        uint64_t w = 0;
        if (n > 8) {
            size_t i = 0;
            while (i < n - 8) {
                h = (h ^ this->le64(s, i)) * 11400714819323198485ULL;
                h = this->rotl(h, 29);
                i += 8;
            }
            w = this->le64(s, n - 8);
        } else if (n >= 4) {
            w = this->le32(s, 0) | (this->le32(s, n - 4) << 32);
        } else if (n > 0) {
            w = (uint64_t)s[0] | ((uint64_t)s[n >> 1] << 8) | ((uint64_t)s[n - 1] << 16);
        }
        h = (h ^ w) * 11400714819323198485ULL;
        h = (h ^ (h >> 32)) * 15485907386658061715ULL;
        return h ^ (h >> 32);
    }
};

/* ------------------------------------------------------------------ */
/* 64-bit hex formatting                                               */
/* ------------------------------------------------------------------ */

class HexText {
public:
    HexText() {}

    void u64(uint64_t v, string<arena> *out) {
        static const char hex[] = "0123456789abcdef";
        out->clear();
        int shift = 60;
        while (shift >= 0) {
            out->push(hex[(int)((v >> shift) & 15)]);
            shift -= 4;
        }
    }
};

/* ------------------------------------------------------------------ */
/* splitmix64 RNG (stdlib/std.goose rng) with getentropy preferred      */
/* ------------------------------------------------------------------ */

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

    void reseed(void) {
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        uint64_t v = (uint64_t)ts.tv_nsec ^ ((uint64_t)ts.tv_sec << 32) ^
                     ((uint64_t)getpid() << 16) ^ (uint64_t)(uintptr_t)&ts;
        uint64_t h = v * 11400714819323198485ULL;
        this->state = h ^ (h >> 32);
    }

public:
    Rng() { this->state = 0; }

    bool random_bytes(uint8_t *dst, size_t n) {
        size_t off = 0;
        while (off < n) {
            size_t chunk = n - off;
            if (chunk > 256) chunk = 256;
            if (getentropy(dst + off, chunk) != 0) break;
            off += chunk;
        }
        if (off == n) return true;
        this->reseed();
        for (size_t i = off; i < n; i++) dst[i] = (uint8_t)(this->next_u64() & 255);
        return false;
    }
};

/* ------------------------------------------------------------------ */
/* Base64 (stdlib/base64.goose)                                        */
/* ------------------------------------------------------------------ */

class Base64 {
    uint8_t symbol(uint8_t b) {
        static const char tbl[] =
            "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        return (uint8_t)tbl[b & 63];
    }

    uint8_t value(uint8_t c) {
        if (c >= 'A' && c <= 'Z') return (uint8_t)(c - 'A');
        if (c >= 'a' && c <= 'z') return (uint8_t)(c - 'a' + 26);
        if (c >= '0' && c <= '9') return (uint8_t)(c - '0' + 52);
        if (c == '+') return 62;
        if (c == '/') return 63;
        return 255;
    }

    void push_byte(string<arena> *out, uint8_t b) {
        size_t pos = out->length();
        out->push('\0');
        char *raw = (char *)(void *)out->c_str();
        memcpy(raw + pos, &b, 1);
    }

public:
    Base64() {}

    bool encode(const uint8_t *src, size_t n, string<arena> *out) {
        out->clear();
        size_t i = 0;
        while (i + 3 <= n) {
            uint8_t a = src[i];
            uint8_t b = src[i + 1];
            uint8_t c = src[i + 2];
            out->push((char)this->symbol(a >> 2));
            out->push((char)this->symbol((uint8_t)(((a & 3) << 4) | (b >> 4))));
            out->push((char)this->symbol((uint8_t)(((b & 15) << 2) | (c >> 6))));
            out->push((char)this->symbol(c & 63));
            i += 3;
        }
        if (n - i == 1) {
            uint8_t s0 = src[i];
            out->push((char)this->symbol((uint8_t)(s0 >> 2)));
            out->push((char)this->symbol((uint8_t)((s0 & 3) << 4)));
            out->push('=');
            out->push('=');
        } else if (n - i == 2) {
            uint8_t s0 = src[i];
            uint8_t s1 = src[i + 1];
            out->push((char)this->symbol((uint8_t)(s0 >> 2)));
            out->push((char)this->symbol((uint8_t)(((s0 & 3) << 4) | (s1 >> 4))));
            out->push((char)this->symbol((uint8_t)((s1 & 15) << 2)));
            out->push('=');
        }
        return true;
    }

    bool decode(const uint8_t *src, size_t n, string<arena> *out) {
        out->clear();
        if (n % 4 != 0) return false;
        size_t padding = 0;
        if (n > 0 && src[n - 1] == '=') {
            padding = (n >= 2 && src[n - 2] == '=') ? 2 : 1;
        }
        size_t body_len = n - (padding > 0 ? 4 : 0);
        size_t tail_start = body_len;
        size_t tail_len = n - padding - body_len;
        uint8_t seen = 0;
        size_t i = 0;
        while (i + 4 <= body_len) {
            uint8_t a = this->value(src[i]);
            uint8_t b = this->value(src[i + 1]);
            uint8_t c = this->value(src[i + 2]);
            uint8_t d = this->value(src[i + 3]);
            seen |= (uint8_t)(a | b | c | d);
            this->push_byte(out, (uint8_t)(((a & 63) << 2) | ((b & 63) >> 4)));
            this->push_byte(out, (uint8_t)(((b & 15) << 4) | ((c & 63) >> 2)));
            this->push_byte(out, (uint8_t)(((c & 3) << 6) | (d & 63)));
            i += 4;
        }
        bool valid = seen != 255;
        if (valid && tail_len >= 2) {
            uint8_t a = this->value(src[tail_start]);
            uint8_t b = this->value(src[tail_start + 1]);
            uint8_t c = (tail_len == 3) ? this->value(src[tail_start + 2]) : 0;
            if ((uint8_t)(a | b | c) == 255) {
                valid = false;
            } else {
                this->push_byte(out, (uint8_t)(((a & 63) << 2) | ((b & 63) >> 4)));
                if (tail_len == 3)
                    this->push_byte(out, (uint8_t)(((b & 15) << 4) | ((c & 63) >> 2)));
            }
        }
        if (!valid) out->clear();
        return valid;
    }
};

/* ------------------------------------------------------------------ */
/* Password generator                                                  */
/* ------------------------------------------------------------------ */

class PasswordGen {
    Rng rng;
    string<arena> rnd;

public:
    PasswordGen() {}

    void drop(void) {
        this->rnd.drop();
    }

    bool generate(size_t length, bool use_symbols, string<arena> *out, double *entropy) {
        const char *alpha = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
        const char *syms = "!@#$%^&*-_+=?";
        size_t alen = strlen(alpha);
        size_t slen = use_symbols ? strlen(syms) : 0;
        size_t m = alen + slen;
        size_t limit = 256 - (256 % m);
        out->clear();
        size_t span = length * 2;
        if (64 > span) span = 64;
        this->rnd.clear();
        for (size_t k = 0; k < span; k++) this->rnd.push('\0');
        uint8_t *bytes = (uint8_t *)(void *)this->rnd.c_str();
        if (length > 0) this->rng.random_bytes(bytes, length * 2);
        size_t idx = 0;
        size_t made = 0;
        while (made < length) {
            if (idx >= length * 2) {
                this->rng.random_bytes(bytes, length * 2);
                idx = 0;
            }
            uint8_t b = bytes[idx++];
            if (b < limit) {
                size_t ci = b % m;
                out->push(ci < alen ? alpha[ci] : syms[ci - alen]);
                made++;
            }
        }
        if (entropy) *entropy = (double)length * (use_symbols ? 6.22 : 5.95);
        return true;
    }
};

/* ------------------------------------------------------------------ */
/* UUID v4 / v7                                                        */
/* ------------------------------------------------------------------ */

class UuidGen {
    Rng rng;
    uint64_t last_ms;
    uint64_t counter;
    uint64_t rng_state;
    bool seeded;

    uint64_t now_ms(void) {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000);
    }

    uint64_t mix(uint64_t *state) {
        uint64_t next = *state + 11400714819323198485ULL;
        *state = next;
        uint64_t z = next;
        z = (z ^ (z >> 30)) * 13787848793156543929ULL;
        z = (z ^ (z >> 27)) * 10723151780598845931ULL;
        return z ^ (z >> 31);
    }

public:
    UuidGen() {
        this->last_ms = 0;
        this->counter = 0;
        this->rng_state = 0;
        this->seeded = false;
    }

    void uuid4(uint8_t *b) {
        this->rng.random_bytes(b, 16);
        b[6] = (uint8_t)((b[6] & 0x0f) | 0x40);
        b[8] = (uint8_t)((b[8] & 0x3f) | 0x80);
    }

    bool uuid7(uint8_t *b) {
        const uint64_t RESEED_MASK = 0x1ffffffffffULL;
        const uint64_t MAX_COUNTER = 0x3ffffffffffULL;
        if (!this->seeded) {
            uint64_t seed = 0;
            this->rng.random_bytes((uint8_t *)(void *)&seed, sizeof(seed));
            this->rng_state = seed;
            this->seeded = true;
        }
        uint64_t ms = this->now_ms();
        if (ms > this->last_ms) {
            this->counter = this->mix(&this->rng_state) & RESEED_MASK;
            this->last_ms = ms;
        } else {
            this->counter = this->counter + 1;
            if (this->counter > MAX_COUNTER) {
                this->last_ms += 1;
                this->counter = this->mix(&this->rng_state) & RESEED_MASK;
            }
        }
        uint64_t c = this->counter;
        uint64_t t = this->last_ms;
        for (int i = 0; i < 6; i++) b[5 - i] = (uint8_t)((t >> (8 * i)) & 0xff);
        b[6] = (uint8_t)(0x70 | ((c >> 38) & 0x0f));
        b[7] = (uint8_t)((c >> 30) & 0xff);
        b[8] = (uint8_t)(0x80 | ((c >> 24) & 0x3f));
        b[9] = (uint8_t)((c >> 16) & 0xff);
        b[10] = (uint8_t)((c >> 8) & 0xff);
        b[11] = (uint8_t)(c & 0xff);
        this->rng.random_bytes(&b[12], 4);
        return true;
    }

    void format(const uint8_t *b, string<arena> *out) {
        static const char hex[] = "0123456789abcdef";
        out->clear();
        for (int i = 0; i < 16; i++) {
            if (i == 4 || i == 6 || i == 8 || i == 10) out->push('-');
            out->push(hex[(int)(b[i] >> 4)]);
            out->push(hex[(int)(b[i] & 15)]);
        }
    }
};

/* ------------------------------------------------------------------ */
/* File stats                                                          */
/* ------------------------------------------------------------------ */

class FileStats {
public:
    int64_t bytes;
    int64_t lines;
    int64_t words;
    int64_t longest_line;
    int64_t non_ascii;

    FileStats() {
        this->bytes = 0;
        this->lines = 0;
        this->words = 0;
        this->longest_line = 0;
        this->non_ascii = 0;
    }

    void analyze(const uint8_t *data, size_t n) {
        this->bytes = (int64_t)n;
        this->lines = 0;
        this->words = 0;
        this->longest_line = 0;
        this->non_ascii = 0;
        if (n == 0) return;
        int64_t cur_line = 0;
        bool in_word = false;
        this->lines = 1;
        for (size_t i = 0; i < n; i++) {
            uint8_t b = data[i];
            if (b >= 128) this->non_ascii++;
            if (b == '\n') {
                if (cur_line > this->longest_line) this->longest_line = cur_line;
                cur_line = 0;
                if (i + 1 < n) this->lines++;
                in_word = false;
            } else {
                cur_line++;
                bool is_ws = (b == ' ' || b == '\t' || b == '\r');
                if (is_ws) {
                    in_word = false;
                } else if (!in_word) {
                    this->words++;
                    in_word = true;
                }
            }
        }
        if (cur_line > this->longest_line) this->longest_line = cur_line;
    }
};

/* ------------------------------------------------------------------ */
/* The CLI                                                             */
/* ------------------------------------------------------------------ */

class Devbox {
    GooseHash hasher;
    HexText hexer;
    Rng rng;
    Base64 codec;
    PasswordGen pwgen;
    UuidGen uuids;
    FileStats stats;
    bool no_color;
    const char *c_ok;
    const char *c_rst;
    string<arena> line;
    string<arena> buf;
    vector<const char *, arena> args;

    void gp(const char *s) {
        fputs(s, stdout);
        fputc('\n', stdout);
    }

    void appendf(const char *fmt, ...) {
        char tmp[512];
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(tmp, sizeof(tmp), fmt, ap);
        va_end(ap);
        this->line.append(tmp);
    }

    void say_buf(void) {
        size_t n = this->buf.length();
        size_t written = fwrite(this->buf.c_str(), 1, n, stdout);
        if (written < n) return;
        fputc('\n', stdout);
        fputc('\n', stdout);
    }

    void say_line(void) {
        this->gp(this->line.c_str());
    }

    void fill(string<arena> *s, size_t n) {
        s->clear();
        for (size_t i = 0; i < n; i++) s->push('\0');
    }

    void put_bytes(string<arena> *out, const uint8_t *src, size_t n) {
        size_t pos = out->length();
        for (size_t i = 0; i < n; i++) out->push('\0');
        char *raw = (char *)(void *)out->c_str();
        memcpy(raw + pos, src, n);
    }

    bool check(bool ok, const char *msg) {
        if (!ok) {
            fprintf(stderr, "FAIL: %s\n", msg);
            return false;
        }
        return true;
    }

    long long parse_int(const char *s, bool *ok) {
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

    void print_help(void) {
        this->gp("devbox - Developer Swiss-Army CLI in Goose\n\n");
        this->gp("Commands:\n");
        this->gp("  uuid [--v4|--v7] [-n COUNT]        Generate RFC 9562 UUIDs\n");
        this->gp("  pass [-l LEN] [-n COUNT] [--no-symbols]  Generate secure passwords\n");
        this->gp("  b64 encode <text> | decode <text>  Base64 encode or decode\n");
        this->gp("  hash <text>                        64-bit Goose hash in hex\n");
        this->gp("  stats <file>                       Analyze file lines/words/bytes\n");
        this->gp("  demo                               Showcase all tools in one view\n");
        this->gp("  --test                             Run self-tests\n");
    }

    int run_tests(void) {
        string<arena> u4;
        this->fill(&u4, 16);
        uint8_t *b4 = (uint8_t *)(void *)u4.c_str();
        this->uuids.uuid4(b4);
        string<arena> s4;
        this->uuids.format(b4, &s4);
        if (!this->check(s4.length() == 36 && s4.at(14) == '4', "invalid UUIDv4 format")) {
            s4.drop();
            u4.drop();
            return 1;
        }
        s4.drop();
        u4.drop();

        string<arena> u7;
        this->fill(&u7, 16);
        uint8_t *b7 = (uint8_t *)(void *)u7.c_str();
        bool ok7 = this->uuids.uuid7(b7);
        string<arena> s7;
        this->uuids.format(b7, &s7);
        if (!this->check(ok7 && s7.length() == 36 && s7.at(14) == '7', "invalid UUIDv7 format")) {
            s7.drop();
            u7.drop();
            return 1;
        }
        s7.drop();
        u7.drop();

        const char *msg = "Goose systems language 2026!";
        size_t mlen = strlen(msg);
        this->codec.encode((const uint8_t *)msg, mlen, &this->buf);
        string<arena> dec;
        bool dec_ok = this->codec.decode((const uint8_t *)this->buf.c_str(), this->buf.length(), &dec);
        bool ok_b64 = dec_ok && dec.length() == mlen && memcmp(dec.c_str(), msg, mlen) == 0;
        dec.drop();
        if (!this->check(ok_b64, "base64 roundtrip mismatch")) return 1;

        string<arena> pw1;
        string<arena> pw2;
        double ent1 = 0.0;
        double ent2 = 0.0;
        this->pwgen.generate(20, true, &pw1, &ent1);
        this->pwgen.generate(16, false, &pw2, &ent2);
        bool ok_pw = pw1.length() == 20 && ent1 > 100.0 && pw2.length() == 16 && ent2 > 80.0;
        pw1.drop();
        pw2.drop();
        if (!this->check(ok_pw, "password length/entropy mismatch")) return 1;

        uint64_t h1 = this->hasher.hash((const uint8_t *)"heaven_goose", 12);
        uint64_t h2 = this->hasher.hash((const uint8_t *)"heaven_goose", 12);
        if (!this->check(h1 == h2, "hash must be deterministic 16-hex")) return 1;

        const char *sample = "alpha beta\ngamma\n";
        this->stats.analyze((const uint8_t *)sample, strlen(sample));
        if (!this->check(this->stats.bytes == 17 && this->stats.lines == 2 &&
                             this->stats.words == 3 && this->stats.longest_line == 10,
                         "file stats mismatch"))
            return 1;

        this->gp("PASS devbox (UUIDv4, UUIDv7, Base64, Password, Hash, Stats)\n");
        return 0;
    }

    int run_demo(void) {
        const char *c_hdr = this->no_color ? "" : "\x1b[1;38;2;120;210;255m";
        const char *c_lbl = this->no_color ? "" : "\x1b[38;2;150;235;165m";
        const char *c_dim = this->no_color ? "" : "\x1b[38;2;140;150;170m";
        const char *rst = this->no_color ? "" : "\x1b[0m";

        this->line.clear();
        this->appendf("%s=== devbox — Goose Developer Toolkit ===%s\n\n", c_hdr, rst);
        this->say_line();

        string<arena> raw;
        this->fill(&raw, 16);
        uint8_t *b = (uint8_t *)(void *)raw.c_str();
        string<arena> u4;
        string<arena> u7;
        this->uuids.uuid4(b);
        this->uuids.format(b, &u4);
        this->uuids.uuid7(b);
        this->uuids.format(b, &u7);
        this->line.clear();
        this->appendf("%s$ devbox uuid --v4%s  -> %s\n", c_lbl, rst, u4.c_str());
        this->say_line();
        this->line.clear();
        this->appendf("%s$ devbox uuid --v7%s  -> %s\n", c_lbl, rst, u7.c_str());
        this->say_line();
        u4.drop();
        u7.drop();
        raw.drop();

        string<arena> pw;
        double ent = 0.0;
        this->pwgen.generate(24, true, &pw, &ent);
        long long bits = (long long)(ent + 0.5);
        this->line.clear();
        this->appendf("%s$ devbox pass -l 24%s -> %s%s (~%lld bits entropy)%s\n", c_lbl, rst,
                      pw.c_str(), c_dim, bits, rst);
        this->say_line();
        pw.drop();

        const char *sample = "Heaven Goose Toolkit";
        this->codec.encode((const uint8_t *)sample, strlen(sample), &this->buf);
        this->line.clear();
        this->appendf("%s$ devbox b64 encode%s -> %s\n", c_lbl, rst, this->buf.c_str());
        this->say_line();

        string<arena> hx;
        this->hexer.u64(this->hasher.hash((const uint8_t *)sample, strlen(sample)), &hx);
        this->line.clear();
        this->appendf("%s$ devbox hash%s       -> 0x%s\n", c_lbl, rst, hx.c_str());
        this->say_line();
        hx.drop();

        const char *code = "fn main() {\n    print(\"Hello from Goose!\");\n}\n";
        this->stats.analyze((const uint8_t *)code, strlen(code));
        this->line.clear();
        this->appendf(
            "%s$ devbox stats%s      -> %lld lines, %lld words, %lld bytes (max width %lld)\n",
            c_lbl, rst, (long long)this->stats.lines, (long long)this->stats.words,
            (long long)this->stats.bytes, (long long)this->stats.longest_line);
        this->say_line();
        return 0;
    }

    int cmd_uuid(int nf) {
        bool use_v7 = false;
        long long count = 1;
        int i = 1;
        while (i < nf) {
            const char *a = this->args.at(i);
            if (strcmp(a, "--v7") == 0) use_v7 = true;
            else if (strcmp(a, "--v4") == 0) use_v7 = false;
            else if (strcmp(a, "-n") == 0 && i + 1 < nf) {
                bool ok = false;
                long long n = this->parse_int(this->args.at(i + 1), &ok);
                if (ok && n > 0 && n <= 100) count = n;
                i++;
            }
            i++;
        }
        for (long long k = 0; k < count; k++) {
            string<arena> raw;
            this->fill(&raw, 16);
            uint8_t *b = (uint8_t *)(void *)raw.c_str();
            if (use_v7) {
                if (!this->uuids.uuid7(b)) {
                    fputs("error: uuid7 clock failed\n", stderr);
                    raw.drop();
                    return 1;
                }
            } else {
                this->uuids.uuid4(b);
            }
            string<arena> s;
            this->uuids.format(b, &s);
            this->line.clear();
            this->appendf("%s%s%s\n", this->c_ok, s.c_str(), this->c_rst);
            this->say_line();
            s.drop();
            raw.drop();
        }
        return 0;
    }

    int cmd_pass(int nf) {
        long long length = 20;
        long long count = 1;
        bool syms = true;
        int i = 1;
        while (i < nf) {
            const char *a = this->args.at(i);
            if (strcmp(a, "--no-symbols") == 0) syms = false;
            else if (strcmp(a, "-l") == 0 && i + 1 < nf) {
                bool ok = false;
                long long n = this->parse_int(this->args.at(i + 1), &ok);
                if (ok && n >= 4 && n <= 256) length = n;
                i++;
            } else if (strcmp(a, "-n") == 0 && i + 1 < nf) {
                bool ok = false;
                long long n = this->parse_int(this->args.at(i + 1), &ok);
                if (ok && n > 0 && n <= 50) count = n;
                i++;
            }
            i++;
        }
        for (long long k = 0; k < count; k++) {
            string<arena> pw;
            double ent = 0.0;
            this->pwgen.generate((size_t)length, syms, &pw, &ent);
            long long bits = (long long)(ent + 0.5);
            this->line.clear();
            this->appendf("%s%s%s  (%lld bits)\n", this->c_ok, pw.c_str(), this->c_rst, bits);
            this->say_line();
            pw.drop();
        }
        return 0;
    }

    int cmd_b64(int nf) {
        if (nf < 3) {
            fputs("usage: devbox b64 <encode|decode> <text>\n", stderr);
            return 2;
        }
        const char *mode = this->args.at(1);
        const char *payload = this->args.at(2);
        if (strcmp(mode, "encode") == 0) {
            this->codec.encode((const uint8_t *)payload, strlen(payload), &this->buf);
            this->say_buf();
            return 0;
        }
        if (strcmp(mode, "decode") == 0) {
            if (!this->codec.decode((const uint8_t *)payload, strlen(payload), &this->buf)) {
                fputs("error: invalid base64 input\n", stderr);
                return 1;
            }
            this->say_buf();
            return 0;
        }
        fputs("error: expected encode or decode\n", stderr);
        return 2;
    }

    int cmd_hash(int nf) {
        if (nf < 2) {
            fputs("usage: devbox hash <text>\n", stderr);
            return 2;
        }
        const char *text = this->args.at(1);
        string<arena> hx;
        this->hexer.u64(this->hasher.hash((const uint8_t *)text, strlen(text)), &hx);
        this->line.clear();
        this->appendf("0x%s\n", hx.c_str());
        this->say_line();
        hx.drop();
        return 0;
    }

    bool read_file(const char *path, string<arena> *out) {
        out->clear();
        FILE *f = fopen(path, "rb");
        if (f == (FILE *)0) return false;
        char chunk[4096];
        for (;;) {
            size_t got = fread(chunk, 1, sizeof(chunk), f);
            if (got > 0) this->put_bytes(out, (const uint8_t *)chunk, got);
            if (got < sizeof(chunk)) break;
        }
        fclose(f);
        return true;
    }

    int cmd_stats(int nf) {
        if (nf < 2) {
            fputs("usage: devbox stats <file>\n", stderr);
            return 2;
        }
        const char *path = this->args.at(1);
        string<arena> data;
        if (!this->read_file(path, &data)) {
            fprintf(stderr, "error: cannot read %s\n", path);
            data.drop();
            return 1;
        }
        this->stats.analyze((const uint8_t *)data.c_str(), data.length());
        data.drop();
        this->line.clear();
        this->appendf("file: %s\n", path);
        this->say_line();
        this->line.clear();
        this->appendf("bytes: %lld  lines: %lld  words: %lld  max_line: %lld  non_ascii: %lld\n",
                      (long long)this->stats.bytes, (long long)this->stats.lines,
                      (long long)this->stats.words, (long long)this->stats.longest_line,
                      (long long)this->stats.non_ascii);
        this->say_line();
        return 0;
    }

public:
    Devbox() {
        this->hasher = GooseHash();
        this->hexer = HexText();
        this->rng = Rng();
        this->codec = Base64();
        this->pwgen = PasswordGen();
        this->uuids = UuidGen();
        this->stats = FileStats();
        this->no_color = false;
        this->c_ok = "";
        this->c_rst = "";
    }

    int run(int argc, char **argv) {
        this->no_color = false;
        for (int i = 1; i < argc; i++) {
            if (strcmp(argv[i], "--no-color") == 0) this->no_color = true;
            else this->args.push(argv[i]);
        }
        int nf = (int)this->args.size();
        if (nf == 0 || strcmp(this->args.at(0), "--help") == 0 || strcmp(this->args.at(0), "-h") == 0) {
            this->print_help();
            return 0;
        }
        const char *cmd = this->args.at(0);
        if (strcmp(cmd, "--test") == 0) return this->run_tests();
        if (strcmp(cmd, "demo") == 0) return this->run_demo();
        this->c_ok = this->no_color ? "" : "\x1b[1;38;2;120;230;160m";
        this->c_rst = this->no_color ? "" : "\x1b[0m";
        if (strcmp(cmd, "uuid") == 0) return this->cmd_uuid(nf);
        if (strcmp(cmd, "pass") == 0) return this->cmd_pass(nf);
        if (strcmp(cmd, "b64") == 0) return this->cmd_b64(nf);
        if (strcmp(cmd, "hash") == 0) return this->cmd_hash(nf);
        if (strcmp(cmd, "stats") == 0) return this->cmd_stats(nf);
        fprintf(stderr, "unknown command: %s\n", cmd);
        return 2;
    }

    void drop(void) {
        this->args.drop();
        this->buf.drop();
        this->line.drop();
        this->pwgen.drop();
    }
};

int main(int argc, char **argv) {
    Devbox app = Devbox();
    int rc = app.run(argc, argv);
    app.drop();
    return rc;
}
