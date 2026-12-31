/*
 * credis — a Redis-compatible in-memory data server in Modern C+.
 *
 *   credis [--port 6379] [--bind 127.0.0.1] [--dir DIR] [--dbfilename dump.rdb]
 *          [--appendonly yes|no] [--appendfsync everysec] [--requirepass PW]
 *          [--databases 16] [--save ""] [--selftest] [--version] [--help]
 *
 * RESP2/RESP3 protocol, strings / lists / hashes / sets / sorted sets,
 * key expiry, pub/sub, MULTI/EXEC/WATCH, RDB-like snapshots, AOF and INFO.
 *
 * Design: one thread, one poll() loop, non-blocking sockets. Every data
 * structure is heap-backed and freed on delete (dict chaining with rehash at
 * load factor 1, list as a circular deque, sorted set as a dict plus a
 * lazily sorted index). See README.md for the compatibility matrix.
 */
#include <cplus/cplus.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdint.h>
#include <stdarg.h>
#include <ctype.h>
#include <errno.h>
#include <time.h>
#include <signal.h>
#include <unistd.h>
#include <fcntl.h>
#include <poll.h>
#include <math.h>
#include <limits.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/resource.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>

#define CREDIS_VERSION "1.0.0"
#define CREDIS_REDIS_COMPAT "7.2.0"

/* ------------------------------------------------------------------ */
/* small helpers                                                       */
/* ------------------------------------------------------------------ */

static long long now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (long long)ts.tv_sec * 1000LL + (long long)(ts.tv_nsec / 1000000L);
}

static long long now_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000000LL + (long long)(ts.tv_nsec / 1000L);
}

static long long now_sec(void) { return now_ms() / 1000LL; }

/* ------------------------------------------------------------------ */
/* Buf — growable byte buffer (client input/output, replies)           */
/* ------------------------------------------------------------------ */

class Buf {
    CPLUS_NULLABLE char *p;
    size_t len;
    size_t cap;

    Buf(void) {
        this->p = (CPLUS_NULLABLE char *)0;
        this->len = 0;
        this->cap = 0;
    }

    void drop(void) {
        char *pp = this->p;
        if (pp) free(pp);
        this->p = (CPLUS_NULLABLE char *)0;
        this->len = 0;
        this->cap = 0;
    }

    int reserve(size_t extra) {
        char *pp = this->p;
        size_t need = this->len + extra + 1u;
        if (need <= this->cap) return 0;
        size_t ncap = this->cap == 0u ? 256u : this->cap;
        while (ncap < need) ncap *= 2u;
        char *np = (CPLUS_NULLABLE char *)realloc(pp, ncap);
        if (!np) return -1;
        this->p = np;
        this->cap = ncap;
        return 0;
    }

    void add(const char *s, size_t n) {
        if (n == 0u) return;
        if (this->reserve(n) != 0) abort();
        char *pp = this->p;
        memcpy(pp + this->len, s, n);
        this->len += n;
        pp[this->len] = 0;
    }

    void adds(const char *s) { this->add(s, strlen(s)); }

    void addch(char ch) { this->add(&ch, 1u); }

    void addf(const char *fmt, ...) {
        char tmp[1024];
        va_list ap;
        va_start(ap, fmt);
        int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
        va_end(ap);
        if (n <= 0) return;
        if (n < (int)sizeof(tmp)) {
            this->add(tmp, (size_t)n);
            return;
        }
        char *big = (CPLUS_NULLABLE char *)malloc((size_t)n + 1u);
        if (!big) return;
        va_start(ap, fmt);
        vsnprintf(big, (size_t)n + 1u, fmt, ap);
        va_end(ap);
        this->add(big, (size_t)n);
        free(big);
    }

    /* Drop the first n bytes (shifting the remainder to the front). */
    void consume(size_t n) {
        char *pp = this->p;
        if (n >= this->len) {
            this->len = 0;
            if (pp) pp[0] = 0;
            return;
        }
        memmove(pp, pp + n, this->len - n);
        this->len -= n;
        pp[this->len] = 0;
    }

    void reset(void) {
        char *pp = this->p;
        this->len = 0;
        if (pp) pp[0] = 0;
    }

    /* Snapshot writer helpers (little-endian host order, matching the file
       format's fixed layout). */
    void wr_u8(unsigned char v) { this->add((const char *)&v, 1u); }
    void wr_u32(uint32_t v) { this->add((const char *)&v, 4u); }
    void wr_u64(uint64_t v) { this->add((const char *)&v, 8u); }
    void wr_dbl(double d) { this->add((const char *)&d, 8u); }
    void wr_str(const char *s, int len) {
        this->wr_u32((uint32_t)len);
        if (len > 0) this->add(s, (size_t)len);
    }
};

/* ------------------------------------------------------------------ */
/* Str — binary-safe heap string with a NUL terminator                 */
/* ------------------------------------------------------------------ */

class Str {
    char *p;
    int len;
    int cap;

    Str(void) {
        this->p = (CPLUS_NULLABLE char *)0;
        this->len = 0;
        this->cap = 0;
    }

    Str(const char *s, int len) {
        if (len < 0) len = 0;
        int ncap = len < 16 ? 16 : len + 1;
        char *pp = (CPLUS_NULLABLE char *)malloc((size_t)ncap);
        if (pp) {
            if (len > 0 && s) memcpy(pp, s, (size_t)len);
            pp[len] = 0;
            this->p = pp;
            this->len = len;
            this->cap = ncap;
        } else {
            this->p = (CPLUS_NULLABLE char *)0;
            this->len = 0;
            this->cap = 0;
        }
    }

    void drop(void) {
        char *pp = this->p;
        if (pp) free(pp);
        this->p = (CPLUS_NULLABLE char *)0;
        this->len = 0;
        this->cap = 0;
    }

    void reset(void) {
        char *pp = this->p;
        this->len = 0;
        if (pp) pp[0] = 0;
    }

    void assign(const char *data, int len) {
        if (len < 0) len = 0;
        char *pp = this->p;
        if (len + 1 > this->cap) {
            int ncap = this->cap;
            while (ncap < len + 1) ncap *= 2;
            char *np = (CPLUS_NULLABLE char *)realloc(pp, (size_t)ncap);
            if (!np) return;
            pp = np;
            this->p = np;
            this->cap = ncap;
        }
        if (len > 0) memcpy(pp, data, (size_t)len);
        pp[len] = 0;
        this->len = len;
    }

    void cat(const char *data, int len) {
        if (len <= 0) return;
        char *pp = this->p;
        if (this->len + len + 1 > this->cap) {
            int ncap = this->cap;
            while (ncap < this->len + len + 1) ncap *= 2;
            char *np = (CPLUS_NULLABLE char *)realloc(pp, (size_t)ncap);
            if (!np) return;
            pp = np;
            this->p = np;
            this->cap = ncap;
        }
        memcpy(pp + this->len, data, (size_t)len);
        this->len += len;
        pp[this->len] = 0;
    }

    void cats(const char *cstr) { this->cat(cstr, (int)strlen(cstr)); }

    int eqc(const char *cstr) {
        const char *pp = this->p;
        int n = (int)strlen(cstr);
        return this->len == n && memcmp(pp, cstr, (size_t)n) == 0;
    }

    int eq_ci(const char *cstr) {
        const char *pp = this->p;
        int n = (int)strlen(cstr);
        if (this->len != n) return 0;
        return strncasecmp(pp, cstr, (size_t)n) == 0;
    }

    int eqs(const Str *b) {
        const char *ap = this->p;
        const char *bp = b->p;
        return this->len == b->len && memcmp(ap, bp, (size_t)this->len) == 0;
    }
};

static void g_obj_release_impl(void *p) { free(p); }
static void (*g_obj_release)(void *) = g_obj_release_impl;

static char byte_char(unsigned v) {
    int sv = (int)(v & 0xFFu);
    if (sv > 127) sv -= 256;
    return (char)sv;
}

static CPLUS_NULLABLE Str *str_new(const char *s, int len) {
    Str *r = (CPLUS_NULLABLE Str *)malloc(sizeof(Str));
    if (!r) return (CPLUS_NULLABLE Str *)0;
    *r = Str(s, len);
    char *rp = r->p;
    if (!rp) { g_obj_release((void *)r); return (CPLUS_NULLABLE Str *)0; }
    return r;
}

static CPLUS_NULLABLE Str *str_from(const char *cstr) {
    return str_new(cstr, (int)strlen(cstr));
}

static CPLUS_NULLABLE Str *str_dup(const Str *s) { return str_new(s->p, s->len); }

static void str_free(CPLUS_NULLABLE Str *s) {
    if (!s) return;
    s->drop();
    g_obj_release((void *)s);
}

static void (*g_str_free)(CPLUS_NULLABLE Str *) = str_free;

static int str_eqc(const Str *s, const char *cstr) { return s->eqc(cstr); }
static int str_eq_ci(const Str *s, const char *cstr) { return s->eq_ci(cstr); }
static int str_eqs(const Str *a, const Str *b) { return a->eqs(b); }

/* ------------------------------------------------------------------ */
/* numeric parsing helpers (Redis error messages)                      */
/* ------------------------------------------------------------------ */

static int parse_ll(const char *s, long long *out) {
    if (!s || *s == 0) return 0;
    const char *q = s;
    if (*q == '+' || *q == '-') {
        /* Redis rejects a lone sign and accepts an optional sign otherwise */
        if (q[1] == 0) return 0;
        q++;
    }
    while (*q) {
        if (!isdigit((unsigned char)*q)) return 0;
        q++;
    }
    errno = 0;
    CPLUS_NULLABLE char *end = (CPLUS_NULLABLE char *)0;
    long long v = strtoll(s, &end, 10);
    if (errno != 0 || !end || *end != 0) return 0;
    *out = v;
    return 1;
}

/* Redis allows leading/trailing spaces and inf/nan spellings for doubles. */
static int parse_double(const char *s, double *out) {
    if (!s || *s == 0) return 0;
    const char *q = s;
    while (*q && isspace((unsigned char)*q)) q++;
    if (*q == 0) return 0;
    errno = 0;
    CPLUS_NULLABLE char *end = (CPLUS_NULLABLE char *)0;
    double v = strtod(q, &end);
    if (errno == ERANGE) return 0;
    if (!end || end == q) return 0;
    while (*end && isspace((unsigned char)*end)) end++;
    if (*end != 0) return 0;
    if (isnan(v)) return 0;
    *out = v;
    return 1;
}

static void fmt_double(char *out, size_t n, double v) {
    if (isinf(v)) {
        snprintf(out, n, "%s", v > 0 ? "inf" : "-inf");
        return;
    }
    snprintf(out, n, "%.17g", v);
}

static int double_to_str(char *out, size_t n, double v) {
    if (isinf(v)) {
        snprintf(out, n, "%s", v > 0 ? "inf" : "-inf");
        return (int)strlen(out);
    }
    snprintf(out, n, "%.17Lg", (long double)v);
    return (int)strlen(out);
}

/* ------------------------------------------------------------------ */
/* glob-style pattern match ('*', '?', '[abc]', '[^a]', '\\x')        */
/* ------------------------------------------------------------------ */

static int glob_match_len(const char *pat, int plen, const char *s, int slen) {
    int pi = 0, si = 0;
    while (pi < plen) {
        char pc = pat[pi];
        if (pc == '*') {
            while (pi + 1 < plen && pat[pi + 1] == '*') pi++;
            if (pi + 1 == plen) return 1;
            int k = si;
            while (k <= slen) {
                if (glob_match_len(pat + pi + 1, plen - pi - 1, s + k, slen - k)) return 1;
                k++;
            }
            return 0;
        }
        if (si >= slen) return 0;
        if (pc == '?') {
            pi++; si++;
            continue;
        }
        if (pc == '[') {
            int j = pi + 1;
            int neg = 0;
            if (j < plen && pat[j] == '^') { neg = 1; j++; }
            int matched = 0;
            char sc = s[si];
            while (j < plen && pat[j] != ']') {
                if (pat[j] == '\\' && j + 1 < plen) {
                    j++;
                    if (pat[j] == sc) matched = 1;
                    j++;
                } else if (j + 2 < plen && pat[j + 1] == '-' && pat[j + 2] != ']') {
                    if (sc >= pat[j] && sc <= pat[j + 2]) matched = 1;
                    j += 3;
                } else {
                    if (pat[j] == sc) matched = 1;
                    j++;
                }
            }
            if (j < plen && pat[j] == ']') j++;
            if (neg) matched = !matched;
            if (!matched) return 0;
            pi = j;
            si++;
            continue;
        }
        if (pc == '\\' && pi + 1 < plen) {
            pi++;
            pc = pat[pi];
        }
        if (pc != s[si]) return 0;
        pi++;
        si++;
    }
    return si == slen;
}

static int glob_match(const char *pat, const char *s) {
    return glob_match_len(pat, (int)strlen(pat), s, (int)strlen(s));
}

/* ------------------------------------------------------------------ */
/* CRC32 (IEEE) for the snapshot trailer                               */
/* ------------------------------------------------------------------ */

static uint32_t g_crc_table[256];
static int g_crc_ready = 0;

static void crc32_init(void) {
    if (g_crc_ready) return;
    for (uint32_t i = 0; i < 256u; i++) {
        uint32_t c = i;
        for (int k = 0; k < 8; k++) c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        g_crc_table[i] = c;
    }
    g_crc_ready = 1;
}

static uint32_t crc32_update(uint32_t crc, const unsigned char *data, size_t len) {
    crc32_init();
    uint32_t c = crc ^ 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++) c = g_crc_table[(c ^ data[i]) & 0xFFu] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

/* ------------------------------------------------------------------ */
/* Dict — chained hash table with rehash at load factor 1              */
/* ------------------------------------------------------------------ */

class DNode {
    char *key;
    int klen;
    CPLUS_NULLABLE void *val;
    CPLUS_NULLABLE struct DNode *next;

    DNode(void) {
        this->key = (CPLUS_NULLABLE char *)0;
        this->klen = 0;
        this->val = (CPLUS_NULLABLE void *)0;
        this->next = (CPLUS_NULLABLE struct DNode *)0;
    }
};

static uint32_t hash_bytes(const char *s, int len) {
    uint32_t h = 2166136261u;
    for (int i = 0; i < len; i++) {
        h ^= (unsigned char)s[i];
        h *= 16777619u;
    }
    return h;
}

class Dict {
    CPLUS_NULLABLE DNode **buckets;
    int nbuckets;
    int used;

    Dict(void) {
        this->nbuckets = 4;
        this->buckets = (CPLUS_NULLABLE DNode **)calloc((size_t)this->nbuckets, sizeof(DNode *));
        this->used = 0;
    }

    void drop(void) {
        DNode **bk = this->buckets;
        if (bk) {
            for (int i = 0; i < this->nbuckets; i++) {
                CPLUS_NULLABLE DNode *n = bk[i];
                while (n) {
                    CPLUS_NULLABLE DNode *nx = n->next;
                    free(n->key);
                    g_obj_release((void *)n);
                    n = nx;
                }
            }
            free(bk);
        }
        this->buckets = (CPLUS_NULLABLE DNode **)0;
        this->nbuckets = 0;
        this->used = 0;
    }

    void dropStrVals(void) {
        DNode **bk = this->buckets;
        if (bk) {
            for (int i = 0; i < this->nbuckets; i++) {
                CPLUS_NULLABLE DNode *n = bk[i];
                while (n) {
                    CPLUS_NULLABLE DNode *nx = n->next;
                    CPLUS_NULLABLE Str *v = (CPLUS_NULLABLE Str *)n->val;
                    g_str_free(v);
                    free(n->key);
                    g_obj_release((void *)n);
                    n = nx;
                }
            }
            free(bk);
        }
        this->buckets = (CPLUS_NULLABLE DNode **)0;
        this->nbuckets = 0;
        this->used = 0;
    }

    void dropZnodes(void) {
        DNode **bk = this->buckets;
        if (bk) {
            for (int i = 0; i < this->nbuckets; i++) {
                CPLUS_NULLABLE DNode *n = bk[i];
                while (n) {
                    CPLUS_NULLABLE DNode *nx = n->next;
                    g_obj_release(n->val);
                    free(n->key);
                    g_obj_release((void *)n);
                    n = nx;
                }
            }
            free(bk);
        }
        this->buckets = (CPLUS_NULLABLE DNode **)0;
        this->nbuckets = 0;
        this->used = 0;
    }

    CPLUS_NULLABLE DNode *find(const char *key, int klen) {
        DNode **bk = this->buckets;
        if (!bk || this->nbuckets <= 0) return (CPLUS_NULLABLE DNode *)0;
        uint32_t h = hash_bytes(key, klen);
        int b = (int)(h & (uint32_t)(this->nbuckets - 1));
        CPLUS_NULLABLE DNode *n = bk[b];
        while (n) {
            if (n->klen == klen && (klen == 0 || memcmp(n->key, key, (size_t)klen) == 0)) return n;
            n = n->next;
        }
        return (CPLUS_NULLABLE DNode *)0;
    }

    void grow(int nb) {
        CPLUS_NULLABLE DNode **nbk = (CPLUS_NULLABLE DNode **)calloc((size_t)nb, sizeof(DNode *));
        if (!nbk) return;
        DNode **obk = this->buckets;
        for (int i = 0; i < this->nbuckets; i++) {
            CPLUS_NULLABLE DNode *n = obk[i];
            while (n) {
                CPLUS_NULLABLE DNode *nx = n->next;
                uint32_t h = hash_bytes(n->key, n->klen);
                int b = (int)(h & (uint32_t)(nb - 1));
                n->next = nbk[b];
                nbk[b] = n;
                n = nx;
            }
        }
        free(obk);
        this->buckets = nbk;
        this->nbuckets = nb;
    }

    /* Insert or replace; returns 1 when the key is new. */
    int put(const char *key, int klen, CPLUS_NULLABLE void *val) {
        CPLUS_NULLABLE DNode *n = this->find(key, klen);
        if (n) {
            n->val = val;
            return 0;
        }
        if (this->used + 1 > this->nbuckets) this->grow(this->nbuckets * 2);
        n = (CPLUS_NULLABLE DNode *)malloc(sizeof(DNode));
        if (!n) return 0;
        *n = DNode();
        n->key = (CPLUS_NULLABLE char *)malloc((size_t)klen + 1u);
        if (!n->key) { g_obj_release((void *)n); return 0; }
        if (klen > 0) memcpy(n->key, key, (size_t)klen);
        n->key[klen] = 0;
        n->klen = klen;
        n->val = val;
        uint32_t h = hash_bytes(key, klen);
        DNode **bk = this->buckets;
        int b = (int)(h & (uint32_t)(this->nbuckets - 1));
        n->next = bk[b];
        bk[b] = n;
        this->used++;
        if (this->nbuckets > 16 && this->used < this->nbuckets / 4) this->grow(this->nbuckets / 2);
        return 1;
    }

    /* Remove; returns 1 when found. The value pointer is handed back to caller. */
    int del(const char *key, int klen, CPLUS_NULLABLE void **out_val) {
        DNode **bk = this->buckets;
        if (!bk || this->nbuckets <= 0) return 0;
        uint32_t h = hash_bytes(key, klen);
        int b = (int)(h & (uint32_t)(this->nbuckets - 1));
        CPLUS_NULLABLE DNode *n = bk[b];
        CPLUS_NULLABLE DNode *prev = (CPLUS_NULLABLE DNode *)0;
        while (n) {
            if (n->klen == klen && (klen == 0 || memcmp(n->key, key, (size_t)klen) == 0)) {
                if (prev != (CPLUS_NULLABLE DNode *)0) prev->next = n->next;
                else bk[b] = n->next;
                this->used--;
                if (out_val) *out_val = n->val;
                free(n->key);
                g_obj_release((void *)n);
                if (this->nbuckets > 16 && this->used < this->nbuckets / 4) this->grow(this->nbuckets / 2);
                return 1;
            }
            prev = n;
            n = n->next;
        }
        return 0;
    }
};

static CPLUS_NULLABLE Dict *dict_new(void) {
    Dict *d = (CPLUS_NULLABLE Dict *)malloc(sizeof(Dict));
    if (!d) return (CPLUS_NULLABLE Dict *)0;
    *d = Dict();
    if (!d->buckets) { g_obj_release((void *)d); return (CPLUS_NULLABLE Dict *)0; }
    return d;
}

static void dict_free_plain(CPLUS_NULLABLE Dict *d) {
    if (!d) return;
    d->drop();
    g_obj_release((void *)d);
}

static void dict_free_strvals(CPLUS_NULLABLE Dict *d) {
    if (!d) return;
    d->dropStrVals();
    g_obj_release((void *)d);
}

static void dict_free_znodes(CPLUS_NULLABLE Dict *d) {
    if (!d) return;
    d->dropZnodes();
    g_obj_release((void *)d);
}

static void (*g_dict_free_plain)(CPLUS_NULLABLE Dict *) = dict_free_plain;

/* ------------------------------------------------------------------ */
/* List — circular deque of Str                                        */
/* ------------------------------------------------------------------ */

class List {
    CPLUS_NULLABLE Str **items;
    int cap;
    int len;
    int head;

    List(void) {
        this->cap = 8;
        this->items = (CPLUS_NULLABLE Str **)calloc((size_t)this->cap, sizeof(Str *));
        this->len = 0;
        this->head = 0;
    }

    void drop(void) {
        Str **it = this->items;
        if (it) {
            for (int i = 0; i < this->len; i++) {
                int idx = (this->head + i) % this->cap;
                g_str_free(it[idx]);
            }
            free(it);
        }
        this->items = (CPLUS_NULLABLE Str **)0;
        this->cap = 0;
        this->len = 0;
        this->head = 0;
    }

    void grow(void) {
        int ncap = this->cap * 2;
        CPLUS_NULLABLE Str **ni = (CPLUS_NULLABLE Str **)calloc((size_t)ncap, sizeof(Str *));
        if (!ni) return;
        Str **it = this->items;
        for (int i = 0; i < this->len; i++) ni[i] = it[(this->head + i) % this->cap];
        this->items = ni;
        this->cap = ncap;
        this->head = 0;
        g_obj_release((void *)it);
    }

    CPLUS_NULLABLE Str *at(int i) {
        if (i < 0) i += this->len;
        if (i < 0 || i >= this->len) return (CPLUS_NULLABLE Str *)0;
        Str **it = this->items;
        return it[(this->head + i) % this->cap];
    }

    void push_head(Str *s) {
        if (this->len + 1 > this->cap) this->grow();
        Str **it = this->items;
        this->head = (this->head - 1 + this->cap) % this->cap;
        it[this->head] = s;
        this->len++;
    }

    void push_tail(Str *s) {
        if (this->len + 1 > this->cap) this->grow();
        Str **it = this->items;
        it[(this->head + this->len) % this->cap] = s;
        this->len++;
    }

    CPLUS_NULLABLE Str *pop_head(void) {
        if (this->len == 0) return (CPLUS_NULLABLE Str *)0;
        Str **it = this->items;
        CPLUS_NULLABLE Str *s = it[this->head];
        it[this->head] = (CPLUS_NULLABLE Str *)0;
        this->head = (this->head + 1) % this->cap;
        this->len--;
        return s;
    }

    CPLUS_NULLABLE Str *pop_tail(void) {
        if (this->len == 0) return (CPLUS_NULLABLE Str *)0;
        Str **it = this->items;
        int idx = (this->head + this->len - 1) % this->cap;
        CPLUS_NULLABLE Str *s = it[idx];
        it[idx] = (CPLUS_NULLABLE Str *)0;
        this->len--;
        return s;
    }

    void set_at(int i, Str *s) {
        if (i < 0) i += this->len;
        if (i < 0 || i >= this->len) { g_str_free(s); return; }
        Str **it = this->items;
        int idx = (this->head + i) % this->cap;
        g_str_free(it[idx]);
        it[idx] = s;
    }
};

static CPLUS_NULLABLE List *list_new(void) {
    List *l = (CPLUS_NULLABLE List *)malloc(sizeof(List));
    if (!l) return (CPLUS_NULLABLE List *)0;
    *l = List();
    if (!l->items) { g_obj_release((void *)l); return (CPLUS_NULLABLE List *)0; }
    return l;
}

static void list_free(CPLUS_NULLABLE List *l) {
    if (!l) return;
    l->drop();
    g_obj_release((void *)l);
}

static void (*g_list_free)(CPLUS_NULLABLE List *) = list_free;

/* ------------------------------------------------------------------ */
/* Zset — dict (member -> ZNode) + lazily sorted index                 */
/* ------------------------------------------------------------------ */

class ZNode {
    const char *member;
    int mlen;
    double score;

    ZNode(void) {
        this->member = (const char *)0;
        this->mlen = 0;
        this->score = 0.0;
    }
};

static int znode_cmp(const void *a, const void *b) {
    const ZNode *x = *(const ZNode *const *)a;
    const ZNode *y = *(const ZNode *const *)b;
    if (x->score < y->score) return -1;
    if (x->score > y->score) return 1;
    int n = x->mlen < y->mlen ? x->mlen : y->mlen;
    int c = n > 0 ? memcmp(x->member, y->member, (size_t)n) : 0;
    if (c != 0) return c;
    if (x->mlen < y->mlen) return -1;
    if (x->mlen > y->mlen) return 1;
    return 0;
}

class Zset {
    CPLUS_NULLABLE Dict *d;
    CPLUS_NULLABLE ZNode **sorted;
    int nsorted;
    int dirty;

    Zset(void) {
        this->d = dict_new();
        this->sorted = (CPLUS_NULLABLE ZNode **)0;
        this->nsorted = 0;
        this->dirty = 1;
    }

    void drop(void) {
        ZNode **srt = this->sorted;
        if (srt) free(srt);
        dict_free_znodes(this->d);
        this->sorted = (CPLUS_NULLABLE ZNode **)0;
        this->d = (CPLUS_NULLABLE Dict *)0;
        this->nsorted = 0;
        this->dirty = 1;
    }

    void sort(void) {
        if (!this->dirty) return;
        int n = this->d->used;
        this->nsorted = n;
        ZNode **srt = this->sorted;
        if (srt) { free(srt); srt = (CPLUS_NULLABLE ZNode **)0; this->sorted = srt; }
        if (n > 0) {
            srt = (CPLUS_NULLABLE ZNode **)malloc(sizeof(ZNode *) * (size_t)n);
            if (!srt) { this->nsorted = 0; return; }
            int k = 0;
            for (int i = 0; i < this->d->nbuckets; i++) {
                DNode **bk = this->d->buckets;
                CPLUS_NULLABLE DNode *dn = bk[i];
                while (dn && k < n) {
                    CPLUS_NULLABLE ZNode *zn = (CPLUS_NULLABLE ZNode *)dn->val;
                    if (zn) srt[k++] = zn;
                    dn = dn->next;
                }
            }
            this->sorted = srt;
            this->nsorted = k;
            if (k > 1) qsort(srt, (size_t)k, sizeof(ZNode *), znode_cmp);
        }
        this->dirty = 0;
    }

    CPLUS_NULLABLE ZNode *find(const char *member, int mlen) {
        CPLUS_NULLABLE DNode *dn = this->d->find(member, mlen);
        if (!dn) return (CPLUS_NULLABLE ZNode *)0;
        return (CPLUS_NULLABLE ZNode *)dn->val;
    }

    /* Insert or update. Returns 1 if newly added. */
    int add(const char *member, int mlen, double score) {
        CPLUS_NULLABLE ZNode *zn = this->find(member, mlen);
        if (zn) {
            zn->score = score;
            this->dirty = 1;
            return 0;
        }
        zn = (CPLUS_NULLABLE ZNode *)malloc(sizeof(ZNode));
        if (!zn) return 0;
        *zn = ZNode();
        this->d->put(member, mlen, (void *)zn);
        CPLUS_NULLABLE DNode *dn = this->d->find(member, mlen);
        zn->member = dn ? dn->key : member;
        zn->mlen = mlen;
        zn->score = score;
        this->dirty = 1;
        return 1;
    }

    CPLUS_NULLABLE ZNode *remove(const char *member, int mlen) {
        CPLUS_NULLABLE void *v = (CPLUS_NULLABLE void *)0;
        if (!this->d->del(member, mlen, &v)) return (CPLUS_NULLABLE ZNode *)0;
        this->dirty = 1;
        return (CPLUS_NULLABLE ZNode *)v;
    }
};

static CPLUS_NULLABLE Zset *zset_new(void) {
    Zset *z = (CPLUS_NULLABLE Zset *)malloc(sizeof(Zset));
    if (!z) return (CPLUS_NULLABLE Zset *)0;
    *z = Zset();
    return z;
}

static void zset_free(CPLUS_NULLABLE Zset *z) {
    if (!z) return;
    z->drop();
    g_obj_release((void *)z);
}

/* ------------------------------------------------------------------ */
/* Obj — one value of any supported type                               */
/* ------------------------------------------------------------------ */

#define OBJ_STRING 0
#define OBJ_LIST 1
#define OBJ_HASH 2
#define OBJ_SET 3
#define OBJ_ZSET 4

class Obj {
    int type;
    CPLUS_NULLABLE Str *s;
    CPLUS_NULLABLE List *l;
    CPLUS_NULLABLE Dict *h;
    CPLUS_NULLABLE Dict *set;
    CPLUS_NULLABLE Zset *z;
    long long size_hint;

    Obj(void) {
        this->type = 0;
        this->s = (CPLUS_NULLABLE Str *)0;
        this->l = (CPLUS_NULLABLE List *)0;
        this->h = (CPLUS_NULLABLE Dict *)0;
        this->set = (CPLUS_NULLABLE Dict *)0;
        this->z = (CPLUS_NULLABLE Zset *)0;
        this->size_hint = 0;
    }

    Obj(int type) {
        this->type = type;
        this->s = (CPLUS_NULLABLE Str *)0;
        this->l = (CPLUS_NULLABLE List *)0;
        this->h = (CPLUS_NULLABLE Dict *)0;
        this->set = (CPLUS_NULLABLE Dict *)0;
        this->z = (CPLUS_NULLABLE Zset *)0;
        this->size_hint = 0;
    }

    void drop(void) {
        if (this->s) str_free(this->s);
        if (this->l) list_free(this->l);
        if (this->h) dict_free_strvals(this->h);
        if (this->set) dict_free_plain(this->set);
        if (this->z) zset_free(this->z);
        this->s = (CPLUS_NULLABLE Str *)0;
        this->l = (CPLUS_NULLABLE List *)0;
        this->h = (CPLUS_NULLABLE Dict *)0;
        this->set = (CPLUS_NULLABLE Dict *)0;
        this->z = (CPLUS_NULLABLE Zset *)0;
    }
};

static const char *type_name(int type) {
    switch (type) {
        case OBJ_STRING: return "string";
        case OBJ_LIST: return "list";
        case OBJ_HASH: return "hash";
        case OBJ_SET: return "set";
        case OBJ_ZSET: return "zset";
        default: return "none";
    }
}

static CPLUS_NULLABLE Obj *obj_new(int type) {
    Obj *o = (CPLUS_NULLABLE Obj *)calloc(1, sizeof(Obj));
    if (!o) return (CPLUS_NULLABLE Obj *)0;
    *o = Obj(type);
    return o;
}

static void obj_free(CPLUS_NULLABLE Obj *o) {
    if (!o) return;
    o->drop();
    g_obj_release((void *)o);
}

static CPLUS_NULLABLE Obj *obj_new_string(const char *data, int len) {
    Obj *o = obj_new(OBJ_STRING);
    if (!o) return (CPLUS_NULLABLE Obj *)0;
    o->s = str_new(data, len);
    if (!o->s) { g_obj_release((void *)o); return (CPLUS_NULLABLE Obj *)0; }
    return o;
}

/* ------------------------------------------------------------------ */
/* Keyspace                                                            */
/* ------------------------------------------------------------------ */

class KeyEntry {
    char *key;
    int klen;
    int type;
    CPLUS_NULLABLE Obj *o;
    long long expire_at; /* absolute unix ms, 0 = no expiry */
    CPLUS_NULLABLE struct KeyEntry *hnext;
    CPLUS_NULLABLE struct KeyEntry *lprev;
    CPLUS_NULLABLE struct KeyEntry *lnext;

    KeyEntry(void) {
        this->key = (CPLUS_NULLABLE char *)0;
        this->klen = 0;
        this->type = 0;
        this->o = (CPLUS_NULLABLE Obj *)0;
        this->expire_at = 0;
        this->hnext = (CPLUS_NULLABLE struct KeyEntry *)0;
        this->lprev = (CPLUS_NULLABLE struct KeyEntry *)0;
        this->lnext = (CPLUS_NULLABLE struct KeyEntry *)0;
    }
};

static void signal_modified(int dbid, const char *key, int klen);

class Db {
    CPLUS_NULLABLE KeyEntry **buckets;
    int nbuckets;
    int used;
    int expires;
    CPLUS_NULLABLE KeyEntry *head;
    CPLUS_NULLABLE KeyEntry *tail;

    Db(void) {
        this->buckets = (CPLUS_NULLABLE KeyEntry **)0;
        this->nbuckets = 0;
        this->used = 0;
        this->expires = 0;
        this->head = (CPLUS_NULLABLE KeyEntry *)0;
        this->tail = (CPLUS_NULLABLE KeyEntry *)0;
    }

    void init(void) {
        this->nbuckets = 16;
        this->buckets = (CPLUS_NULLABLE KeyEntry **)calloc((size_t)this->nbuckets, sizeof(KeyEntry *));
        this->used = 0;
        this->expires = 0;
        this->head = (CPLUS_NULLABLE KeyEntry *)0;
        this->tail = (CPLUS_NULLABLE KeyEntry *)0;
    }

    void grow(int nb) {
        CPLUS_NULLABLE KeyEntry **nbk = (CPLUS_NULLABLE KeyEntry **)calloc((size_t)nb, sizeof(KeyEntry *));
        if (!nbk) return;
        KeyEntry **bk = this->buckets;
        for (int i = 0; i < this->nbuckets; i++) {
            CPLUS_NULLABLE KeyEntry *e = bk[i];
            while (e) {
                CPLUS_NULLABLE KeyEntry *nx = e->hnext;
                int b = (int)(hash_bytes(e->key, e->klen) & (uint32_t)(nb - 1));
                e->hnext = nbk[b];
                nbk[b] = e;
                e = nx;
            }
        }
        this->buckets = nbk;
        this->nbuckets = nb;
        g_obj_release((void *)bk);
    }

    void drop(void) {
        if (!this->buckets) return;
        CPLUS_NULLABLE KeyEntry *e = this->head;
        while (e) {
            CPLUS_NULLABLE KeyEntry *nx = e->lnext;
            obj_free(e->o);
            free(e->key);
            g_obj_release((void *)e);
            e = nx;
        }
        free(this->buckets);
        this->buckets = (CPLUS_NULLABLE KeyEntry **)0;
        this->head = (CPLUS_NULLABLE KeyEntry *)0;
        this->tail = (CPLUS_NULLABLE KeyEntry *)0;
        this->used = 0;
        this->expires = 0;
    }

    void unlink_entry(KeyEntry *e) {
        // remove from hash chain
        KeyEntry **bk = this->buckets;
        int b = (int)(hash_bytes(e->key, e->klen) & (uint32_t)(this->nbuckets - 1));
        CPLUS_NULLABLE KeyEntry *cur = bk[b];
        CPLUS_NULLABLE KeyEntry *prev = (CPLUS_NULLABLE KeyEntry *)0;
        while (cur) {
            if (cur == e) {
                if (prev != (CPLUS_NULLABLE KeyEntry *)0) prev->hnext = cur->hnext;
                else bk[b] = cur->hnext;
                break;
            }
            prev = cur;
            cur = cur->hnext;
        }
        // remove from list
        if (e->lprev) e->lprev->lnext = e->lnext;
        else this->head = e->lnext;
        if (e->lnext) e->lnext->lprev = e->lprev;
        else this->tail = e->lprev;
        if (e->expire_at != 0) this->expires--;
        this->used--;
    }

    /* Raw lookup without touching expiry. */
    CPLUS_NULLABLE KeyEntry *find(const char *key, int klen) {
        KeyEntry **bk = this->buckets;
        if (!bk || this->nbuckets <= 0) return (CPLUS_NULLABLE KeyEntry *)0;
        int b = (int)(hash_bytes(key, klen) & (uint32_t)(this->nbuckets - 1));
        CPLUS_NULLABLE KeyEntry *e = bk[b];
        while (e) {
            if (e->klen == klen && (klen == 0 || memcmp(e->key, key, (size_t)klen) == 0)) return e;
            e = e->hnext;
        }
        return (CPLUS_NULLABLE KeyEntry *)0;
    }

    void delete_entry(int dbid, KeyEntry *e) {
        int klen = e->klen;
        char kbuf[512];
        int copied = 0;
        if (klen < (int)sizeof(kbuf)) {
            if (klen > 0) memcpy(kbuf, e->key, (size_t)klen);
            kbuf[klen] = 0;
            copied = 1;
        }
        this->unlink_entry(e);
        obj_free(e->o);
        free(e->key);
        g_obj_release((void *)e);
        if (copied) signal_modified(dbid, kbuf, klen);
        if (this->used > 0 && this->used < this->nbuckets / 4 && this->nbuckets > 16) this->grow(this->nbuckets / 2);
    }

    /* Lookup that lazily expires the key (returns NULL when gone). */
    CPLUS_NULLABLE KeyEntry *lookup(int dbid, const char *key, int klen) {
        CPLUS_NULLABLE KeyEntry *e = this->find(key, klen);
        if (!e) return (CPLUS_NULLABLE KeyEntry *)0;
        if (e->expire_at != 0 && e->expire_at <= now_ms()) {
            this->delete_entry(dbid, e);
            return (CPLUS_NULLABLE KeyEntry *)0;
        }
        return e;
    }

    /* Create (or fetch) the entry for a key of the given type; returns NULL on
     * an existing key of another type (caller replies WRONGTYPE). */
    CPLUS_NULLABLE KeyEntry *add(int dbid, const char *key, int klen, int type, CPLUS_NULLABLE Obj *o, int *wrongtype) {
        (void)dbid;
        *wrongtype = 0;
        if (this->used + 1 > this->nbuckets) this->grow(this->nbuckets * 2);
        KeyEntry *e = (CPLUS_NULLABLE KeyEntry *)malloc(sizeof(KeyEntry));
        if (!e) return (CPLUS_NULLABLE KeyEntry *)0;
        *e = KeyEntry();
        e->key = (CPLUS_NULLABLE char *)malloc((size_t)klen + 1u);
        if (!e->key) { g_obj_release((void *)e); return (CPLUS_NULLABLE KeyEntry *)0; }
        if (klen > 0) memcpy(e->key, key, (size_t)klen);
        e->key[klen] = 0;
        e->klen = klen;
        e->type = type;
        e->o = o;
        e->expire_at = 0;
        KeyEntry **bk = this->buckets;
        int b = (int)(hash_bytes(key, klen) & (uint32_t)(this->nbuckets - 1));
        e->hnext = bk[b];
        bk[b] = e;
        e->lprev = this->tail;
        e->lnext = (CPLUS_NULLABLE KeyEntry *)0;
        if (this->tail) this->tail->lnext = e;
        else this->head = e;
        this->tail = e;
        this->used++;
        return e;
    }

    /* Remove a key (by name) and report whether it existed. */
    int del(int dbid, const char *key, int klen) {
        CPLUS_NULLABLE KeyEntry *e = this->lookup(dbid, key, klen);
        if (!e) return 0;
        this->delete_entry(dbid, e);
        return 1;
    }

    void set_expire(KeyEntry *e, long long at_ms) {
        if (e->expire_at != 0 && at_ms == 0) this->expires--;
        if (e->expire_at == 0 && at_ms != 0) this->expires++;
        e->expire_at = at_ms;
    }

    /* Active expiry: sweep a slice of the insertion-order list. */
    int expire_cycle(int dbid, int budget) {
        int removed = 0;
        CPLUS_NULLABLE KeyEntry *e = this->head;
        long long t = now_ms();
        int checked = 0;
        while (e && checked < budget) {
            CPLUS_NULLABLE KeyEntry *nx = e->lnext;
            checked++;
            if (e->expire_at != 0 && e->expire_at <= t) {
                this->delete_entry(dbid, e);
                removed++;
            }
            e = nx;
        }
        return removed;
    }
};

/* ------------------------------------------------------------------ */
/* Server state                                                        */
/* ------------------------------------------------------------------ */

#define MAX_DBS 64
#define MAX_CMDS 256

class VerCell {
    long long ver;
    VerCell(long long v) { this->ver = v; }
    VerCell(void) { this->ver = 0; }
};

typedef struct Client Client;

class Server {
    int port;
    char bind_addr[64];
    char dir[512];
    char dbfilename[128];
    int appendonly;
    int appendfsync; /* 0 always, 1 everysec, 2 no */
    char requirepass[256];
    int ndbs;
    CPLUS_NULLABLE Db *dbs;
    int listen_fd;
    int port_actual;
    long long start_ms;
    unsigned long long total_conns;
    unsigned long long total_cmds;
    unsigned long long total_reads;
    unsigned long long total_writes;
    unsigned long long keyspace_hits;
    unsigned long long keyspace_misses;
    unsigned long long expired_keys;
    unsigned long long dirty_changes;
    long long last_save_time;
    long long last_aof_rewrite_ms;
    long long last_bgsave_ms;
    int aof_fd;
    int aof_rewriting;
    unsigned long long aof_size;
    long long aof_last_sync_ms;
    CPLUS_NULLABLE Dict *watchver;
    long long flush_ver[MAX_DBS];
    unsigned long long cmd_calls[MAX_CMDS];
    unsigned long long cmd_usec[MAX_CMDS];
    int running;
    int shutdown_save;
    int verbose;
    long long maxmemory;

    Server(void) {
        char *ba = this->bind_addr;
        char *dr = this->dir;
        char *df = this->dbfilename;
        char *rp = this->requirepass;
        this->port = 6379;
        ba[0] = 0;
        dr[0] = 0;
        df[0] = 0;
        this->appendonly = 0;
        this->appendfsync = 1;
        rp[0] = 0;
        this->ndbs = 16;
        this->dbs = (CPLUS_NULLABLE Db *)0;
        this->listen_fd = -1;
        this->port_actual = 0;
        this->start_ms = 0;
        this->total_conns = 0;
        this->total_cmds = 0;
        this->total_reads = 0;
        this->total_writes = 0;
        this->keyspace_hits = 0;
        this->keyspace_misses = 0;
        this->expired_keys = 0;
        this->dirty_changes = 0;
        this->last_save_time = 0;
        this->last_aof_rewrite_ms = 0;
        this->last_bgsave_ms = 0;
        this->aof_fd = -1;
        this->aof_rewriting = 0;
        this->aof_size = 0;
        this->aof_last_sync_ms = 0;
        this->watchver = (CPLUS_NULLABLE Dict *)0;
        this->running = 1;
        this->shutdown_save = 0;
        this->verbose = 0;
        this->maxmemory = 0;
    }

    void defaults(void);
    int init_storage(void);
    Db *db_at(int i) {
        Db *d = this->dbs;
        return &d[i];
    }
    void drop(void) {
        if (this->dbs) {
            for (int i = 0; i < this->ndbs; i++) {
                Db *slot = this->db_at(i);
                slot->drop();
            }
            g_obj_release((void *)this->dbs);
            this->dbs = (CPLUS_NULLABLE Db *)0;
        }
        if (this->watchver) {
            dict_free_plain(this->watchver);
            this->watchver = (CPLUS_NULLABLE Dict *)0;
        }
    }
    void signal_modified(int dbid, const char *key, int klen);
    long long key_version(int dbid, const char *key, int klen);
    void aof_append_raw(const char *data, size_t len);
    void aof_maybe_sync(void);
    int aof_open_append(void);
    void aof_emit_cmd(Buf *b, int argc, const char **parts, const int *lens);
    void aof_rewrite(void);
    int aof_replay(const char *path);
    void propagate_command(Client *c, int argc, CPLUS_NULLABLE Str **argv);
    int persist_save_rdb(const char *why);
    int persist_load_rdb(const char *path);
    int persist_load_all(void);
};

static Server g_srv;

/* ------------------------------------------------------------------ */
/* Command descriptor + Client                                         */
/* ------------------------------------------------------------------ */

#define CMD_WRITE 1
#define CMD_NOMULTI 2
#define CMD_PUBSUB 4
#define CMD_ADMIN 8
#define CMD_SUBOK 16

typedef int (*CmdFn)(Client *c, int argc, CPLUS_NULLABLE Str **argv);

typedef struct Cmd {
    const char *name;
    int arity; /* like Redis: includes the command name; negative = minimum */
    int flags;
    CmdFn fn;
} Cmd;

static CPLUS_NULLABLE const Cmd *cmd_lookup(const char *name, int len);
static int cmd_table_count(void);
static CPLUS_NULLABLE const Cmd *cmd_at(int i);

class WatchRec {
    int db;
    CPLUS_NULLABLE char *key;
    int klen;
    long long ver;
    long long flush;

    WatchRec(void) {
        this->db = 0;
        this->key = (CPLUS_NULLABLE char *)0;
        this->klen = 0;
        this->ver = 0;
        this->flush = 0;
    }
};

class QCmd {
    int argc;
    CPLUS_NULLABLE Str **argv;

    QCmd(void) {
        this->argc = 0;
        this->argv = (CPLUS_NULLABLE Str **)0;
    }
};

static int fmt_i64(char *dst, long long v);

class Client {
    int fd;
    Buf in;
    Buf outbuf;
    int db;
    int resp;
    int authenticated;
    int close_after;
    int in_multi;
    int multi_dirty;
    CPLUS_NULLABLE QCmd *queue;
    int qlen;
    int qcap;
    CPLUS_NULLABLE WatchRec *watches;
    int nwatch;
    int wcap;
    CPLUS_NULLABLE Dict *subs; /* channel name -> (void *)1 */
    CPLUS_NULLABLE Str **pats;
    int npats;
    int patcap;
    char name[128];
    int id;
    int is_monitor;
    int subscribed_any;
    int evict_next;
    Buf prop; /* canonical form of a write command for AOF propagation */
    int prop_argc;
    int no_prop;
    int loading;

    Client(void) {
        char *nm = this->name;
        this->fd = -1;
        this->db = 0;
        this->resp = 2;
        this->authenticated = 0;
        this->close_after = 0;
        this->in_multi = 0;
        this->multi_dirty = 0;
        this->queue = (CPLUS_NULLABLE QCmd *)0;
        this->qlen = 0;
        this->qcap = 0;
        this->watches = (CPLUS_NULLABLE WatchRec *)0;
        this->nwatch = 0;
        this->wcap = 0;
        this->subs = (CPLUS_NULLABLE Dict *)0;
        this->pats = (CPLUS_NULLABLE Str **)0;
        this->npats = 0;
        this->patcap = 0;
        this->id = 0;
        this->is_monitor = 0;
        this->subscribed_any = 0;
        this->evict_next = 0;
        this->prop_argc = 0;
        this->no_prop = 0;
        this->loading = 0;
        nm[0] = 0;
    }

    void drop(void);
    int sub_count(void);
    void queue_command(int argc, CPLUS_NULLABLE Str **argv);
    void queue_clear(void);
    void watches_clear(void);
    void read_input(void);
    void write_output(void);
    CPLUS_NULLABLE KeyEntry *lookup_key(const Str *k);
    CPLUS_NULLABLE KeyEntry *lookup_key_quiet(const Str *k);

    void add_raw(const char *s) { this->outbuf.add(s, strlen(s)); }

    void add_simple(const char *s) {
        this->outbuf.addch('+');
        this->outbuf.adds(s);
        this->outbuf.add("\r\n", 2u);
    }

    void add_ok(void) { this->add_raw("+OK\r\n"); }

    void add_err(const char *fmt, ...) {
        char tmp[512];
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(tmp, sizeof(tmp), fmt, ap);
        va_end(ap);
        this->outbuf.addch('-');
        this->outbuf.adds(tmp);
        this->outbuf.add("\r\n", 2u);
    }

    void add_hdr_num(char prefix, long long v) {
        char t[26];
        t[0] = prefix;
        int n = fmt_i64(t + 1, v);
        t[n + 1] = '\r';
        t[n + 2] = '\n';
        this->outbuf.add(t, (size_t)(n + 3));
    }

    void add_long(long long v) { this->add_hdr_num(':', v); }

    void add_bulk(const char *s, int len) {
        this->add_hdr_num('$', (long long)len);
        if (len > 0) this->outbuf.add(s, (size_t)len);
        this->outbuf.add("\r\n", 2u);
    }

    void add_bulk_cstr(const char *s) { this->add_bulk(s, (int)strlen(s)); }

    void add_null(void) {
        if (this->resp >= 3) this->add_raw("_\r\n");
        else this->add_raw("$-1\r\n");
    }

    void add_bulk_str(CPLUS_NULLABLE const Str *s) {
        if (!s) this->add_null();
        else this->add_bulk(s->p, s->len);
    }

    void add_array(long long n) { this->add_hdr_num('*', n); }

    void add_map(long long n) {
        if (this->resp >= 3) this->add_hdr_num('%', n);
        else this->add_hdr_num('*', n * 2);
    }

    void add_set_hdr(long long n) {
        if (this->resp >= 3) this->add_hdr_num('~', n);
        else this->add_hdr_num('*', n);
    }

    void add_push_hdr(long long n) {
        if (this->resp >= 3) this->add_hdr_num('>', n);
        else this->add_hdr_num('*', n);
    }

    void add_null_array(void) {
        if (this->resp >= 3) this->add_raw("_\r\n");
        else this->add_raw("*-1\r\n");
    }

    void add_double(double v) {
        char tmp[64];
        if (this->resp >= 3) {
            if (isinf(v)) snprintf(tmp, sizeof(tmp), "%s", v > 0 ? "inf" : "-inf");
            else snprintf(tmp, sizeof(tmp), "%.17g", v);
            this->outbuf.addch(',');
            this->outbuf.adds(tmp);
            this->outbuf.add("\r\n", 2u);
            return;
        }
        fmt_double(tmp, sizeof(tmp), v);
        this->add_bulk_cstr(tmp);
    }

    void add_wrongtype(void) {
        this->add_err("WRONGTYPE Operation against a key holding the wrong kind of value");
    }

    void add_nokey(void) { this->add_err("ERR no such key"); }

    void prop_reset(void) {
        this->prop.len = 0;
        this->prop_argc = 0;
        char *pp = this->prop.p;
        if (pp) pp[0] = 0;
    }

    void prop_arg(const char *s, int len) {
        this->prop_argc++;
        this->prop.addf("$%d\r\n", len);
        if (len > 0) this->prop.add(s, (size_t)len);
        this->prop.add("\r\n", 2u);
    }

    void prop_arg_cstr(const char *s) { this->prop_arg(s, (int)strlen(s)); }

    void prop_arg_ll(long long v) {
        char tmp[32];
        snprintf(tmp, sizeof(tmp), "%lld", v);
        this->prop_arg(tmp, (int)strlen(tmp));
    }
};

class ClientList {
    CPLUS_NULLABLE Client **items;
    int n;
    int cap;

    ClientList(void) {
        this->items = (CPLUS_NULLABLE Client **)0;
        this->n = 0;
        this->cap = 0;
    }

    void drop(void) {
        Client **it = this->items;
        if (it) free(it);
        this->items = (CPLUS_NULLABLE Client **)0;
        this->n = 0;
        this->cap = 0;
    }

    void add(Client *c) {
        if (this->n >= this->cap) {
            int nc = this->cap == 0 ? 16 : this->cap * 2;
            Client **it = this->items;
            CPLUS_NULLABLE Client **nn = (CPLUS_NULLABLE Client **)realloc(it, sizeof(Client *) * (size_t)nc);
            if (!nn) return;
            this->items = nn;
            this->cap = nc;
        }
        Client **it = this->items;
        it[this->n] = c;
        this->n++;
    }

    void remove_at(int idx) {
        Client **it = this->items;
        if (idx < 0 || idx >= this->n) return;
        for (int i = idx; i < this->n - 1; i++) it[i] = it[i + 1];
        this->n--;
    }

    int count(void) { return this->n; }

    CPLUS_NULLABLE Client *at(int i) {
        Client **it = this->items;
        if (i < 0 || i >= this->n) return (CPLUS_NULLABLE Client *)0;
        return it[i];
    }
};

static ClientList g_clients;
static int g_next_client_id = 1;
static int g_aof_fd_override = -1;

/* ------------------------------------------------------------------ */
/* Reply helpers                                                       */
/* ------------------------------------------------------------------ */

static int fmt_i64(char *dst, long long v) {
    char tmp[24];
    int n = 0;
    unsigned long long u = 0;
    if (v < 0) u = (unsigned long long)(-(v + 1)) + 1ULL;
    else u = (unsigned long long)v;
    while (u > 0) {
        unsigned digit = (unsigned)(u % 10ULL);
        tmp[n++] = (char)(48 + (int)digit);
        u /= 10ULL;
    }
    int k = 0;
    if (v < 0) dst[k++] = '-';
    while (n > 0) dst[k++] = tmp[--n];
    if (k == 0) dst[k++] = '0';
    return k;
}

/* ------------------------------------------------------------------ */
/* WATCH bookkeeping                                                   */
/* ------------------------------------------------------------------ */

static void watchkey(int dbid, const char *key, int klen, char *out, int outsz) {
    snprintf(out, (size_t)outsz, "%d:", dbid);
    int hl = (int)strlen(out);
    int n = klen;
    if (hl + n >= outsz) n = outsz - hl - 1;
    if (n > 0) memcpy(out + hl, key, (size_t)n);
    out[hl + n] = 0;
}

static void signal_modified(int dbid, const char *key, int klen) {
    if (dbid < 0 || dbid >= MAX_DBS) return;
    g_srv.dirty_changes++;
    if (!g_srv.watchver) return;
    char kb[600];
    watchkey(dbid, key, klen, kb, (int)sizeof(kb));
    CPLUS_NULLABLE DNode *dn = g_srv.watchver->find(kb, (int)strlen(kb));
    if (dn) {
        CPLUS_NULLABLE VerCell *vc = (CPLUS_NULLABLE VerCell *)dn->val;
        if (vc) vc->ver++;
        return;
    }
    CPLUS_NULLABLE VerCell *vc = (CPLUS_NULLABLE VerCell *)malloc(sizeof(VerCell));
    if (!vc) return;
    vc->ver = 1;
    g_srv.watchver->put(kb, (int)strlen(kb), (void *)vc);
}

static long long key_version(int dbid, const char *key, int klen) {
    if (!g_srv.watchver) return 0;
    char kb[600];
    watchkey(dbid, key, klen, kb, (int)sizeof(kb));
    CPLUS_NULLABLE DNode *dn = g_srv.watchver->find(kb, (int)strlen(kb));
    if (!dn) return 0;
    CPLUS_NULLABLE VerCell *vc = (CPLUS_NULLABLE VerCell *)dn->val;
    return vc ? vc->ver : 0;
}

/* ------------------------------------------------------------------ */
/* AOF and snapshot hooks (implemented in the persistence section)     */
/* ------------------------------------------------------------------ */


/* ------------------------------------------------------------------ */
/* Protocol parsing (RESP2/RESP3 multibulk + inline commands)          */
/* ------------------------------------------------------------------ */

static char g_perr[160];

static int line_end(const char *p, size_t len, size_t start, size_t *nl) {
    for (size_t i = start; i < len; i++) {
        if (p[i] == '\n') {
            *nl = i;
            return 1;
        }
        if (i - start > 1024u) return -1;
    }
    return 0;
}

static int parse_ll_span(const char *p, size_t cnt, long long *out) {
    char tmp[64];
    while (cnt > 0 && (p[cnt - 1] == '\r' || p[cnt - 1] == ' ' || p[cnt - 1] == '\t')) cnt--;
    if (cnt == 0 || cnt >= sizeof(tmp)) return 0;
    memcpy(tmp, p, cnt);
    tmp[cnt] = 0;
    return parse_ll(tmp, out);
}

/* Returns 1 on success, 0 when more data is needed, -1 on protocol error
 * (g_perr holds the message). */
static int parse_multibulk(const char *p, size_t len, size_t *consumed, int *argc_out, CPLUS_NULLABLE Str ***argv_out) {
    size_t nl = 0;
    int le = line_end(p, len, 0, &nl);
    if (le == 0) return 0;
    if (le < 0) { snprintf(g_perr, sizeof(g_perr), "invalid multibulk length"); return -1; }
    long long n = 0;
    if (!parse_ll_span(p + 1, nl - 1, &n)) {
        snprintf(g_perr, sizeof(g_perr), "invalid multibulk length");
        return -1;
    }
    if (n > 1024LL * 1024LL) {
        snprintf(g_perr, sizeof(g_perr), "invalid multibulk length");
        return -1;
    }
    size_t pos = nl + 1;
    if (n <= 0) {
        *consumed = pos;
        *argc_out = 0;
        *argv_out = (CPLUS_NULLABLE Str **)0;
        return 1;
    }
    CPLUS_NULLABLE Str **argv = (CPLUS_NULLABLE Str **)calloc((size_t)n, sizeof(Str *));
    if (!argv) { snprintf(g_perr, sizeof(g_perr), "out of memory"); return -1; }
    for (long long i = 0; i < n; i++) {
        if (pos >= len) {
            for (long long k = 0; k < i; k++) str_free(argv[k]);
            free(argv);
            return 0;
        }
        if (p[pos] != '$') {
            for (long long k = 0; k < i; k++) str_free(argv[k]);
            free(argv);
            snprintf(g_perr, sizeof(g_perr), "expected '$', got '%c'", p[pos]);
            return -1;
        }
        size_t bnl = 0;
        int ble = line_end(p, len, pos, &bnl);
        if (ble == 0) {
            for (long long k = 0; k < i; k++) str_free(argv[k]);
            free(argv);
            return 0;
        }
        if (ble < 0) {
            for (long long k = 0; k < i; k++) str_free(argv[k]);
            free(argv);
            snprintf(g_perr, sizeof(g_perr), "invalid bulk length");
            return -1;
        }
        long long blen = 0;
        if (!parse_ll_span(p + pos + 1, bnl - pos - 1, &blen) || blen < 0 || blen > 512LL * 1024LL * 1024LL) {
            for (long long k = 0; k < i; k++) str_free(argv[k]);
            free(argv);
            snprintf(g_perr, sizeof(g_perr), "invalid bulk length");
            return -1;
        }
        size_t data_start = bnl + 1;
        if (data_start + (size_t)blen + 2u > len) {
            for (long long k = 0; k < i; k++) str_free(argv[k]);
            free(argv);
            return 0;
        }
        CPLUS_NULLABLE Str *s = str_new(p + data_start, (int)blen);
        if (!s) {
            for (long long k = 0; k < i; k++) str_free(argv[k]);
            free(argv);
            snprintf(g_perr, sizeof(g_perr), "out of memory");
            return -1;
        }
        argv[i] = s;
        pos = data_start + (size_t)blen + 2u;
    }
    *consumed = pos;
    *argc_out = (int)n;
    *argv_out = argv;
    return 1;
}

static int split_inline(const char *p, size_t len, int *argc_out, CPLUS_NULLABLE Str ***argv_out) {
    CPLUS_NULLABLE Str **argv = (CPLUS_NULLABLE Str **)calloc(len + 1u, sizeof(Str *));
    if (!argv) return -1;
    int argc = 0;
    size_t i = 0;
    while (i < len) {
        while (i < len && (p[i] == ' ' || p[i] == '\t' || p[i] == '\r')) i++;
        if (i >= len) break;
        Buf tok;
        int ok = 1;
        if (p[i] == '"' || p[i] == '\'') {
            char q = p[i];
            i++;
            while (i < len && p[i] != q) {
                if (p[i] == '\\' && q == '"' && i + 1 < len) {
                    i++;
                    char e = p[i];
                    if (e == 'n') tok.addch('\n');
                    else if (e == 'r') tok.addch('\r');
                    else if (e == 't') tok.addch('\t');
                    else if (e == 'x' && i + 2 < len) {
                        char hx[3];
                        hx[0] = p[i + 1];
                        hx[1] = p[i + 2];
                        hx[2] = 0;
                        int hv = (int)strtol(hx, (CPLUS_NULLABLE char **)0, 16);
                        tok.addch((char)hv);
                        i += 2;
                    } else tok.addch(e);
                } else {
                    tok.addch(p[i]);
                }
                i++;
            }
            if (i >= len) ok = 0;
            else i++;
            if (i < len && p[i] != ' ' && p[i] != '\t' && p[i] != '\r') ok = 0;
        } else {
            while (i < len && p[i] != ' ' && p[i] != '\t' && p[i] != '\r') {
                tok.addch(p[i]);
                i++;
            }
        }
        if (!ok) {
            for (int k = 0; k < argc; k++) str_free(argv[k]);
            free(argv);
            snprintf(g_perr, sizeof(g_perr), "unbalanced quotes in request");
            return -1;
        }
        CPLUS_NULLABLE Str *s = str_new(tok.p ? tok.p : "", (int)tok.len);
        if (!s) break;
        argv[argc++] = s;
    }
    *argc_out = argc;
    *argv_out = argv;
    return 0;
}

/* Returns 1 = parsed, 0 = need more data, -1 = protocol error. */
static int parse_command(const char *p, size_t len, size_t *consumed, int *argc_out, CPLUS_NULLABLE Str ***argv_out) {
    *argc_out = 0;
    *argv_out = (CPLUS_NULLABLE Str **)0;
    if (len == 0) return 0;
    if (p[0] == '*') return parse_multibulk(p, len, consumed, argc_out, argv_out);
    size_t nl = 0;
    int le = line_end(p, len, 0, &nl);
    if (le == 0) {
        if (len > 65536u) { snprintf(g_perr, sizeof(g_perr), "too big inline request"); return -1; }
        return 0;
    }
    if (le < 0) { snprintf(g_perr, sizeof(g_perr), "too big inline request"); return -1; }
    size_t line_len = nl;
    if (line_len > 0 && p[line_len - 1] == '\r') line_len--;
    *consumed = nl + 1;
    if (split_inline(p, line_len, argc_out, argv_out) != 0) return -1;
    return 1;
}

/* ------------------------------------------------------------------ */
/* Command statistics                                                  */
/* ------------------------------------------------------------------ */

static void stat_record(CPLUS_NULLABLE const Cmd *cmd, long long usec);

static void run_command(Client *c, CPLUS_NULLABLE const Cmd *cmd, int argc, CPLUS_NULLABLE Str **argv);

/* ------------------------------------------------------------------ */
/* Client lifecycle                                                    */
/* ------------------------------------------------------------------ */

static CPLUS_NULLABLE Client *client_new(int fd) {
    Client *c = (CPLUS_NULLABLE Client *)calloc(1, sizeof(Client));
    if (!c) return (CPLUS_NULLABLE Client *)0;
    *c = Client();
    c->fd = fd;
    c->resp = 2;
    c->authenticated = g_srv.requirepass[0] == 0 ? 1 : 0;
    c->id = g_next_client_id++;
    c->db = 0;
    return c;
}

void Client::drop(void) {
    CPLUS_NULLABLE QCmd *q = this->queue;
    CPLUS_NULLABLE WatchRec *w = this->watches;
    CPLUS_NULLABLE Str **pt = this->pats;
    for (int i = 0; i < this->qlen; i++) {
        for (int k = 0; k < q[i].argc; k++) str_free(q[i].argv[k]);
        if (q[i].argv) free(q[i].argv);
    }
    if (q) free(q);
    for (int i = 0; i < this->nwatch; i++) free(w[i].key);
    if (w) free(w);
    if (this->subs) dict_free_plain(this->subs);
    for (int i = 0; i < this->npats; i++) str_free(pt[i]);
    if (pt) free(pt);
    this->in.drop();
    this->outbuf.drop();
    this->prop.drop();
    if (this->fd >= 0) close(this->fd);
    this->queue = (CPLUS_NULLABLE QCmd *)0;
    this->qlen = 0;
    this->qcap = 0;
    this->watches = (CPLUS_NULLABLE WatchRec *)0;
    this->nwatch = 0;
    this->wcap = 0;
    this->subs = (CPLUS_NULLABLE Dict *)0;
    this->pats = (CPLUS_NULLABLE Str **)0;
    this->npats = 0;
    this->patcap = 0;
    this->fd = -1;
}

static void client_free(Client *c) {
    if (!c) return;
    c->drop();
    g_obj_release((void *)c);
}

int Client::sub_count(void) {
    int n = 0;
    if (this->subs) n += this->subs->used;
    n += this->npats;
    return n;
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                            */
/* ------------------------------------------------------------------ */

static Db *cur_db(Client *c) { return g_srv.db_at(c->db); }

CPLUS_NULLABLE KeyEntry *Client::lookup_key(const Str *k) {
    Db *slot1 = g_srv.db_at(this->db);
    CPLUS_NULLABLE KeyEntry *e = slot1->lookup(this->db, k->p, k->len);
    if (e) g_srv.keyspace_hits++;
    else g_srv.keyspace_misses++;
    return e;
}

CPLUS_NULLABLE KeyEntry *Client::lookup_key_quiet(const Str *k) {
    Db *slot2 = g_srv.db_at(this->db);
    return slot2->lookup(this->db, k->p, k->len);
}

static void monitor_feed(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    int any = 0;
    for (int i = 0; i < g_clients.count(); i++) {
        Client *slot3 = g_clients.at(i);
        if (slot3 && slot3->is_monitor && slot3 != c) any = 1;
    }
    if (!any) return;
    Buf line;
    line.addf("+%lld.%06lld [%d %s]", now_sec(), (long long)(now_ms() % 1000LL) * 1000LL, c->db, c->name[0] ? c->name : "client");
    for (int i = 0; i < argc; i++) {
        line.adds(" \"");
        for (int k = 0; k < argv[i]->len; k++) {
            char ch = argv[i]->p[k];
            if (ch == '"' || ch == '\\') line.addch('\\');
            if (ch == '\n' || ch == '\r') line.addch(' ');
            else line.addch(ch);
        }
        line.addch('"');
    }
    line.add("\r\n", 2u);
    for (int i = 0; i < g_clients.count(); i++) {
        Client *m = g_clients.at(i);
        if (m && m->is_monitor && m != c) m->outbuf.add(line.p, line.len);
    }
}

void Client::queue_command(int argc, CPLUS_NULLABLE Str **argv) {
    if (this->qlen >= this->qcap) {
        int nc = this->qcap == 0 ? 8 : this->qcap * 2;
        CPLUS_NULLABLE QCmd *nq = (CPLUS_NULLABLE QCmd *)realloc(this->queue, sizeof(QCmd) * (size_t)nc);
        if (!nq) return;
        this->queue = nq;
        this->qcap = nc;
    }
    CPLUS_NULLABLE Str **copy = (CPLUS_NULLABLE Str **)calloc((size_t)argc, sizeof(Str *));
    if (!copy) return;
    for (int i = 0; i < argc; i++) copy[i] = str_dup(argv[i]);
    CPLUS_NULLABLE QCmd *q = this->queue;
    q[this->qlen].argc = argc;
    q[this->qlen].argv = copy;
    this->qlen++;
}

void Client::queue_clear(void) {
    CPLUS_NULLABLE QCmd *q = this->queue;
    for (int i = 0; i < this->qlen; i++) {
        for (int k = 0; k < q[i].argc; k++) str_free(q[i].argv[k]);
        if (q[i].argv) free(q[i].argv);
    }
    this->qlen = 0;
}

void Client::watches_clear(void) {
    CPLUS_NULLABLE WatchRec *w = this->watches;
    for (int i = 0; i < this->nwatch; i++) free(w[i].key);
    this->nwatch = 0;
}

static int is_subscribed_mode_blocked(const Cmd *cmd) {
    if (cmd->flags & CMD_SUBOK) return 0;
    return 1;
}

static void dispatch(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    CPLUS_NULLABLE const Cmd *cmd = cmd_lookup(argv[0]->p, argv[0]->len);
    if (!cmd) {
        Buf eb;
        eb.adds("ERR unknown command '");
        eb.add(argv[0]->p, (size_t)argv[0]->len > 64u ? 64u : (size_t)argv[0]->len);
        eb.adds("', with args beginning with: ");
        for (int i = 1; i < argc && i < 4; i++) {
            eb.addch('\'');
            eb.add(argv[i]->p, (size_t)argv[i]->len > 32 ? 32u : (size_t)argv[i]->len);
            eb.adds("' ");
        }
        char msg[256];
        snprintf(msg, sizeof(msg), "%.250s", eb.p ? eb.p : "ERR unknown command");
        c->add_err("%s", msg);
        eb.drop();
        if (c->in_multi) c->multi_dirty = 1;
        return;
    }
    if (cmd->arity > 0 && argc != cmd->arity) {
        c->add_err("ERR wrong number of arguments for '%s' command", cmd->name);
        if (c->in_multi) c->multi_dirty = 1;
        return;
    }
    if (cmd->arity < 0 && argc < -cmd->arity) {
        c->add_err("ERR wrong number of arguments for '%s' command", cmd->name);
        if (c->in_multi) c->multi_dirty = 1;
        return;
    }
    if (!c->authenticated && !(cmd->flags & CMD_ADMIN) && strcmp(cmd->name, "auth") != 0 &&
        strcmp(cmd->name, "hello") != 0 && strcmp(cmd->name, "quit") != 0 && strcmp(cmd->name, "reset") != 0) {
        c->add_err("NOAUTH Authentication required.");
        return;
    }
    if (c->in_multi && (cmd->flags & CMD_NOMULTI)) {
        int allowed = strcmp(cmd->name, "multi") == 0 || strcmp(cmd->name, "exec") == 0 ||
                      strcmp(cmd->name, "discard") == 0 || strcmp(cmd->name, "watch") == 0 ||
                      strcmp(cmd->name, "quit") == 0 || strcmp(cmd->name, "reset") == 0;
        if (!allowed) {
            c->add_err("ERR %s is not allowed in transactions", cmd->name);
            return;
        }
    }
    if (c->in_multi && !(cmd->flags & CMD_NOMULTI)) {
        c->queue_command(argc, argv);
        c->add_simple("QUEUED");
        return;
    }
    if (c->resp == 2 && c->sub_count() > 0 && is_subscribed_mode_blocked(cmd)) {
        c->add_err("ERR Can't execute '%s': only (P|S)SUBSCRIBE / (P|S)UNSUBSCRIBE / PING / QUIT / RESET are allowed in this context", cmd->name);
        return;
    }
    run_command(c, cmd, argc, argv);
}

static void stat_record(CPLUS_NULLABLE const Cmd *cmd, long long usec);

static void run_command(Client *c, CPLUS_NULLABLE const Cmd *cmd, int argc, CPLUS_NULLABLE Str **argv) {
    long long t0 = now_us();
    int r = cmd->fn(c, argc, argv);
    long long usec = now_us() - t0;
    stat_record(cmd, usec);
    g_srv.total_cmds++;
    if ((cmd->flags & CMD_WRITE) && !c->loading) {
        if (!c->no_prop) {
            if (c->prop.len > 0) {
                if (c->prop_argc > 0) {
                    char hdr[32];
                    int hn = snprintf(hdr, sizeof(hdr), "*%d\r\n", c->prop_argc);
                    g_srv.aof_append_raw(hdr, (size_t)hn);
                }
                g_srv.aof_append_raw(c->prop.p, c->prop.len);
            } else g_srv.propagate_command(c, argc, argv);
        }
    }
    c->prop_reset();
    c->no_prop = 0;
    if (r == 1) c->close_after = 1;
}

static void process_input(Client *c) {
    for (;;) {
        if (c->close_after) break;
        size_t off = 0;
        while (off < c->in.len && (c->in.p[off] == '\r' || c->in.p[off] == '\n')) off++;
        if (off > 0) c->in.consume(off);
        if (c->in.len == 0) break;
        int argc = 0;
        CPLUS_NULLABLE Str **argv = (CPLUS_NULLABLE Str **)0;
        size_t consumed = 0;
        int st = parse_command(c->in.p, c->in.len, &consumed, &argc, &argv);
        if (st == 0) break;
        if (st < 0) {
            c->add_err("ERR Protocol error: %s", g_perr);
            c->close_after = 1;
            break;
        }
        c->in.consume(consumed);
        if (argc <= 0) {
            if (argv) free(argv);
            continue;
        }
        if (!c->loading) monitor_feed(c, argc, argv);
        dispatch(c, argc, argv);
        for (int i = 0; i < argc; i++) str_free(argv[i]);
        free(argv);
        if (c->outbuf.len > 64u * 1024u * 1024u) break;
    }
}

/* ------------------------------------------------------------------ */
/* Generic key commands                                                */
/* ------------------------------------------------------------------ */

static int cmd_del(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    Db *kdb = cur_db(c);
    long long n = 0;
    for (int i = 1; i < argc; i++) n += kdb->del(c->db, argv[i]->p, argv[i]->len);
    if (n == 0) c->no_prop = 1;
    c->add_long(n);
    return 0;
}

static int cmd_exists(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    long long n = 0;
    for (int i = 1; i < argc; i++) {
        if (c->lookup_key(argv[i])) n++;
    }
    c->add_long(n);
    return 0;
}

static int cmd_type(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (!e) c->add_simple("none");
    else c->add_simple(type_name(e->type));
    return 0;
}

static int cmd_keys(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    Db *db = cur_db(c);
    long long n = 0;
    CPLUS_NULLABLE KeyEntry *e = db->head;
    long long t = now_ms();
    while (e) {
        if (!(e->expire_at != 0 && e->expire_at <= t) && glob_match_len(argv[1]->p, argv[1]->len, e->key, e->klen)) n++;
        e = e->lnext;
    }
    c->add_array(n);
    e = db->head;
    while (e) {
        if (!(e->expire_at != 0 && e->expire_at <= t) && glob_match_len(argv[1]->p, argv[1]->len, e->key, e->klen)) c->add_bulk(e->key, e->klen);
        e = e->lnext;
    }
    return 0;
}

static int cmd_randomkey(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    (void)argv;
    Db *db = cur_db(c);
    if (db->used == 0) {
        c->add_null();
        return 0;
    }
    int pick = (int)(rand() % db->used);
    CPLUS_NULLABLE KeyEntry *e = db->head;
    int i = 0;
    while (e && i < pick) {
        e = e->lnext;
        i++;
    }
    if (!e) c->add_null();
    else c->add_bulk(e->key, e->klen);
    return 0;
}

static int cmd_touch(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    long long n = 0;
    for (int i = 1; i < argc; i++) {
        if (c->lookup_key(argv[i])) n++;
    }
    c->no_prop = 1;
    c->add_long(n);
    return 0;
}

static int cmd_rename(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    int nx = str_eq_ci(argv[0], "RENAMENX");
    (void)argc;
    Db *db = cur_db(c);
    CPLUS_NULLABLE KeyEntry *src = c->lookup_key(argv[1]);
    if (!src) {
        c->add_nokey();
        return 0;
    }
    int same = str_eqs(argv[1], argv[2]);
    if (same) {
        if (nx) c->add_long(0);
        else c->add_ok();
        c->no_prop = 1;
        return 0;
    }
    CPLUS_NULLABLE KeyEntry *dst = c->lookup_key(argv[2]);
    if (dst && nx) {
        c->add_long(0);
        c->no_prop = 1;
        return 0;
    }
    Obj *o = src->o;
    long long exp = src->expire_at;
    int type = src->type;
    src->o = (CPLUS_NULLABLE Obj *)0;
    db->delete_entry(c->db, src);
    if (dst) db->delete_entry(c->db, dst);
    int wt = 0;
    CPLUS_NULLABLE KeyEntry *ne = db->add(c->db, argv[2]->p, argv[2]->len, type, o, &wt);
    if (ne) {
        db->set_expire(ne, exp);
        signal_modified(c->db, argv[2]->p, argv[2]->len);
    }
    if (nx) c->add_long(1);
    else c->add_ok();
    return 0;
}

/* Shallow-deep copy of a whole value. */
static CPLUS_NULLABLE Obj *obj_dup(CPLUS_NULLABLE const Obj *o) {
    if (!o) return (CPLUS_NULLABLE Obj *)0;
    if (o->type == OBJ_STRING) return obj_new_string(o->s->p, o->s->len);
    CPLUS_NULLABLE Obj *n = obj_new(o->type);
    if (!n) return (CPLUS_NULLABLE Obj *)0;
    if (o->type == OBJ_LIST) {
        n->l = list_new();
        for (int i = 0; i < o->l->len; i++) n->l->push_tail(str_dup(o->l->at(i)));
    } else if (o->type == OBJ_HASH) {
        n->h = dict_new();
        for (int i = 0; i < o->h->nbuckets; i++) {
            CPLUS_NULLABLE DNode *dn = o->h->buckets[i];
            while (dn) {
                CPLUS_NULLABLE Str *v = (CPLUS_NULLABLE Str *)dn->val;
                n->h->put(dn->key, dn->klen, (void *)str_dup(v));
                dn = dn->next;
            }
        }
    } else if (o->type == OBJ_SET) {
        n->set = dict_new();
        for (int i = 0; i < o->set->nbuckets; i++) {
            CPLUS_NULLABLE DNode *dn = o->set->buckets[i];
            while (dn) {
                n->set->put(dn->key, dn->klen, (void *)0);
                dn = dn->next;
            }
        }
    } else if (o->type == OBJ_ZSET) {
        n->z = zset_new();
        for (int i = 0; i < o->z->d->nbuckets; i++) {
            CPLUS_NULLABLE DNode *dn = o->z->d->buckets[i];
            while (dn) {
                CPLUS_NULLABLE ZNode *zn = (CPLUS_NULLABLE ZNode *)dn->val;
                if (zn) n->z->add(dn->key, dn->klen, zn->score);
                dn = dn->next;
            }
        }
    }
    return n;
}

static int cmd_copy(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    int dstdb = c->db;
    int replace = 0;
    for (int i = 3; i < argc; i++) {
        if (str_eq_ci(argv[i], "REPLACE")) replace = 1;
        else if (str_eq_ci(argv[i], "DB")) {
            if (i + 1 >= argc) {
                c->add_err("ERR syntax error");
                return 0;
            }
            long long v = 0;
            if (!parse_ll(argv[++i]->p, &v)) {
                c->add_err("ERR value is not an integer or out of range");
                return 0;
            }
            if (v < 0 || v >= g_srv.ndbs) {
                c->add_err("ERR DB index is out of range");
                return 0;
            }
            dstdb = (int)v;
        } else {
            c->add_err("ERR syntax error");
            return 0;
        }
    }
    CPLUS_NULLABLE KeyEntry *src = c->lookup_key(argv[1]);
    if (!src) {
        c->add_long(0);
        c->no_prop = 1;
        return 0;
    }
    if (dstdb == c->db && str_eqs(argv[1], argv[2])) {
        c->add_err("ERR source and destination objects are the same");
        return 0;
    }
    Db *slot4 = g_srv.db_at(dstdb);
    CPLUS_NULLABLE KeyEntry *dst = slot4->lookup(dstdb, argv[2]->p, argv[2]->len);
    if (dst && !replace) {
        c->add_long(0);
        c->no_prop = 1;
        return 0;
    }
    Db *slot5 = g_srv.db_at(dstdb);
    if (dst) slot5->delete_entry(dstdb, dst);
    int wt = 0;
    Db *slot6 = g_srv.db_at(dstdb);
    CPLUS_NULLABLE KeyEntry *ne = slot6->add(dstdb, argv[2]->p, argv[2]->len, src->type, obj_dup(src->o), &wt);
    Db *slot7 = g_srv.db_at(dstdb);
    if (ne) slot7->set_expire(ne, src->expire_at);
    c->add_long(1);
    c->no_prop = 1;
    return 0;
}

/* EXPIRE / PEXPIRE / EXPIREAT / PEXPIREAT [NX|XX|GT|LT] */
static int expire_generic(Client *c, CPLUS_NULLABLE Str **argv, int argc, int unit_ms, int absolute) {
    Db *db = cur_db(c);
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    long long v = 0;
    if (!parse_ll(argv[2]->p, &v)) {
        c->add_err("ERR value is not an integer or out of range");
        return 0;
    }
    int nx = 0, xx = 0, gt = 0, lt = 0;
    for (int i = 3; i < argc; i++) {
        if (str_eq_ci(argv[i], "NX")) nx = 1;
        else if (str_eq_ci(argv[i], "XX")) xx = 1;
        else if (str_eq_ci(argv[i], "GT")) gt = 1;
        else if (str_eq_ci(argv[i], "LT")) lt = 1;
        else {
            c->add_err("ERR Unsupported option %s", argv[i]->p);
            return 0;
        }
    }
    if (nx && (xx || gt || lt)) {
        c->add_err("ERR NX and XX, GT or LT options at the same time are not compatible");
        return 0;
    }
    if (gt && lt) {
        c->add_err("ERR GT and LT options at the same time are not compatible");
        return 0;
    }
    if (v > LLONG_MAX / 1000LL - 2LL) {
        c->add_err("ERR invalid expire time in '%s' command", argv[0]->p);
        return 0;
    }
    if (!e) {
        c->add_long(0);
        c->no_prop = 1;
        return 0;
    }
    long long now = now_ms();
    long long when = 0;
    if (unit_ms) when = absolute ? v : now + v;
    else when = absolute ? v * 1000LL : now + v * 1000LL;
    long long cur = e->expire_at;
    int ok = 1;
    if (nx && cur != 0) ok = 0;
    if (xx && cur == 0) ok = 0;
    if (gt && (cur == 0 || when <= cur)) ok = 0;
    if (lt && cur != 0 && when >= cur) ok = 0;
    if (!ok) {
        c->add_long(0);
        c->no_prop = 1;
        return 0;
    }
    c->prop_reset();
    if (when <= now) {
        db->delete_entry(c->db, e);
        c->prop_arg_cstr("DEL");
        c->prop_arg(argv[1]->p, argv[1]->len);
    } else {
        db->set_expire(e, when);
        c->prop_arg_cstr("PEXPIREAT");
        c->prop_arg(argv[1]->p, argv[1]->len);
        c->prop_arg_ll(when);
        signal_modified(c->db, argv[1]->p, argv[1]->len);
    }
    c->add_long(1);
    return 0;
}

static int cmd_expire(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    return expire_generic(c, argv, argc, 0, 0);
}

static int cmd_pexpire(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    return expire_generic(c, argv, argc, 1, 0);
}

static int cmd_expireat(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    return expire_generic(c, argv, argc, 0, 1);
}

static int cmd_pexpireat(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    return expire_generic(c, argv, argc, 1, 1);
}

static int ttl_generic(Client *c, CPLUS_NULLABLE Str **argv, int ms, int absolute) {
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (!e) {
        c->add_long(-2);
        return 0;
    }
    if (e->expire_at == 0) {
        c->add_long(-1);
        return 0;
    }
    long long v = e->expire_at;
    if (ms) {
        if (!absolute) v = v - now_ms();
    } else {
        if (absolute) v = v / 1000LL;
        else v = (v - now_ms() + 500LL) / 1000LL;
    }
    c->add_long(v);
    return 0;
}

static int cmd_ttl(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    return ttl_generic(c, argv, 0, 0);
}

static int cmd_pttl(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    return ttl_generic(c, argv, 1, 0);
}

static int cmd_expiretime(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    return ttl_generic(c, argv, 0, 1);
}

static int cmd_pexpiretime(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    return ttl_generic(c, argv, 1, 1);
}

static int cmd_persist(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    Db *kdb = cur_db(c);
    (void)argc;
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (!e || e->expire_at == 0) {
        c->add_long(0);
        c->no_prop = 1;
        return 0;
    }
    kdb->set_expire(e, 0);
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    c->add_long(1);
    return 0;
}

static int cmd_object(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    if (argc >= 2 && str_eq_ci(argv[1], "HELP")) {
        c->add_array(3);
        c->add_simple("OBJECT <subcommand> [<arg> ...]. Subcommands are:");
        c->add_simple("ENCODING <key> -- Return the kind of internal representation used to store the value.");
        c->add_simple("HELP -- Print this help.");
        return 0;
    }
    if (argc >= 3 && str_eq_ci(argv[1], "ENCODING")) {
        CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[2]);
        if (!e) {
            c->add_err("ERR no such key");
            return 0;
        }
        const char *enc = "raw";
        if (e->type == OBJ_STRING) enc = e->o->s->len <= 44 ? "embstr" : "raw";
        else if (e->type == OBJ_LIST) enc = "quicklist";
        else if (e->type == OBJ_HASH || e->type == OBJ_SET) enc = e->o->h && e->o->h->used < 128 ? "listpack" : "hashtable";
        else if (e->type == OBJ_ZSET) enc = "skiplist";
        c->add_bulk_cstr(enc);
        return 0;
    }
    c->add_err("ERR Unknown subcommand or wrong number of arguments for '%s'. Try OBJECT HELP.", argc >= 2 ? argv[1]->p : "");
    return 0;
}

/* ------------------------------------------------------------------ */
/* String commands                                                     */
/* ------------------------------------------------------------------ */

static int cmd_get(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (!e) {
        c->add_null();
        return 0;
    }
    if (e->type != OBJ_STRING) {
        c->add_wrongtype();
        return 0;
    }
    c->add_bulk(e->o->s->p, e->o->s->len);
    return 0;
}

static int cmd_set(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    int nx = 0, xx = 0, get = 0, keepttl = 0, have_exp = 0;
    long long expire_ms = 0;
    for (int i = 3; i < argc; i++) {
        Str *a = argv[i];
        if (str_eq_ci(a, "NX")) nx = 1;
        else if (str_eq_ci(a, "XX")) xx = 1;
        else if (str_eq_ci(a, "GET")) get = 1;
        else if (str_eq_ci(a, "KEEPTTL")) {
            if (have_exp) {
                c->add_err("ERR syntax error");
                return 0;
            }
            keepttl = 1;
        } else if (str_eq_ci(a, "EX") || str_eq_ci(a, "PX") || str_eq_ci(a, "EXAT") || str_eq_ci(a, "PXAT")) {
            if (have_exp || keepttl || i + 1 >= argc) {
                c->add_err("ERR syntax error");
                return 0;
            }
            int mode = 0;
            if (str_eq_ci(a, "PX")) mode = 1;
            else if (str_eq_ci(a, "EXAT")) mode = 2;
            else if (str_eq_ci(a, "PXAT")) mode = 3;
            long long v = 0;
            if (!parse_ll(argv[++i]->p, &v)) {
                c->add_err("ERR value is not an integer or out of range");
                return 0;
            }
            if (v <= 0) {
                c->add_err("ERR invalid expire time in 'set' command");
                return 0;
            }
            if (mode == 0) expire_ms = now_ms() + v * 1000LL;
            else if (mode == 1) expire_ms = now_ms() + v;
            else if (mode == 2) expire_ms = v * 1000LL;
            else expire_ms = v;
            have_exp = 1;
        } else {
            c->add_err("ERR syntax error");
            return 0;
        }
    }
    if (nx && xx) {
        c->add_err("ERR syntax error");
        return 0;
    }
    Db *db = cur_db(c);
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key_quiet(argv[1]);
    if (get && e && e->type != OBJ_STRING) {
        c->add_wrongtype();
        return 0;
    }
    int setit = 1;
    if (nx && e) setit = 0;
    if (xx && !e) setit = 0;
    if (!setit) {
        c->no_prop = 1;
        if (get && e && e->o->s) c->add_bulk(e->o->s->p, e->o->s->len);
        else c->add_null();
        return 0;
    }
    CPLUS_NULLABLE Str *old = (CPLUS_NULLABLE Str *)0;
    if (e) {
        if (get) old = str_dup(e->o->s);
        e->o->s->assign(argv[2]->p, argv[2]->len);
        if (!keepttl) db->set_expire(e, have_exp ? expire_ms : 0);
    } else {
        int wt = 0;
        CPLUS_NULLABLE Obj *o = obj_new_string(argv[2]->p, argv[2]->len);
        e = db->add(c->db, argv[1]->p, argv[1]->len, OBJ_STRING, o, &wt);
        if (have_exp && e) db->set_expire(e, expire_ms);
    }
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    c->prop_reset();
    c->prop_arg_cstr("SET");
    c->prop_arg(argv[1]->p, argv[1]->len);
    c->prop_arg(argv[2]->p, argv[2]->len);
    if (have_exp) {
        c->prop_arg_cstr("PXAT");
        c->prop_arg_ll(expire_ms);
    } else if (keepttl) {
        c->prop_arg_cstr("KEEPTTL");
    }
    if (get) c->add_bulk_str(old);
    else c->add_ok();
    g_str_free(old);
    return 0;
}

static int cmd_setnx(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    Db *db = cur_db(c);
    if (c->lookup_key_quiet(argv[1])) {
        c->add_long(0);
        c->no_prop = 1;
        return 0;
    }
    int wt = 0;
    db->add(c->db, argv[1]->p, argv[1]->len, OBJ_STRING, obj_new_string(argv[2]->p, argv[2]->len), &wt);
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    c->add_long(1);
    return 0;
}

static int cmd_setex(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    Db *kdb = cur_db(c);
    int ms = str_eq_ci(argv[0], "PSETEX");
    (void)argc;
    long long v = 0;
    if (!parse_ll(argv[2]->p, &v)) {
        c->add_err("ERR value is not an integer or out of range");
        return 0;
    }
    if (v <= 0) {
        c->add_err("ERR invalid expire time in '%s' command", argv[0]->p);
        return 0;
    }
    long long when = now_ms() + (ms ? v : v * 1000LL);
    Db *db = cur_db(c);
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key_quiet(argv[1]);
    if (e) {
        if (e->type != OBJ_STRING) {
            c->add_wrongtype();
            return 0;
        }
        e->o->s->assign(argv[3]->p, argv[3]->len);
        db->set_expire(e, when);
    } else {
        int wt = 0;
        e = db->add(c->db, argv[1]->p, argv[1]->len, OBJ_STRING, obj_new_string(argv[3]->p, argv[3]->len), &wt);
        if (e) db->set_expire(e, when);
    }
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    c->prop_reset();
    c->prop_arg_cstr("SET");
    c->prop_arg(argv[1]->p, argv[1]->len);
    c->prop_arg(argv[3]->p, argv[3]->len);
    c->prop_arg_cstr("PXAT");
    c->prop_arg_ll(when);
    c->add_ok();
    return 0;
}

static int cmd_getset(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    Db *kdb = cur_db(c);
    (void)argc;
    Db *db = cur_db(c);
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (e && e->type != OBJ_STRING) {
        c->add_wrongtype();
        return 0;
    }
    CPLUS_NULLABLE Str *old = e ? str_dup(e->o->s) : (CPLUS_NULLABLE Str *)0;
    if (e) {
        e->o->s->assign(argv[2]->p, argv[2]->len);
        db->set_expire(e, 0);
    } else {
        int wt = 0;
        db->add(c->db, argv[1]->p, argv[1]->len, OBJ_STRING, obj_new_string(argv[2]->p, argv[2]->len), &wt);
    }
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    c->add_bulk_str(old);
    g_str_free(old);
    return 0;
}

static int cmd_getdel(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    Db *kdb = cur_db(c);
    (void)argc;
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (!e) {
        c->add_null();
        c->no_prop = 1;
        return 0;
    }
    if (e->type != OBJ_STRING) {
        c->add_wrongtype();
        return 0;
    }
    c->add_bulk(e->o->s->p, e->o->s->len);
    kdb->delete_entry(c->db, e);
    return 0;
}

static int cmd_getex(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    Db *kdb = cur_db(c);
    int have_exp = 0, persist = 0;
    long long when = 0;
    for (int i = 2; i < argc; i++) {
        Str *a = argv[i];
        if (str_eq_ci(a, "PERSIST")) {
            persist = 1;
            have_exp = 0;
            continue;
        }
        int mode = -1;
        if (str_eq_ci(a, "EX")) mode = 0;
        else if (str_eq_ci(a, "PX")) mode = 1;
        else if (str_eq_ci(a, "EXAT")) mode = 2;
        else if (str_eq_ci(a, "PXAT")) mode = 3;
        if (mode < 0 || i + 1 >= argc) {
            c->add_err("ERR syntax error");
            return 0;
        }
        long long v = 0;
        if (!parse_ll(argv[++i]->p, &v)) {
            c->add_err("ERR value is not an integer or out of range");
            return 0;
        }
        if (v <= 0) {
            c->add_err("ERR invalid expire time in 'getex' command");
            return 0;
        }
        if (mode == 0) when = now_ms() + v * 1000LL;
        else if (mode == 1) when = now_ms() + v;
        else if (mode == 2) when = v * 1000LL;
        else when = v;
        have_exp = 1;
    }
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (!e) {
        c->add_null();
        c->no_prop = 1;
        return 0;
    }
    if (e->type != OBJ_STRING) {
        c->add_wrongtype();
        return 0;
    }
    c->add_bulk(e->o->s->p, e->o->s->len);
    if (have_exp || persist) {
        c->prop_reset();
        if (persist) {
            kdb->set_expire(e, 0);
            c->prop_arg_cstr("PERSIST");
            c->prop_arg(argv[1]->p, argv[1]->len);
        } else {
            if (when <= now_ms()) {
                kdb->delete_entry(c->db, e);
                c->prop_arg_cstr("DEL");
                c->prop_arg(argv[1]->p, argv[1]->len);
            } else {
                kdb->set_expire(e, when);
                c->prop_arg_cstr("PEXPIREAT");
                c->prop_arg(argv[1]->p, argv[1]->len);
                c->prop_arg_ll(when);
            }
        }
    }
    return 0;
}

static int cmd_mget(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    c->add_array(argc - 1);
    for (int i = 1; i < argc; i++) {
        CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[i]);
        if (!e || e->type != OBJ_STRING) c->add_null();
        else c->add_bulk(e->o->s->p, e->o->s->len);
    }
    return 0;
}

static int cmd_mset(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    if ((argc - 1) % 2 != 0) {
        c->add_err("ERR wrong number of arguments for MSET");
        return 0;
    }
    Db *db = cur_db(c);
    for (int i = 1; i < argc; i += 2) {
        CPLUS_NULLABLE KeyEntry *e = c->lookup_key_quiet(argv[i]);
        if (e) {
            if (e->type != OBJ_STRING) {
                c->add_wrongtype();
                return 0;
            }
            e->o->s->assign(argv[i + 1]->p, argv[i + 1]->len);
            db->set_expire(e, 0);
        } else {
            int wt = 0;
            db->add(c->db, argv[i]->p, argv[i]->len, OBJ_STRING, obj_new_string(argv[i + 1]->p, argv[i + 1]->len), &wt);
        }
        signal_modified(c->db, argv[i]->p, argv[i]->len);
    }
    c->add_ok();
    return 0;
}

static int cmd_msetnx(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    if ((argc - 1) % 2 != 0) {
        c->add_err("ERR wrong number of arguments for MSETNX");
        return 0;
    }
    for (int i = 1; i < argc; i += 2) {
        if (c->lookup_key_quiet(argv[i])) {
            c->add_long(0);
            c->no_prop = 1;
            return 0;
        }
    }
    Db *db = cur_db(c);
    for (int i = 1; i < argc; i += 2) {
        int wt = 0;
        db->add(c->db, argv[i]->p, argv[i]->len, OBJ_STRING, obj_new_string(argv[i + 1]->p, argv[i + 1]->len), &wt);
        signal_modified(c->db, argv[i]->p, argv[i]->len);
    }
    c->add_long(1);
    return 0;
}

static int incr_generic(Client *c, int argc, CPLUS_NULLABLE Str **argv, long long incr) {
    (void)argc;
    Db *db = cur_db(c);
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (e && e->type != OBJ_STRING) {
        c->add_wrongtype();
        return 0;
    }
    long long cur = 0;
    if (e) {
        if (!parse_ll(e->o->s->p, &cur)) {
            c->add_err("ERR value is not an integer or out of range");
            return 0;
        }
    }
    if ((incr > 0 && cur > LLONG_MAX - incr) || (incr < 0 && cur < LLONG_MIN - incr)) {
        c->add_err("ERR increment or decrement would overflow");
        return 0;
    }
    long long nv = cur + incr;
    char buf[32];
    int n = snprintf(buf, sizeof(buf), "%lld", nv);
    long long exp = e ? e->expire_at : 0;
    if (e) {
        e->o->s->assign(buf, n);
    } else {
        int wt = 0;
        e = db->add(c->db, argv[1]->p, argv[1]->len, OBJ_STRING, obj_new_string(buf, n), &wt);
    }
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    c->prop_reset();
    c->prop_arg_cstr("SET");
    c->prop_arg(argv[1]->p, argv[1]->len);
    c->prop_arg(buf, n);
    if (exp != 0) {
        c->prop_arg_cstr("PXAT");
        c->prop_arg_ll(exp);
    }
    c->add_long(nv);
    return 0;
}

static int cmd_incr(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    return incr_generic(c, argc, argv, 1);
}

static int cmd_decr(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    return incr_generic(c, argc, argv, -1);
}

static int cmd_incrby(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    long long v = 0;
    if (!parse_ll(argv[2]->p, &v)) {
        c->add_err("ERR value is not an integer or out of range");
        return 0;
    }
    return incr_generic(c, argc, argv, v);
}

static int cmd_decrby(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    long long v = 0;
    if (!parse_ll(argv[2]->p, &v)) {
        c->add_err("ERR value is not an integer or out of range");
        return 0;
    }
    if (v == LLONG_MIN) {
        c->add_err("ERR decrement would overflow");
        return 0;
    }
    return incr_generic(c, argc, argv, -v);
}

static int cmd_incrbyfloat(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    double incr = 0;
    if (!parse_double(argv[2]->p, &incr)) {
        c->add_err("ERR value is not a valid float");
        return 0;
    }
    Db *db = cur_db(c);
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (e && e->type != OBJ_STRING) {
        c->add_wrongtype();
        return 0;
    }
    double cur = 0;
    if (e) {
        if (!parse_double(e->o->s->p, &cur)) {
            c->add_err("ERR value is not a valid float");
            return 0;
        }
    }
    double nv = cur + incr;
    if (isinf(nv) || isnan(nv)) {
        c->add_err("ERR increment would produce NaN or Infinity");
        return 0;
    }
    char buf[64];
    double_to_str(buf, sizeof(buf), nv);
    long long exp = e ? e->expire_at : 0;
    if (e) e->o->s->assign(buf, (int)strlen(buf));
    else {
        int wt = 0;
        e = db->add(c->db, argv[1]->p, argv[1]->len, OBJ_STRING, obj_new_string(buf, (int)strlen(buf)), &wt);
    }
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    c->prop_reset();
    c->prop_arg_cstr("SET");
    c->prop_arg(argv[1]->p, argv[1]->len);
    c->prop_arg(buf, (int)strlen(buf));
    if (exp != 0) {
        c->prop_arg_cstr("PXAT");
        c->prop_arg_ll(exp);
    }
    c->add_bulk_cstr(buf);
    return 0;
}

static int cmd_append(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    Db *db = cur_db(c);
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (e && e->type != OBJ_STRING) {
        c->add_wrongtype();
        return 0;
    }
    if (!e) {
        int wt = 0;
        e = db->add(c->db, argv[1]->p, argv[1]->len, OBJ_STRING, obj_new_string(argv[2]->p, argv[2]->len), &wt);
        if (!e) return 0;
    } else {
        if (e->o->s->len + argv[2]->len > 512 * 1024 * 1024) {
            c->add_err("ERR string exceeds maximum allowed size (proto-max-bulk-len)");
            return 0;
        }
        e->o->s->cat(argv[2]->p, argv[2]->len);
    }
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    c->add_long(e->o->s->len);
    return 0;
}

static int cmd_strlen(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (!e) {
        c->add_long(0);
        return 0;
    }
    if (e->type != OBJ_STRING) {
        c->add_wrongtype();
        return 0;
    }
    c->add_long(e->o->s->len);
    return 0;
}

static int cmd_getrange(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    long long start = 0, end = 0;
    if (!parse_ll(argv[2]->p, &start) || !parse_ll(argv[3]->p, &end)) {
        c->add_err("ERR value is not an integer or out of range");
        return 0;
    }
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (!e) {
        c->add_bulk("", 0);
        return 0;
    }
    if (e->type != OBJ_STRING) {
        c->add_wrongtype();
        return 0;
    }
    int len = e->o->s->len;
    if (start < 0) start += len;
    if (end < 0) end += len;
    if (start < 0) start = 0;
    if (end >= len) end = len - 1;
    if (start > end || len == 0 || start >= len) {
        c->add_bulk("", 0);
        return 0;
    }
    int n = (int)(end - start + 1);
    c->add_bulk(e->o->s->p + start, n);
    return 0;
}

static int cmd_setrange(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    long long off = 0;
    if (!parse_ll(argv[2]->p, &off)) {
        c->add_err("ERR value is not an integer or out of range");
        return 0;
    }
    if (off < 0) {
        c->add_err("ERR offset is out of range");
        return 0;
    }
    Db *db = cur_db(c);
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (e && e->type != OBJ_STRING) {
        c->add_wrongtype();
        return 0;
    }
    if (argv[3]->len == 0) {
        c->add_long(e ? e->o->s->len : 0);
        c->no_prop = 1;
        return 0;
    }
    if (off + argv[3]->len > 512LL * 1024LL * 1024LL) {
        c->add_err("ERR string exceeds maximum allowed size (proto-max-bulk-len)");
        return 0;
    }
    if (!e) {
        int wt = 0;
        e = db->add(c->db, argv[1]->p, argv[1]->len, OBJ_STRING, obj_new_string("", 0), &wt);
        if (!e) return 0;
    }
    int need = (int)(off + argv[3]->len);
    if (need > e->o->s->len) {
        int oldlen = e->o->s->len;
        if (need + 1 > e->o->s->cap) {
            int ncap = e->o->s->cap;
            while (ncap < need + 1) ncap *= 2;
            char *np = (CPLUS_NULLABLE char *)realloc(e->o->s->p, (size_t)ncap);
            if (!np) return 0;
            e->o->s->p = np;
            e->o->s->cap = ncap;
        }
        memset(e->o->s->p + oldlen, 0, (size_t)(need - oldlen));
        e->o->s->len = need;
        e->o->s->p[need] = 0;
    }
    memcpy(e->o->s->p + off, argv[3]->p, (size_t)argv[3]->len);
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    c->add_long(e->o->s->len);
    return 0;
}

static int cmd_getbit(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    long long off = 0;
    if (!parse_ll(argv[2]->p, &off) || off < 0 || off >= 512LL * 1024LL * 1024LL * 8LL) {
        c->add_err("ERR bit offset is not an integer or out of range");
        return 0;
    }
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (!e) {
        c->add_long(0);
        return 0;
    }
    if (e->type != OBJ_STRING) {
        c->add_wrongtype();
        return 0;
    }
    long long bidx = off / 8;
    if (bidx >= e->o->s->len) {
        c->add_long(0);
        return 0;
    }
    int bit = (e->o->s->p[bidx] >> (7 - (off % 8))) & 1;
    c->add_long(bit);
    return 0;
}

static int cmd_setbit(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    long long off = 0, bit = 0;
    if (!parse_ll(argv[2]->p, &off) || off < 0 || off >= 512LL * 1024LL * 1024LL * 8LL) {
        c->add_err("ERR bit offset is not an integer or out of range");
        return 0;
    }
    if (!parse_ll(argv[3]->p, &bit) || (bit != 0 && bit != 1)) {
        c->add_err("ERR bit is not an integer or out of range");
        return 0;
    }
    Db *db = cur_db(c);
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (e && e->type != OBJ_STRING) {
        c->add_wrongtype();
        return 0;
    }
    int need = (int)(off / 8) + 1;
    if (!e) {
        int wt = 0;
        e = db->add(c->db, argv[1]->p, argv[1]->len, OBJ_STRING, obj_new_string("", 0), &wt);
        if (!e) return 0;
    }
    if (need > e->o->s->len) {
        int oldlen = e->o->s->len;
        if (need + 1 > e->o->s->cap) {
            int ncap = e->o->s->cap;
            while (ncap < need + 1) ncap *= 2;
            char *np = (CPLUS_NULLABLE char *)realloc(e->o->s->p, (size_t)ncap);
            if (!np) return 0;
            e->o->s->p = np;
            e->o->s->cap = ncap;
        }
        memset(e->o->s->p + oldlen, 0, (size_t)(need - oldlen));
        e->o->s->len = need;
        e->o->s->p[need] = 0;
    }
    int shift = 7 - (int)(off % 8);
    unsigned char oldb = (unsigned char)e->o->s->p[need - 1];
    int oldbit = (oldb >> shift) & 1;
    if (bit) e->o->s->p[need - 1] = byte_char((unsigned)oldb | (1u << shift));
    else e->o->s->p[need - 1] = byte_char((unsigned)oldb & ~(1u << shift));
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    c->add_long(oldbit);
    return 0;
}

static int cmd_bitcount(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (!e) {
        c->add_long(0);
        return 0;
    }
    if (e->type != OBJ_STRING) {
        c->add_wrongtype();
        return 0;
    }
    int len = e->o->s->len;
    long long start = 0, end = len - 1;
    int have_range = argc >= 4;
    if (have_range) {
        if (!parse_ll(argv[2]->p, &start) || !parse_ll(argv[3]->p, &end)) {
            c->add_err("ERR value is not an integer or out of range");
            return 0;
        }
        if (start < 0) start += len;
        if (end < 0) end += len;
        if (start < 0) start = 0;
        if (end >= len) end = len - 1;
    }
    long long cnt = 0;
    for (long long i = start; i <= end && i < len; i++) {
        if (i < 0) continue;
        unsigned char b = (unsigned char)e->o->s->p[i];
        while (b) {
            cnt += (b & 1);
            b >>= 1;
        }
    }
    c->add_long(cnt);
    return 0;
}

static int cmd_bitop(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    Db *kdb = cur_db(c);
    int op = -1;
    if (str_eq_ci(argv[1], "AND")) op = 0;
    else if (str_eq_ci(argv[1], "OR")) op = 1;
    else if (str_eq_ci(argv[1], "XOR")) op = 2;
    else if (str_eq_ci(argv[1], "NOT")) op = 3;
    else {
        c->add_err("ERR syntax error");
        return 0;
    }
    if (op == 3 && argc != 4) {
        c->add_err("ERR BITOP NOT must be called with a single source key.");
        return 0;
    }
    int nkeys = argc - 3;
    int maxlen = 0;
    for (int i = 0; i < nkeys; i++) {
        CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[3 + i]);
        if (e && e->type != OBJ_STRING) {
            c->add_wrongtype();
            return 0;
        }
        if (e && e->o->s->len > maxlen) maxlen = e->o->s->len;
    }
    if (maxlen == 0) {
        kdb->del(c->db, argv[2]->p, argv[2]->len);
        c->add_long(0);
        return 0;
    }
    CPLUS_NULLABLE Str *bitout = str_new("", 0);
    for (int i = 0; i < maxlen; i++) {
        char acc = 0;
        for (int k = 0; k < nkeys; k++) {
            CPLUS_NULLABLE KeyEntry *e = c->lookup_key_quiet(argv[3 + k]);
            char b = (e && i < e->o->s->len) ? e->o->s->p[i] : 0;
            if (k == 0) acc = b;
            else if (op == 0) acc = byte_char((unsigned)(unsigned char)acc & (unsigned)(unsigned char)b);
            else if (op == 1) acc = byte_char((unsigned)(unsigned char)acc | (unsigned)(unsigned char)b);
            else if (op == 2) acc = byte_char((unsigned)(unsigned char)acc ^ (unsigned)(unsigned char)b);
        }
        if (op == 3) acc = byte_char(~(unsigned)(unsigned char)acc);
        bitout->cat(&acc, 1);
    }
    Db *db = cur_db(c);
    CPLUS_NULLABLE KeyEntry *bitdst = c->lookup_key_quiet(argv[2]);
    if (bitdst && bitdst->type != OBJ_STRING) {
        c->add_wrongtype();
    } else {
        if (bitdst) {
            bitdst->o->s->assign(bitout->p, bitout->len);
            db->set_expire(bitdst, 0);
        } else {
            int wt = 0;
            db->add(c->db, argv[2]->p, argv[2]->len, OBJ_STRING, obj_new_string(bitout->p, bitout->len), &wt);
        }
        signal_modified(c->db, argv[2]->p, argv[2]->len);
        c->add_long(bitout->len);
    }
    g_str_free(bitout);
    return 0;
}
/* ------------------------------------------------------------------ */
/* Shared helpers for key creation                                     */
/* ------------------------------------------------------------------ */

static CPLUS_NULLABLE KeyEntry *entry_create(Client *c, const Str *key, int type) {
    Db *kdb = cur_db(c);
    CPLUS_NULLABLE Obj *o = obj_new(type);
    if (!o) return (CPLUS_NULLABLE KeyEntry *)0;
    if (type == OBJ_LIST) o->l = list_new();
    else if (type == OBJ_HASH) o->h = dict_new();
    else if (type == OBJ_SET) o->set = dict_new();
    else if (type == OBJ_ZSET) o->z = zset_new();
    int wt = 0;
    return kdb->add(c->db, key->p, key->len, type, o, &wt);
}

/* ------------------------------------------------------------------ */
/* List commands                                                       */
/* ------------------------------------------------------------------ */

static int push_generic(Client *c, int argc, CPLUS_NULLABLE Str **argv, int left, int only_x) {
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (e && e->type != OBJ_LIST) {
        c->add_wrongtype();
        return 0;
    }
    if (!e) {
        if (only_x) {
            c->add_long(0);
            c->no_prop = 1;
            return 0;
        }
        e = entry_create(c, argv[1], OBJ_LIST);
        if (!e) {
            c->add_err("ERR out of memory");
            return 0;
        }
    }
    for (int i = 2; i < argc; i++) {
        CPLUS_NULLABLE Str *s = str_dup(argv[i]);
        if (!s) break;
        if (left) e->o->l->push_head(s);
        else e->o->l->push_tail(s);
    }
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    c->add_long(e->o->l->len);
    return 0;
}

static int cmd_lpush(Client *c, int argc, CPLUS_NULLABLE Str **argv) { return push_generic(c, argc, argv, 1, 0); }
static int cmd_rpush(Client *c, int argc, CPLUS_NULLABLE Str **argv) { return push_generic(c, argc, argv, 0, 0); }
static int cmd_lpushx(Client *c, int argc, CPLUS_NULLABLE Str **argv) { return push_generic(c, argc, argv, 1, 1); }
static int cmd_rpushx(Client *c, int argc, CPLUS_NULLABLE Str **argv) { return push_generic(c, argc, argv, 0, 1); }

static int pop_generic(Client *c, int argc, CPLUS_NULLABLE Str **argv, int left) {
    Db *kdb = cur_db(c);
    long long count = 1;
    int have_count = argc >= 3;
    if (have_count) {
        if (!parse_ll(argv[2]->p, &count) || count < 0) {
            c->add_err("ERR value is out of range, must be positive");
            return 0;
        }
    }
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (e && e->type != OBJ_LIST) {
        c->add_wrongtype();
        return 0;
    }
    if (!e) {
        c->no_prop = 1;
        if (have_count) c->add_null_array();
        else c->add_null();
        return 0;
    }
    List *l = e->o->l;
    long long n = count;
    if (n > l->len) n = l->len;
    if (!have_count) {
        CPLUS_NULLABLE Str *s = left ? l->pop_head() : l->pop_tail();
        c->add_bulk_str(s);
        g_str_free(s);
    } else {
        c->add_array(n);
        for (long long i = 0; i < n; i++) {
            CPLUS_NULLABLE Str *s = left ? l->pop_head() : l->pop_tail();
            c->add_bulk_str(s);
            g_str_free(s);
        }
    }
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    if (l->len == 0) kdb->delete_entry(c->db, e);
    return 0;
}

static int cmd_lpop(Client *c, int argc, CPLUS_NULLABLE Str **argv) { return pop_generic(c, argc, argv, 1); }
static int cmd_rpop(Client *c, int argc, CPLUS_NULLABLE Str **argv) { return pop_generic(c, argc, argv, 0); }

static int cmd_llen(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (!e) {
        c->add_long(0);
        return 0;
    }
    if (e->type != OBJ_LIST) {
        c->add_wrongtype();
        return 0;
    }
    c->add_long(e->o->l->len);
    return 0;
}

static int cmd_lrange(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    long long start = 0, stop = 0;
    if (!parse_ll(argv[2]->p, &start) || !parse_ll(argv[3]->p, &stop)) {
        c->add_err("ERR value is not an integer or out of range");
        return 0;
    }
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (!e) {
        c->add_array(0);
        return 0;
    }
    if (e->type != OBJ_LIST) {
        c->add_wrongtype();
        return 0;
    }
    List *l = e->o->l;
    if (start < 0) start += l->len;
    if (stop < 0) stop += l->len;
    if (start < 0) start = 0;
    if (stop >= l->len) stop = l->len - 1;
    if (start > stop || start >= l->len) {
        c->add_array(0);
        return 0;
    }
    long long n = stop - start + 1;
    c->add_array(n);
    for (long long i = start; i <= stop; i++) {
        CPLUS_NULLABLE Str *s = l->at((int)i);
        if (s) c->add_bulk(s->p, s->len);
        else c->add_null();
    }
    return 0;
}

static int cmd_lindex(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    long long idx = 0;
    if (!parse_ll(argv[2]->p, &idx)) {
        c->add_err("ERR value is not an integer or out of range");
        return 0;
    }
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (!e) {
        c->add_null();
        return 0;
    }
    if (e->type != OBJ_LIST) {
        c->add_wrongtype();
        return 0;
    }
    CPLUS_NULLABLE Str *s = e->o->l->at((int)idx);
    if (!s) c->add_null();
    else c->add_bulk(s->p, s->len);
    return 0;
}

static int cmd_lset(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    long long idx = 0;
    if (!parse_ll(argv[2]->p, &idx)) {
        c->add_err("ERR value is not an integer or out of range");
        return 0;
    }
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (!e) {
        c->add_nokey();
        return 0;
    }
    if (e->type != OBJ_LIST) {
        c->add_wrongtype();
        return 0;
    }
    List *l = e->o->l;
    long long real = idx < 0 ? idx + l->len : idx;
    if (real < 0 || real >= l->len) {
        c->add_err("ERR index out of range");
        return 0;
    }
    l->set_at((int)real, str_dup(argv[3]));
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    c->add_ok();
    return 0;
}

static int cmd_lrem(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    Db *kdb = cur_db(c);
    (void)argc;
    long long count = 0;
    if (!parse_ll(argv[2]->p, &count)) {
        c->add_err("ERR value is not an integer or out of range");
        return 0;
    }
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (!e) {
        c->add_long(0);
        c->no_prop = 1;
        return 0;
    }
    if (e->type != OBJ_LIST) {
        c->add_wrongtype();
        return 0;
    }
    List *l = e->o->l;
    int n = l->len;
    CPLUS_NULLABLE char *drop = (CPLUS_NULLABLE char *)calloc((size_t)n + 1u, 1u);
    if (!drop) {
        c->add_err("ERR out of memory");
        return 0;
    }
    long long removed = 0;
    long long limit = count < 0 ? -count : count;
    if (count >= 0) {
        for (int i = 0; i < n; i++) {
            CPLUS_NULLABLE Str *sv = l->at(i);
            if (sv && sv->len == argv[3]->len && memcmp(sv->p, argv[3]->p, (size_t)sv->len) == 0 && (count == 0 || removed < limit)) {
                drop[i] = 1;
                removed++;
            }
        }
    } else {
        for (int i = n - 1; i >= 0; i--) {
            CPLUS_NULLABLE Str *sv = l->at(i);
            if (sv && sv->len == argv[3]->len && memcmp(sv->p, argv[3]->p, (size_t)sv->len) == 0 && removed < limit) {
                drop[i] = 1;
                removed++;
            }
        }
    }
    List *newnl = list_new();
    for (int i = 0; i < n; i++) {
        if (!drop[i]) newnl->push_tail(str_dup(l->at(i)));
    }
    int nl_len = newnl->len;
    free(drop);
    g_list_free(l);
    e->o->l = newnl;
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    c->add_long(removed);
    if (nl_len == 0) kdb->delete_entry(c->db, e);
    return 0;
}

static int cmd_ltrim(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    Db *kdb = cur_db(c);
    (void)argc;
    long long start = 0, stop = 0;
    if (!parse_ll(argv[2]->p, &start) || !parse_ll(argv[3]->p, &stop)) {
        c->add_err("ERR value is not an integer or out of range");
        return 0;
    }
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (!e) {
        c->add_ok();
        c->no_prop = 1;
        return 0;
    }
    if (e->type != OBJ_LIST) {
        c->add_wrongtype();
        return 0;
    }
    List *l = e->o->l;
    long long len = l->len;
    if (start < 0) start += len;
    if (stop < 0) stop += len;
    if (start < 0) start = 0;
    if (stop >= len) stop = len - 1;
    List *newnl = list_new();
    if (start <= stop) {
        for (long long i = start; i <= stop; i++) newnl->push_tail(str_dup(l->at((int)i)));
    }
    int nl_len = newnl->len;
    g_list_free(l);
    e->o->l = newnl;
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    c->add_ok();
    if (nl_len == 0) kdb->delete_entry(c->db, e);
    return 0;
}

static int cmd_linsert(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    int before = 0;
    if (str_eq_ci(argv[2], "BEFORE")) before = 1;
    else if (str_eq_ci(argv[2], "AFTER")) before = 0;
    else {
        c->add_err("ERR syntax error");
        return 0;
    }
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (!e) {
        c->add_long(0);
        c->no_prop = 1;
        return 0;
    }
    if (e->type != OBJ_LIST) {
        c->add_wrongtype();
        return 0;
    }
    List *l = e->o->l;
    int pos = -1;
    for (int i = 0; i < l->len; i++) {
        CPLUS_NULLABLE Str *s = l->at(i);
        if (s && s->len == argv[3]->len && memcmp(s->p, argv[3]->p, (size_t)s->len) == 0) {
            pos = i;
            break;
        }
    }
    if (pos < 0) {
        c->add_long(-1);
        c->no_prop = 1;
        return 0;
    }
    int at = before ? pos : pos + 1;
    List *newnl = list_new();
    for (int i = 0; i < l->len; i++) {
        if (i == at) newnl->push_tail(str_dup(argv[4]));
        newnl->push_tail(str_dup(l->at(i)));
    }
    if (at >= l->len) newnl->push_tail(str_dup(argv[4]));
    int nl_len = newnl->len;
    g_list_free(l);
    e->o->l = newnl;
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    c->add_long(nl_len);
    return 0;
}

static int cmd_lpos(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    long long rank = 1, count = -1, maxlen = 0;
    int have_count = 0;
    for (int i = 3; i < argc; i++) {
        if (str_eq_ci(argv[i], "RANK") && i + 1 < argc) {
            if (!parse_ll(argv[++i]->p, &rank)) {
                c->add_err("ERR value is not an integer or out of range");
                return 0;
            }
            if (rank == 0) {
                c->add_err("ERR RANK can't be zero: use 1 to start from the first match, 2 from the second ... or use negative to start from the end of the list");
                return 0;
            }
        } else if (str_eq_ci(argv[i], "COUNT") && i + 1 < argc) {
            if (!parse_ll(argv[++i]->p, &count)) {
                c->add_err("ERR value is not an integer or out of range");
                return 0;
            }
            if (count < 0) {
                c->add_err("ERR COUNT can't be negative");
                return 0;
            }
            have_count = 1;
        } else if (str_eq_ci(argv[i], "MAXLEN") && i + 1 < argc) {
            if (!parse_ll(argv[++i]->p, &maxlen)) {
                c->add_err("ERR value is not an integer or out of range");
                return 0;
            }
            if (maxlen < 0) {
                c->add_err("ERR MAXLEN can't be negative");
                return 0;
            }
        } else {
            c->add_err("ERR syntax error");
            return 0;
        }
    }
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (e && e->type != OBJ_LIST) {
        c->add_wrongtype();
        return 0;
    }
    long long found[4096];
    int nfound = 0;
    if (e) {
        List *l = e->o->l;
        int dir = rank > 0 ? 1 : -1;
        long long skip = (rank > 0 ? rank : -rank) - 1;
        long long checked = 0;
        for (int i = rank > 0 ? 0 : l->len - 1; i >= 0 && i < l->len; i += dir) {
            checked++;
            if (maxlen != 0 && checked > maxlen) break;
            CPLUS_NULLABLE Str *s = l->at(i);
            if (s && s->len == argv[2]->len && memcmp(s->p, argv[2]->p, (size_t)s->len) == 0) {
                if (skip > 0) {
                    skip--;
                    continue;
                }
                if (nfound < 4096) found[nfound++] = i;
                if (have_count && count != 0 && nfound >= count) break;
                if (!have_count) break;
            }
        }
    }
    if (!have_count) {
        if (nfound == 0) c->add_null();
        else c->add_long(found[0]);
    } else {
        c->add_array(nfound);
        for (int i = 0; i < nfound; i++) c->add_long(found[i]);
    }
    return 0;
}

static int move_generic(Client *c, int argc, CPLUS_NULLABLE Str **argv, int src_side, int dst_side) {
    Db *kdb = cur_db(c);
    (void)argc;
    CPLUS_NULLABLE KeyEntry *se = c->lookup_key(argv[1]);
    if (!se) {
        c->add_null();
        c->no_prop = 1;
        return 0;
    }
    if (se->type != OBJ_LIST) {
        c->add_wrongtype();
        return 0;
    }
    CPLUS_NULLABLE KeyEntry *de = c->lookup_key_quiet(argv[2]);
    if (de && de->type != OBJ_LIST) {
        c->add_wrongtype();
        return 0;
    }
    if (se->o->l->len == 0) {
        c->add_null();
        return 0;
    }
    CPLUS_NULLABLE Str *v = src_side ? se->o->l->pop_head() : se->o->l->pop_tail();
    if (!de) de = entry_create(c, argv[2], OBJ_LIST);
    if (!de || !v) {
        g_str_free(v);
        c->add_null();
        return 0;
    }
    if (dst_side) de->o->l->push_head(v);
    else de->o->l->push_tail(v);
    c->add_bulk_str(v);
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    signal_modified(c->db, argv[2]->p, argv[2]->len);
    if (se->o->l->len == 0) kdb->delete_entry(c->db, se);
    c->prop_reset();
    c->prop_arg_cstr("LMOVE");
    c->prop_arg(argv[1]->p, argv[1]->len);
    c->prop_arg(argv[2]->p, argv[2]->len);
    c->prop_arg_cstr(src_side ? "LEFT" : "RIGHT");
    c->prop_arg_cstr(dst_side ? "LEFT" : "RIGHT");
    return 0;
}

static int cmd_lmove(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    int ss = -1, ds = -1;
    if (str_eq_ci(argv[3], "LEFT")) ss = 1;
    else if (str_eq_ci(argv[3], "RIGHT")) ss = 0;
    if (str_eq_ci(argv[4], "LEFT")) ds = 1;
    else if (str_eq_ci(argv[4], "RIGHT")) ds = 0;
    if (ss < 0 || ds < 0) {
        c->add_err("ERR syntax error");
        return 0;
    }
    return move_generic(c, argc, argv, ss, ds);
}

static int cmd_rpoplpush(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    return move_generic(c, argc, argv, 0, 1);
}

/* ------------------------------------------------------------------ */
/* Hash commands                                                       */
/* ------------------------------------------------------------------ */

static int cmd_hset(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    if ((argc - 2) % 2 != 0) {
        c->add_err("ERR wrong number of arguments for '%s' command", argv[0]->p);
        return 0;
    }
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (e && e->type != OBJ_HASH) {
        c->add_wrongtype();
        return 0;
    }
    if (!e) {
        e = entry_create(c, argv[1], OBJ_HASH);
        if (!e) return 0;
    }
    long long added = 0;
    for (int i = 2; i < argc; i += 2) {
        added += e->o->h->put(argv[i]->p, argv[i]->len, (void *)str_dup(argv[i + 1]));
    }
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    if (str_eq_ci(argv[0], "HMSET")) c->add_ok();
    else c->add_long(added);
    return 0;
}

static int cmd_hsetnx(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (e && e->type != OBJ_HASH) {
        c->add_wrongtype();
        return 0;
    }
    if (e && e->o->h->find(argv[2]->p, argv[2]->len)) {
        c->add_long(0);
        c->no_prop = 1;
        return 0;
    }
    if (!e) e = entry_create(c, argv[1], OBJ_HASH);
    if (!e) return 0;
    e->o->h->put(argv[2]->p, argv[2]->len, (void *)str_dup(argv[3]));
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    c->add_long(1);
    return 0;
}

static int cmd_hget(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (!e) {
        c->add_null();
        return 0;
    }
    if (e->type != OBJ_HASH) {
        c->add_wrongtype();
        return 0;
    }
    CPLUS_NULLABLE DNode *dn = e->o->h->find(argv[2]->p, argv[2]->len);
    if (!dn) c->add_null();
    else c->add_bulk_str((CPLUS_NULLABLE Str *)dn->val);
    return 0;
}

static int cmd_hmget(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (e && e->type != OBJ_HASH) {
        c->add_wrongtype();
        return 0;
    }
    c->add_array(argc - 2);
    for (int i = 2; i < argc; i++) {
        if (!e) {
            c->add_null();
            continue;
        }
        CPLUS_NULLABLE DNode *dn = e->o->h->find(argv[i]->p, argv[i]->len);
        if (!dn) c->add_null();
        else c->add_bulk_str((CPLUS_NULLABLE Str *)dn->val);
    }
    return 0;
}

static int cmd_hdel(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    Db *kdb = cur_db(c);
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (!e) {
        c->add_long(0);
        c->no_prop = 1;
        return 0;
    }
    if (e->type != OBJ_HASH) {
        c->add_wrongtype();
        return 0;
    }
    long long n = 0;
    for (int i = 2; i < argc; i++) {
        CPLUS_NULLABLE void *v = (CPLUS_NULLABLE void *)0;
        if (e->o->h->del(argv[i]->p, argv[i]->len, &v)) {
            g_str_free((CPLUS_NULLABLE Str *)v);
            n++;
        }
    }
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    c->add_long(n);
    if (e->o->h->used == 0) kdb->delete_entry(c->db, e);
    return 0;
}

static int cmd_hexists(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (!e) {
        c->add_long(0);
        return 0;
    }
    if (e->type != OBJ_HASH) {
        c->add_wrongtype();
        return 0;
    }
    c->add_long(e->o->h->find(argv[2]->p, argv[2]->len) ? 1 : 0);
    return 0;
}

static int cmd_hlen(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (!e) {
        c->add_long(0);
        return 0;
    }
    if (e->type != OBJ_HASH) {
        c->add_wrongtype();
        return 0;
    }
    c->add_long(e->o->h->used);
    return 0;
}

static int cmd_hstrlen(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (!e) {
        c->add_long(0);
        return 0;
    }
    if (e->type != OBJ_HASH) {
        c->add_wrongtype();
        return 0;
    }
    CPLUS_NULLABLE DNode *dn = e->o->h->find(argv[2]->p, argv[2]->len);
    if (!dn) c->add_long(0);
    else c->add_long(((CPLUS_NULLABLE Str *)dn->val)->len);
    return 0;
}

static int hgetall_generic(Client *c, CPLUS_NULLABLE Str **argv, int mode) {
    /* mode 0 = all, 1 = keys, 2 = values */
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (e && e->type != OBJ_HASH) {
        c->add_wrongtype();
        return 0;
    }
    if (!e) {
        if (mode == 0) c->add_map(0);
        else c->add_array(0);
        return 0;
    }
    Dict *h = e->o->h;
    if (mode == 0) c->add_map(h->used);
    else c->add_array(h->used);
    for (int i = 0; i < h->nbuckets; i++) {
        CPLUS_NULLABLE DNode *dn = h->buckets[i];
        while (dn) {
            if (mode == 0 || mode == 1) c->add_bulk(dn->key, dn->klen);
            if (mode == 0) c->add_bulk_str((CPLUS_NULLABLE Str *)dn->val);
            else if (mode == 2) c->add_bulk_str((CPLUS_NULLABLE Str *)dn->val);
            dn = dn->next;
        }
    }
    return 0;
}

static int cmd_hgetall(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    return hgetall_generic(c, argv, 0);
}
static int cmd_hkeys(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    return hgetall_generic(c, argv, 1);
}
static int cmd_hvals(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    return hgetall_generic(c, argv, 2);
}

static int cmd_hincrby(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    long long incr = 0;
    if (!parse_ll(argv[3]->p, &incr)) {
        c->add_err("ERR value is not an integer or out of range");
        return 0;
    }
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (e && e->type != OBJ_HASH) {
        c->add_wrongtype();
        return 0;
    }
    if (!e) e = entry_create(c, argv[1], OBJ_HASH);
    if (!e) return 0;
    long long cur = 0;
    CPLUS_NULLABLE DNode *dn = e->o->h->find(argv[2]->p, argv[2]->len);
    if (dn) {
        if (!parse_ll(((CPLUS_NULLABLE Str *)dn->val)->p, &cur)) {
            c->add_err("ERR hash value is not an integer");
            return 0;
        }
    }
    if ((incr > 0 && cur > LLONG_MAX - incr) || (incr < 0 && cur < LLONG_MIN - incr)) {
        c->add_err("ERR increment or decrement would overflow");
        return 0;
    }
    long long nv = cur + incr;
    char buf[32];
    int n = snprintf(buf, sizeof(buf), "%lld", nv);
    CPLUS_NULLABLE Str *sv = str_new(buf, n);
    e->o->h->put(argv[2]->p, argv[2]->len, (void *)sv);
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    c->add_long(nv);
    return 0;
}

static int cmd_hincrbyfloat(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    double incr = 0;
    if (!parse_double(argv[3]->p, &incr)) {
        c->add_err("ERR value is not a valid float");
        return 0;
    }
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (e && e->type != OBJ_HASH) {
        c->add_wrongtype();
        return 0;
    }
    if (!e) e = entry_create(c, argv[1], OBJ_HASH);
    if (!e) return 0;
    double cur = 0;
    CPLUS_NULLABLE DNode *dn = e->o->h->find(argv[2]->p, argv[2]->len);
    if (dn) {
        if (!parse_double(((CPLUS_NULLABLE Str *)dn->val)->p, &cur)) {
            c->add_err("ERR hash value is not a float");
            return 0;
        }
    }
    double nv = cur + incr;
    if (isnan(nv) || isinf(nv)) {
        c->add_err("ERR increment would produce NaN or Infinity");
        return 0;
    }
    char buf[64];
    double_to_str(buf, sizeof(buf), nv);
    e->o->h->put(argv[2]->p, argv[2]->len, (void *)str_new(buf, (int)strlen(buf)));
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    c->add_bulk_cstr(buf);
    return 0;
}

static int cmd_hrandfield(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    long long count = 1;
    int have_count = argc >= 3;
    int withvalues = 0;
    if (have_count) {
        if (!parse_ll(argv[2]->p, &count)) {
            c->add_err("ERR value is not an integer or out of range");
            return 0;
        }
        if (argc >= 4) {
            if (str_eq_ci(argv[3], "WITHVALUES")) withvalues = 1;
            else {
                c->add_err("ERR syntax error");
                return 0;
            }
        }
    }
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (e && e->type != OBJ_HASH) {
        c->add_wrongtype();
        return 0;
    }
    if (!e) {
        if (have_count) c->add_array(0);
        else c->add_null();
        return 0;
    }
    Dict *h = e->o->h;
    int n = h->used;
    if (n == 0) {
        if (have_count) c->add_array(0);
        else c->add_null();
        return 0;
    }
    CPLUS_NULLABLE DNode **arr = (CPLUS_NULLABLE DNode **)malloc(sizeof(DNode *) * (size_t)n);
    if (!arr) return 0;
    int k = 0;
    for (int i = 0; i < h->nbuckets && k < n; i++) {
        CPLUS_NULLABLE DNode *dn = h->buckets[i];
        while (dn && k < n) {
            arr[k++] = dn;
            dn = dn->next;
        }
    }
    n = k;
    if (!have_count) {
        CPLUS_NULLABLE DNode *dn = arr[rand() % n];
        c->add_bulk(dn->key, dn->klen);
        free(arr);
        return 0;
    }
    long long out = count < 0 ? -count : count;
    if (count >= 0 && out > n) out = n;
    c->add_array(withvalues ? out * 2 : out);
    for (long long i = 0; i < out; i++) {
        int pick = 0;
        if (count < 0) {
            pick = (int)(rand() % n);
        } else {
            pick = (int)i + (int)(rand() % (n - (int)i));
            CPLUS_NULLABLE DNode *tmp = arr[i];
            arr[i] = arr[pick];
            arr[pick] = tmp;
            pick = (int)i;
        }
        CPLUS_NULLABLE DNode *dn = arr[pick];
        c->add_bulk(dn->key, dn->klen);
        if (withvalues) c->add_bulk_str((CPLUS_NULLABLE Str *)dn->val);
    }
    free(arr);
    return 0;
}

/* ------------------------------------------------------------------ */
/* Set commands                                                        */
/* ------------------------------------------------------------------ */

static int sadd_generic(Client *c, CPLUS_NULLABLE Str **argv, int argc) {
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (e && e->type != OBJ_SET) {
        c->add_wrongtype();
        return 0;
    }
    if (!e) e = entry_create(c, argv[1], OBJ_SET);
    if (!e) return 0;
    long long added = 0;
    for (int i = 2; i < argc; i++) added += e->o->set->put(argv[i]->p, argv[i]->len, (void *)0);
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    c->add_long(added);
    return 0;
}

static int cmd_sadd(Client *c, int argc, CPLUS_NULLABLE Str **argv) { return sadd_generic(c, argv, argc); }

static int cmd_srem(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    Db *kdb = cur_db(c);
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (!e) {
        c->add_long(0);
        c->no_prop = 1;
        return 0;
    }
    if (e->type != OBJ_SET) {
        c->add_wrongtype();
        return 0;
    }
    long long n = 0;
    for (int i = 2; i < argc; i++) n += e->o->set->del(argv[i]->p, argv[i]->len, (CPLUS_NULLABLE void **)0);
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    c->add_long(n);
    if (e->o->set->used == 0) kdb->delete_entry(c->db, e);
    return 0;
}

static int cmd_smembers(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (e && e->type != OBJ_SET) {
        c->add_wrongtype();
        return 0;
    }
    if (!e) {
        c->add_set_hdr(0);
        return 0;
    }
    Dict *s = e->o->set;
    c->add_set_hdr(s->used);
    for (int i = 0; i < s->nbuckets; i++) {
        CPLUS_NULLABLE DNode *dn = s->buckets[i];
        while (dn) {
            c->add_bulk(dn->key, dn->klen);
            dn = dn->next;
        }
    }
    return 0;
}

static int cmd_sismember(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (!e) {
        c->add_long(0);
        return 0;
    }
    if (e->type != OBJ_SET) {
        c->add_wrongtype();
        return 0;
    }
    c->add_long(e->o->set->find(argv[2]->p, argv[2]->len) ? 1 : 0);
    return 0;
}

static int cmd_smismember(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (e && e->type != OBJ_SET) {
        c->add_wrongtype();
        return 0;
    }
    c->add_array(argc - 2);
    for (int i = 2; i < argc; i++) {
        c->add_long((e && e->o->set->find(argv[i]->p, argv[i]->len)) ? 1 : 0);
    }
    return 0;
}

static int cmd_scard(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (!e) {
        c->add_long(0);
        return 0;
    }
    if (e->type != OBJ_SET) {
        c->add_wrongtype();
        return 0;
    }
    c->add_long(e->o->set->used);
    return 0;
}

static int cmd_spop(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    Db *kdb = cur_db(c);
    long long count = 1;
    int have_count = argc >= 3;
    if (have_count) {
        if (!parse_ll(argv[2]->p, &count) || count < 0) {
            c->add_err("ERR value is out of range, must be positive");
            return 0;
        }
    }
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (e && e->type != OBJ_SET) {
        c->add_wrongtype();
        return 0;
    }
    if (!e) {
        c->no_prop = 1;
        if (have_count) c->add_array(0);
        else c->add_null();
        return 0;
    }
    Dict *s = e->o->set;
    long long n = count;
    if (n > s->used) n = s->used;
    if (n == 0) {
        c->add_array(0);
        c->no_prop = 1;
        return 0;
    }
    Buf prop;
    prop.addf("*%d\r\n$4\r\nSREM\r\n$%d\r\n", (int)(n + 2), argv[1]->len);
    prop.add(argv[1]->p, (size_t)argv[1]->len);
    prop.add("\r\n", 2u);
    if (have_count) c->add_array(n);
    for (long long i = 0; i < n; i++) {
        /* pick a random remaining member */
        int want = (int)(rand() % s->used);
        CPLUS_NULLABLE DNode *propdn = (CPLUS_NULLABLE DNode *)0;
        int idx = 0;
        for (int b = 0; b < s->nbuckets && !propdn; b++) {
            CPLUS_NULLABLE DNode *cur = s->buckets[b];
            while (cur) {
                if (idx == want) {
                    propdn = cur;
                    break;
                }
                idx++;
                cur = cur->next;
            }
        }
        if (propdn == (CPLUS_NULLABLE DNode *)0) break;
        DNode *pd = (DNode *)propdn;
        if (!have_count) c->add_bulk(pd->key, pd->klen);
        else c->add_bulk(pd->key, pd->klen);
        prop.addf("$%d\r\n", pd->klen);
        prop.add(pd->key, (size_t)pd->klen);
        prop.add("\r\n", 2u);
        s->del(pd->key, pd->klen, (CPLUS_NULLABLE void **)0);
    }
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    c->prop_reset();
    c->prop.add(prop.p, prop.len);
    prop.drop();
    if (s->used == 0) kdb->delete_entry(c->db, e);
    return 0;
}

static int cmd_srandmember(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    long long count = 1;
    int have_count = argc >= 3;
    if (have_count) {
        if (!parse_ll(argv[2]->p, &count)) {
            c->add_err("ERR value is not an integer or out of range");
            return 0;
        }
    }
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (e && e->type != OBJ_SET) {
        c->add_wrongtype();
        return 0;
    }
    if (!e) {
        if (have_count) c->add_array(0);
        else c->add_null();
        return 0;
    }
    Dict *s = e->o->set;
    int n = s->used;
    if (n == 0) {
        if (have_count) c->add_array(0);
        else c->add_null();
        return 0;
    }
    CPLUS_NULLABLE DNode **arr = (CPLUS_NULLABLE DNode **)malloc(sizeof(DNode *) * (size_t)n);
    if (!arr) return 0;
    int k = 0;
    for (int i = 0; i < s->nbuckets && k < n; i++) {
        CPLUS_NULLABLE DNode *dn = s->buckets[i];
        while (dn && k < n) {
            arr[k++] = dn;
            dn = dn->next;
        }
    }
    n = k;
    if (!have_count) {
        CPLUS_NULLABLE DNode *dn = arr[rand() % n];
        c->add_bulk(dn->key, dn->klen);
        free(arr);
        return 0;
    }
    long long out = count < 0 ? -count : count;
    if (count >= 0 && out > n) out = n;
    c->add_array(out);
    for (long long i = 0; i < out; i++) {
        int pick = 0;
        if (count < 0) {
            pick = (int)(rand() % n);
        } else {
            pick = (int)i + (int)(rand() % (n - (int)i));
            CPLUS_NULLABLE DNode *tmp = arr[i];
            arr[i] = arr[pick];
            arr[pick] = tmp;
            pick = (int)i;
        }
        c->add_bulk(arr[pick]->key, arr[pick]->klen);
    }
    free(arr);
    return 0;
}

static int cmd_smove(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    Db *kdb = cur_db(c);
    (void)argc;
    CPLUS_NULLABLE KeyEntry *se = c->lookup_key(argv[1]);
    if (se && se->type != OBJ_SET) {
        c->add_wrongtype();
        return 0;
    }
    CPLUS_NULLABLE KeyEntry *de = c->lookup_key_quiet(argv[2]);
    if (de && de->type != OBJ_SET) {
        c->add_wrongtype();
        return 0;
    }
    if (!se || !se->o->set->find(argv[3]->p, argv[3]->len)) {
        c->add_long(0);
        c->no_prop = 1;
        return 0;
    }
    if (str_eqs(argv[1], argv[2])) {
        c->add_long(1);
        c->no_prop = 1;
        return 0;
    }
    se->o->set->del(argv[3]->p, argv[3]->len, (CPLUS_NULLABLE void **)0);
    if (!de) de = entry_create(c, argv[2], OBJ_SET);
    if (de) de->o->set->put(argv[3]->p, argv[3]->len, (void *)0);
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    signal_modified(c->db, argv[2]->p, argv[2]->len);
    c->add_long(1);
    if (se->o->set->used == 0) kdb->delete_entry(c->db, se);
    return 0;
}

/* Set algebra. op: 0 = intersect, 1 = union, 2 = diff. */
static int set_algebra(Client *c, int argc, CPLUS_NULLABLE Str **argv, int op, int store) {
    Db *kdb = cur_db(c);
    int first = store ? 2 : 1;
    int nkeys = argc - first;
    if (nkeys <= 0) {
        c->add_err("ERR wrong number of arguments for '%s' command", argv[0]->p);
        return 0;
    }
    CPLUS_NULLABLE KeyEntry **es = (CPLUS_NULLABLE KeyEntry **)calloc((size_t)nkeys, sizeof(KeyEntry *));
    if (!es) return 0;
    for (int i = 0; i < nkeys; i++) {
        es[i] = c->lookup_key(argv[first + i]);
        if (es[i] && es[i]->type != OBJ_SET) {
            free(es);
            c->add_wrongtype();
            return 0;
        }
    }
    CPLUS_NULLABLE Dict *setres = dict_new();
    if (op == 1) {
        for (int i = 0; i < nkeys; i++) {
            if (!es[i]) continue;
            for (int b = 0; b < es[i]->o->set->nbuckets; b++) {
                CPLUS_NULLABLE DNode *dn = es[i]->o->set->buckets[b];
                while (dn) {
                    setres->put(dn->key, dn->klen, (void *)0);
                    dn = dn->next;
                }
            }
        }
    } else if (op == 0) {
        if (es[0]) {
            for (int b = 0; b < es[0]->o->set->nbuckets; b++) {
                CPLUS_NULLABLE DNode *dn = es[0]->o->set->buckets[b];
                while (dn) {
                    int inall = 1;
                    for (int i = 1; i < nkeys; i++) {
                        CPLUS_NULLABLE KeyEntry *esi = es[i];
                        if (!esi || !esi->o->set->find(dn->key, dn->klen)) {
                            inall = 0;
                            break;
                        }
                    }
                    if (inall) setres->put(dn->key, dn->klen, (void *)0);
                    dn = dn->next;
                }
            }
        }
    } else {
        if (es[0]) {
            for (int b = 0; b < es[0]->o->set->nbuckets; b++) {
                CPLUS_NULLABLE DNode *dn = es[0]->o->set->buckets[b];
                while (dn) {
                    int inset = 0;
                    for (int i = 1; i < nkeys; i++) {
                        CPLUS_NULLABLE KeyEntry *esi = es[i];
                        if (esi && esi->o->set->find(dn->key, dn->klen)) {
                            inset = 1;
                            break;
                        }
                    }
                    if (!inset) setres->put(dn->key, dn->klen, (void *)0);
                    dn = dn->next;
                }
            }
        }
    }
    free(es);
    if (store) {
        CPLUS_NULLABLE KeyEntry *dst = c->lookup_key_quiet(argv[1]);
        if (dst && dst->type != OBJ_SET) {
            g_dict_free_plain(setres);
            c->add_wrongtype();
            return 0;
        }
        if (setres->used == 0) {
            if (dst) kdb->delete_entry(c->db, dst);
            c->add_long(0);
            c->prop_reset();
            c->prop_arg_cstr("DEL");
            c->prop_arg(argv[1]->p, argv[1]->len);
            g_dict_free_plain(setres);
            return 0;
        }
        if (!dst) dst = entry_create(c, argv[1], OBJ_SET);
        if (dst) {
            g_dict_free_plain(dst->o->set);
            dst->o->set = setres;
            signal_modified(c->db, argv[1]->p, argv[1]->len);
        }
        c->add_long(setres->used);
        return 0;
    }
    c->add_set_hdr(setres->used);
    for (int b = 0; b < setres->nbuckets; b++) {
        CPLUS_NULLABLE DNode *dn = setres->buckets[b];
        while (dn) {
            c->add_bulk(dn->key, dn->klen);
            dn = dn->next;
        }
    }
    g_dict_free_plain(setres);
    return 0;
}

static int cmd_sinter(Client *c, int argc, CPLUS_NULLABLE Str **argv) { return set_algebra(c, argc, argv, 0, 0); }
static int cmd_sunion(Client *c, int argc, CPLUS_NULLABLE Str **argv) { return set_algebra(c, argc, argv, 1, 0); }
static int cmd_sdiff(Client *c, int argc, CPLUS_NULLABLE Str **argv) { return set_algebra(c, argc, argv, 2, 0); }
static int cmd_sinterstore(Client *c, int argc, CPLUS_NULLABLE Str **argv) { return set_algebra(c, argc, argv, 0, 1); }
static int cmd_sunionstore(Client *c, int argc, CPLUS_NULLABLE Str **argv) { return set_algebra(c, argc, argv, 1, 1); }
static int cmd_sdiffstore(Client *c, int argc, CPLUS_NULLABLE Str **argv) { return set_algebra(c, argc, argv, 2, 1); }

static int cmd_sintercard(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    long long nk = 0;
    if (!parse_ll(argv[1]->p, &nk) || nk <= 0) {
        c->add_err("ERR numkeys should be greater than 0");
        return 0;
    }
    if (nk > argc - 2) {
        c->add_err("ERR Number of keys can't be greater than number of args");
        return 0;
    }
    long long limit = 0;
    for (int i = (int)nk + 2; i < argc; i++) {
        if (str_eq_ci(argv[i], "LIMIT") && i + 1 < argc) {
            if (!parse_ll(argv[++i]->p, &limit) || limit < 0) {
                c->add_err("ERR LIMIT can't be negative");
                return 0;
            }
        } else {
            c->add_err("ERR syntax error");
            return 0;
        }
    }
    CPLUS_NULLABLE KeyEntry *e0 = c->lookup_key(argv[2]);
    if (!e0) {
        c->add_long(0);
        return 0;
    }
    if (e0->type != OBJ_SET) {
        c->add_wrongtype();
        return 0;
    }
    long long cnt = 0;
    for (int b = 0; b < e0->o->set->nbuckets; b++) {
        CPLUS_NULLABLE DNode *dn = e0->o->set->buckets[b];
        while (dn) {
            int inall = 1;
            for (long long i = 1; i < nk; i++) {
                CPLUS_NULLABLE KeyEntry *ei = c->lookup_key(argv[2 + i]);
                if (!ei || ei->type != OBJ_SET || !ei->o->set->find(dn->key, dn->klen)) {
                    inall = 0;
                    break;
                }
            }
            if (inall) {
                cnt++;
                if (limit != 0 && cnt >= limit) break;
            }
            dn = dn->next;
        }
        if (limit != 0 && cnt >= limit) break;
    }
    c->add_long(cnt);
    return 0;
}
/* ------------------------------------------------------------------ */
/* Sorted set commands                                                 */
/* ------------------------------------------------------------------ */

static void add_score(Client *c, double v) {
    char tmp[64];
    fmt_double(tmp, sizeof(tmp), v);
    c->add_bulk_cstr(tmp);
}

static int parse_score_bound(const Str *s, double *out, int *exclusive) {
    const char *p = s->p;
    *exclusive = 0;
    if (s->len > 0 && p[0] == '(') {
        *exclusive = 1;
        p++;
    }
    if (strcasecmp(p, "inf") == 0 || strcasecmp(p, "+inf") == 0) {
        *out = INFINITY;
        return 1;
    }
    if (strcasecmp(p, "-inf") == 0) {
        *out = -INFINITY;
        return 1;
    }
    double v = 0;
    if (!parse_double(p, &v)) return 0;
    *out = v;
    return 1;
}

class LexBound {
    int kind; /* 0 = -inf, 1 = +inf, 2 = inclusive, 3 = exclusive */
    const char *s;
    int len;

    LexBound(void) {
        this->kind = 0;
        this->s = (const char *)0;
        this->len = 0;
    }

    int parse(const Str *a) {
        const char *ap = a->p;
        this->s = ap;
        this->len = 0;
        if (a->len == 1 && ap[0] == '-') {
            this->kind = 0;
            return 1;
        }
        if (a->len == 1 && ap[0] == '+') {
            this->kind = 1;
            return 1;
        }
        if (a->len >= 1 && (ap[0] == '[' || ap[0] == '(')) {
            this->kind = ap[0] == '[' ? 2 : 3;
            this->s = ap + 1;
            this->len = a->len - 1;
            return 1;
        }
        return 0;
    }
};

static int zmemcmp(const char *a, int alen, const char *b, int blen) {
    int n = alen < blen ? alen : blen;
    int r = n > 0 ? memcmp(a, b, (size_t)n) : 0;
    if (r != 0) return r;
    if (alen < blen) return -1;
    if (alen > blen) return 1;
    return 0;
}

static int lex_ge_min(const char *m, int mlen, const LexBound *b) {
    if (b->kind == 0) return 1;
    if (b->kind == 1) return 0;
    int r = zmemcmp(m, mlen, b->s, b->len);
    return b->kind == 2 ? r >= 0 : r > 0;
}

static int lex_le_max(const char *m, int mlen, const LexBound *b) {
    if (b->kind == 1) return 1;
    if (b->kind == 0) return 0;
    int r = zmemcmp(m, mlen, b->s, b->len);
    return b->kind == 2 ? r <= 0 : r < 0;
}

static void zset_emit_list(Client *c, CPLUS_NULLABLE ZNode **arr, int n, int withscores) {
    c->add_array(withscores ? (long long)n * 2 : n);
    for (int i = 0; i < n; i++) {
        c->add_bulk(arr[i]->member, arr[i]->mlen);
        if (withscores) add_score(c, arr[i]->score);
    }
}

static CPLUS_NULLABLE ZNode **zset_collect_by_rank(Zset *z, long long start, long long stop, int rev, int *out_n) {
    z->sort();
    int n = z->nsorted;
    *out_n = 0;
    if (start < 0) start += n;
    if (stop < 0) stop += n;
    if (start < 0) start = 0;
    if (stop >= n) stop = n - 1;
    if (start > stop || start >= n || n == 0) return (CPLUS_NULLABLE ZNode **)0;
    int cnt = (int)(stop - start + 1);
    CPLUS_NULLABLE ZNode **arr = (CPLUS_NULLABLE ZNode **)malloc(sizeof(ZNode *) * (size_t)cnt);
    if (!arr) return (CPLUS_NULLABLE ZNode **)0;
    for (int i = 0; i < cnt; i++) {
        int idx = rev ? n - 1 - (int)(start + i) : (int)(start + i);
        arr[i] = z->sorted[idx];
    }
    *out_n = cnt;
    return arr;
}

static CPLUS_NULLABLE ZNode **zset_collect_by_score(Zset *z, double min, int minex, double max, int maxex, int rev, long long off, long long limit, int *out_n) {
    z->sort();
    int n = z->nsorted;
    *out_n = 0;
    if (n == 0) return (CPLUS_NULLABLE ZNode **)0;
    CPLUS_NULLABLE ZNode **tmp = (CPLUS_NULLABLE ZNode **)malloc(sizeof(ZNode *) * (size_t)n);
    if (!tmp) return (CPLUS_NULLABLE ZNode **)0;
    int k = 0;
    for (int i = 0; i < n; i++) {
        double sc = z->sorted[i]->score;
        int oklow = minex ? sc > min : sc >= min;
        int okhigh = maxex ? sc < max : sc <= max;
        if (oklow && okhigh) tmp[k++] = z->sorted[i];
    }
    if (rev) {
        for (int i = 0; i < k / 2; i++) {
            CPLUS_NULLABLE ZNode *t = tmp[i];
            tmp[i] = tmp[k - 1 - i];
            tmp[k - 1 - i] = t;
        }
    }
    long long start = off < 0 ? 0 : off;
    long long cnt = limit < 0 ? k - start : limit;
    if (start > k) start = k;
    if (start + cnt > k) cnt = k - start;
    if (cnt <= 0) {
        free(tmp);
        return (CPLUS_NULLABLE ZNode **)0;
    }
    CPLUS_NULLABLE ZNode **fin = (CPLUS_NULLABLE ZNode **)malloc(sizeof(ZNode *) * (size_t)cnt);
    if (!fin) {
        free(tmp);
        return (CPLUS_NULLABLE ZNode **)0;
    }
    for (long long i = 0; i < cnt; i++) fin[i] = tmp[start + i];
    free(tmp);
    *out_n = (int)cnt;
    return fin;
}

static CPLUS_NULLABLE ZNode **zset_collect_by_lex(Zset *z, const LexBound *min, const LexBound *max, int rev, long long off, long long limit, int *out_n) {
    z->sort();
    int n = z->nsorted;
    *out_n = 0;
    if (n == 0) return (CPLUS_NULLABLE ZNode **)0;
    CPLUS_NULLABLE ZNode **all = (CPLUS_NULLABLE ZNode **)malloc(sizeof(ZNode *) * (size_t)n);
    if (!all) return (CPLUS_NULLABLE ZNode **)0;
    int k = 0;
    if (!rev) {
        for (int i = 0; i < n; i++) {
            CPLUS_NULLABLE ZNode *zn = z->sorted[i];
            if (lex_ge_min(zn->member, zn->mlen, min) && lex_le_max(zn->member, zn->mlen, max)) all[k++] = zn;
        }
    } else {
        for (int i = n - 1; i >= 0; i--) {
            CPLUS_NULLABLE ZNode *zn = z->sorted[i];
            if (lex_ge_min(zn->member, zn->mlen, min) && lex_le_max(zn->member, zn->mlen, max)) all[k++] = zn;
        }
    }
    long long start = off < 0 ? 0 : off;
    long long cnt = limit < 0 ? k - start : limit;
    if (start > k) start = k;
    if (start + cnt > k) cnt = k - start;
    if (cnt <= 0) {
        free(all);
        return (CPLUS_NULLABLE ZNode **)0;
    }
    CPLUS_NULLABLE ZNode **fin = (CPLUS_NULLABLE ZNode **)malloc(sizeof(ZNode *) * (size_t)cnt);
    if (!fin) {
        free(all);
        return (CPLUS_NULLABLE ZNode **)0;
    }
    for (long long i = 0; i < cnt; i++) fin[i] = all[start + i];
    free(all);
    *out_n = (int)cnt;
    return fin;
}

static int cmd_zadd(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    Db *kdb = cur_db(c);
    int nx = 0, xx = 0, gt = 0, lt = 0, ch = 0, incr = 0;
    int i = 2;
    while (i < argc) {
        if (str_eq_ci(argv[i], "NX")) nx = 1;
        else if (str_eq_ci(argv[i], "XX")) xx = 1;
        else if (str_eq_ci(argv[i], "GT")) gt = 1;
        else if (str_eq_ci(argv[i], "LT")) lt = 1;
        else if (str_eq_ci(argv[i], "CH")) ch = 1;
        else if (str_eq_ci(argv[i], "INCR")) incr = 1;
        else break;
        i++;
    }
    if (nx && xx) {
        c->add_err("ERR XX and NX options at the same time are not compatible");
        return 0;
    }
    if ((gt && nx) || (lt && nx) || (gt && lt)) {
        c->add_err("ERR GT, LT, and/or NX options at the same time are not compatible");
        return 0;
    }
    int npairs = argc - i;
    if (npairs <= 0 || npairs % 2 != 0) {
        c->add_err("ERR syntax error");
        return 0;
    }
    if (incr && npairs != 2) {
        c->add_err("ERR INCR option supports a single increment-element pair");
        return 0;
    }
    for (int k = i; k < argc; k += 2) {
        double sc = 0;
        if (!parse_double(argv[k]->p, &sc)) {
            c->add_err("ERR value is not a valid float");
            return 0;
        }
    }
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (e && e->type != OBJ_ZSET) {
        c->add_wrongtype();
        return 0;
    }
    if (!e) {
        if (xx) {
            if (incr) c->add_null();
            else c->add_long(0);
            c->no_prop = 1;
            return 0;
        }
        e = entry_create(c, argv[1], OBJ_ZSET);
        if (!e) return 0;
    }
    Zset *z = e->o->z;
    long long added = 0, changed = 0;
    int done = 0;
    CPLUS_NULLABLE ZNode *incr_node = (CPLUS_NULLABLE ZNode *)0;
    int incr_ok = 0;
    for (int k = i; k < argc; k += 2) {
        double sc = 0;
        parse_double(argv[k]->p, &sc);
        CPLUS_NULLABLE ZNode *zn = z->find(argv[k + 1]->p, argv[k + 1]->len);
        if (nx && zn) continue;
        if (xx && !zn) continue;
        double ns = sc;
        int isnew = 0;
        if (zn) {
            ns = incr ? zn->score + sc : sc;
            if (gt && ns <= zn->score) continue;
            if (lt && ns >= zn->score) continue;
            if (ns != zn->score) {
                zn->score = ns;
                z->dirty = 1;
                changed++;
            }
            incr_node = zn;
            incr_ok = 1;
        } else {
            if (isnan(ns) || isinf(ns)) {
                c->add_err("ERR resulting score is not a number (NaN)");
                continue;
            }
            z->add(argv[k + 1]->p, argv[k + 1]->len, ns);
            added++;
            isnew = 1;
            incr_node = z->find(argv[k + 1]->p, argv[k + 1]->len);
            incr_ok = 1;
        }
        done = 1;
        (void)isnew;
    }
    if (added > 0 || changed > 0) signal_modified(c->db, argv[1]->p, argv[1]->len);
    if (added == 0 && changed == 0) c->no_prop = 1;
    if (incr) {
        int have_incr = 0;
        double incr_val = 0.0;
        if (incr_ok && done && incr_node != (CPLUS_NULLABLE ZNode *)0) {
            incr_val = incr_node->score;
            have_incr = 1;
        }
        if (!have_incr || incr_val != incr_val || isinf(incr_val)) {
            c->add_null();
        } else add_score(c, incr_val);
    } else if (ch) {
        c->add_long(added + changed);
    } else {
        c->add_long(added);
    }
    if (z->d->used == 0) kdb->delete_entry(c->db, e);
    return 0;
}

static int cmd_zrem(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    Db *kdb = cur_db(c);
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (!e) {
        c->add_long(0);
        c->no_prop = 1;
        return 0;
    }
    if (e->type != OBJ_ZSET) {
        c->add_wrongtype();
        return 0;
    }
    long long n = 0;
    for (int i = 2; i < argc; i++) {
        CPLUS_NULLABLE ZNode *zn = e->o->z->remove(argv[i]->p, argv[i]->len);
        if (zn) {
            free(zn);
            n++;
        }
    }
    if (n > 0) signal_modified(c->db, argv[1]->p, argv[1]->len);
    else c->no_prop = 1;
    c->add_long(n);
    if (e->o->z->d->used == 0) kdb->delete_entry(c->db, e);
    return 0;
}

static int cmd_zscore(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (!e) {
        c->add_null();
        return 0;
    }
    if (e->type != OBJ_ZSET) {
        c->add_wrongtype();
        return 0;
    }
    CPLUS_NULLABLE ZNode *zn = e->o->z->find(argv[2]->p, argv[2]->len);
    if (!zn) c->add_null();
    else c->add_double(zn->score);
    return 0;
}

static int cmd_zmscore(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (e && e->type != OBJ_ZSET) {
        c->add_wrongtype();
        return 0;
    }
    c->add_array(argc - 2);
    for (int i = 2; i < argc; i++) {
        CPLUS_NULLABLE ZNode *zn = e ? e->o->z->find(argv[i]->p, argv[i]->len) : (CPLUS_NULLABLE ZNode *)0;
        if (!zn) c->add_null();
        else c->add_double(zn->score);
    }
    return 0;
}

static int cmd_zincrby(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    double incr = 0;
    if (!parse_double(argv[2]->p, &incr)) {
        c->add_err("ERR value is not a valid float");
        return 0;
    }
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (e && e->type != OBJ_ZSET) {
        c->add_wrongtype();
        return 0;
    }
    if (!e) e = entry_create(c, argv[1], OBJ_ZSET);
    if (!e) return 0;
    CPLUS_NULLABLE ZNode *zn = e->o->z->find(argv[3]->p, argv[3]->len);
    double ns = zn ? zn->score + incr : incr;
    if (isnan(ns) || isinf(ns)) {
        c->add_err("ERR resulting score is not a number (NaN)");
        return 0;
    }
    e->o->z->add(argv[3]->p, argv[3]->len, ns);
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    add_score(c, ns);
    return 0;
}

static int cmd_zcard(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (!e) {
        c->add_long(0);
        return 0;
    }
    if (e->type != OBJ_ZSET) {
        c->add_wrongtype();
        return 0;
    }
    c->add_long(e->o->z->d->used);
    return 0;
}

static int cmd_zcount(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    double min = 0, max = 0;
    int minex = 0, maxex = 0;
    if (!parse_score_bound(argv[2], &min, &minex) || !parse_score_bound(argv[3], &max, &maxex)) {
        c->add_err("ERR min or max is not a float");
        return 0;
    }
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (!e) {
        c->add_long(0);
        return 0;
    }
    if (e->type != OBJ_ZSET) {
        c->add_wrongtype();
        return 0;
    }
    Zset *z = e->o->z;
    long long cnt = 0;
    for (int b = 0; b < z->d->nbuckets; b++) {
        CPLUS_NULLABLE DNode *dn = z->d->buckets[b];
        while (dn) {
            CPLUS_NULLABLE ZNode *zn = (CPLUS_NULLABLE ZNode *)dn->val;
            if (zn) {
                int oklow = minex ? zn->score > min : zn->score >= min;
                int okhigh = maxex ? zn->score < max : zn->score <= max;
                if (oklow && okhigh) cnt++;
            }
            dn = dn->next;
        }
    }
    c->add_long(cnt);
    return 0;
}

static int zrank_generic(Client *c, CPLUS_NULLABLE Str **argv, int rev) {
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (!e) {
        c->add_null();
        return 0;
    }
    if (e->type != OBJ_ZSET) {
        c->add_wrongtype();
        return 0;
    }
    Zset *z = e->o->z;
    z->sort();
    for (int i = 0; i < z->nsorted; i++) {
        if (z->sorted[i]->mlen == argv[2]->len && memcmp(z->sorted[i]->member, argv[2]->p, (size_t)argv[2]->len) == 0) {
            c->add_long(rev ? z->nsorted - 1 - i : i);
            return 0;
        }
    }
    c->add_null();
    return 0;
}

static int cmd_zrank(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    return zrank_generic(c, argv, 0);
}

static int cmd_zrevrank(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    return zrank_generic(c, argv, 1);
}

/* ZRANGE key start stop [BYSCORE|BYLEX] [REV] [LIMIT o c] [WITHSCORES] */
static int cmd_zrange(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    int kind = 0; /* 0 rank, 1 score, 2 lex */
    int rev = 0, withscores = 0, has_limit = 0;
    long long off = 0, lim = -1;
    for (int i = 4; i < argc; i++) {
        if (str_eq_ci(argv[i], "BYSCORE")) kind = 1;
        else if (str_eq_ci(argv[i], "BYLEX")) kind = 2;
        else if (str_eq_ci(argv[i], "REV")) rev = 1;
        else if (str_eq_ci(argv[i], "WITHSCORES")) withscores = 1;
        else if (str_eq_ci(argv[i], "LIMIT") && i + 2 < argc) {
            if (!parse_ll(argv[i + 1]->p, &off) || !parse_ll(argv[i + 2]->p, &lim)) {
                c->add_err("ERR value is not an integer or out of range");
                return 0;
            }
            has_limit = 1;
            i += 2;
        } else {
            c->add_err("ERR syntax error");
            return 0;
        }
    }
    if (rev && kind == 0 && has_limit) {
        c->add_err("ERR syntax error, LIMIT is only supported in combination with either BYSCORE or BYLEX");
        return 0;
    }
    if (has_limit && kind == 0) {
        c->add_err("ERR syntax error, LIMIT is only supported in combination with either BYSCORE or BYLEX");
        return 0;
    }
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (e && e->type != OBJ_ZSET) {
        c->add_wrongtype();
        return 0;
    }
    if (!e) {
        c->add_array(0);
        return 0;
    }
    Zset *z = e->o->z;
    if (kind == 0) {
        long long start = 0, stop = 0;
        if (!parse_ll(argv[2]->p, &start) || !parse_ll(argv[3]->p, &stop)) {
            c->add_err("ERR value is not an integer or out of range");
            return 0;
        }
        int n = 0;
        CPLUS_NULLABLE ZNode **arr = zset_collect_by_rank(z, start, stop, rev, &n);
        zset_emit_list(c, arr, n, withscores);
        free(arr);
        return 0;
    }
    if (kind == 1) {
        double min = 0, max = 0;
        int minex = 0, maxex = 0;
        const Str *a = rev ? argv[3] : argv[2];
        const Str *b = rev ? argv[2] : argv[3];
        if (!parse_score_bound(a, &min, &minex) || !parse_score_bound(b, &max, &maxex)) {
            c->add_err("ERR min or max is not a float");
            return 0;
        }
        int n = 0;
        CPLUS_NULLABLE ZNode **arr = zset_collect_by_score(z, min, minex, max, maxex, rev, has_limit ? off : 0, has_limit ? lim : -1, &n);
        zset_emit_list(c, arr, n, withscores);
        free(arr);
        return 0;
    }
    LexBound lb;
    LexBound ub;
    const Str *a = rev ? argv[3] : argv[2];
    const Str *b = rev ? argv[2] : argv[3];
    if (!lb.parse(a) || !ub.parse(b)) {
        c->add_err("ERR min or max not valid string range item");
        return 0;
    }
    int n = 0;
    CPLUS_NULLABLE ZNode **arr = zset_collect_by_lex(z, &lb, &ub, rev, has_limit ? off : 0, has_limit ? lim : -1, &n);
    zset_emit_list(c, arr, n, 0);
    free(arr);
    return 0;
}

static int cmd_zrevrange(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    long long start = 0, stop = 0;
    if (!parse_ll(argv[2]->p, &start) || !parse_ll(argv[3]->p, &stop)) {
        c->add_err("ERR value is not an integer or out of range");
        return 0;
    }
    int withscores = 0;
    for (int i = 4; i < argc; i++) {
        if (str_eq_ci(argv[i], "WITHSCORES")) withscores = 1;
        else {
            c->add_err("ERR syntax error");
            return 0;
        }
    }
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (e && e->type != OBJ_ZSET) {
        c->add_wrongtype();
        return 0;
    }
    if (!e) {
        c->add_array(0);
        return 0;
    }
    int n = 0;
    CPLUS_NULLABLE ZNode **arr = zset_collect_by_rank(e->o->z, start, stop, 1, &n);
    zset_emit_list(c, arr, n, withscores);
    free(arr);
    return 0;
}

static int zrangebyscore_generic(Client *c, int argc, CPLUS_NULLABLE Str **argv, int rev) {
    double min = 0, max = 0;
    int minex = 0, maxex = 0;
    const Str *a = rev ? argv[3] : argv[2];
    const Str *b = rev ? argv[2] : argv[3];
    if (!parse_score_bound(a, &min, &minex) || !parse_score_bound(b, &max, &maxex)) {
        c->add_err("ERR min or max is not a float");
        return 0;
    }
    int withscores = 0, has_limit = 0;
    long long off = 0, lim = -1;
    for (int i = 4; i < argc; i++) {
        if (str_eq_ci(argv[i], "WITHSCORES")) withscores = 1;
        else if (str_eq_ci(argv[i], "LIMIT") && i + 2 < argc) {
            if (!parse_ll(argv[i + 1]->p, &off) || !parse_ll(argv[i + 2]->p, &lim)) {
                c->add_err("ERR value is not an integer or out of range");
                return 0;
            }
            has_limit = 1;
            i += 2;
        } else {
            c->add_err("ERR syntax error");
            return 0;
        }
    }
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (e && e->type != OBJ_ZSET) {
        c->add_wrongtype();
        return 0;
    }
    if (!e) {
        c->add_array(0);
        return 0;
    }
    int n = 0;
    CPLUS_NULLABLE ZNode **arr = zset_collect_by_score(e->o->z, min, minex, max, maxex, rev, has_limit ? off : 0, has_limit ? lim : -1, &n);
    zset_emit_list(c, arr, n, withscores);
    free(arr);
    return 0;
}

static int cmd_zrangebyscore(Client *c, int argc, CPLUS_NULLABLE Str **argv) { return zrangebyscore_generic(c, argc, argv, 0); }
static int cmd_zrevrangebyscore(Client *c, int argc, CPLUS_NULLABLE Str **argv) { return zrangebyscore_generic(c, argc, argv, 1); }

static int cmd_zrangebylex(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    LexBound lb;
    LexBound ub;
    if (!lb.parse(argv[2]) || !ub.parse(argv[3])) {
        c->add_err("ERR min or max not valid string range item");
        return 0;
    }
    int has_limit = 0;
    long long off = 0, lim = -1;
    for (int i = 4; i < argc; i++) {
        if (str_eq_ci(argv[i], "LIMIT") && i + 2 < argc) {
            if (!parse_ll(argv[i + 1]->p, &off) || !parse_ll(argv[i + 2]->p, &lim)) {
                c->add_err("ERR value is not an integer or out of range");
                return 0;
            }
            has_limit = 1;
            i += 2;
        } else {
            c->add_err("ERR syntax error");
            return 0;
        }
    }
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (e && e->type != OBJ_ZSET) {
        c->add_wrongtype();
        return 0;
    }
    if (!e) {
        c->add_array(0);
        return 0;
    }
    int n = 0;
    CPLUS_NULLABLE ZNode **arr = zset_collect_by_lex(e->o->z, &lb, &ub, 0, has_limit ? off : 0, has_limit ? lim : -1, &n);
    zset_emit_list(c, arr, n, 0);
    free(arr);
    return 0;
}

static int zpop_generic(Client *c, int argc, CPLUS_NULLABLE Str **argv, int max) {
    Db *kdb = cur_db(c);
    long long count = 1;
    if (argc >= 3) {
        if (!parse_ll(argv[2]->p, &count) || count < 0) {
            c->add_err("ERR value is out of range, must be positive");
            return 0;
        }
    }
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (e && e->type != OBJ_ZSET) {
        c->add_wrongtype();
        return 0;
    }
    if (!e) {
        c->add_array(0);
        c->no_prop = 1;
        return 0;
    }
    Zset *z = e->o->z;
    z->sort();
    long long n = count;
    if (n > z->nsorted) n = z->nsorted;
    c->add_array(n * 2);
    for (long long i = 0; i < n; i++) {
        CPLUS_NULLABLE ZNode *zn = max ? z->sorted[z->nsorted - 1] : z->sorted[0];
        c->add_bulk(zn->member, zn->mlen);
        add_score(c, zn->score);
        CPLUS_NULLABLE ZNode *rm = z->remove(zn->member, zn->mlen);
        if (rm) free(rm);
        z->sort();
    }
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    if (z->d->used == 0) kdb->delete_entry(c->db, e);
    return 0;
}

static int cmd_zpopmin(Client *c, int argc, CPLUS_NULLABLE Str **argv) { return zpop_generic(c, argc, argv, 0); }
static int cmd_zpopmax(Client *c, int argc, CPLUS_NULLABLE Str **argv) { return zpop_generic(c, argc, argv, 1); }

static int cmd_zremrangebyrank(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    Db *kdb = cur_db(c);
    (void)argc;
    long long start = 0, stop = 0;
    if (!parse_ll(argv[2]->p, &start) || !parse_ll(argv[3]->p, &stop)) {
        c->add_err("ERR value is not an integer or out of range");
        return 0;
    }
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (!e) {
        c->add_long(0);
        c->no_prop = 1;
        return 0;
    }
    if (e->type != OBJ_ZSET) {
        c->add_wrongtype();
        return 0;
    }
    int n = 0;
    CPLUS_NULLABLE ZNode **arr = zset_collect_by_rank(e->o->z, start, stop, 0, &n);
    long long removed = 0;
    for (int i = 0; i < n; i++) {
        CPLUS_NULLABLE ZNode *zn = e->o->z->remove(arr[i]->member, arr[i]->mlen);
        if (zn) {
            free(zn);
            removed++;
        }
    }
    free(arr);
    if (removed > 0) signal_modified(c->db, argv[1]->p, argv[1]->len);
    c->add_long(removed);
    if (e->o->z->d->used == 0) kdb->delete_entry(c->db, e);
    return 0;
}

static int cmd_zremrangebyscore(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    Db *kdb = cur_db(c);
    (void)argc;
    double min = 0, max = 0;
    int minex = 0, maxex = 0;
    if (!parse_score_bound(argv[2], &min, &minex) || !parse_score_bound(argv[3], &max, &maxex)) {
        c->add_err("ERR min or max is not a float");
        return 0;
    }
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (!e) {
        c->add_long(0);
        c->no_prop = 1;
        return 0;
    }
    if (e->type != OBJ_ZSET) {
        c->add_wrongtype();
        return 0;
    }
    int n = 0;
    CPLUS_NULLABLE ZNode **arr = zset_collect_by_score(e->o->z, min, minex, max, maxex, 0, 0, -1, &n);
    long long removed = 0;
    for (int i = 0; i < n; i++) {
        CPLUS_NULLABLE ZNode *zn = e->o->z->remove(arr[i]->member, arr[i]->mlen);
        if (zn) {
            free(zn);
            removed++;
        }
    }
    free(arr);
    if (removed > 0) signal_modified(c->db, argv[1]->p, argv[1]->len);
    c->add_long(removed);
    if (e->o->z->d->used == 0) kdb->delete_entry(c->db, e);
    return 0;
}

static int cmd_zremrangebylex(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    Db *kdb = cur_db(c);
    (void)argc;
    LexBound lb;
    LexBound ub;
    if (!lb.parse(argv[2]) || !ub.parse(argv[3])) {
        c->add_err("ERR min or max not valid string range item");
        return 0;
    }
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (!e) {
        c->add_long(0);
        c->no_prop = 1;
        return 0;
    }
    if (e->type != OBJ_ZSET) {
        c->add_wrongtype();
        return 0;
    }
    int n = 0;
    CPLUS_NULLABLE ZNode **arr = zset_collect_by_lex(e->o->z, &lb, &ub, 0, 0, -1, &n);
    long long removed = 0;
    for (int i = 0; i < n; i++) {
        CPLUS_NULLABLE ZNode *zn = e->o->z->remove(arr[i]->member, arr[i]->mlen);
        if (zn) {
            free(zn);
            removed++;
        }
    }
    free(arr);
    if (removed > 0) signal_modified(c->db, argv[1]->p, argv[1]->len);
    c->add_long(removed);
    if (e->o->z->d->used == 0) kdb->delete_entry(c->db, e);
    return 0;
}

static int cmd_zlexcount(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    LexBound lb;
    LexBound ub;
    if (!lb.parse(argv[2]) || !ub.parse(argv[3])) {
        c->add_err("ERR min or max not valid string range item");
        return 0;
    }
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (!e) {
        c->add_long(0);
        return 0;
    }
    if (e->type != OBJ_ZSET) {
        c->add_wrongtype();
        return 0;
    }
    int n = 0;
    CPLUS_NULLABLE ZNode **arr = zset_collect_by_lex(e->o->z, &lb, &ub, 0, 0, -1, &n);
    free(arr);
    c->add_long(n);
    return 0;
}
/* ------------------------------------------------------------------ */
/* SCAN family                                                         */
/* ------------------------------------------------------------------ */

static long long scan_opts(int argc, CPLUS_NULLABLE Str **argv, int first, const char **pat, int *patlen, long long *count, const char **tname, int *bad) {
    *pat = "*";
    *patlen = 1;
    *count = 10;
    *tname = (CPLUS_NULLABLE const char *)0;
    *bad = 0;
    for (int i = first; i < argc; i++) {
        if (str_eq_ci(argv[i], "MATCH") && i + 1 < argc) {
            *pat = argv[++i]->p;
            *patlen = argv[i]->len;
        } else if (str_eq_ci(argv[i], "COUNT") && i + 1 < argc) {
            if (!parse_ll(argv[++i]->p, count) || *count < 1) {
                *bad = 1;
                return 0;
            }
        } else if (str_eq_ci(argv[i], "TYPE") && i + 1 < argc) {
            *tname = argv[++i]->p;
        } else {
            *bad = 2;
            return 0;
        }
    }
    return 1;
}

static int cmd_scan(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    long long cursor = 0;
    if (!parse_ll(argv[1]->p, &cursor) || cursor < 0) {
        c->add_err("ERR invalid cursor");
        return 0;
    }
    const char *pat = "*";
    int patlen = 1;
    long long count = 10;
    CPLUS_NULLABLE const char *tname = (CPLUS_NULLABLE const char *)0;
    int bad = 0;
    scan_opts(argc, argv, 2, &pat, &patlen, &count, &tname, &bad);
    if (bad) {
        if (bad == 1) c->add_err("ERR syntax error");
        else c->add_err("ERR syntax error");
        return 0;
    }
    Db *db = cur_db(c);
    long long t = now_ms();
    int found_cap = 16;
    int nfound = 0;
    CPLUS_NULLABLE KeyEntry **found = (CPLUS_NULLABLE KeyEntry **)malloc(sizeof(KeyEntry *) * (size_t)found_cap);
    if (!found) return 0;
    long long b = cursor;
    long long next = 0;
    int scanned = 0;
    while (b < db->nbuckets) {
        CPLUS_NULLABLE KeyEntry *e = db->buckets[b];
        while (e) {
            scanned++;
            if (!(e->expire_at != 0 && e->expire_at <= t)) {
                int type_ok = tname == NULL || strcmp(type_name(e->type), tname) == 0;
                if (type_ok && glob_match_len(pat, patlen, e->key, e->klen)) {
                    if (nfound >= found_cap) {
                        found_cap *= 2;
                        CPLUS_NULLABLE KeyEntry **nf = (CPLUS_NULLABLE KeyEntry **)realloc(found, sizeof(KeyEntry *) * (size_t)found_cap);
                        if (!nf) break;
                        found = nf;
                    }
                    found[nfound++] = e;
                }
            }
            e = e->hnext;
        }
        b++;
        if (nfound >= count && (long long)scanned >= count) break;
    }
    if (b >= db->nbuckets) next = 0;
    else next = b;
    c->outbuf.addf("*2\r\n");
    char cbuf[32];
    int clen = snprintf(cbuf, sizeof(cbuf), "%lld", next);
    c->add_bulk(cbuf, clen);
    c->add_array(nfound);
    for (int i = 0; i < nfound; i++) c->add_bulk(found[i]->key, found[i]->klen);
    free(found);
    return 0;
}

static long long dict_scan(Dict *d, long long cursor, long long count, const char *pat, int patlen, CPLUS_NULLABLE DNode ***out, int *nout) {
    *out = (CPLUS_NULLABLE DNode **)0;
    *nout = 0;
    if (!d || cursor < 0) return 0;
    int cap = 16;
    CPLUS_NULLABLE DNode **found = (CPLUS_NULLABLE DNode **)malloc(sizeof(DNode *) * (size_t)cap);
    if (!found) return 0;
    int n = 0;
    long long b = cursor;
    while (b < d->nbuckets) {
        CPLUS_NULLABLE DNode *dn = d->buckets[b];
        while (dn) {
            if (glob_match_len(pat, patlen, dn->key, dn->klen)) {
                if (n >= cap) {
                    cap *= 2;
                    CPLUS_NULLABLE DNode **nf = (CPLUS_NULLABLE DNode **)realloc(found, sizeof(DNode *) * (size_t)cap);
                    if (!nf) break;
                    found = nf;
                }
                found[n++] = dn;
            }
            dn = dn->next;
        }
        b++;
        if (n >= count) break;
    }
    long long next = b >= d->nbuckets ? 0 : b;
    *out = found;
    *nout = n;
    return next;
}

static int hscan_generic(Client *c, int argc, CPLUS_NULLABLE Str **argv, int kind) {
    /* kind: 0 hash (field,value), 1 set (member), 2 zset (member,score) */
    long long cursor = 0;
    if (!parse_ll(argv[2]->p, &cursor) || cursor < 0) {
        c->add_err("ERR invalid cursor");
        return 0;
    }
    const char *pat = "*";
    int patlen = 1;
    long long count = 10;
    CPLUS_NULLABLE const char *tname = (CPLUS_NULLABLE const char *)0;
    int bad = 0;
    scan_opts(argc, argv, 3, &pat, &patlen, &count, &tname, &bad);
    if (bad) {
        c->add_err("ERR syntax error");
        return 0;
    }
    int want_type = OBJ_HASH;
    if (kind == 1) want_type = OBJ_SET;
    if (kind == 2) want_type = OBJ_ZSET;
    CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[1]);
    if (e && e->type != want_type) {
        c->add_wrongtype();
        return 0;
    }
    long long next = 0;
    CPLUS_NULLABLE DNode **scanfound = (CPLUS_NULLABLE DNode **)0;
    int n = 0;
    if (e) {
        Dict *d = kind == 1 ? e->o->set : (kind == 0 ? e->o->h : e->o->z->d);
        next = dict_scan(d, cursor, count, pat, patlen, &scanfound, &n);
    }
    c->outbuf.addf("*2\r\n");
    char cbuf[32];
    int clen = snprintf(cbuf, sizeof(cbuf), "%lld", next);
    c->add_bulk(cbuf, clen);
    if (kind == 0) c->add_array(n * 2);
    else if (kind == 2) c->add_array(n * 2);
    else c->add_array(n);
    if (scanfound == (CPLUS_NULLABLE DNode **)0) n = 0;
    DNode **sf = (DNode **)scanfound;
    for (int i = 0; i < n; i++) {
        c->add_bulk(sf[i]->key, sf[i]->klen);
        if (kind == 0) c->add_bulk_str((CPLUS_NULLABLE Str *)sf[i]->val);
        else if (kind == 2) {
            CPLUS_NULLABLE ZNode *zn = (CPLUS_NULLABLE ZNode *)sf[i]->val;
            add_score(c, zn ? zn->score : 0.0);
        }
    }
    if (scanfound) free(scanfound);
    return 0;
}

static int cmd_hscan(Client *c, int argc, CPLUS_NULLABLE Str **argv) { return hscan_generic(c, argc, argv, 0); }
static int cmd_sscan(Client *c, int argc, CPLUS_NULLABLE Str **argv) { return hscan_generic(c, argc, argv, 1); }
static int cmd_zscan(Client *c, int argc, CPLUS_NULLABLE Str **argv) { return hscan_generic(c, argc, argv, 2); }

/* ------------------------------------------------------------------ */
/* Pub/Sub                                                             */
/* ------------------------------------------------------------------ */

static int cmd_subscribe(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    int pat = str_eq_ci(argv[0], "PSUBSCRIBE");
    if (!pat && !c->subs) c->subs = dict_new();
    for (int i = 1; i < argc; i++) {
        if (pat) {
            int exists = 0;
            for (int k = 0; k < c->npats; k++) {
                if (str_eqs(c->pats[k], argv[i])) exists = 1;
            }
            if (!exists) {
                if (c->npats >= c->patcap) {
                    int nc = c->patcap == 0 ? 4 : c->patcap * 2;
                    CPLUS_NULLABLE Str **np = (CPLUS_NULLABLE Str **)realloc(c->pats, sizeof(Str *) * (size_t)nc);
                    if (np) {
                        c->pats = np;
                        c->patcap = nc;
                    }
                }
                if (c->npats < c->patcap) c->pats[c->npats++] = str_dup(argv[i]);
            }
        } else {
            c->subs->put(argv[i]->p, argv[i]->len, (void *)0);
        }
        c->add_push_hdr(3);
        c->add_bulk_cstr(pat ? "psubscribe" : "subscribe");
        c->add_bulk(argv[i]->p, argv[i]->len);
        c->add_long(c->sub_count());
    }
    return 0;
}

static int send_unsub(Client *c, const char *kind, CPLUS_NULLABLE Str *name, long long count) {
    c->add_push_hdr(3);
    c->add_bulk_cstr(kind);
    if (name) c->add_bulk(name->p, name->len);
    else c->add_null();
    c->add_long(count);
    return 0;
}

static int cmd_unsubscribe(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    int pat = str_eq_ci(argv[0], "PUNSUBSCRIBE");
    if (argc == 1) {
        int sent = 0;
        if (pat) {
            for (int i = 0; i < c->npats; i++) {
                CPLUS_NULLABLE Str *nm = c->pats[i];
                CPLUS_NULLABLE Str *tmp = str_dup(nm);
                g_str_free(nm);
                /* compact the array */
                for (int k = i; k < c->npats - 1; k++) c->pats[k] = c->pats[k + 1];
                c->npats--;
                i--;
                send_unsub(c, "punsubscribe", tmp, c->sub_count());
                g_str_free(tmp);
                sent = 1;
            }
        } else {
            int total = c->subs ? c->subs->used : 0;
            if (total > 0) {
                CPLUS_NULLABLE Str **names = (CPLUS_NULLABLE Str **)malloc(sizeof(Str *) * (size_t)total);
                int k = 0;
                if (names) {
                    for (int b = 0; b < c->subs->nbuckets; b++) {
                        CPLUS_NULLABLE DNode *dn = c->subs->buckets[b];
                        while (dn && k < total) {
                            names[k++] = str_new(dn->key, dn->klen);
                            dn = dn->next;
                        }
                    }
                }
                for (int i = 0; i < k; i++) {
                    c->subs->del(names[i]->p, names[i]->len, (CPLUS_NULLABLE void **)0);
                    send_unsub(c, "unsubscribe", names[i], c->sub_count());
                    g_str_free(names[i]);
                }
                if (names) free(names);
            }
            sent = total > 0 ? 1 : 0;
        }
        if (!sent) send_unsub(c, pat ? "punsubscribe" : "unsubscribe", (CPLUS_NULLABLE Str *)0, c->sub_count());
        return 0;
    }
    for (int i = 1; i < argc; i++) {
        if (pat) {
            for (int k = 0; k < c->npats; k++) {
                if (str_eqs(c->pats[k], argv[i])) {
                    g_str_free(c->pats[k]);
                    for (int j = k; j < c->npats - 1; j++) c->pats[j] = c->pats[j + 1];
                    c->npats--;
                    break;
                }
            }
        } else if (c->subs) {
            c->subs->del(argv[i]->p, argv[i]->len, (CPLUS_NULLABLE void **)0);
        }
        send_unsub(c, pat ? "punsubscribe" : "unsubscribe", argv[i], c->sub_count());
    }
    return 0;
}

static int cmd_publish(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    long long receivers = 0;
    for (int i = 0; i < g_clients.count(); i++) {
        Client *t = g_clients.at(i);
        if (!t || t == c) continue;
        int delivered = 0;
        if (t->subs && t->subs->find(argv[1]->p, argv[1]->len)) {
            t->add_push_hdr(3);
            t->add_bulk_cstr("message");
            t->add_bulk(argv[1]->p, argv[1]->len);
            t->add_bulk(argv[2]->p, argv[2]->len);
            delivered = 1;
        }
        for (int k = 0; k < t->npats; k++) {
            if (glob_match_len(t->pats[k]->p, t->pats[k]->len, argv[1]->p, argv[1]->len)) {
                t->add_push_hdr(4);
                t->add_bulk_cstr("pmessage");
                t->add_bulk(t->pats[k]->p, t->pats[k]->len);
                t->add_bulk(argv[1]->p, argv[1]->len);
                t->add_bulk(argv[2]->p, argv[2]->len);
                delivered = 1;
            }
        }
        if (delivered) receivers++;
    }
    c->add_long(receivers);
    return 0;
}

static int cmd_pubsub(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    if (argc < 2) {
        c->add_err("ERR wrong number of arguments for 'pubsub' command");
        return 0;
    }
    if (str_eq_ci(argv[1], "CHANNELS")) {
        const char *pat = argc >= 3 ? argv[2]->p : "*";
        int patlen = argc >= 3 ? argv[2]->len : 1;
        /* count distinct */
        Dict *seen = dict_new();
        for (int i = 0; i < g_clients.count(); i++) {
            Client *t = g_clients.at(i);
            if (!t || !t->subs) continue;
            for (int b = 0; b < t->subs->nbuckets; b++) {
                CPLUS_NULLABLE DNode *dn = t->subs->buckets[b];
                while (dn) {
                    if (glob_match_len(pat, patlen, dn->key, dn->klen)) seen->put(dn->key, dn->klen, (void *)0);
                    dn = dn->next;
                }
            }
        }
        c->add_array(seen->used);
        for (int b = 0; b < seen->nbuckets; b++) {
            CPLUS_NULLABLE DNode *dn = seen->buckets[b];
            while (dn) {
                c->add_bulk(dn->key, dn->klen);
                dn = dn->next;
            }
        }
        g_dict_free_plain(seen);
        return 0;
    }
    if (str_eq_ci(argv[1], "NUMSUB")) {
        c->add_array((argc - 2) * 2);
        for (int i = 2; i < argc; i++) {
            long long n = 0;
            for (int k = 0; k < g_clients.count(); k++) {
                Client *t = g_clients.at(k);
                if (t && t->subs && t->subs->find(argv[i]->p, argv[i]->len)) n++;
            }
            c->add_bulk(argv[i]->p, argv[i]->len);
            c->add_long(n);
        }
        return 0;
    }
    if (str_eq_ci(argv[1], "NUMPAT")) {
        long long n = 0;
        for (int i = 0; i < g_clients.count(); i++) {
            Client *slot8 = g_clients.at(i);
            if (slot8) n += slot8->npats;
        }
        c->add_long(n);
        return 0;
    }
    c->add_err("ERR Unknown PUBSUB subcommand or wrong number of arguments for '%s'", argv[1]->p);
    return 0;
}

/* ------------------------------------------------------------------ */
/* Transactions                                                        */
/* ------------------------------------------------------------------ */

static int cmd_multi(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    (void)argv;
    if (c->in_multi) {
        c->add_err("ERR MULTI calls can not be nested");
        return 0;
    }
    c->in_multi = 1;
    c->multi_dirty = 0;
    c->queue_clear();
    c->add_ok();
    return 0;
}

static int cmd_discard(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    (void)argv;
    if (!c->in_multi) {
        c->add_err("ERR DISCARD without MULTI");
        return 0;
    }
    c->in_multi = 0;
    c->multi_dirty = 0;
    c->queue_clear();
    c->watches_clear();
    c->add_ok();
    return 0;
}

static int cmd_exec(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    (void)argv;
    if (!c->in_multi) {
        c->add_err("ERR EXEC without MULTI");
        return 0;
    }
    c->in_multi = 0;
    if (c->multi_dirty) {
        c->multi_dirty = 0;
        c->queue_clear();
        c->watches_clear();
        c->add_err("EXECABORT Transaction discarded because of previous errors.");
        return 0;
    }
    int dirty = 0;
    for (int i = 0; i < c->nwatch; i++) {
        WatchRec *w = &c->watches[i];
        if (g_srv.flush_ver[w->db] != w->flush) dirty = 1;
        else if (key_version(w->db, w->key, w->klen) != w->ver) dirty = 1;
    }
    if (dirty) {
        c->queue_clear();
        c->watches_clear();
        c->add_null_array();
        return 0;
    }
    int qn = c->qlen;
    CPLUS_NULLABLE QCmd *q = c->queue;
    c->queue = (CPLUS_NULLABLE QCmd *)0;
    c->qlen = 0;
    c->qcap = 0;
    c->add_array(qn);
    for (int i = 0; i < qn; i++) {
        CPLUS_NULLABLE const Cmd *cmd = cmd_lookup(q[i].argv[0]->p, q[i].argv[0]->len);
        if (!cmd) {
            c->add_err("ERR unknown command '%s'", q[i].argv[0]->p);
        } else {
            c->no_prop = 0;
            run_command(c, cmd, q[i].argc, q[i].argv);
        }
        for (int k = 0; k < q[i].argc; k++) str_free(q[i].argv[k]);
        free(q[i].argv);
    }
    g_obj_release((void *)q);
    c->watches_clear();
    return 0;
}

static int cmd_watch(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    if (c->in_multi) {
        c->add_err("ERR WATCH inside MULTI is not allowed");
        return 0;
    }
    for (int i = 1; i < argc; i++) {
        if (c->nwatch >= c->wcap) {
            int nc = c->wcap == 0 ? 4 : c->wcap * 2;
            CPLUS_NULLABLE WatchRec *nw = (CPLUS_NULLABLE WatchRec *)realloc(c->watches, sizeof(WatchRec) * (size_t)nc);
            if (!nw) break;
            c->watches = nw;
            c->wcap = nc;
        }
        WatchRec *w = &c->watches[c->nwatch];
        w->db = c->db;
        w->key = (CPLUS_NULLABLE char *)malloc((size_t)argv[i]->len + 1u);
        if (!w->key) break;
        if (argv[i]->len > 0) memcpy(w->key, argv[i]->p, (size_t)argv[i]->len);
        w->key[argv[i]->len] = 0;
        w->klen = argv[i]->len;
        w->ver = key_version(c->db, argv[i]->p, argv[i]->len);
        w->flush = g_srv.flush_ver[c->db];
        c->nwatch++;
    }
    c->add_ok();
    return 0;
}

static int cmd_unwatch(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    (void)argv;
    c->watches_clear();
    c->add_ok();
    return 0;
}
/* ------------------------------------------------------------------ */
/* Connection commands                                                 */
/* ------------------------------------------------------------------ */

static int cmd_ping(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    if (argc > 2) {
        c->add_err("ERR wrong number of arguments for 'ping' command");
        return 0;
    }
    if (c->resp == 2 && c->sub_count() > 0) {
        c->add_array(2);
        c->add_bulk_cstr("pong");
        if (argc >= 2) c->add_bulk(argv[1]->p, argv[1]->len);
        else c->add_bulk("", 0);
        return 0;
    }
    if (argc >= 2) c->add_bulk(argv[1]->p, argv[1]->len);
    else c->add_simple("PONG");
    return 0;
}

static int cmd_echo(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    c->add_bulk(argv[1]->p, argv[1]->len);
    return 0;
}

static int cmd_quit(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    (void)argv;
    c->add_ok();
    return 1;
}

static int cmd_select(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    long long v = 0;
    if (!parse_ll(argv[1]->p, &v)) {
        c->add_err("ERR value is not an integer or out of range");
        return 0;
    }
    if (v < 0 || v >= g_srv.ndbs) {
        c->add_err("ERR DB index is out of range");
        return 0;
    }
    c->db = (int)v;
    c->add_ok();
    return 0;
}

static int auth_check(Client *c, CPLUS_NULLABLE const char *user, const char *pass) {
    if (g_srv.requirepass[0] == 0) {
        if (user && strcmp(user, "default") != 0) {
            c->add_err("WRONGPASS invalid username-password pair or user is disabled.");
            return 0;
        }
        c->add_err("ERR AUTH <password> called without any password configured for the default user. Are you sure your configuration is correct?");
        return 0;
    }
    if (user && strcmp(user, "default") != 0) {
        c->add_err("WRONGPASS invalid username-password pair or user is disabled.");
        return 0;
    }
    if (strcmp(pass, g_srv.requirepass) != 0) {
        c->add_err("WRONGPASS invalid username-password pair or user is disabled.");
        return 0;
    }
    c->authenticated = 1;
    c->add_ok();
    return 1;
}

static int cmd_auth(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    if (argc == 2) return auth_check(c, (CPLUS_NULLABLE const char *)0, argv[1]->p) ? 0 : 0;
    if (argc == 3) return auth_check(c, argv[1]->p, argv[2]->p) ? 0 : 0;
    c->add_err("ERR wrong number of arguments for 'auth' command");
    return 0;
}

static int cmd_hello(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    int ver = c->resp;
    if (argc >= 2) {
        long long v = 0;
        if (!parse_ll(argv[1]->p, &v) || (v != 2 && v != 3)) {
            c->add_err("NOPROTO unsupported protocol version");
            return 0;
        }
        ver = (int)v;
    }
    for (int i = 2; i < argc;) {
        if (str_eq_ci(argv[i], "AUTH") && i + 2 < argc) {
            if (g_srv.requirepass[0] != 0) {
                if (strcmp(argv[i + 1]->p, "default") != 0 || strcmp(argv[i + 2]->p, g_srv.requirepass) != 0) {
                    c->add_err("WRONGPASS invalid username-password pair or user is disabled.");
                    return 0;
                }
                c->authenticated = 1;
            }
            i += 3;
        } else if (str_eq_ci(argv[i], "SETNAME") && i + 1 < argc) {
            snprintf(c->name, sizeof(c->name), "%.120s", argv[i + 1]->p);
            i += 2;
        } else {
            c->add_err("ERR Syntax error in HELLO option '%s'", argv[i]->p);
            return 0;
        }
    }
    if (!c->authenticated) {
        c->add_err("NOAUTH HELLO must be called with the client already authenticated, otherwise the HELLO <proto> AUTH <user> <pass> option can be used to authenticate the client and select the RESP protocol version at the same time");
        return 0;
    }
    c->resp = ver;
    c->add_map(7);
    c->add_bulk_cstr("server");
    c->add_bulk_cstr("credis");
    c->add_bulk_cstr("version");
    c->add_bulk_cstr(CREDIS_REDIS_COMPAT);
    c->add_bulk_cstr("proto");
    c->add_long(ver);
    c->add_bulk_cstr("id");
    c->add_long(c->id);
    c->add_bulk_cstr("mode");
    c->add_bulk_cstr("standalone");
    c->add_bulk_cstr("role");
    c->add_bulk_cstr("master");
    c->add_bulk_cstr("modules");
    c->add_array(0);
    return 0;
}

static void client_info_line(Client *c, Client *t, Buf *b) {
    char addr[64];
    snprintf(addr, sizeof(addr), "127.0.0.1:0");
    (void)c;
    long long age = (now_ms() - g_srv.start_ms) / 1000LL;
    b->addf("id=%d addr=%s laddr=127.0.0.1:%d fd=%d name=%s age=%lld idle=0 flags=%s db=%d sub=%d psub=%d ssub=0 multi=%s cmd=NULL resp=%d lib-name= lib-ver=\n", t->id, addr, g_srv.port_actual, t->fd, t->name[0] ? t->name : "", age, t->is_monitor ? "O" : "N", t->db, t->subs ? t->subs->used : 0, t->npats, t->in_multi ? "-1" : "-1", t->resp);
}

static int cmd_client(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    if (argc < 2) {
        c->add_err("ERR wrong number of arguments for 'client' command");
        return 0;
    }
    if (str_eq_ci(argv[1], "ID")) {
        c->add_long(c->id);
        return 0;
    }
    if (str_eq_ci(argv[1], "SETNAME") && argc == 3) {
        for (int i = 0; i < argv[2]->len; i++) {
            char ch = argv[2]->p[i];
            if (ch == ' ' || ch == '\n' || ch == '\r' || ch == '\t') {
                c->add_err("ERR Client names cannot contain spaces, newlines or special characters.");
                return 0;
            }
        }
        snprintf(c->name, sizeof(c->name), "%.120s", argv[2]->p);
        c->add_ok();
        return 0;
    }
    if (str_eq_ci(argv[1], "GETNAME")) {
        if (c->name[0] == 0) c->add_null();
        else c->add_bulk_cstr(c->name);
        return 0;
    }
    if (str_eq_ci(argv[1], "SETINFO") && argc >= 4) {
        c->add_ok();
        return 0;
    }
    if (str_eq_ci(argv[1], "INFO")) {
        Buf b;
        client_info_line(c, c, &b);
        c->add_bulk(b.p ? b.p : "", (int)b.len);
        b.drop();
        return 0;
    }
    if (str_eq_ci(argv[1], "LIST")) {
        Buf b;
        for (int i = 0; i < g_clients.count(); i++) {
            if (g_clients.at(i)) client_info_line(c, g_clients.at(i), &b);
        }
        c->add_bulk(b.p ? b.p : "", (int)b.len);
        b.drop();
        return 0;
    }
    if (str_eq_ci(argv[1], "NO-EVICT") || str_eq_ci(argv[1], "NO-TOUCH")) {
        c->add_ok();
        return 0;
    }
    c->add_err("ERR Unknown subcommand or wrong number of arguments for '%s'. Try CLIENT HELP.", argv[1]->p);
    return 0;
}

static int cmd_command(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    int count = cmd_table_count();
    if (argc >= 2 && str_eq_ci(argv[1], "COUNT")) {
        c->add_long(count);
        return 0;
    }
    if (argc >= 2 && str_eq_ci(argv[1], "DOCS")) {
        c->add_map(0);
        return 0;
    }
    if (argc >= 2 && str_eq_ci(argv[1], "INFO")) {
        if (argc == 2) {
            c->add_array(count);
            for (int i = 0; i < count; i++) {
                CPLUS_NULLABLE const Cmd *cm = cmd_at(i);
                if (!cm) continue;
                c->add_array(6);
                c->add_bulk_cstr(cm->name);
                c->add_long(cm->arity);
                c->add_array(0);
                c->add_long(0);
                c->add_long(0);
                c->add_long(0);
            }
            return 0;
        }
        c->add_array(argc - 2);
        for (int i = 2; i < argc; i++) {
            CPLUS_NULLABLE const Cmd *cm = cmd_lookup(argv[i]->p, argv[i]->len);
            if (!cm) {
                c->add_null_array();
                continue;
            }
            c->add_array(6);
            c->add_bulk_cstr(cm->name);
            c->add_long(cm->arity);
            c->add_array(0);
            c->add_long(0);
            c->add_long(0);
            c->add_long(0);
        }
        return 0;
    }
    if (argc >= 2) {
        c->add_err("ERR Unknown subcommand or wrong number of arguments for '%s'. Try COMMAND HELP.", argv[1]->p);
        return 0;
    }
    c->add_array(count);
    for (int i = 0; i < count; i++) {
        CPLUS_NULLABLE const Cmd *cm = cmd_at(i);
        if (!cm) continue;
        c->add_array(6);
        c->add_bulk_cstr(cm->name);
        c->add_long(cm->arity);
        int nflags = 0;
        if (cm->flags & CMD_WRITE) nflags++;
        if (cm->flags & CMD_ADMIN) nflags++;
        c->add_array(nflags);
        if (cm->flags & CMD_WRITE) c->add_simple("write");
        if (cm->flags & CMD_ADMIN) c->add_simple("admin");
        c->add_long(0);
        c->add_long(0);
        c->add_long(0);
    }
    return 0;
}

static int cmd_config(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    if (argc < 2) {
        c->add_err("ERR wrong number of arguments for 'config' command");
        return 0;
    }
    if (str_eq_ci(argv[1], "GET")) {
        if (argc < 3) {
            c->add_err("ERR wrong number of arguments for 'config|get' command");
            return 0;
        }
        char numbuf[8][32];
        CPLUS_NULLABLE const char *kvs[14];
        CPLUS_NULLABLE const char *vvs[14];
        kvs[0] = "dir"; vvs[0] = g_srv.dir;
        kvs[1] = "dbfilename"; vvs[1] = g_srv.dbfilename;
        kvs[2] = "appendonly"; vvs[2] = g_srv.appendonly ? "yes" : "no";
        kvs[3] = "appendfsync"; vvs[3] = g_srv.appendfsync == 0 ? "always" : (g_srv.appendfsync == 1 ? "everysec" : "no");
        kvs[4] = "requirepass"; vvs[4] = g_srv.requirepass;
        kvs[5] = "bind"; vvs[5] = g_srv.bind_addr;
        snprintf(numbuf[0], 32, "%d", g_srv.port_actual);
        kvs[6] = "port"; vvs[6] = numbuf[0];
        snprintf(numbuf[1], 32, "%d", g_srv.ndbs);
        kvs[7] = "databases"; vvs[7] = numbuf[1];
        kvs[8] = "save"; vvs[8] = "3600 1 300 100 60 10000";
        kvs[9] = "maxmemory"; vvs[9] = "0";
        kvs[10] = "maxmemory-policy"; vvs[10] = "noeviction";
        kvs[11] = "timeout"; vvs[11] = "0";
        kvs[12] = "proto-max-bulk-len"; vvs[12] = "536870912";
        kvs[13] = "tcp-keepalive"; vvs[13] = "0";
        int total = 14;
        int matched = 0;
        int take[14];
        memset(take, 0, sizeof(take));
        for (int i = 0; i < total; i++) {
            for (int a = 2; a < argc; a++) {
                if (glob_match_len(argv[a]->p, argv[a]->len, kvs[i], (int)strlen(kvs[i]))) {
                    take[i] = 1;
                    matched++;
                    break;
                }
            }
        }
        c->add_map(matched);
        for (int i = 0; i < total; i++) {
            if (!take[i]) continue;
            c->add_bulk_cstr(kvs[i]);
            c->add_bulk_cstr(vvs[i]);
        }
        return 0;
    }
    if (str_eq_ci(argv[1], "SET")) {
        if (argc < 4 || (argc - 2) % 2 != 0) {
            c->add_err("ERR wrong number of arguments for 'config|set' command");
            return 0;
        }
        for (int i = 2; i < argc; i += 2) {
            const char *k = argv[i]->p;
            const char *v = argv[i + 1]->p;
            if (strcasecmp(k, "dir") == 0) {
                struct stat st;
                if (stat(v, &st) != 0 || !S_ISDIR(st.st_mode)) {
                    c->add_err("ERR Changing directory: No such file or directory");
                    return 0;
                }
                snprintf(g_srv.dir, sizeof(g_srv.dir), "%s", v);
            } else if (strcasecmp(k, "appendonly") == 0) {
                int want = strcasecmp(v, "yes") == 0;
                if (want && !g_srv.appendonly) {
                    g_srv.appendonly = 1;
                    g_srv.aof_rewrite();
                } else if (!want && g_srv.appendonly) {
                    g_srv.appendonly = 0;
                    if (g_srv.aof_fd >= 0) {
                        fsync(g_srv.aof_fd);
                        close(g_srv.aof_fd);
                        g_srv.aof_fd = -1;
                    }
                }
            } else if (strcasecmp(k, "appendfsync") == 0) {
                if (strcasecmp(v, "always") == 0) g_srv.appendfsync = 0;
                else if (strcasecmp(v, "everysec") == 0) g_srv.appendfsync = 1;
                else if (strcasecmp(v, "no") == 0) g_srv.appendfsync = 2;
                else {
                    c->add_err("ERR CONFIG SET failed - argument must be 'always', 'everysec' or 'no'");
                    return 0;
                }
            } else if (strcasecmp(k, "requirepass") == 0) {
                snprintf(g_srv.requirepass, sizeof(g_srv.requirepass), "%s", v);
            } else if (strcasecmp(k, "save") == 0 || strcasecmp(k, "maxmemory") == 0 || strcasecmp(k, "maxmemory-policy") == 0) {
                /* accepted and remembered as no-ops in this build */
            } else {
                c->add_err("ERR Unsupported CONFIG parameter: %s", k);
                return 0;
            }
        }
        c->add_ok();
        return 0;
    }
    c->add_err("ERR Unknown CONFIG subcommand or wrong number of arguments for '%s'", argv[1]->p);
    return 0;
}

/* ------------------------------------------------------------------ */
/* INFO                                                                */
/* ------------------------------------------------------------------ */

static double proc_cpu_seconds(int which) {
    struct rusage ru;
    if (getrusage(RUSAGE_SELF, &ru) != 0) return 0.0;
    if (which == 0) return (double)ru.ru_utime.tv_sec + (double)ru.ru_utime.tv_usec / 1e6;
    return (double)ru.ru_stime.tv_sec + (double)ru.ru_stime.tv_usec / 1e6;
}

static long long proc_rss_bytes(void) {
    struct rusage ru;
    if (getrusage(RUSAGE_SELF, &ru) != 0) return 0;
#ifdef __APPLE__
    return (long long)ru.ru_maxrss;
#else
    return (long long)ru.ru_maxrss * 1024LL;
#endif
}

static int info_section_wanted(const char *want, const char *name) {
    if (!want || strcasecmp(want, "all") == 0 || strcasecmp(want, "everything") == 0) return 1;
    if (strcasecmp(want, "default") == 0) {
        return strcmp(name, "commandstats") != 0;
    }
    return strcasecmp(want, name) == 0;
}

static int cmd_info(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    CPLUS_NULLABLE const char *want = argc >= 2 ? argv[1]->p : (CPLUS_NULLABLE const char *)0;
    Buf b;
    long long uptime = (now_ms() - g_srv.start_ms) / 1000LL;
    if (info_section_wanted(want, "server")) {
        b.addf("# Server\r\ncredis_version:%s\r\nredis_version:%s\r\nredis_mode:standalone\r\nos:%s %s\r\narch_bits:64\r\nmultiplexing_api:poll\r\nprocess_id:%d\r\nprocess_supervised:no\r\ntcp_port:%d\r\nuptime_in_seconds:%lld\r\nuptime_in_days:%lld\r\nexecutable:credis\r\nconfig_file:\r\nio_threads_active:0\r\n\r\n", CREDIS_VERSION, CREDIS_REDIS_COMPAT, "Darwin", "arm64", (int)getpid(), g_srv.port_actual, uptime, uptime / 86400LL);
    }
    if (info_section_wanted(want, "clients")) {
        b.addf("# Clients\r\nconnected_clients:%d\r\nblocked_clients:0\r\ntracking_clients:0\r\nmaxclients:10000\r\n\r\n", g_clients.count());
    }
    if (info_section_wanted(want, "memory")) {
        long long rss = proc_rss_bytes();
        b.addf("# Memory\r\nused_memory:%lld\r\nused_memory_human:%.2fM\r\nused_memory_rss:%lld\r\nused_memory_peak:%lld\r\nused_memory_lua:0\r\nmaxmemory:%lld\r\nmaxmemory_policy:noeviction\r\nmem_fragmentation_ratio:1.00\r\nmem_allocator:libc\r\n\r\n", rss, (double)rss / 1048576.0, rss, rss, g_srv.maxmemory);
    }
    if (info_section_wanted(want, "persistence")) {
        b.addf("# Persistence\r\nloading:0\r\nrdb_changes_since_last_save:%llu\r\nrdb_bgsave_in_progress:0\r\nrdb_last_save_time:%lld\r\nrdb_last_bgsave_status:ok\r\nrdb_last_bgsave_time_sec:0\r\nrdb_current_bgsave_time_sec:-1\r\naof_enabled:%d\r\naof_rewrite_in_progress:%d\r\naof_last_rewrite_time_sec:0\r\naof_last_bgrewrite_status:ok\r\naof_last_write_status:ok\r\naof_current_size:%llu\r\naof_base_size:%llu\r\n\r\n", (unsigned long long)(g_srv.dirty_changes % 1000000ULL), g_srv.last_save_time, g_srv.appendonly, g_srv.aof_rewriting, g_srv.aof_size, g_srv.aof_size);
    }
    if (info_section_wanted(want, "stats")) {
        long long elapsed = uptime > 0 ? uptime : 1;
        int psub_ch = 0, psub_pat = 0;
        Dict *seen = dict_new();
        for (int ci = 0; ci < g_clients.count(); ci++) {
            Client *t = g_clients.at(ci);
            if (!t) continue;
            psub_pat += t->npats;
            if (t->subs) {
                for (int bb = 0; bb < t->subs->nbuckets; bb++) {
                    CPLUS_NULLABLE DNode *dn = t->subs->buckets[bb];
                    while (dn) {
                        seen->put(dn->key, dn->klen, (void *)0);
                        dn = dn->next;
                    }
                }
            }
        }
        psub_ch = seen->used;
        g_dict_free_plain(seen);
        b.addf("# Stats\r\ntotal_connections_received:%llu\r\ntotal_commands_processed:%llu\r\ninstantaneous_ops_per_sec:%llu\r\ntotal_net_input_bytes:%llu\r\ntotal_net_output_bytes:%llu\r\nrejected_connections:0\r\nexpired_keys:%llu\r\nevicted_keys:0\r\nkeyspace_hits:%llu\r\nkeyspace_misses:%llu\r\npubsub_channels:%d\r\npubsub_patterns:%d\r\n\r\n", g_srv.total_conns, g_srv.total_cmds, g_srv.total_cmds / (unsigned long long)elapsed, g_srv.total_reads, g_srv.total_writes, g_srv.expired_keys, g_srv.keyspace_hits, g_srv.keyspace_misses, psub_ch, psub_pat);
    }
    if (info_section_wanted(want, "replication")) {
        b.addf("# Replication\r\nrole:master\r\nconnected_slaves:0\r\nmaster_failover_state:no-failover\r\nmaster_replid:%s\r\nmaster_replid2:0000000000000000000000000000000000000000\r\nmaster_repl_offset:0\r\nsecond_repl_offset:-1\r\nrepl_backlog_active:0\r\n\r\n", "0000000000000000000000000000000000000000");
    }
    if (info_section_wanted(want, "cpu")) {
        b.addf("# CPU\r\nused_cpu_sys:%.6f\r\nused_cpu_user:%.6f\r\nused_cpu_sys_children:0.000000\r\nused_cpu_user_children:0.000000\r\n\r\n", proc_cpu_seconds(1), proc_cpu_seconds(0));
    }
    if (info_section_wanted(want, "commandstats")) {
        b.adds("# Commandstats\r\n");
        int ncmds = cmd_table_count();
        for (int i = 0; i < ncmds && i < MAX_CMDS; i++) {
            CPLUS_NULLABLE const Cmd *cm = cmd_at(i);
            if (!cm) continue;
            unsigned long long calls = g_srv.cmd_calls[i];
            if (calls == 0) continue;
            unsigned long long usec = g_srv.cmd_usec[i];
            double per = calls > 0 ? (double)usec / (double)calls : 0.0;
            b.addf("cmdstat_%s:calls=%llu,usec=%llu,usec_per_call=%.2f,rejected_calls=0,failed_calls=0\r\n", cm->name, calls, usec, per);
        }
        b.adds("\r\n");
    }
    if (info_section_wanted(want, "keyspace")) {
        b.adds("# Keyspace\r\n");
        for (int i = 0; i < g_srv.ndbs; i++) {
            Db *slot9 = g_srv.db_at(i);
            if (slot9->used > 0) {
                Db *slot10 = g_srv.db_at(i);
                b.addf("db%d:keys=%d,expires=%d,avg_ttl=0\r\n", i, slot10->used, slot10->expires);
            }
        }
        b.adds("\r\n");
    }
    c->add_bulk(b.p ? b.p : "", (int)b.len);
    b.drop();
    return 0;
}

/* ------------------------------------------------------------------ */
/* Server control                                                      */
/* ------------------------------------------------------------------ */

static int cmd_dbsize(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    Db *kdb = cur_db(c);
    (void)argc;
    (void)argv;
    c->add_long(kdb->used);
    return 0;
}

static int flush_generic(Client *c, int all) {
    int from = all ? 0 : c->db;
    int to = all ? g_srv.ndbs : c->db + 1;
    for (int i = from; i < to; i++) {
        Db *slot11 = g_srv.db_at(i);
        slot11->drop();
        Db *slot12 = g_srv.db_at(i);
        slot12->init();
        g_srv.flush_ver[i]++;
    }
    c->add_ok();
    return 0;
}

static int cmd_flushdb(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    (void)argv;
    return flush_generic(c, 0);
}

static int cmd_flushall(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    (void)argv;
    return flush_generic(c, 1);
}

static int cmd_time(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    (void)argv;
    struct timeval tv;
    gettimeofday(&tv, (struct timezone *)0);
    char s1[32], s2[32];
    int n1 = snprintf(s1, sizeof(s1), "%lld", (long long)tv.tv_sec);
    int n2 = snprintf(s2, sizeof(s2), "%ld", (long)tv.tv_usec);
    c->add_array(2);
    c->add_bulk(s1, n1);
    c->add_bulk(s2, n2);
    return 0;
}

static int cmd_save(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    (void)argv;
    if (g_srv.persist_save_rdb("SAVE") != 0) c->add_err("ERR snapshot failed");
    else c->add_ok();
    return 0;
}

static int cmd_bgsave(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    (void)argv;
    if (g_srv.persist_save_rdb("BGSAVE") != 0) c->add_err("ERR snapshot failed");
    else c->add_simple("Background saving started");
    return 0;
}

static int cmd_lastsave(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    (void)argv;
    c->add_long(g_srv.last_save_time);
    return 0;
}

static int cmd_bgrewriteaof(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    (void)argv;
    if (!g_srv.appendonly) {
        c->add_err("ERR appendonly is not enabled");
        return 0;
    }
    g_srv.aof_rewrite();
    c->add_simple("Background append only file rewriting started");
    return 0;
}

static int cmd_shutdown(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    int save = 1;
    for (int i = 1; i < argc; i++) {
        if (str_eq_ci(argv[i], "NOSAVE")) save = 0;
        else if (str_eq_ci(argv[i], "SAVE")) save = 1;
        else {
            c->add_err("ERR syntax error");
            return 0;
        }
    }
    if (save) g_srv.persist_save_rdb("SHUTDOWN");
    if (g_srv.aof_fd >= 0) fsync(g_srv.aof_fd);
    g_srv.running = 0;
    return 1;
}

static int cmd_reset(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    (void)argv;
    c->in_multi = 0;
    c->multi_dirty = 0;
    c->queue_clear();
    c->watches_clear();
    if (c->subs) {
        g_dict_free_plain(c->subs);
        c->subs = dict_new();
    }
    for (int i = 0; i < c->npats; i++) str_free(c->pats[i]);
    c->npats = 0;
    c->db = 0;
    c->resp = 2;
    c->name[0] = 0;
    c->is_monitor = 0;
    c->add_simple("RESET");
    return 0;
}

static int cmd_monitor(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    (void)argv;
    c->is_monitor = 1;
    c->add_ok();
    return 0;
}

static int cmd_memory(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    if (argc < 2) {
        c->add_err("ERR wrong number of arguments for 'memory' command");
        return 0;
    }
    if (str_eq_ci(argv[1], "USAGE") && argc >= 3) {
        CPLUS_NULLABLE KeyEntry *e = c->lookup_key(argv[2]);
        if (!e) {
            c->add_null();
            return 0;
        }
        long long sz = 64 + e->klen;
        if (e->type == OBJ_STRING) sz += e->o->s->len + 16;
        else if (e->type == OBJ_LIST) sz += (long long)e->o->l->len * 48;
        else if (e->type == OBJ_HASH) sz += (long long)e->o->h->used * 80;
        else if (e->type == OBJ_SET) sz += (long long)e->o->set->used * 64;
        else if (e->type == OBJ_ZSET) sz += (long long)e->o->z->d->used * 96;
        c->add_long(sz);
        return 0;
    }
    if (str_eq_ci(argv[1], "DOCTOR")) {
        c->add_bulk_cstr("Sam, I have no memory problems");
        return 0;
    }
    c->add_err("ERR Unknown subcommand or wrong number of arguments for '%s'", argv[1]->p);
    return 0;
}

static int cmd_debug(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    if (argc >= 2 && str_eq_ci(argv[1], "SLEEP") && argc >= 3) {
        double secs = 0;
        parse_double(argv[2]->p, &secs);
        if (secs > 0) usleep((useconds_t)(secs * 1e6));
        c->add_ok();
        return 0;
    }
    if (argc >= 2 && str_eq_ci(argv[1], "JMAP")) {
        c->add_ok();
        return 0;
    }
    c->add_err("ERR DEBUG subcommand not supported");
    return 0;
}

static int cmd_lolwut(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    (void)argv;
    c->add_bulk_cstr("credis 1.0.0 — C+ speaks RESP now. Verily.");
    return 0;
}
/* ------------------------------------------------------------------ */
/* AOF (append-only file)                                              */
/* ------------------------------------------------------------------ */

void Server::aof_append_raw(const char *data, size_t len) {
    if (this->aof_fd < 0) return;
    size_t off = 0;
    while (off < len) {
        ssize_t w = write(this->aof_fd, data + off, len - off);
        if (w <= 0) {
            if (errno == EINTR) continue;
            return;
        }
        off += (size_t)w;
    }
    this->aof_size += len;
    if (this->appendfsync == 0) fsync(this->aof_fd);
}

void Server::aof_maybe_sync(void) {
    if (this->aof_fd < 0) return;
    if (this->appendfsync == 1) {
        long long now = now_ms();
        if (now - this->aof_last_sync_ms >= 1000) {
            fsync(this->aof_fd);
            this->aof_last_sync_ms = now;
        }
    }
}

void Server::propagate_command(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)c;
    Buf b;
    b.addf("*%d\r\n", argc);
    for (int i = 0; i < argc; i++) {
        b.addf("$%d\r\n", argv[i]->len);
        b.add(argv[i]->p, (size_t)argv[i]->len);
        b.add("\r\n", 2u);
    }
    this->aof_append_raw(b.p ? b.p : "", b.len);
    b.drop();
}

int Server::aof_open_append(void) {
    char path[800];
    snprintf(path, sizeof(path), "%s/appendonly.aof", this->dir);
    int fd = open(path, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd < 0) return -1;
    this->aof_fd = fd;
    struct stat st;
    if (stat(path, &st) == 0) this->aof_size = (unsigned long long)st.st_size;
    return 0;
}

void Server::aof_emit_cmd(Buf *b, int argc, const char **parts, const int *lens) {
    b->addf("*%d\r\n", argc);
    for (int i = 0; i < argc; i++) {
        b->addf("$%d\r\n", lens[i]);
        b->add(parts[i], (size_t)lens[i]);
        b->add("\r\n", 2u);
    }
}

/* Rewrite the AOF as the minimal command stream for the current data set. */
void Server::aof_rewrite(void) {
    if (!this->appendonly) return;
    this->aof_rewriting = 1;
    char tmppath[800];
    char path[800];
    snprintf(path, sizeof(path), "%s/appendonly.aof", this->dir);
    snprintf(tmppath, sizeof(tmppath), "%s/appendonly.aof.tmp", this->dir);
    FILE *f = fopen(tmppath, "wb");
    if (!f) {
        this->aof_rewriting = 0;
        return;
    }
    Buf b;
    for (int dbi = 0; dbi < this->ndbs; dbi++) {
        Db *db = this->db_at(dbi);
        if (db->used == 0) continue;
        char sel[16];
        int sl = snprintf(sel, sizeof(sel), "%d", dbi);
        const char *sp[2] = {"SELECT", sel};
        int ssz[2] = {6, sl};
        this->aof_emit_cmd(&b, 2, sp, ssz);
        CPLUS_NULLABLE KeyEntry *e = db->head;
        while (e) {
            if (e->type == OBJ_STRING) {
                const char *sp2[3] = {"SET", e->key, e->o->s->p};
                int l2[3] = {3, e->klen, e->o->s->len};
                this->aof_emit_cmd(&b, 3, sp2, l2);
            } else if (e->type == OBJ_LIST) {
                int n = e->o->l->len;
                if (n > 0) {
                    CPLUS_NULLABLE const char **pp = (CPLUS_NULLABLE const char **)malloc(sizeof(char *) * (size_t)(n + 2));
                    CPLUS_NULLABLE int *ll = (CPLUS_NULLABLE int *)malloc(sizeof(int) * (size_t)(n + 2));
                    if (pp && ll) {
                        pp[0] = "RPUSH";
                        ll[0] = 5;
                        pp[1] = e->key;
                        ll[1] = e->klen;
                        for (int i = 0; i < n; i++) {
                            CPLUS_NULLABLE Str *sv = e->o->l->at(i);
                            pp[i + 2] = sv ? sv->p : "";
                            ll[i + 2] = sv ? sv->len : 0;
                        }
                        this->aof_emit_cmd(&b, n + 2, pp, ll);
                    }
                    if (pp) free(pp);
                    if (ll) free(ll);
                }
            } else if (e->type == OBJ_HASH) {
                Dict *h = e->o->h;
                int n = h->used;
                if (n > 0) {
                    CPLUS_NULLABLE const char **pp = (CPLUS_NULLABLE const char **)malloc(sizeof(char *) * (size_t)(n * 2 + 2));
                    CPLUS_NULLABLE int *ll = (CPLUS_NULLABLE int *)malloc(sizeof(int) * (size_t)(n * 2 + 2));
                    if (pp && ll) {
                        pp[0] = "HSET";
                        ll[0] = 4;
                        pp[1] = e->key;
                        ll[1] = e->klen;
                        int k = 2;
                        for (int i = 0; i < h->nbuckets; i++) {
                            CPLUS_NULLABLE DNode *dn = h->buckets[i];
                            while (dn) {
                                CPLUS_NULLABLE Str *sv = (CPLUS_NULLABLE Str *)dn->val;
                                pp[k] = dn->key;
                                ll[k] = dn->klen;
                                pp[k + 1] = sv ? sv->p : "";
                                ll[k + 1] = sv ? sv->len : 0;
                                k += 2;
                                dn = dn->next;
                            }
                        }
                        this->aof_emit_cmd(&b, k, pp, ll);
                    }
                    if (pp) free(pp);
                    if (ll) free(ll);
                }
            } else if (e->type == OBJ_SET) {
                Dict *set = e->o->set;
                int n = set->used;
                if (n > 0) {
                    CPLUS_NULLABLE const char **pp = (CPLUS_NULLABLE const char **)malloc(sizeof(char *) * (size_t)(n + 2));
                    CPLUS_NULLABLE int *ll = (CPLUS_NULLABLE int *)malloc(sizeof(int) * (size_t)(n + 2));
                    if (pp && ll) {
                        pp[0] = "SADD";
                        ll[0] = 4;
                        pp[1] = e->key;
                        ll[1] = e->klen;
                        int k = 2;
                        for (int i = 0; i < set->nbuckets; i++) {
                            CPLUS_NULLABLE DNode *dn = set->buckets[i];
                            while (dn) {
                                pp[k] = dn->key;
                                ll[k] = dn->klen;
                                k++;
                                dn = dn->next;
                            }
                        }
                        this->aof_emit_cmd(&b, k, pp, ll);
                    }
                    if (pp) free(pp);
                    if (ll) free(ll);
                }
            } else if (e->type == OBJ_ZSET) {
                Zset *z = e->o->z;
                int n = z->d->used;
                if (n > 0) {
                    CPLUS_NULLABLE const char **pp = (CPLUS_NULLABLE const char **)malloc(sizeof(char *) * (size_t)(n * 2 + 2));
                    CPLUS_NULLABLE int *ll = (CPLUS_NULLABLE int *)malloc(sizeof(int) * (size_t)(n * 2 + 2));
                    CPLUS_NULLABLE char **scores = (CPLUS_NULLABLE char **)malloc(sizeof(char *) * (size_t)n);
                    if (pp && ll && scores) {
                        pp[0] = "ZADD";
                        ll[0] = 4;
                        pp[1] = e->key;
                        ll[1] = e->klen;
                        int k = 2;
                        int si = 0;
                        for (int i = 0; i < z->d->nbuckets; i++) {
                            CPLUS_NULLABLE DNode *dn = z->d->buckets[i];
                            while (dn) {
                                CPLUS_NULLABLE ZNode *zn = (CPLUS_NULLABLE ZNode *)dn->val;
                                char *sc = (CPLUS_NULLABLE char *)malloc(64);
                                if (sc) {
                                    fmt_double(sc, 64, zn ? zn->score : 0.0);
                                    scores[si++] = sc;
                                    pp[k] = sc;
                                    ll[k] = (int)strlen(sc);
                                    pp[k + 1] = dn->key;
                                    ll[k + 1] = dn->klen;
                                    k += 2;
                                }
                                dn = dn->next;
                            }
                        }
                        this->aof_emit_cmd(&b, k, pp, ll);
                        for (int i = 0; i < si; i++) free(scores[i]);
                    }
                    if (pp) free(pp);
                    if (ll) free(ll);
                    if (scores) free(scores);
                }
            }
            if (e->expire_at != 0) {
                char ms[32];
                int ml = snprintf(ms, sizeof(ms), "%lld", e->expire_at);
                const char *ep[3] = {"PEXPIREAT", e->key, ms};
                int el[3] = {9, e->klen, ml};
                this->aof_emit_cmd(&b, 3, ep, el);
            }
            e = e->lnext;
        }
    }
    if (b.len > 0) fwrite(b.p, 1, b.len, f);
    fflush(f);
    fsync(fileno(f));
    fclose(f);
    rename(tmppath, path);
    if (this->aof_fd >= 0) close(this->aof_fd);
    this->aof_open_append();
    this->last_aof_rewrite_ms = now_ms();
    this->aof_rewriting = 0;
    b.drop();
}

int Server::aof_replay(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    CPLUS_NULLABLE char *buf = (CPLUS_NULLABLE char *)0;
    size_t got = 0;
    if (sz > 0) {
        buf = (CPLUS_NULLABLE char *)malloc((size_t)sz + 1u);
        if (buf) got = fread(buf, 1, (size_t)sz, f);
    }
    fclose(f);
    if (sz <= 0) {
        if (buf) g_obj_release(buf);
        return 0;
    }
    if (buf == (CPLUS_NULLABLE char *)0) {
        return -1;
    }
    if (got == 0) {
        g_obj_release(buf);
        return -1;
    }
    buf[got] = 0;
    Client *tmp = client_new(-1);
    if (!tmp) {
        g_obj_release(buf);
        return -1;
    }
    tmp->authenticated = 1;
    size_t pos = 0;
    size_t last_good = 0;
    int ncmd = 0;
    while (pos < got) {
        while (pos < got && (buf[pos] == '\r' || buf[pos] == '\n')) pos++;
        if (pos >= got) break;
        int argc = 0;
        CPLUS_NULLABLE Str **argv = (CPLUS_NULLABLE Str **)0;
        size_t consumed = 0;
        int st = parse_command(buf + pos, got - pos, &consumed, &argc, &argv);
        if (st != 1 || argc <= 0) break;
        pos += consumed;
        last_good = pos;
        CPLUS_NULLABLE const Cmd *cmd = cmd_lookup(argv[0]->p, argv[0]->len);
        if (cmd) {
            tmp->loading = 1;
            tmp->outbuf.len = 0;
            run_command(tmp, cmd, argc, argv);
            ncmd++;
        }
        for (int i = 0; i < argc; i++) str_free(argv[i]);
        free(argv);
    }
    client_free(tmp);
    g_obj_release(buf);
    if (last_good < got) truncate(path, (off_t)last_good);
    return ncmd;
}

/* ------------------------------------------------------------------ */
/* Snapshot (RDB-like binary file)                                     */
/* ------------------------------------------------------------------ */

#define SNAP_MAGIC "CRDB"
#define SNAP_VERSION 1u




int Server::persist_save_rdb(const char *why) {
    Buf b;
    b.add(SNAP_MAGIC, 4u);
    b.wr_u32(SNAP_VERSION);
    b.wr_u64((uint64_t)now_ms());
    b.wr_u32((uint32_t)this->ndbs);
    for (int dbi = 0; dbi < this->ndbs; dbi++) {
        Db *db = this->db_at(dbi);
        b.wr_u32((uint32_t)dbi);
        b.wr_u64((uint64_t)db->used);
        CPLUS_NULLABLE KeyEntry *e = db->head;
        while (e) {
            b.wr_u8((unsigned char)e->type);
            b.wr_u64((uint64_t)e->expire_at);
            b.wr_str(e->key, e->klen);
            if (e->type == OBJ_STRING) {
                b.wr_str(e->o->s->p, e->o->s->len);
            } else if (e->type == OBJ_LIST) {
                b.wr_u32((uint32_t)e->o->l->len);
                for (int i = 0; i < e->o->l->len; i++) {
                    CPLUS_NULLABLE Str *s = e->o->l->at(i);
                    b.wr_str(s ? s->p : "", s ? s->len : 0);
                }
            } else if (e->type == OBJ_HASH) {
                Dict *h = e->o->h;
                b.wr_u32((uint32_t)h->used);
                for (int i = 0; i < h->nbuckets; i++) {
                    CPLUS_NULLABLE DNode *dn = h->buckets[i];
                    while (dn) {
                        CPLUS_NULLABLE Str *v = (CPLUS_NULLABLE Str *)dn->val;
                        b.wr_str(dn->key, dn->klen);
                        b.wr_str(v ? v->p : "", v ? v->len : 0);
                        dn = dn->next;
                    }
                }
            } else if (e->type == OBJ_SET) {
                Dict *s = e->o->set;
                b.wr_u32((uint32_t)s->used);
                for (int i = 0; i < s->nbuckets; i++) {
                    CPLUS_NULLABLE DNode *dn = s->buckets[i];
                    while (dn) {
                        b.wr_str(dn->key, dn->klen);
                        dn = dn->next;
                    }
                }
            } else if (e->type == OBJ_ZSET) {
                Zset *z = e->o->z;
                b.wr_u32((uint32_t)z->d->used);
                for (int i = 0; i < z->d->nbuckets; i++) {
                    CPLUS_NULLABLE DNode *dn = z->d->buckets[i];
                    while (dn) {
                        CPLUS_NULLABLE ZNode *zn = (CPLUS_NULLABLE ZNode *)dn->val;
                        b.wr_str(dn->key, dn->klen);
                        b.wr_dbl(zn ? zn->score : 0.0);
                        dn = dn->next;
                    }
                }
            }
            e = e->lnext;
        }
    }
    uint32_t crc = crc32_update(0u, (const unsigned char *)b.p, b.len);
    b.wr_u32(crc);
    char tmppath[800];
    char path[800];
    snprintf(path, sizeof(path), "%s/%s", this->dir, this->dbfilename);
    snprintf(tmppath, sizeof(tmppath), "%s/%s.tmp", this->dir, this->dbfilename);
    FILE *f = fopen(tmppath, "wb");
    if (!f) {
        b.drop();
        return -1;
    }
    size_t w = fwrite(b.p, 1, b.len, f);
    fflush(f);
    fsync(fileno(f));
    fclose(f);
    int rc = 0;
    if (w != b.len || rename(tmppath, path) != 0) rc = -1;
    b.drop();
    this->last_save_time = now_sec();
    this->last_bgsave_ms = now_ms();
    this->dirty_changes = 0;
    (void)why;
    return rc;
}

class Rd {
    const unsigned char *p;
    size_t len;
    size_t pos;
    int err;

    Rd(void) {
        this->p = (const unsigned char *)0;
        this->len = 0;
        this->pos = 0;
        this->err = 0;
    }

    unsigned char u8(void) {
        const unsigned char *pp = this->p;
        if (this->pos + 1u > this->len) {
            this->err = 1;
            return 0;
        }
        unsigned char v = pp[this->pos];
        this->pos += 1u;
        return v;
    }

    uint32_t u32(void) {
        const unsigned char *pp = this->p;
        uint32_t v = 0;
        if (this->pos + 4u > this->len) {
            this->err = 1;
            return 0;
        }
        memcpy(&v, pp + this->pos, 4u);
        this->pos += 4u;
        return v;
    }

    uint64_t u64(void) {
        const unsigned char *pp = this->p;
        uint64_t v = 0;
        if (this->pos + 8u > this->len) {
            this->err = 1;
            return 0;
        }
        memcpy(&v, pp + this->pos, 8u);
        this->pos += 8u;
        return v;
    }

    double dbl(void) {
        const unsigned char *pp = this->p;
        double v = 0;
        if (this->pos + 8u > this->len) {
            this->err = 1;
            return 0;
        }
        memcpy(&v, pp + this->pos, 8u);
        this->pos += 8u;
        return v;
    }

    CPLUS_NULLABLE Str *str(void) {
        const unsigned char *pp = this->p;
        uint32_t n = this->u32();
        if (this->err || this->pos + n > this->len) {
            this->err = 1;
            return (CPLUS_NULLABLE Str *)0;
        }
        CPLUS_NULLABLE Str *s = str_new((const char *)(pp + this->pos), (int)n);
        this->pos += n;
        return s;
    }
};






int Server::persist_load_rdb(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    CPLUS_NULLABLE unsigned char *buf = (CPLUS_NULLABLE unsigned char *)0;
    size_t got = 0;
    if (sz >= 24) {
        buf = (CPLUS_NULLABLE unsigned char *)malloc((size_t)sz);
        if (buf) got = fread(buf, 1, (size_t)sz, f);
    }
    fclose(f);
    if (sz < 24) {
        if (buf) g_obj_release(buf);
        return -1;
    }
    if (buf == (CPLUS_NULLABLE unsigned char *)0) {
        return -1;
    }
    if (got != (size_t)sz) {
        g_obj_release(buf);
        return -1;
    }
    if (memcmp(buf, SNAP_MAGIC, 4u) != 0) {
        g_obj_release(buf);
        return -1;
    }
    uint32_t crc_stored = 0;
    memcpy(&crc_stored, buf + got - 4u, 4u);
    uint32_t crc_calc = crc32_update(0u, buf, got - 4u);
    if (crc_stored != crc_calc) {
        g_obj_release(buf);
        return -2;
    }
    Rd rdr;
    rdr.p = buf;
    rdr.len = got - 4u;
    rdr.pos = 4u;
    rdr.err = 0;
    uint32_t ver = rdr.u32();
    (void)rdr.u64();
    uint32_t ndbs = rdr.u32();
    if (ver != SNAP_VERSION) {
        g_obj_release(buf);
        return -3;
    }
    for (uint32_t d = 0; d < ndbs && !rdr.err; d++) {
        uint32_t dbi = rdr.u32();
        uint64_t cnt = rdr.u64();
        if (dbi >= (uint32_t)this->ndbs) {
            rdr.err = 1;
            break;
        }
        Db *db = this->db_at(dbi);
        for (uint64_t k = 0; k < cnt && !rdr.err; k++) {
            int type = (int)rdr.u8();
            long long exp = (long long)rdr.u64();
            CPLUS_NULLABLE Str *key = rdr.str();
            if (rdr.err || !key) {
                g_str_free(key);
                break;
            }
            CPLUS_NULLABLE Obj *o = obj_new(type);
            int wt = 0;
            CPLUS_NULLABLE KeyEntry *e = db->add((int)dbi, key->p, key->len, type, o, &wt);
            if (e && exp != 0) db->set_expire(e, exp);
            if (type == OBJ_STRING) {
                CPLUS_NULLABLE Str *v = rdr.str();
                if (v && o) {
                    o->s = v;
                } else g_str_free(v);
            } else if (type == OBJ_LIST) {
                uint32_t n = rdr.u32();
                if (o) o->l = list_new();
                for (uint32_t i = 0; i < n && !rdr.err; i++) {
                    CPLUS_NULLABLE Str *v = rdr.str();
                    if (v && o && o->l) o->l->push_tail(v);
                    else g_str_free(v);
                }
            } else if (type == OBJ_HASH) {
                uint32_t n = rdr.u32();
                if (o) o->h = dict_new();
                for (uint32_t i = 0; i < n && !rdr.err; i++) {
                    CPLUS_NULLABLE Str *fld = rdr.str();
                    CPLUS_NULLABLE Str *v = rdr.str();
                    if (fld && v && o && o->h) o->h->put(fld->p, fld->len, (void *)v);
                    else g_str_free(v);
                    g_str_free(fld);
                }
            } else if (type == OBJ_SET) {
                uint32_t n = rdr.u32();
                if (o) o->set = dict_new();
                for (uint32_t i = 0; i < n && !rdr.err; i++) {
                    CPLUS_NULLABLE Str *m = rdr.str();
                    if (m && o && o->set) o->set->put(m->p, m->len, (void *)0);
                    g_str_free(m);
                }
            } else if (type == OBJ_ZSET) {
                uint32_t n = rdr.u32();
                if (o) o->z = zset_new();
                for (uint32_t i = 0; i < n && !rdr.err; i++) {
                    CPLUS_NULLABLE Str *m = rdr.str();
                    double sc = rdr.dbl();
                    if (m && o && o->z) o->z->add(m->p, m->len, sc);
                    g_str_free(m);
                }
            }
            g_str_free(key);
        }
    }
    int err = rdr.err;
    g_obj_release(buf);
    return err ? -4 : 0;
}

/* Load snapshot and/or AOF at startup. Returns number of commands replayed. */
int Server::persist_load_all(void) {
    char aofpath[800];
    char rdbfile[800];
    snprintf(aofpath, sizeof(aofpath), "%s/appendonly.aof", this->dir);
    snprintf(rdbfile, sizeof(rdbfile), "%s/%s", this->dir, this->dbfilename);
    struct stat st;
    int replayed = 0;
    int has_aof = stat(aofpath, &st) == 0 && st.st_size > 0;
    int has_rdb = stat(rdbfile, &st) == 0 && st.st_size > 0;
    if (this->appendonly && has_aof) {
        replayed = this->aof_replay(aofpath);
        if (this->aof_open_append() != 0) fprintf(stderr, "credis: warning: cannot open %s for append\n", aofpath);
        return replayed < 0 ? 0 : replayed;
    }
    if (has_rdb) {
        int rc = this->persist_load_rdb(rdbfile);
        if (rc != 0) {
            fprintf(stderr, "credis: warning: could not load snapshot %s (code %d)\n", rdbfile, rc);
        }
    }
    if (this->appendonly) {
        if (has_aof) replayed = this->aof_replay(aofpath);
        if (this->aof_open_append() != 0) fprintf(stderr, "credis: warning: cannot open %s for append\n", aofpath);
    }
    return replayed < 0 ? 0 : replayed;
}
/* ------------------------------------------------------------------ */
/* Command table                                                       */
/* ------------------------------------------------------------------ */

#define CMD_HASH_SIZE 512

static const Cmd g_cmds[] = {
    /* keyspace */
    {"del", -2, CMD_WRITE, cmd_del},
    {"unlink", -2, CMD_WRITE, cmd_del},
    {"exists", -2, 0, cmd_exists},
    {"type", 2, 0, cmd_type},
    {"keys", 2, 0, cmd_keys},
    {"randomkey", 1, 0, cmd_randomkey},
    {"touch", -2, 0, cmd_touch},
    {"rename", 3, CMD_WRITE, cmd_rename},
    {"renamenx", 3, CMD_WRITE, cmd_rename},
    {"copy", -3, CMD_WRITE, cmd_copy},
    {"expire", -3, CMD_WRITE, cmd_expire},
    {"pexpire", -3, CMD_WRITE, cmd_pexpire},
    {"expireat", -3, CMD_WRITE, cmd_expireat},
    {"pexpireat", -3, CMD_WRITE, cmd_pexpireat},
    {"ttl", 2, 0, cmd_ttl},
    {"pttl", 2, 0, cmd_pttl},
    {"expiretime", 2, 0, cmd_expiretime},
    {"pexpiretime", 2, 0, cmd_pexpiretime},
    {"persist", 2, CMD_WRITE, cmd_persist},
    {"object", -2, 0, cmd_object},
    {"scan", -2, 0, cmd_scan},
    /* strings */
    {"get", 2, 0, cmd_get},
    {"set", -3, CMD_WRITE, cmd_set},
    {"setnx", 3, CMD_WRITE, cmd_setnx},
    {"setex", 4, CMD_WRITE, cmd_setex},
    {"psetex", 4, CMD_WRITE, cmd_setex},
    {"getset", 3, CMD_WRITE, cmd_getset},
    {"getdel", 2, CMD_WRITE, cmd_getdel},
    {"getex", -2, CMD_WRITE, cmd_getex},
    {"mget", -2, 0, cmd_mget},
    {"mset", -3, CMD_WRITE, cmd_mset},
    {"msetnx", -3, CMD_WRITE, cmd_msetnx},
    {"incr", 2, CMD_WRITE, cmd_incr},
    {"decr", 2, CMD_WRITE, cmd_decr},
    {"incrby", 3, CMD_WRITE, cmd_incrby},
    {"decrby", 3, CMD_WRITE, cmd_decrby},
    {"incrbyfloat", 3, CMD_WRITE, cmd_incrbyfloat},
    {"append", 3, CMD_WRITE, cmd_append},
    {"strlen", 2, 0, cmd_strlen},
    {"getrange", 4, 0, cmd_getrange},
    {"substr", 4, 0, cmd_getrange},
    {"setrange", 4, CMD_WRITE, cmd_setrange},
    {"getbit", 3, 0, cmd_getbit},
    {"setbit", 4, CMD_WRITE, cmd_setbit},
    {"bitcount", -2, 0, cmd_bitcount},
    {"bitop", -4, CMD_WRITE, cmd_bitop},
    /* lists */
    {"lpush", -3, CMD_WRITE, cmd_lpush},
    {"rpush", -3, CMD_WRITE, cmd_rpush},
    {"lpushx", -3, CMD_WRITE, cmd_lpushx},
    {"rpushx", -3, CMD_WRITE, cmd_rpushx},
    {"lpop", -2, CMD_WRITE, cmd_lpop},
    {"rpop", -2, CMD_WRITE, cmd_rpop},
    {"llen", 2, 0, cmd_llen},
    {"lrange", 4, 0, cmd_lrange},
    {"lindex", 3, 0, cmd_lindex},
    {"lset", 4, CMD_WRITE, cmd_lset},
    {"lrem", 4, CMD_WRITE, cmd_lrem},
    {"ltrim", 4, CMD_WRITE, cmd_ltrim},
    {"linsert", 5, CMD_WRITE, cmd_linsert},
    {"lpos", -3, 0, cmd_lpos},
    {"lmove", 5, CMD_WRITE, cmd_lmove},
    {"rpoplpush", 3, CMD_WRITE, cmd_rpoplpush},
    /* hashes */
    {"hset", -4, CMD_WRITE, cmd_hset},
    {"hmset", -4, CMD_WRITE, cmd_hset},
    {"hsetnx", 4, CMD_WRITE, cmd_hsetnx},
    {"hget", 3, 0, cmd_hget},
    {"hmget", -3, 0, cmd_hmget},
    {"hdel", -3, CMD_WRITE, cmd_hdel},
    {"hexists", 3, 0, cmd_hexists},
    {"hlen", 2, 0, cmd_hlen},
    {"hstrlen", 3, 0, cmd_hstrlen},
    {"hgetall", 2, 0, cmd_hgetall},
    {"hkeys", 2, 0, cmd_hkeys},
    {"hvals", 2, 0, cmd_hvals},
    {"hincrby", 4, CMD_WRITE, cmd_hincrby},
    {"hincrbyfloat", 4, CMD_WRITE, cmd_hincrbyfloat},
    {"hrandfield", -2, 0, cmd_hrandfield},
    {"hscan", -3, 0, cmd_hscan},
    /* sets */
    {"sadd", -3, CMD_WRITE, cmd_sadd},
    {"srem", -3, CMD_WRITE, cmd_srem},
    {"smembers", 2, 0, cmd_smembers},
    {"sismember", 3, 0, cmd_sismember},
    {"smismember", -3, 0, cmd_smismember},
    {"scard", 2, 0, cmd_scard},
    {"spop", -2, CMD_WRITE, cmd_spop},
    {"srandmember", -2, 0, cmd_srandmember},
    {"smove", 4, CMD_WRITE, cmd_smove},
    {"sinter", -2, 0, cmd_sinter},
    {"sunion", -2, 0, cmd_sunion},
    {"sdiff", -2, 0, cmd_sdiff},
    {"sinterstore", -3, CMD_WRITE, cmd_sinterstore},
    {"sunionstore", -3, CMD_WRITE, cmd_sunionstore},
    {"sdiffstore", -3, CMD_WRITE, cmd_sdiffstore},
    {"sintercard", -3, 0, cmd_sintercard},
    {"sscan", -3, 0, cmd_sscan},
    /* sorted sets */
    {"zadd", -4, CMD_WRITE, cmd_zadd},
    {"zrem", -3, CMD_WRITE, cmd_zrem},
    {"zscore", 3, 0, cmd_zscore},
    {"zmscore", -3, 0, cmd_zmscore},
    {"zincrby", 4, CMD_WRITE, cmd_zincrby},
    {"zcard", 2, 0, cmd_zcard},
    {"zcount", 4, 0, cmd_zcount},
    {"zrank", 3, 0, cmd_zrank},
    {"zrevrank", 3, 0, cmd_zrevrank},
    {"zrange", -4, 0, cmd_zrange},
    {"zrevrange", -4, 0, cmd_zrevrange},
    {"zrangebyscore", -4, 0, cmd_zrangebyscore},
    {"zrevrangebyscore", -4, 0, cmd_zrevrangebyscore},
    {"zrangebylex", -4, 0, cmd_zrangebylex},
    {"zpopmin", -2, CMD_WRITE, cmd_zpopmin},
    {"zpopmax", -2, CMD_WRITE, cmd_zpopmax},
    {"zremrangebyrank", 4, CMD_WRITE, cmd_zremrangebyrank},
    {"zremrangebyscore", 4, CMD_WRITE, cmd_zremrangebyscore},
    {"zremrangebylex", 4, CMD_WRITE, cmd_zremrangebylex},
    {"zlexcount", 4, 0, cmd_zlexcount},
    {"zscan", -3, 0, cmd_zscan},
    /* pub/sub */
    {"subscribe", -2, CMD_SUBOK | CMD_NOMULTI, cmd_subscribe},
    {"unsubscribe", -1, CMD_SUBOK | CMD_NOMULTI, cmd_unsubscribe},
    {"psubscribe", -2, CMD_SUBOK | CMD_NOMULTI, cmd_subscribe},
    {"punsubscribe", -1, CMD_SUBOK | CMD_NOMULTI, cmd_unsubscribe},
    {"publish", 3, 0, cmd_publish},
    {"pubsub", -2, 0, cmd_pubsub},
    /* transactions */
    {"multi", 1, CMD_NOMULTI, cmd_multi},
    {"exec", 1, CMD_NOMULTI, cmd_exec},
    {"discard", 1, CMD_NOMULTI, cmd_discard},
    {"watch", -2, CMD_NOMULTI, cmd_watch},
    {"unwatch", 1, CMD_SUBOK, cmd_unwatch},
    /* connection and server */
    {"ping", -1, CMD_SUBOK, cmd_ping},
    {"echo", 2, 0, cmd_echo},
    {"quit", 1, CMD_SUBOK | CMD_NOMULTI, cmd_quit},
    {"select", 2, 0, cmd_select},
    {"auth", -2, CMD_ADMIN, cmd_auth},
    {"hello", -1, CMD_ADMIN, cmd_hello},
    {"client", -2, 0, cmd_client},
    {"command", -1, 0, cmd_command},
    {"config", -2, CMD_ADMIN, cmd_config},
    {"info", -1, 0, cmd_info},
    {"dbsize", 1, 0, cmd_dbsize},
    {"flushdb", -1, CMD_WRITE, cmd_flushdb},
    {"flushall", -1, CMD_WRITE, cmd_flushall},
    {"time", 1, 0, cmd_time},
    {"save", 1, CMD_ADMIN, cmd_save},
    {"bgsave", -1, CMD_ADMIN, cmd_bgsave},
    {"lastsave", 1, 0, cmd_lastsave},
    {"bgrewriteaof", 1, CMD_ADMIN, cmd_bgrewriteaof},
    {"shutdown", -1, CMD_ADMIN, cmd_shutdown},
    {"reset", 1, CMD_SUBOK | CMD_NOMULTI, cmd_reset},
    {"monitor", 1, CMD_ADMIN, cmd_monitor},
    {"memory", -2, 0, cmd_memory},
    {"debug", -2, CMD_ADMIN, cmd_debug},
    {"lolwut", -1, 0, cmd_lolwut},
};

static const int g_ncmds = (int)(sizeof(g_cmds) / sizeof(g_cmds[0]));
static int g_cmd_buckets[CMD_HASH_SIZE];
static int g_cmd_next[MAX_CMDS];
static int g_cmd_index_ready = 0;

static uint32_t hash_ci(const char *s, int len) {
    uint32_t h = 2166136261u;
    for (int i = 0; i < len; i++) {
        unsigned char c = (unsigned char)tolower((unsigned char)s[i]);
        h ^= c;
        h *= 16777619u;
    }
    return h;
}

static void cmd_index_init(void) {
    for (int i = 0; i < CMD_HASH_SIZE; i++) g_cmd_buckets[i] = -1;
    for (int i = 0; i < g_ncmds && i < MAX_CMDS; i++) {
        uint32_t h = hash_ci(g_cmds[i].name, (int)strlen(g_cmds[i].name)) % (uint32_t)CMD_HASH_SIZE;
        g_cmd_next[i] = g_cmd_buckets[h];
        g_cmd_buckets[h] = i;
    }
    g_cmd_index_ready = 1;
}

static CPLUS_NULLABLE const Cmd *cmd_lookup(const char *name, int len) {
    if (!g_cmd_index_ready) cmd_index_init();
    if (len <= 0) return (CPLUS_NULLABLE const Cmd *)0;
    uint32_t h = hash_ci(name, len) % (uint32_t)CMD_HASH_SIZE;
    for (int i = g_cmd_buckets[h]; i >= 0; i = g_cmd_next[i]) {
        if ((int)strlen(g_cmds[i].name) == len && strncasecmp(g_cmds[i].name, name, (size_t)len) == 0) return &g_cmds[i];
    }
    return (CPLUS_NULLABLE const Cmd *)0;
}

static void stat_record(CPLUS_NULLABLE const Cmd *cmd, long long usec) {
    if (!cmd) return;
    long idx = (long)(((uintptr_t)cmd - (uintptr_t)g_cmds) / sizeof(Cmd));
    if (idx < 0 || idx >= (long)g_ncmds || idx >= MAX_CMDS) return;
    g_srv.cmd_calls[idx]++;
    g_srv.cmd_usec[idx] += (unsigned long long)(usec < 0 ? 0 : usec);
}

static int cmd_table_count(void) { return g_ncmds; }

static CPLUS_NULLABLE const Cmd *cmd_at(int i) {
    if (i < 0 || i >= g_ncmds) return (CPLUS_NULLABLE const Cmd *)0;
    return &g_cmds[i];
}

/* ------------------------------------------------------------------ */
/* Event loop                                                          */
/* ------------------------------------------------------------------ */

static int set_nonblock(int fd) {
    int fl = fcntl(fd, F_GETFL, 0);
    if (fl < 0) return -1;
    return fcntl(fd, F_SETFL, fl | O_NONBLOCK);
}

static int make_listener(const char *addr, int port, int *actual_port) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
#ifdef SO_NOSIGPIPE
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, addr, &sa.sin_addr) != 1) {
        close(fd);
        return -1;
    }
    if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
        close(fd);
        return -1;
    }
    if (listen(fd, 511) != 0) {
        close(fd);
        return -1;
    }
    socklen_t sl = sizeof(sa);
    if (getsockname(fd, (struct sockaddr *)&sa, &sl) == 0) *actual_port = (int)ntohs(sa.sin_port);
    set_nonblock(fd);
    return fd;
}

void Client::read_input(void) {
    char buf[16384];
    for (int i = 0; i < 64; i++) {
        ssize_t r = read(this->fd, buf, sizeof(buf));
        if (r > 0) {
            this->in.add(buf, (size_t)r);
            g_srv.total_reads += (unsigned long long)r;
            if (r < (ssize_t)sizeof(buf)) break;
            continue;
        }
        if (r == 0) {
            this->close_after = 1;
            break;
        }
        if (errno == EINTR) continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK) break;
        this->close_after = 1;
        break;
    }
    if (!this->close_after) process_input(this);
}

void Client::write_output(void) {
    while (this->outbuf.len > 0) {
        ssize_t w = write(this->fd, this->outbuf.p, this->outbuf.len);
        if (w > 0) {
            this->outbuf.consume((size_t)w);
            g_srv.total_writes += (unsigned long long)w;
        } else if (w < 0 && errno == EINTR) {
            continue;
        } else if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            break;
        } else {
            this->close_after = 1;
            break;
        }
    }
}

static void sweep_clients(void) {
    for (int i = 0; i < g_clients.count();) {
        Client *c = g_clients.at(i);
        if (c->close_after) {
            if (c->outbuf.len > 0) {
                ssize_t w = write(c->fd, c->outbuf.p, c->outbuf.len);
                (void)w;
            }
            client_free(c);
            g_clients.remove_at(i);
        } else {
            i++;
        }
    }
}

static void accept_clients(void) {
    for (;;) {
        struct sockaddr_in sa;
        socklen_t sl = sizeof(sa);
        int fd = accept(g_srv.listen_fd, (struct sockaddr *)&sa, &sl);
        if (fd < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (g_clients.count() >= 10000) {
            close(fd);
            continue;
        }
        int one = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
        set_nonblock(fd);
        Client *c = client_new(fd);
        if (!c) {
            close(fd);
            continue;
        }
        g_clients.add(c);
        g_srv.total_conns++;
    }
}

static void active_expire(void) {
    for (int i = 0; i < g_srv.ndbs; i++) {
        Db *slot13 = g_srv.db_at(i);
        int removed = slot13->expire_cycle(i, 200);
        g_srv.expired_keys += (unsigned long long)removed;
    }
}

static void event_loop(void) {
    int cap = 64;
    CPLUS_NULLABLE struct pollfd *pfds = (CPLUS_NULLABLE struct pollfd *)malloc(sizeof(struct pollfd) * (size_t)cap);
    if (!pfds) return;
    long long last_cron = now_ms();
    while (g_srv.running) {
        if (1 + g_clients.count() > cap) {
            int ncap = cap;
            while (ncap < 1 + g_clients.count()) ncap *= 2;
            CPLUS_NULLABLE struct pollfd *np = (CPLUS_NULLABLE struct pollfd *)realloc(pfds, sizeof(struct pollfd) * (size_t)ncap);
            if (!np) break;
            pfds = np;
            cap = ncap;
        }
        int nf = 1;
        pfds[0].fd = g_srv.listen_fd;
        pfds[0].events = POLLIN;
        pfds[0].revents = 0;
        for (int i = 0; i < g_clients.count(); i++) {
            Client *pollc = g_clients.at(i);
            pfds[nf].fd = pollc->fd;
            pfds[nf].events = POLLIN | (pollc->outbuf.len > 0 ? POLLOUT : 0);
            pfds[nf].revents = 0;
            nf++;
        }
        int rc = poll(pfds, (nfds_t)nf, 50);
        if (rc < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (rc > 0) {
            if (pfds[0].revents & POLLIN) accept_clients();
            int now_n = g_clients.count();
            for (int i = 1; i < nf && i - 1 < now_n; i++) {
                int fd = pfds[i].fd;
                CPLUS_NULLABLE Client *pollc = (CPLUS_NULLABLE Client *)0;
                for (int k = 0; k < g_clients.count(); k++) {
                    Client *slot14 = g_clients.at(k);
                    if (slot14->fd == fd) {
                        pollc = g_clients.at(k);
                        break;
                    }
                }
                if (pollc == (CPLUS_NULLABLE Client *)0) continue;
                Client *pc = (Client *)pollc;
                if (pfds[i].revents & (POLLIN | POLLERR | POLLHUP)) pc->read_input();
                if (pfds[i].revents & POLLOUT) pc->write_output();
                if (pc->outbuf.len > 0 && !pc->close_after) pc->write_output();
            }
        }
        long long now = now_ms();
        if (now - last_cron >= 100) {
            last_cron = now;
            active_expire();
            g_srv.aof_maybe_sync();
        }
        sweep_clients();
    }
    free(pfds);
}

/* ------------------------------------------------------------------ */
/* Self-test                                                           */
/* ------------------------------------------------------------------ */

static int g_st_pass = 0;
static int g_st_fail = 0;

static void st_check(int cond, const char *name) {
    if (cond) {
        g_st_pass++;
        printf("ok %d - %s\n", g_st_pass, name);
    } else {
        g_st_fail++;
        printf("not ok - %s\n", name);
    }
}

static void st_run(Client *c, int argc, const char **argv, CPLUS_NULLABLE char *out, int outsz) {
    c->outbuf.len = 0;
    if (c->outbuf.p) c->outbuf.p[0] = 0;
    CPLUS_NULLABLE Str **av = (CPLUS_NULLABLE Str **)calloc((size_t)argc, sizeof(Str *));
    for (int i = 0; i < argc; i++) av[i] = str_from(argv[i]);
    dispatch(c, argc, av);
    int n = (int)c->outbuf.len;
    if (n >= outsz) n = outsz - 1;
    if (out) {
        if (c->outbuf.p) {
            memcpy(out, c->outbuf.p, (size_t)n);
            out[n] = 0;
        } else out[0] = 0;
    }
    for (int i = 0; i < argc; i++) str_free(av[i]);
    free(av);
}

static int aof_replay_file_for_test(void);

static int run_selftest(void) {
    printf("# credis %s selftest\n", CREDIS_VERSION);
    /* 1. buffer + string */
    Buf b;
    b.addf("%s=%d", "answer", 42);
    st_check(b.len == 9 && strcmp(b.p, "answer=42") == 0, "buf printf");
    b.consume(7);
    st_check(strcmp(b.p, "42") == 0, "buf consume");
    b.drop();
    CPLUS_NULLABLE Str *s = str_from("hello");
    s->cat(" world", 6);
    st_check(str_eqc(s, "hello world"), "str concat");
    g_str_free(s);
    /* 2. glob */
    st_check(glob_match("h*o", "hello") == 1, "glob star");
    st_check(glob_match("h?llo", "hello") == 1, "glob question");
    st_check(glob_match("h[a-c]llo", "hello") == 0, "glob class miss");
    st_check(glob_match("key:[0-9]", "key:7") == 1, "glob class hit");
    st_check(glob_match("*", "anything") == 1, "glob all");
    /* 3. crc32 vector */
    st_check(crc32_update(0u, (const unsigned char *)"123456789", 9u) == 0xCBF43926u, "crc32 check value");
    /* 4. dict growth and delete */
    Dict *d = dict_new();
    char kb[32];
    for (int i = 0; i < 500; i++) {
        snprintf(kb, sizeof(kb), "k%d", i);
        d->put(kb, (int)strlen(kb), (void *)(long)(i + 1));
    }
    int okall = 1;
    for (int i = 0; i < 500; i++) {
        snprintf(kb, sizeof(kb), "k%d", i);
        CPLUS_NULLABLE DNode *dn = d->find(kb, (int)strlen(kb));
        if (!dn || (long)dn->val != (long)(i + 1)) okall = 0;
    }
    st_check(okall && d->used == 500, "dict insert/find 500 keys");
    int delok = 1;
    for (int i = 0; i < 500; i += 2) {
        snprintf(kb, sizeof(kb), "k%d", i);
        if (!d->del(kb, (int)strlen(kb), (CPLUS_NULLABLE void **)0)) delok = 0;
    }
    st_check(delok && d->used == 250 && d->find("k0", 2) == (CPLUS_NULLABLE DNode *)0 && d->find("k1", 2) != (CPLUS_NULLABLE DNode *)0, "dict delete");
    g_dict_free_plain(d);
    /* 5. list deque wrap */
    List *l = list_new();
    for (int i = 0; i < 40; i++) {
        char t[8];
        snprintf(t, sizeof(t), "%d", i);
        if (i % 2 == 0) l->push_head(str_from(t));
        else l->push_tail(str_from(t));
    }
    int lprev = 1;
    int ev[20];
    for (int i = 0; i < 20; i++) ev[i] = (19 - i) * 2;
    for (int i = 0; i < 20; i++) {
        CPLUS_NULLABLE Str *v = l->at(i);
        char t[8];
        snprintf(t, sizeof(t), "%d", ev[i]);
        if (!v || !str_eqc(v, t)) lprev = 0;
    }
    for (int i = 0; i < 20; i++) {
        CPLUS_NULLABLE Str *v = l->at(20 + i);
        char t[8];
        snprintf(t, sizeof(t), "%d", 1 + i * 2);
        if (!v || !str_eqc(v, t)) lprev = 0;
    }
    CPLUS_NULLABLE Str *ph = l->pop_head();
    CPLUS_NULLABLE Str *pt = l->pop_tail();
    st_check(lprev && ph && str_eqc(ph, "38") && pt && str_eqc(pt, "39") && l->len == 38, "list deque");
    g_str_free(ph);
    g_str_free(pt);
    g_list_free(l);
    /* 6. zset ordering */
    Zset *z = zset_new();
    z->add("c", 1, 3.0);
    z->add("a", 1, 1.0);
    z->add("b", 1, 2.0);
    z->sort();
    st_check(z->nsorted == 3 && strcmp(z->sorted[0]->member, "a") == 0 && strcmp(z->sorted[2]->member, "c") == 0, "zset order");
    zset_free(z);
    /* 7. RESP parsing */
    int argc = 0;
    CPLUS_NULLABLE Str **av = (CPLUS_NULLABLE Str **)0;
    size_t consumed = 0;
    const char *req = "*3\r\n$3\r\nSET\r\n$3\r\nfoo\r\n$3\r\nbar\r\n";
    int pr = parse_command(req, strlen(req), &consumed, &argc, &av);
    st_check(pr == 1 && argc == 3 && str_eqc(av[0], "SET") && str_eqc(av[1], "foo") && str_eqc(av[2], "bar") && consumed == strlen(req), "parse multibulk");
    for (int i = 0; i < argc; i++) str_free(av[i]);
    free(av);
    av = (CPLUS_NULLABLE Str **)0;
    const char *inl = "PING hello\r\n";
    CPLUS_NULLABLE Str **av2 = (CPLUS_NULLABLE Str **)0;
    pr = parse_command(inl, strlen(inl), &consumed, &argc, &av2);
    if (av2 != (CPLUS_NULLABLE Str **)0)
        st_check(pr == 1 && argc == 2 && str_eqc(av2[1], "hello"), "parse inline");
    for (int i = 0; i < argc; i++) str_free(av2[i]);
    free(av2);
    const char *bad = "*3\r\n$3\r\nSET\r\n*1\r\n";
    pr = parse_command(bad, strlen(bad), &consumed, &argc, &av);
    st_check(pr == -1, "reject bad multibulk");
    /* 8. in-memory command execution */
    Client *c = client_new(-1);
    c->authenticated = 1;
    char out[1024];
    const char *a1[3] = {"SET", "foo", "bar"};
    st_run(c, 3, a1, out, sizeof(out));
    st_check(strcmp(out, "+OK\r\n") == 0, "SET replies OK");
    const char *a2[2] = {"GET", "foo"};
    st_run(c, 2, a2, out, sizeof(out));
    st_check(strcmp(out, "$3\r\nbar\r\n") == 0, "GET returns value");
    const char *a3[2] = {"GET", "missing"};
    st_run(c, 2, a3, out, sizeof(out));
    st_check(strcmp(out, "$-1\r\n") == 0, "GET missing returns nil");
    const char *a4[3] = {"INCRBY", "counter", "41"};
    st_run(c, 3, a4, out, sizeof(out));
    st_check(strcmp(out, ":41\r\n") == 0, "INCRBY integer");
    const char *a5[4] = {"RPUSH", "mylist", "a", "b"};
    st_run(c, 4, a5, out, sizeof(out));
    st_check(strcmp(out, ":2\r\n") == 0, "RPUSH length");
    const char *a6[3] = {"HSET", "h", "f"};
    st_run(c, 3, a6, out, sizeof(out));
    st_check(strncmp(out, "-ERR wrong number", 17) == 0, "HSET arity error");
    const char *a7[5] = {"ZADD", "zs", "1.5", "m1", "0.5"};
    st_run(c, 5, a7, out, sizeof(out));
    st_check(strncmp(out, "-ERR syntax error", 17) == 0, "ZADD odd args rejected");
    const char *a8[4] = {"ZADD", "zs", "1.5", "m1"};
    st_run(c, 4, a8, out, sizeof(out));
    const char *a9[3] = {"ZSCORE", "zs", "m1"};
    st_run(c, 3, a9, out, sizeof(out));
    st_check(strcmp(out, "$3\r\n1.5\r\n") == 0, "ZADD/ZSCORE");
    const char *a10[2] = {"BOGUSCMD", "x"};
    st_run(c, 2, a10, out, sizeof(out));
    st_check(strstr(out, "unknown command") != (CPLUS_NULLABLE char *)0, "unknown command error");
    const char *a11[3] = {"SELECT", "999", "x"};
    st_run(c, 3, a11, out, sizeof(out));
    st_check(strstr(out, "wrong number") != (CPLUS_NULLABLE char *)0, "SELECT arity error");
    const char *a12[6] = {"MULTI", "", "", "", "", ""};
    (void)a12;
    /* MULTI/EXEC */
    const char *m1[1] = {"MULTI"};
    st_run(c, 1, m1, out, sizeof(out));
    const char *m2[3] = {"SET", "tx", "1"};
    st_run(c, 3, m2, out, sizeof(out));
    st_check(strcmp(out, "+QUEUED\r\n") == 0, "MULTI queues command");
    const char *m3[1] = {"EXEC"};
    st_run(c, 1, m3, out, sizeof(out));
    st_check(strcmp(out, "*1\r\n+OK\r\n") == 0, "EXEC returns array");
    /* expiry */
    const char *e1[4] = {"SET", "tmpk", "v", "PX"};
    (void)e1;
    const char *e2[5] = {"SET", "tmpk", "v", "PX", "50"};
    st_run(c, 5, e2, out, sizeof(out));
    const char *e3[2] = {"PTTL", "tmpk"};
    st_run(c, 2, e3, out, sizeof(out));
    st_check(out[0] == ':' && atoll(out + 1) > 0 && atoll(out + 1) <= 50, "PTTL returns ms");
    usleep(80000);
    const char *e4[2] = {"GET", "tmpk"};
    st_run(c, 2, e4, out, sizeof(out));
    st_check(strcmp(out, "$-1\r\n") == 0, "expired key disappears");
    client_free(c);
    /* 9. snapshot roundtrip */
    g_srv.last_save_time = 0;
    Db *db0 = g_srv.db_at(0);
    db0->head = (CPLUS_NULLABLE KeyEntry *)0;
    db0->tail = (CPLUS_NULLABLE KeyEntry *)0;
    db0->used = 0;
    db0->expires = 0;
    for (int i = 0; i < db0->nbuckets; i++) db0->buckets[i] = (CPLUS_NULLABLE KeyEntry *)0;
    int wt = 0;
    int snapdb = 0;
    KeyEntry *ke = db0->add(snapdb, "snapkey", 7, OBJ_STRING, obj_new_string("snapval", 7), &wt);
    if (ke) db0->set_expire(ke, now_ms() + 100000);
    int s1 = g_srv.persist_save_rdb("selftest");
    st_check(s1 == 0, "snapshot write");
    /* wipe and reload */
    db0->drop();
    db0->init();
    char rdbfile[800];
    snprintf(rdbfile, sizeof(rdbfile), "%s/%s", g_srv.dir, g_srv.dbfilename);
    int lr = g_srv.persist_load_rdb(rdbfile);
    KeyEntry *ke2 = db0->find("snapkey", 7);
    st_check(lr == 0 && ke2 && ke2->type == OBJ_STRING && str_eqc(ke2->o->s, "snapval") && ke2->expire_at > now_ms(), "snapshot reload");
    /* 10. AOF roundtrip */
    g_srv.appendonly = 1;
    g_srv.aof_rewrite();
    db0->drop();
    db0->init();
    int nrep = aof_replay_file_for_test();
    KeyEntry *ke3 = db0->find("snapkey", 7);
    st_check(nrep > 0 && ke3 && ke3->type == OBJ_STRING && str_eqc(ke3->o->s, "snapval"), "AOF rewrite + replay");
    g_srv.appendonly = 0;
    if (g_srv.aof_fd >= 0) {
        close(g_srv.aof_fd);
        g_srv.aof_fd = -1;
    }
    printf("1..%d\n", g_st_pass + g_st_fail);
    printf("# passed %d, failed %d\n", g_st_pass, g_st_fail);
    return g_st_fail == 0 ? 0 : 1;
}

static int aof_replay_file_for_test(void) {
    char path[800];
    snprintf(path, sizeof(path), "%s/appendonly.aof", g_srv.dir);
    return g_srv.aof_replay(path);
}

/* ------------------------------------------------------------------ */
/* Startup                                                             */
/* ------------------------------------------------------------------ */

static void on_signal(int sig) {
    (void)sig;
    g_srv.running = 0;
}

void Server::defaults(void) {
    *this = Server();
    this->port = 6379;
    snprintf(this->bind_addr, sizeof(this->bind_addr), "127.0.0.1");
    snprintf(this->dir, sizeof(this->dir), ".");
    snprintf(this->dbfilename, sizeof(this->dbfilename), "dump.rdb");
    this->appendonly = 0;
    this->appendfsync = 1;
    this->ndbs = 16;
    this->listen_fd = -1;
    this->aof_fd = -1;
    this->running = 1;
    this->start_ms = now_ms();
    this->last_save_time = now_sec();
    this->maxmemory = 0;
}

int Server::init_storage(void) {
    if (this->ndbs < 1 || this->ndbs > MAX_DBS) {
        fprintf(stderr, "credis: --databases must be between 1 and %d\n", MAX_DBS);
        return -1;
    }
    this->dbs = (CPLUS_NULLABLE Db *)calloc((size_t)this->ndbs, sizeof(Db));
    if (!this->dbs) return -1;
    for (int i = 0; i < this->ndbs; i++) {
        Db *slot = this->db_at(i);
        slot->init();
    }
    this->watchver = dict_new();
    cmd_index_init();
    srand((unsigned int)(now_ms() & 0x7fffffff));
    return 0;
}

static void print_help(void) {
    printf("credis %s — a Redis-compatible in-memory data server written in C+\n\n", CREDIS_VERSION);
    printf("Usage: credis [options]\n\n");
    printf("  --port N, -p N          TCP port to listen on (default 6379, 0 picks a free port)\n");
    printf("  --bind ADDR             IPv4 address to bind (default 127.0.0.1)\n");
    printf("  --dir PATH              working directory for snapshot / AOF files (default .)\n");
    printf("  --dbfilename NAME       snapshot file name (default dump.rdb)\n");
    printf("  --appendonly yes|no     enable the append-only file (default no)\n");
    printf("  --appendfsync MODE      always | everysec | no (default everysec)\n");
    printf("  --requirepass PW        require AUTH before any command\n");
    printf("  --databases N           number of logical databases (default 16)\n");
    printf("  --verbose               log connections and commands to stderr\n");
    printf("  --selftest              run the built-in test suite and exit\n");
    printf("  --version               print the version and exit\n");
    printf("  --help, -h              print this help and exit\n");
}

static int parse_yesno(const char *s) {
    if (strcasecmp(s, "yes") == 0 || strcmp(s, "1") == 0 || strcasecmp(s, "true") == 0) return 1;
    return 0;
}

int main(int argc, char **argv) {
    g_srv.defaults();
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--help") == 0 || strcmp(a, "-h") == 0) {
            print_help();
            return 0;
        }
        if (strcmp(a, "--version") == 0 || strcmp(a, "-v") == 0) {
            printf("credis %s (RESP2/RESP3, Redis %s compatible)\n", CREDIS_VERSION, CREDIS_REDIS_COMPAT);
            return 0;
        }
        if (strcmp(a, "--port") == 0 || strcmp(a, "-p") == 0) {
            if (i + 1 >= argc) { fprintf(stderr, "credis: --port needs a value\n"); return 2; }
            g_srv.port = atoi(argv[++i]);
            continue;
        }
        if (strcmp(a, "--bind") == 0 && i + 1 < argc) { snprintf(g_srv.bind_addr, sizeof(g_srv.bind_addr), "%s", argv[++i]); continue; }
        if (strcmp(a, "--dir") == 0 && i + 1 < argc) { snprintf(g_srv.dir, sizeof(g_srv.dir), "%s", argv[++i]); continue; }
        if (strcmp(a, "--dbfilename") == 0 && i + 1 < argc) { snprintf(g_srv.dbfilename, sizeof(g_srv.dbfilename), "%s", argv[++i]); continue; }
        if (strcmp(a, "--appendonly") == 0 && i + 1 < argc) { g_srv.appendonly = parse_yesno(argv[++i]); continue; }
        if (strcmp(a, "--appendfsync") == 0 && i + 1 < argc) {
            const char *v = argv[++i];
            if (strcasecmp(v, "always") == 0) g_srv.appendfsync = 0;
            else if (strcasecmp(v, "everysec") == 0) g_srv.appendfsync = 1;
            else if (strcasecmp(v, "no") == 0) g_srv.appendfsync = 2;
            else { fprintf(stderr, "credis: bad --appendfsync value\n"); return 2; }
            continue;
        }
        if (strcmp(a, "--requirepass") == 0 && i + 1 < argc) { snprintf(g_srv.requirepass, sizeof(g_srv.requirepass), "%s", argv[++i]); continue; }
        if (strcmp(a, "--databases") == 0 && i + 1 < argc) {
            int n = atoi(argv[++i]);
            if (n < 1 || n > MAX_DBS) { fprintf(stderr, "credis: --databases must be 1..%d\n", MAX_DBS); return 2; }
            g_srv.ndbs = n;
            continue;
        }
        if (strcmp(a, "--save") == 0 && i + 1 < argc) { ++i; continue; }
        if (strcmp(a, "--verbose") == 0) { g_srv.verbose = 1; continue; }
        if (strcmp(a, "--selftest") == 0) {
            char tmpl[] = "/tmp/credis-selftest-XXXXXX";
            char *td = mkdtemp(tmpl);
            if (td) snprintf(g_srv.dir, sizeof(g_srv.dir), "%s", td);
            if (g_srv.init_storage() != 0) return 1;
            int rc = run_selftest();
            if (g_srv.aof_fd >= 0) close(g_srv.aof_fd);
            if (td) {
                char cmd[900];
                snprintf(cmd, sizeof(cmd), "%s/dump.rdb", g_srv.dir);
                unlink(cmd);
                snprintf(cmd, sizeof(cmd), "%s/dump.rdb.tmp", g_srv.dir);
                unlink(cmd);
                snprintf(cmd, sizeof(cmd), "%s/appendonly.aof", g_srv.dir);
                unlink(cmd);
                snprintf(cmd, sizeof(cmd), "%s/appendonly.aof.tmp", g_srv.dir);
                unlink(cmd);
                rmdir(g_srv.dir);
            }
            return rc;
        }
        if (a[0] >= '0' && a[0] <= '9') {
            g_srv.port = atoi(a);
            continue;
        }
        fprintf(stderr, "credis: unknown option '%s' (try --help)\n", a);
        return 2;
    }
    struct stat st;
    if (stat(g_srv.dir, &st) != 0 || !S_ISDIR(st.st_mode)) {
        fprintf(stderr, "credis: directory '%s' does not exist\n", g_srv.dir);
        return 1;
    }
    if (g_srv.init_storage() != 0) return 1;
    g_srv.persist_load_all();
    if (g_srv.appendonly && g_srv.aof_fd < 0) g_srv.aof_open_append();
    signal(SIGPIPE, SIG_IGN);
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    g_srv.listen_fd = make_listener(g_srv.bind_addr, g_srv.port, &g_srv.port_actual);
    if (g_srv.listen_fd < 0) {
        fprintf(stderr, "credis: cannot listen on %s:%d: %s\n", g_srv.bind_addr, g_srv.port, strerror(errno));
        return 1;
    }
    printf("credis %s listening on %s:%d (pid %d)\n", CREDIS_VERSION, g_srv.bind_addr, g_srv.port_actual, (int)getpid());
    fflush(stdout);
    event_loop();
    for (int i = g_clients.count() - 1; i >= 0; i--) client_free(g_clients.at(i));
    g_clients.drop();
    if (g_srv.aof_fd >= 0) {
        fsync(g_srv.aof_fd);
        close(g_srv.aof_fd);
        g_srv.aof_fd = -1;
    }
    if (g_srv.listen_fd >= 0) close(g_srv.listen_fd);
    for (int i = 0; i < g_srv.ndbs; i++) {
        Db *slot = g_srv.db_at(i);
        slot->drop();
    }
    return 0;
}
