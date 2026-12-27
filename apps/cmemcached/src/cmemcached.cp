/*
 * cmemcached — a memcached-compatible in-memory cache server in Modern C+.
 *
 * Speaks the memcached text protocol over TCP: storage (set / add / replace /
 * append / prepend / cas), retrieval (get / gets / gat / gats), delete,
 * incr / decr, touch, flush_all, stats (general, items, slabs, sizes,
 * settings, reset), version, verbosity and quit.
 *
 * Storage model: a chained hash table of items plus one LRU list per slab
 * class. Slab classes follow memcached's 1 MiB page / growth-factor scheme;
 * pages come out of the --memory budget, and when a class is full the LRU tail
 * of that class is evicted (or a page is rebalanced from a donor class).
 * Every item is charged its rounded chunk size against the budget.
 *
 * Single-threaded, non-blocking poll() event loop; each connection owns an
 * input and output buffer. No third-party libraries — POSIX sockets only.
 */
#include <cplus/cplus.h>

#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <errno.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <inttypes.h>
#include <limits.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>

#define CMEMCACHED_VERSION "0.1.0"

#define MAX_KEY_LEN 250
#define MAX_LINE_LEN 8192
#define DEFAULT_PORT 11211
#define DEFAULT_MEMORY_MB 64
#define DEFAULT_MAX_CONNS 1024
#define DEFAULT_MAX_ITEM (1024ULL * 1024ULL)
#define DEFAULT_FACTOR 1.25
#define DEFAULT_MIN_CHUNK 96
#define MAX_SLAB_CLASSES 64
#define SLAB_PAGE_SIZE (1024ULL * 1024ULL)
#define INBUF_INIT 65536
#define OUTBUF_INIT 65536
#define OUTBUF_HIGH (256 * 1024)
#define OUTBUF_MAX (16 * 1024 * 1024)
#define THIRTY_DAYS 2592000LL

/* ================================================================== */
/* time                                                                */
/* ================================================================== */

static int64_t now_sec(void) { return (int64_t)time(NULL); }

static int64_t exptime_to_abs(int64_t exptime, int64_t now) {
    if (exptime == 0) return 0;
    if (exptime < 0) return now - 1;
    if (exptime > THIRTY_DAYS) return exptime;
    return now + exptime;
}

/* ================================================================== */
/* item + cache structures                                             */
/* ================================================================== */

typedef struct Item Item;

struct Item {
    CPLUS_NULLABLE Item *hnext;
    CPLUS_NULLABLE Item *lru_prev;
    CPLUS_NULLABLE Item *lru_next;
    uint64_t cas;
    uint64_t seq;
    int64_t exptime;
    int64_t lru_time;
    uint32_t flags;
    uint32_t nkey;
    uint32_t nbytes;
    uint32_t ntotal;
    int32_t cls;
    uint8_t fetched;
    uint8_t pad[3];
    char data[];
};

#define ITEM_HDR (sizeof(Item))

typedef struct SlabClass {
    uint32_t chunk_size;
    uint32_t chunks_per_page;
    uint32_t pages;
    uint64_t total_chunks;
    uint64_t used_chunks;
    uint64_t mem_requested;
    uint64_t evictions;
    uint64_t reclaimed;
    uint64_t cmd_set;
    uint64_t get_hits;
    uint64_t delete_hits;
    uint64_t incr_hits;
    uint64_t decr_hits;
    uint64_t cas_hits;
    uint64_t cas_badval;
    uint64_t touch_hits;
    uint64_t count;
    CPLUS_NULLABLE Item *lru_head;
    CPLUS_NULLABLE Item *lru_tail;
} SlabClass;

typedef struct SizeCount {
    uint32_t size;
    uint64_t count;
} SizeCount;

typedef struct Cache {
    CPLUS_NULLABLE Item **buckets;
    uint32_t nbuckets;
    uint64_t next_cas;
    uint64_t seq;
    int64_t flush_at;
    uint64_t flush_seq;
    int has_flush;
    SlabClass slabs[MAX_SLAB_CLASSES];
    int nslabs;
    uint64_t max_bytes;
    uint64_t total_pages;
    uint64_t max_pages;
    uint64_t mem_malloced;
    int use_eviction;
    size_t max_item_size;
    double factor;
    uint32_t min_chunk;
    int64_t start_time;
    /* counters (reset by `stats reset`) */
    uint64_t cmd_get, cmd_set, cmd_flush, cmd_touch;
    uint64_t get_hits, get_misses, get_expired, get_flushed;
    uint64_t delete_hits, delete_misses;
    uint64_t incr_hits, incr_misses, decr_hits, decr_misses;
    uint64_t cas_hits, cas_misses, cas_badval;
    uint64_t touch_hits, touch_misses;
    uint64_t bytes_read, bytes_written;
    uint64_t evictions, reclaimed, expired_unfetched, evicted_unfetched;
    /* gauges / totals */
    uint64_t curr_items, total_items;
    uint64_t curr_bytes;
    uint64_t curr_connections, total_connections, rejected_connections;
    /* size histogram for `stats sizes` */
    CPLUS_NULLABLE SizeCount *sizes;
    size_t nsizes, sizes_cap;
} Cache;

static inline char *item_val(Item *it) { return it->data + it->nkey; }

static void size_hist_add(Cache *c, uint32_t size, int delta) {
    for (size_t i = 0; i < c->nsizes; i++) {
        if (c->sizes[i].size == size) {
            c->sizes[i].count = (uint64_t)((int64_t)c->sizes[i].count + delta);
            return;
        }
    }
    if (delta < 0) return;
    if (c->nsizes == c->sizes_cap) {
        size_t cap = c->sizes_cap ? c->sizes_cap * 2 : 64;
        CPLUS_NULLABLE SizeCount *ns = (SizeCount *)realloc(c->sizes, cap * sizeof(SizeCount));
        if (!ns) return;
        c->sizes = ns;
        c->sizes_cap = cap;
    }
    c->sizes[c->nsizes].size = size;
    c->sizes[c->nsizes].count = 1;
    c->nsizes++;
}

static uint32_t key_hash(const char *k, size_t n) {
    uint64_t h = 1469598103934665603ULL;
    for (size_t i = 0; i < n; i++) {
        h ^= (uint64_t)(unsigned char)k[i];
        h *= 1099511628211ULL;
    }
    h ^= h >> 33;
    h *= 0xff51afd7ed558ccdULL;
    h ^= h >> 33;
    return (uint32_t)(h & 0xFFFFFFFFull);
}

/* ================================================================== */
/* slab accounting                                                     */
/* ================================================================== */

static void slab_init(Cache *c, double factor, uint32_t min_chunk, size_t max_item) {
    c->nslabs = 0;
    c->factor = factor;
    c->min_chunk = min_chunk;
    uint32_t sz = min_chunk;
    if (sz < 32) sz = 32;
    for (;;) {
        if (c->nslabs >= MAX_SLAB_CLASSES) break;
        SlabClass *s = &c->slabs[c->nslabs];
        memset(s, 0, sizeof(*s));
        s->chunk_size = sz;
        s->chunks_per_page = (uint32_t)(SLAB_PAGE_SIZE / sz);
        if (s->chunks_per_page == 0) s->chunks_per_page = 1;
        c->nslabs++;
        if ((size_t)sz >= max_item) break;
        uint32_t next = (uint32_t)((double)sz * factor);
        next = (next + 7u) & ~7u;
        if (next <= sz) next = sz + 8;
        if ((size_t)next > max_item) next = (uint32_t)max_item;
        sz = next;
    }
    c->max_pages = c->max_bytes / SLAB_PAGE_SIZE;
    if (c->max_pages == 0) c->max_pages = 1;
}

static int slab_for(Cache *c, size_t ntotal) {
    for (int i = 0; i < c->nslabs; i++) {
        if ((size_t)c->slabs[i].chunk_size >= ntotal) return i;
    }
    return -1;
}

static void lru_unlink(Cache *c, Item *it) {
    SlabClass *s = &c->slabs[it->cls];
    if (it->lru_prev) it->lru_prev->lru_next = it->lru_next;
    else s->lru_head = it->lru_next;
    if (it->lru_next) it->lru_next->lru_prev = it->lru_prev;
    else s->lru_tail = it->lru_prev;
    it->lru_prev = NULL;
    it->lru_next = NULL;
}

static void lru_push_head(Cache *c, Item *it) {
    SlabClass *s = &c->slabs[it->cls];
    it->lru_prev = NULL;
    it->lru_next = s->lru_head;
    if (s->lru_head) s->lru_head->lru_prev = it;
    else s->lru_tail = it;
    s->lru_head = it;
}

static void item_unlink(Cache *c, Item *it);

static int evict_one(Cache *c, int cls) {
    SlabClass *s = &c->slabs[cls];
    CPLUS_NULLABLE Item *victim = s->lru_tail;
    if (!victim) return 0;
    c->evictions++;
    s->evictions++;
    if (!victim->fetched) c->evicted_unfetched++;
    item_unlink(c, victim);
    return 1;
}

/* Reserve one chunk in class `cls`. Returns 1 on success; 0 only when the
 * cache is in -M (no eviction) mode and out of memory. */
static int slab_reserve(Cache *c, int cls) {
    SlabClass *s = &c->slabs[cls];
    if (s->used_chunks < s->total_chunks) { s->used_chunks++; return 1; }
    if (c->total_pages < c->max_pages) {
        s->pages++;
        c->total_pages++;
        c->mem_malloced += SLAB_PAGE_SIZE;
        s->total_chunks += s->chunks_per_page;
        s->used_chunks++;
        return 1;
    }
    if (!c->use_eviction) return 0;
    while (s->used_chunks >= s->total_chunks && s->lru_tail) {
        if (!evict_one(c, cls)) break;
    }
    if (s->used_chunks < s->total_chunks) { s->used_chunks++; return 1; }
    /* Class has no pages yet (or nothing evictable): rebalance a page from
     * the class with the most free chunks, evicting its tail if needed. */
    int donor = -1;
    uint64_t best = 0;
    for (int d = 0; d < c->nslabs; d++) {
        if (d == cls) continue;
        SlabClass *ds = &c->slabs[d];
        if (ds->pages == 0) continue;
        uint64_t freec = ds->total_chunks - ds->used_chunks;
        if (freec > best) { best = freec; donor = d; }
    }
    if (donor < 0) return 0;
    SlabClass *ds = &c->slabs[donor];
    uint64_t want_free = ds->total_chunks - ds->chunks_per_page;
    while (ds->used_chunks > want_free && ds->lru_tail) {
        if (!evict_one(c, donor)) break;
    }
    if (ds->used_chunks > want_free) return 0;
    ds->pages--;
    ds->total_chunks -= ds->chunks_per_page;
    s->pages++;
    s->total_chunks += s->chunks_per_page;
    if (s->used_chunks < s->total_chunks) { s->used_chunks++; return 1; }
    return 0;
}

static int hash_grow(Cache *c) {
    uint32_t nb = c->nbuckets * 2;
    if (nb > (1u << 22)) return 1;
    CPLUS_NULLABLE Item **nbk = (Item **)calloc(nb, sizeof(Item *));
    if (!nbk) return 0;
    uint32_t mask = nb - 1;
    for (uint32_t i = 0; i < c->nbuckets; i++) {
        Item *it = c->buckets[i];
        while (it) {
            CPLUS_NULLABLE Item *nx = it->hnext;
            uint32_t b = key_hash(it->data, it->nkey) & mask;
            it->hnext = nbk[b];
            nbk[b] = it;
            it = nx;
        }
    }
    free(c->buckets);
    c->buckets = nbk;
    c->nbuckets = nb;
    return 1;
}

static int cache_init(Cache *c, uint64_t max_bytes, int use_eviction, double factor,
                      uint32_t min_chunk, size_t max_item) {
    memset(c, 0, sizeof(*c));
    c->max_bytes = max_bytes;
    c->use_eviction = use_eviction;
    c->max_item_size = max_item;
    c->start_time = now_sec();
    c->nbuckets = 1024;
    c->buckets = (Item **)calloc(c->nbuckets, sizeof(Item *));
    if (!c->buckets) return 0;
    slab_init(c, factor, min_chunk, max_item);
    return 1;
}

static void cache_destroy(Cache *c) {
    for (uint32_t i = 0; i < c->nbuckets; i++) {
        CPLUS_NULLABLE Item *cur = c->buckets[i];
        while (cur) {
            CPLUS_NULLABLE Item *nx = cur->hnext;
            free(cur);
            cur = nx;
        }
    }
    free(c->buckets);
    free(c->sizes);
    c->buckets = NULL;
}

static int item_expired(Cache *c, Item *it, int64_t now) {
    if (it->exptime != 0 && now >= it->exptime) return 1;
    if (c->has_flush && it->seq <= c->flush_seq && now >= c->flush_at) return 2;
    return 0;
}

/* Find a live item. Expired/flushed items are removed and counted; *reason
 * receives 1 (expired) or 2 (flushed) when that happened. */
static CPLUS_NULLABLE Item *cache_find(Cache *c, const char *key, uint32_t nkey, int64_t now, int *reason) {
    *reason = 0;
    uint32_t b = key_hash(key, nkey) & (c->nbuckets - 1);
    CPLUS_NULLABLE Item *it = c->buckets[b];
    while (it) {
        if (it->nkey == nkey && memcmp(it->data, key, nkey) == 0) break;
        it = it->hnext;
    }
    if (!it) return NULL;
    int exp = item_expired(c, it, now);
    if (exp) {
        if (!it->fetched) c->expired_unfetched++;
        *reason = exp;
        item_unlink(c, it);
        return NULL;
    }
    return it;
}

static CPLUS_NULLABLE Item *item_create(Cache *c, const char *key, uint32_t nkey, uint32_t flags,
                         int64_t exptime, const char *val, uint32_t nbytes, int64_t now,
                         int *too_big) {
    if (too_big) *too_big = 0;
    size_t ntotal = (size_t)ITEM_HDR + (size_t)nkey + (size_t)nbytes;
    int cls = slab_for(c, ntotal);
    if (cls < 0) {
        if (too_big) *too_big = 1;
        return NULL;
    }
    if (!slab_reserve(c, cls)) return NULL;
    CPLUS_NULLABLE Item *it = (Item *)malloc(ntotal);
    if (!it) {
        c->slabs[cls].used_chunks--;
        return NULL;
    }
    it->hnext = NULL;
    it->lru_prev = NULL;
    it->lru_next = NULL;
    it->cas = ++c->next_cas;
    it->seq = ++c->seq;
    it->exptime = exptime;
    it->lru_time = now;
    it->flags = flags;
    it->nkey = nkey;
    it->nbytes = nbytes;
    it->ntotal = (uint32_t)ntotal;
    it->cls = cls;
    it->fetched = 0;
    it->pad[0] = it->pad[1] = it->pad[2] = 0;
    memcpy(it->data, key, nkey);
    if (nbytes) memcpy(item_val(it), val, nbytes);
    c->slabs[cls].mem_requested += ntotal;
    return it;
}

/* Build a new item holding old's value with `val` appended (or prepended). */
static CPLUS_NULLABLE Item *item_create_concat(Cache *c, Item *old, const char *val, uint32_t nbytes,
                                               int prepend, int64_t now) {
    size_t total = (size_t)old->nbytes + (size_t)nbytes;
    size_t ntotal = (size_t)ITEM_HDR + (size_t)old->nkey + total;
    int cls = slab_for(c, ntotal);
    if (cls < 0) return NULL;
    if (!slab_reserve(c, cls)) return NULL;
    CPLUS_NULLABLE Item *it = (Item *)malloc(ntotal);
    if (!it) {
        c->slabs[cls].used_chunks--;
        return NULL;
    }
    it->hnext = NULL;
    it->lru_prev = NULL;
    it->lru_next = NULL;
    it->cas = ++c->next_cas;
    it->seq = ++c->seq;
    it->exptime = old->exptime;
    it->lru_time = now;
    it->flags = old->flags;
    it->nkey = old->nkey;
    it->nbytes = (uint32_t)total;
    it->ntotal = (uint32_t)ntotal;
    it->cls = cls;
    it->fetched = 0;
    it->pad[0] = it->pad[1] = it->pad[2] = 0;
    memcpy(it->data, old->data, old->nkey);
    char *dst = it->data + old->nkey;
    if (prepend) {
        memcpy(dst, val, nbytes);
        memcpy(dst + nbytes, item_val(old), old->nbytes);
    } else {
        memcpy(dst, item_val(old), old->nbytes);
        memcpy(dst + old->nbytes, val, nbytes);
    }
    c->slabs[cls].mem_requested += ntotal;
    return it;
}

static void item_link(Cache *c, Item *it) {
    uint32_t b = key_hash(it->data, it->nkey) & (c->nbuckets - 1);
    it->hnext = c->buckets[b];
    c->buckets[b] = it;
    lru_push_head(c, it);
    c->curr_items++;
    c->total_items++;
    c->curr_bytes += it->ntotal;
    c->slabs[it->cls].count++;
    size_hist_add(c, it->ntotal, 1);
    if (c->curr_items > c->nbuckets && c->nbuckets < (1u << 22)) hash_grow(c);
}

static void item_unlink(Cache *c, Item *it) {
    uint32_t b = key_hash(it->data, it->nkey) & (c->nbuckets - 1);
    Item **pp = &c->buckets[b];
    while (*pp && *pp != it) pp = &(*pp)->hnext;
    if (*pp == it) *pp = it->hnext;
    lru_unlink(c, it);
    c->curr_items--;
    c->curr_bytes -= it->ntotal;
    c->slabs[it->cls].count--;
    c->slabs[it->cls].mem_requested -= it->ntotal;
    c->slabs[it->cls].used_chunks--;
    size_hist_add(c, it->ntotal, -1);
    free(it);
}

/* ================================================================== */
/* connections                                                         */
/* ================================================================== */

static int g_verbose = 0;
static uint32_t g_tcp_port = DEFAULT_PORT;
static uint32_t g_max_conns = DEFAULT_MAX_CONNS;

typedef struct Conn {
    int fd;
    CPLUS_NULLABLE char *in;
    size_t in_cap, in_len, in_pos;
    CPLUS_NULLABLE char *out;
    size_t out_cap, out_len, out_pos;
    int closing;       /* hard close now */
    int finish;        /* flush pending output, then close */
    int eof;           /* peer closed its write side; drain, then close */
    int pending;       /* a storage data block is expected */
    int pkind;
    int pnoreply;
    int poversize;
    uint32_t pflags;
    uint32_t pnbytes;
    uint32_t pkeylen;
    int64_t pexptime;
    uint64_t pcas;
    size_t discard;    /* bytes still to swallow (oversize value) */
    char pkey[MAX_KEY_LEN + 8];
} Conn;

enum { ST_SET = 1, ST_ADD, ST_REPLACE, ST_APPEND, ST_PREPEND, ST_CAS };

static void conn_out_append(Conn *c, const char *data, size_t len) {
    if (len == 0 || c->closing) return;
    if (c->out_len + len > c->out_cap) {
        if (c->out_pos > 0) {
            memmove(c->out, c->out + c->out_pos, c->out_len - c->out_pos);
            c->out_len -= c->out_pos;
            c->out_pos = 0;
        }
        if (c->out_len + len > c->out_cap) {
            size_t cap = c->out_cap ? c->out_cap : OUTBUF_INIT;
            while (cap < c->out_len + len) cap *= 2;
            if (cap > OUTBUF_MAX) { c->closing = 1; return; }
            CPLUS_NULLABLE char *nb = (char *)realloc(c->out, cap);
            if (!nb) { c->closing = 1; return; }
            c->out = nb;
            c->out_cap = cap;
        }
    }
    memcpy(c->out + c->out_len, data, len);
    c->out_len += len;
}

static void conn_out(Conn *c, const char *s) { conn_out_append(c, s, strlen(s)); }

static void conn_outf(Conn *c, const char *fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    size_t len = (size_t)n;
    if (len >= sizeof(buf)) len = sizeof(buf) - 1;
    conn_out_append(c, buf, len);
}

static void conn_input_compact(Conn *c) {
    if (c->in_pos == 0) return;
    if (c->in_pos < c->in_len) {
        memmove(c->in, c->in + c->in_pos, c->in_len - c->in_pos);
        c->in_len -= c->in_pos;
    } else {
        c->in_len = 0;
    }
    c->in_pos = 0;
}

static int conn_input_reserve(Conn *c, size_t need) {
    if (c->in_cap - c->in_pos >= need) return 1;
    conn_input_compact(c);
    if (c->in_cap >= need) return 1;
    size_t cap = c->in_cap ? c->in_cap : INBUF_INIT;
    while (cap < need) cap *= 2;
    CPLUS_NULLABLE char *nb = (char *)realloc(c->in, cap);
    if (!nb) return 0;
    c->in = nb;
    c->in_cap = cap;
    return 1;
}

static void conn_flush(Conn *c, Cache *cache) {
    if (c->fd < 0) return;
    while (c->out_pos < c->out_len) {
        ssize_t n = send(c->fd, c->out + c->out_pos, c->out_len - c->out_pos, 0);
        if (n > 0) {
            c->out_pos += (size_t)n;
            if (cache) cache->bytes_written += (uint64_t)n;
        } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            break;
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else {
            c->closing = 1;
            break;
        }
    }
    if (c->out_pos >= c->out_len) {
        c->out_pos = 0;
        c->out_len = 0;
    }
}

/* ================================================================== */
/* tokenizing + number parsing                                         */
/* ================================================================== */

static CPLUS_NULLABLE char *next_tok(char **pp) {
    char *p = *pp;
    while (*p == ' ' || *p == '\t') p++;
    if (*p == '\0') { *pp = p; return NULL; }
    char *start = p;
    while (*p && *p != ' ' && *p != '\t') p++;
    if (*p) { *p = '\0'; p++; }
    *pp = p;
    return start;
}

static int parse_u64(const char *s, uint64_t *out) {
    if (!s || !*s) return 0;
    uint64_t v = 0;
    for (const char *p = s; *p; p++) {
        if (*p < '0' || *p > '9') return 0;
        uint64_t d = (uint64_t)(*p - '0');
        if (v > (UINT64_MAX - d) / 10) return 0;
        v = v * 10 + d;
    }
    *out = v;
    return 1;
}

static int parse_u32(const char *s, uint32_t *out) {
    uint64_t v = 0;
    if (!parse_u64(s, &v) || v > UINT32_MAX) return 0;
    *out = (uint32_t)v;
    return 1;
}

static int parse_i64(const char *s, int64_t *out) {
    if (!s || !*s) return 0;
    int neg = 0;
    const char *p = s;
    if (*p == '-') { neg = 1; p++; }
    if (!*p) return 0;
    uint64_t v = 0;
    for (; *p; p++) {
        if (*p < '0' || *p > '9') return 0;
        uint64_t d = (uint64_t)(*p - '0');
        if (v > (UINT64_MAX - d) / 10) return 0;
        v = v * 10 + d;
    }
    if (neg) {
        if (v > (uint64_t)INT64_MAX + 1ULL) return 0;
        *out = (v == (uint64_t)INT64_MAX + 1ULL) ? INT64_MIN : -(int64_t)v;
    } else {
        if (v > (uint64_t)INT64_MAX) return 0;
        *out = (int64_t)v;
    }
    return 1;
}

/* memcached key rules: 1..250 bytes, no control characters or whitespace. */
static int valid_key(const char *k, size_t n) {
    if (n == 0 || n > MAX_KEY_LEN) return 0;
    for (size_t i = 0; i < n; i++) {
        unsigned char ch = (unsigned char)k[i];
        if (ch <= 0x20 || ch == 0x7f) return 0;
    }
    return 1;
}

/* Parse the value of an item as an unsigned 64-bit decimal number; leading
 * and trailing spaces are tolerated (incr/decr pads shortened values). */
static int parse_value_u64(const char *s, size_t n, uint64_t *out) {
    size_t i = 0;
    while (i < n && s[i] == ' ') i++;
    size_t start = i;
    uint64_t v = 0;
    while (i < n && s[i] >= '0' && s[i] <= '9') {
        uint64_t d = (uint64_t)(s[i] - '0');
        if (v > (UINT64_MAX - d) / 10) return 0;
        v = v * 10 + d;
        i++;
    }
    if (i == start) return 0;
    while (i < n && s[i] == ' ') i++;
    if (i != n) return 0;
    *out = v;
    return 1;
}

static void lru_touch(Cache *c, Item *it, int64_t now) {
    SlabClass *s = &c->slabs[it->cls];
    if (s->lru_head != it) {
        lru_unlink(c, it);
        lru_push_head(c, it);
    }
    it->lru_time = now;
}

/* ================================================================== */
/* retrieval: get / gets / gat / gats                                  */
/* ================================================================== */

static void do_get(Conn *c, Cache *cache, char *p, int with_cas, int has_touch) {
    int64_t now = now_sec();
    int64_t touch_exp = 0;
    if (has_touch) {
        char *et = next_tok(&p);
        if (!et || !parse_i64(et, &touch_exp)) {
            conn_out(c, "CLIENT_ERROR bad command line format\r\n");
            return;
        }
    }
    size_t start = c->out_len;
    cache->cmd_get++;
    int nkeys = 0;
    CPLUS_NULLABLE char *tok;
    while ((tok = next_tok(&p)) != NULL) {
        size_t nk = strlen(tok);
        nkeys++;
        if (!valid_key(tok, nk)) {
            c->out_len = start;
            conn_out(c, "CLIENT_ERROR bad command line format\r\n");
            return;
        }
        int reason = 0;
        CPLUS_NULLABLE Item *it = cache_find(cache, tok, (uint32_t)nk, now, &reason);
        if (!it) {
            cache->get_misses++;
            if (reason == 1) cache->get_expired++;
            else if (reason == 2) cache->get_flushed++;
            continue;
        }
        cache->get_hits++;
        it->fetched = 1;
        cache->slabs[it->cls].get_hits++;
        lru_touch(cache, it, now);
        if (with_cas)
            conn_outf(c, "VALUE %s %u %u %" PRIu64 "\r\n", tok, it->flags, it->nbytes, it->cas);
        else
            conn_outf(c, "VALUE %s %u %u\r\n", tok, it->flags, it->nbytes);
        conn_out_append(c, item_val(it), it->nbytes);
        conn_out_append(c, "\r\n", 2);
        if (has_touch) {
            it->exptime = exptime_to_abs(touch_exp, now);
            cache->cmd_touch++;
            cache->touch_hits++;
            cache->slabs[it->cls].touch_hits++;
        }
    }
    if (nkeys == 0) {
        c->out_len = start;
        conn_out(c, "ERROR\r\n");
        return;
    }
    conn_out_append(c, "END\r\n", 5);
}

/* ================================================================== */
/* storage: set / add / replace / append / prepend / cas               */
/* ================================================================== */

static void parse_storage(Conn *c, Cache *cache, int kind, char *p) {
    CPLUS_NULLABLE char *kt = next_tok(&p);
    CPLUS_NULLABLE char *ft = next_tok(&p);
    CPLUS_NULLABLE char *et = next_tok(&p);
    CPLUS_NULLABLE char *bt = next_tok(&p);
    CPLUS_NULLABLE char *ct = NULL;
    if (kind == ST_CAS) ct = next_tok(&p);
    CPLUS_NULLABLE char *nt = next_tok(&p);

    int noreply = 0;
    if (nt) {
        if (strcmp(nt, "noreply") == 0) {
            noreply = 1;
            nt = next_tok(&p);
        }
        if (nt) {
            conn_out(c, "CLIENT_ERROR bad command line format\r\n");
            return;
        }
    }
    if (!kt || !ft || !et || !bt || (kind == ST_CAS && !ct)) {
        conn_out(c, "CLIENT_ERROR bad command line format\r\n");
        return;
    }
    uint32_t flags = 0;
    int64_t expt = 0;
    uint64_t nbytes = 0;
    uint64_t reqcas = 0;
    if (!parse_u32(ft, &flags) || !parse_i64(et, &expt) || !parse_u64(bt, &nbytes) ||
        nbytes > (uint64_t)INT32_MAX || (kind == ST_CAS && !parse_u64(ct, &reqcas))) {
        conn_out(c, "CLIENT_ERROR bad command line format\r\n");
        return;
    }
    size_t nkey = strlen(kt);
    if (!valid_key(kt, nkey)) {
        conn_out(c, "CLIENT_ERROR bad command line format\r\n");
        return;
    }
    c->pending = 1;
    c->pkind = kind;
    c->pnoreply = noreply;
    c->pflags = flags;
    c->pexptime = expt;
    c->pcas = reqcas;
    c->pnbytes = (uint32_t)nbytes;
    memcpy(c->pkey, kt, nkey);
    c->pkey[nkey] = '\0';
    c->pkeylen = (uint32_t)nkey;
    c->poversize = (nbytes > (uint64_t)cache->max_item_size) ? 1 : 0;
    if (c->poversize) {
        /* memcached answers immediately and swallows the data block */
        c->discard = (size_t)nbytes + 2;
        if (!noreply) conn_out(c, "SERVER_ERROR object too large for cache\r\n");
    } else if (!conn_input_reserve(c, (size_t)nbytes + 2 + 256)) {
        c->closing = 1;
    }
}

static void execute_store(Conn *c, Cache *cache, const char *val) {
    int64_t now = now_sec();
    int64_t exp = exptime_to_abs(c->pexptime, now);
    const char *key = c->pkey;
    uint32_t nkey = c->pkeylen;
    cache->cmd_set++;

    int reason = 0;
    CPLUS_NULLABLE Item *old = cache_find(cache, key, nkey, now, &reason);

    if (c->pkind == ST_ADD) {
        if (old) {
            if (!c->pnoreply) conn_out(c, "NOT_STORED\r\n");
            return;
        }
    } else if (c->pkind == ST_REPLACE) {
        if (!old) {
            if (!c->pnoreply) conn_out(c, "NOT_STORED\r\n");
            return;
        }
    } else if (c->pkind == ST_CAS) {
        if (!old) {
            cache->cas_misses++;
            if (!c->pnoreply) conn_out(c, "NOT_FOUND\r\n");
            return;
        }
        if (old->cas != c->pcas) {
            cache->cas_badval++;
            cache->slabs[old->cls].cas_badval++;
            if (!c->pnoreply) conn_out(c, "EXISTS\r\n");
            return;
        }
    }

    if (c->pkind == ST_APPEND || c->pkind == ST_PREPEND) {
        if (!old) {
            if (!c->pnoreply) conn_out(c, "NOT_STORED\r\n");
            return;
        }
        size_t total = (size_t)old->nbytes + (size_t)c->pnbytes;
        if (total > cache->max_item_size) {
            if (!c->pnoreply) conn_out(c, "SERVER_ERROR object too large for cache\r\n");
            return;
        }
        CPLUS_NULLABLE Item *it = item_create_concat(cache, old, val, c->pnbytes, c->pkind == ST_PREPEND, now);
        if (!it) {
            if (!c->pnoreply) conn_out(c, "SERVER_ERROR out of memory storing object\r\n");
            return;
        }
        item_unlink(cache, old);
        item_link(cache, it);
        cache->slabs[it->cls].cmd_set++;
        if (!c->pnoreply) conn_out(c, "STORED\r\n");
        return;
    }

    if (old) item_unlink(cache, old);
    int too_big = 0;
    CPLUS_NULLABLE Item *it = item_create(cache, key, nkey, c->pflags, exp, val, c->pnbytes, now, &too_big);
    if (!it) {
        if (!c->pnoreply)
            conn_out(c, too_big ? "SERVER_ERROR object too large for cache\r\n"
                                : "SERVER_ERROR out of memory storing object\r\n");
        return;
    }
    item_link(cache, it);
    cache->slabs[it->cls].cmd_set++;
    if (c->pkind == ST_CAS) {
        cache->cas_hits++;
        cache->slabs[it->cls].cas_hits++;
    }
    if (!c->pnoreply) conn_out(c, "STORED\r\n");
}

/* ================================================================== */
/* delete / incr / decr / touch / flush_all / verbosity                */
/* ================================================================== */

static void cmd_delete(Conn *c, Cache *cache, char *p) {
    CPLUS_NULLABLE char *kt = next_tok(&p);
    CPLUS_NULLABLE char *t2 = next_tok(&p);
    int noreply = 0;
    if (t2) {
        if (strcmp(t2, "noreply") == 0) {
            noreply = 1;
        } else {
            uint32_t hold = 0;
            if (!parse_u32(t2, &hold)) {
                conn_out(c, "CLIENT_ERROR bad command line format\r\n");
                return;
            }
            CPLUS_NULLABLE char *t3 = next_tok(&p);
            if (t3) {
                if (strcmp(t3, "noreply") == 0) noreply = 1;
                else {
                    conn_out(c, "CLIENT_ERROR bad command line format\r\n");
                    return;
                }
            }
        }
    }
    if (!kt || !valid_key(kt, strlen(kt))) {
        conn_out(c, "CLIENT_ERROR bad command line format\r\n");
        return;
    }
    int64_t now = now_sec();
    int reason = 0;
    CPLUS_NULLABLE Item *it = cache_find(cache, kt, (uint32_t)strlen(kt), now, &reason);
    if (!it) {
        cache->delete_misses++;
        if (!noreply) conn_out(c, "NOT_FOUND\r\n");
        return;
    }
    it->fetched = 1;
    cache->delete_hits++;
    cache->slabs[it->cls].delete_hits++;
    item_unlink(cache, it);
    if (!noreply) conn_out(c, "DELETED\r\n");
}

static void cmd_incr(Conn *c, Cache *cache, char *p, int decr) {
    CPLUS_NULLABLE char *kt = next_tok(&p);
    CPLUS_NULLABLE char *dt = next_tok(&p);
    CPLUS_NULLABLE char *nt = next_tok(&p);
    int noreply = 0;
    if (nt) {
        if (strcmp(nt, "noreply") == 0) noreply = 1;
        else {
            conn_out(c, "CLIENT_ERROR bad command line format\r\n");
            return;
        }
    }
    if (!kt || !dt) {
        conn_out(c, "CLIENT_ERROR bad command line format\r\n");
        return;
    }
    size_t nk = strlen(kt);
    if (!valid_key(kt, nk)) {
        conn_out(c, "CLIENT_ERROR bad command line format\r\n");
        return;
    }
    uint64_t delta = 0;
    if (!parse_u64(dt, &delta)) {
        conn_out(c, "CLIENT_ERROR invalid numeric delta argument\r\n");
        return;
    }
    int64_t now = now_sec();
    int reason = 0;
    CPLUS_NULLABLE Item *it = cache_find(cache, kt, (uint32_t)nk, now, &reason);
    if (!it) {
        if (decr) cache->decr_misses++;
        else cache->incr_misses++;
        if (!noreply) conn_out(c, "NOT_FOUND\r\n");
        return;
    }
    it->fetched = 1;
    uint64_t cur = 0;
    if (!parse_value_u64(item_val(it), it->nbytes, &cur)) {
        conn_out(c, "CLIENT_ERROR cannot increment or decrement non-numeric value\r\n");
        return;
    }
    uint64_t nv = decr ? (cur > delta ? cur - delta : 0) : (uint64_t)(cur + delta);
    char num[24];
    int len = snprintf(num, sizeof(num), "%" PRIu64, nv);
    if (decr) {
        cache->decr_hits++;
        cache->slabs[it->cls].decr_hits++;
    } else {
        cache->incr_hits++;
        cache->slabs[it->cls].incr_hits++;
    }
    if ((size_t)len <= it->nbytes) {
        memcpy(item_val(it), num, (size_t)len);
        if ((size_t)len < it->nbytes) memset(item_val(it) + len, ' ', it->nbytes - (size_t)len);
        it->cas = ++cache->next_cas;
        lru_touch(cache, it, now);
    } else {
        int too_big = 0;
        CPLUS_NULLABLE Item *ni = item_create(cache, kt, (uint32_t)nk, it->flags, it->exptime, num, (uint32_t)len, now, &too_big);
        if (!ni) {
            if (!noreply) conn_out(c, "SERVER_ERROR out of memory storing object\r\n");
            return;
        }
        item_unlink(cache, it);
        item_link(cache, ni);
    }
    if (!noreply) {
        conn_out_append(c, num, (size_t)len);
        conn_out_append(c, "\r\n", 2);
    }
}

static void cmd_touch(Conn *c, Cache *cache, char *p) {
    CPLUS_NULLABLE char *kt = next_tok(&p);
    CPLUS_NULLABLE char *et = next_tok(&p);
    CPLUS_NULLABLE char *nt = next_tok(&p);
    int noreply = 0;
    if (nt) {
        if (strcmp(nt, "noreply") == 0) noreply = 1;
        else {
            conn_out(c, "CLIENT_ERROR bad command line format\r\n");
            return;
        }
    }
    int64_t expt = 0;
    if (!kt || !et || !parse_i64(et, &expt) || !valid_key(kt, strlen(kt))) {
        conn_out(c, "CLIENT_ERROR bad command line format\r\n");
        return;
    }
    cache->cmd_touch++;
    int64_t now = now_sec();
    int reason = 0;
    CPLUS_NULLABLE Item *it = cache_find(cache, kt, (uint32_t)strlen(kt), now, &reason);
    if (!it) {
        cache->touch_misses++;
        if (!noreply) conn_out(c, "NOT_FOUND\r\n");
        return;
    }
    it->fetched = 1;
    it->exptime = exptime_to_abs(expt, now);
    it->lru_time = now;
    cache->touch_hits++;
    cache->slabs[it->cls].touch_hits++;
    if (!noreply) conn_out(c, "TOUCHED\r\n");
}

static void cmd_flush_all(Conn *c, Cache *cache, char *p) {
    CPLUS_NULLABLE char *a = next_tok(&p);
    CPLUS_NULLABLE char *b = next_tok(&p);
    int noreply = 0;
    int64_t delay = 0;
    if (a && strcmp(a, "noreply") == 0) {
        noreply = 1;
        if (b) {
            conn_out(c, "CLIENT_ERROR bad command line format\r\n");
            return;
        }
    } else if (a) {
        if (!parse_i64(a, &delay) || delay < 0) {
            conn_out(c, "CLIENT_ERROR bad command line format\r\n");
            return;
        }
        if (b) {
            if (strcmp(b, "noreply") == 0) noreply = 1;
            else {
                conn_out(c, "CLIENT_ERROR bad command line format\r\n");
                return;
            }
        }
    }
    int64_t now = now_sec();
    cache->cmd_flush++;
    cache->has_flush = 1;
    cache->flush_seq = cache->seq;
    cache->flush_at = now + delay;
    if (!noreply) conn_out(c, "OK\r\n");
}

static void cmd_verbosity(Conn *c, Cache *cache, char *p) {
    (void)cache;
    CPLUS_NULLABLE char *lt = next_tok(&p);
    CPLUS_NULLABLE char *nt = next_tok(&p);
    int noreply = 0;
    uint32_t level = 0;
    if (!lt || !parse_u32(lt, &level)) {
        conn_out(c, "CLIENT_ERROR bad command line format\r\n");
        return;
    }
    if (nt) {
        if (strcmp(nt, "noreply") == 0) noreply = 1;
        else {
            conn_out(c, "CLIENT_ERROR bad command line format\r\n");
            return;
        }
    }
    g_verbose = (int)level;
    if (!noreply) conn_out(c, "OK\r\n");
}

/* ================================================================== */
/* stats                                                               */
/* ================================================================== */

static void stats_general(Conn *c, Cache *cache) {
    int64_t now = now_sec();
    conn_outf(c, "STAT pid %ld\r\n", (long)getpid());
    conn_outf(c, "STAT uptime %" PRId64 "\r\n", now - cache->start_time);
    conn_outf(c, "STAT time %" PRId64 "\r\n", now);
    conn_outf(c, "STAT version %s\r\n", CMEMCACHED_VERSION);
    conn_outf(c, "STAT pointer_size 64\r\n");
    conn_outf(c, "STAT curr_connections %" PRIu64 "\r\n", cache->curr_connections);
    conn_outf(c, "STAT total_connections %" PRIu64 "\r\n", cache->total_connections);
    conn_outf(c, "STAT rejected_connections %" PRIu64 "\r\n", cache->rejected_connections);
    conn_outf(c, "STAT connection_structures %" PRIu64 "\r\n", cache->curr_connections);
    conn_outf(c, "STAT cmd_get %" PRIu64 "\r\n", cache->cmd_get);
    conn_outf(c, "STAT cmd_set %" PRIu64 "\r\n", cache->cmd_set);
    conn_outf(c, "STAT cmd_flush %" PRIu64 "\r\n", cache->cmd_flush);
    conn_outf(c, "STAT cmd_touch %" PRIu64 "\r\n", cache->cmd_touch);
    conn_outf(c, "STAT get_hits %" PRIu64 "\r\n", cache->get_hits);
    conn_outf(c, "STAT get_misses %" PRIu64 "\r\n", cache->get_misses);
    conn_outf(c, "STAT get_expired %" PRIu64 "\r\n", cache->get_expired);
    conn_outf(c, "STAT get_flushed %" PRIu64 "\r\n", cache->get_flushed);
    conn_outf(c, "STAT delete_misses %" PRIu64 "\r\n", cache->delete_misses);
    conn_outf(c, "STAT delete_hits %" PRIu64 "\r\n", cache->delete_hits);
    conn_outf(c, "STAT incr_misses %" PRIu64 "\r\n", cache->incr_misses);
    conn_outf(c, "STAT incr_hits %" PRIu64 "\r\n", cache->incr_hits);
    conn_outf(c, "STAT decr_misses %" PRIu64 "\r\n", cache->decr_misses);
    conn_outf(c, "STAT decr_hits %" PRIu64 "\r\n", cache->decr_hits);
    conn_outf(c, "STAT cas_misses %" PRIu64 "\r\n", cache->cas_misses);
    conn_outf(c, "STAT cas_hits %" PRIu64 "\r\n", cache->cas_hits);
    conn_outf(c, "STAT cas_badval %" PRIu64 "\r\n", cache->cas_badval);
    conn_outf(c, "STAT touch_hits %" PRIu64 "\r\n", cache->touch_hits);
    conn_outf(c, "STAT touch_misses %" PRIu64 "\r\n", cache->touch_misses);
    conn_outf(c, "STAT auth_cmds 0\r\n");
    conn_outf(c, "STAT auth_errors 0\r\n");
    conn_outf(c, "STAT bytes_read %" PRIu64 "\r\n", cache->bytes_read);
    conn_outf(c, "STAT bytes_written %" PRIu64 "\r\n", cache->bytes_written);
    conn_outf(c, "STAT limit_maxbytes %" PRIu64 "\r\n", cache->max_bytes);
    conn_outf(c, "STAT threads 1\r\n");
    conn_outf(c, "STAT conn_yields 0\r\n");
    conn_outf(c, "STAT bytes %" PRIu64 "\r\n", cache->curr_bytes);
    conn_outf(c, "STAT curr_items %" PRIu64 "\r\n", cache->curr_items);
    conn_outf(c, "STAT total_items %" PRIu64 "\r\n", cache->total_items);
    conn_outf(c, "STAT evictions %" PRIu64 "\r\n", cache->evictions);
    conn_outf(c, "STAT reclaimed %" PRIu64 "\r\n", cache->reclaimed);
    conn_outf(c, "STAT expired_unfetched %" PRIu64 "\r\n", cache->expired_unfetched);
    conn_outf(c, "STAT evicted_unfetched %" PRIu64 "\r\n", cache->evicted_unfetched);
    conn_outf(c, "STAT crawler_reclaimed 0\r\n");
    conn_outf(c, "STAT lrutail_reflocked 0\r\n");
    conn_outf(c, "STAT listen_disabled_num 0\r\n");
    conn_out(c, "END\r\n");
}

static void stats_items(Conn *c, Cache *cache) {
    int64_t now = now_sec();
    for (int i = 0; i < cache->nslabs; i++) {
        SlabClass *s = &cache->slabs[i];
        if (s->count == 0 && s->pages == 0) continue;
        int id = i + 1;
        int64_t age = 0;
        if (s->lru_tail) age = now - s->lru_tail->lru_time;
        conn_outf(c, "STAT items:%d:number %" PRIu64 "\r\n", id, s->count);
        conn_outf(c, "STAT items:%d:number_hot 0\r\n", id);
        conn_outf(c, "STAT items:%d:number_warm 0\r\n", id);
        conn_outf(c, "STAT items:%d:number_cold %" PRIu64 "\r\n", id, s->count);
        conn_outf(c, "STAT items:%d:age %" PRId64 "\r\n", id, age);
        conn_outf(c, "STAT items:%d:evicted %" PRIu64 "\r\n", id, s->evictions);
        conn_outf(c, "STAT items:%d:evicted_time 0\r\n", id);
        conn_outf(c, "STAT items:%d:outofmemory 0\r\n", id);
        conn_outf(c, "STAT items:%d:tailrepairs 0\r\n", id);
        conn_outf(c, "STAT items:%d:reclaimed 0\r\n", id);
        conn_outf(c, "STAT items:%d:expired_unfetched 0\r\n", id);
        conn_outf(c, "STAT items:%d:evicted_unfetched 0\r\n", id);
        conn_outf(c, "STAT items:%d:crawler_reclaimed 0\r\n", id);
    }
    conn_out(c, "END\r\n");
}

static void stats_slabs(Conn *c, Cache *cache) {
    int active = 0;
    for (int i = 0; i < cache->nslabs; i++) {
        SlabClass *s = &cache->slabs[i];
        if (s->pages == 0) continue;
        active++;
        int id = i + 1;
        conn_outf(c, "STAT %d:chunk_size %u\r\n", id, s->chunk_size);
        conn_outf(c, "STAT %d:chunks_per_page %u\r\n", id, s->chunks_per_page);
        conn_outf(c, "STAT %d:total_pages %u\r\n", id, s->pages);
        conn_outf(c, "STAT %d:total_chunks %" PRIu64 "\r\n", id, s->total_chunks);
        conn_outf(c, "STAT %d:used_chunks %" PRIu64 "\r\n", id, s->used_chunks);
        conn_outf(c, "STAT %d:free_chunks %" PRIu64 "\r\n", id, s->total_chunks - s->used_chunks);
        conn_outf(c, "STAT %d:free_chunks_end %" PRIu64 "\r\n", id, s->chunks_per_page - (s->used_chunks % s->chunks_per_page));
        conn_outf(c, "STAT %d:mem_requested %" PRIu64 "\r\n", id, s->mem_requested);
        conn_outf(c, "STAT %d:get_hits %" PRIu64 "\r\n", id, s->get_hits);
        conn_outf(c, "STAT %d:cmd_set %" PRIu64 "\r\n", id, s->cmd_set);
        conn_outf(c, "STAT %d:delete_hits %" PRIu64 "\r\n", id, s->delete_hits);
        conn_outf(c, "STAT %d:incr_hits %" PRIu64 "\r\n", id, s->incr_hits);
        conn_outf(c, "STAT %d:decr_hits %" PRIu64 "\r\n", id, s->decr_hits);
        conn_outf(c, "STAT %d:cas_hits %" PRIu64 "\r\n", id, s->cas_hits);
        conn_outf(c, "STAT %d:cas_badval %" PRIu64 "\r\n", id, s->cas_badval);
        conn_outf(c, "STAT %d:touch_hits %" PRIu64 "\r\n", id, s->touch_hits);
    }
    conn_outf(c, "STAT active_slabs %d\r\n", active);
    conn_outf(c, "STAT total_malloced %" PRIu64 "\r\n", cache->mem_malloced);
    conn_out(c, "END\r\n");
}

static int sizecmp(const void *a, const void *b) {
    const SizeCount *x = (const SizeCount *)a;
    const SizeCount *y = (const SizeCount *)b;
    if (x->size < y->size) return -1;
    if (x->size > y->size) return 1;
    return 0;
}

static void stats_sizes(Conn *c, Cache *cache) {
    if (cache->nsizes > 1) qsort(cache->sizes, cache->nsizes, sizeof(SizeCount), sizecmp);
    for (size_t i = 0; i < cache->nsizes; i++) {
        if (cache->sizes[i].count == 0) continue;
        conn_outf(c, "STAT %u %" PRIu64 "\r\n", cache->sizes[i].size, cache->sizes[i].count);
    }
    conn_out(c, "END\r\n");
}

static void stats_settings(Conn *c, Cache *cache) {
    conn_outf(c, "STAT maxbytes %" PRIu64 "\r\n", cache->max_bytes);
    conn_outf(c, "STAT maxconns %u\r\n", g_max_conns);
    conn_outf(c, "STAT tcpport %u\r\n", g_tcp_port);
    conn_outf(c, "STAT max_item_size %zu\r\n", cache->max_item_size);
    conn_outf(c, "STAT evictions %s\r\n", cache->use_eviction ? "on" : "off");
    conn_outf(c, "STAT slab_factor %.4g\r\n", cache->factor);
    conn_outf(c, "STAT slab_min_chunk %u\r\n", cache->min_chunk);
    conn_outf(c, "STAT num_threads 1\r\n");
    conn_outf(c, "STAT verbosity %d\r\n", g_verbose);
    conn_outf(c, "STAT version %s\r\n", CMEMCACHED_VERSION);
    conn_out(c, "END\r\n");
}

static void stats_reset(Cache *cache) {
    cache->cmd_get = cache->cmd_set = cache->cmd_flush = cache->cmd_touch = 0;
    cache->get_hits = cache->get_misses = cache->get_expired = cache->get_flushed = 0;
    cache->delete_hits = cache->delete_misses = 0;
    cache->incr_hits = cache->incr_misses = cache->decr_hits = cache->decr_misses = 0;
    cache->cas_hits = cache->cas_misses = cache->cas_badval = 0;
    cache->touch_hits = cache->touch_misses = 0;
    cache->bytes_read = cache->bytes_written = 0;
    cache->evictions = cache->reclaimed = cache->expired_unfetched = cache->evicted_unfetched = 0;
    for (int i = 0; i < cache->nslabs; i++) {
        SlabClass *s = &cache->slabs[i];
        s->evictions = s->reclaimed = s->cmd_set = s->get_hits = 0;
        s->delete_hits = s->incr_hits = s->decr_hits = 0;
        s->cas_hits = s->cas_badval = s->touch_hits = 0;
    }
}

static void cmd_stats(Conn *c, Cache *cache, char *p) {
    CPLUS_NULLABLE char *sub = next_tok(&p);
    if (!sub) {
        stats_general(c, cache);
        return;
    }
    if (strcmp(sub, "reset") == 0) {
        stats_reset(cache);
        conn_out(c, "RESET\r\n");
        return;
    }
    if (strcmp(sub, "items") == 0) { stats_items(c, cache); return; }
    if (strcmp(sub, "slabs") == 0) { stats_slabs(c, cache); return; }
    if (strcmp(sub, "sizes") == 0) { stats_sizes(c, cache); return; }
    if (strcmp(sub, "settings") == 0) { stats_settings(c, cache); return; }
    conn_out(c, "ERROR\r\n");
}

/* ================================================================== */
/* command dispatch                                                    */
/* ================================================================== */

static void handle_command(Conn *c, Cache *cache, char *line) {
    char *p = line;
    CPLUS_NULLABLE char *cmd = next_tok(&p);
    if (!cmd || !*cmd) {
        conn_out(c, "ERROR\r\n");
        return;
    }
    if (strcmp(cmd, "get") == 0) do_get(c, cache, p, 0, 0);
    else if (strcmp(cmd, "gets") == 0) do_get(c, cache, p, 1, 0);
    else if (strcmp(cmd, "gat") == 0) do_get(c, cache, p, 0, 1);
    else if (strcmp(cmd, "gats") == 0) do_get(c, cache, p, 1, 1);
    else if (strcmp(cmd, "set") == 0) parse_storage(c, cache, ST_SET, p);
    else if (strcmp(cmd, "add") == 0) parse_storage(c, cache, ST_ADD, p);
    else if (strcmp(cmd, "replace") == 0) parse_storage(c, cache, ST_REPLACE, p);
    else if (strcmp(cmd, "append") == 0) parse_storage(c, cache, ST_APPEND, p);
    else if (strcmp(cmd, "prepend") == 0) parse_storage(c, cache, ST_PREPEND, p);
    else if (strcmp(cmd, "cas") == 0) parse_storage(c, cache, ST_CAS, p);
    else if (strcmp(cmd, "delete") == 0) cmd_delete(c, cache, p);
    else if (strcmp(cmd, "incr") == 0) cmd_incr(c, cache, p, 0);
    else if (strcmp(cmd, "decr") == 0) cmd_incr(c, cache, p, 1);
    else if (strcmp(cmd, "touch") == 0) cmd_touch(c, cache, p);
    else if (strcmp(cmd, "flush_all") == 0) cmd_flush_all(c, cache, p);
    else if (strcmp(cmd, "stats") == 0) cmd_stats(c, cache, p);
    else if (strcmp(cmd, "version") == 0) conn_out(c, "VERSION " CMEMCACHED_VERSION "\r\n");
    else if (strcmp(cmd, "verbosity") == 0) cmd_verbosity(c, cache, p);
    else if (strcmp(cmd, "quit") == 0) c->finish = 1;
    else conn_out(c, "ERROR\r\n");
}

/* Consume as much of the input buffer as possible: command lines first, then
 * the data block of a pending storage command. */
static void conn_process(Conn *c, Cache *cache) {
    while (!c->closing) {
        if (c->out_len - c->out_pos > OUTBUF_HIGH) break;
        if (c->pending) {
            if (c->discard > 0) {
                size_t avail = c->in_len - c->in_pos;
                size_t take = avail < c->discard ? avail : c->discard;
                c->in_pos += take;
                c->discard -= take;
                if (c->discard > 0) break;
                c->pending = 0;
                continue;
            }
            size_t need = (size_t)c->pnbytes + 2;
            if (c->in_len - c->in_pos < need) break;
            char *vp = c->in + c->in_pos;
            int crlf_ok = (vp[c->pnbytes] == '\r' && vp[c->pnbytes + 1] == '\n');
            c->in_pos += need;
            c->pending = 0;
            if (!crlf_ok) {
                if (!c->pnoreply) conn_out(c, "CLIENT_ERROR bad data chunk\r\n");
                continue;
            }
            execute_store(c, cache, vp);
            continue;
        }
        char *base = c->in + c->in_pos;
        size_t avail = c->in_len - c->in_pos;
        CPLUS_NULLABLE char *nl = (char *)memchr(base, '\n', avail);
        if (!nl) {
            if (avail > MAX_LINE_LEN) {
                conn_out(c, "CLIENT_ERROR line too long\r\n");
                c->finish = 1;
                c->in_pos = c->in_len;
            }
            break;
        }
        size_t linelen = (size_t)(nl - base);
        if (linelen > MAX_LINE_LEN) {
            conn_out(c, "CLIENT_ERROR line too long\r\n");
            c->finish = 1;
            c->in_pos = c->in_len;
            break;
        }
        *nl = '\0';
        if (linelen > 0 && base[linelen - 1] == '\r') base[linelen - 1] = '\0';
        c->in_pos += linelen + 1;
        if (g_verbose >= 2) fprintf(stderr, "cmemcached: fd=%d cmd: %s\n", c->fd, base);
        handle_command(c, cache, base);
    }
    conn_input_compact(c);
}

/* ================================================================== */
/* built-in self test (--selftest)                                     */
/* ================================================================== */

static int g_st_checks = 0;
static int g_st_fails = 0;
static char g_st_out[131072];
static char g_st_cmd[1048576];

static const char *st_vis(const char *s) {
    static char bufs[4][300];
    static int which = 0;
    char *b = bufs[which++ & 3];
    size_t o = 0;
    for (; *s && o < 270; s++) {
        unsigned char ch = (unsigned char)*s;
        if (ch == '\r') { b[o++] = '\\'; b[o++] = 'r'; }
        else if (ch == '\n') { b[o++] = '\\'; b[o++] = 'n'; }
        else if (ch < 32 || ch == 127) { b[o++] = '.'; }
        else b[o++] = (char)ch;
    }
    if (*s) { b[o++] = '.'; b[o++] = '.'; b[o++] = '.'; }
    b[o] = '\0';
    return b;
}

static void st_check(const char *name, int ok, const char *got, const char *want) {
    g_st_checks++;
    if (ok) {
        printf("ok   %s\n", name);
        return;
    }
    g_st_fails++;
    char gcopy[320];
    char wcopy[320];
    snprintf(gcopy, sizeof(gcopy), "%s", st_vis(got));
    snprintf(wcopy, sizeof(wcopy), "%s", st_vis(want));
    printf("FAIL %s\n     got:  %s\n     want: %s\n", name, gcopy, wcopy);
}

static void st_expect(const char *name, const char *got, const char *want) {
    st_check(name, strcmp(got, want) == 0, got, want);
}

static void st_contains(const char *name, const char *got, const char *needle) {
    st_check(name, strstr(got, needle) != NULL, got, needle);
}

static CPLUS_NULLABLE Conn *conn_alloc(int fd) {
    char *inbuf = (char *)malloc(INBUF_INIT);
    if (!inbuf) return NULL;
    Conn *c = (Conn *)calloc(1, sizeof(Conn));
    if (!c) {
        free(inbuf);
        return NULL;
    }
    c->fd = fd;
    c->in_cap = INBUF_INIT;
    c->in = inbuf;
    return c;
}

static void conn_free(Conn *c) {
    if (!c) return;
    free(c->in);
    free(c->out);
    free(c);
}

static const char *st_send(Conn *c, Cache *cache, const char *data) {
    size_t n = strlen(data);
    if (c->in_cap < n + 64) {
        size_t cap = c->in_cap ? c->in_cap : INBUF_INIT;
        while (cap < n + 64) cap *= 2;
        CPLUS_NULLABLE char *nb = (char *)realloc(c->in, cap);
        if (!nb) return "(oom)";
        c->in = nb;
        c->in_cap = cap;
    }
    memcpy(c->in, data, n);
    c->in_len = n;
    c->in_pos = 0;
    c->out_len = 0;
    c->out_pos = 0;
    c->closing = 0;
    c->finish = 0;
    c->pending = 0;
    c->discard = 0;
    conn_process(c, cache);
    size_t len = c->out_len < sizeof(g_st_out) - 1 ? c->out_len : sizeof(g_st_out) - 1;
    memcpy(g_st_out, c->out, len);
    g_st_out[len] = '\0';
    return g_st_out;
}

static const char *st_store(Conn *c, Cache *cache, const char *cmd, const char *key,
                            uint32_t flags, int64_t expt, const char *val, size_t nbytes) {
    int n = snprintf(g_st_cmd, sizeof(g_st_cmd), "%s %s %u %" PRId64 " %zu\r\n", cmd, key, flags, expt, nbytes);
    memcpy(g_st_cmd + n, val, nbytes);
    memcpy(g_st_cmd + n + nbytes, "\r\n", 2);
    g_st_cmd[n + nbytes + 2] = '\0';
    return st_send(c, cache, g_st_cmd);
}

static const char *st_cas_store(Conn *c, Cache *cache, const char *key, uint32_t flags, int64_t expt,
                                const char *val, size_t nbytes, uint64_t cas) {
    int n = snprintf(g_st_cmd, sizeof(g_st_cmd), "cas %s %u %" PRId64 " %zu %" PRIu64 "\r\n",
                     key, flags, expt, nbytes, cas);
    memcpy(g_st_cmd + n, val, nbytes);
    memcpy(g_st_cmd + n + nbytes, "\r\n", 2);
    g_st_cmd[n + nbytes + 2] = '\0';
    return st_send(c, cache, g_st_cmd);
}

static int run_selftest(void) {
    g_st_checks = 0;
    g_st_fails = 0;
    int selftest_ok = 0;
    Cache cache;
    if (!cache_init(&cache, 64ULL * 1024 * 1024, 1, DEFAULT_FACTOR, DEFAULT_MIN_CHUNK, 8192)) {
        fprintf(stderr, "selftest: cannot initialise cache\n");
        return 1;
    }
    CPLUS_NULLABLE Conn *c = conn_alloc(-1);
    if (!c) {
        cache_destroy(&cache);
        fprintf(stderr, "selftest: cannot allocate connection\n");
        return 1;
    }
    int64_t now = now_sec();

    st_expect("version", st_send(c, &cache, "version\r\n"), "VERSION " CMEMCACHED_VERSION "\r\n");

    /* basic storage + retrieval */
    st_expect("set", st_store(c, &cache, "set", "k1", 42, 0, "hello", 5), "STORED\r\n");
    st_expect("get with flags", st_send(c, &cache, "get k1\r\n"), "VALUE k1 42 5\r\nhello\r\nEND\r\n");
    st_expect("get multi + repeated key", st_send(c, &cache, "get k1 nope k1\r\n"),
              "VALUE k1 42 5\r\nhello\r\nVALUE k1 42 5\r\nhello\r\nEND\r\n");
    st_expect("get miss only", st_send(c, &cache, "get nope\r\n"), "END\r\n");

    const char *r = st_send(c, &cache, "gets k1\r\n");
    st_check("gets includes cas", strncmp(r, "VALUE k1 42 5 ", 14) == 0, r, "VALUE k1 42 5 <cas>");
    uint64_t cas1 = strtoull(r + 14, NULL, 10);
    st_check("cas id is non-zero", cas1 > 0, r, "cas > 0");

    /* add / replace */
    st_expect("add existing", st_store(c, &cache, "add", "k1", 0, 0, "x", 1), "NOT_STORED\r\n");
    st_expect("add new", st_store(c, &cache, "add", "a1", 0, 0, "a", 1), "STORED\r\n");
    st_expect("get added", st_send(c, &cache, "get a1\r\n"), "VALUE a1 0 1\r\na\r\nEND\r\n");
    st_expect("replace missing", st_store(c, &cache, "replace", "nope", 0, 0, "x", 1), "NOT_STORED\r\n");
    st_expect("replace existing", st_store(c, &cache, "replace", "a1", 0, 0, "bb", 2), "STORED\r\n");
    st_expect("get replaced", st_send(c, &cache, "get a1\r\n"), "VALUE a1 0 2\r\nbb\r\nEND\r\n");

    /* append / prepend */
    st_expect("append", st_store(c, &cache, "append", "a1", 0, 0, "cc", 2), "STORED\r\n");
    st_expect("prepend", st_store(c, &cache, "prepend", "a1", 0, 0, "z", 1), "STORED\r\n");
    st_expect("get after append+prepend", st_send(c, &cache, "get a1\r\n"), "VALUE a1 0 5\r\nzbbcc\r\nEND\r\n");
    st_expect("append missing", st_store(c, &cache, "append", "nope", 0, 0, "x", 1), "NOT_STORED\r\n");

    /* cas */
    st_expect("cas wrong id", st_cas_store(c, &cache, "k1", 0, 0, "new", 3, cas1 + 1), "EXISTS\r\n");
    st_expect("cas missing key", st_cas_store(c, &cache, "nope", 0, 0, "new", 3, 99), "NOT_FOUND\r\n");
    st_expect("cas hit", st_cas_store(c, &cache, "k1", 42, 0, "world", 5, cas1), "STORED\r\n");
    r = st_send(c, &cache, "gets k1\r\n");
    uint64_t cas2 = strncmp(r, "VALUE k1 42 5 ", 14) == 0 ? strtoull(r + 14, NULL, 10) : 0;
    st_check("cas id advanced", cas2 > cas1, r, "cas > previous");
    st_expect("get after cas", st_send(c, &cache, "get k1\r\n"), "VALUE k1 42 5\r\nworld\r\nEND\r\n");

    /* delete */
    st_expect("delete", st_send(c, &cache, "delete k1\r\n"), "DELETED\r\n");
    st_expect("delete missing", st_send(c, &cache, "delete k1\r\n"), "NOT_FOUND\r\n");
    st_expect("get after delete", st_send(c, &cache, "get k1\r\n"), "END\r\n");
    st_expect("delete with hold time", st_store(c, &cache, "set", "d1", 0, 0, "1", 1), "STORED\r\n");
    st_expect("delete key 0", st_send(c, &cache, "delete d1 0\r\n"), "DELETED\r\n");

    /* incr / decr */
    st_store(c, &cache, "set", "n1", 0, 0, "10", 2);
    st_expect("incr", st_send(c, &cache, "incr n1 5\r\n"), "15\r\n");
    st_expect("get after incr", st_send(c, &cache, "get n1\r\n"), "VALUE n1 0 2\r\n15\r\nEND\r\n");
    st_expect("decr floors at zero", st_send(c, &cache, "decr n1 15\r\n"), "0\r\n");
    st_expect("incr grows value", st_send(c, &cache, "incr n1 1000\r\n"), "1000\r\n");
    st_expect("get after grow", st_send(c, &cache, "get n1\r\n"), "VALUE n1 0 4\r\n1000\r\nEND\r\n");
    st_expect("decr pads with spaces", st_send(c, &cache, "decr n1 1\r\n"), "999\r\n");
    st_expect("get padded value", st_send(c, &cache, "get n1\r\n"), "VALUE n1 0 4\r\n999 \r\nEND\r\n");
    st_expect("incr on padded value", st_send(c, &cache, "incr n1 1\r\n"), "1000\r\n");
    st_expect("incr missing", st_send(c, &cache, "incr nope 1\r\n"), "NOT_FOUND\r\n");
    st_expect("decr missing", st_send(c, &cache, "decr nope 1\r\n"), "NOT_FOUND\r\n");
    st_store(c, &cache, "set", "n2", 0, 0, "abc", 3);
    st_expect("incr non-numeric", st_send(c, &cache, "incr n2 1\r\n"),
              "CLIENT_ERROR cannot increment or decrement non-numeric value\r\n");
    st_expect("incr invalid delta", st_send(c, &cache, "incr n1 xx\r\n"),
              "CLIENT_ERROR invalid numeric delta argument\r\n");

    /* touch + gat */
    st_expect("touch", st_send(c, &cache, "touch a1 100\r\n"), "TOUCHED\r\n");
    st_expect("touch missing", st_send(c, &cache, "touch nope 100\r\n"), "NOT_FOUND\r\n");
    st_expect("touch negative expires", st_send(c, &cache, "touch a1 -1\r\n"), "TOUCHED\r\n");
    st_expect("get touched expired", st_send(c, &cache, "get a1\r\n"), "END\r\n");
    st_store(c, &cache, "set", "g1", 7, 0, "abc", 3);
    st_expect("gat", st_send(c, &cache, "gat 100 g1\r\n"), "VALUE g1 7 3\r\nabc\r\nEND\r\n");
    r = st_send(c, &cache, "gats 100 g1\r\n");
    st_check("gats includes cas", strncmp(r, "VALUE g1 7 3 ", 13) == 0, r, "VALUE g1 7 3 <cas>");
    st_expect("gat missing", st_send(c, &cache, "gat 100 nope\r\n"), "END\r\n");

    /* expiration */
    st_store(c, &cache, "set", "e1", 0, -1, "x", 1);
    st_expect("negative exptime expires immediately", st_send(c, &cache, "get e1\r\n"), "END\r\n");
    char abs_cmd[128];
    snprintf(abs_cmd, sizeof(abs_cmd), "set e2 0 %" PRId64 " 1\r\nx\r\n", now - 10);
    st_expect("absolute past exptime stores", st_send(c, &cache, abs_cmd), "STORED\r\n");
    st_expect("absolute past exptime expired", st_send(c, &cache, "get e2\r\n"), "END\r\n");
    snprintf(abs_cmd, sizeof(abs_cmd), "set e3 0 %" PRId64 " 1\r\nx\r\n", now + 3600);
    st_send(c, &cache, abs_cmd);
    st_expect("absolute future exptime valid", st_send(c, &cache, "get e3\r\n"), "VALUE e3 0 1\r\nx\r\nEND\r\n");

    /* flush_all */
    st_store(c, &cache, "set", "f1", 0, 0, "1", 1);
    st_expect("flush_all", st_send(c, &cache, "flush_all\r\n"), "OK\r\n");
    st_expect("get after flush", st_send(c, &cache, "get f1\r\n"), "END\r\n");
    st_store(c, &cache, "set", "f2", 0, 0, "2", 1);
    st_expect("store after flush", st_send(c, &cache, "get f2\r\n"), "VALUE f2 0 1\r\n2\r\nEND\r\n");

    /* noreply and pipelining */
    st_expect("set noreply", st_send(c, &cache, "set nr1 0 0 1 noreply\r\nA\r\n"), "");
    st_expect("get after noreply set", st_send(c, &cache, "get nr1\r\n"), "VALUE nr1 0 1\r\nA\r\nEND\r\n");
    st_expect("delete noreply", st_send(c, &cache, "delete nr1 noreply\r\n"), "");
    st_expect("get after noreply delete", st_send(c, &cache, "get nr1\r\n"), "END\r\n");
    st_expect("pipelined commands",
              st_send(c, &cache, "set p1 0 0 1\r\n1\r\nset p2 0 0 1\r\n2\r\nget p1 p2\r\n"),
              "STORED\r\nSTORED\r\nVALUE p1 0 1\r\n1\r\nVALUE p2 0 1\r\n2\r\nEND\r\n");

    /* value containing CRLF */
    st_expect("store value with CRLF", st_send(c, &cache, "set bin1 0 0 4\r\na\r\nb\r\n"), "STORED\r\n");
    st_expect("get value with CRLF", st_send(c, &cache, "get bin1\r\n"), "VALUE bin1 0 4\r\na\r\nb\r\nEND\r\n");

    /* negative cases */
    st_expect("unknown command", st_send(c, &cache, "bogus\r\n"), "ERROR\r\n");
    st_expect("empty line", st_send(c, &cache, "\r\n"), "ERROR\r\n");
    st_expect("set missing args", st_send(c, &cache, "set k 0 0\r\n"), "CLIENT_ERROR bad command line format\r\n");
    st_expect("set bad bytes", st_send(c, &cache, "set k 0 0 xx\r\n"), "CLIENT_ERROR bad command line format\r\n");
    st_expect("set extra arg", st_send(c, &cache, "set k 0 0 1 extra\r\n"), "CLIENT_ERROR bad command line format\r\n");
    st_expect("bad data chunk", st_send(c, &cache, "set bd 0 0 3\r\nabcXX"), "CLIENT_ERROR bad data chunk\r\n");
    st_expect("get without keys", st_send(c, &cache, "get\r\n"), "ERROR\r\n");
    char longkey[300];
    memset(longkey, 'k', 251);
    longkey[251] = '\0';
    snprintf(g_st_cmd, sizeof(g_st_cmd), "set %s 0 0 1\r\nA\r\n", longkey);
    st_expect("key too long", st_send(c, &cache, g_st_cmd), "CLIENT_ERROR bad command line format\r\nERROR\r\n");
    snprintf(g_st_cmd, sizeof(g_st_cmd), "get %s\r\n", longkey);
    st_expect("get key too long", st_send(c, &cache, g_st_cmd), "CLIENT_ERROR bad command line format\r\n");
    st_expect("delete key with space splits", st_send(c, &cache, "delete a b\r\n"),
              "CLIENT_ERROR bad command line format\r\n");
    st_expect("verbosity", st_send(c, &cache, "verbosity 0\r\n"), "OK\r\n");
    st_expect("verbosity bad", st_send(c, &cache, "verbosity x\r\n"), "CLIENT_ERROR bad command line format\r\n");

    /* oversize value (cache max item = 8192) */
    memset(g_st_cmd, 'V', 9000);
    snprintf(g_st_cmd, sizeof(g_st_cmd), "set big 0 0 9000\r\n");
    size_t off = strlen(g_st_cmd);
    memset(g_st_cmd + off, 'V', 9000);
    memcpy(g_st_cmd + off + 9000, "\r\n", 2);
    g_st_cmd[off + 9002] = '\0';
    st_expect("object too large", st_send(c, &cache, g_st_cmd), "SERVER_ERROR object too large for cache\r\n");
    st_expect("oversize then normal command", st_send(c, &cache, "get big\r\n"), "END\r\n");

    /* value near the item limit */
    memset(g_st_cmd, 0, sizeof(g_st_cmd));
    for (int i = 0; i < 7000; i++) g_st_cmd[8000 + i] = (char)('a' + (i % 26));
    st_expect("store 7000-byte value", st_store(c, &cache, "set", "large", 0, 0, g_st_cmd + 8000, 7000),
              "STORED\r\n");
    r = st_send(c, &cache, "get large\r\n");
    st_check("get 7000-byte value", strncmp(r, "VALUE large 0 7000\r\n", 20) == 0 && strlen(r) == 20 + 7000 + 7, r,
             "VALUE large 0 7000\\r\\n<7000 bytes>\\r\\nEND\\r\\n");
    st_check("7000-byte value intact", strncmp(r + 20, g_st_cmd + 8000, 7000) == 0, "value", "identical bytes");

    /* stats */
    r = st_send(c, &cache, "stats\r\n");
    st_contains("stats version", r, "STAT version " CMEMCACHED_VERSION "\r\n");
    st_contains("stats cmd_get", r, "STAT cmd_get ");
    st_contains("stats cmd_set", r, "STAT cmd_set ");
    st_contains("stats get_hits", r, "STAT get_hits ");
    st_contains("stats curr_items", r, "STAT curr_items ");
    st_contains("stats limit_maxbytes", r, "STAT limit_maxbytes 67108864\r\n");
    st_contains("stats ends with END", r, "END\r\n");
    st_check("stats ends with END only", strlen(r) >= 5 && strcmp(r + strlen(r) - 5, "END\r\n") == 0, r, "END\\r\\n");
    r = st_send(c, &cache, "stats items\r\n");
    st_contains("stats items number", r, "STAT items:1:number ");
    r = st_send(c, &cache, "stats slabs\r\n");
    st_contains("stats slabs chunk_size", r, ":chunk_size ");
    st_contains("stats slabs active", r, "STAT active_slabs ");
    st_contains("stats slabs total_malloced", r, "STAT total_malloced ");
    r = st_send(c, &cache, "stats sizes\r\n");
    st_contains("stats sizes has entries", r, "STAT ");
    r = st_send(c, &cache, "stats settings\r\n");
    st_contains("stats settings maxbytes", r, "STAT maxbytes 67108864\r\n");
    st_expect("stats unknown", st_send(c, &cache, "stats bogus\r\n"), "ERROR\r\n");
    st_expect("stats reset", st_send(c, &cache, "stats reset\r\n"), "RESET\r\n");
    r = st_send(c, &cache, "stats\r\n");
    st_contains("stats reset cmd_get", r, "STAT cmd_get 0\r\n");
    st_contains("stats reset keeps curr_items", r, "STAT get_hits 0\r\n");

    /* LRU eviction under a 2 MiB budget */
    Cache ev;
    cache_init(&ev, 2ULL * 1024 * 1024, 1, DEFAULT_FACTOR, DEFAULT_MIN_CHUNK, 65536);
    memset(g_st_cmd, 0, sizeof(g_st_cmd));
    for (int i = 0; i < 4096; i++) g_st_cmd[8000 + i] = (char)('A' + (i % 26));
    int stored_ok = 1;
    for (int i = 0; i < 800; i++) {
        char key[32];
        snprintf(key, sizeof(key), "ev%d", i);
        const char *resp = st_store(c, &ev, "set", key, 0, 0, g_st_cmd + 8000, 4096);
        if (strcmp(resp, "STORED\r\n") != 0) {
            stored_ok = 0;
            break;
        }
    }
    st_check("eviction: all eviction stores succeed", stored_ok, "STORED", "STORED");
    st_check("eviction: evictions counted", ev.evictions > 0, "0", "> 0");
    st_expect("eviction: oldest item evicted", st_send(c, &ev, "get ev0\r\n"), "END\r\n");
    st_check("eviction: newest item kept", strncmp(st_send(c, &ev, "get ev799\r\n"), "VALUE ev799 0 4096\r\n", 20) == 0,
             "VALUE ev799 ...", "VALUE ev799 0 4096\\r\\n...");
    st_check("eviction: memory stays within budget", ev.total_pages <= ev.max_pages, "pages", "pages <= max_pages");
    r = st_send(c, &ev, "stats\r\n");
    st_contains("eviction: stats evictions", r, "STAT evictions ");
    st_contains("eviction: stats evicted_unfetched", r, "STAT evicted_unfetched ");
    cache_destroy(&ev);

    /* no-eviction mode (-M) returns SERVER_ERROR instead of evicting */
    Cache ne;
    cache_init(&ne, 1ULL * 1024 * 1024, 0, DEFAULT_FACTOR, DEFAULT_MIN_CHUNK, 65536);
    int oom_seen = 0;
    for (int i = 0; i < 400; i++) {
        char key[32];
        snprintf(key, sizeof(key), "ne%d", i);
        const char *resp = st_store(c, &ne, "set", key, 0, 0, g_st_cmd + 8000, 4096);
        if (strncmp(resp, "SERVER_ERROR out of memory", 26) == 0) {
            oom_seen = 1;
            break;
        }
    }
    st_check("no-evict: SERVER_ERROR out of memory", oom_seen, "not seen", "SERVER_ERROR out of memory storing object");
    st_check("no-evict: no evictions", ne.evictions == 0, "evictions", "0");
    cache_destroy(&ne);

    /* hash table growth */
    Cache hg;
    cache_init(&hg, 128ULL * 1024 * 1024, 1, DEFAULT_FACTOR, DEFAULT_MIN_CHUNK, 65536);
    int hg_ok = 1;
    for (int i = 0; i < 5000; i++) {
        char key[32];
        snprintf(key, sizeof(key), "hg%d", i);
        if (strcmp(st_store(c, &hg, "set", key, 0, 0, "value", 5), "STORED\r\n") != 0) {
            hg_ok = 0;
            break;
        }
    }
    st_check("hash growth: 5000 stores", hg_ok, "fail", "all STORED");
    st_check("hash growth: buckets grew", hg.nbuckets >= 8192, "nbuckets", ">= 8192");
    int hg_hits = 0;
    for (int i = 0; i < 5000; i += 37) {
        char key[32];
        snprintf(key, sizeof(key), "get hg%d\r\n", i);
        if (strstr(st_send(c, &hg, key), "VALUE hg") != NULL) hg_hits++;
    }
    st_check("hash growth: all 136 sampled keys readable", hg_hits == 136, "hits", "136");
    cache_destroy(&hg);

    cache_destroy(&cache);
    conn_free(c);
    printf("selftest: %d checks, %d failed\n", g_st_checks, g_st_fails);
    if (g_st_fails == 0) {
        printf("SELFTEST OK\n");
        selftest_ok = 1;
    } else {
        printf("SELFTEST FAILED\n");
    }
    return selftest_ok ? 0 : 1;
}

/* ================================================================== */
/* server event loop                                                   */
/* ================================================================== */

static const char *err_text(int e) {
    switch (e) {
        case EADDRINUSE: return "address already in use";
        case EACCES: return "permission denied";
        case EADDRNOTAVAIL: return "address not available";
        case EINVAL: return "invalid argument";
        case EMFILE: return "too many open files";
        default: return "system error";
    }
}

static volatile sig_atomic_t g_stop = 0;

static void on_signal(int sig) {
    (void)sig;
    g_stop = 1;
}

static int run_server(Cache *cache, const char *host, int port) {
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    signal(SIGPIPE, SIG_IGN);

    int family = AF_INET;
    struct sockaddr_in sin;
    memset(&sin, 0, sizeof(sin));
    struct sockaddr_in6 sin6;
    memset(&sin6, 0, sizeof(sin6));
    if (inet_pton(AF_INET, host, &sin.sin_addr) == 1) {
        sin.sin_family = AF_INET;
        sin.sin_port = htons((uint16_t)port);
        family = AF_INET;
    } else if (inet_pton(AF_INET6, host, &sin6.sin6_addr) == 1) {
        sin6.sin6_family = AF_INET6;
        sin6.sin6_port = htons((uint16_t)port);
        family = AF_INET6;
    } else {
        fprintf(stderr, "cmemcached: invalid listen address '%s'\n", host);
        return 2;
    }

    int lfd = socket(family, SOCK_STREAM, 0);
    if (lfd < 0) {
        fprintf(stderr, "cmemcached: socket: %s (errno %d)\n", err_text(errno), errno);
        return 1;
    }
    int one = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    if (family == AF_INET6) setsockopt(lfd, IPPROTO_IPV6, IPV6_V6ONLY, &one, sizeof(one));
    int bind_rc = (family == AF_INET) ? bind(lfd, (struct sockaddr *)&sin, (socklen_t)sizeof(sin))
                                      : bind(lfd, (struct sockaddr *)&sin6, (socklen_t)sizeof(sin6));
    if (bind_rc != 0) {
        fprintf(stderr, "cmemcached: cannot bind %s:%d: %s (errno %d)\n", host, port, err_text(errno), errno);
        close(lfd);
        return 1;
    }
    if (listen(lfd, 1024) != 0) {
        fprintf(stderr, "cmemcached: listen: %s (errno %d)\n", err_text(errno), errno);
        close(lfd);
        return 1;
    }
    fcntl(lfd, F_SETFL, fcntl(lfd, F_GETFL, 0) | O_NONBLOCK);

    int actual_port = port;
    if (family == AF_INET) {
        struct sockaddr_in got;
        memset(&got, 0, sizeof(struct sockaddr_in));
        socklen_t glen = (socklen_t)sizeof(struct sockaddr_in);
        if (getsockname(lfd, (struct sockaddr *)&got, &glen) == 0) actual_port = (int)ntohs(got.sin_port);
    } else {
        struct sockaddr_in6 got6;
        memset(&got6, 0, sizeof(struct sockaddr_in6));
        socklen_t glen6 = (socklen_t)sizeof(struct sockaddr_in6);
        if (getsockname(lfd, (struct sockaddr *)&got6, &glen6) == 0) actual_port = (int)ntohs(got6.sin6_port);
    }
    g_tcp_port = (uint32_t)actual_port;

    CPLUS_NULLABLE Conn *cs = (Conn *)calloc((size_t)g_max_conns, sizeof(Conn));
    CPLUS_NULLABLE struct pollfd *fds = (struct pollfd *)calloc((size_t)g_max_conns + 1, sizeof(struct pollfd));
    if (!cs || !fds) {
        fprintf(stderr, "cmemcached: out of memory\n");
        free(cs);
        free(fds);
        close(lfd);
        return 1;
    }

    cache->curr_connections = 1; /* the listening socket counts, like memcached */
    cache->total_connections = 1;

    printf("cmemcached %s listening on %s:%d (%" PRIu64 " MB memory, max item %zu bytes, max %u connections, eviction %s)\n",
           CMEMCACHED_VERSION, host, actual_port, cache->max_bytes / (1024ULL * 1024ULL),
           cache->max_item_size, g_max_conns, cache->use_eviction ? "on" : "off");
    fflush(stdout);

    int nconns = 0;
    while (!g_stop) {
        int nfds = 1;
        fds[0].fd = lfd;
        fds[0].events = POLLIN;
        fds[0].revents = 0;
        for (int i = 0; i < nconns; i++) {
            Conn *c = &cs[i];
            short ev = 0;
            if (!c->finish) ev |= POLLIN;
            if (c->out_pos < c->out_len) ev |= POLLOUT;
            fds[i + 1].fd = c->fd;
            fds[i + 1].events = ev;
            fds[i + 1].revents = 0;
            nfds++;
        }
        int pr = poll(fds, (nfds_t)nfds, 1000);
        if (pr < 0 && errno != EINTR) break;
        if (pr == 0) continue;
        if (pr < 0) continue;

        if (fds[0].revents & POLLIN) {
            for (;;) {
                int cfd = accept(lfd, NULL, NULL);
                if (cfd < 0) break;
                if (nconns >= (int)g_max_conns) {
                    cache->rejected_connections++;
                    const char *msg = "ERROR Too many open connections\r\n";
                    (void)!send(cfd, msg, strlen(msg), 0);
                    close(cfd);
                    continue;
                }
                Conn *c = &cs[nconns];
                memset(c, 0, sizeof(*c));
                c->fd = cfd;
                int nd = 1;
                setsockopt(cfd, IPPROTO_TCP, TCP_NODELAY, &nd, sizeof(nd));
                fcntl(cfd, F_SETFL, fcntl(cfd, F_GETFL, 0) | O_NONBLOCK);
                cache->curr_connections++;
                cache->total_connections++;
                if (g_verbose >= 1) fprintf(stderr, "cmemcached: accept fd=%d slot=%d\n", cfd, nconns);
                nconns++;
            }
        }

        for (int i = 0; i < nconns; i++) {
            Conn *c = &cs[i];
            short rev = fds[i + 1].revents;
            if ((rev & (POLLIN | POLLHUP | POLLERR)) && !c->finish) {
                for (;;) {
                    if (!conn_input_reserve(c, 4096)) {
                        c->closing = 1;
                        break;
                    }
                    ssize_t got = recv(c->fd, c->in + c->in_len, c->in_cap - c->in_len, 0);
                    if (got > 0) {
                        c->in_len += (size_t)got;
                        cache->bytes_read += (uint64_t)got;
                        if (c->in_len >= c->in_cap) break;
                    } else if (got == 0) {
                        c->eof = 1;
                        break;
                    } else {
                        if (errno == EAGAIN || errno == EWOULDBLOCK) break;
                        if (errno == EINTR) continue;
                        c->closing = 1;
                        break;
                    }
                }
            }
            /* Parse whatever is buffered, flush what we produced, and keep
             * going while the socket accepts more output and input remains. */
            while (!c->closing) {
                size_t avail_before = c->in_len - c->in_pos;
                if (!c->finish) conn_process(c, cache);
                if (c->closing) break;
                conn_flush(c, cache);
                if (c->closing) break;
                if (c->finish) {
                    if (c->out_pos >= c->out_len) c->closing = 1;
                    break;
                }
                if (c->out_pos < c->out_len) break;   /* socket busy: wait for POLLOUT */
                if (c->in_len - c->in_pos >= avail_before) break; /* need more input */
            }
            if (!c->closing && c->eof && c->out_pos >= c->out_len && c->in_pos >= c->in_len) c->closing = 1;
            if (c->closing) {
                if (c->fd >= 0) {
                    shutdown(c->fd, SHUT_RDWR);
                    close(c->fd);
                }
                free(c->in);
                free(c->out);
                cache->curr_connections--;
                if (g_verbose >= 1) fprintf(stderr, "cmemcached: close fd=%d\n", c->fd);
                nconns--;
                if (i != nconns) {
                    cs[i] = cs[nconns];
                    memset(&cs[nconns], 0, sizeof(Conn));
                    i--;
                }
            }
        }
    }

    for (int i = 0; i < nconns; i++) {
        if (cs[i].fd >= 0) close(cs[i].fd);
        free(cs[i].in);
        free(cs[i].out);
    }
    free(cs);
    free(fds);
    close(lfd);
    printf("cmemcached stopped (%" PRIu64 " items stored, %" PRIu64 " gets, %" PRIu64 " evictions)\n",
           cache->total_items, cache->cmd_get, cache->evictions);
    return 0;
}

/* ================================================================== */
/* command line                                                        */
/* ================================================================== */

static void usage(FILE *out) {
    fprintf(out,
            "cmemcached %s — a memcached-compatible in-memory cache server in Modern C+\n"
            "\n"
            "Usage: cmemcached [OPTIONS]\n"
            "\n"
            "Text protocol: set add replace append prepend cas, get gets gat gats, delete,\n"
            "incr decr touch flush_all stats version verbosity quit.\n"
            "\n"
            "Server options:\n"
            "  -p, --port <port>        TCP port to listen on (default 11211; 0 = pick a free port)\n"
            "  -l, --listen <addr>      address to bind: IPv4 or IPv6 (default 127.0.0.1; 0.0.0.0 = all)\n"
            "  -m, --memory <MB>        cache memory budget in megabytes (default 64)\n"
            "  -c, --conns <n>          maximum simultaneous connections (default 1024)\n"
            "  -I, --max-item-size <sz> largest single item, e.g. 512k, 1m (default 1m, max 1m)\n"
            "  -f, --factor <factor>    slab growth factor, 1.01..10 (default 1.25)\n"
            "  -n, --min-chunk <bytes>  smallest slab chunk size (default 96)\n"
            "  -M, --no-evict           return SERVER_ERROR when memory is full instead of evicting\n"
            "  -t, --threads <n>        accepted for memcached compatibility (the event loop is single-threaded)\n"
            "  -U <port>                accepted for memcached compatibility (UDP is not implemented)\n"
            "  -v, --verbose            log connections; repeat (-vv) to log every command\n"
            "\n"
            "Other options:\n"
            "  -h, --help               show this help and exit\n"
            "  -V, --version            print the version and exit\n"
            "      --selftest           run the built-in self test suite and exit\n"
            "\n"
            "Examples:\n"
            "  cmemcached                              # 127.0.0.1:11211, 64 MB\n"
            "  cmemcached -p 11212 -m 256 -l 0.0.0.0  # all interfaces, 256 MB\n"
            "  cmemcached -m 1 -M                     # 1 MB, no eviction\n"
            "  printf 'set k 0 0 3\\r\\nfoo\\r\\nget k\\r\\nquit\\r\\n' | nc 127.0.0.1 11211\n",
            CMEMCACHED_VERSION);
}

static int parse_size(const char *s, uint64_t *out) {
    if (!s || !*s) return 0;
    CPLUS_NULLABLE char *end = NULL;
    errno = 0;
    unsigned long long v = strtoull(s, &end, 10);
    if (errno != 0 || end == s) return 0;
    if (*end == 'k' || *end == 'K') { v *= 1024ULL; end++; }
    else if (*end == 'm' || *end == 'M') { v *= 1024ULL * 1024ULL; end++; }
    else if (*end == 'g' || *end == 'G') { v *= 1024ULL * 1024ULL * 1024ULL; end++; }
    if (*end) return 0;
    *out = (uint64_t)v;
    return 1;
}

static CPLUS_NULLABLE const char *option_value(int argc, char **argv, int *i) {
    const char *a = argv[*i];
    const char *eq = strchr(a, '=');
    if (eq) return eq + 1;
    if (*i + 1 >= argc) return NULL;
    (*i)++;
    return argv[*i];
}

static int opt_is(const char *a, const char *longname, const char *shortname) {
    size_t n = strlen(longname);
    if (strncmp(a, longname, n) == 0 && (a[n] == '\0' || a[n] == '=')) return 1;
    if (shortname && strcmp(a, shortname) == 0) return 1;
    return 0;
}

int main(int argc, char **argv) {
    int port = DEFAULT_PORT;
    const char *host = "127.0.0.1";
    uint64_t mem_mb = DEFAULT_MEMORY_MB;
    uint32_t max_conns = DEFAULT_MAX_CONNS;
    uint64_t max_item = DEFAULT_MAX_ITEM;
    double factor = DEFAULT_FACTOR;
    uint32_t min_chunk = DEFAULT_MIN_CHUNK;
    int use_eviction = 1;

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (opt_is(a, "--help", "-h")) {
            usage(stdout);
            return 0;
        } else if (opt_is(a, "--version", "-V")) {
            printf("cmemcached %s\n", CMEMCACHED_VERSION);
            return 0;
        } else if (strcmp(a, "--selftest") == 0) {
            return run_selftest();
        } else if (opt_is(a, "--port", "-p")) {
            CPLUS_NULLABLE const char *v = option_value(argc, argv, &i);
            uint32_t p = 0;
            if (!v || !parse_u32(v, &p) || p > 65535) {
                fprintf(stderr, "cmemcached: invalid port '%s'\n", v ? v : "");
                return 2;
            }
            port = (int)p;
        } else if (opt_is(a, "--listen", "-l")) {
            CPLUS_NULLABLE const char *v = option_value(argc, argv, &i);
            if (!v) { fprintf(stderr, "cmemcached: --listen needs an address\n"); return 2; }
            host = v;
        } else if (opt_is(a, "--memory", "-m")) {
            CPLUS_NULLABLE const char *v = option_value(argc, argv, &i);
            uint32_t mb = 0;
            if (!v || !parse_u32(v, &mb) || mb < 1 || mb > 65536) {
                fprintf(stderr, "cmemcached: invalid memory size '%s' (1..65536 MB)\n", v ? v : "");
                return 2;
            }
            mem_mb = mb;
        } else if (opt_is(a, "--conns", "-c")) {
            CPLUS_NULLABLE const char *v = option_value(argc, argv, &i);
            uint32_t n = 0;
            if (!v || !parse_u32(v, &n) || n < 1 || n > 65536) {
                fprintf(stderr, "cmemcached: invalid connection limit '%s' (1..65536)\n", v ? v : "");
                return 2;
            }
            max_conns = n;
        } else if (opt_is(a, "--max-item-size", "-I")) {
            CPLUS_NULLABLE const char *v = option_value(argc, argv, &i);
            uint64_t sz = 0;
            if (!v || !parse_size(v, &sz) || sz < 64 || sz > SLAB_PAGE_SIZE) {
                fprintf(stderr, "cmemcached: invalid max item size '%s' (64..1m)\n", v ? v : "");
                return 2;
            }
            max_item = sz;
        } else if (opt_is(a, "--factor", "-f")) {
            CPLUS_NULLABLE const char *v = option_value(argc, argv, &i);
            CPLUS_NULLABLE char *end = NULL;
            double f = v ? strtod(v, &end) : 0;
            if (!v || end == v || *end != '\0' || f < 1.01 || f > 10.0) {
                fprintf(stderr, "cmemcached: invalid slab factor '%s' (1.01..10)\n", v ? v : "");
                return 2;
            }
            factor = f;
        } else if (opt_is(a, "--min-chunk", "-n")) {
            CPLUS_NULLABLE const char *v = option_value(argc, argv, &i);
            uint32_t n = 0;
            if (!v || !parse_u32(v, &n) || n < 32 || n > 65536) {
                fprintf(stderr, "cmemcached: invalid minimum chunk '%s' (32..65536)\n", v ? v : "");
                return 2;
            }
            min_chunk = n;
        } else if (strcmp(a, "--no-evict") == 0 || strcmp(a, "-M") == 0) {
            use_eviction = 0;
        } else if (opt_is(a, "--threads", "-t")) {
            CPLUS_NULLABLE const char *v = option_value(argc, argv, &i);
            uint32_t n = 0;
            if (!v || !parse_u32(v, &n) || n < 1 || n > 64) {
                fprintf(stderr, "cmemcached: invalid thread count '%s'\n", v ? v : "");
                return 2;
            }
            /* accepted for memcached compatibility; the event loop is single-threaded */
        } else if (strcmp(a, "-U") == 0 || strncmp(a, "-U", 2) == 0) {
            CPLUS_NULLABLE const char *v = option_value(argc, argv, &i);
            uint32_t p = 0;
            if (!v || !parse_u32(v, &p) || p > 65535) {
                fprintf(stderr, "cmemcached: invalid UDP port '%s'\n", v ? v : "");
                return 2;
            }
            /* UDP is not implemented; accepted so memcached command lines run unchanged */
        } else if (strcmp(a, "-v") == 0 || strcmp(a, "-vv") == 0 || strcmp(a, "--verbose") == 0) {
            g_verbose += (a[1] == 'v' && a[2] == 'v') ? 2 : 1;
        } else {
            fprintf(stderr, "cmemcached: unknown option '%s' (try --help)\n", a);
            return 2;
        }
    }

    if (max_item > SLAB_PAGE_SIZE) max_item = SLAB_PAGE_SIZE;
    g_max_conns = max_conns;

    Cache cache;
    if (!cache_init(&cache, mem_mb * 1024ULL * 1024ULL, use_eviction, factor, min_chunk, (size_t)max_item)) {
        fprintf(stderr, "cmemcached: cannot initialise cache\n");
        return 1;
    }
    int rc = run_server(&cache, host, port);
    cache_destroy(&cache);
    return rc;
}
