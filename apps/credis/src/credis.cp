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

typedef struct Buf {
    CPLUS_NULLABLE char *p;
    size_t len;
    size_t cap;
} Buf;

static void buf_init(Buf *b) {
    b->p = (CPLUS_NULLABLE char *)0;
    b->len = 0;
    b->cap = 0;
}

static void buf_free(Buf *b) {
    if (b->p) free(b->p);
    b->p = (CPLUS_NULLABLE char *)0;
    b->len = 0;
    b->cap = 0;
}

static int buf_reserve(Buf *b, size_t extra) {
    size_t need = b->len + extra + 1u;
    if (need <= b->cap) return 0;
    size_t ncap = b->cap == 0u ? 256u : b->cap;
    while (ncap < need) ncap *= 2u;
    char *np = (CPLUS_NULLABLE char *)realloc(b->p, ncap);
    if (!np) return -1;
    b->p = np;
    b->cap = ncap;
    return 0;
}

static void buf_add(Buf *b, const char *s, size_t n) {
    if (n == 0u) return;
    if (buf_reserve(b, n) != 0) abort();
    memcpy(b->p + b->len, s, n);
    b->len += n;
    b->p[b->len] = 0;
}

static void buf_adds(Buf *b, const char *s) { buf_add(b, s, strlen(s)); }

static void buf_addch(Buf *b, char ch) { buf_add(b, &ch, 1u); }

static void buf_printf(Buf *b, const char *fmt, ...) {
    char tmp[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    if (n < (int)sizeof(tmp)) {
        buf_add(b, tmp, (size_t)n);
        return;
    }
    char *big = (CPLUS_NULLABLE char *)malloc((size_t)n + 1u);
    if (!big) return;
    va_start(ap, fmt);
    vsnprintf(big, (size_t)n + 1u, fmt, ap);
    va_end(ap);
    buf_add(b, big, (size_t)n);
    free(big);
}

/* Drop the first n bytes (shifting the remainder to the front). */
static void buf_consume(Buf *b, size_t n) {
    if (n >= b->len) {
        b->len = 0;
        if (b->p) b->p[0] = 0;
        return;
    }
    memmove(b->p, b->p + n, b->len - n);
    b->len -= n;
    b->p[b->len] = 0;
}

/* ------------------------------------------------------------------ */
/* Str — binary-safe heap string with a NUL terminator                 */
/* ------------------------------------------------------------------ */

typedef struct Str {
    char *p;
    int len;
    int cap;
} Str;

static void raw_release(void *p) { free(p); }

static char byte_char(unsigned v) {
    int sv = (int)(v & 0xFFu);
    if (sv > 127) sv -= 256;
    return (char)sv;
}


static CPLUS_NULLABLE Str *str_new(const char *s, int len) {
    if (len < 0) len = 0;
    Str *r = (CPLUS_NULLABLE Str *)malloc(sizeof(Str));
    if (!r) return (CPLUS_NULLABLE Str *)0;
    r->cap = len < 16 ? 16 : len + 1;
    r->p = (CPLUS_NULLABLE char *)malloc((size_t)r->cap);
    if (!r->p) { raw_release(r); return (CPLUS_NULLABLE Str *)0; }
    if (len > 0 && s) memcpy(r->p, s, (size_t)len);
    r->p[len] = 0;
    r->len = len;
    return r;
}

static CPLUS_NULLABLE Str *str_from(const char *cstr) {
    return str_new(cstr, (int)strlen(cstr));
}

static CPLUS_NULLABLE Str *str_dup(const Str *s) { return str_new(s->p, s->len); }

static void str_free(CPLUS_NULLABLE Str *s) {
    if (!s) return;
    if (s->p) free(s->p);
    free(s);
}

static void (*g_str_free)(CPLUS_NULLABLE Str *) = str_free;

static void str_reset(Str *s) { s->len = 0; s->p[0] = 0; }

static void str_assign(Str *s, const char *data, int len) {
    if (len < 0) len = 0;
    if (len + 1 > s->cap) {
        int ncap = s->cap;
        while (ncap < len + 1) ncap *= 2;
        char *np = (CPLUS_NULLABLE char *)realloc(s->p, (size_t)ncap);
        if (!np) return;
        s->p = np;
        s->cap = ncap;
    }
    if (len > 0) memcpy(s->p, data, (size_t)len);
    s->p[len] = 0;
    s->len = len;
}

static void str_cat(Str *s, const char *data, int len) {
    if (len <= 0) return;
    if (s->len + len + 1 > s->cap) {
        int ncap = s->cap;
        while (ncap < s->len + len + 1) ncap *= 2;
        char *np = (CPLUS_NULLABLE char *)realloc(s->p, (size_t)ncap);
        if (!np) return;
        s->p = np;
        s->cap = ncap;
    }
    memcpy(s->p + s->len, data, (size_t)len);
    s->len += len;
    s->p[s->len] = 0;
}

static void str_cats(Str *s, const char *cstr) { str_cat(s, cstr, (int)strlen(cstr)); }

static int str_eqc(const Str *s, const char *cstr) {
    int n = (int)strlen(cstr);
    return s->len == n && memcmp(s->p, cstr, (size_t)n) == 0;
}

static int str_eq_ci(const Str *s, const char *cstr) {
    int n = (int)strlen(cstr);
    if (s->len != n) return 0;
    return strncasecmp(s->p, cstr, (size_t)n) == 0;
}

static int str_eqs(const Str *a, const Str *b) {
    return a->len == b->len && memcmp(a->p, b->p, (size_t)a->len) == 0;
}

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

typedef struct DNode {
    char *key;
    int klen;
    CPLUS_NULLABLE void *val;
    CPLUS_NULLABLE struct DNode *next;
} DNode;

typedef struct Dict {
    CPLUS_NULLABLE DNode **buckets;
    int nbuckets;
    int used;
} Dict;

static uint32_t hash_bytes(const char *s, int len) {
    uint32_t h = 2166136261u;
    for (int i = 0; i < len; i++) {
        h ^= (unsigned char)s[i];
        h *= 16777619u;
    }
    return h;
}

static CPLUS_NULLABLE Dict *dict_new(void) {
    Dict *d = (CPLUS_NULLABLE Dict *)malloc(sizeof(Dict));
    if (!d) return (CPLUS_NULLABLE Dict *)0;
    d->nbuckets = 4;
    d->buckets = (CPLUS_NULLABLE DNode **)calloc((size_t)d->nbuckets, sizeof(DNode *));
    if (!d->buckets) { raw_release(d); return (CPLUS_NULLABLE Dict *)0; }
    d->used = 0;
    return d;
}

static void dict_free_nodes(Dict *d) {
    if (!d) return;
    if (d->buckets) {
        for (int i = 0; i < d->nbuckets; i++) {
            CPLUS_NULLABLE DNode *n = d->buckets[i];
            while (n) {
                CPLUS_NULLABLE DNode *nx = n->next;
                free(n->key);
                free(n);
                n = nx;
            }
        }
        free(d->buckets);
    }
    free(d);
}

static void dict_free_plain(CPLUS_NULLABLE Dict *d) { dict_free_nodes(d); }

static void dict_free_strvals(CPLUS_NULLABLE Dict *d) {
    if (!d) return;
    if (d->buckets) {
        for (int i = 0; i < d->nbuckets; i++) {
            CPLUS_NULLABLE DNode *n = d->buckets[i];
            while (n) {
                CPLUS_NULLABLE DNode *nx = n->next;
                CPLUS_NULLABLE Str *v = (CPLUS_NULLABLE Str *)n->val;
                g_str_free(v);
                free(n->key);
                free(n);
                n = nx;
            }
        }
        free(d->buckets);
    }
    free(d);
}

static void (*g_dict_free_plain)(CPLUS_NULLABLE Dict *) = dict_free_plain;

typedef struct ZNode {
    const char *member;
    int mlen;
    double score;
} ZNode;

static void dict_free_znodes(CPLUS_NULLABLE Dict *d) {
    if (!d) return;
    if (d->buckets) {
        for (int i = 0; i < d->nbuckets; i++) {
            CPLUS_NULLABLE DNode *n = d->buckets[i];
            while (n) {
                CPLUS_NULLABLE DNode *nx = n->next;
                free(n->val);
                free(n->key);
                free(n);
                n = nx;
            }
        }
        free(d->buckets);
    }
    free(d);
}

static CPLUS_NULLABLE DNode *dict_find(const Dict *d, const char *key, int klen) {
    if (!d || !d->buckets || d->nbuckets <= 0) return (CPLUS_NULLABLE DNode *)0;
    uint32_t h = hash_bytes(key, klen);
    int b = (int)(h & (uint32_t)(d->nbuckets - 1));
    CPLUS_NULLABLE DNode *n = d->buckets[b];
    while (n) {
        if (n->klen == klen && (klen == 0 || memcmp(n->key, key, (size_t)klen) == 0)) return n;
        n = n->next;
    }
    return (CPLUS_NULLABLE DNode *)0;
}

static void dict_grow(Dict *d, int nb) {
    CPLUS_NULLABLE DNode **nbk = (CPLUS_NULLABLE DNode **)calloc((size_t)nb, sizeof(DNode *));
    if (!nbk) return;
    for (int i = 0; i < d->nbuckets; i++) {
        CPLUS_NULLABLE DNode *n = d->buckets[i];
        while (n) {
            CPLUS_NULLABLE DNode *nx = n->next;
            uint32_t h = hash_bytes(n->key, n->klen);
            int b = (int)(h & (uint32_t)(nb - 1));
            n->next = nbk[b];
            nbk[b] = n;
            n = nx;
        }
    }
    free(d->buckets);
    d->buckets = nbk;
    d->nbuckets = nb;
}

/* Insert or replace; returns 1 when the key is new. */
static int dict_put(Dict *d, const char *key, int klen, CPLUS_NULLABLE void *val) {
    CPLUS_NULLABLE DNode *n = dict_find(d, key, klen);
    if (n) {
        n->val = val;
        return 0;
    }
    if (d->used + 1 > d->nbuckets) dict_grow(d, d->nbuckets * 2);
    n = (CPLUS_NULLABLE DNode *)malloc(sizeof(DNode));
    if (!n) return 0;
    n->key = (CPLUS_NULLABLE char *)malloc((size_t)klen + 1u);
    if (!n->key) { free(n); return 0; }
    if (klen > 0) memcpy(n->key, key, (size_t)klen);
    n->key[klen] = 0;
    n->klen = klen;
    n->val = val;
    uint32_t h = hash_bytes(key, klen);
    int b = (int)(h & (uint32_t)(d->nbuckets - 1));
    n->next = d->buckets[b];
    d->buckets[b] = n;
    d->used++;
    if (d->nbuckets > 16 && d->used < d->nbuckets / 4) dict_grow(d, d->nbuckets / 2);
    return 1;
}

/* Remove; returns 1 when found. The value pointer is handed back to caller. */
static int dict_del(Dict *d, const char *key, int klen, CPLUS_NULLABLE void **out_val) {
    if (!d || !d->buckets || d->nbuckets <= 0) return 0;
    uint32_t h = hash_bytes(key, klen);
    int b = (int)(h & (uint32_t)(d->nbuckets - 1));
    CPLUS_NULLABLE DNode *n = d->buckets[b];
    CPLUS_NULLABLE DNode *prev = (CPLUS_NULLABLE DNode *)0;
    while (n) {
        if (n->klen == klen && (klen == 0 || memcmp(n->key, key, (size_t)klen) == 0)) {
            if (prev != (CPLUS_NULLABLE DNode *)0) prev->next = n->next;
            else d->buckets[b] = n->next;
            d->used--;
            if (out_val) *out_val = n->val;
            free(n->key);
            free(n);
            if (d->nbuckets > 16 && d->used < d->nbuckets / 4) dict_grow(d, d->nbuckets / 2);
            return 1;
        }
        prev = n;
        n = n->next;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* List — circular deque of Str                                        */
/* ------------------------------------------------------------------ */

typedef struct List {
    CPLUS_NULLABLE Str **items;
    int cap;
    int len;
    int head;
} List;

static CPLUS_NULLABLE List *list_new(void) {
    List *l = (CPLUS_NULLABLE List *)malloc(sizeof(List));
    if (!l) return (CPLUS_NULLABLE List *)0;
    l->cap = 8;
    l->items = (CPLUS_NULLABLE Str **)calloc((size_t)l->cap, sizeof(Str *));
    if (!l->items) { raw_release(l); return (CPLUS_NULLABLE List *)0; }
    l->len = 0;
    l->head = 0;
    return l;
}

static void list_free(CPLUS_NULLABLE List *l) {
    if (!l) return;
    if (l->items) {
        for (int i = 0; i < l->len; i++) {
            int idx = (l->head + i) % l->cap;
            g_str_free(l->items[idx]);
        }
        free(l->items);
    }
    free(l);
}

static void (*g_list_free)(CPLUS_NULLABLE List *) = list_free;

static void list_grow(List *l) {
    int ncap = l->cap * 2;
    CPLUS_NULLABLE Str **ni = (CPLUS_NULLABLE Str **)calloc((size_t)ncap, sizeof(Str *));
    if (!ni) return;
    for (int i = 0; i < l->len; i++) ni[i] = l->items[(l->head + i) % l->cap];
    free(l->items);
    l->items = ni;
    l->cap = ncap;
    l->head = 0;
}

static CPLUS_NULLABLE Str *list_at(const List *l, int i) {
    if (i < 0) i += l->len;
    if (i < 0 || i >= l->len) return (CPLUS_NULLABLE Str *)0;
    return l->items[(l->head + i) % l->cap];
}

static void list_push_head(List *l, Str *s) {
    if (l->len + 1 > l->cap) list_grow(l);
    l->head = (l->head - 1 + l->cap) % l->cap;
    l->items[l->head] = s;
    l->len++;
}

static void list_push_tail(List *l, Str *s) {
    if (l->len + 1 > l->cap) list_grow(l);
    l->items[(l->head + l->len) % l->cap] = s;
    l->len++;
}

static CPLUS_NULLABLE Str *list_pop_head(List *l) {
    if (l->len == 0) return (CPLUS_NULLABLE Str *)0;
    CPLUS_NULLABLE Str *s = l->items[l->head];
    l->items[l->head] = (CPLUS_NULLABLE Str *)0;
    l->head = (l->head + 1) % l->cap;
    l->len--;
    return s;
}

static CPLUS_NULLABLE Str *list_pop_tail(List *l) {
    if (l->len == 0) return (CPLUS_NULLABLE Str *)0;
    int idx = (l->head + l->len - 1) % l->cap;
    CPLUS_NULLABLE Str *s = l->items[idx];
    l->items[idx] = (CPLUS_NULLABLE Str *)0;
    l->len--;
    return s;
}

static void list_set_at(List *l, int i, Str *s) {
    if (i < 0) i += l->len;
    if (i < 0 || i >= l->len) { g_str_free(s); return; }
    int idx = (l->head + i) % l->cap;
    g_str_free(l->items[idx]);
    l->items[idx] = s;
}

/* ------------------------------------------------------------------ */
/* Zset — dict (member -> ZNode) + lazily sorted index                 */
/* ------------------------------------------------------------------ */

typedef struct Zset {
    CPLUS_NULLABLE Dict *d;
    CPLUS_NULLABLE ZNode **sorted;
    int nsorted;
    int dirty;
} Zset;

static CPLUS_NULLABLE Zset *zset_new(void) {
    Zset *z = (CPLUS_NULLABLE Zset *)malloc(sizeof(Zset));
    if (!z) return (CPLUS_NULLABLE Zset *)0;
    z->d = dict_new();
    z->sorted = (CPLUS_NULLABLE ZNode **)0;
    z->nsorted = 0;
    z->dirty = 1;
    return z;
}

static void zset_free(CPLUS_NULLABLE Zset *z) {
    if (!z) return;
    if (z->sorted) free(z->sorted);
    dict_free_znodes(z->d);
    free(z);
}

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

static void zset_sort(Zset *z) {
    if (!z->dirty) return;
    int n = z->d->used;
    z->nsorted = n;
    if (z->sorted) { free(z->sorted); z->sorted = (CPLUS_NULLABLE ZNode **)0; }
    if (n > 0) {
        z->sorted = (CPLUS_NULLABLE ZNode **)malloc(sizeof(ZNode *) * (size_t)n);
        if (!z->sorted) { z->nsorted = 0; return; }
        int k = 0;
        for (int i = 0; i < z->d->nbuckets; i++) {
            CPLUS_NULLABLE DNode *dn = z->d->buckets[i];
            while (dn && k < n) {
                CPLUS_NULLABLE ZNode *zn = (CPLUS_NULLABLE ZNode *)dn->val;
                if (zn) z->sorted[k++] = zn;
                dn = dn->next;
            }
        }
        z->nsorted = k;
        if (k > 1) qsort(z->sorted, (size_t)k, sizeof(ZNode *), znode_cmp);
    }
    z->dirty = 0;
}

static CPLUS_NULLABLE ZNode *zset_find(const Zset *z, const char *member, int mlen) {
    CPLUS_NULLABLE DNode *dn = dict_find(z->d, member, mlen);
    if (!dn) return (CPLUS_NULLABLE ZNode *)0;
    return (CPLUS_NULLABLE ZNode *)dn->val;
}

/* Insert or update. Returns 1 if newly added. */
static int zset_add(Zset *z, const char *member, int mlen, double score) {
    CPLUS_NULLABLE ZNode *zn = zset_find(z, member, mlen);
    if (zn) {
        zn->score = score;
        z->dirty = 1;
        return 0;
    }
    zn = (CPLUS_NULLABLE ZNode *)malloc(sizeof(ZNode));
    if (!zn) return 0;
    dict_put(z->d, member, mlen, (void *)zn);
    CPLUS_NULLABLE DNode *dn = dict_find(z->d, member, mlen);
    zn->member = dn ? dn->key : member;
    zn->mlen = mlen;
    zn->score = score;
    z->dirty = 1;
    return 1;
}

static CPLUS_NULLABLE ZNode *zset_remove(Zset *z, const char *member, int mlen) {
    CPLUS_NULLABLE void *v = (CPLUS_NULLABLE void *)0;
    if (!dict_del(z->d, member, mlen, &v)) return (CPLUS_NULLABLE ZNode *)0;
    z->dirty = 1;
    return (CPLUS_NULLABLE ZNode *)v;
}

/* ------------------------------------------------------------------ */
/* Obj — one value of any supported type                               */
/* ------------------------------------------------------------------ */

#define OBJ_STRING 0
#define OBJ_LIST 1
#define OBJ_HASH 2
#define OBJ_SET 3
#define OBJ_ZSET 4

typedef struct Obj {
    int type;
    CPLUS_NULLABLE Str *s;
    CPLUS_NULLABLE List *l;
    CPLUS_NULLABLE Dict *h;
    CPLUS_NULLABLE Dict *set;
    CPLUS_NULLABLE Zset *z;
    long long size_hint;
} Obj;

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
    o->type = type;
    return o;
}

static void obj_free(CPLUS_NULLABLE Obj *o) {
    if (!o) return;
    if (o->s) str_free(o->s);
    if (o->l) list_free(o->l);
    if (o->h) dict_free_strvals(o->h);
    if (o->set) dict_free_plain(o->set);
    if (o->z) zset_free(o->z);
    free(o);
}

static CPLUS_NULLABLE Obj *obj_new_string(const char *data, int len) {
    Obj *o = obj_new(OBJ_STRING);
    if (!o) return (CPLUS_NULLABLE Obj *)0;
    o->s = str_new(data, len);
    if (!o->s) { free(o); return (CPLUS_NULLABLE Obj *)0; }
    return o;
}

/* ------------------------------------------------------------------ */
/* Keyspace                                                            */
/* ------------------------------------------------------------------ */

typedef struct KeyEntry {
    char *key;
    int klen;
    int type;
    CPLUS_NULLABLE Obj *o;
    long long expire_at; /* absolute unix ms, 0 = no expiry */
    CPLUS_NULLABLE struct KeyEntry *hnext;
    CPLUS_NULLABLE struct KeyEntry *lprev;
    CPLUS_NULLABLE struct KeyEntry *lnext;
} KeyEntry;

typedef struct Db {
    CPLUS_NULLABLE KeyEntry **buckets;
    int nbuckets;
    int used;
    int expires;
    CPLUS_NULLABLE KeyEntry *head;
    CPLUS_NULLABLE KeyEntry *tail;
} Db;

static void signal_modified(int dbid, const char *key, int klen);
static void db_delete_entry(int dbid, Db *db, KeyEntry *e);

static void db_init(Db *db) {
    db->nbuckets = 16;
    db->buckets = (CPLUS_NULLABLE KeyEntry **)calloc((size_t)db->nbuckets, sizeof(KeyEntry *));
    db->used = 0;
    db->expires = 0;
    db->head = (CPLUS_NULLABLE KeyEntry *)0;
    db->tail = (CPLUS_NULLABLE KeyEntry *)0;
}

static void db_grow(Db *db, int nb) {
    CPLUS_NULLABLE KeyEntry **nbk = (CPLUS_NULLABLE KeyEntry **)calloc((size_t)nb, sizeof(KeyEntry *));
    if (!nbk) return;
    for (int i = 0; i < db->nbuckets; i++) {
        CPLUS_NULLABLE KeyEntry *e = db->buckets[i];
        while (e) {
            CPLUS_NULLABLE KeyEntry *nx = e->hnext;
            int b = (int)(hash_bytes(e->key, e->klen) & (uint32_t)(nb - 1));
            e->hnext = nbk[b];
            nbk[b] = e;
            e = nx;
        }
    }
    free(db->buckets);
    db->buckets = nbk;
    db->nbuckets = nb;
}

static void db_free(Db *db) {
    if (!db->buckets) return;
    CPLUS_NULLABLE KeyEntry *e = db->head;
    while (e) {
        CPLUS_NULLABLE KeyEntry *nx = e->lnext;
        obj_free(e->o);
        free(e->key);
        free(e);
        e = nx;
    }
    free(db->buckets);
    db->buckets = (CPLUS_NULLABLE KeyEntry **)0;
    db->head = (CPLUS_NULLABLE KeyEntry *)0;
    db->tail = (CPLUS_NULLABLE KeyEntry *)0;
    db->used = 0;
    db->expires = 0;
}

static void db_unlink_entry(Db *db, KeyEntry *e) {
    // remove from hash chain
    int b = (int)(hash_bytes(e->key, e->klen) & (uint32_t)(db->nbuckets - 1));
    CPLUS_NULLABLE KeyEntry *cur = db->buckets[b];
    CPLUS_NULLABLE KeyEntry *prev = (CPLUS_NULLABLE KeyEntry *)0;
    while (cur) {
        if (cur == e) {
            if (prev != (CPLUS_NULLABLE KeyEntry *)0) prev->hnext = cur->hnext;
            else db->buckets[b] = cur->hnext;
            break;
        }
        prev = cur;
        cur = cur->hnext;
    }
    // remove from list
    if (e->lprev) e->lprev->lnext = e->lnext;
    else db->head = e->lnext;
    if (e->lnext) e->lnext->lprev = e->lprev;
    else db->tail = e->lprev;
    if (e->expire_at != 0) db->expires--;
    db->used--;
}

/* Raw lookup without touching expiry. */
static CPLUS_NULLABLE KeyEntry *db_find(Db *db, const char *key, int klen) {
    if (!db->buckets || db->nbuckets <= 0) return (CPLUS_NULLABLE KeyEntry *)0;
    int b = (int)(hash_bytes(key, klen) & (uint32_t)(db->nbuckets - 1));
    CPLUS_NULLABLE KeyEntry *e = db->buckets[b];
    while (e) {
        if (e->klen == klen && (klen == 0 || memcmp(e->key, key, (size_t)klen) == 0)) return e;
        e = e->hnext;
    }
    return (CPLUS_NULLABLE KeyEntry *)0;
}

static void db_delete_entry(int dbid, Db *db, KeyEntry *e) {
    int klen = e->klen;
    char kbuf[512];
    int copied = 0;
    if (klen < (int)sizeof(kbuf)) {
        if (klen > 0) memcpy(kbuf, e->key, (size_t)klen);
        kbuf[klen] = 0;
        copied = 1;
    }
    db_unlink_entry(db, e);
    obj_free(e->o);
    free(e->key);
    free(e);
    if (copied) signal_modified(dbid, kbuf, klen);
    if (db->used > 0 && db->used < db->nbuckets / 4 && db->nbuckets > 16) db_grow(db, db->nbuckets / 2);
}

/* Lookup that lazily expires the key (returns NULL when gone). */
static CPLUS_NULLABLE KeyEntry *db_lookup(int dbid, Db *db, const char *key, int klen) {
    CPLUS_NULLABLE KeyEntry *e = db_find(db, key, klen);
    if (!e) return (CPLUS_NULLABLE KeyEntry *)0;
    if (e->expire_at != 0 && e->expire_at <= now_ms()) {
        db_delete_entry(dbid, db, e);
        return (CPLUS_NULLABLE KeyEntry *)0;
    }
    return e;
}

/* Create (or fetch) the entry for a key of the given type; returns NULL on
 * an existing key of another type (caller replies WRONGTYPE). */
static CPLUS_NULLABLE KeyEntry *db_add(int dbid, Db *db, const char *key, int klen, int type, CPLUS_NULLABLE Obj *o, int *wrongtype) {
    *wrongtype = 0;
    if (db->used + 1 > db->nbuckets) db_grow(db, db->nbuckets * 2);
    KeyEntry *e = (CPLUS_NULLABLE KeyEntry *)malloc(sizeof(KeyEntry));
    if (!e) return (CPLUS_NULLABLE KeyEntry *)0;
    e->key = (CPLUS_NULLABLE char *)malloc((size_t)klen + 1u);
    if (!e->key) { free(e); return (CPLUS_NULLABLE KeyEntry *)0; }
    if (klen > 0) memcpy(e->key, key, (size_t)klen);
    e->key[klen] = 0;
    e->klen = klen;
    e->type = type;
    e->o = o;
    e->expire_at = 0;
    int b = (int)(hash_bytes(key, klen) & (uint32_t)(db->nbuckets - 1));
    e->hnext = db->buckets[b];
    db->buckets[b] = e;
    e->lprev = db->tail;
    e->lnext = (CPLUS_NULLABLE KeyEntry *)0;
    if (db->tail) db->tail->lnext = e;
    else db->head = e;
    db->tail = e;
    db->used++;
    return e;
}

/* Remove a key (by name) and report whether it existed. */
static int db_delete(int dbid, Db *db, const char *key, int klen) {
    CPLUS_NULLABLE KeyEntry *e = db_lookup(dbid, db, key, klen);
    if (!e) return 0;
    db_delete_entry(dbid, db, e);
    return 1;
}

static void db_set_expire(Db *db, KeyEntry *e, long long at_ms) {
    if (e->expire_at != 0 && at_ms == 0) db->expires--;
    if (e->expire_at == 0 && at_ms != 0) db->expires++;
    e->expire_at = at_ms;
}

/* Active expiry: sweep a slice of the insertion-order list. */
static int db_expire_cycle(int dbid, Db *db, int budget) {
    int removed = 0;
    CPLUS_NULLABLE KeyEntry *e = db->head;
    long long t = now_ms();
    int checked = 0;
    while (e && checked < budget) {
        CPLUS_NULLABLE KeyEntry *nx = e->lnext;
        checked++;
        if (e->expire_at != 0 && e->expire_at <= t) {
            db_delete_entry(dbid, db, e);
            removed++;
        }
        e = nx;
    }
    return removed;
}
/* ------------------------------------------------------------------ */
/* Server state                                                        */
/* ------------------------------------------------------------------ */

#define MAX_DBS 64
#define MAX_CMDS 256

typedef struct VerCell {
    long long ver;
} VerCell;

typedef struct Server {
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
} Server;

static Server g_srv;

static Db *db_at(int i) {
    Db *d = g_srv.dbs;
    return &d[i];
}

/* ------------------------------------------------------------------ */
/* Command descriptor + Client                                         */
/* ------------------------------------------------------------------ */

#define CMD_WRITE 1
#define CMD_NOMULTI 2
#define CMD_PUBSUB 4
#define CMD_ADMIN 8
#define CMD_SUBOK 16

typedef struct Client Client;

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

typedef struct WatchRec {
    int db;
    char *key;
    int klen;
    long long ver;
    long long flush;
} WatchRec;

typedef struct QCmd {
    int argc;
    CPLUS_NULLABLE Str **argv;
} QCmd;

struct Client {
    int fd;
    Buf in;
    Buf out;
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
};

static CPLUS_NULLABLE Client **g_clients = (CPLUS_NULLABLE Client **)0;
static int g_nclients = 0;
static int g_clients_cap = 0;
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

static void add_raw(Client *c, const char *s) { buf_add(&c->out, s, strlen(s)); }

static void add_simple(Client *c, const char *s) {
    buf_addch(&c->out, '+');
    buf_adds(&c->out, s);
    buf_add(&c->out, "\r\n", 2u);
}

static void add_ok(Client *c) { add_raw(c, "+OK\r\n"); }

static void add_err(Client *c, const char *fmt, ...) {
    char tmp[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    buf_addch(&c->out, '-');
    buf_adds(&c->out, tmp);
    buf_add(&c->out, "\r\n", 2u);
}

static void add_hdr_num(Client *c, char prefix, long long v) {
    char t[26];
    t[0] = prefix;
    int n = fmt_i64(t + 1, v);
    t[n + 1] = '\r';
    t[n + 2] = '\n';
    buf_add(&c->out, t, (size_t)(n + 3));
}

static void add_long(Client *c, long long v) { add_hdr_num(c, ':', v); }

static void add_bulk(Client *c, const char *s, int len) {
    add_hdr_num(c, '$', (long long)len);
    if (len > 0) buf_add(&c->out, s, (size_t)len);
    buf_add(&c->out, "\r\n", 2u);
}

static void add_bulk_cstr(Client *c, const char *s) { add_bulk(c, s, (int)strlen(s)); }

static void add_null(Client *c) {
    if (c->resp >= 3) add_raw(c, "_\r\n");
    else add_raw(c, "$-1\r\n");
}

static void add_bulk_str(Client *c, CPLUS_NULLABLE const Str *s) {
    if (!s) add_null(c);
    else add_bulk(c, s->p, s->len);
}

static void add_array(Client *c, long long n) { add_hdr_num(c, '*', n); }

static void add_map(Client *c, long long n) {
    if (c->resp >= 3) add_hdr_num(c, '%', n);
    else add_hdr_num(c, '*', n * 2);
}

static void add_set_hdr(Client *c, long long n) {
    if (c->resp >= 3) add_hdr_num(c, '~', n);
    else add_hdr_num(c, '*', n);
}

static void add_push_hdr(Client *c, long long n) {
    if (c->resp >= 3) add_hdr_num(c, '>', n);
    else add_hdr_num(c, '*', n);
}

static void add_null_array(Client *c) {
    if (c->resp >= 3) add_raw(c, "_\r\n");
    else add_raw(c, "*-1\r\n");
}

static void add_double(Client *c, double v) {
    char tmp[64];
    if (c->resp >= 3) {
        if (isinf(v)) snprintf(tmp, sizeof(tmp), "%s", v > 0 ? "inf" : "-inf");
        else snprintf(tmp, sizeof(tmp), "%.17g", v);
        buf_addch(&c->out, ',');
        buf_adds(&c->out, tmp);
        buf_add(&c->out, "\r\n", 2u);
        return;
    }
    fmt_double(tmp, sizeof(tmp), v);
    add_bulk_cstr(c, tmp);
}

static void add_wrongtype(Client *c) {
    add_err(c, "WRONGTYPE Operation against a key holding the wrong kind of value");
}

static void add_nokey(Client *c) { add_err(c, "ERR no such key"); }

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
    CPLUS_NULLABLE DNode *dn = dict_find(g_srv.watchver, kb, (int)strlen(kb));
    if (dn) {
        CPLUS_NULLABLE VerCell *vc = (CPLUS_NULLABLE VerCell *)dn->val;
        if (vc) vc->ver++;
        return;
    }
    CPLUS_NULLABLE VerCell *vc = (CPLUS_NULLABLE VerCell *)malloc(sizeof(VerCell));
    if (!vc) return;
    vc->ver = 1;
    dict_put(g_srv.watchver, kb, (int)strlen(kb), (void *)vc);
}

static long long key_version(int dbid, const char *key, int klen) {
    if (!g_srv.watchver) return 0;
    char kb[600];
    watchkey(dbid, key, klen, kb, (int)sizeof(kb));
    CPLUS_NULLABLE DNode *dn = dict_find(g_srv.watchver, kb, (int)strlen(kb));
    if (!dn) return 0;
    CPLUS_NULLABLE VerCell *vc = (CPLUS_NULLABLE VerCell *)dn->val;
    return vc ? vc->ver : 0;
}

/* ------------------------------------------------------------------ */
/* AOF and snapshot hooks (implemented in the persistence section)     */
/* ------------------------------------------------------------------ */

static void aof_append_raw(const char *data, size_t len);
static void aof_maybe_sync(void);
static int persist_save_rdb(const char *why);
static int persist_load_all(void);
static void aof_rewrite(void);
static void propagate_command(Client *c, int argc, CPLUS_NULLABLE Str **argv);

static void prop_reset(Client *c) {
    c->prop.len = 0;
    c->prop_argc = 0;
    if (c->prop.p) c->prop.p[0] = 0;
}

static void prop_arg(Client *c, const char *s, int len) {
    c->prop_argc++;
    buf_printf(&c->prop, "$%d\r\n", len);
    if (len > 0) buf_add(&c->prop, s, (size_t)len);
    buf_add(&c->prop, "\r\n", 2u);
}

static void prop_arg_cstr(Client *c, const char *s) { prop_arg(c, s, (int)strlen(s)); }

static void prop_arg_ll(Client *c, long long v) {
    char tmp[32];
    snprintf(tmp, sizeof(tmp), "%lld", v);
    prop_arg(c, tmp, (int)strlen(tmp));
}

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
        buf_init(&tok);
        int ok = 1;
        if (p[i] == '"' || p[i] == '\'') {
            char q = p[i];
            i++;
            while (i < len && p[i] != q) {
                if (p[i] == '\\' && q == '"' && i + 1 < len) {
                    i++;
                    char e = p[i];
                    if (e == 'n') buf_addch(&tok, '\n');
                    else if (e == 'r') buf_addch(&tok, '\r');
                    else if (e == 't') buf_addch(&tok, '\t');
                    else if (e == 'x' && i + 2 < len) {
                        char hx[3];
                        hx[0] = p[i + 1];
                        hx[1] = p[i + 2];
                        hx[2] = 0;
                        int hv = (int)strtol(hx, (CPLUS_NULLABLE char **)0, 16);
                        buf_addch(&tok, (char)hv);
                        i += 2;
                    } else buf_addch(&tok, e);
                } else {
                    buf_addch(&tok, p[i]);
                }
                i++;
            }
            if (i >= len) ok = 0;
            else i++;
            if (i < len && p[i] != ' ' && p[i] != '\t' && p[i] != '\r') ok = 0;
        } else {
            while (i < len && p[i] != ' ' && p[i] != '\t' && p[i] != '\r') {
                buf_addch(&tok, p[i]);
                i++;
            }
        }
        if (!ok) {
            buf_free(&tok);
            for (int k = 0; k < argc; k++) str_free(argv[k]);
            free(argv);
            snprintf(g_perr, sizeof(g_perr), "unbalanced quotes in request");
            return -1;
        }
        CPLUS_NULLABLE Str *s = str_new(tok.p ? tok.p : "", (int)tok.len);
        buf_free(&tok);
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
    c->fd = fd;
    buf_init(&c->in);
    buf_init(&c->out);
    buf_init(&c->prop);
    c->resp = 2;
    c->authenticated = g_srv.requirepass[0] == 0 ? 1 : 0;
    c->id = g_next_client_id++;
    c->db = 0;
    c->name[0] = 0;
    return c;
}

static void client_free(Client *c) {
    if (!c) return;
    for (int i = 0; i < c->qlen; i++) {
        for (int k = 0; k < c->queue[i].argc; k++) str_free(c->queue[i].argv[k]);
        if (c->queue[i].argv) free(c->queue[i].argv);
    }
    if (c->queue) free(c->queue);
    for (int i = 0; i < c->nwatch; i++) free(c->watches[i].key);
    if (c->watches) free(c->watches);
    if (c->subs) dict_free_plain(c->subs);
    for (int i = 0; i < c->npats; i++) str_free(c->pats[i]);
    if (c->pats) free(c->pats);
    buf_free(&c->in);
    buf_free(&c->out);
    buf_free(&c->prop);
    if (c->fd >= 0) close(c->fd);
    free(c);
}

static int client_sub_count(const Client *c) {
    int n = 0;
    if (c->subs) n += c->subs->used;
    n += c->npats;
    return n;
}

static void clients_add(Client *c) {
    if (g_nclients >= g_clients_cap) {
        int nc = g_clients_cap == 0 ? 16 : g_clients_cap * 2;
        CPLUS_NULLABLE Client **nn = (CPLUS_NULLABLE Client **)realloc(g_clients, sizeof(Client *) * (size_t)nc);
        if (!nn) return;
        g_clients = nn;
        g_clients_cap = nc;
    }
    g_clients[g_nclients++] = c;
}

static void clients_remove_at(int idx) {
    if (idx < 0 || idx >= g_nclients) return;
    for (int i = idx; i < g_nclients - 1; i++) g_clients[i] = g_clients[i + 1];
    g_nclients--;
}
/* ------------------------------------------------------------------ */
/* Dispatch                                                            */
/* ------------------------------------------------------------------ */

static Db *cur_db(Client *c) { return db_at(c->db); }

static CPLUS_NULLABLE KeyEntry *lookup_key(Client *c, const Str *k) {
    CPLUS_NULLABLE KeyEntry *e = db_lookup(c->db, cur_db(c), k->p, k->len);
    if (e) g_srv.keyspace_hits++;
    else g_srv.keyspace_misses++;
    return e;
}

static CPLUS_NULLABLE KeyEntry *lookup_key_quiet(Client *c, const Str *k) {
    return db_lookup(c->db, cur_db(c), k->p, k->len);
}

static void monitor_feed(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    int any = 0;
    for (int i = 0; i < g_nclients; i++) {
        if (g_clients[i] && g_clients[i]->is_monitor && g_clients[i] != c) any = 1;
    }
    if (!any) return;
    Buf line;
    buf_init(&line);
    buf_printf(&line, "+%lld.%06lld [%d %s]", now_sec(), (long long)(now_ms() % 1000LL) * 1000LL, c->db, c->name[0] ? c->name : "client");
    for (int i = 0; i < argc; i++) {
        buf_adds(&line, " \"");
        for (int k = 0; k < argv[i]->len; k++) {
            char ch = argv[i]->p[k];
            if (ch == '"' || ch == '\\') buf_addch(&line, '\\');
            if (ch == '\n' || ch == '\r') buf_addch(&line, ' ');
            else buf_addch(&line, ch);
        }
        buf_addch(&line, '"');
    }
    buf_add(&line, "\r\n", 2u);
    for (int i = 0; i < g_nclients; i++) {
        Client *m = g_clients[i];
        if (m && m->is_monitor && m != c) buf_add(&m->out, line.p, line.len);
    }
    buf_free(&line);
}

static void queue_command(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    if (c->qlen >= c->qcap) {
        int nc = c->qcap == 0 ? 8 : c->qcap * 2;
        CPLUS_NULLABLE QCmd *nq = (CPLUS_NULLABLE QCmd *)realloc(c->queue, sizeof(QCmd) * (size_t)nc);
        if (!nq) return;
        c->queue = nq;
        c->qcap = nc;
    }
    CPLUS_NULLABLE Str **copy = (CPLUS_NULLABLE Str **)calloc((size_t)argc, sizeof(Str *));
    if (!copy) return;
    for (int i = 0; i < argc; i++) copy[i] = str_dup(argv[i]);
    c->queue[c->qlen].argc = argc;
    c->queue[c->qlen].argv = copy;
    c->qlen++;
}

static void queue_clear(Client *c) {
    for (int i = 0; i < c->qlen; i++) {
        for (int k = 0; k < c->queue[i].argc; k++) str_free(c->queue[i].argv[k]);
        if (c->queue[i].argv) free(c->queue[i].argv);
    }
    c->qlen = 0;
}

static void watches_clear(Client *c) {
    for (int i = 0; i < c->nwatch; i++) free(c->watches[i].key);
    c->nwatch = 0;
}

static int is_subscribed_mode_blocked(const Cmd *cmd) {
    if (cmd->flags & CMD_SUBOK) return 0;
    return 1;
}

static void dispatch(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    CPLUS_NULLABLE const Cmd *cmd = cmd_lookup(argv[0]->p, argv[0]->len);
    if (!cmd) {
        Buf eb;
        buf_init(&eb);
        buf_adds(&eb, "ERR unknown command '");
        buf_add(&eb, argv[0]->p, (size_t)argv[0]->len > 64u ? 64u : (size_t)argv[0]->len);
        buf_adds(&eb, "', with args beginning with: ");
        for (int i = 1; i < argc && i < 4; i++) {
            buf_addch(&eb, '\'');
            buf_add(&eb, argv[i]->p, (size_t)argv[i]->len > 32 ? 32u : (size_t)argv[i]->len);
            buf_adds(&eb, "' ");
        }
        char msg[256];
        snprintf(msg, sizeof(msg), "%.250s", eb.p ? eb.p : "ERR unknown command");
        add_err(c, "%s", msg);
        buf_free(&eb);
        if (c->in_multi) c->multi_dirty = 1;
        return;
    }
    if (cmd->arity > 0 && argc != cmd->arity) {
        add_err(c, "ERR wrong number of arguments for '%s' command", cmd->name);
        if (c->in_multi) c->multi_dirty = 1;
        return;
    }
    if (cmd->arity < 0 && argc < -cmd->arity) {
        add_err(c, "ERR wrong number of arguments for '%s' command", cmd->name);
        if (c->in_multi) c->multi_dirty = 1;
        return;
    }
    if (!c->authenticated && !(cmd->flags & CMD_ADMIN) && strcmp(cmd->name, "auth") != 0 &&
        strcmp(cmd->name, "hello") != 0 && strcmp(cmd->name, "quit") != 0 && strcmp(cmd->name, "reset") != 0) {
        add_err(c, "NOAUTH Authentication required.");
        return;
    }
    if (c->in_multi && (cmd->flags & CMD_NOMULTI)) {
        int allowed = strcmp(cmd->name, "multi") == 0 || strcmp(cmd->name, "exec") == 0 ||
                      strcmp(cmd->name, "discard") == 0 || strcmp(cmd->name, "watch") == 0 ||
                      strcmp(cmd->name, "quit") == 0 || strcmp(cmd->name, "reset") == 0;
        if (!allowed) {
            add_err(c, "ERR %s is not allowed in transactions", cmd->name);
            return;
        }
    }
    if (c->in_multi && !(cmd->flags & CMD_NOMULTI)) {
        queue_command(c, argc, argv);
        add_simple(c, "QUEUED");
        return;
    }
    if (c->resp == 2 && client_sub_count(c) > 0 && is_subscribed_mode_blocked(cmd)) {
        add_err(c, "ERR Can't execute '%s': only (P|S)SUBSCRIBE / (P|S)UNSUBSCRIBE / PING / QUIT / RESET are allowed in this context", cmd->name);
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
                    aof_append_raw(hdr, (size_t)hn);
                }
                aof_append_raw(c->prop.p, c->prop.len);
            } else propagate_command(c, argc, argv);
        }
    }
    prop_reset(c);
    c->no_prop = 0;
    if (r == 1) c->close_after = 1;
}

static void process_input(Client *c) {
    for (;;) {
        if (c->close_after) break;
        size_t off = 0;
        while (off < c->in.len && (c->in.p[off] == '\r' || c->in.p[off] == '\n')) off++;
        if (off > 0) buf_consume(&c->in, off);
        if (c->in.len == 0) break;
        int argc = 0;
        CPLUS_NULLABLE Str **argv = (CPLUS_NULLABLE Str **)0;
        size_t consumed = 0;
        int st = parse_command(c->in.p, c->in.len, &consumed, &argc, &argv);
        if (st == 0) break;
        if (st < 0) {
            add_err(c, "ERR Protocol error: %s", g_perr);
            c->close_after = 1;
            break;
        }
        buf_consume(&c->in, consumed);
        if (argc <= 0) {
            if (argv) free(argv);
            continue;
        }
        if (!c->loading) monitor_feed(c, argc, argv);
        dispatch(c, argc, argv);
        for (int i = 0; i < argc; i++) str_free(argv[i]);
        free(argv);
        if (c->out.len > 64u * 1024u * 1024u) break;
    }
}

/* ------------------------------------------------------------------ */
/* Generic key commands                                                */
/* ------------------------------------------------------------------ */

static int cmd_del(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    long long n = 0;
    for (int i = 1; i < argc; i++) n += db_delete(c->db, cur_db(c), argv[i]->p, argv[i]->len);
    if (n == 0) c->no_prop = 1;
    add_long(c, n);
    return 0;
}

static int cmd_exists(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    long long n = 0;
    for (int i = 1; i < argc; i++) {
        if (lookup_key(c, argv[i])) n++;
    }
    add_long(c, n);
    return 0;
}

static int cmd_type(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (!e) add_simple(c, "none");
    else add_simple(c, type_name(e->type));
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
    add_array(c, n);
    e = db->head;
    while (e) {
        if (!(e->expire_at != 0 && e->expire_at <= t) && glob_match_len(argv[1]->p, argv[1]->len, e->key, e->klen)) add_bulk(c, e->key, e->klen);
        e = e->lnext;
    }
    return 0;
}

static int cmd_randomkey(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    (void)argv;
    Db *db = cur_db(c);
    if (db->used == 0) {
        add_null(c);
        return 0;
    }
    int pick = (int)(rand() % db->used);
    CPLUS_NULLABLE KeyEntry *e = db->head;
    int i = 0;
    while (e && i < pick) {
        e = e->lnext;
        i++;
    }
    if (!e) add_null(c);
    else add_bulk(c, e->key, e->klen);
    return 0;
}

static int cmd_touch(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    long long n = 0;
    for (int i = 1; i < argc; i++) {
        if (lookup_key(c, argv[i])) n++;
    }
    c->no_prop = 1;
    add_long(c, n);
    return 0;
}

static int cmd_rename(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    int nx = str_eq_ci(argv[0], "RENAMENX");
    (void)argc;
    Db *db = cur_db(c);
    CPLUS_NULLABLE KeyEntry *src = lookup_key(c, argv[1]);
    if (!src) {
        add_nokey(c);
        return 0;
    }
    int same = str_eqs(argv[1], argv[2]);
    if (same) {
        if (nx) add_long(c, 0);
        else add_ok(c);
        c->no_prop = 1;
        return 0;
    }
    CPLUS_NULLABLE KeyEntry *dst = lookup_key(c, argv[2]);
    if (dst && nx) {
        add_long(c, 0);
        c->no_prop = 1;
        return 0;
    }
    Obj *o = src->o;
    long long exp = src->expire_at;
    int type = src->type;
    src->o = (CPLUS_NULLABLE Obj *)0;
    db_delete_entry(c->db, db, src);
    if (dst) db_delete_entry(c->db, db, dst);
    int wt = 0;
    CPLUS_NULLABLE KeyEntry *ne = db_add(c->db, db, argv[2]->p, argv[2]->len, type, o, &wt);
    if (ne) {
        db_set_expire(db, ne, exp);
        signal_modified(c->db, argv[2]->p, argv[2]->len);
    }
    if (nx) add_long(c, 1);
    else add_ok(c);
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
        for (int i = 0; i < o->l->len; i++) list_push_tail(n->l, str_dup(list_at(o->l, i)));
    } else if (o->type == OBJ_HASH) {
        n->h = dict_new();
        for (int i = 0; i < o->h->nbuckets; i++) {
            CPLUS_NULLABLE DNode *dn = o->h->buckets[i];
            while (dn) {
                CPLUS_NULLABLE Str *v = (CPLUS_NULLABLE Str *)dn->val;
                dict_put(n->h, dn->key, dn->klen, (void *)str_dup(v));
                dn = dn->next;
            }
        }
    } else if (o->type == OBJ_SET) {
        n->set = dict_new();
        for (int i = 0; i < o->set->nbuckets; i++) {
            CPLUS_NULLABLE DNode *dn = o->set->buckets[i];
            while (dn) {
                dict_put(n->set, dn->key, dn->klen, (void *)0);
                dn = dn->next;
            }
        }
    } else if (o->type == OBJ_ZSET) {
        n->z = zset_new();
        for (int i = 0; i < o->z->d->nbuckets; i++) {
            CPLUS_NULLABLE DNode *dn = o->z->d->buckets[i];
            while (dn) {
                CPLUS_NULLABLE ZNode *zn = (CPLUS_NULLABLE ZNode *)dn->val;
                if (zn) zset_add(n->z, dn->key, dn->klen, zn->score);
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
                add_err(c, "ERR syntax error");
                return 0;
            }
            long long v = 0;
            if (!parse_ll(argv[++i]->p, &v)) {
                add_err(c, "ERR value is not an integer or out of range");
                return 0;
            }
            if (v < 0 || v >= g_srv.ndbs) {
                add_err(c, "ERR DB index is out of range");
                return 0;
            }
            dstdb = (int)v;
        } else {
            add_err(c, "ERR syntax error");
            return 0;
        }
    }
    CPLUS_NULLABLE KeyEntry *src = lookup_key(c, argv[1]);
    if (!src) {
        add_long(c, 0);
        c->no_prop = 1;
        return 0;
    }
    if (dstdb == c->db && str_eqs(argv[1], argv[2])) {
        add_err(c, "ERR source and destination objects are the same");
        return 0;
    }
    CPLUS_NULLABLE KeyEntry *dst = db_lookup(dstdb, db_at(dstdb), argv[2]->p, argv[2]->len);
    if (dst && !replace) {
        add_long(c, 0);
        c->no_prop = 1;
        return 0;
    }
    if (dst) db_delete_entry(dstdb, db_at(dstdb), dst);
    int wt = 0;
    CPLUS_NULLABLE KeyEntry *ne = db_add(dstdb, db_at(dstdb), argv[2]->p, argv[2]->len, src->type, obj_dup(src->o), &wt);
    if (ne) db_set_expire(db_at(dstdb), ne, src->expire_at);
    add_long(c, 1);
    c->no_prop = 1;
    return 0;
}

/* EXPIRE / PEXPIRE / EXPIREAT / PEXPIREAT [NX|XX|GT|LT] */
static int expire_generic(Client *c, CPLUS_NULLABLE Str **argv, int argc, int unit_ms, int absolute) {
    Db *db = cur_db(c);
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    long long v = 0;
    if (!parse_ll(argv[2]->p, &v)) {
        add_err(c, "ERR value is not an integer or out of range");
        return 0;
    }
    int nx = 0, xx = 0, gt = 0, lt = 0;
    for (int i = 3; i < argc; i++) {
        if (str_eq_ci(argv[i], "NX")) nx = 1;
        else if (str_eq_ci(argv[i], "XX")) xx = 1;
        else if (str_eq_ci(argv[i], "GT")) gt = 1;
        else if (str_eq_ci(argv[i], "LT")) lt = 1;
        else {
            add_err(c, "ERR Unsupported option %s", argv[i]->p);
            return 0;
        }
    }
    if (nx && (xx || gt || lt)) {
        add_err(c, "ERR NX and XX, GT or LT options at the same time are not compatible");
        return 0;
    }
    if (gt && lt) {
        add_err(c, "ERR GT and LT options at the same time are not compatible");
        return 0;
    }
    if (v > LLONG_MAX / 1000LL - 2LL) {
        add_err(c, "ERR invalid expire time in '%s' command", argv[0]->p);
        return 0;
    }
    if (!e) {
        add_long(c, 0);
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
        add_long(c, 0);
        c->no_prop = 1;
        return 0;
    }
    prop_reset(c);
    if (when <= now) {
        db_delete_entry(c->db, db, e);
        prop_arg_cstr(c, "DEL");
        prop_arg(c, argv[1]->p, argv[1]->len);
    } else {
        db_set_expire(db, e, when);
        prop_arg_cstr(c, "PEXPIREAT");
        prop_arg(c, argv[1]->p, argv[1]->len);
        prop_arg_ll(c, when);
        signal_modified(c->db, argv[1]->p, argv[1]->len);
    }
    add_long(c, 1);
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
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (!e) {
        add_long(c, -2);
        return 0;
    }
    if (e->expire_at == 0) {
        add_long(c, -1);
        return 0;
    }
    long long v = e->expire_at;
    if (ms) {
        if (!absolute) v = v - now_ms();
    } else {
        if (absolute) v = v / 1000LL;
        else v = (v - now_ms() + 500LL) / 1000LL;
    }
    add_long(c, v);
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
    (void)argc;
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (!e || e->expire_at == 0) {
        add_long(c, 0);
        c->no_prop = 1;
        return 0;
    }
    db_set_expire(cur_db(c), e, 0);
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    add_long(c, 1);
    return 0;
}

static int cmd_object(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    if (argc >= 2 && str_eq_ci(argv[1], "HELP")) {
        add_array(c, 3);
        add_simple(c, "OBJECT <subcommand> [<arg> ...]. Subcommands are:");
        add_simple(c, "ENCODING <key> -- Return the kind of internal representation used to store the value.");
        add_simple(c, "HELP -- Print this help.");
        return 0;
    }
    if (argc >= 3 && str_eq_ci(argv[1], "ENCODING")) {
        CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[2]);
        if (!e) {
            add_err(c, "ERR no such key");
            return 0;
        }
        const char *enc = "raw";
        if (e->type == OBJ_STRING) enc = e->o->s->len <= 44 ? "embstr" : "raw";
        else if (e->type == OBJ_LIST) enc = "quicklist";
        else if (e->type == OBJ_HASH || e->type == OBJ_SET) enc = e->o->h && e->o->h->used < 128 ? "listpack" : "hashtable";
        else if (e->type == OBJ_ZSET) enc = "skiplist";
        add_bulk_cstr(c, enc);
        return 0;
    }
    add_err(c, "ERR Unknown subcommand or wrong number of arguments for '%s'. Try OBJECT HELP.", argc >= 2 ? argv[1]->p : "");
    return 0;
}

/* ------------------------------------------------------------------ */
/* String commands                                                     */
/* ------------------------------------------------------------------ */

static int cmd_get(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (!e) {
        add_null(c);
        return 0;
    }
    if (e->type != OBJ_STRING) {
        add_wrongtype(c);
        return 0;
    }
    add_bulk(c, e->o->s->p, e->o->s->len);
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
                add_err(c, "ERR syntax error");
                return 0;
            }
            keepttl = 1;
        } else if (str_eq_ci(a, "EX") || str_eq_ci(a, "PX") || str_eq_ci(a, "EXAT") || str_eq_ci(a, "PXAT")) {
            if (have_exp || keepttl || i + 1 >= argc) {
                add_err(c, "ERR syntax error");
                return 0;
            }
            int mode = 0;
            if (str_eq_ci(a, "PX")) mode = 1;
            else if (str_eq_ci(a, "EXAT")) mode = 2;
            else if (str_eq_ci(a, "PXAT")) mode = 3;
            long long v = 0;
            if (!parse_ll(argv[++i]->p, &v)) {
                add_err(c, "ERR value is not an integer or out of range");
                return 0;
            }
            if (v <= 0) {
                add_err(c, "ERR invalid expire time in 'set' command");
                return 0;
            }
            if (mode == 0) expire_ms = now_ms() + v * 1000LL;
            else if (mode == 1) expire_ms = now_ms() + v;
            else if (mode == 2) expire_ms = v * 1000LL;
            else expire_ms = v;
            have_exp = 1;
        } else {
            add_err(c, "ERR syntax error");
            return 0;
        }
    }
    if (nx && xx) {
        add_err(c, "ERR syntax error");
        return 0;
    }
    Db *db = cur_db(c);
    CPLUS_NULLABLE KeyEntry *e = lookup_key_quiet(c, argv[1]);
    if (get && e && e->type != OBJ_STRING) {
        add_wrongtype(c);
        return 0;
    }
    int setit = 1;
    if (nx && e) setit = 0;
    if (xx && !e) setit = 0;
    if (!setit) {
        c->no_prop = 1;
        if (get && e && e->o->s) add_bulk(c, e->o->s->p, e->o->s->len);
        else add_null(c);
        return 0;
    }
    CPLUS_NULLABLE Str *old = (CPLUS_NULLABLE Str *)0;
    if (e) {
        if (get) old = str_dup(e->o->s);
        str_assign(e->o->s, argv[2]->p, argv[2]->len);
        if (!keepttl) db_set_expire(db, e, have_exp ? expire_ms : 0);
    } else {
        int wt = 0;
        CPLUS_NULLABLE Obj *o = obj_new_string(argv[2]->p, argv[2]->len);
        e = db_add(c->db, db, argv[1]->p, argv[1]->len, OBJ_STRING, o, &wt);
        if (have_exp && e) db_set_expire(db, e, expire_ms);
    }
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    prop_reset(c);
    prop_arg_cstr(c, "SET");
    prop_arg(c, argv[1]->p, argv[1]->len);
    prop_arg(c, argv[2]->p, argv[2]->len);
    if (have_exp) {
        prop_arg_cstr(c, "PXAT");
        prop_arg_ll(c, expire_ms);
    } else if (keepttl) {
        prop_arg_cstr(c, "KEEPTTL");
    }
    if (get) add_bulk_str(c, old);
    else add_ok(c);
    g_str_free(old);
    return 0;
}

static int cmd_setnx(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    Db *db = cur_db(c);
    if (lookup_key_quiet(c, argv[1])) {
        add_long(c, 0);
        c->no_prop = 1;
        return 0;
    }
    int wt = 0;
    db_add(c->db, db, argv[1]->p, argv[1]->len, OBJ_STRING, obj_new_string(argv[2]->p, argv[2]->len), &wt);
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    add_long(c, 1);
    return 0;
}

static int cmd_setex(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    int ms = str_eq_ci(argv[0], "PSETEX");
    (void)argc;
    long long v = 0;
    if (!parse_ll(argv[2]->p, &v)) {
        add_err(c, "ERR value is not an integer or out of range");
        return 0;
    }
    if (v <= 0) {
        add_err(c, "ERR invalid expire time in '%s' command", argv[0]->p);
        return 0;
    }
    long long when = now_ms() + (ms ? v : v * 1000LL);
    Db *db = cur_db(c);
    CPLUS_NULLABLE KeyEntry *e = lookup_key_quiet(c, argv[1]);
    if (e) {
        if (e->type != OBJ_STRING) {
            add_wrongtype(c);
            return 0;
        }
        str_assign(e->o->s, argv[3]->p, argv[3]->len);
        db_set_expire(db, e, when);
    } else {
        int wt = 0;
        e = db_add(c->db, db, argv[1]->p, argv[1]->len, OBJ_STRING, obj_new_string(argv[3]->p, argv[3]->len), &wt);
        if (e) db_set_expire(db, e, when);
    }
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    prop_reset(c);
    prop_arg_cstr(c, "SET");
    prop_arg(c, argv[1]->p, argv[1]->len);
    prop_arg(c, argv[3]->p, argv[3]->len);
    prop_arg_cstr(c, "PXAT");
    prop_arg_ll(c, when);
    add_ok(c);
    return 0;
}

static int cmd_getset(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    Db *db = cur_db(c);
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (e && e->type != OBJ_STRING) {
        add_wrongtype(c);
        return 0;
    }
    CPLUS_NULLABLE Str *old = e ? str_dup(e->o->s) : (CPLUS_NULLABLE Str *)0;
    if (e) {
        str_assign(e->o->s, argv[2]->p, argv[2]->len);
        db_set_expire(db, e, 0);
    } else {
        int wt = 0;
        db_add(c->db, db, argv[1]->p, argv[1]->len, OBJ_STRING, obj_new_string(argv[2]->p, argv[2]->len), &wt);
    }
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    add_bulk_str(c, old);
    g_str_free(old);
    return 0;
}

static int cmd_getdel(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (!e) {
        add_null(c);
        c->no_prop = 1;
        return 0;
    }
    if (e->type != OBJ_STRING) {
        add_wrongtype(c);
        return 0;
    }
    add_bulk(c, e->o->s->p, e->o->s->len);
    db_delete_entry(c->db, cur_db(c), e);
    return 0;
}

static int cmd_getex(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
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
            add_err(c, "ERR syntax error");
            return 0;
        }
        long long v = 0;
        if (!parse_ll(argv[++i]->p, &v)) {
            add_err(c, "ERR value is not an integer or out of range");
            return 0;
        }
        if (v <= 0) {
            add_err(c, "ERR invalid expire time in 'getex' command");
            return 0;
        }
        if (mode == 0) when = now_ms() + v * 1000LL;
        else if (mode == 1) when = now_ms() + v;
        else if (mode == 2) when = v * 1000LL;
        else when = v;
        have_exp = 1;
    }
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (!e) {
        add_null(c);
        c->no_prop = 1;
        return 0;
    }
    if (e->type != OBJ_STRING) {
        add_wrongtype(c);
        return 0;
    }
    add_bulk(c, e->o->s->p, e->o->s->len);
    if (have_exp || persist) {
        prop_reset(c);
        if (persist) {
            db_set_expire(cur_db(c), e, 0);
            prop_arg_cstr(c, "PERSIST");
            prop_arg(c, argv[1]->p, argv[1]->len);
        } else {
            if (when <= now_ms()) {
                db_delete_entry(c->db, cur_db(c), e);
                prop_arg_cstr(c, "DEL");
                prop_arg(c, argv[1]->p, argv[1]->len);
            } else {
                db_set_expire(cur_db(c), e, when);
                prop_arg_cstr(c, "PEXPIREAT");
                prop_arg(c, argv[1]->p, argv[1]->len);
                prop_arg_ll(c, when);
            }
        }
    }
    return 0;
}

static int cmd_mget(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    add_array(c, argc - 1);
    for (int i = 1; i < argc; i++) {
        CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[i]);
        if (!e || e->type != OBJ_STRING) add_null(c);
        else add_bulk(c, e->o->s->p, e->o->s->len);
    }
    return 0;
}

static int cmd_mset(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    if ((argc - 1) % 2 != 0) {
        add_err(c, "ERR wrong number of arguments for MSET");
        return 0;
    }
    Db *db = cur_db(c);
    for (int i = 1; i < argc; i += 2) {
        CPLUS_NULLABLE KeyEntry *e = lookup_key_quiet(c, argv[i]);
        if (e) {
            if (e->type != OBJ_STRING) {
                add_wrongtype(c);
                return 0;
            }
            str_assign(e->o->s, argv[i + 1]->p, argv[i + 1]->len);
            db_set_expire(db, e, 0);
        } else {
            int wt = 0;
            db_add(c->db, db, argv[i]->p, argv[i]->len, OBJ_STRING, obj_new_string(argv[i + 1]->p, argv[i + 1]->len), &wt);
        }
        signal_modified(c->db, argv[i]->p, argv[i]->len);
    }
    add_ok(c);
    return 0;
}

static int cmd_msetnx(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    if ((argc - 1) % 2 != 0) {
        add_err(c, "ERR wrong number of arguments for MSETNX");
        return 0;
    }
    for (int i = 1; i < argc; i += 2) {
        if (lookup_key_quiet(c, argv[i])) {
            add_long(c, 0);
            c->no_prop = 1;
            return 0;
        }
    }
    Db *db = cur_db(c);
    for (int i = 1; i < argc; i += 2) {
        int wt = 0;
        db_add(c->db, db, argv[i]->p, argv[i]->len, OBJ_STRING, obj_new_string(argv[i + 1]->p, argv[i + 1]->len), &wt);
        signal_modified(c->db, argv[i]->p, argv[i]->len);
    }
    add_long(c, 1);
    return 0;
}

static int incr_generic(Client *c, int argc, CPLUS_NULLABLE Str **argv, long long incr) {
    (void)argc;
    Db *db = cur_db(c);
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (e && e->type != OBJ_STRING) {
        add_wrongtype(c);
        return 0;
    }
    long long cur = 0;
    if (e) {
        if (!parse_ll(e->o->s->p, &cur)) {
            add_err(c, "ERR value is not an integer or out of range");
            return 0;
        }
    }
    if ((incr > 0 && cur > LLONG_MAX - incr) || (incr < 0 && cur < LLONG_MIN - incr)) {
        add_err(c, "ERR increment or decrement would overflow");
        return 0;
    }
    long long nv = cur + incr;
    char buf[32];
    int n = snprintf(buf, sizeof(buf), "%lld", nv);
    long long exp = e ? e->expire_at : 0;
    if (e) {
        str_assign(e->o->s, buf, n);
    } else {
        int wt = 0;
        e = db_add(c->db, db, argv[1]->p, argv[1]->len, OBJ_STRING, obj_new_string(buf, n), &wt);
    }
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    prop_reset(c);
    prop_arg_cstr(c, "SET");
    prop_arg(c, argv[1]->p, argv[1]->len);
    prop_arg(c, buf, n);
    if (exp != 0) {
        prop_arg_cstr(c, "PXAT");
        prop_arg_ll(c, exp);
    }
    add_long(c, nv);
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
        add_err(c, "ERR value is not an integer or out of range");
        return 0;
    }
    return incr_generic(c, argc, argv, v);
}

static int cmd_decrby(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    long long v = 0;
    if (!parse_ll(argv[2]->p, &v)) {
        add_err(c, "ERR value is not an integer or out of range");
        return 0;
    }
    if (v == LLONG_MIN) {
        add_err(c, "ERR decrement would overflow");
        return 0;
    }
    return incr_generic(c, argc, argv, -v);
}

static int cmd_incrbyfloat(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    double incr = 0;
    if (!parse_double(argv[2]->p, &incr)) {
        add_err(c, "ERR value is not a valid float");
        return 0;
    }
    Db *db = cur_db(c);
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (e && e->type != OBJ_STRING) {
        add_wrongtype(c);
        return 0;
    }
    double cur = 0;
    if (e) {
        if (!parse_double(e->o->s->p, &cur)) {
            add_err(c, "ERR value is not a valid float");
            return 0;
        }
    }
    double nv = cur + incr;
    if (isinf(nv) || isnan(nv)) {
        add_err(c, "ERR increment would produce NaN or Infinity");
        return 0;
    }
    char buf[64];
    double_to_str(buf, sizeof(buf), nv);
    long long exp = e ? e->expire_at : 0;
    if (e) str_assign(e->o->s, buf, (int)strlen(buf));
    else {
        int wt = 0;
        e = db_add(c->db, db, argv[1]->p, argv[1]->len, OBJ_STRING, obj_new_string(buf, (int)strlen(buf)), &wt);
    }
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    prop_reset(c);
    prop_arg_cstr(c, "SET");
    prop_arg(c, argv[1]->p, argv[1]->len);
    prop_arg(c, buf, (int)strlen(buf));
    if (exp != 0) {
        prop_arg_cstr(c, "PXAT");
        prop_arg_ll(c, exp);
    }
    add_bulk_cstr(c, buf);
    return 0;
}

static int cmd_append(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    Db *db = cur_db(c);
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (e && e->type != OBJ_STRING) {
        add_wrongtype(c);
        return 0;
    }
    if (!e) {
        int wt = 0;
        e = db_add(c->db, db, argv[1]->p, argv[1]->len, OBJ_STRING, obj_new_string(argv[2]->p, argv[2]->len), &wt);
        if (!e) return 0;
    } else {
        if (e->o->s->len + argv[2]->len > 512 * 1024 * 1024) {
            add_err(c, "ERR string exceeds maximum allowed size (proto-max-bulk-len)");
            return 0;
        }
        str_cat(e->o->s, argv[2]->p, argv[2]->len);
    }
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    add_long(c, e->o->s->len);
    return 0;
}

static int cmd_strlen(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (!e) {
        add_long(c, 0);
        return 0;
    }
    if (e->type != OBJ_STRING) {
        add_wrongtype(c);
        return 0;
    }
    add_long(c, e->o->s->len);
    return 0;
}

static int cmd_getrange(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    long long start = 0, end = 0;
    if (!parse_ll(argv[2]->p, &start) || !parse_ll(argv[3]->p, &end)) {
        add_err(c, "ERR value is not an integer or out of range");
        return 0;
    }
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (!e) {
        add_bulk(c, "", 0);
        return 0;
    }
    if (e->type != OBJ_STRING) {
        add_wrongtype(c);
        return 0;
    }
    int len = e->o->s->len;
    if (start < 0) start += len;
    if (end < 0) end += len;
    if (start < 0) start = 0;
    if (end >= len) end = len - 1;
    if (start > end || len == 0 || start >= len) {
        add_bulk(c, "", 0);
        return 0;
    }
    int n = (int)(end - start + 1);
    add_bulk(c, e->o->s->p + start, n);
    return 0;
}

static int cmd_setrange(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    long long off = 0;
    if (!parse_ll(argv[2]->p, &off)) {
        add_err(c, "ERR value is not an integer or out of range");
        return 0;
    }
    if (off < 0) {
        add_err(c, "ERR offset is out of range");
        return 0;
    }
    Db *db = cur_db(c);
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (e && e->type != OBJ_STRING) {
        add_wrongtype(c);
        return 0;
    }
    if (argv[3]->len == 0) {
        add_long(c, e ? e->o->s->len : 0);
        c->no_prop = 1;
        return 0;
    }
    if (off + argv[3]->len > 512LL * 1024LL * 1024LL) {
        add_err(c, "ERR string exceeds maximum allowed size (proto-max-bulk-len)");
        return 0;
    }
    if (!e) {
        int wt = 0;
        e = db_add(c->db, db, argv[1]->p, argv[1]->len, OBJ_STRING, obj_new_string("", 0), &wt);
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
    add_long(c, e->o->s->len);
    return 0;
}

static int cmd_getbit(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    long long off = 0;
    if (!parse_ll(argv[2]->p, &off) || off < 0 || off >= 512LL * 1024LL * 1024LL * 8LL) {
        add_err(c, "ERR bit offset is not an integer or out of range");
        return 0;
    }
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (!e) {
        add_long(c, 0);
        return 0;
    }
    if (e->type != OBJ_STRING) {
        add_wrongtype(c);
        return 0;
    }
    long long bidx = off / 8;
    if (bidx >= e->o->s->len) {
        add_long(c, 0);
        return 0;
    }
    int bit = (e->o->s->p[bidx] >> (7 - (off % 8))) & 1;
    add_long(c, bit);
    return 0;
}

static int cmd_setbit(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    long long off = 0, bit = 0;
    if (!parse_ll(argv[2]->p, &off) || off < 0 || off >= 512LL * 1024LL * 1024LL * 8LL) {
        add_err(c, "ERR bit offset is not an integer or out of range");
        return 0;
    }
    if (!parse_ll(argv[3]->p, &bit) || (bit != 0 && bit != 1)) {
        add_err(c, "ERR bit is not an integer or out of range");
        return 0;
    }
    Db *db = cur_db(c);
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (e && e->type != OBJ_STRING) {
        add_wrongtype(c);
        return 0;
    }
    int need = (int)(off / 8) + 1;
    if (!e) {
        int wt = 0;
        e = db_add(c->db, db, argv[1]->p, argv[1]->len, OBJ_STRING, obj_new_string("", 0), &wt);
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
    add_long(c, oldbit);
    return 0;
}

static int cmd_bitcount(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (!e) {
        add_long(c, 0);
        return 0;
    }
    if (e->type != OBJ_STRING) {
        add_wrongtype(c);
        return 0;
    }
    int len = e->o->s->len;
    long long start = 0, end = len - 1;
    int have_range = argc >= 4;
    if (have_range) {
        if (!parse_ll(argv[2]->p, &start) || !parse_ll(argv[3]->p, &end)) {
            add_err(c, "ERR value is not an integer or out of range");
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
    add_long(c, cnt);
    return 0;
}

static int cmd_bitop(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    int op = -1;
    if (str_eq_ci(argv[1], "AND")) op = 0;
    else if (str_eq_ci(argv[1], "OR")) op = 1;
    else if (str_eq_ci(argv[1], "XOR")) op = 2;
    else if (str_eq_ci(argv[1], "NOT")) op = 3;
    else {
        add_err(c, "ERR syntax error");
        return 0;
    }
    if (op == 3 && argc != 4) {
        add_err(c, "ERR BITOP NOT must be called with a single source key.");
        return 0;
    }
    int nkeys = argc - 3;
    int maxlen = 0;
    for (int i = 0; i < nkeys; i++) {
        CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[3 + i]);
        if (e && e->type != OBJ_STRING) {
            add_wrongtype(c);
            return 0;
        }
        if (e && e->o->s->len > maxlen) maxlen = e->o->s->len;
    }
    if (maxlen == 0) {
        db_delete(c->db, cur_db(c), argv[2]->p, argv[2]->len);
        add_long(c, 0);
        return 0;
    }
    CPLUS_NULLABLE Str *bitout = str_new("", 0);
    for (int i = 0; i < maxlen; i++) {
        char acc = 0;
        for (int k = 0; k < nkeys; k++) {
            CPLUS_NULLABLE KeyEntry *e = lookup_key_quiet(c, argv[3 + k]);
            char b = (e && i < e->o->s->len) ? e->o->s->p[i] : 0;
            if (k == 0) acc = b;
            else if (op == 0) acc = byte_char((unsigned)(unsigned char)acc & (unsigned)(unsigned char)b);
            else if (op == 1) acc = byte_char((unsigned)(unsigned char)acc | (unsigned)(unsigned char)b);
            else if (op == 2) acc = byte_char((unsigned)(unsigned char)acc ^ (unsigned)(unsigned char)b);
        }
        if (op == 3) acc = byte_char(~(unsigned)(unsigned char)acc);
        str_cat(bitout, &acc, 1);
    }
    Db *db = cur_db(c);
    CPLUS_NULLABLE KeyEntry *bitdst = lookup_key_quiet(c, argv[2]);
    if (bitdst && bitdst->type != OBJ_STRING) {
        add_wrongtype(c);
    } else {
        if (bitdst) {
            str_assign(bitdst->o->s, bitout->p, bitout->len);
            db_set_expire(db, bitdst, 0);
        } else {
            int wt = 0;
            db_add(c->db, db, argv[2]->p, argv[2]->len, OBJ_STRING, obj_new_string(bitout->p, bitout->len), &wt);
        }
        signal_modified(c->db, argv[2]->p, argv[2]->len);
        add_long(c, bitout->len);
    }
    g_str_free(bitout);
    return 0;
}
/* ------------------------------------------------------------------ */
/* Shared helpers for key creation                                     */
/* ------------------------------------------------------------------ */

static CPLUS_NULLABLE KeyEntry *entry_create(Client *c, const Str *key, int type) {
    CPLUS_NULLABLE Obj *o = obj_new(type);
    if (!o) return (CPLUS_NULLABLE KeyEntry *)0;
    if (type == OBJ_LIST) o->l = list_new();
    else if (type == OBJ_HASH) o->h = dict_new();
    else if (type == OBJ_SET) o->set = dict_new();
    else if (type == OBJ_ZSET) o->z = zset_new();
    int wt = 0;
    return db_add(c->db, cur_db(c), key->p, key->len, type, o, &wt);
}

/* ------------------------------------------------------------------ */
/* List commands                                                       */
/* ------------------------------------------------------------------ */

static int push_generic(Client *c, int argc, CPLUS_NULLABLE Str **argv, int left, int only_x) {
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (e && e->type != OBJ_LIST) {
        add_wrongtype(c);
        return 0;
    }
    if (!e) {
        if (only_x) {
            add_long(c, 0);
            c->no_prop = 1;
            return 0;
        }
        e = entry_create(c, argv[1], OBJ_LIST);
        if (!e) {
            add_err(c, "ERR out of memory");
            return 0;
        }
    }
    for (int i = 2; i < argc; i++) {
        CPLUS_NULLABLE Str *s = str_dup(argv[i]);
        if (!s) break;
        if (left) list_push_head(e->o->l, s);
        else list_push_tail(e->o->l, s);
    }
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    add_long(c, e->o->l->len);
    return 0;
}

static int cmd_lpush(Client *c, int argc, CPLUS_NULLABLE Str **argv) { return push_generic(c, argc, argv, 1, 0); }
static int cmd_rpush(Client *c, int argc, CPLUS_NULLABLE Str **argv) { return push_generic(c, argc, argv, 0, 0); }
static int cmd_lpushx(Client *c, int argc, CPLUS_NULLABLE Str **argv) { return push_generic(c, argc, argv, 1, 1); }
static int cmd_rpushx(Client *c, int argc, CPLUS_NULLABLE Str **argv) { return push_generic(c, argc, argv, 0, 1); }

static int pop_generic(Client *c, int argc, CPLUS_NULLABLE Str **argv, int left) {
    long long count = 1;
    int have_count = argc >= 3;
    if (have_count) {
        if (!parse_ll(argv[2]->p, &count) || count < 0) {
            add_err(c, "ERR value is out of range, must be positive");
            return 0;
        }
    }
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (e && e->type != OBJ_LIST) {
        add_wrongtype(c);
        return 0;
    }
    if (!e) {
        c->no_prop = 1;
        if (have_count) add_null_array(c);
        else add_null(c);
        return 0;
    }
    List *l = e->o->l;
    long long n = count;
    if (n > l->len) n = l->len;
    if (!have_count) {
        CPLUS_NULLABLE Str *s = left ? list_pop_head(l) : list_pop_tail(l);
        add_bulk_str(c, s);
        g_str_free(s);
    } else {
        add_array(c, n);
        for (long long i = 0; i < n; i++) {
            CPLUS_NULLABLE Str *s = left ? list_pop_head(l) : list_pop_tail(l);
            add_bulk_str(c, s);
            g_str_free(s);
        }
    }
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    if (l->len == 0) db_delete_entry(c->db, cur_db(c), e);
    return 0;
}

static int cmd_lpop(Client *c, int argc, CPLUS_NULLABLE Str **argv) { return pop_generic(c, argc, argv, 1); }
static int cmd_rpop(Client *c, int argc, CPLUS_NULLABLE Str **argv) { return pop_generic(c, argc, argv, 0); }

static int cmd_llen(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (!e) {
        add_long(c, 0);
        return 0;
    }
    if (e->type != OBJ_LIST) {
        add_wrongtype(c);
        return 0;
    }
    add_long(c, e->o->l->len);
    return 0;
}

static int cmd_lrange(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    long long start = 0, stop = 0;
    if (!parse_ll(argv[2]->p, &start) || !parse_ll(argv[3]->p, &stop)) {
        add_err(c, "ERR value is not an integer or out of range");
        return 0;
    }
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (!e) {
        add_array(c, 0);
        return 0;
    }
    if (e->type != OBJ_LIST) {
        add_wrongtype(c);
        return 0;
    }
    List *l = e->o->l;
    if (start < 0) start += l->len;
    if (stop < 0) stop += l->len;
    if (start < 0) start = 0;
    if (stop >= l->len) stop = l->len - 1;
    if (start > stop || start >= l->len) {
        add_array(c, 0);
        return 0;
    }
    long long n = stop - start + 1;
    add_array(c, n);
    for (long long i = start; i <= stop; i++) {
        CPLUS_NULLABLE Str *s = list_at(l, (int)i);
        if (s) add_bulk(c, s->p, s->len);
        else add_null(c);
    }
    return 0;
}

static int cmd_lindex(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    long long idx = 0;
    if (!parse_ll(argv[2]->p, &idx)) {
        add_err(c, "ERR value is not an integer or out of range");
        return 0;
    }
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (!e) {
        add_null(c);
        return 0;
    }
    if (e->type != OBJ_LIST) {
        add_wrongtype(c);
        return 0;
    }
    CPLUS_NULLABLE Str *s = list_at(e->o->l, (int)idx);
    if (!s) add_null(c);
    else add_bulk(c, s->p, s->len);
    return 0;
}

static int cmd_lset(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    long long idx = 0;
    if (!parse_ll(argv[2]->p, &idx)) {
        add_err(c, "ERR value is not an integer or out of range");
        return 0;
    }
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (!e) {
        add_nokey(c);
        return 0;
    }
    if (e->type != OBJ_LIST) {
        add_wrongtype(c);
        return 0;
    }
    List *l = e->o->l;
    long long real = idx < 0 ? idx + l->len : idx;
    if (real < 0 || real >= l->len) {
        add_err(c, "ERR index out of range");
        return 0;
    }
    list_set_at(l, (int)real, str_dup(argv[3]));
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    add_ok(c);
    return 0;
}

static int cmd_lrem(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    long long count = 0;
    if (!parse_ll(argv[2]->p, &count)) {
        add_err(c, "ERR value is not an integer or out of range");
        return 0;
    }
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (!e) {
        add_long(c, 0);
        c->no_prop = 1;
        return 0;
    }
    if (e->type != OBJ_LIST) {
        add_wrongtype(c);
        return 0;
    }
    List *l = e->o->l;
    int n = l->len;
    CPLUS_NULLABLE char *drop = (CPLUS_NULLABLE char *)calloc((size_t)n + 1u, 1u);
    if (!drop) {
        add_err(c, "ERR out of memory");
        return 0;
    }
    long long removed = 0;
    long long limit = count < 0 ? -count : count;
    if (count >= 0) {
        for (int i = 0; i < n; i++) {
            CPLUS_NULLABLE Str *sv = list_at(l, i);
            if (sv && sv->len == argv[3]->len && memcmp(sv->p, argv[3]->p, (size_t)sv->len) == 0 && (count == 0 || removed < limit)) {
                drop[i] = 1;
                removed++;
            }
        }
    } else {
        for (int i = n - 1; i >= 0; i--) {
            CPLUS_NULLABLE Str *sv = list_at(l, i);
            if (sv && sv->len == argv[3]->len && memcmp(sv->p, argv[3]->p, (size_t)sv->len) == 0 && removed < limit) {
                drop[i] = 1;
                removed++;
            }
        }
    }
    List *newnl = list_new();
    for (int i = 0; i < n; i++) {
        if (!drop[i]) list_push_tail(newnl, str_dup(list_at(l, i)));
    }
    int nl_len = newnl->len;
    free(drop);
    g_list_free(l);
    e->o->l = newnl;
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    add_long(c, removed);
    if (nl_len == 0) db_delete_entry(c->db, cur_db(c), e);
    return 0;
}

static int cmd_ltrim(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    long long start = 0, stop = 0;
    if (!parse_ll(argv[2]->p, &start) || !parse_ll(argv[3]->p, &stop)) {
        add_err(c, "ERR value is not an integer or out of range");
        return 0;
    }
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (!e) {
        add_ok(c);
        c->no_prop = 1;
        return 0;
    }
    if (e->type != OBJ_LIST) {
        add_wrongtype(c);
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
        for (long long i = start; i <= stop; i++) list_push_tail(newnl, str_dup(list_at(l, (int)i)));
    }
    int nl_len = newnl->len;
    g_list_free(l);
    e->o->l = newnl;
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    add_ok(c);
    if (nl_len == 0) db_delete_entry(c->db, cur_db(c), e);
    return 0;
}

static int cmd_linsert(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    int before = 0;
    if (str_eq_ci(argv[2], "BEFORE")) before = 1;
    else if (str_eq_ci(argv[2], "AFTER")) before = 0;
    else {
        add_err(c, "ERR syntax error");
        return 0;
    }
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (!e) {
        add_long(c, 0);
        c->no_prop = 1;
        return 0;
    }
    if (e->type != OBJ_LIST) {
        add_wrongtype(c);
        return 0;
    }
    List *l = e->o->l;
    int pos = -1;
    for (int i = 0; i < l->len; i++) {
        CPLUS_NULLABLE Str *s = list_at(l, i);
        if (s && s->len == argv[3]->len && memcmp(s->p, argv[3]->p, (size_t)s->len) == 0) {
            pos = i;
            break;
        }
    }
    if (pos < 0) {
        add_long(c, -1);
        c->no_prop = 1;
        return 0;
    }
    int at = before ? pos : pos + 1;
    List *newnl = list_new();
    for (int i = 0; i < l->len; i++) {
        if (i == at) list_push_tail(newnl, str_dup(argv[4]));
        list_push_tail(newnl, str_dup(list_at(l, i)));
    }
    if (at >= l->len) list_push_tail(newnl, str_dup(argv[4]));
    int nl_len = newnl->len;
    g_list_free(l);
    e->o->l = newnl;
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    add_long(c, nl_len);
    return 0;
}

static int cmd_lpos(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    long long rank = 1, count = -1, maxlen = 0;
    int have_count = 0;
    for (int i = 3; i < argc; i++) {
        if (str_eq_ci(argv[i], "RANK") && i + 1 < argc) {
            if (!parse_ll(argv[++i]->p, &rank)) {
                add_err(c, "ERR value is not an integer or out of range");
                return 0;
            }
            if (rank == 0) {
                add_err(c, "ERR RANK can't be zero: use 1 to start from the first match, 2 from the second ... or use negative to start from the end of the list");
                return 0;
            }
        } else if (str_eq_ci(argv[i], "COUNT") && i + 1 < argc) {
            if (!parse_ll(argv[++i]->p, &count)) {
                add_err(c, "ERR value is not an integer or out of range");
                return 0;
            }
            if (count < 0) {
                add_err(c, "ERR COUNT can't be negative");
                return 0;
            }
            have_count = 1;
        } else if (str_eq_ci(argv[i], "MAXLEN") && i + 1 < argc) {
            if (!parse_ll(argv[++i]->p, &maxlen)) {
                add_err(c, "ERR value is not an integer or out of range");
                return 0;
            }
            if (maxlen < 0) {
                add_err(c, "ERR MAXLEN can't be negative");
                return 0;
            }
        } else {
            add_err(c, "ERR syntax error");
            return 0;
        }
    }
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (e && e->type != OBJ_LIST) {
        add_wrongtype(c);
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
            CPLUS_NULLABLE Str *s = list_at(l, i);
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
        if (nfound == 0) add_null(c);
        else add_long(c, found[0]);
    } else {
        add_array(c, nfound);
        for (int i = 0; i < nfound; i++) add_long(c, found[i]);
    }
    return 0;
}

static int move_generic(Client *c, int argc, CPLUS_NULLABLE Str **argv, int src_side, int dst_side) {
    (void)argc;
    CPLUS_NULLABLE KeyEntry *se = lookup_key(c, argv[1]);
    if (!se) {
        add_null(c);
        c->no_prop = 1;
        return 0;
    }
    if (se->type != OBJ_LIST) {
        add_wrongtype(c);
        return 0;
    }
    CPLUS_NULLABLE KeyEntry *de = lookup_key_quiet(c, argv[2]);
    if (de && de->type != OBJ_LIST) {
        add_wrongtype(c);
        return 0;
    }
    if (se->o->l->len == 0) {
        add_null(c);
        return 0;
    }
    CPLUS_NULLABLE Str *v = src_side ? list_pop_head(se->o->l) : list_pop_tail(se->o->l);
    if (!de) de = entry_create(c, argv[2], OBJ_LIST);
    if (!de || !v) {
        g_str_free(v);
        add_null(c);
        return 0;
    }
    if (dst_side) list_push_head(de->o->l, v);
    else list_push_tail(de->o->l, v);
    add_bulk_str(c, v);
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    signal_modified(c->db, argv[2]->p, argv[2]->len);
    if (se->o->l->len == 0) db_delete_entry(c->db, cur_db(c), se);
    prop_reset(c);
    prop_arg_cstr(c, "LMOVE");
    prop_arg(c, argv[1]->p, argv[1]->len);
    prop_arg(c, argv[2]->p, argv[2]->len);
    prop_arg_cstr(c, src_side ? "LEFT" : "RIGHT");
    prop_arg_cstr(c, dst_side ? "LEFT" : "RIGHT");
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
        add_err(c, "ERR syntax error");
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
        add_err(c, "ERR wrong number of arguments for '%s' command", argv[0]->p);
        return 0;
    }
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (e && e->type != OBJ_HASH) {
        add_wrongtype(c);
        return 0;
    }
    if (!e) {
        e = entry_create(c, argv[1], OBJ_HASH);
        if (!e) return 0;
    }
    long long added = 0;
    for (int i = 2; i < argc; i += 2) {
        added += dict_put(e->o->h, argv[i]->p, argv[i]->len, (void *)str_dup(argv[i + 1]));
    }
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    if (str_eq_ci(argv[0], "HMSET")) add_ok(c);
    else add_long(c, added);
    return 0;
}

static int cmd_hsetnx(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (e && e->type != OBJ_HASH) {
        add_wrongtype(c);
        return 0;
    }
    if (e && dict_find(e->o->h, argv[2]->p, argv[2]->len)) {
        add_long(c, 0);
        c->no_prop = 1;
        return 0;
    }
    if (!e) e = entry_create(c, argv[1], OBJ_HASH);
    if (!e) return 0;
    dict_put(e->o->h, argv[2]->p, argv[2]->len, (void *)str_dup(argv[3]));
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    add_long(c, 1);
    return 0;
}

static int cmd_hget(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (!e) {
        add_null(c);
        return 0;
    }
    if (e->type != OBJ_HASH) {
        add_wrongtype(c);
        return 0;
    }
    CPLUS_NULLABLE DNode *dn = dict_find(e->o->h, argv[2]->p, argv[2]->len);
    if (!dn) add_null(c);
    else add_bulk_str(c, (CPLUS_NULLABLE Str *)dn->val);
    return 0;
}

static int cmd_hmget(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (e && e->type != OBJ_HASH) {
        add_wrongtype(c);
        return 0;
    }
    add_array(c, argc - 2);
    for (int i = 2; i < argc; i++) {
        if (!e) {
            add_null(c);
            continue;
        }
        CPLUS_NULLABLE DNode *dn = dict_find(e->o->h, argv[i]->p, argv[i]->len);
        if (!dn) add_null(c);
        else add_bulk_str(c, (CPLUS_NULLABLE Str *)dn->val);
    }
    return 0;
}

static int cmd_hdel(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (!e) {
        add_long(c, 0);
        c->no_prop = 1;
        return 0;
    }
    if (e->type != OBJ_HASH) {
        add_wrongtype(c);
        return 0;
    }
    long long n = 0;
    for (int i = 2; i < argc; i++) {
        CPLUS_NULLABLE void *v = (CPLUS_NULLABLE void *)0;
        if (dict_del(e->o->h, argv[i]->p, argv[i]->len, &v)) {
            g_str_free((CPLUS_NULLABLE Str *)v);
            n++;
        }
    }
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    add_long(c, n);
    if (e->o->h->used == 0) db_delete_entry(c->db, cur_db(c), e);
    return 0;
}

static int cmd_hexists(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (!e) {
        add_long(c, 0);
        return 0;
    }
    if (e->type != OBJ_HASH) {
        add_wrongtype(c);
        return 0;
    }
    add_long(c, dict_find(e->o->h, argv[2]->p, argv[2]->len) ? 1 : 0);
    return 0;
}

static int cmd_hlen(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (!e) {
        add_long(c, 0);
        return 0;
    }
    if (e->type != OBJ_HASH) {
        add_wrongtype(c);
        return 0;
    }
    add_long(c, e->o->h->used);
    return 0;
}

static int cmd_hstrlen(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (!e) {
        add_long(c, 0);
        return 0;
    }
    if (e->type != OBJ_HASH) {
        add_wrongtype(c);
        return 0;
    }
    CPLUS_NULLABLE DNode *dn = dict_find(e->o->h, argv[2]->p, argv[2]->len);
    if (!dn) add_long(c, 0);
    else add_long(c, ((CPLUS_NULLABLE Str *)dn->val)->len);
    return 0;
}

static int hgetall_generic(Client *c, CPLUS_NULLABLE Str **argv, int mode) {
    /* mode 0 = all, 1 = keys, 2 = values */
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (e && e->type != OBJ_HASH) {
        add_wrongtype(c);
        return 0;
    }
    if (!e) {
        if (mode == 0) add_map(c, 0);
        else add_array(c, 0);
        return 0;
    }
    Dict *h = e->o->h;
    if (mode == 0) add_map(c, h->used);
    else add_array(c, h->used);
    for (int i = 0; i < h->nbuckets; i++) {
        CPLUS_NULLABLE DNode *dn = h->buckets[i];
        while (dn) {
            if (mode == 0 || mode == 1) add_bulk(c, dn->key, dn->klen);
            if (mode == 0) add_bulk_str(c, (CPLUS_NULLABLE Str *)dn->val);
            else if (mode == 2) add_bulk_str(c, (CPLUS_NULLABLE Str *)dn->val);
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
        add_err(c, "ERR value is not an integer or out of range");
        return 0;
    }
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (e && e->type != OBJ_HASH) {
        add_wrongtype(c);
        return 0;
    }
    if (!e) e = entry_create(c, argv[1], OBJ_HASH);
    if (!e) return 0;
    long long cur = 0;
    CPLUS_NULLABLE DNode *dn = dict_find(e->o->h, argv[2]->p, argv[2]->len);
    if (dn) {
        if (!parse_ll(((CPLUS_NULLABLE Str *)dn->val)->p, &cur)) {
            add_err(c, "ERR hash value is not an integer");
            return 0;
        }
    }
    if ((incr > 0 && cur > LLONG_MAX - incr) || (incr < 0 && cur < LLONG_MIN - incr)) {
        add_err(c, "ERR increment or decrement would overflow");
        return 0;
    }
    long long nv = cur + incr;
    char buf[32];
    int n = snprintf(buf, sizeof(buf), "%lld", nv);
    CPLUS_NULLABLE Str *sv = str_new(buf, n);
    dict_put(e->o->h, argv[2]->p, argv[2]->len, (void *)sv);
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    add_long(c, nv);
    return 0;
}

static int cmd_hincrbyfloat(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    double incr = 0;
    if (!parse_double(argv[3]->p, &incr)) {
        add_err(c, "ERR value is not a valid float");
        return 0;
    }
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (e && e->type != OBJ_HASH) {
        add_wrongtype(c);
        return 0;
    }
    if (!e) e = entry_create(c, argv[1], OBJ_HASH);
    if (!e) return 0;
    double cur = 0;
    CPLUS_NULLABLE DNode *dn = dict_find(e->o->h, argv[2]->p, argv[2]->len);
    if (dn) {
        if (!parse_double(((CPLUS_NULLABLE Str *)dn->val)->p, &cur)) {
            add_err(c, "ERR hash value is not a float");
            return 0;
        }
    }
    double nv = cur + incr;
    if (isnan(nv) || isinf(nv)) {
        add_err(c, "ERR increment would produce NaN or Infinity");
        return 0;
    }
    char buf[64];
    double_to_str(buf, sizeof(buf), nv);
    dict_put(e->o->h, argv[2]->p, argv[2]->len, (void *)str_new(buf, (int)strlen(buf)));
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    add_bulk_cstr(c, buf);
    return 0;
}

static int cmd_hrandfield(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    long long count = 1;
    int have_count = argc >= 3;
    int withvalues = 0;
    if (have_count) {
        if (!parse_ll(argv[2]->p, &count)) {
            add_err(c, "ERR value is not an integer or out of range");
            return 0;
        }
        if (argc >= 4) {
            if (str_eq_ci(argv[3], "WITHVALUES")) withvalues = 1;
            else {
                add_err(c, "ERR syntax error");
                return 0;
            }
        }
    }
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (e && e->type != OBJ_HASH) {
        add_wrongtype(c);
        return 0;
    }
    if (!e) {
        if (have_count) add_array(c, 0);
        else add_null(c);
        return 0;
    }
    Dict *h = e->o->h;
    int n = h->used;
    if (n == 0) {
        if (have_count) add_array(c, 0);
        else add_null(c);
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
        add_bulk(c, dn->key, dn->klen);
        free(arr);
        return 0;
    }
    long long out = count < 0 ? -count : count;
    if (count >= 0 && out > n) out = n;
    add_array(c, withvalues ? out * 2 : out);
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
        add_bulk(c, dn->key, dn->klen);
        if (withvalues) add_bulk_str(c, (CPLUS_NULLABLE Str *)dn->val);
    }
    free(arr);
    return 0;
}

/* ------------------------------------------------------------------ */
/* Set commands                                                        */
/* ------------------------------------------------------------------ */

static int sadd_generic(Client *c, CPLUS_NULLABLE Str **argv, int argc) {
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (e && e->type != OBJ_SET) {
        add_wrongtype(c);
        return 0;
    }
    if (!e) e = entry_create(c, argv[1], OBJ_SET);
    if (!e) return 0;
    long long added = 0;
    for (int i = 2; i < argc; i++) added += dict_put(e->o->set, argv[i]->p, argv[i]->len, (void *)0);
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    add_long(c, added);
    return 0;
}

static int cmd_sadd(Client *c, int argc, CPLUS_NULLABLE Str **argv) { return sadd_generic(c, argv, argc); }

static int cmd_srem(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (!e) {
        add_long(c, 0);
        c->no_prop = 1;
        return 0;
    }
    if (e->type != OBJ_SET) {
        add_wrongtype(c);
        return 0;
    }
    long long n = 0;
    for (int i = 2; i < argc; i++) n += dict_del(e->o->set, argv[i]->p, argv[i]->len, (CPLUS_NULLABLE void **)0);
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    add_long(c, n);
    if (e->o->set->used == 0) db_delete_entry(c->db, cur_db(c), e);
    return 0;
}

static int cmd_smembers(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (e && e->type != OBJ_SET) {
        add_wrongtype(c);
        return 0;
    }
    if (!e) {
        add_set_hdr(c, 0);
        return 0;
    }
    Dict *s = e->o->set;
    add_set_hdr(c, s->used);
    for (int i = 0; i < s->nbuckets; i++) {
        CPLUS_NULLABLE DNode *dn = s->buckets[i];
        while (dn) {
            add_bulk(c, dn->key, dn->klen);
            dn = dn->next;
        }
    }
    return 0;
}

static int cmd_sismember(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (!e) {
        add_long(c, 0);
        return 0;
    }
    if (e->type != OBJ_SET) {
        add_wrongtype(c);
        return 0;
    }
    add_long(c, dict_find(e->o->set, argv[2]->p, argv[2]->len) ? 1 : 0);
    return 0;
}

static int cmd_smismember(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (e && e->type != OBJ_SET) {
        add_wrongtype(c);
        return 0;
    }
    add_array(c, argc - 2);
    for (int i = 2; i < argc; i++) {
        add_long(c, (e && dict_find(e->o->set, argv[i]->p, argv[i]->len)) ? 1 : 0);
    }
    return 0;
}

static int cmd_scard(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (!e) {
        add_long(c, 0);
        return 0;
    }
    if (e->type != OBJ_SET) {
        add_wrongtype(c);
        return 0;
    }
    add_long(c, e->o->set->used);
    return 0;
}

static int cmd_spop(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    long long count = 1;
    int have_count = argc >= 3;
    if (have_count) {
        if (!parse_ll(argv[2]->p, &count) || count < 0) {
            add_err(c, "ERR value is out of range, must be positive");
            return 0;
        }
    }
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (e && e->type != OBJ_SET) {
        add_wrongtype(c);
        return 0;
    }
    if (!e) {
        c->no_prop = 1;
        if (have_count) add_array(c, 0);
        else add_null(c);
        return 0;
    }
    Dict *s = e->o->set;
    long long n = count;
    if (n > s->used) n = s->used;
    if (n == 0) {
        add_array(c, 0);
        c->no_prop = 1;
        return 0;
    }
    Buf prop;
    buf_init(&prop);
    buf_printf(&prop, "*%d\r\n$4\r\nSREM\r\n$%d\r\n", (int)(n + 2), argv[1]->len);
    buf_add(&prop, argv[1]->p, (size_t)argv[1]->len);
    buf_add(&prop, "\r\n", 2u);
    if (have_count) add_array(c, n);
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
        if (!have_count) add_bulk(c, pd->key, pd->klen);
        else add_bulk(c, pd->key, pd->klen);
        buf_printf(&prop, "$%d\r\n", pd->klen);
        buf_add(&prop, pd->key, (size_t)pd->klen);
        buf_add(&prop, "\r\n", 2u);
        dict_del(s, pd->key, pd->klen, (CPLUS_NULLABLE void **)0);
    }
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    prop_reset(c);
    buf_add(&c->prop, prop.p, prop.len);
    buf_free(&prop);
    if (s->used == 0) db_delete_entry(c->db, cur_db(c), e);
    return 0;
}

static int cmd_srandmember(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    long long count = 1;
    int have_count = argc >= 3;
    if (have_count) {
        if (!parse_ll(argv[2]->p, &count)) {
            add_err(c, "ERR value is not an integer or out of range");
            return 0;
        }
    }
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (e && e->type != OBJ_SET) {
        add_wrongtype(c);
        return 0;
    }
    if (!e) {
        if (have_count) add_array(c, 0);
        else add_null(c);
        return 0;
    }
    Dict *s = e->o->set;
    int n = s->used;
    if (n == 0) {
        if (have_count) add_array(c, 0);
        else add_null(c);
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
        add_bulk(c, dn->key, dn->klen);
        free(arr);
        return 0;
    }
    long long out = count < 0 ? -count : count;
    if (count >= 0 && out > n) out = n;
    add_array(c, out);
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
        add_bulk(c, arr[pick]->key, arr[pick]->klen);
    }
    free(arr);
    return 0;
}

static int cmd_smove(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    CPLUS_NULLABLE KeyEntry *se = lookup_key(c, argv[1]);
    if (se && se->type != OBJ_SET) {
        add_wrongtype(c);
        return 0;
    }
    CPLUS_NULLABLE KeyEntry *de = lookup_key_quiet(c, argv[2]);
    if (de && de->type != OBJ_SET) {
        add_wrongtype(c);
        return 0;
    }
    if (!se || !dict_find(se->o->set, argv[3]->p, argv[3]->len)) {
        add_long(c, 0);
        c->no_prop = 1;
        return 0;
    }
    if (str_eqs(argv[1], argv[2])) {
        add_long(c, 1);
        c->no_prop = 1;
        return 0;
    }
    dict_del(se->o->set, argv[3]->p, argv[3]->len, (CPLUS_NULLABLE void **)0);
    if (!de) de = entry_create(c, argv[2], OBJ_SET);
    if (de) dict_put(de->o->set, argv[3]->p, argv[3]->len, (void *)0);
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    signal_modified(c->db, argv[2]->p, argv[2]->len);
    add_long(c, 1);
    if (se->o->set->used == 0) db_delete_entry(c->db, cur_db(c), se);
    return 0;
}

/* Set algebra. op: 0 = intersect, 1 = union, 2 = diff. */
static int set_algebra(Client *c, int argc, CPLUS_NULLABLE Str **argv, int op, int store) {
    int first = store ? 2 : 1;
    int nkeys = argc - first;
    if (nkeys <= 0) {
        add_err(c, "ERR wrong number of arguments for '%s' command", argv[0]->p);
        return 0;
    }
    CPLUS_NULLABLE KeyEntry **es = (CPLUS_NULLABLE KeyEntry **)calloc((size_t)nkeys, sizeof(KeyEntry *));
    if (!es) return 0;
    for (int i = 0; i < nkeys; i++) {
        es[i] = lookup_key(c, argv[first + i]);
        if (es[i] && es[i]->type != OBJ_SET) {
            free(es);
            add_wrongtype(c);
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
                    dict_put(setres, dn->key, dn->klen, (void *)0);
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
                        if (!es[i] || !dict_find(es[i]->o->set, dn->key, dn->klen)) {
                            inall = 0;
                            break;
                        }
                    }
                    if (inall) dict_put(setres, dn->key, dn->klen, (void *)0);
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
                        if (es[i] && dict_find(es[i]->o->set, dn->key, dn->klen)) {
                            inset = 1;
                            break;
                        }
                    }
                    if (!inset) dict_put(setres, dn->key, dn->klen, (void *)0);
                    dn = dn->next;
                }
            }
        }
    }
    free(es);
    if (store) {
        CPLUS_NULLABLE KeyEntry *dst = lookup_key_quiet(c, argv[1]);
        if (dst && dst->type != OBJ_SET) {
            g_dict_free_plain(setres);
            add_wrongtype(c);
            return 0;
        }
        if (setres->used == 0) {
            if (dst) db_delete_entry(c->db, cur_db(c), dst);
            add_long(c, 0);
            prop_reset(c);
            prop_arg_cstr(c, "DEL");
            prop_arg(c, argv[1]->p, argv[1]->len);
            g_dict_free_plain(setres);
            return 0;
        }
        if (!dst) dst = entry_create(c, argv[1], OBJ_SET);
        if (dst) {
            g_dict_free_plain(dst->o->set);
            dst->o->set = setres;
            signal_modified(c->db, argv[1]->p, argv[1]->len);
        }
        add_long(c, setres->used);
        return 0;
    }
    add_set_hdr(c, setres->used);
    for (int b = 0; b < setres->nbuckets; b++) {
        CPLUS_NULLABLE DNode *dn = setres->buckets[b];
        while (dn) {
            add_bulk(c, dn->key, dn->klen);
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
        add_err(c, "ERR numkeys should be greater than 0");
        return 0;
    }
    if (nk > argc - 2) {
        add_err(c, "ERR Number of keys can't be greater than number of args");
        return 0;
    }
    long long limit = 0;
    for (int i = (int)nk + 2; i < argc; i++) {
        if (str_eq_ci(argv[i], "LIMIT") && i + 1 < argc) {
            if (!parse_ll(argv[++i]->p, &limit) || limit < 0) {
                add_err(c, "ERR LIMIT can't be negative");
                return 0;
            }
        } else {
            add_err(c, "ERR syntax error");
            return 0;
        }
    }
    CPLUS_NULLABLE KeyEntry *e0 = lookup_key(c, argv[2]);
    if (!e0) {
        add_long(c, 0);
        return 0;
    }
    if (e0->type != OBJ_SET) {
        add_wrongtype(c);
        return 0;
    }
    long long cnt = 0;
    for (int b = 0; b < e0->o->set->nbuckets; b++) {
        CPLUS_NULLABLE DNode *dn = e0->o->set->buckets[b];
        while (dn) {
            int inall = 1;
            for (long long i = 1; i < nk; i++) {
                CPLUS_NULLABLE KeyEntry *ei = lookup_key(c, argv[2 + i]);
                if (!ei || ei->type != OBJ_SET || !dict_find(ei->o->set, dn->key, dn->klen)) {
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
    add_long(c, cnt);
    return 0;
}
/* ------------------------------------------------------------------ */
/* Sorted set commands                                                 */
/* ------------------------------------------------------------------ */

static void add_score(Client *c, double v) {
    char tmp[64];
    fmt_double(tmp, sizeof(tmp), v);
    add_bulk_cstr(c, tmp);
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

typedef struct LexBound {
    int kind; /* 0 = -inf, 1 = +inf, 2 = inclusive, 3 = exclusive */
    const char *s;
    int len;
} LexBound;

static int parse_lex_bound(const Str *a, LexBound *b) {
    b->s = a->p;
    b->len = 0;
    if (a->len == 1 && a->p[0] == '-') {
        b->kind = 0;
        return 1;
    }
    if (a->len == 1 && a->p[0] == '+') {
        b->kind = 1;
        return 1;
    }
    if (a->len >= 1 && (a->p[0] == '[' || a->p[0] == '(')) {
        b->kind = a->p[0] == '[' ? 2 : 3;
        b->s = a->p + 1;
        b->len = a->len - 1;
        return 1;
    }
    return 0;
}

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
    add_array(c, withscores ? (long long)n * 2 : n);
    for (int i = 0; i < n; i++) {
        add_bulk(c, arr[i]->member, arr[i]->mlen);
        if (withscores) add_score(c, arr[i]->score);
    }
}

static CPLUS_NULLABLE ZNode **zset_collect_by_rank(Zset *z, long long start, long long stop, int rev, int *out_n) {
    zset_sort(z);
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
    zset_sort(z);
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
    zset_sort(z);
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
        add_err(c, "ERR XX and NX options at the same time are not compatible");
        return 0;
    }
    if ((gt && nx) || (lt && nx) || (gt && lt)) {
        add_err(c, "ERR GT, LT, and/or NX options at the same time are not compatible");
        return 0;
    }
    int npairs = argc - i;
    if (npairs <= 0 || npairs % 2 != 0) {
        add_err(c, "ERR syntax error");
        return 0;
    }
    if (incr && npairs != 2) {
        add_err(c, "ERR INCR option supports a single increment-element pair");
        return 0;
    }
    for (int k = i; k < argc; k += 2) {
        double sc = 0;
        if (!parse_double(argv[k]->p, &sc)) {
            add_err(c, "ERR value is not a valid float");
            return 0;
        }
    }
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (e && e->type != OBJ_ZSET) {
        add_wrongtype(c);
        return 0;
    }
    if (!e) {
        if (xx) {
            if (incr) add_null(c);
            else add_long(c, 0);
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
        CPLUS_NULLABLE ZNode *zn = zset_find(z, argv[k + 1]->p, argv[k + 1]->len);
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
                add_err(c, "ERR resulting score is not a number (NaN)");
                continue;
            }
            zset_add(z, argv[k + 1]->p, argv[k + 1]->len, ns);
            added++;
            isnew = 1;
            incr_node = zset_find(z, argv[k + 1]->p, argv[k + 1]->len);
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
            add_null(c);
        } else add_score(c, incr_val);
    } else if (ch) {
        add_long(c, added + changed);
    } else {
        add_long(c, added);
    }
    if (z->d->used == 0) db_delete_entry(c->db, cur_db(c), e);
    return 0;
}

static int cmd_zrem(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (!e) {
        add_long(c, 0);
        c->no_prop = 1;
        return 0;
    }
    if (e->type != OBJ_ZSET) {
        add_wrongtype(c);
        return 0;
    }
    long long n = 0;
    for (int i = 2; i < argc; i++) {
        CPLUS_NULLABLE ZNode *zn = zset_remove(e->o->z, argv[i]->p, argv[i]->len);
        if (zn) {
            free(zn);
            n++;
        }
    }
    if (n > 0) signal_modified(c->db, argv[1]->p, argv[1]->len);
    else c->no_prop = 1;
    add_long(c, n);
    if (e->o->z->d->used == 0) db_delete_entry(c->db, cur_db(c), e);
    return 0;
}

static int cmd_zscore(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (!e) {
        add_null(c);
        return 0;
    }
    if (e->type != OBJ_ZSET) {
        add_wrongtype(c);
        return 0;
    }
    CPLUS_NULLABLE ZNode *zn = zset_find(e->o->z, argv[2]->p, argv[2]->len);
    if (!zn) add_null(c);
    else add_double(c, zn->score);
    return 0;
}

static int cmd_zmscore(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (e && e->type != OBJ_ZSET) {
        add_wrongtype(c);
        return 0;
    }
    add_array(c, argc - 2);
    for (int i = 2; i < argc; i++) {
        CPLUS_NULLABLE ZNode *zn = e ? zset_find(e->o->z, argv[i]->p, argv[i]->len) : (CPLUS_NULLABLE ZNode *)0;
        if (!zn) add_null(c);
        else add_double(c, zn->score);
    }
    return 0;
}

static int cmd_zincrby(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    double incr = 0;
    if (!parse_double(argv[2]->p, &incr)) {
        add_err(c, "ERR value is not a valid float");
        return 0;
    }
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (e && e->type != OBJ_ZSET) {
        add_wrongtype(c);
        return 0;
    }
    if (!e) e = entry_create(c, argv[1], OBJ_ZSET);
    if (!e) return 0;
    CPLUS_NULLABLE ZNode *zn = zset_find(e->o->z, argv[3]->p, argv[3]->len);
    double ns = zn ? zn->score + incr : incr;
    if (isnan(ns) || isinf(ns)) {
        add_err(c, "ERR resulting score is not a number (NaN)");
        return 0;
    }
    zset_add(e->o->z, argv[3]->p, argv[3]->len, ns);
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    add_score(c, ns);
    return 0;
}

static int cmd_zcard(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (!e) {
        add_long(c, 0);
        return 0;
    }
    if (e->type != OBJ_ZSET) {
        add_wrongtype(c);
        return 0;
    }
    add_long(c, e->o->z->d->used);
    return 0;
}

static int cmd_zcount(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    double min = 0, max = 0;
    int minex = 0, maxex = 0;
    if (!parse_score_bound(argv[2], &min, &minex) || !parse_score_bound(argv[3], &max, &maxex)) {
        add_err(c, "ERR min or max is not a float");
        return 0;
    }
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (!e) {
        add_long(c, 0);
        return 0;
    }
    if (e->type != OBJ_ZSET) {
        add_wrongtype(c);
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
    add_long(c, cnt);
    return 0;
}

static int zrank_generic(Client *c, CPLUS_NULLABLE Str **argv, int rev) {
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (!e) {
        add_null(c);
        return 0;
    }
    if (e->type != OBJ_ZSET) {
        add_wrongtype(c);
        return 0;
    }
    Zset *z = e->o->z;
    zset_sort(z);
    for (int i = 0; i < z->nsorted; i++) {
        if (z->sorted[i]->mlen == argv[2]->len && memcmp(z->sorted[i]->member, argv[2]->p, (size_t)argv[2]->len) == 0) {
            add_long(c, rev ? z->nsorted - 1 - i : i);
            return 0;
        }
    }
    add_null(c);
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
                add_err(c, "ERR value is not an integer or out of range");
                return 0;
            }
            has_limit = 1;
            i += 2;
        } else {
            add_err(c, "ERR syntax error");
            return 0;
        }
    }
    if (rev && kind == 0 && has_limit) {
        add_err(c, "ERR syntax error, LIMIT is only supported in combination with either BYSCORE or BYLEX");
        return 0;
    }
    if (has_limit && kind == 0) {
        add_err(c, "ERR syntax error, LIMIT is only supported in combination with either BYSCORE or BYLEX");
        return 0;
    }
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (e && e->type != OBJ_ZSET) {
        add_wrongtype(c);
        return 0;
    }
    if (!e) {
        add_array(c, 0);
        return 0;
    }
    Zset *z = e->o->z;
    if (kind == 0) {
        long long start = 0, stop = 0;
        if (!parse_ll(argv[2]->p, &start) || !parse_ll(argv[3]->p, &stop)) {
            add_err(c, "ERR value is not an integer or out of range");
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
            add_err(c, "ERR min or max is not a float");
            return 0;
        }
        int n = 0;
        CPLUS_NULLABLE ZNode **arr = zset_collect_by_score(z, min, minex, max, maxex, rev, has_limit ? off : 0, has_limit ? lim : -1, &n);
        zset_emit_list(c, arr, n, withscores);
        free(arr);
        return 0;
    }
    LexBound lb, ub;
    const Str *a = rev ? argv[3] : argv[2];
    const Str *b = rev ? argv[2] : argv[3];
    if (!parse_lex_bound(a, &lb) || !parse_lex_bound(b, &ub)) {
        add_err(c, "ERR min or max not valid string range item");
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
        add_err(c, "ERR value is not an integer or out of range");
        return 0;
    }
    int withscores = 0;
    for (int i = 4; i < argc; i++) {
        if (str_eq_ci(argv[i], "WITHSCORES")) withscores = 1;
        else {
            add_err(c, "ERR syntax error");
            return 0;
        }
    }
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (e && e->type != OBJ_ZSET) {
        add_wrongtype(c);
        return 0;
    }
    if (!e) {
        add_array(c, 0);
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
        add_err(c, "ERR min or max is not a float");
        return 0;
    }
    int withscores = 0, has_limit = 0;
    long long off = 0, lim = -1;
    for (int i = 4; i < argc; i++) {
        if (str_eq_ci(argv[i], "WITHSCORES")) withscores = 1;
        else if (str_eq_ci(argv[i], "LIMIT") && i + 2 < argc) {
            if (!parse_ll(argv[i + 1]->p, &off) || !parse_ll(argv[i + 2]->p, &lim)) {
                add_err(c, "ERR value is not an integer or out of range");
                return 0;
            }
            has_limit = 1;
            i += 2;
        } else {
            add_err(c, "ERR syntax error");
            return 0;
        }
    }
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (e && e->type != OBJ_ZSET) {
        add_wrongtype(c);
        return 0;
    }
    if (!e) {
        add_array(c, 0);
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
    LexBound lb, ub;
    if (!parse_lex_bound(argv[2], &lb) || !parse_lex_bound(argv[3], &ub)) {
        add_err(c, "ERR min or max not valid string range item");
        return 0;
    }
    int has_limit = 0;
    long long off = 0, lim = -1;
    for (int i = 4; i < argc; i++) {
        if (str_eq_ci(argv[i], "LIMIT") && i + 2 < argc) {
            if (!parse_ll(argv[i + 1]->p, &off) || !parse_ll(argv[i + 2]->p, &lim)) {
                add_err(c, "ERR value is not an integer or out of range");
                return 0;
            }
            has_limit = 1;
            i += 2;
        } else {
            add_err(c, "ERR syntax error");
            return 0;
        }
    }
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (e && e->type != OBJ_ZSET) {
        add_wrongtype(c);
        return 0;
    }
    if (!e) {
        add_array(c, 0);
        return 0;
    }
    int n = 0;
    CPLUS_NULLABLE ZNode **arr = zset_collect_by_lex(e->o->z, &lb, &ub, 0, has_limit ? off : 0, has_limit ? lim : -1, &n);
    zset_emit_list(c, arr, n, 0);
    free(arr);
    return 0;
}

static int zpop_generic(Client *c, int argc, CPLUS_NULLABLE Str **argv, int max) {
    long long count = 1;
    if (argc >= 3) {
        if (!parse_ll(argv[2]->p, &count) || count < 0) {
            add_err(c, "ERR value is out of range, must be positive");
            return 0;
        }
    }
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (e && e->type != OBJ_ZSET) {
        add_wrongtype(c);
        return 0;
    }
    if (!e) {
        add_array(c, 0);
        c->no_prop = 1;
        return 0;
    }
    Zset *z = e->o->z;
    zset_sort(z);
    long long n = count;
    if (n > z->nsorted) n = z->nsorted;
    add_array(c, n * 2);
    for (long long i = 0; i < n; i++) {
        CPLUS_NULLABLE ZNode *zn = max ? z->sorted[z->nsorted - 1] : z->sorted[0];
        add_bulk(c, zn->member, zn->mlen);
        add_score(c, zn->score);
        CPLUS_NULLABLE ZNode *rm = zset_remove(z, zn->member, zn->mlen);
        if (rm) free(rm);
        zset_sort(z);
    }
    signal_modified(c->db, argv[1]->p, argv[1]->len);
    if (z->d->used == 0) db_delete_entry(c->db, cur_db(c), e);
    return 0;
}

static int cmd_zpopmin(Client *c, int argc, CPLUS_NULLABLE Str **argv) { return zpop_generic(c, argc, argv, 0); }
static int cmd_zpopmax(Client *c, int argc, CPLUS_NULLABLE Str **argv) { return zpop_generic(c, argc, argv, 1); }

static int cmd_zremrangebyrank(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    long long start = 0, stop = 0;
    if (!parse_ll(argv[2]->p, &start) || !parse_ll(argv[3]->p, &stop)) {
        add_err(c, "ERR value is not an integer or out of range");
        return 0;
    }
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (!e) {
        add_long(c, 0);
        c->no_prop = 1;
        return 0;
    }
    if (e->type != OBJ_ZSET) {
        add_wrongtype(c);
        return 0;
    }
    int n = 0;
    CPLUS_NULLABLE ZNode **arr = zset_collect_by_rank(e->o->z, start, stop, 0, &n);
    long long removed = 0;
    for (int i = 0; i < n; i++) {
        CPLUS_NULLABLE ZNode *zn = zset_remove(e->o->z, arr[i]->member, arr[i]->mlen);
        if (zn) {
            free(zn);
            removed++;
        }
    }
    free(arr);
    if (removed > 0) signal_modified(c->db, argv[1]->p, argv[1]->len);
    add_long(c, removed);
    if (e->o->z->d->used == 0) db_delete_entry(c->db, cur_db(c), e);
    return 0;
}

static int cmd_zremrangebyscore(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    double min = 0, max = 0;
    int minex = 0, maxex = 0;
    if (!parse_score_bound(argv[2], &min, &minex) || !parse_score_bound(argv[3], &max, &maxex)) {
        add_err(c, "ERR min or max is not a float");
        return 0;
    }
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (!e) {
        add_long(c, 0);
        c->no_prop = 1;
        return 0;
    }
    if (e->type != OBJ_ZSET) {
        add_wrongtype(c);
        return 0;
    }
    int n = 0;
    CPLUS_NULLABLE ZNode **arr = zset_collect_by_score(e->o->z, min, minex, max, maxex, 0, 0, -1, &n);
    long long removed = 0;
    for (int i = 0; i < n; i++) {
        CPLUS_NULLABLE ZNode *zn = zset_remove(e->o->z, arr[i]->member, arr[i]->mlen);
        if (zn) {
            free(zn);
            removed++;
        }
    }
    free(arr);
    if (removed > 0) signal_modified(c->db, argv[1]->p, argv[1]->len);
    add_long(c, removed);
    if (e->o->z->d->used == 0) db_delete_entry(c->db, cur_db(c), e);
    return 0;
}

static int cmd_zremrangebylex(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    LexBound lb, ub;
    if (!parse_lex_bound(argv[2], &lb) || !parse_lex_bound(argv[3], &ub)) {
        add_err(c, "ERR min or max not valid string range item");
        return 0;
    }
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (!e) {
        add_long(c, 0);
        c->no_prop = 1;
        return 0;
    }
    if (e->type != OBJ_ZSET) {
        add_wrongtype(c);
        return 0;
    }
    int n = 0;
    CPLUS_NULLABLE ZNode **arr = zset_collect_by_lex(e->o->z, &lb, &ub, 0, 0, -1, &n);
    long long removed = 0;
    for (int i = 0; i < n; i++) {
        CPLUS_NULLABLE ZNode *zn = zset_remove(e->o->z, arr[i]->member, arr[i]->mlen);
        if (zn) {
            free(zn);
            removed++;
        }
    }
    free(arr);
    if (removed > 0) signal_modified(c->db, argv[1]->p, argv[1]->len);
    add_long(c, removed);
    if (e->o->z->d->used == 0) db_delete_entry(c->db, cur_db(c), e);
    return 0;
}

static int cmd_zlexcount(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    LexBound lb, ub;
    if (!parse_lex_bound(argv[2], &lb) || !parse_lex_bound(argv[3], &ub)) {
        add_err(c, "ERR min or max not valid string range item");
        return 0;
    }
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (!e) {
        add_long(c, 0);
        return 0;
    }
    if (e->type != OBJ_ZSET) {
        add_wrongtype(c);
        return 0;
    }
    int n = 0;
    CPLUS_NULLABLE ZNode **arr = zset_collect_by_lex(e->o->z, &lb, &ub, 0, 0, -1, &n);
    free(arr);
    add_long(c, n);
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
        add_err(c, "ERR invalid cursor");
        return 0;
    }
    const char *pat = "*";
    int patlen = 1;
    long long count = 10;
    CPLUS_NULLABLE const char *tname = (CPLUS_NULLABLE const char *)0;
    int bad = 0;
    scan_opts(argc, argv, 2, &pat, &patlen, &count, &tname, &bad);
    if (bad) {
        if (bad == 1) add_err(c, "ERR syntax error");
        else add_err(c, "ERR syntax error");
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
    buf_printf(&c->out, "*2\r\n");
    char cbuf[32];
    int clen = snprintf(cbuf, sizeof(cbuf), "%lld", next);
    add_bulk(c, cbuf, clen);
    add_array(c, nfound);
    for (int i = 0; i < nfound; i++) add_bulk(c, found[i]->key, found[i]->klen);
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
        add_err(c, "ERR invalid cursor");
        return 0;
    }
    const char *pat = "*";
    int patlen = 1;
    long long count = 10;
    CPLUS_NULLABLE const char *tname = (CPLUS_NULLABLE const char *)0;
    int bad = 0;
    scan_opts(argc, argv, 3, &pat, &patlen, &count, &tname, &bad);
    if (bad) {
        add_err(c, "ERR syntax error");
        return 0;
    }
    int want_type = OBJ_HASH;
    if (kind == 1) want_type = OBJ_SET;
    if (kind == 2) want_type = OBJ_ZSET;
    CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[1]);
    if (e && e->type != want_type) {
        add_wrongtype(c);
        return 0;
    }
    long long next = 0;
    CPLUS_NULLABLE DNode **scanfound = (CPLUS_NULLABLE DNode **)0;
    int n = 0;
    if (e) {
        Dict *d = kind == 1 ? e->o->set : (kind == 0 ? e->o->h : e->o->z->d);
        next = dict_scan(d, cursor, count, pat, patlen, &scanfound, &n);
    }
    buf_printf(&c->out, "*2\r\n");
    char cbuf[32];
    int clen = snprintf(cbuf, sizeof(cbuf), "%lld", next);
    add_bulk(c, cbuf, clen);
    if (kind == 0) add_array(c, n * 2);
    else if (kind == 2) add_array(c, n * 2);
    else add_array(c, n);
    if (scanfound == (CPLUS_NULLABLE DNode **)0) n = 0;
    DNode **sf = (DNode **)scanfound;
    for (int i = 0; i < n; i++) {
        add_bulk(c, sf[i]->key, sf[i]->klen);
        if (kind == 0) add_bulk_str(c, (CPLUS_NULLABLE Str *)sf[i]->val);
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
            dict_put(c->subs, argv[i]->p, argv[i]->len, (void *)0);
        }
        add_push_hdr(c, 3);
        add_bulk_cstr(c, pat ? "psubscribe" : "subscribe");
        add_bulk(c, argv[i]->p, argv[i]->len);
        add_long(c, client_sub_count(c));
    }
    return 0;
}

static int send_unsub(Client *c, const char *kind, CPLUS_NULLABLE Str *name, long long count) {
    add_push_hdr(c, 3);
    add_bulk_cstr(c, kind);
    if (name) add_bulk(c, name->p, name->len);
    else add_null(c);
    add_long(c, count);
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
                send_unsub(c, "punsubscribe", tmp, client_sub_count(c));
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
                    dict_del(c->subs, names[i]->p, names[i]->len, (CPLUS_NULLABLE void **)0);
                    send_unsub(c, "unsubscribe", names[i], client_sub_count(c));
                    g_str_free(names[i]);
                }
                if (names) free(names);
            }
            sent = total > 0 ? 1 : 0;
        }
        if (!sent) send_unsub(c, pat ? "punsubscribe" : "unsubscribe", (CPLUS_NULLABLE Str *)0, client_sub_count(c));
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
            dict_del(c->subs, argv[i]->p, argv[i]->len, (CPLUS_NULLABLE void **)0);
        }
        send_unsub(c, pat ? "punsubscribe" : "unsubscribe", argv[i], client_sub_count(c));
    }
    return 0;
}

static int cmd_publish(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    long long receivers = 0;
    for (int i = 0; i < g_nclients; i++) {
        Client *t = g_clients[i];
        if (!t || t == c) continue;
        int delivered = 0;
        if (t->subs && dict_find(t->subs, argv[1]->p, argv[1]->len)) {
            add_push_hdr(t, 3);
            add_bulk_cstr(t, "message");
            add_bulk(t, argv[1]->p, argv[1]->len);
            add_bulk(t, argv[2]->p, argv[2]->len);
            delivered = 1;
        }
        for (int k = 0; k < t->npats; k++) {
            if (glob_match_len(t->pats[k]->p, t->pats[k]->len, argv[1]->p, argv[1]->len)) {
                add_push_hdr(t, 4);
                add_bulk_cstr(t, "pmessage");
                add_bulk(t, t->pats[k]->p, t->pats[k]->len);
                add_bulk(t, argv[1]->p, argv[1]->len);
                add_bulk(t, argv[2]->p, argv[2]->len);
                delivered = 1;
            }
        }
        if (delivered) receivers++;
    }
    add_long(c, receivers);
    return 0;
}

static int cmd_pubsub(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    if (argc < 2) {
        add_err(c, "ERR wrong number of arguments for 'pubsub' command");
        return 0;
    }
    if (str_eq_ci(argv[1], "CHANNELS")) {
        const char *pat = argc >= 3 ? argv[2]->p : "*";
        int patlen = argc >= 3 ? argv[2]->len : 1;
        /* count distinct */
        Dict *seen = dict_new();
        for (int i = 0; i < g_nclients; i++) {
            Client *t = g_clients[i];
            if (!t || !t->subs) continue;
            for (int b = 0; b < t->subs->nbuckets; b++) {
                CPLUS_NULLABLE DNode *dn = t->subs->buckets[b];
                while (dn) {
                    if (glob_match_len(pat, patlen, dn->key, dn->klen)) dict_put(seen, dn->key, dn->klen, (void *)0);
                    dn = dn->next;
                }
            }
        }
        add_array(c, seen->used);
        for (int b = 0; b < seen->nbuckets; b++) {
            CPLUS_NULLABLE DNode *dn = seen->buckets[b];
            while (dn) {
                add_bulk(c, dn->key, dn->klen);
                dn = dn->next;
            }
        }
        g_dict_free_plain(seen);
        return 0;
    }
    if (str_eq_ci(argv[1], "NUMSUB")) {
        add_array(c, (argc - 2) * 2);
        for (int i = 2; i < argc; i++) {
            long long n = 0;
            for (int k = 0; k < g_nclients; k++) {
                Client *t = g_clients[k];
                if (t && t->subs && dict_find(t->subs, argv[i]->p, argv[i]->len)) n++;
            }
            add_bulk(c, argv[i]->p, argv[i]->len);
            add_long(c, n);
        }
        return 0;
    }
    if (str_eq_ci(argv[1], "NUMPAT")) {
        long long n = 0;
        for (int i = 0; i < g_nclients; i++) {
            if (g_clients[i]) n += g_clients[i]->npats;
        }
        add_long(c, n);
        return 0;
    }
    add_err(c, "ERR Unknown PUBSUB subcommand or wrong number of arguments for '%s'", argv[1]->p);
    return 0;
}

/* ------------------------------------------------------------------ */
/* Transactions                                                        */
/* ------------------------------------------------------------------ */

static int cmd_multi(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    (void)argv;
    if (c->in_multi) {
        add_err(c, "ERR MULTI calls can not be nested");
        return 0;
    }
    c->in_multi = 1;
    c->multi_dirty = 0;
    queue_clear(c);
    add_ok(c);
    return 0;
}

static int cmd_discard(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    (void)argv;
    if (!c->in_multi) {
        add_err(c, "ERR DISCARD without MULTI");
        return 0;
    }
    c->in_multi = 0;
    c->multi_dirty = 0;
    queue_clear(c);
    watches_clear(c);
    add_ok(c);
    return 0;
}

static int cmd_exec(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    (void)argv;
    if (!c->in_multi) {
        add_err(c, "ERR EXEC without MULTI");
        return 0;
    }
    c->in_multi = 0;
    if (c->multi_dirty) {
        c->multi_dirty = 0;
        queue_clear(c);
        watches_clear(c);
        add_err(c, "EXECABORT Transaction discarded because of previous errors.");
        return 0;
    }
    int dirty = 0;
    for (int i = 0; i < c->nwatch; i++) {
        WatchRec *w = &c->watches[i];
        if (g_srv.flush_ver[w->db] != w->flush) dirty = 1;
        else if (key_version(w->db, w->key, w->klen) != w->ver) dirty = 1;
    }
    if (dirty) {
        queue_clear(c);
        watches_clear(c);
        add_null_array(c);
        return 0;
    }
    int qn = c->qlen;
    CPLUS_NULLABLE QCmd *q = c->queue;
    c->queue = (CPLUS_NULLABLE QCmd *)0;
    c->qlen = 0;
    c->qcap = 0;
    add_array(c, qn);
    for (int i = 0; i < qn; i++) {
        CPLUS_NULLABLE const Cmd *cmd = cmd_lookup(q[i].argv[0]->p, q[i].argv[0]->len);
        if (!cmd) {
            add_err(c, "ERR unknown command '%s'", q[i].argv[0]->p);
        } else {
            c->no_prop = 0;
            run_command(c, cmd, q[i].argc, q[i].argv);
        }
        for (int k = 0; k < q[i].argc; k++) str_free(q[i].argv[k]);
        free(q[i].argv);
    }
    free(q);
    watches_clear(c);
    return 0;
}

static int cmd_watch(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    if (c->in_multi) {
        add_err(c, "ERR WATCH inside MULTI is not allowed");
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
    add_ok(c);
    return 0;
}

static int cmd_unwatch(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    (void)argv;
    watches_clear(c);
    add_ok(c);
    return 0;
}
/* ------------------------------------------------------------------ */
/* Connection commands                                                 */
/* ------------------------------------------------------------------ */

static int cmd_ping(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    if (argc > 2) {
        add_err(c, "ERR wrong number of arguments for 'ping' command");
        return 0;
    }
    if (c->resp == 2 && client_sub_count(c) > 0) {
        add_array(c, 2);
        add_bulk_cstr(c, "pong");
        if (argc >= 2) add_bulk(c, argv[1]->p, argv[1]->len);
        else add_bulk(c, "", 0);
        return 0;
    }
    if (argc >= 2) add_bulk(c, argv[1]->p, argv[1]->len);
    else add_simple(c, "PONG");
    return 0;
}

static int cmd_echo(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    add_bulk(c, argv[1]->p, argv[1]->len);
    return 0;
}

static int cmd_quit(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    (void)argv;
    add_ok(c);
    return 1;
}

static int cmd_select(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    long long v = 0;
    if (!parse_ll(argv[1]->p, &v)) {
        add_err(c, "ERR value is not an integer or out of range");
        return 0;
    }
    if (v < 0 || v >= g_srv.ndbs) {
        add_err(c, "ERR DB index is out of range");
        return 0;
    }
    c->db = (int)v;
    add_ok(c);
    return 0;
}

static int auth_check(Client *c, CPLUS_NULLABLE const char *user, const char *pass) {
    if (g_srv.requirepass[0] == 0) {
        if (user && strcmp(user, "default") != 0) {
            add_err(c, "WRONGPASS invalid username-password pair or user is disabled.");
            return 0;
        }
        add_err(c, "ERR AUTH <password> called without any password configured for the default user. Are you sure your configuration is correct?");
        return 0;
    }
    if (user && strcmp(user, "default") != 0) {
        add_err(c, "WRONGPASS invalid username-password pair or user is disabled.");
        return 0;
    }
    if (strcmp(pass, g_srv.requirepass) != 0) {
        add_err(c, "WRONGPASS invalid username-password pair or user is disabled.");
        return 0;
    }
    c->authenticated = 1;
    add_ok(c);
    return 1;
}

static int cmd_auth(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    if (argc == 2) return auth_check(c, (CPLUS_NULLABLE const char *)0, argv[1]->p) ? 0 : 0;
    if (argc == 3) return auth_check(c, argv[1]->p, argv[2]->p) ? 0 : 0;
    add_err(c, "ERR wrong number of arguments for 'auth' command");
    return 0;
}

static int cmd_hello(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    int ver = c->resp;
    if (argc >= 2) {
        long long v = 0;
        if (!parse_ll(argv[1]->p, &v) || (v != 2 && v != 3)) {
            add_err(c, "NOPROTO unsupported protocol version");
            return 0;
        }
        ver = (int)v;
    }
    for (int i = 2; i < argc;) {
        if (str_eq_ci(argv[i], "AUTH") && i + 2 < argc) {
            if (g_srv.requirepass[0] != 0) {
                if (strcmp(argv[i + 1]->p, "default") != 0 || strcmp(argv[i + 2]->p, g_srv.requirepass) != 0) {
                    add_err(c, "WRONGPASS invalid username-password pair or user is disabled.");
                    return 0;
                }
                c->authenticated = 1;
            }
            i += 3;
        } else if (str_eq_ci(argv[i], "SETNAME") && i + 1 < argc) {
            snprintf(c->name, sizeof(c->name), "%.120s", argv[i + 1]->p);
            i += 2;
        } else {
            add_err(c, "ERR Syntax error in HELLO option '%s'", argv[i]->p);
            return 0;
        }
    }
    if (!c->authenticated) {
        add_err(c, "NOAUTH HELLO must be called with the client already authenticated, otherwise the HELLO <proto> AUTH <user> <pass> option can be used to authenticate the client and select the RESP protocol version at the same time");
        return 0;
    }
    c->resp = ver;
    add_map(c, 7);
    add_bulk_cstr(c, "server");
    add_bulk_cstr(c, "credis");
    add_bulk_cstr(c, "version");
    add_bulk_cstr(c, CREDIS_REDIS_COMPAT);
    add_bulk_cstr(c, "proto");
    add_long(c, ver);
    add_bulk_cstr(c, "id");
    add_long(c, c->id);
    add_bulk_cstr(c, "mode");
    add_bulk_cstr(c, "standalone");
    add_bulk_cstr(c, "role");
    add_bulk_cstr(c, "master");
    add_bulk_cstr(c, "modules");
    add_array(c, 0);
    return 0;
}

static void client_info_line(Client *c, Client *t, Buf *b) {
    char addr[64];
    snprintf(addr, sizeof(addr), "127.0.0.1:0");
    (void)c;
    long long age = (now_ms() - g_srv.start_ms) / 1000LL;
    buf_printf(b, "id=%d addr=%s laddr=127.0.0.1:%d fd=%d name=%s age=%lld idle=0 flags=%s db=%d sub=%d psub=%d ssub=0 multi=%s cmd=NULL resp=%d lib-name= lib-ver=\n",
               t->id, addr, g_srv.port_actual, t->fd, t->name[0] ? t->name : "", age,
               t->is_monitor ? "O" : "N", t->db, t->subs ? t->subs->used : 0, t->npats,
               t->in_multi ? "-1" : "-1", t->resp);
}

static int cmd_client(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    if (argc < 2) {
        add_err(c, "ERR wrong number of arguments for 'client' command");
        return 0;
    }
    if (str_eq_ci(argv[1], "ID")) {
        add_long(c, c->id);
        return 0;
    }
    if (str_eq_ci(argv[1], "SETNAME") && argc == 3) {
        for (int i = 0; i < argv[2]->len; i++) {
            char ch = argv[2]->p[i];
            if (ch == ' ' || ch == '\n' || ch == '\r' || ch == '\t') {
                add_err(c, "ERR Client names cannot contain spaces, newlines or special characters.");
                return 0;
            }
        }
        snprintf(c->name, sizeof(c->name), "%.120s", argv[2]->p);
        add_ok(c);
        return 0;
    }
    if (str_eq_ci(argv[1], "GETNAME")) {
        if (c->name[0] == 0) add_null(c);
        else add_bulk_cstr(c, c->name);
        return 0;
    }
    if (str_eq_ci(argv[1], "SETINFO") && argc >= 4) {
        add_ok(c);
        return 0;
    }
    if (str_eq_ci(argv[1], "INFO")) {
        Buf b;
        buf_init(&b);
        client_info_line(c, c, &b);
        add_bulk(c, b.p ? b.p : "", (int)b.len);
        buf_free(&b);
        return 0;
    }
    if (str_eq_ci(argv[1], "LIST")) {
        Buf b;
        buf_init(&b);
        for (int i = 0; i < g_nclients; i++) {
            if (g_clients[i]) client_info_line(c, g_clients[i], &b);
        }
        add_bulk(c, b.p ? b.p : "", (int)b.len);
        buf_free(&b);
        return 0;
    }
    if (str_eq_ci(argv[1], "NO-EVICT") || str_eq_ci(argv[1], "NO-TOUCH")) {
        add_ok(c);
        return 0;
    }
    add_err(c, "ERR Unknown subcommand or wrong number of arguments for '%s'. Try CLIENT HELP.", argv[1]->p);
    return 0;
}

static int cmd_command(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    int count = cmd_table_count();
    if (argc >= 2 && str_eq_ci(argv[1], "COUNT")) {
        add_long(c, count);
        return 0;
    }
    if (argc >= 2 && str_eq_ci(argv[1], "DOCS")) {
        add_map(c, 0);
        return 0;
    }
    if (argc >= 2 && str_eq_ci(argv[1], "INFO")) {
        if (argc == 2) {
            add_array(c, count);
            for (int i = 0; i < count; i++) {
                CPLUS_NULLABLE const Cmd *cm = cmd_at(i);
                if (!cm) continue;
                add_array(c, 6);
                add_bulk_cstr(c, cm->name);
                add_long(c, cm->arity);
                add_array(c, 0);
                add_long(c, 0);
                add_long(c, 0);
                add_long(c, 0);
            }
            return 0;
        }
        add_array(c, argc - 2);
        for (int i = 2; i < argc; i++) {
            CPLUS_NULLABLE const Cmd *cm = cmd_lookup(argv[i]->p, argv[i]->len);
            if (!cm) {
                add_null_array(c);
                continue;
            }
            add_array(c, 6);
            add_bulk_cstr(c, cm->name);
            add_long(c, cm->arity);
            add_array(c, 0);
            add_long(c, 0);
            add_long(c, 0);
            add_long(c, 0);
        }
        return 0;
    }
    if (argc >= 2) {
        add_err(c, "ERR Unknown subcommand or wrong number of arguments for '%s'. Try COMMAND HELP.", argv[1]->p);
        return 0;
    }
    add_array(c, count);
    for (int i = 0; i < count; i++) {
        CPLUS_NULLABLE const Cmd *cm = cmd_at(i);
        if (!cm) continue;
        add_array(c, 6);
        add_bulk_cstr(c, cm->name);
        add_long(c, cm->arity);
        int nflags = 0;
        if (cm->flags & CMD_WRITE) nflags++;
        if (cm->flags & CMD_ADMIN) nflags++;
        add_array(c, nflags);
        if (cm->flags & CMD_WRITE) add_simple(c, "write");
        if (cm->flags & CMD_ADMIN) add_simple(c, "admin");
        add_long(c, 0);
        add_long(c, 0);
        add_long(c, 0);
    }
    return 0;
}

static int cmd_config(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    if (argc < 2) {
        add_err(c, "ERR wrong number of arguments for 'config' command");
        return 0;
    }
    if (str_eq_ci(argv[1], "GET")) {
        if (argc < 3) {
            add_err(c, "ERR wrong number of arguments for 'config|get' command");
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
        add_map(c, matched);
        for (int i = 0; i < total; i++) {
            if (!take[i]) continue;
            add_bulk_cstr(c, kvs[i]);
            add_bulk_cstr(c, vvs[i]);
        }
        return 0;
    }
    if (str_eq_ci(argv[1], "SET")) {
        if (argc < 4 || (argc - 2) % 2 != 0) {
            add_err(c, "ERR wrong number of arguments for 'config|set' command");
            return 0;
        }
        for (int i = 2; i < argc; i += 2) {
            const char *k = argv[i]->p;
            const char *v = argv[i + 1]->p;
            if (strcasecmp(k, "dir") == 0) {
                struct stat st;
                if (stat(v, &st) != 0 || !S_ISDIR(st.st_mode)) {
                    add_err(c, "ERR Changing directory: No such file or directory");
                    return 0;
                }
                snprintf(g_srv.dir, sizeof(g_srv.dir), "%s", v);
            } else if (strcasecmp(k, "appendonly") == 0) {
                int want = strcasecmp(v, "yes") == 0;
                if (want && !g_srv.appendonly) {
                    g_srv.appendonly = 1;
                    aof_rewrite();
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
                    add_err(c, "ERR CONFIG SET failed - argument must be 'always', 'everysec' or 'no'");
                    return 0;
                }
            } else if (strcasecmp(k, "requirepass") == 0) {
                snprintf(g_srv.requirepass, sizeof(g_srv.requirepass), "%s", v);
            } else if (strcasecmp(k, "save") == 0 || strcasecmp(k, "maxmemory") == 0 || strcasecmp(k, "maxmemory-policy") == 0) {
                /* accepted and remembered as no-ops in this build */
            } else {
                add_err(c, "ERR Unsupported CONFIG parameter: %s", k);
                return 0;
            }
        }
        add_ok(c);
        return 0;
    }
    add_err(c, "ERR Unknown CONFIG subcommand or wrong number of arguments for '%s'", argv[1]->p);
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
    buf_init(&b);
    long long uptime = (now_ms() - g_srv.start_ms) / 1000LL;
    if (info_section_wanted(want, "server")) {
        buf_printf(&b, "# Server\r\ncredis_version:%s\r\nredis_version:%s\r\nredis_mode:standalone\r\nos:%s %s\r\narch_bits:64\r\nmultiplexing_api:poll\r\nprocess_id:%d\r\nprocess_supervised:no\r\ntcp_port:%d\r\nuptime_in_seconds:%lld\r\nuptime_in_days:%lld\r\nexecutable:credis\r\nconfig_file:\r\nio_threads_active:0\r\n\r\n",
                   CREDIS_VERSION, CREDIS_REDIS_COMPAT, "Darwin", "arm64", (int)getpid(), g_srv.port_actual, uptime, uptime / 86400LL);
    }
    if (info_section_wanted(want, "clients")) {
        buf_printf(&b, "# Clients\r\nconnected_clients:%d\r\nblocked_clients:0\r\ntracking_clients:0\r\nmaxclients:10000\r\n\r\n", g_nclients);
    }
    if (info_section_wanted(want, "memory")) {
        long long rss = proc_rss_bytes();
        buf_printf(&b, "# Memory\r\nused_memory:%lld\r\nused_memory_human:%.2fM\r\nused_memory_rss:%lld\r\nused_memory_peak:%lld\r\nused_memory_lua:0\r\nmaxmemory:%lld\r\nmaxmemory_policy:noeviction\r\nmem_fragmentation_ratio:1.00\r\nmem_allocator:libc\r\n\r\n",
                   rss, (double)rss / 1048576.0, rss, rss, g_srv.maxmemory);
    }
    if (info_section_wanted(want, "persistence")) {
        buf_printf(&b, "# Persistence\r\nloading:0\r\nrdb_changes_since_last_save:%llu\r\nrdb_bgsave_in_progress:0\r\nrdb_last_save_time:%lld\r\nrdb_last_bgsave_status:ok\r\nrdb_last_bgsave_time_sec:0\r\nrdb_current_bgsave_time_sec:-1\r\naof_enabled:%d\r\naof_rewrite_in_progress:%d\r\naof_last_rewrite_time_sec:0\r\naof_last_bgrewrite_status:ok\r\naof_last_write_status:ok\r\naof_current_size:%llu\r\naof_base_size:%llu\r\n\r\n",
                   (unsigned long long)(g_srv.dirty_changes % 1000000ULL), g_srv.last_save_time, g_srv.appendonly, g_srv.aof_rewriting, g_srv.aof_size, g_srv.aof_size);
    }
    if (info_section_wanted(want, "stats")) {
        long long elapsed = uptime > 0 ? uptime : 1;
        int psub_ch = 0, psub_pat = 0;
        Dict *seen = dict_new();
        for (int ci = 0; ci < g_nclients; ci++) {
            Client *t = g_clients[ci];
            if (!t) continue;
            psub_pat += t->npats;
            if (t->subs) {
                for (int bb = 0; bb < t->subs->nbuckets; bb++) {
                    CPLUS_NULLABLE DNode *dn = t->subs->buckets[bb];
                    while (dn) {
                        dict_put(seen, dn->key, dn->klen, (void *)0);
                        dn = dn->next;
                    }
                }
            }
        }
        psub_ch = seen->used;
        g_dict_free_plain(seen);
        buf_printf(&b, "# Stats\r\ntotal_connections_received:%llu\r\ntotal_commands_processed:%llu\r\ninstantaneous_ops_per_sec:%llu\r\ntotal_net_input_bytes:%llu\r\ntotal_net_output_bytes:%llu\r\nrejected_connections:0\r\nexpired_keys:%llu\r\nevicted_keys:0\r\nkeyspace_hits:%llu\r\nkeyspace_misses:%llu\r\npubsub_channels:%d\r\npubsub_patterns:%d\r\n\r\n",
                   g_srv.total_conns, g_srv.total_cmds, g_srv.total_cmds / (unsigned long long)elapsed,
                   g_srv.total_reads, g_srv.total_writes, g_srv.expired_keys, g_srv.keyspace_hits, g_srv.keyspace_misses,
                   psub_ch, psub_pat);
    }
    if (info_section_wanted(want, "replication")) {
        buf_printf(&b, "# Replication\r\nrole:master\r\nconnected_slaves:0\r\nmaster_failover_state:no-failover\r\nmaster_replid:%s\r\nmaster_replid2:0000000000000000000000000000000000000000\r\nmaster_repl_offset:0\r\nsecond_repl_offset:-1\r\nrepl_backlog_active:0\r\n\r\n",
                   "0000000000000000000000000000000000000000");
    }
    if (info_section_wanted(want, "cpu")) {
        buf_printf(&b, "# CPU\r\nused_cpu_sys:%.6f\r\nused_cpu_user:%.6f\r\nused_cpu_sys_children:0.000000\r\nused_cpu_user_children:0.000000\r\n\r\n",
                   proc_cpu_seconds(1), proc_cpu_seconds(0));
    }
    if (info_section_wanted(want, "commandstats")) {
        buf_adds(&b, "# Commandstats\r\n");
        int ncmds = cmd_table_count();
        for (int i = 0; i < ncmds && i < MAX_CMDS; i++) {
            CPLUS_NULLABLE const Cmd *cm = cmd_at(i);
            if (!cm) continue;
            unsigned long long calls = g_srv.cmd_calls[i];
            if (calls == 0) continue;
            unsigned long long usec = g_srv.cmd_usec[i];
            double per = calls > 0 ? (double)usec / (double)calls : 0.0;
            buf_printf(&b, "cmdstat_%s:calls=%llu,usec=%llu,usec_per_call=%.2f,rejected_calls=0,failed_calls=0\r\n",
                       cm->name, calls, usec, per);
        }
        buf_adds(&b, "\r\n");
    }
    if (info_section_wanted(want, "keyspace")) {
        buf_adds(&b, "# Keyspace\r\n");
        for (int i = 0; i < g_srv.ndbs; i++) {
            if (db_at(i)->used > 0) {
                buf_printf(&b, "db%d:keys=%d,expires=%d,avg_ttl=0\r\n", i, db_at(i)->used, db_at(i)->expires);
            }
        }
        buf_adds(&b, "\r\n");
    }
    add_bulk(c, b.p ? b.p : "", (int)b.len);
    buf_free(&b);
    return 0;
}

/* ------------------------------------------------------------------ */
/* Server control                                                      */
/* ------------------------------------------------------------------ */

static int cmd_dbsize(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    (void)argv;
    add_long(c, cur_db(c)->used);
    return 0;
}

static int flush_generic(Client *c, int all) {
    int from = all ? 0 : c->db;
    int to = all ? g_srv.ndbs : c->db + 1;
    for (int i = from; i < to; i++) {
        db_free(db_at(i));
        db_init(db_at(i));
        g_srv.flush_ver[i]++;
    }
    add_ok(c);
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
    add_array(c, 2);
    add_bulk(c, s1, n1);
    add_bulk(c, s2, n2);
    return 0;
}

static int cmd_save(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    (void)argv;
    if (persist_save_rdb("SAVE") != 0) add_err(c, "ERR snapshot failed");
    else add_ok(c);
    return 0;
}

static int cmd_bgsave(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    (void)argv;
    if (persist_save_rdb("BGSAVE") != 0) add_err(c, "ERR snapshot failed");
    else add_simple(c, "Background saving started");
    return 0;
}

static int cmd_lastsave(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    (void)argv;
    add_long(c, g_srv.last_save_time);
    return 0;
}

static int cmd_bgrewriteaof(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    (void)argv;
    if (!g_srv.appendonly) {
        add_err(c, "ERR appendonly is not enabled");
        return 0;
    }
    aof_rewrite();
    add_simple(c, "Background append only file rewriting started");
    return 0;
}

static int cmd_shutdown(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    int save = 1;
    for (int i = 1; i < argc; i++) {
        if (str_eq_ci(argv[i], "NOSAVE")) save = 0;
        else if (str_eq_ci(argv[i], "SAVE")) save = 1;
        else {
            add_err(c, "ERR syntax error");
            return 0;
        }
    }
    if (save) persist_save_rdb("SHUTDOWN");
    if (g_srv.aof_fd >= 0) fsync(g_srv.aof_fd);
    g_srv.running = 0;
    return 1;
}

static int cmd_reset(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    (void)argv;
    c->in_multi = 0;
    c->multi_dirty = 0;
    queue_clear(c);
    watches_clear(c);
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
    add_simple(c, "RESET");
    return 0;
}

static int cmd_monitor(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    (void)argv;
    c->is_monitor = 1;
    add_ok(c);
    return 0;
}

static int cmd_memory(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    if (argc < 2) {
        add_err(c, "ERR wrong number of arguments for 'memory' command");
        return 0;
    }
    if (str_eq_ci(argv[1], "USAGE") && argc >= 3) {
        CPLUS_NULLABLE KeyEntry *e = lookup_key(c, argv[2]);
        if (!e) {
            add_null(c);
            return 0;
        }
        long long sz = 64 + e->klen;
        if (e->type == OBJ_STRING) sz += e->o->s->len + 16;
        else if (e->type == OBJ_LIST) sz += (long long)e->o->l->len * 48;
        else if (e->type == OBJ_HASH) sz += (long long)e->o->h->used * 80;
        else if (e->type == OBJ_SET) sz += (long long)e->o->set->used * 64;
        else if (e->type == OBJ_ZSET) sz += (long long)e->o->z->d->used * 96;
        add_long(c, sz);
        return 0;
    }
    if (str_eq_ci(argv[1], "DOCTOR")) {
        add_bulk_cstr(c, "Sam, I have no memory problems");
        return 0;
    }
    add_err(c, "ERR Unknown subcommand or wrong number of arguments for '%s'", argv[1]->p);
    return 0;
}

static int cmd_debug(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    if (argc >= 2 && str_eq_ci(argv[1], "SLEEP") && argc >= 3) {
        double secs = 0;
        parse_double(argv[2]->p, &secs);
        if (secs > 0) usleep((useconds_t)(secs * 1e6));
        add_ok(c);
        return 0;
    }
    if (argc >= 2 && str_eq_ci(argv[1], "JMAP")) {
        add_ok(c);
        return 0;
    }
    add_err(c, "ERR DEBUG subcommand not supported");
    return 0;
}

static int cmd_lolwut(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)argc;
    (void)argv;
    add_bulk_cstr(c, "credis 1.0.0 — C+ speaks RESP now. Verily.");
    return 0;
}
/* ------------------------------------------------------------------ */
/* AOF (append-only file)                                              */
/* ------------------------------------------------------------------ */

static void aof_append_raw(const char *data, size_t len) {
    if (g_srv.aof_fd < 0) return;
    size_t off = 0;
    while (off < len) {
        ssize_t w = write(g_srv.aof_fd, data + off, len - off);
        if (w <= 0) {
            if (errno == EINTR) continue;
            return;
        }
        off += (size_t)w;
    }
    g_srv.aof_size += len;
    if (g_srv.appendfsync == 0) fsync(g_srv.aof_fd);
}

static void aof_maybe_sync(void) {
    if (g_srv.aof_fd < 0) return;
    if (g_srv.appendfsync == 1) {
        long long now = now_ms();
        if (now - g_srv.aof_last_sync_ms >= 1000) {
            fsync(g_srv.aof_fd);
            g_srv.aof_last_sync_ms = now;
        }
    }
}

static void propagate_command(Client *c, int argc, CPLUS_NULLABLE Str **argv) {
    (void)c;
    Buf b;
    buf_init(&b);
    buf_printf(&b, "*%d\r\n", argc);
    for (int i = 0; i < argc; i++) {
        buf_printf(&b, "$%d\r\n", argv[i]->len);
        buf_add(&b, argv[i]->p, (size_t)argv[i]->len);
        buf_add(&b, "\r\n", 2u);
    }
    aof_append_raw(b.p ? b.p : "", b.len);
    buf_free(&b);
}

static int aof_open_append(void) {
    char path[800];
    snprintf(path, sizeof(path), "%s/appendonly.aof", g_srv.dir);
    int fd = open(path, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd < 0) return -1;
    g_srv.aof_fd = fd;
    struct stat st;
    if (stat(path, &st) == 0) g_srv.aof_size = (unsigned long long)st.st_size;
    return 0;
}

static void aof_emit_cmd(Buf *b, int argc, const char **parts, const int *lens) {
    buf_printf(b, "*%d\r\n", argc);
    for (int i = 0; i < argc; i++) {
        buf_printf(b, "$%d\r\n", lens[i]);
        buf_add(b, parts[i], (size_t)lens[i]);
        buf_add(b, "\r\n", 2u);
    }
}

/* Rewrite the AOF as the minimal command stream for the current data set. */
static void aof_rewrite(void) {
    if (!g_srv.appendonly) return;
    g_srv.aof_rewriting = 1;
    char tmppath[800];
    char path[800];
    snprintf(path, sizeof(path), "%s/appendonly.aof", g_srv.dir);
    snprintf(tmppath, sizeof(tmppath), "%s/appendonly.aof.tmp", g_srv.dir);
    FILE *f = fopen(tmppath, "wb");
    if (!f) {
        g_srv.aof_rewriting = 0;
        return;
    }
    Buf b;
    buf_init(&b);
    for (int dbi = 0; dbi < g_srv.ndbs; dbi++) {
        Db *db = db_at(dbi);
        if (db->used == 0) continue;
        char sel[16];
        int sl = snprintf(sel, sizeof(sel), "%d", dbi);
        const char *sp[2] = {"SELECT", sel};
        int ssz[2] = {6, sl};
        aof_emit_cmd(&b, 2, sp, ssz);
        CPLUS_NULLABLE KeyEntry *e = db->head;
        while (e) {
            if (e->type == OBJ_STRING) {
                const char *sp2[3] = {"SET", e->key, e->o->s->p};
                int l2[3] = {3, e->klen, e->o->s->len};
                aof_emit_cmd(&b, 3, sp2, l2);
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
                            CPLUS_NULLABLE Str *sv = list_at(e->o->l, i);
                            pp[i + 2] = sv ? sv->p : "";
                            ll[i + 2] = sv ? sv->len : 0;
                        }
                        aof_emit_cmd(&b, n + 2, pp, ll);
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
                        aof_emit_cmd(&b, k, pp, ll);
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
                        aof_emit_cmd(&b, k, pp, ll);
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
                        aof_emit_cmd(&b, k, pp, ll);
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
                aof_emit_cmd(&b, 3, ep, el);
            }
            e = e->lnext;
        }
    }
    if (b.len > 0) fwrite(b.p, 1, b.len, f);
    fflush(f);
    fsync(fileno(f));
    fclose(f);
    rename(tmppath, path);
    if (g_srv.aof_fd >= 0) close(g_srv.aof_fd);
    aof_open_append();
    g_srv.last_aof_rewrite_ms = now_ms();
    g_srv.aof_rewriting = 0;
    buf_free(&b);
}

static int aof_replay(const char *path) {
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
        if (buf) raw_release(buf);
        return 0;
    }
    if (buf == (CPLUS_NULLABLE char *)0) {
        return -1;
    }
    if (got == 0) {
        raw_release(buf);
        return -1;
    }
    buf[got] = 0;
    Client *tmp = client_new(-1);
    if (!tmp) {
        raw_release(buf);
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
            tmp->out.len = 0;
            run_command(tmp, cmd, argc, argv);
            ncmd++;
        }
        for (int i = 0; i < argc; i++) str_free(argv[i]);
        free(argv);
    }
    client_free(tmp);
    raw_release(buf);
    if (last_good < got) truncate(path, (off_t)last_good);
    return ncmd;
}

/* ------------------------------------------------------------------ */
/* Snapshot (RDB-like binary file)                                     */
/* ------------------------------------------------------------------ */

#define SNAP_MAGIC "CRDB"
#define SNAP_VERSION 1u

static void wr_u8(Buf *b, unsigned char v) { buf_add(b, (const char *)&v, 1u); }
static void wr_u32(Buf *b, uint32_t v) { buf_add(b, (const char *)&v, 4u); }
static void wr_u64(Buf *b, uint64_t v) { buf_add(b, (const char *)&v, 8u); }

static void wr_str(Buf *b, const char *s, int len) {
    wr_u32(b, (uint32_t)len);
    if (len > 0) buf_add(b, s, (size_t)len);
}

static void wr_dbl(Buf *b, double d) { buf_add(b, (const char *)&d, 8u); }

static int persist_save_rdb(const char *why) {
    Buf b;
    buf_init(&b);
    buf_add(&b, SNAP_MAGIC, 4u);
    wr_u32(&b, SNAP_VERSION);
    wr_u64(&b, (uint64_t)now_ms());
    wr_u32(&b, (uint32_t)g_srv.ndbs);
    for (int dbi = 0; dbi < g_srv.ndbs; dbi++) {
        Db *db = db_at(dbi);
        wr_u32(&b, (uint32_t)dbi);
        wr_u64(&b, (uint64_t)db->used);
        CPLUS_NULLABLE KeyEntry *e = db->head;
        while (e) {
            wr_u8(&b, (unsigned char)e->type);
            wr_u64(&b, (uint64_t)e->expire_at);
            wr_str(&b, e->key, e->klen);
            if (e->type == OBJ_STRING) {
                wr_str(&b, e->o->s->p, e->o->s->len);
            } else if (e->type == OBJ_LIST) {
                wr_u32(&b, (uint32_t)e->o->l->len);
                for (int i = 0; i < e->o->l->len; i++) {
                    CPLUS_NULLABLE Str *s = list_at(e->o->l, i);
                    wr_str(&b, s ? s->p : "", s ? s->len : 0);
                }
            } else if (e->type == OBJ_HASH) {
                Dict *h = e->o->h;
                wr_u32(&b, (uint32_t)h->used);
                for (int i = 0; i < h->nbuckets; i++) {
                    CPLUS_NULLABLE DNode *dn = h->buckets[i];
                    while (dn) {
                        CPLUS_NULLABLE Str *v = (CPLUS_NULLABLE Str *)dn->val;
                        wr_str(&b, dn->key, dn->klen);
                        wr_str(&b, v ? v->p : "", v ? v->len : 0);
                        dn = dn->next;
                    }
                }
            } else if (e->type == OBJ_SET) {
                Dict *s = e->o->set;
                wr_u32(&b, (uint32_t)s->used);
                for (int i = 0; i < s->nbuckets; i++) {
                    CPLUS_NULLABLE DNode *dn = s->buckets[i];
                    while (dn) {
                        wr_str(&b, dn->key, dn->klen);
                        dn = dn->next;
                    }
                }
            } else if (e->type == OBJ_ZSET) {
                Zset *z = e->o->z;
                wr_u32(&b, (uint32_t)z->d->used);
                for (int i = 0; i < z->d->nbuckets; i++) {
                    CPLUS_NULLABLE DNode *dn = z->d->buckets[i];
                    while (dn) {
                        CPLUS_NULLABLE ZNode *zn = (CPLUS_NULLABLE ZNode *)dn->val;
                        wr_str(&b, dn->key, dn->klen);
                        wr_dbl(&b, zn ? zn->score : 0.0);
                        dn = dn->next;
                    }
                }
            }
            e = e->lnext;
        }
    }
    uint32_t crc = crc32_update(0u, (const unsigned char *)b.p, b.len);
    wr_u32(&b, crc);
    char tmppath[800];
    char path[800];
    snprintf(path, sizeof(path), "%s/%s", g_srv.dir, g_srv.dbfilename);
    snprintf(tmppath, sizeof(tmppath), "%s/%s.tmp", g_srv.dir, g_srv.dbfilename);
    FILE *f = fopen(tmppath, "wb");
    if (!f) {
        buf_free(&b);
        return -1;
    }
    size_t w = fwrite(b.p, 1, b.len, f);
    fflush(f);
    fsync(fileno(f));
    fclose(f);
    int rc = 0;
    if (w != b.len || rename(tmppath, path) != 0) rc = -1;
    buf_free(&b);
    g_srv.last_save_time = now_sec();
    g_srv.last_bgsave_ms = now_ms();
    g_srv.dirty_changes = 0;
    (void)why;
    return rc;
}

typedef struct Rd {
    const unsigned char *p;
    size_t len;
    size_t pos;
    int err;
} Rd;

static unsigned char rd_u8(Rd *r) {
    if (r->pos + 1u > r->len) {
        r->err = 1;
        return 0;
    }
    unsigned char v = r->p[r->pos];
    r->pos += 1u;
    return v;
}

static uint32_t rd_u32(Rd *r) {
    uint32_t v = 0;
    if (r->pos + 4u > r->len) {
        r->err = 1;
        return 0;
    }
    memcpy(&v, r->p + r->pos, 4u);
    r->pos += 4u;
    return v;
}

static uint64_t rd_u64(Rd *r) {
    uint64_t v = 0;
    if (r->pos + 8u > r->len) {
        r->err = 1;
        return 0;
    }
    memcpy(&v, r->p + r->pos, 8u);
    r->pos += 8u;
    return v;
}

static double rd_dbl(Rd *r) {
    double v = 0;
    if (r->pos + 8u > r->len) {
        r->err = 1;
        return 0;
    }
    memcpy(&v, r->p + r->pos, 8u);
    r->pos += 8u;
    return v;
}

static CPLUS_NULLABLE Str *rd_str(Rd *r) {
    uint32_t n = rd_u32(r);
    if (r->err || r->pos + n > r->len) {
        r->err = 1;
        return (CPLUS_NULLABLE Str *)0;
    }
    CPLUS_NULLABLE Str *s = str_new((const char *)(r->p + r->pos), (int)n);
    r->pos += n;
    return s;
}

static int persist_load_rdb(const char *path) {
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
        if (buf) raw_release(buf);
        return -1;
    }
    if (buf == (CPLUS_NULLABLE unsigned char *)0) {
        return -1;
    }
    if (got != (size_t)sz) {
        raw_release(buf);
        return -1;
    }
    if (memcmp(buf, SNAP_MAGIC, 4u) != 0) {
        raw_release(buf);
        return -1;
    }
    uint32_t crc_stored = 0;
    memcpy(&crc_stored, buf + got - 4u, 4u);
    uint32_t crc_calc = crc32_update(0u, buf, got - 4u);
    if (crc_stored != crc_calc) {
        raw_release(buf);
        return -2;
    }
    Rd r;
    r.p = buf;
    r.len = got - 4u;
    r.pos = 4u;
    r.err = 0;
    uint32_t ver = rd_u32(&r);
    (void)rd_u64(&r);
    uint32_t ndbs = rd_u32(&r);
    if (ver != SNAP_VERSION) {
        raw_release(buf);
        return -3;
    }
    for (uint32_t d = 0; d < ndbs && !r.err; d++) {
        uint32_t dbi = rd_u32(&r);
        uint64_t cnt = rd_u64(&r);
        if (dbi >= (uint32_t)g_srv.ndbs) {
            r.err = 1;
            break;
        }
        Db *db = db_at(dbi);
        for (uint64_t k = 0; k < cnt && !r.err; k++) {
            int type = (int)rd_u8(&r);
            long long exp = (long long)rd_u64(&r);
            CPLUS_NULLABLE Str *key = rd_str(&r);
            if (r.err || !key) {
                g_str_free(key);
                break;
            }
            CPLUS_NULLABLE Obj *o = obj_new(type);
            int wt = 0;
            CPLUS_NULLABLE KeyEntry *e = db_add((int)dbi, db, key->p, key->len, type, o, &wt);
            if (e && exp != 0) db_set_expire(db, e, exp);
            if (type == OBJ_STRING) {
                CPLUS_NULLABLE Str *v = rd_str(&r);
                if (v && o) {
                    o->s = v;
                } else g_str_free(v);
            } else if (type == OBJ_LIST) {
                uint32_t n = rd_u32(&r);
                if (o) o->l = list_new();
                for (uint32_t i = 0; i < n && !r.err; i++) {
                    CPLUS_NULLABLE Str *v = rd_str(&r);
                    if (v && o && o->l) list_push_tail(o->l, v);
                    else g_str_free(v);
                }
            } else if (type == OBJ_HASH) {
                uint32_t n = rd_u32(&r);
                if (o) o->h = dict_new();
                for (uint32_t i = 0; i < n && !r.err; i++) {
                    CPLUS_NULLABLE Str *fld = rd_str(&r);
                    CPLUS_NULLABLE Str *v = rd_str(&r);
                    if (fld && v && o && o->h) dict_put(o->h, fld->p, fld->len, (void *)v);
                    else g_str_free(v);
                    g_str_free(fld);
                }
            } else if (type == OBJ_SET) {
                uint32_t n = rd_u32(&r);
                if (o) o->set = dict_new();
                for (uint32_t i = 0; i < n && !r.err; i++) {
                    CPLUS_NULLABLE Str *m = rd_str(&r);
                    if (m && o && o->set) dict_put(o->set, m->p, m->len, (void *)0);
                    g_str_free(m);
                }
            } else if (type == OBJ_ZSET) {
                uint32_t n = rd_u32(&r);
                if (o) o->z = zset_new();
                for (uint32_t i = 0; i < n && !r.err; i++) {
                    CPLUS_NULLABLE Str *m = rd_str(&r);
                    double sc = rd_dbl(&r);
                    if (m && o && o->z) zset_add(o->z, m->p, m->len, sc);
                    g_str_free(m);
                }
            }
            g_str_free(key);
        }
    }
    int err = r.err;
    raw_release(buf);
    return err ? -4 : 0;
}

/* Load snapshot and/or AOF at startup. Returns number of commands replayed. */
static int persist_load_all(void) {
    char aofpath[800];
    char rdbfile[800];
    snprintf(aofpath, sizeof(aofpath), "%s/appendonly.aof", g_srv.dir);
    snprintf(rdbfile, sizeof(rdbfile), "%s/%s", g_srv.dir, g_srv.dbfilename);
    struct stat st;
    int replayed = 0;
    int has_aof = stat(aofpath, &st) == 0 && st.st_size > 0;
    int has_rdb = stat(rdbfile, &st) == 0 && st.st_size > 0;
    if (g_srv.appendonly && has_aof) {
        replayed = aof_replay(aofpath);
        if (aof_open_append() != 0) fprintf(stderr, "credis: warning: cannot open %s for append\n", aofpath);
        return replayed < 0 ? 0 : replayed;
    }
    if (has_rdb) {
        int rc = persist_load_rdb(rdbfile);
        if (rc != 0) {
            fprintf(stderr, "credis: warning: could not load snapshot %s (code %d)\n", rdbfile, rc);
        }
    }
    if (g_srv.appendonly) {
        if (has_aof) replayed = aof_replay(aofpath);
        if (aof_open_append() != 0) fprintf(stderr, "credis: warning: cannot open %s for append\n", aofpath);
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

static void client_read(Client *c) {
    char buf[16384];
    for (int i = 0; i < 64; i++) {
        ssize_t r = read(c->fd, buf, sizeof(buf));
        if (r > 0) {
            buf_add(&c->in, buf, (size_t)r);
            g_srv.total_reads += (unsigned long long)r;
            if (r < (ssize_t)sizeof(buf)) break;
            continue;
        }
        if (r == 0) {
            c->close_after = 1;
            break;
        }
        if (errno == EINTR) continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK) break;
        c->close_after = 1;
        break;
    }
    if (!c->close_after) process_input(c);
}

static void client_write(Client *c) {
    while (c->out.len > 0) {
        ssize_t w = write(c->fd, c->out.p, c->out.len);
        if (w > 0) {
            buf_consume(&c->out, (size_t)w);
            g_srv.total_writes += (unsigned long long)w;
        } else if (w < 0 && errno == EINTR) {
            continue;
        } else if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            break;
        } else {
            c->close_after = 1;
            break;
        }
    }
}

static void sweep_clients(void) {
    for (int i = 0; i < g_nclients;) {
        Client *c = g_clients[i];
        if (c->close_after) {
            if (c->out.len > 0) {
                ssize_t w = write(c->fd, c->out.p, c->out.len);
                (void)w;
            }
            client_free(c);
            clients_remove_at(i);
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
        if (g_nclients >= 10000) {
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
        clients_add(c);
        g_srv.total_conns++;
    }
}

static void active_expire(void) {
    for (int i = 0; i < g_srv.ndbs; i++) {
        int removed = db_expire_cycle(i, db_at(i), 200);
        g_srv.expired_keys += (unsigned long long)removed;
    }
}

static void event_loop(void) {
    int cap = 64;
    CPLUS_NULLABLE struct pollfd *pfds = (CPLUS_NULLABLE struct pollfd *)malloc(sizeof(struct pollfd) * (size_t)cap);
    if (!pfds) return;
    long long last_cron = now_ms();
    while (g_srv.running) {
        if (1 + g_nclients > cap) {
            int ncap = cap;
            while (ncap < 1 + g_nclients) ncap *= 2;
            CPLUS_NULLABLE struct pollfd *np = (CPLUS_NULLABLE struct pollfd *)realloc(pfds, sizeof(struct pollfd) * (size_t)ncap);
            if (!np) break;
            pfds = np;
            cap = ncap;
        }
        int nf = 1;
        pfds[0].fd = g_srv.listen_fd;
        pfds[0].events = POLLIN;
        pfds[0].revents = 0;
        for (int i = 0; i < g_nclients; i++) {
            Client *pollc = g_clients[i];
            pfds[nf].fd = pollc->fd;
            pfds[nf].events = POLLIN | (pollc->out.len > 0 ? POLLOUT : 0);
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
            int now_n = g_nclients;
            for (int i = 1; i < nf && i - 1 < now_n; i++) {
                int fd = pfds[i].fd;
                CPLUS_NULLABLE Client *pollc = (CPLUS_NULLABLE Client *)0;
                for (int k = 0; k < g_nclients; k++) {
                    if (g_clients[k]->fd == fd) {
                        pollc = g_clients[k];
                        break;
                    }
                }
                if (pollc == (CPLUS_NULLABLE Client *)0) continue;
                Client *pc = (Client *)pollc;
                if (pfds[i].revents & (POLLIN | POLLERR | POLLHUP)) client_read(pc);
                if (pfds[i].revents & POLLOUT) client_write(pc);
                if (pc->out.len > 0 && !pc->close_after) client_write(pc);
            }
        }
        long long now = now_ms();
        if (now - last_cron >= 100) {
            last_cron = now;
            active_expire();
            aof_maybe_sync();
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
    c->out.len = 0;
    if (c->out.p) c->out.p[0] = 0;
    CPLUS_NULLABLE Str **av = (CPLUS_NULLABLE Str **)calloc((size_t)argc, sizeof(Str *));
    for (int i = 0; i < argc; i++) av[i] = str_from(argv[i]);
    dispatch(c, argc, av);
    int n = (int)c->out.len;
    if (n >= outsz) n = outsz - 1;
    if (out) {
        if (c->out.p) {
            memcpy(out, c->out.p, (size_t)n);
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
    buf_init(&b);
    buf_printf(&b, "%s=%d", "answer", 42);
    st_check(b.len == 9 && strcmp(b.p, "answer=42") == 0, "buf printf");
    buf_consume(&b, 7);
    st_check(strcmp(b.p, "42") == 0, "buf consume");
    buf_free(&b);
    CPLUS_NULLABLE Str *s = str_from("hello");
    str_cat(s, " world", 6);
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
        dict_put(d, kb, (int)strlen(kb), (void *)(long)(i + 1));
    }
    int okall = 1;
    for (int i = 0; i < 500; i++) {
        snprintf(kb, sizeof(kb), "k%d", i);
        CPLUS_NULLABLE DNode *dn = dict_find(d, kb, (int)strlen(kb));
        if (!dn || (long)dn->val != (long)(i + 1)) okall = 0;
    }
    st_check(okall && d->used == 500, "dict insert/find 500 keys");
    int delok = 1;
    for (int i = 0; i < 500; i += 2) {
        snprintf(kb, sizeof(kb), "k%d", i);
        if (!dict_del(d, kb, (int)strlen(kb), (CPLUS_NULLABLE void **)0)) delok = 0;
    }
    st_check(delok && d->used == 250 && dict_find(d, "k0", 2) == (CPLUS_NULLABLE DNode *)0 && dict_find(d, "k1", 2) != (CPLUS_NULLABLE DNode *)0, "dict delete");
    g_dict_free_plain(d);
    /* 5. list deque wrap */
    List *l = list_new();
    for (int i = 0; i < 40; i++) {
        char t[8];
        snprintf(t, sizeof(t), "%d", i);
        if (i % 2 == 0) list_push_head(l, str_from(t));
        else list_push_tail(l, str_from(t));
    }
    int lprev = 1;
    int ev[20];
    for (int i = 0; i < 20; i++) ev[i] = (19 - i) * 2;
    for (int i = 0; i < 20; i++) {
        CPLUS_NULLABLE Str *v = list_at(l, i);
        char t[8];
        snprintf(t, sizeof(t), "%d", ev[i]);
        if (!v || !str_eqc(v, t)) lprev = 0;
    }
    for (int i = 0; i < 20; i++) {
        CPLUS_NULLABLE Str *v = list_at(l, 20 + i);
        char t[8];
        snprintf(t, sizeof(t), "%d", 1 + i * 2);
        if (!v || !str_eqc(v, t)) lprev = 0;
    }
    CPLUS_NULLABLE Str *ph = list_pop_head(l);
    CPLUS_NULLABLE Str *pt = list_pop_tail(l);
    st_check(lprev && ph && str_eqc(ph, "38") && pt && str_eqc(pt, "39") && l->len == 38, "list deque");
    g_str_free(ph);
    g_str_free(pt);
    g_list_free(l);
    /* 6. zset ordering */
    Zset *z = zset_new();
    zset_add(z, "c", 1, 3.0);
    zset_add(z, "a", 1, 1.0);
    zset_add(z, "b", 1, 2.0);
    zset_sort(z);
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
    Db *db0 = db_at(0);
    db0->head = (CPLUS_NULLABLE KeyEntry *)0;
    db0->tail = (CPLUS_NULLABLE KeyEntry *)0;
    db0->used = 0;
    db0->expires = 0;
    for (int i = 0; i < db0->nbuckets; i++) db0->buckets[i] = (CPLUS_NULLABLE KeyEntry *)0;
    int wt = 0;
    KeyEntry *ke = db_add(0, db0, "snapkey", 7, OBJ_STRING, obj_new_string("snapval", 7), &wt);
    if (ke) db_set_expire(db0, ke, now_ms() + 100000);
    int s1 = persist_save_rdb("selftest");
    st_check(s1 == 0, "snapshot write");
    /* wipe and reload */
    db_free(db0);
    db_init(db0);
    char rdbfile[800];
    snprintf(rdbfile, sizeof(rdbfile), "%s/%s", g_srv.dir, g_srv.dbfilename);
    int lr = persist_load_rdb(rdbfile);
    KeyEntry *ke2 = db_find(db0, "snapkey", 7);
    st_check(lr == 0 && ke2 && ke2->type == OBJ_STRING && str_eqc(ke2->o->s, "snapval") && ke2->expire_at > now_ms(), "snapshot reload");
    /* 10. AOF roundtrip */
    g_srv.appendonly = 1;
    aof_rewrite();
    db_free(db0);
    db_init(db0);
    int nrep = aof_replay_file_for_test();
    KeyEntry *ke3 = db_find(db0, "snapkey", 7);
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
    return aof_replay(path);
}

/* ------------------------------------------------------------------ */
/* Startup                                                             */
/* ------------------------------------------------------------------ */

static void on_signal(int sig) {
    (void)sig;
    g_srv.running = 0;
}

static void server_defaults(void) {
    memset(&g_srv, 0, sizeof(g_srv));
    g_srv.port = 6379;
    snprintf(g_srv.bind_addr, sizeof(g_srv.bind_addr), "127.0.0.1");
    snprintf(g_srv.dir, sizeof(g_srv.dir), ".");
    snprintf(g_srv.dbfilename, sizeof(g_srv.dbfilename), "dump.rdb");
    g_srv.appendonly = 0;
    g_srv.appendfsync = 1;
    g_srv.ndbs = 16;
    g_srv.listen_fd = -1;
    g_srv.aof_fd = -1;
    g_srv.running = 1;
    g_srv.start_ms = now_ms();
    g_srv.last_save_time = now_sec();
    g_srv.maxmemory = 0;
}

static int server_init_storage(void) {
    if (g_srv.ndbs < 1 || g_srv.ndbs > MAX_DBS) {
        fprintf(stderr, "credis: --databases must be between 1 and %d\n", MAX_DBS);
        return -1;
    }
    g_srv.dbs = (CPLUS_NULLABLE Db *)calloc((size_t)g_srv.ndbs, sizeof(Db));
    if (!g_srv.dbs) return -1;
    for (int i = 0; i < g_srv.ndbs; i++) db_init(db_at(i));
    g_srv.watchver = dict_new();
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
    server_defaults();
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
            if (server_init_storage() != 0) return 1;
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
    if (server_init_storage() != 0) return 1;
    persist_load_all();
    if (g_srv.appendonly && g_srv.aof_fd < 0) aof_open_append();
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
    for (int i = g_nclients - 1; i >= 0; i--) client_free(g_clients[i]);
    g_nclients = 0;
    if (g_srv.aof_fd >= 0) {
        fsync(g_srv.aof_fd);
        close(g_srv.aof_fd);
        g_srv.aof_fd = -1;
    }
    if (g_srv.listen_fd >= 0) close(g_srv.listen_fd);
    for (int i = 0; i < g_srv.ndbs; i++) db_free(db_at(i));
    return 0;
}
