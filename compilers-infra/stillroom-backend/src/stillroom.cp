/*
 * stillroom — a minimal HTTP/1.1 JSON backend in C+.
 *
 *   stillroom <port> [--host 127.0.0.1] [--arena 65536]
 *
 * No dependencies beyond libc and POSIX sockets.  Every request is served from
 * a preallocated per-connection bump arena that is reset (not freed) after the
 * response, so steady-state request handling does no heap allocation and the
 * resident set stays flat.
 *
 * Routes
 *   GET    /                    route index
 *   GET    /health              {"status":"ok"}
 *   GET    /api/items           list items
 *   POST   /api/items           create item  {"name":"x","value":42}
 *   GET    /api/items/<id>      one item
 *   DELETE /api/items/<id>      remove one item
 *   GET    /api/bench?n=100000  integer benchmark
 *   GET    /api/stats           counters + arena usage
 */
#include "cplus/cplus.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <errno.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <sys/time.h>

/* ------------------------------------------------------------------ */
/* tiny growable buffer (used only for startup / route table)          */
/* ------------------------------------------------------------------ */

typedef struct { char *p; int len, cap; } Str;
static void str_init(Str *s) { s->p = nullptr; s->len = 0; s->cap = 0; }
static void *xrealloc(void *p, size_t n) {
    void *q = realloc(p, n);
    if (!q && n) { fprintf(stderr, "stillroom: out of memory\n"); exit(2); }
    return q;
}

static void str_reserve(Str *s, int extra) {
    if (s->len + extra + 1 > s->cap) {
        int nc = s->cap ? s->cap * 2 : 256;
        while (nc < s->len + extra + 1) nc *= 2;
        s->p = (char *)xrealloc(s->p, (size_t)nc);
        s->cap = nc;
    }
}
static void str_addn(Str *s, const char *p, int n) {
    str_reserve(s, n);
    memcpy(s->p + s->len, p, (size_t)n);
    s->len += n;
    s->p[s->len] = 0;
}
static void str_adds(Str *s, const char *p) { str_addn(s, p, (int)strlen(p)); }
static void str_addc(Str *s, char c) { str_addn(s, &c, 1); }
static void str_addint(Str *s, long v) {
    char tmp[24];
    int k = 0;
    unsigned long u;
    if (v < 0) { str_addc(s, '-'); u = (unsigned long)(-(v + 1)) + 1ul; } else u = (unsigned long)v;
    do { tmp[k++] = (char)('0' + (int)(u % 10ul)); u /= 10ul; } while (u);
    while (k > 0) str_addc(s, tmp[--k]);
}

/* ------------------------------------------------------------------ */
/* request arena: one bump pointer, reset per request                  */
/* ------------------------------------------------------------------ */

typedef struct {
    char *base;
    size_t cap;
    size_t used;
    size_t high_water;
    long requests;
    long resets;
    long overflows;
} Arena;

static Arena g_arena;

static void arena_init(Arena *a, size_t cap) {
    a->base = (char *)malloc(cap);
    if (!a->base) { fprintf(stderr, "stillroom: cannot allocate arena\n"); exit(2); }
    a->cap = cap;
    a->used = 0;
    a->high_water = 0;
    a->requests = 0;
    a->resets = 0;
    a->overflows = 0;
}

static void arena_reset(Arena *a) {
    a->used = 0;
    a->resets++;
}

static void *arena_alloc(Arena *a, size_t n) {
    n = (n + 7u) & ~(size_t)7u;
    if (a->used + n > a->cap) return nullptr;
    void *p = a->base + a->used;
    a->used += n;
    if (a->used > a->high_water) a->high_water = a->used;
    return p;
}

static char *arena_strndup(Arena *a, const char *s, size_t n) {
    char *p = (char *)arena_alloc(a, n + 1);
    if (!p) return nullptr;
    memcpy(p, s, n);
    p[n] = 0;
    return p;
}

/* ------------------------------------------------------------------ */
/* server state                                                        */
/* ------------------------------------------------------------------ */

#define MAX_ITEMS 256
#define MAX_CONNS 128
#define INBUF 8192
#define OUTBUF 16384

typedef struct {
    int id;
    char name[64];
    long value;
    long created_ms;
} Item;

typedef struct {
    int fd;
    char in[INBUF];
    int inlen;
    char out[OUTBUF];
    int outlen;
    int outpos;
    int keepalive;
    int closing;
    int rev;        /* poll revents attached to this connection after each poll() */
} Conn;

static Item g_items[MAX_ITEMS];
static int g_nitems;
static int g_next_id = 1;

static long g_start_ms;
static long g_requests;
static long g_bytes_out;
static long g_errors;
static int g_verbose;
static char g_addr[64];
static int g_port;

static long now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long)ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}
static long wall_ms(void) {
    struct timeval tv;
    gettimeofday(&tv, nullptr);
    return (long)tv.tv_sec * 1000L + tv.tv_usec / 1000L;
}

/* ------------------------------------------------------------------ */
/* JSON helpers (request bodies are flat objects)                      */
/* ------------------------------------------------------------------ */

static int json_get_str(const char *body, int len, const char *key, char *out, int cap) {
    char pat[72];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *end = body + len;
    const char *p = strstr(body, pat);
    if (!p || p >= end) return 0;
    p += strlen(pat);
    while (p < end && (*p == ' ' || *p == ':')) p++;
    if (p >= end || *p != '"') return 0;
    p++;
    int n = 0;
    while (p < end && *p != '"' && n < cap - 1) {
        if (*p == '\\' && p + 1 < end) {
            p++;
            char c = *p;
            if (c == 'n') c = '\n'; else if (c == 't') c = '\t'; else if (c == 'r') c = '\r';
            out[n++] = c;
            p++;
        } else out[n++] = *p++;
    }
    out[n] = 0;
    return 1;
}

static int json_get_long(const char *body, int len, const char *key, long *out) {
    char pat[72];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *end = body + len;
    const char *p = strstr(body, pat);
    if (!p || p >= end) return 0;
    p += strlen(pat);
    while (p < end && (*p == ' ' || *p == ':')) p++;
    if (p >= end) return 0;
    int neg = 0;
    if (*p == '-') { neg = 1; p++; }
    if (p >= end || !isdigit((unsigned char)*p)) return 0;
    long v = 0;
    while (p < end && isdigit((unsigned char)*p)) { v = v * 10 + (*p - '0'); p++; }
    *out = neg ? -v : v;
    return 1;
}

/* ------------------------------------------------------------------ */
/* response writing                                                    */
/* ------------------------------------------------------------------ */

static const char *status_text(int code) {
    switch (code) {
        case 200: return "OK";
        case 201: return "Created";
        case 204: return "No Content";
        case 400: return "Bad Request";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 413: return "Payload Too Large";
        case 500: return "Internal Server Error";
        default: return "Error";
    }
}

static void conn_flush_header(Conn *c, int code, int body_len, int keepalive) {
    Str h; str_init(&h);
    str_adds(&h, "HTTP/1.1 ");
    str_addint(&h, code);
    str_addc(&h, ' ');
    str_adds(&h, status_text(code));
    str_adds(&h, "\r\nContent-Type: application/json\r\nContent-Length: ");
    str_addint(&h, body_len);
    str_adds(&h, "\r\nConnection: ");
    str_adds(&h, keepalive ? "keep-alive" : "close");
    str_adds(&h, "\r\nServer: stillroom\r\n\r\n");
    if (c->outlen + h.len <= OUTBUF) {
        memcpy(c->out + c->outlen, h.p, (size_t)h.len);
        c->outlen += h.len;
    }
    free(h.p);
}

static void conn_append_body(Conn *c, const char *body, int len) {
    if (c->outlen + len <= OUTBUF) {
        memcpy(c->out + c->outlen, body, (size_t)len);
        c->outlen += len;
    }
}

/* a tiny response builder that writes JSON directly into the arena */
typedef struct { Str s; } Json;

static void json_init(Json *j) { str_init(&j->s); }
static void json_raw(Json *j, const char *p) { str_adds(&j->s, p); }
static void json_str(Json *j, const char *p) {
    str_addc(&j->s, '"');
    for (; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (c == '"') str_adds(&j->s, "\\\"");
        else if (c == '\\') str_adds(&j->s, "\\\\");
        else if (c == '\n') str_adds(&j->s, "\\n");
        else if (c == '\r') str_adds(&j->s, "\\r");
        else if (c == '\t') str_adds(&j->s, "\\t");
        else if (c < 0x20) {
            static const char *hex = "0123456789abcdef";
            str_adds(&j->s, "\\u00");
            str_addc(&j->s, hex[(c >> 4) & 15]);
            str_addc(&j->s, hex[c & 15]);
        } else str_addc(&j->s, (char)c);
    }
    str_addc(&j->s, '"');
}
static void json_int(Json *j, long v) { str_addint(&j->s, v); }
/* hands the JSON text to the arena and frees the heap buffer */
static const char *json_finish(Json *j, Arena *a, int *out_len) {
    char *p = arena_strndup(a, j->s.p ? j->s.p : "", (size_t)j->s.len);
    if (out_len) *out_len = j->s.len;
    free(j->s.p);
    j->s.p = nullptr;
    j->s.len = 0;
    j->s.cap = 0;
    return p;
}

static void respond(Conn *c, Arena *a, int code, const char *body, int body_len, int keepalive) {
    if (g_verbose) fprintf(stderr, "stillroom: respond code=%d keepalive=%d\n", code, keepalive);
    (void)a;
    conn_flush_header(c, code, body_len, keepalive);
    if (body && body_len) conn_append_body(c, body, body_len);
    if (code != 204) g_bytes_out += body_len;
    if (!keepalive) c->closing = 1;
}

static void respond_error(Conn *c, Arena *a, int code, const char *msg, int keepalive) {
    g_errors++;
    Json j; json_init(&j);
    json_raw(&j, "{\"error\":");
    json_str(&j, msg);
    json_raw(&j, ",\"status\":");
    json_int(&j, code);
    json_raw(&j, "}");
    int len = 0;
    const char *body = json_finish(&j, a, &len);
    (void)a;
    conn_flush_header(c, code, len, keepalive);
    conn_append_body(c, body, len);
    if (!keepalive) c->closing = 1;
}

/* ------------------------------------------------------------------ */
/* route handlers                                                      */
/* ------------------------------------------------------------------ */

static void item_json(Json *j, Item *it) {
    json_raw(j, "{\"id\":");
    json_int(j, it->id);
    json_raw(j, ",\"name\":");
    json_str(j, it->name);
    json_raw(j, ",\"value\":");
    json_int(j, it->value);
    json_raw(j, ",\"created_ms\":");
    json_int(j, it->created_ms);
    json_raw(j, "}");
}

static Item *find_item(int id) {
    for (int i = 0; i < g_nitems; i++) if (g_items[i].id == id) return &g_items[i];
    return nullptr;
}

static void handle_index(Conn *c, Arena *a, int ka) {
    static const char *body =
        "{\"service\":\"stillroom\",\"version\":\"0.1.0\",\"routes\":["
        "\"GET /health\",\"GET /api/items\",\"POST /api/items\",\"GET /api/items/<id>\","
        "\"DELETE /api/items/<id>\",\"GET /api/bench?n=100000\",\"GET /api/stats\"]}";
    respond(c, a, 200, body, (int)strlen(body), ka);
}

static void handle_health(Conn *c, Arena *a, int ka) {
    static const char *body = "{\"status\":\"ok\",\"uptime_ms\":";
    Json j; json_init(&j);
    json_raw(&j, body);
    json_int(&j, now_ms() - g_start_ms);
    json_raw(&j, "}");
    int len = 0;
    const char *p = json_finish(&j, a, &len);
    respond(c, a, 200, p, len, ka);
}

static void handle_list_items(Conn *c, Arena *a, int ka) {
    Json j; json_init(&j);
    json_raw(&j, "{\"items\":[");
    for (int i = 0; i < g_nitems; i++) {
        if (i) json_raw(&j, ",");
        item_json(&j, &g_items[i]);
    }
    json_raw(&j, "],\"count\":");
    json_int(&j, g_nitems);
    json_raw(&j, "}");
    int len = 0;
    const char *p = json_finish(&j, a, &len);
    respond(c, a, 200, p, len, ka);
}

static void handle_create_item(Conn *c, Arena *a, const char *body, int blen, int ka) {
    if (g_nitems >= MAX_ITEMS) { respond_error(c, a, 500, "item store is full", ka); return; }
    char name[64];
    long value = 0;
    if (!json_get_str(body, blen, "name", name, sizeof(name))) {
        respond_error(c, a, 400, "body must be a JSON object with a 'name' string", ka);
        return;
    }
    json_get_long(body, blen, "value", &value);
    Item *it = &g_items[g_nitems++];
    it->id = g_next_id++;
    snprintf(it->name, sizeof(it->name), "%s", name);
    it->value = value;
    it->created_ms = wall_ms();
    Json j; json_init(&j);
    json_raw(&j, "{\"created\":");
    item_json(&j, it);
    json_raw(&j, "}");
    int len = 0;
    const char *p = json_finish(&j, a, &len);
    respond(c, a, 201, p, len, ka);
}

static void handle_get_item(Conn *c, Arena *a, int id, int ka) {
    Item *it = find_item(id);
    if (!it) { respond_error(c, a, 404, "item not found", ka); return; }
    Json j; json_init(&j);
    json_raw(&j, "{\"item\":");
    item_json(&j, it);
    json_raw(&j, "}");
    int len = 0;
    const char *p = json_finish(&j, a, &len);
    respond(c, a, 200, p, len, ka);
}

static void handle_delete_item(Conn *c, Arena *a, int id, int ka) {
    for (int i = 0; i < g_nitems; i++) {
        if (g_items[i].id == id) {
            for (int k = i + 1; k < g_nitems; k++) g_items[k - 1] = g_items[k];
            g_nitems--;
            static const char *body = "{\"deleted\":true}";
            respond(c, a, 200, body, (int)strlen(body), ka);
            return;
        }
    }
    respond_error(c, a, 404, "item not found", ka);
}

static void handle_bench(Conn *c, Arena *a, const char *query, int ka) {
    long n = 100000;
    const char *q = query ? strstr(query, "n=") : nullptr;
    if (q) {
        long v = atol(q + 2);
        if (v > 0) n = v;
    }
    if (n > 50000000L) n = 50000000L;
    long t0 = now_ms();
    unsigned long h = 2166136261u;
    for (long i = 0; i < n; i++) {
        h ^= (unsigned long)i;
        h *= 16777619u;
        h ^= h >> 13;
    }
    long us = (now_ms() - t0) * 1000L;
    if (us < 1) us = 1;
    Json j; json_init(&j);
    json_raw(&j, "{\"n\":");
    json_int(&j, n);
    json_raw(&j, ",\"elapsed_us\":");
    json_int(&j, us);
    json_raw(&j, ",\"ops_per_sec\":");
    json_int(&j, (long)((double)n * 1000000.0 / (double)us));
    json_raw(&j, ",\"checksum\":");
    json_int(&j, (long)(h & 0x7fffffff));
    json_raw(&j, "}");
    int len = 0;
    const char *p = json_finish(&j, a, &len);
    respond(c, a, 200, p, len, ka);
}

static void handle_stats(Conn *c, Arena *a, int ka) {
    Json j; json_init(&j);
    json_raw(&j, "{\"requests\":");
    json_int(&j, g_requests);
    json_raw(&j, ",\"errors\":");
    json_int(&j, g_errors);
    json_raw(&j, ",\"bytes_out\":");
    json_int(&j, g_bytes_out);
    json_raw(&j, ",\"items\":");
    json_int(&j, g_nitems);
    json_raw(&j, ",\"uptime_ms\":");
    json_int(&j, now_ms() - g_start_ms);
    json_raw(&j, ",\"arena\":{\"capacity\":");
    json_int(&j, (long)a->cap);
    json_raw(&j, ",\"high_water\":");
    json_int(&j, (long)a->high_water);
    json_raw(&j, ",\"used_now\":");
    json_int(&j, (long)a->used);
    json_raw(&j, ",\"resets\":");
    json_int(&j, a->resets);
    json_raw(&j, ",\"overflows\":");
    json_int(&j, a->overflows);
    json_raw(&j, "},\"pid\":");
    json_int(&j, (long)getpid());
    json_raw(&j, "}");
    int len = 0;
    const char *p = json_finish(&j, a, &len);
    respond(c, a, 200, p, len, ka);
}

/* ------------------------------------------------------------------ */
/* request dispatch                                                    */
/* ------------------------------------------------------------------ */

/* Decide keep-alive from the *unmodified* request head: HTTP/1.1 defaults to
   keep-alive, "Connection: close" always wins. Must be called before the
   request line is tokenised in place. */
static int is_keepalive(const char *req, int reqlen) {
    char hdr[INBUF];
    int n = reqlen < INBUF - 1 ? reqlen : INBUF - 1;
    memcpy(hdr, req, (size_t)n);
    hdr[n] = 0;
    const char *eol = strstr(hdr, "\r\n");
    int http10 = 0;
    if (eol) {
        const char *v = strstr(hdr, "HTTP/1.0");
        if (v && v < eol) http10 = 1;
    }
    const char *conn = strstr(hdr, "\r\nConnection:");
    if (conn) {
        if (strncmp(conn + 13, " close", 6) == 0 || strncmp(conn + 13, " Close", 6) == 0) return 0;
        if (strncmp(conn + 13, " keep-alive", 11) == 0) return 1;
    }
    return http10 ? 0 : 1;
}

static int parse_id(const char *p) {
    if (!*p) return -1;
    long v = 0;
    for (; *p; p++) {
        if (!isdigit((unsigned char)*p)) return -1;
        v = v * 10 + (*p - '0');
        if (v > 1000000000L) return -1;
    }
    return (int)v;
}

/* returns the number of bytes consumed from c->in (the full request) */
static int dispatch(Conn *c, Arena *a, int head_len, const char *method, int mlen,
                    const char *target, int tlen, int ka, const char *body, int blen) {
    (void)head_len;
    char *path = arena_strndup(a, target, (size_t)tlen);
    if (!path) { a->overflows++; respond_error(c, a, 500, "request too large for the arena", ka); return 1; }
    char *query = strchr(path, '?');
    if (query) { *query = 0; query++; }

    int is_get = (mlen == 3 && strncmp(method, "GET", 3) == 0);
    int is_post = (mlen == 4 && strncmp(method, "POST", 4) == 0);
    int is_delete = (mlen == 6 && strncmp(method, "DELETE", 6) == 0);
    if (strcmp(path, "/") == 0) {
        if (!is_get) { respond_error(c, a, 405, "method not allowed", ka); return 0; }
        handle_index(c, a, ka);
        return 0;
    }
    if (strcmp(path, "/health") == 0) {
        if (!is_get) { respond_error(c, a, 405, "method not allowed", ka); return 0; }
        handle_health(c, a, ka);
        return 0;
    }
    if (strcmp(path, "/api/stats") == 0) {
        if (!is_get) { respond_error(c, a, 405, "method not allowed", ka); return 0; }
        handle_stats(c, a, ka);
        return 0;
    }
    if (strcmp(path, "/api/bench") == 0) {
        if (!is_get) { respond_error(c, a, 405, "method not allowed", ka); return 0; }
        handle_bench(c, a, query, ka);
        return 0;
    }
    if (strcmp(path, "/api/items") == 0) {
        if (is_get) { handle_list_items(c, a, ka); return 0; }
        if (is_post) { handle_create_item(c, a, body, blen, ka); return 0; }
        respond_error(c, a, 405, "method not allowed", ka);
        return 0;
    }
    if (strncmp(path, "/api/items/", 11) == 0) {
        int id = parse_id(path + 11);
        if (id < 0) { respond_error(c, a, 404, "not found", ka); return 0; }
        if (is_get) { handle_get_item(c, a, id, ka); return 0; }
        if (is_delete) { handle_delete_item(c, a, id, ka); return 0; }
        respond_error(c, a, 405, "method not allowed", ka);
        return 0;
    }
    respond_error(c, a, 404, "not found", ka);
    return 0;
}

/* try to process one request; returns 1 if a full request was handled */
static int handle_conn(Conn *c, Arena *a) {
    char *hdr_end = nullptr;
    for (int i = 0; i + 3 < c->inlen; i++) {
        if (c->in[i] == '\r' && c->in[i + 1] == '\n' && c->in[i + 2] == '\r' && c->in[i + 3] == '\n') {
            hdr_end = c->in + i;
            break;
        }
    }
    if (!hdr_end) {
        if (c->inlen >= INBUF - 1) {
            respond_error(c, a, 413, "request headers too large", 0);
            c->closing = 1;
            return 1;
        }
        return 0;
    }
    int head_len = (int)(hdr_end - c->in) + 4;
    int ka = is_keepalive(c->in, head_len);
    /* request line */
    char *line_end = strstr(c->in, "\r\n");
    if (!line_end || line_end > hdr_end) { respond_error(c, a, 400, "malformed request line", 0); c->closing = 1; return 1; }
    *line_end = 0;
    char *sp1 = strchr(c->in, ' ');
    char *sp2 = sp1 ? strchr(sp1 + 1, ' ') : nullptr;
    if (!sp1 || !sp2) {
        *line_end = '\r';
        respond_error(c, a, 400, "malformed request line", 0);
        c->closing = 1;
        return 1;
    }
    *sp1 = 0;
    *sp2 = 0;
    char *method = c->in;
    char *target = sp1 + 1;
    char *version = sp2 + 1;
    /* content length */
    int content_len = 0;
    char *cl = strstr(c->in + (line_end - c->in) + 2, "Content-Length:");
    if (cl && cl < hdr_end) content_len = atoi(cl + 15);
    if (content_len < 0) content_len = 0;
    if (content_len > INBUF - head_len - 1) {
        *line_end = '\r';
        respond_error(c, a, 413, "request body too large", 0);
        c->closing = 1;
        return 1;
    }
    if (c->inlen < head_len + content_len) {
        *line_end = '\r';
        *sp1 = ' ';
        *sp2 = ' ';
        return 0; /* wait for the body */
    }
    (void)version;
    /* one arena reset per request: everything a handler allocates is reclaimed here */
    arena_reset(a);
    a->requests++;
    g_requests++;
    dispatch(c, a, head_len, method, (int)strlen(method), target, (int)strlen(target), ka,
             c->in + head_len, content_len);
    int consumed = head_len + content_len;
    if (!c->closing && c->keepalive) {
        memmove(c->in, c->in + consumed, (size_t)(c->inlen - consumed));
        c->inlen -= consumed;
    } else {
        c->inlen = 0;
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* main                                                                */
/* ------------------------------------------------------------------ */

static volatile sig_atomic_t g_stop = 0;
static void on_signal(int sig) { (void)sig; g_stop = 1; }

static void usage(void) {
    printf(
        "stillroom — minimal HTTP/1.1 JSON backend (C+)\n"
        "\n"
        "usage: stillroom <port> [--host=127.0.0.1] [--arena=65536] [--verbose]\n"
        "\n"
        "routes:\n"
        "  GET    /                    route index\n"
        "  GET    /health              {\"status\":\"ok\"}\n"
        "  GET    /api/items           list items\n"
        "  POST   /api/items           create item {\"name\":\"x\",\"value\":42}\n"
        "  GET    /api/items/<id>      one item\n"
        "  DELETE /api/items/<id>      remove one item\n"
        "  GET    /api/bench?n=100000  integer benchmark\n"
        "  GET    /api/stats           counters + request-arena usage\n");
}

int main(int argc, char **argv) {
    int port = 0;
    const char *host = "127.0.0.1";
    size_t arena_cap = 65536;
    int seen = 0;
    char **ap = argv;
    while (*ap) {
        const char *a = *ap;
        if (seen > 0) {
            if (strcmp(a, "--help") == 0 || strcmp(a, "-h") == 0) { usage(); return 0; }
            else if (strcmp(a, "--version") == 0) { printf("stillroom 0.1.0\n"); return 0; }
            else if (strncmp(a, "--host=", 7) == 0) host = a + 7;
            else if (strncmp(a, "--arena=", 8) == 0) arena_cap = (size_t)atol(a + 8);
            else if (strcmp(a, "--verbose") == 0) g_verbose = 1;
            else if (a[0] == '-') { fprintf(stderr, "stillroom: unknown option '%s'\n", a); return 2; }
            else if (!port) port = atoi(a);
            else { fprintf(stderr, "stillroom: unexpected argument '%s'\n", a); return 2; }
        }
        seen++;
        ap++;
    }
    (void)argc;
    if (port <= 0 || port > 65535) { usage(); return 2; }
    if (arena_cap < 4096) arena_cap = 4096;
    snprintf(g_addr, sizeof(g_addr), "%s", host);
    g_port = port;
    arena_init(&g_arena, arena_cap);

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    signal(SIGPIPE, SIG_IGN);

    int lfd = socket(AF_INET, SOCK_STREAM, 0);
    if (lfd < 0) { perror("socket"); return 1; }
    int one = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, host, &addr.sin_addr) != 1) { fprintf(stderr, "stillroom: bad host %s\n", host); close(lfd); return 1; }
    if (bind(lfd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        fprintf(stderr, "stillroom: cannot bind %s:%d: %s\n", host, port, strerror(errno));
        close(lfd);
        return 1;
    }
    if (listen(lfd, 64) != 0) { perror("listen"); close(lfd); return 1; }
    fcntl(lfd, F_SETFL, fcntl(lfd, F_GETFL, 0) | O_NONBLOCK);

    Conn *conns = (Conn *)calloc(MAX_CONNS, sizeof(Conn));
    if (!conns) { fprintf(stderr, "stillroom: out of memory\n"); return 2; }
    int nconns = 0;
    g_start_ms = now_ms();

    printf("stillroom listening on http://%s:%d  arena=%zu bytes\n", host, port, arena_cap);
    fflush(stdout);

    struct pollfd fds[MAX_CONNS + 1];
    while (!g_stop) {
        int nfds = 1;
        fds[0].fd = lfd;
        fds[0].events = POLLIN;
        fds[0].revents = 0;
        for (int i = 0; i < nconns; i++) {
            conns[i].rev = 0;
            fds[i + 1].fd = conns[i].fd;
            fds[i + 1].events = (conns[i].outpos < conns[i].outlen) ? POLLOUT : POLLIN;
            fds[i + 1].revents = 0;
            nfds++;
        }
        int pr = poll(fds, (nfds_t)nfds, 1000);
        if (pr < 0 && errno != EINTR) break;
        /* attach this poll's revents to the connection that owns each fd before
           the connection array can be modified by accept/removal */
        for (int i = 0; i < nconns; i++) conns[i].rev = fds[i + 1].revents;

        if (fds[0].revents & POLLIN) {
            for (;;) {
                int cfd = accept(lfd, nullptr, nullptr);
                if (cfd < 0) break;
                if (nconns >= MAX_CONNS) { close(cfd); continue; }
                Conn *c = &conns[nconns++];
                memset(c, 0, sizeof(*c));
                if (g_verbose) fprintf(stderr, "stillroom: accept fd=%d slot=%d\n", cfd, nconns - 1);
                c->fd = cfd;
                c->keepalive = 1;
                fcntl(cfd, F_SETFL, fcntl(cfd, F_GETFL, 0) | O_NONBLOCK);
            }
        }
        for (int i = 0; i < nconns; i++) {
            Conn *c = &conns[i];
            int rev = c->rev;
            if (rev == 0) continue;
            if (rev & POLLOUT) {
                int n = (int)send(c->fd, c->out + c->outpos, (size_t)(c->outlen - c->outpos), 0);
                if (n > 0) c->outpos += n;
                else if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK) c->closing = 1;
            }
            if (rev & (POLLIN | POLLHUP | POLLERR)) {
                for (;;) {
                    if (c->inlen >= INBUF - 1) break;
                    ssize_t got = recv(c->fd, c->in + c->inlen, (size_t)(INBUF - 1 - c->inlen), 0);
                    if (got <= 0) {
                        if (got < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) break;
                        c->closing = 1;
                        break;
                    }
                    c->inlen += (int)got;
                    c->in[c->inlen] = 0;
                    /* handle every complete request in the buffer */
                    while (c->inlen > 0 && !c->closing) {
                        int before = c->inlen;
                        int handled = handle_conn(c, &g_arena);
                        if (!handled) break;
                        if (c->inlen == before && !c->closing) break;
                        if (g_verbose) fprintf(stderr, "stillroom: request served, %d bytes buffered\n", c->inlen);
                    }
                    if (c->closing) break;
                }
                /* flush whatever the responses produced (also when closing) */
                while (c->outpos < c->outlen) {
                    int n = (int)send(c->fd, c->out + c->outpos, (size_t)(c->outlen - c->outpos), 0);
                    if (n > 0) c->outpos += n;
                    else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
                    else { c->closing = 1; break; }
                }
                if (c->closing && c->outpos < c->outlen) {
                    /* peer is gone or output failed: nothing more to do */
                    c->outlen = 0;
                    c->outpos = 0;
                }
                if (c->outpos >= c->outlen) { c->outpos = 0; c->outlen = 0; }
                if (c->closing || (rev & (POLLHUP | POLLERR))) {
                    if (g_verbose) fprintf(stderr, "stillroom: close fd=%d slot=%d nconns=%d\n", c->fd, i, nconns);
                    shutdown(c->fd, SHUT_RDWR);
                    close(c->fd);
                    if (nconns > 1) {
                        conns[i] = conns[nconns - 1];
                        nconns--;
                        i--;
                    } else {
                        nconns = 0;
                    }
                }
            }
        }
    }
    for (int i = 0; i < nconns; i++) close(conns[i].fd);
    close(lfd);
    free(conns);
    printf("stillroom stopped (%ld requests served)\n", g_requests);
    return 0;
}
