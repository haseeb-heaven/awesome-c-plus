/* JSON DOM tier — C+ port of benches/json (anomalyco/blood-benchmarks) `dom` mode.
 *
 *   json_dom dom <path> <iters>
 *
 * Parses the document iters times into a compact arena DOM (values, element
 * lists, object member lists, decoded string arena), walks the DOM after each
 * parse and prints the exact structural digest the yyjson / Blood harnesses
 * print:
 *   iters=.. objs=.. arrs=.. keys=.. strs=.. nums=.. trues=.. falses=..
 *   nulls=.. key_bytes=.. str_bytes=.. key_hash=.. str_hash=.. num_bits_sum=..
 * Keys and strings hash with 64-bit FNV-1a over their decoded bytes; numbers
 * contribute the raw IEEE-754 f64 bits. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cplus/cplus.h"

enum {
    J_NULL = 0,
    J_FALSE = 1,
    J_TRUE = 2,
    J_NUM = 3,
    J_STR = 4,
    J_ARR = 5,
    J_OBJ = 6,
};

#define J_TAG_SHIFT 29u
#define J_A_MASK 0x1FFFFFFFu

typedef struct {
    uint32_t tb;  /* tag in bits 31..29, string arena offset in bits 28..0 */
    uint32_t b;   /* string byte length */
    uint32_t sub; /* subtree span in values (pre-order) */
    uint32_t pad;
    uint64_t bits; /* number: IEEE-754 f64 bits */
} JVal;

typedef struct {
    JVal *vals;
    size_t nvals;
    size_t cap_vals;
    char *strs;
    size_t nstrs;
    size_t cap_strs;
    const char *p;
    const char *end;
    int err;
    uint64_t fnv_offset;
    uint64_t fnv_prime;
} JParser;

static inline uint32_t j_tag(uint32_t tb) { return tb >> J_TAG_SHIFT; }
static inline uint32_t j_a(uint32_t tb) { return tb & J_A_MASK; }
static inline uint32_t j_tb(uint32_t tag, uint32_t a) { return (tag << J_TAG_SHIFT) | a; }

static uint32_t push_val(JParser *ps, uint32_t tag, uint32_t a, uint32_t b, uint64_t bits) {
    if (ps->nvals >= ps->cap_vals) {
        ps->err = 1;
        return 0;
    }
    uint32_t idx = (uint32_t)ps->nvals++;
    ps->vals[idx].tb = j_tb(tag, a);
    ps->vals[idx].b = b;
    ps->vals[idx].sub = 1;
    ps->vals[idx].bits = bits;
    return idx;
}

static void skip_ws(JParser *ps) {
    const char *p = ps->p;
    const char *end = ps->end;
    while (p < end) {
        char c = *p;
        if (c == ' ' || c == '\n' || c == '\r' || c == '\t') p++;
        else break;
    }
    ps->p = p;
}

static int hex4(const char *p, uint32_t *out) {
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) {
        char c = *p;
        uint32_t d;
        if (c >= '0' && c <= '9') d = (uint32_t)(c - '0');
        else if (c >= 'a' && c <= 'f') d = (uint32_t)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') d = (uint32_t)(c - 'A' + 10);
        else return 0;
        v = (v << 4) | d;
        p++;
    }
    *out = v;
    return 1;
}

static void put_utf8(JParser *ps, size_t *n, uint32_t cp) {
    size_t k = *n;
    if (cp <= 0x7F) {
        ps->strs[k++] = (char)cp;
    } else if (cp <= 0x7FF) {
        ps->strs[k++] = (char)(0xC0 | (cp >> 6));
        ps->strs[k++] = (char)(0x80 | (cp & 0x3F));
    } else if (cp <= 0xFFFF) {
        ps->strs[k++] = (char)(0xE0 | (cp >> 12));
        ps->strs[k++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        ps->strs[k++] = (char)(0x80 | (cp & 0x3F));
    } else {
        ps->strs[k++] = (char)(0xF0 | (cp >> 18));
        ps->strs[k++] = (char)(0x80 | ((cp >> 12) & 0x3F));
        ps->strs[k++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        ps->strs[k++] = (char)(0x80 | (cp & 0x3F));
    }
    *n = k;
}

static uint32_t parse_string(JParser *ps) {
    const char *p = ps->p;
    const char *end = ps->end;
    if (p >= end || *p != '"') {
        ps->err = 1;
        return 0;
    }
    p++;
    uint32_t off = (uint32_t)ps->nstrs;
    size_t n = ps->nstrs;
    while (p < end) {
        char c = *p;
        if (c == '"') {
            uint32_t len = (uint32_t)(n - off);
            ps->nstrs = n;
            ps->p = p + 1;
            return push_val(ps, J_STR, off, len, 0);
        }
        if (c == '\\') {
            p++;
            if (p >= end || n + 8 > ps->cap_strs) {
                ps->err = 1;
                return 0;
            }
            char e = *p++;
            switch (e) {
                case '"': ps->strs[n++] = '"'; break;
                case '\\': ps->strs[n++] = '\\'; break;
                case '/': ps->strs[n++] = '/'; break;
                case 'b': ps->strs[n++] = '\b'; break;
                case 'f': ps->strs[n++] = '\f'; break;
                case 'n': ps->strs[n++] = '\n'; break;
                case 'r': ps->strs[n++] = '\r'; break;
                case 't': ps->strs[n++] = '\t'; break;
                case 'u': {
                    if (p + 4 > end) {
                        ps->err = 1;
                        return 0;
                    }
                    uint32_t cp = 0;
                    if (!hex4(p, &cp)) {
                        ps->err = 1;
                        return 0;
                    }
                    p += 4;
                    if (cp >= 0xD800 && cp <= 0xDBFF && p + 6 <= end && *p == '\\' && *(p + 1) == 'u') {
                        uint32_t lo = 0;
                        if (hex4(p + 2, &lo) && lo >= 0xDC00 && lo <= 0xDFFF) {
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                            p += 6;
                        }
                    }
                    if (cp >= 0xD800 && cp <= 0xDFFF) cp = 0xFFFD;
                    put_utf8(ps, &n, cp);
                    break;
                }
                default:
                    ps->err = 1;
                    return 0;
            }
            continue;
        }
        if (n + 1 > ps->cap_strs) {
            ps->err = 1;
            return 0;
        }
        ps->strs[n++] = c;
        p++;
    }
    ps->err = 1;
    return 0;
}

static uint32_t parse_number(JParser *ps) {
    const char *p = ps->p;
    const char *end = ps->end;
    const char *start = p;
    int neg = 0;
    if (p < end && *p == '-') {
        neg = 1;
        p++;
    }
    uint64_t mag = 0;
    int digits = 0;
    int is_int = 1;
    int overflow = 0;
    while (p < end && *p >= '0' && *p <= '9') {
        uint64_t d = (uint64_t)(*p - '0');
        if (mag > (UINT64_MAX - d) / 10) overflow = 1;
        else mag = mag * 10 + d;
        digits++;
        p++;
    }
    if (digits == 0) {
        ps->err = 1;
        return 0;
    }
    if (p < end && *p == '.') {
        is_int = 0;
        p++;
        while (p < end && *p >= '0' && *p <= '9') p++;
    }
    if (p < end && (*p == 'e' || *p == 'E')) {
        is_int = 0;
        p++;
        if (p < end && (*p == '+' || *p == '-')) p++;
        while (p < end && *p >= '0' && *p <= '9') p++;
    }
    double d;
    if (is_int && !overflow) {
        d = (double)mag;
        if (neg) d = -d;
    } else {
        char tmp[64];
        size_t len = (size_t)(p - start);
        if (len >= sizeof(tmp)) {
            ps->err = 1;
            return 0;
        }
        memcpy(tmp, start, len);
        tmp[len] = '\0';
        d = strtod(tmp, NULL);
    }
    ps->p = p;
    uint64_t bits = 0;
    memcpy(&bits, &d, sizeof(bits));
    return push_val(ps, J_NUM, 0, 0, bits);
}

static uint32_t parse_value(JParser *ps);

static uint32_t parse_array(JParser *ps) {
    ps->p++;
    uint32_t node = push_val(ps, J_ARR, 0, 0, 0);
    if (ps->err) return 0;
    skip_ws(ps);
    if (ps->p < ps->end && *ps->p == ']') {
        ps->p++;
        ps->vals[node].sub = (uint32_t)(ps->nvals - node);
        return node;
    }
    for (;;) {
        uint32_t child = parse_value(ps);
        if (ps->err) return 0;
        skip_ws(ps);
        if (ps->p >= ps->end) {
            ps->err = 1;
            return 0;
        }
        char c = *ps->p;
        if (c == ',') {
            ps->p++;
            skip_ws(ps);
            continue;
        }
        if (c == ']') {
            ps->p++;
            break;
        }
        ps->err = 1;
        return 0;
    }
    ps->vals[node].sub = (uint32_t)(ps->nvals - node);
    return node;
}

static uint32_t parse_object(JParser *ps) {
    ps->p++;
    uint32_t node = push_val(ps, J_OBJ, 0, 0, 0);
    if (ps->err) return 0;
    skip_ws(ps);
    if (ps->p < ps->end && *ps->p == '}') {
        ps->p++;
        ps->vals[node].sub = (uint32_t)(ps->nvals - node);
        return node;
    }
    for (;;) {
        skip_ws(ps);
        uint32_t key = parse_string(ps);
        if (ps->err) return 0;
        skip_ws(ps);
        if (ps->p >= ps->end || *ps->p != ':') {
            ps->err = 1;
            return 0;
        }
        ps->p++;
        skip_ws(ps);
        uint32_t val = parse_value(ps);
        if (ps->err) return 0;
        skip_ws(ps);
        if (ps->p >= ps->end) {
            ps->err = 1;
            return 0;
        }
        char c = *ps->p;
        if (c == ',') {
            ps->p++;
            continue;
        }
        if (c == '}') {
            ps->p++;
            break;
        }
        ps->err = 1;
        return 0;
    }
    ps->vals[node].sub = (uint32_t)(ps->nvals - node);
    return node;
}

static uint32_t parse_value(JParser *ps) {
    skip_ws(ps);
    if (ps->p >= ps->end) {
        ps->err = 1;
        return 0;
    }
    char c = *ps->p;
    if (c == '{') return parse_object(ps);
    if (c == '[') return parse_array(ps);
    if (c == '"') return parse_string(ps);
    if (c == 't') {
        if (ps->end - ps->p < 4 || memcmp(ps->p, "true", 4) != 0) {
            ps->err = 1;
            return 0;
        }
        ps->p += 4;
        return push_val(ps, J_TRUE, 0, 0, 0);
    }
    if (c == 'f') {
        if (ps->end - ps->p < 5 || memcmp(ps->p, "false", 5) != 0) {
            ps->err = 1;
            return 0;
        }
        ps->p += 5;
        return push_val(ps, J_FALSE, 0, 0, 0);
    }
    if (c == 'n') {
        if (ps->end - ps->p < 4 || memcmp(ps->p, "null", 4) != 0) {
            ps->err = 1;
            return 0;
        }
        ps->p += 4;
        return push_val(ps, J_NULL, 0, 0, 0);
    }
    if (c == '-' || (c >= '0' && c <= '9')) return parse_number(ps);
    ps->err = 1;
    return 0;
}

typedef struct {
    uint64_t objs, arrs, keys, strs, nums, trues, falses, nulls;
    uint64_t key_bytes, str_bytes, key_hash, str_hash, num_bits;
} JStats;

static inline uint64_t fnv1a(JParser *ps, uint32_t off, uint32_t len) {
    uint64_t h = ps->fnv_offset;
    uint64_t prime = ps->fnv_prime;
    for (uint32_t i = 0; i < len; i++) {
        h = (h ^ (uint64_t)(uint8_t)ps->strs[off + i]) * prime;
    }
    return h;
}

static void walk(JParser *ps, uint32_t idx, JStats *st) {
    uint32_t tb = ps->vals[idx].tb;
    uint32_t tag = j_tag(tb);
    uint32_t a = j_a(tb);
    uint32_t b = ps->vals[idx].b;
    uint32_t end = idx + ps->vals[idx].sub;
    switch (tag) {
        case J_NULL:
            st->nulls++;
            break;
        case J_TRUE:
            st->trues++;
            break;
        case J_FALSE:
            st->falses++;
            break;
        case J_NUM:
            st->nums++;
            st->num_bits += ps->vals[idx].bits;
            break;
        case J_STR:
            st->strs++;
            st->str_bytes += b;
            st->str_hash += fnv1a(ps, a, b);
            break;
        case J_ARR: {
            st->arrs++;
            uint32_t pos = idx + 1;
            while (pos < end) {
                walk(ps, pos, st);
                pos += ps->vals[pos].sub;
            }
            break;
        }
        case J_OBJ: {
            st->objs++;
            uint32_t pos = idx + 1;
            while (pos < end) {
                uint32_t ktb = ps->vals[pos].tb;
                uint32_t koff = j_a(ktb);
                uint32_t klen = ps->vals[pos].b;
                st->keys++;
                st->key_bytes += klen;
                st->key_hash += fnv1a(ps, koff, klen);
                pos++;
                walk(ps, pos, st);
                pos += ps->vals[pos].sub;
            }
            break;
        }
        default:
            break;
    }
}

int main(int argc, char **argv) {
    if (argc != 4) {
        fprintf(stderr, "usage: json_dom dom <path> <iters>\n");
        return 2;
    }
    const char *mode = *(argv + 1);
    const char *path = *(argv + 2);
    const char *iters_s = *(argv + 3);
    if (strcmp(mode, "dom") != 0) {
        fprintf(stderr, "error: only dom mode is implemented\n");
        return 2;
    }
    uint64_t iters = strtoull(iters_s, NULL, 10);
    if (iters == 0) {
        fprintf(stderr, "error: iters must be >= 1\n");
        return 2;
    }

    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        fprintf(stderr, "io error\n");
        return 1;
    }
    long sz = -1;
    if (fseek(f, 0, SEEK_END) == 0) {
        sz = ftell(f);
        if (fseek(f, 0, SEEK_SET) != 0) sz = -1;
    }
    int size_ok = sz >= 0;
    size_t len = size_ok ? (size_t)sz : 0;
    managed char *buf = cplus_new_array(char, len + 1);
    size_t got = 0;
    if (size_ok) got = fread(buf, 1, len, f);
    fclose(f);
    if (!size_ok || got != len) {
        fprintf(stderr, "io error\n");
        return 1;
    }
    buf[len] = '\0';

    JParser ps;
    memset(&ps, 0, sizeof(ps));
    ps.cap_vals = len / 8 + 64;
    ps.cap_strs = len + 64;
    ps.vals = (JVal *)malloc(ps.cap_vals * sizeof(JVal));
    ps.strs = (char *)malloc(ps.cap_strs);
    ps.fnv_offset = 14695981039346656037ULL;
    ps.fnv_prime = 1099511628211ULL;
    if (ps.vals == NULL || ps.strs == NULL) {
        fprintf(stderr, "oom\n");
        return 1;
    }

    JStats st;
    memset(&st, 0, sizeof(st));
    int rc = 0;
    for (uint64_t it = 0; it < iters; it++) {
        ps.nvals = 0;
        ps.nstrs = 0;
        ps.err = 0;
        ps.p = buf;
        ps.end = buf + len;
        uint32_t root = parse_value(&ps);
        if (ps.err) {
            fprintf(stderr, "json error at offset %zu\n", (size_t)(ps.p - buf));
            rc = 1;
            break;
        }
        skip_ws(&ps);
        if (ps.p != ps.end) {
            fprintf(stderr, "json trailing data at offset %zu\n", (size_t)(ps.p - buf));
            rc = 1;
            break;
        }
        walk(&ps, root, &st);
    }
    if (rc == 0) {
        printf("iters=%llu objs=%llu arrs=%llu keys=%llu strs=%llu nums=%llu trues=%llu falses=%llu nulls=%llu key_bytes=%llu str_bytes=%llu key_hash=%016llx str_hash=%016llx num_bits_sum=%016llx\n",
               (unsigned long long)iters, (unsigned long long)st.objs, (unsigned long long)st.arrs,
               (unsigned long long)st.keys, (unsigned long long)st.strs, (unsigned long long)st.nums,
               (unsigned long long)st.trues, (unsigned long long)st.falses, (unsigned long long)st.nulls,
               (unsigned long long)st.key_bytes, (unsigned long long)st.str_bytes,
               (unsigned long long)st.key_hash, (unsigned long long)st.str_hash,
               (unsigned long long)st.num_bits);
    }
    free(ps.vals);
    free(ps.strs);
    return rc;
}
