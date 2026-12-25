/*
 * stillroom — a minimal HTTP/1.1 JSON backend in Modern C+.
 *
 *   stillroom <port> [--host 127.0.0.1] [--arena 65536]
 *
 * Every request is served from a stdlib_arena request arena that is reset
 * (not freed) after the response, so steady-state request handling does no
 * heap allocation and the resident set stays flat.
 *
 * Modern C+ stdlib features used:
 *   stdlib/arena.hp        request arena (stdlib_arena, reset per request)
 *   stdlib/ctl/vector.hp   item table in vector<Item, arena>
 *   stdlib/ctl/string.hp   JSON response builder in string<arena>
 *   stdlib/string.hp       string_view for method/path matching
 *   class + constructors + drop() for RequestArena, ItemStore, Json, Stillroom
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
#include <cplus/cplus.h>

#include "stdlib/arena.hp"
#include "stdlib/error.hp"
#include "stdlib/ctl/vector.hp"
#include "stdlib/ctl/string.hp"
#include "stdlib/string.hp"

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
/* server limits and records                                           */
/* ------------------------------------------------------------------ */

#define MAX_ITEMS 256
#define MAX_CONNS 128
#define INBUF 8192
#define OUTBUF 16384

typedef struct Item {
    int id;
    char name[64];
    long value;
    long created_ms;
} Item;

typedef struct Conn {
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

/* request arena: grows nothing, refuses when full, remembers its high water */
class RequestArena {
    stdlib_arena arena;
    size_t capacity;
    size_t high_water;
    long requests;
    long resets;
    long overflows;
    int ready;

    RequestArena(size_t cap) {
        error e = error();
        this->capacity = cap;
        this->high_water = 0;
        this->requests = 0;
        this->resets = 0;
        this->overflows = 0;
        this->ready = 0;
        if (stdlib_arena_init(&this->arena, cap, &e) == STDLIB_OK) {
            this->ready = 1;
        }
    }

    int is_ready(void) { return this->ready; }

    CPLUS_NULLABLE char *alloc(size_t n) {
        error e = error();
        char *p = (char *)stdlib_arena_alloc(&this->arena, n, 8, &e);
        if (p == nullptr) {
            this->overflows++;
            return nullptr;
        }
        size_t used = stdlib_arena_used(&this->arena);
        if (used > this->high_water) this->high_water = used;
        return p;
    }

    CPLUS_NULLABLE char *strndup(const char *s, size_t n) {
        char *p = this->alloc(n + 1);
        if (p == nullptr) return nullptr;
        memcpy(p, s, n);
        p[n] = 0;
        return p;
    }

    /* one reset per request: everything a handler allocated is reclaimed here */
    void begin_request(void) {
        error e = error();
        stdlib_arena_do_reset(&this->arena, &e);
        this->resets++;
        this->requests++;
    }

    size_t used(void) { return stdlib_arena_used(&this->arena); }
    size_t cap(void) { return this->capacity; }
    size_t high(void) { return this->high_water; }
    long request_count(void) { return this->requests; }
    long reset_count(void) { return this->resets; }
    long overflow_count(void) { return this->overflows; }

    void drop(void) {
        error e = error();
        stdlib_arena_destroy(&this->arena, &e);
    }
};

/* response builder: JSON text lives in an arena-backed CTL string */
class Json {
    string<arena> s;

    Json(void) { }

    void raw(const char *p) { this->s.append(p); }

    void chr(char c) {
        char one[2];
        one[0] = c;
        one[1] = 0;
        this->s.append(one);
    }

    void str(const char *p) {
        static const char *hex = "0123456789abcdef";
        this->chr('"');
        for (; *p; p++) {
            unsigned char c = (unsigned char)*p;
            if (c == '"') this->raw("\\\"");
            else if (c == '\\') this->raw("\\\\");
            else if (c == '\n') this->raw("\\n");
            else if (c == '\r') this->raw("\\r");
            else if (c == '\t') this->raw("\\t");
            else if (c < 0x20) {
                this->raw("\\u00");
                this->chr(hex[(c >> 4) & 15]);
                this->chr(hex[c & 15]);
            } else this->chr((char)c);
        }
        this->chr('"');
    }

    void num(long v) {
        char tmp[32];
        snprintf(tmp, sizeof(tmp), "%ld", v);
        this->raw(tmp);
    }

    const char *text(void) { return this->s.c_str(); }
    int length(void) { return (int)this->s.length(); }

    void drop(void) { this->s.drop(); }
};

/* item table: a CTL vector in the arena policy, owned by the server */
class ItemStore {
    vector<Item, arena> items;
    int next_id;

    ItemStore(void) {
        this->next_id = 1;
    }

    int count(void) { return (int)this->items.length(); }
    int is_full(void) { return this->count() >= MAX_ITEMS; }
    Item get(int index) { return this->items.at((size_t)index); }

    int find(int id) {
        for (int i = 0; i < this->count(); i++) {
            Item it = this->items.at((size_t)i);
            if (it.id == id) return i;
        }
        return -1;
    }

    int create(const char *name, long value, long created_ms) {
        Item it;
        memset(&it, 0, sizeof(it));
        it.id = this->next_id++;
        snprintf(it.name, sizeof(it.name), "%s", name);
        it.value = value;
        it.created_ms = created_ms;
        if (this->items.push(it) != 0) return 0;
        return 1;
    }

    int remove(int id) {
        int i = this->find(id);
        if (i < 0) return 0;
        this->items.erase((size_t)i);
        return 1;
    }

    void drop(void) { this->items.drop(); }
};

/* ------------------------------------------------------------------ */
/* helpers                                                             */
/* ------------------------------------------------------------------ */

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

static void conn_flush_header(Conn *c, int code, int body_len, int keepalive) {
    Json h = Json();
    h.raw("HTTP/1.1 ");
    h.num(code);
    h.chr(' ');
    h.raw(status_text(code));
    h.raw("\r\nContent-Type: application/json\r\nContent-Length: ");
    h.num(body_len);
    h.raw("\r\nConnection: ");
    h.raw(keepalive ? "keep-alive" : "close");
    h.raw("\r\nServer: stillroom\r\n\r\n");
    int hlen = h.length();
    if (c->outlen + hlen <= OUTBUF) {
        memcpy(c->out + c->outlen, h.text(), (size_t)hlen);
        c->outlen += hlen;
    }
}

static void conn_append_body(Conn *c, const char *body, int len) {
    if (c->outlen + len <= OUTBUF) {
        memcpy(c->out + c->outlen, body, (size_t)len);
        c->outlen += len;
    }
}

/* ------------------------------------------------------------------ */
/* server                                                              */
/* ------------------------------------------------------------------ */

class Stillroom {
    RequestArena arena;
    ItemStore items;
    long start_ms;
    long requests;
    long bytes_out;
    long errors;
    int verbose;
    int port;

    Stillroom(int port, size_t arena_cap, int verbose) {
        this->arena = RequestArena(arena_cap);
        this->items = ItemStore();
        this->start_ms = now_ms();
        this->requests = 0;
        this->bytes_out = 0;
        this->errors = 0;
        this->verbose = verbose;
        this->port = port;
    }

    int arena_ready(void) { return this->arena.is_ready(); }
    long request_count(void) { return this->requests; }

    void respond(Conn *c, int code, const char *body, int body_len, int keepalive) {
        if (this->verbose) fprintf(stderr, "stillroom: respond code=%d keepalive=%d\n", code, keepalive);
        conn_flush_header(c, code, body_len, keepalive);
        if (body_len) conn_append_body(c, body, body_len);
        if (code != 204) this->bytes_out += body_len;
        if (!keepalive) c->closing = 1;
    }

    void respond_json(Conn *c, int code, Json *j, int keepalive) {
        this->respond(c, code, j->text(), j->length(), keepalive);
    }

    void respond_error(Conn *c, int code, const char *msg, int keepalive) {
        this->errors++;
        Json j = Json();
        j.raw("{\"error\":");
        j.str(msg);
        j.raw(",\"status\":");
        j.num(code);
        j.raw("}");
        int len = j.length();
        const char *body = j.text();
        conn_flush_header(c, code, len, keepalive);
        conn_append_body(c, body, len);
        if (!keepalive) c->closing = 1;
        j.drop();
    }

    void item_json(Json *j, Item *it) {
        j->raw("{\"id\":");
        j->num(it->id);
        j->raw(",\"name\":");
        j->str(it->name);
        j->raw(",\"value\":");
        j->num(it->value);
        j->raw(",\"created_ms\":");
        j->num(it->created_ms);
        j->raw("}");
    }

    void handle_index(Conn *c, int ka) {
        static const char *body =
            "{\"service\":\"stillroom\",\"version\":\"0.1.0\",\"routes\":["
            "\"GET /health\",\"GET /api/items\",\"POST /api/items\",\"GET /api/items/<id>\","
            "\"DELETE /api/items/<id>\",\"GET /api/bench?n=100000\",\"GET /api/stats\"]}";
        this->respond(c, 200, body, (int)strlen(body), ka);
    }

    void handle_health(Conn *c, int ka) {
        Json j = Json();
        j.raw("{\"status\":\"ok\",\"uptime_ms\":");
        j.num(now_ms() - this->start_ms);
        j.raw("}");
        this->respond_json(c, 200, &j, ka);
        j.drop();
    }

    void handle_list_items(Conn *c, int ka) {
        Json j = Json();
        j.raw("{\"items\":[");
        int n = this->items.count();
        for (int i = 0; i < n; i++) {
            if (i) j.raw(",");
            Item it = this->items.get(i);
            this->item_json(&j, &it);
        }
        j.raw("],\"count\":");
        j.num(n);
        j.raw("}");
        this->respond_json(c, 200, &j, ka);
        j.drop();
    }

    void handle_create_item(Conn *c, const char *body, int blen, int ka) {
        if (this->items.is_full()) { this->respond_error(c, 500, "item store is full", ka); return; }
        char name[64];
        long value = 0;
        if (!json_get_str(body, blen, "name", name, sizeof(name))) {
            this->respond_error(c, 400, "body must be a JSON object with a 'name' string", ka);
            return;
        }
        json_get_long(body, blen, "value", &value);
        this->items.create(name, value, wall_ms());
        Item it = this->items.get(this->items.count() - 1);
        Json j = Json();
        j.raw("{\"created\":");
        this->item_json(&j, &it);
        j.raw("}");
        this->respond_json(c, 201, &j, ka);
        j.drop();
    }

    void handle_get_item(Conn *c, int id, int ka) {
        int i = this->items.find(id);
        if (i < 0) { this->respond_error(c, 404, "item not found", ka); return; }
        Item it = this->items.get(i);
        Json j = Json();
        j.raw("{\"item\":");
        this->item_json(&j, &it);
        j.raw("}");
        this->respond_json(c, 200, &j, ka);
        j.drop();
    }

    void handle_delete_item(Conn *c, int id, int ka) {
        if (this->items.remove(id)) {
            static const char *body = "{\"deleted\":true}";
            this->respond(c, 200, body, (int)strlen(body), ka);
            return;
        }
        this->respond_error(c, 404, "item not found", ka);
    }

    void handle_bench(Conn *c, const char *query, int ka) {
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
        Json j = Json();
        j.raw("{\"n\":");
        j.num(n);
        j.raw(",\"elapsed_us\":");
        j.num(us);
        j.raw(",\"ops_per_sec\":");
        j.num((long)((double)n * 1000000.0 / (double)us));
        j.raw(",\"checksum\":");
        j.num((long)(h & 0x7fffffff));
        j.raw("}");
        this->respond_json(c, 200, &j, ka);
        j.drop();
    }

    void handle_stats(Conn *c, int ka) {
        Json j = Json();
        j.raw("{\"requests\":");
        j.num(this->requests);
        j.raw(",\"errors\":");
        j.num(this->errors);
        j.raw(",\"bytes_out\":");
        j.num(this->bytes_out);
        j.raw(",\"items\":");
        j.num((long)this->items.count());
        j.raw(",\"uptime_ms\":");
        j.num(now_ms() - this->start_ms);
        j.raw(",\"arena\":{\"capacity\":");
        j.num((long)this->arena.cap());
        j.raw(",\"high_water\":");
        j.num((long)this->arena.high());
        j.raw(",\"used_now\":");
        j.num((long)this->arena.used());
        j.raw(",\"resets\":");
        j.num(this->arena.reset_count());
        j.raw(",\"overflows\":");
        j.num(this->arena.overflow_count());
        j.raw("},\"pid\":");
        j.num((long)getpid());
        j.raw("}");
        this->respond_json(c, 200, &j, ka);
        j.drop();
    }

    /* Decide keep-alive from the *unmodified* request head: HTTP/1.1 defaults
       to keep-alive, "Connection: close" always wins. Must be called before
       the request line is tokenised in place. */
    int is_keepalive(const char *req, int reqlen) {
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

    int parse_id(const char *p) {
        if (!*p) return -1;
        long v = 0;
        for (; *p; p++) {
            if (!isdigit((unsigned char)*p)) return -1;
            v = v * 10 + (*p - '0');
            if (v > 1000000000L) return -1;
        }
        return (int)v;
    }

    int dispatch(Conn *c, int head_len, const char *method, int mlen,
                 const char *target, int tlen, int ka, const char *body, int blen) {
        (void)head_len;
        char *path = this->arena.strndup(target, (size_t)tlen);
        if (path == nullptr) {
            this->respond_error(c, 500, "request too large for the arena", ka);
            return 1;
        }
        char *query = strchr(path, '?');
        if (query) { *query = 0; query++; }

        string_view pathv = string_view(path, strlen(path));
        string_view verb = string_view(method, (size_t)mlen);
        int is_get = verb.equals("GET");
        int is_post = verb.equals("POST");
        int is_delete = verb.equals("DELETE");
        if (pathv.equals("/")) {
            if (!is_get) { this->respond_error(c, 405, "method not allowed", ka); return 0; }
            this->handle_index(c, ka);
            return 0;
        }
        if (pathv.equals("/health")) {
            if (!is_get) { this->respond_error(c, 405, "method not allowed", ka); return 0; }
            this->handle_health(c, ka);
            return 0;
        }
        if (pathv.equals("/api/stats")) {
            if (!is_get) { this->respond_error(c, 405, "method not allowed", ka); return 0; }
            this->handle_stats(c, ka);
            return 0;
        }
        if (pathv.equals("/api/bench")) {
            if (!is_get) { this->respond_error(c, 405, "method not allowed", ka); return 0; }
            this->handle_bench(c, query, ka);
            return 0;
        }
        if (pathv.equals("/api/items")) {
            if (is_get) { this->handle_list_items(c, ka); return 0; }
            if (is_post) { this->handle_create_item(c, body, blen, ka); return 0; }
            this->respond_error(c, 405, "method not allowed", ka);
            return 0;
        }
        if (pathv.starts_with("/api/items/")) {
            int id = this->parse_id(path + 11);
            if (id < 0) { this->respond_error(c, 404, "not found", ka); return 0; }
            if (is_get) { this->handle_get_item(c, id, ka); return 0; }
            if (is_delete) { this->handle_delete_item(c, id, ka); return 0; }
            this->respond_error(c, 405, "method not allowed", ka);
            return 0;
        }
        this->respond_error(c, 404, "not found", ka);
        return 0;
    }

    /* try to process one request; returns 1 if a full request was handled */
    int handle_conn(Conn *c) {
        char *hdr_end = nullptr;
        for (int i = 0; i + 3 < c->inlen; i++) {
            if (c->in[i] == '\r' && c->in[i + 1] == '\n' && c->in[i + 2] == '\r' && c->in[i + 3] == '\n') {
                hdr_end = c->in + i;
                break;
            }
        }
        if (hdr_end == nullptr) {
            if (c->inlen >= INBUF - 1) {
                this->respond_error(c, 413, "request headers too large", 0);
                c->closing = 1;
                return 1;
            }
            return 0;
        }
        int head_len = (int)(hdr_end - c->in) + 4;
        int ka = this->is_keepalive(c->in, head_len);
        /* request line */
        char *line_end = strstr(c->in, "\r\n");
        if (!line_end || line_end > hdr_end) { this->respond_error(c, 400, "malformed request line", 0); c->closing = 1; return 1; }
        *line_end = 0;
        char *sp1 = strchr(c->in, ' ');
        char *sp2 = sp1 ? strchr(sp1 + 1, ' ') : nullptr;
        if (!sp1 || !sp2) {
            *line_end = '\r';
            this->respond_error(c, 400, "malformed request line", 0);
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
            this->respond_error(c, 413, "request body too large", 0);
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
        this->arena.begin_request();
        this->requests++;
        this->dispatch(c, head_len, method, (int)strlen(method), target, (int)strlen(target), ka,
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

    void drop(void) {
        this->items.drop();
        this->arena.drop();
    }
};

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

static Conn g_conns[MAX_CONNS];

int main(int argc, char **argv) {
    int port = 0;
    const char *host = "127.0.0.1";
    size_t arena_cap = 65536;
    int verbose = 0;
    int seen = 0;
    char **ap = argv;
    while (*ap) {
        const char *a = *ap;
        if (seen > 0) {
            if (strcmp(a, "--help") == 0 || strcmp(a, "-h") == 0) { usage(); return 0; }
            else if (strcmp(a, "--version") == 0) { printf("stillroom 0.1.0\n"); return 0; }
            else if (strncmp(a, "--host=", 7) == 0) host = a + 7;
            else if (strncmp(a, "--arena=", 8) == 0) arena_cap = (size_t)atol(a + 8);
            else if (strcmp(a, "--verbose") == 0) verbose = 1;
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

    Stillroom srv = Stillroom(port, arena_cap, verbose);
    if (!srv.arena_ready()) {
        fprintf(stderr, "stillroom: cannot allocate arena\n");
        return 2;
    }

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

    Conn *conns = g_conns;
    int nconns = 0;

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
                if (verbose) fprintf(stderr, "stillroom: accept fd=%d slot=%d\n", cfd, nconns - 1);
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
                        int handled = srv.handle_conn(c);
                        if (!handled) break;
                        if (c->inlen == before && !c->closing) break;
                        if (verbose) fprintf(stderr, "stillroom: request served, %d bytes buffered\n", c->inlen);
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
                    if (verbose) fprintf(stderr, "stillroom: close fd=%d slot=%d nconns=%d\n", c->fd, i, nconns);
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
    printf("stillroom stopped (%ld requests served)\n", srv.request_count());
    return 0;
}
