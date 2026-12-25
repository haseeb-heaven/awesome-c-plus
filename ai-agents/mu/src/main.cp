/*
 * mu — a thin LLM chat CLI over HTTP/SSE, written in C+.
 *
 * Talks to any OpenAI-compatible /chat/completions SSE endpoint:
 *   - streams tokens to stdout as they arrive
 *   - keeps recent context in a fixed-size ring buffer
 *   - appends every turn to a JSONL history file
 *   - /clear wipes context and history
 *   - one-shot mode:  mu -p "prompt"
 *   - offline mock:   mu --mock -p "prompt"   (embedded SSE source, same parser)
 *
 * Transports:
 *   http://   raw POSIX sockets (streaming, chunked-aware), no dependencies
 *   https://  curl subprocess (config written to a 0600 temp file so the key
 *             never appears in argv); the byte stream feeds the same SSE parser
 *   Windows:  curl for every URL (raw socket path is POSIX-only)
 *
 * Build:  c+ build src/main.cp --release -o bin/mu
 */
#include "cplus/cplus.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <errno.h>
#include <time.h>
#ifndef _WIN32
#include <unistd.h>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <netdb.h>
#include <netinet/in.h>
#endif

#define MU_VERSION "0.1.0"

/* ---------------------------------------------------------------- strings */

struct Str {
    char *data;
    size_t len;
    size_t cap;
};

static void str_init(struct Str *s) { s->data = nullptr; s->len = 0; s->cap = 0; }

static int str_reserve(struct Str *s, size_t extra) {
    size_t need = s->len + extra + 1;
    if (need <= s->cap) return 0;
    size_t nc = s->cap ? s->cap : 64;
    while (nc < need) nc *= 2;
    char *p = (char *)realloc(s->data, nc);
    if (!p) return -1;
    s->data = p;
    s->cap = nc;
    return 0;
}

static int str_addn(struct Str *s, const char *p, size_t n) {
    if (str_reserve(s, n) != 0) return -1;
    memcpy(s->data + s->len, p, n);
    s->len += n;
    s->data[s->len] = 0;
    return 0;
}

static int str_adds(struct Str *s, const char *p) { return str_addn(s, p, strlen(p)); }

static int str_addc(struct Str *s, char c) { return str_addn(s, &c, 1); }

static void str_clear(struct Str *s) { s->len = 0; if (s->data) s->data[0] = 0; }

static void str_free(struct Str *s) { free(s->data); s->data = nullptr; s->len = 0; s->cap = 0; }

static const char *str_c(const struct Str *s) { return s->data ? s->data : ""; }

/* ------------------------------------------------------------------- time */

static double now_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

/* ------------------------------------------------------------------- json */

static void json_escape_n(struct Str *out, const char *s, size_t n) {
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        switch (c) {
        case '"': str_adds(out, "\\\""); break;
        case '\\': str_adds(out, "\\\\"); break;
        case '\n': str_adds(out, "\\n"); break;
        case '\r': str_adds(out, "\\r"); break;
        case '\t': str_adds(out, "\\t"); break;
        default:
            if (c < 0x20) {
                char tmp[8];
                snprintf(tmp, sizeof tmp, "\\u%04x", (unsigned int)c);
                str_adds(out, tmp);
            } else {
                str_addc(out, (char)c);
            }
        }
    }
}

static void utf8_append(struct Str *out, unsigned int cp) {
    if (cp <= 0x7F) {
        str_addc(out, (char)cp);
    } else if (cp <= 0x7FF) {
        str_addc(out, (char)(0xC0 | (cp >> 6)));
        str_addc(out, (char)(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        str_addc(out, (char)(0xE0 | (cp >> 12)));
        str_addc(out, (char)(0x80 | ((cp >> 6) & 0x3F)));
        str_addc(out, (char)(0x80 | (cp & 0x3F)));
    } else {
        str_addc(out, (char)(0xF0 | (cp >> 18)));
        str_addc(out, (char)(0x80 | ((cp >> 12) & 0x3F)));
        str_addc(out, (char)(0x80 | ((cp >> 6) & 0x3F)));
        str_addc(out, (char)(0x80 | (cp & 0x3F)));
    }
}

static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int parse_u4(const char *p, unsigned int *out) {
    unsigned int v = 0;
    for (int i = 0; i < 4; i++) {
        int h = hexval(p[i]);
        if (h < 0) return -1;
        v = (v << 4) | (unsigned int)h;
    }
    *out = v;
    return 0;
}

/* Parse a JSON string starting just after its opening quote. */
static void json_string_append(struct Str *out, const char *p, const char **end) {
    while (*p && *p != '"') {
        if (*p == '\\' && p[1]) {
            p++;
            switch (*p) {
            case 'n': str_addc(out, '\n'); p++; break;
            case 'r': str_addc(out, '\r'); p++; break;
            case 't': str_addc(out, '\t'); p++; break;
            case 'b': str_addc(out, '\b'); p++; break;
            case 'f': str_addc(out, '\f'); p++; break;
            case '/': str_addc(out, '/'); p++; break;
            case '"': str_addc(out, '"'); p++; break;
            case '\\': str_addc(out, '\\'); p++; break;
            case 'u': {
                unsigned int cp = 0;
                if (parse_u4(p + 1, &cp) == 0) {
                    if (cp >= 0xD800 && cp <= 0xDBFF && p[5] == '\\' && p[6] == 'u') {
                        unsigned int lo = 0;
                        if (parse_u4(p + 7, &lo) == 0 && lo >= 0xDC00 && lo <= 0xDFFF) {
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                            p += 11;
                        } else {
                            p += 5;
                        }
                    } else {
                        p += 5;
                    }
                    utf8_append(out, cp);
                } else {
                    p++;
                }
                break;
            }
            default: str_addc(out, *p); p++; break;
            }
        } else {
            str_addc(out, *p);
            p++;
        }
    }
    if (*p == '"') p++;
    if (end) *end = p;
}

/* Find the nth *string* value of "key" in a JSON document. Returns 1 on hit. */
static int json_find_value(struct Str *out, const char *json, const char *key, int nth) {
    char pat[128];
    snprintf(pat, sizeof pat, "\"%s\"", key);
    const char *p = json;
    int seen = 0;
    while ((p = strstr(p, pat)) != nullptr) {
        const char *q = p + strlen(pat);
        while (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n') q++;
        p = q;
        if (*q != ':') continue;
        q++;
        while (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n') q++;
        if (*q != '"') continue;
        if (seen == nth) {
            str_clear(out);
            json_string_append(out, q + 1, nullptr);
            return 1;
        }
        seen++;
    }
    return 0;
}

/* -------------------------------------------------------------- SSE state */

struct SseState {
    struct Str line;
    struct Str data;
    struct Str rawbuf;
    struct Str reply;
    FILE *out;
    int raw;
    int done;
    long chunks;
    char error[1024];
    double start_time;
    double first_token_time;
};

static void sse_init(struct SseState *st, FILE *out, int raw) {
    str_init(&st->line);
    str_init(&st->data);
    str_init(&st->rawbuf);
    str_init(&st->reply);
    st->out = out;
    st->raw = raw;
    st->done = 0;
    st->chunks = 0;
    st->error[0] = 0;
    st->start_time = now_sec();
    st->first_token_time = 0.0;
}

static void sse_free(struct SseState *st) {
    str_free(&st->line);
    str_free(&st->data);
    str_free(&st->rawbuf);
    str_free(&st->reply);
}

static void sse_dispatch(struct SseState *st) {
    if (st->data.len == 0) return;
    if (strcmp(st->data.data, "[DONE]") == 0) {
        st->done = 1;
        str_clear(&st->data);
        return;
    }
    struct Str tmp;
    str_init(&tmp);
    if (json_find_value(&tmp, st->data.data, "content", 0) && tmp.len > 0) {
        size_t wrote = fwrite(tmp.data, 1, tmp.len, st->out);
        (void)wrote;
        fflush(st->out);
        str_addn(&st->reply, tmp.data, tmp.len);
        st->chunks++;
        if (st->first_token_time == 0.0) st->first_token_time = now_sec();
    } else if (st->chunks == 0 && strstr(st->data.data, "\"error\"") != nullptr) {
        str_clear(&tmp);
        if (json_find_value(&tmp, st->data.data, "message", 0) && st->error[0] == 0) {
            snprintf(st->error, sizeof st->error, "%s", tmp.data);
        }
    }
    str_free(&tmp);
    str_clear(&st->data);
}

static void sse_handle_line(struct SseState *st) {
    char *l = st->line.data;
    if (!l) l = (char *)"";
    size_t n = st->line.len;
    while (n > 0 && (l[n - 1] == '\r' || l[n - 1] == '\n')) n--;
    l[n] = 0;
    if (st->raw && n > 0) fprintf(stderr, "sse| %s\n", l);
    if (n == 0) {
        if (st->data.len > 0) sse_dispatch(st);
        return;
    }
    if (strncmp(l, "data:", 5) == 0) {
        const char *v = l + 5;
        while (*v == ' ') v++;
        if (st->data.len > 0) str_addc(&st->data, '\n');
        str_adds(&st->data, v);
        return;
    }
    if (l[0] == ':' || strncmp(l, "event:", 6) == 0 || strncmp(l, "id:", 3) == 0 || strncmp(l, "retry:", 6) == 0) return;
    if (st->rawbuf.len < 2048) {
        str_adds(&st->rawbuf, l);
        str_addc(&st->rawbuf, '\n');
    }
    str_clear(&st->line);
}

static void sse_feed(struct SseState *st, const char *buf, size_t n) {
    for (size_t i = 0; i < n && !st->done; i++) {
        char c = buf[i];
        if (c == '\n') {
            sse_handle_line(st);
            str_clear(&st->line);
        } else {
            str_addc(&st->line, c);
        }
    }
}

/* Pull an error message out of a non-SSE body (e.g. a 401 JSON response). */
static void sse_error_from_raw(struct SseState *st, char *errbuf, size_t errcap) {
    if (st->error[0]) {
        snprintf(errbuf, errcap, "%s", st->error);
        return;
    }
    if (st->rawbuf.len > 0) {
        struct Str tmp;
        str_init(&tmp);
        if (json_find_value(&tmp, st->rawbuf.data, "message", 0) && tmp.len > 0) {
            snprintf(errbuf, errcap, "%s", tmp.data);
        } else {
            size_t n = st->rawbuf.len;
            if (n > errcap - 1) n = errcap - 1;
            memcpy(errbuf, st->rawbuf.data, n);
            errbuf[n] = 0;
            for (size_t i = 0; i < n; i++) if (errbuf[i] == '\n') errbuf[i] = ' ';
        }
        str_free(&tmp);
    } else if (st->chunks == 0) {
        snprintf(errbuf, errcap, "empty response (no SSE data events)");
    } else {
        snprintf(errbuf, errcap, "connection closed before stream completed");
    }
}

/* ------------------------------------------------------------ mock source */

static void mock_emit(struct SseState *st, const char *json_delta) {
    struct Str ev;
    str_init(&ev);
    str_adds(&ev, "data: {\"id\":\"mock-0\",\"object\":\"chat.completion.chunk\",\"created\":0,\"model\":\"mu-mock\",\"choices\":[{\"index\":0,\"delta\":");
    str_adds(&ev, json_delta);
    str_adds(&ev, ",\"finish_reason\":null}]}\n\n");
    sse_feed(st, ev.data, ev.len);
    str_free(&ev);
}

static void mock_stream(struct SseState *st, const char *reply) {
    mock_emit(st, "{\"role\":\"assistant\",\"content\":\"\"}");
    size_t len = strlen(reply);
    size_t i = 0;
    while (i < len && !st->done) {
        size_t n = 3 + (i % 5);
        if (i + n > len) n = len - i;
        struct Str d;
        str_init(&d);
        str_adds(&d, "{\"content\":\"");
        json_escape_n(&d, reply + i, n);
        str_adds(&d, "\"}");
        mock_emit(st, d.data);
        str_free(&d);
        i += n;
    }
    if (!st->done) {
        const char *fin = "data: {\"id\":\"mock-0\",\"object\":\"chat.completion.chunk\",\"created\":0,\"model\":\"mu-mock\",\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"stop\"}]}\n\n";
        sse_feed(st, fin, strlen(fin));
        sse_feed(st, "data: [DONE]\n\n", 14);
    }
}

/* ---------------------------------------------------------------- history */

struct Ring {
    char **slots;
    int cap;
    int count;
    int start;
};

static void ring_init(struct Ring *r, int cap) {
    r->cap = cap > 0 ? cap : 0;
    r->count = 0;
    r->start = 0;
    r->slots = r->cap > 0 ? (char **)calloc((size_t)r->cap, sizeof(char *)) : nullptr;
    if (!r->slots) r->cap = 0;
}

static char *dup_str(const char *s) {
    size_t n = strlen(s);
    char *p = (char *)malloc(n + 1);
    if (p) memcpy(p, s, n + 1);
    return p;
}

static void ring_push(struct Ring *r, const char *s) {
    if (!r->slots || r->cap <= 0) return;
    char *copy = dup_str(s ? s : "");
    if (!copy) return;
    int cap = r->cap > 0 ? r->cap : 1;
    if (r->count < cap) {
        int idx = (r->start + r->count) % cap;
        r->slots[idx] = copy;
        r->count++;
    } else {
        free(r->slots[r->start]);
        r->slots[r->start] = copy;
        r->start = (r->start + 1) % cap;
    }
}

static const char *ring_at(const struct Ring *r, int i) {
    if (!r->slots || i < 0 || i >= r->count) return nullptr;
    int cap = r->cap > 0 ? r->cap : 1;
    return r->slots[(r->start + i) % cap];
}

static void ring_clear(struct Ring *r) {
    if (!r->slots) return;
    for (int i = 0; i < r->cap; i++) {
        free(r->slots[i]);
        r->slots[i] = nullptr;
    }
    r->count = 0;
    r->start = 0;
}

static void ring_drop(struct Ring *r) {
    if (!r->slots) return;
    ring_clear(r);
    free(r->slots);
    r->slots = nullptr;
    r->cap = 0;
}

static void history_append(const char *path, const char *role, const char *content) {
    if (!path || !path[0]) return;
    FILE *f = fopen(path, "a");
    if (!f) {
        fprintf(stderr, "mu: warning: cannot append history %s: %s\n", path, strerror(errno));
        return;
    }
    struct Str line;
    str_init(&line);
    str_adds(&line, "{\"role\":\"");
    str_adds(&line, role);
    str_adds(&line, "\",\"content\":\"");
    json_escape_n(&line, content, strlen(content));
    str_adds(&line, "\"}\n");
    size_t wrote = fwrite(line.data, 1, line.len, f);
    (void)wrote;
    fclose(f);
    str_free(&line);
}

static void history_clear(const char *path) {
    if (!path || !path[0]) return;
    FILE *f = fopen(path, "w");
    if (f) fclose(f);
}

static void history_load(const char *path, struct Ring *ring) {
    if (!path || !path[0] || ring->cap <= 0) return;
    FILE *f = fopen(path, "r");
    if (!f) return;
    char *line = nullptr;
    size_t cap = 0;
    ssize_t n;
    while ((n = getline(&line, &cap, f)) > 0) {
        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
        if (n == 0 || line[0] != '{') continue;
        if (strstr(line, "\"role\"") == nullptr || strstr(line, "\"content\"") == nullptr) continue;
        ring_push(ring, line);
    }
    free(line);
    fclose(f);
}

/* ------------------------------------------------------------------- HTTP */

#ifndef _WIN32
struct ParsedUrl {
    char scheme[8];
    char host[256];
    int port;
    char path[1024];
};

static int parse_url(const char *url, struct ParsedUrl *u) {
    memset(u, 0, sizeof(*u));
    const char *p = url;
    if (strncmp(url, "http://", 7) == 0) {
        snprintf(u->scheme, sizeof u->scheme, "http");
        p = url + 7;
        u->port = 80;
    } else if (strncmp(url, "https://", 8) == 0) {
        snprintf(u->scheme, sizeof u->scheme, "https");
        p = url + 8;
        u->port = 443;
    } else {
        return -1;
    }
    const char *slash = strchr(p, '/');
    size_t hostlen = slash ? (size_t)(slash - p) : strlen(p);
    if (hostlen == 0 || hostlen >= sizeof(u->host)) return -1;
    memcpy(u->host, p, hostlen);
    u->host[hostlen] = 0;
    char *colon = strrchr(u->host, ':');
    if (colon) {
        *colon = 0;
        u->port = atoi(colon + 1);
        if (u->port <= 0) u->port = 80;
    }
    if (slash) {
        if (strlen(slash) >= sizeof(u->path)) return -1;
        snprintf(u->path, sizeof u->path, "%s", slash);
    } else {
        snprintf(u->path, sizeof u->path, "/");
    }
    return 0;
}

static int send_all(int fd, const char *buf, size_t len) {
    size_t off = 0;
    while (off < len) {
        ssize_t w = send(fd, buf + off, len - off, 0);
        if (w <= 0) {
            if (w < 0 && errno == EINTR) continue;
            return -1;
        }
        off += (size_t)w;
    }
    return 0;
}

/* Read one line from fd into out (without newline). Returns length or -1. */
static int read_line_fd(int fd, struct Str *out, char *stash, size_t *stash_len) {
    str_clear(out);
    for (;;) {
        if (*stash_len > 0) {
            char *nl = (char *)memchr(stash, '\n', *stash_len);
            if (nl) {
                size_t take = (size_t)(nl - stash);
                str_addn(out, stash, take);
                size_t rest = *stash_len - take - 1;
                memmove(stash, nl + 1, rest);
                *stash_len = rest;
                if (out->len > 0 && out->data[out->len - 1] == '\r') out->data[--out->len] = 0;
                return (int)out->len;
            }
            str_addn(out, stash, *stash_len);
            *stash_len = 0;
        }
        char tmp[4096];
        ssize_t r = recv(fd, tmp, sizeof tmp, 0);
        if (r < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (r == 0) return -1;
        memcpy(stash, tmp, (size_t)r);
        *stash_len = (size_t)r;
    }
}

static int http_socket_stream(const char *url, const char *api_key, const char *body, struct SseState *st, char *errbuf, size_t errcap) {
    struct ParsedUrl u;
    if (parse_url(url, &u) != 0) {
        snprintf(errbuf, errcap, "unsupported URL: %s", url);
        return -1;
    }
    if (strcmp(u.scheme, "http") != 0) {
        snprintf(errbuf, errcap, "raw socket transport only speaks http://");
        return -1;
    }
    struct addrinfo hints;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo *res = nullptr;
    char portstr[16];
    snprintf(portstr, sizeof portstr, "%d", u.port);
    int gai = getaddrinfo(u.host, portstr, &hints, &res);
    if (gai != 0) {
        snprintf(errbuf, errcap, "cannot resolve %s: %s", u.host, gai_strerror(gai));
        return -1;
    }
    int fd = -1;
    for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
        fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd < 0) continue;
        if (connect(fd, ai->ai_addr, ai->ai_addrlen) == 0) break;
        close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    if (fd < 0) {
        snprintf(errbuf, errcap, "cannot connect to %s:%d: %s", u.host, u.port, strerror(errno));
        return -1;
    }

    struct Str req;
    str_init(&req);
    str_adds(&req, "POST ");
    str_adds(&req, u.path);
    str_adds(&req, " HTTP/1.1\r\nHost: ");
    str_adds(&req, u.host);
    str_adds(&req, "\r\nContent-Type: application/json\r\nAccept: text/event-stream\r\nConnection: close\r\nUser-Agent: mu/" MU_VERSION "\r\n");
    if (api_key && api_key[0]) {
        str_adds(&req, "Authorization: Bearer ");
        str_adds(&req, api_key);
        str_adds(&req, "\r\n");
    }
    char cl[64];
    snprintf(cl, sizeof cl, "Content-Length: %zu\r\n\r\n", strlen(body));
    str_adds(&req, cl);
    str_adds(&req, body);

    if (send_all(fd, req.data, req.len) != 0) {
        snprintf(errbuf, errcap, "send failed: %s", strerror(errno));
        close(fd);
        str_free(&req);
        return -1;
    }
    str_free(&req);

    /* Read the header block a line at a time, keeping any leftover bytes. */
    static char stash[8192];
    size_t stash_len = 0;
    struct Str line;
    str_init(&line);
    struct Str hdr;
    str_init(&hdr);
    int status = 0;
    int chunked = 0;
    for (;;) {
        if (read_line_fd(fd, &line, stash, &stash_len) < 0) {
            snprintf(errbuf, errcap, "connection closed while reading headers");
            str_free(&line);
            str_free(&hdr);
            close(fd);
            return -1;
        }
        if (line.len == 0) break;
        if (hdr.len == 0) sscanf(line.data, "HTTP/%*s %d", &status);
        str_adds(&hdr, line.data);
        str_addc(&hdr, '\n');
    }
    if (hdr.data) {
        for (size_t hi = 0; hdr.data[hi]; hi++) hdr.data[hi] = (char)tolower((unsigned char)hdr.data[hi]);
        if (strstr(hdr.data, "transfer-encoding: chunked")) chunked = 1;
    }
    str_free(&line);
    str_free(&hdr);

    if (status != 200) {
        /* Drain the error body into the raw buffer so callers can report it. */
        if (stash_len > 0) str_addn(&st->rawbuf, stash, stash_len);
        for (int reads = 0; reads < 4; reads++) {
            char tmp[2048];
            ssize_t r = recv(fd, tmp, sizeof tmp, 0);
            if (r <= 0) break;
            str_addn(&st->rawbuf, tmp, (size_t)r);
        }
        snprintf(errbuf, errcap, "HTTP %d", status);
        close(fd);
        return -2;
    }

    /* Feed the leftover bytes, then the rest of the socket. */
    struct Str pending;
    str_init(&pending);
    str_addn(&pending, stash, stash_len);
    stash_len = 0;

    int eof = 0;
    int chunk_done = 0;
    int chunk_state = 0; /* 0 size line, 1 data, 2 trailing CRLF */
    long chunk_rem = 0;
    while (!eof && !st->done && !chunk_done) {
        if (pending.len == 0) {
            char tmp[8192];
            ssize_t r = recv(fd, tmp, sizeof tmp, 0);
            if (r < 0) {
                if (errno == EINTR) continue;
                snprintf(errbuf, errcap, "recv failed: %s", strerror(errno));
                str_free(&pending);
                close(fd);
                return -1;
            }
            if (r == 0) {
                eof = 1;
                break;
            }
            str_addn(&pending, tmp, (size_t)r);
        }
        if (!chunked) {
            sse_feed(st, pending.data, pending.len);
            str_clear(&pending);
            continue;
        }
        size_t pos = 0;
        while (pos < pending.len && !chunk_done && !st->done) {
            if (chunk_state == 0) {
                char *nl = (char *)memchr(pending.data + pos, '\n', pending.len - pos);
                if (!nl) break;
                size_t linelen = (size_t)(nl - (pending.data + pos));
                *nl = 0;
                char *sz = pending.data + pos;
                char *semi = strchr(sz, ';');
                if (semi) *semi = 0;
                chunk_rem = strtol(sz, nullptr, 16);
                pos = (size_t)(nl - pending.data) + 1;
                if (chunk_rem <= 0) {
                    chunk_done = 1;
                } else {
                    chunk_state = 1;
                }
            } else if (chunk_state == 1) {
                size_t avail = pending.len - pos;
                size_t take = (size_t)chunk_rem < avail ? (size_t)chunk_rem : avail;
                sse_feed(st, pending.data + pos, take);
                pos += take;
                chunk_rem -= (long)take;
                if (chunk_rem == 0) chunk_state = 2;
            } else {
                char *nl = (char *)memchr(pending.data + pos, '\n', pending.len - pos);
                if (!nl) break;
                pos = (size_t)(nl - pending.data) + 1;
                chunk_state = 0;
            }
        }
        if (pos > 0) {
            memmove(pending.data, pending.data + pos, pending.len - pos);
            pending.len -= pos;
            pending.data[pending.len] = 0;
        }
    }
    str_free(&pending);
    close(fd);
    if (!st->done && !st->chunks) {
        snprintf(errbuf, errcap, "stream ended with no content");
        return -1;
    }
    return 0;
}
#endif /* _WIN32 */

static void cfg_escape(struct Str *out, const char *s) {
    for (const char *p = s; *p; p++) {
        if (*p == '"' || *p == '\\') str_addc(out, '\\');
        if (*p == '\n') { str_adds(out, "\\n"); continue; }
        if (*p == '\r') continue;
        str_addc(out, *p);
    }
}

static int http_curl_stream(const char *url, const char *api_key, const char *body, int timeout_s, struct SseState *st, char *errbuf, size_t errcap) {
    char bpath[128], cpath[128], hpath[128];
#ifndef _WIN32
    snprintf(bpath, sizeof bpath, "/tmp/mu-body-XXXXXX");
    int bfd = mkstemp(bpath);
    if (bfd < 0) {
        snprintf(errbuf, errcap, "cannot create temp file: %s", strerror(errno));
        return -1;
    }
    size_t blen = strlen(body);
    if (write(bfd, body, blen) != (ssize_t)blen) {
        close(bfd);
        unlink(bpath);
        snprintf(errbuf, errcap, "cannot write request body");
        return -1;
    }
    close(bfd);
    snprintf(cpath, sizeof cpath, "/tmp/mu-cfg-XXXXXX");
    int cfd = mkstemp(cpath);
    if (cfd < 0) {
        unlink(bpath);
        snprintf(errbuf, errcap, "cannot create temp file");
        return -1;
    }
    fchmod(cfd, 0600);
    snprintf(hpath, sizeof hpath, "/tmp/mu-hdr-XXXXXX");
    int hfd = mkstemp(hpath);
    if (hfd >= 0) close(hfd);
#else
    snprintf(bpath, sizeof bpath, "mu-body.tmp");
    snprintf(cpath, sizeof cpath, "mu-cfg.tmp");
    snprintf(hpath, sizeof hpath, "mu-hdr.tmp");
    FILE *wb = fopen(bpath, "wb");
    if (!wb) {
        snprintf(errbuf, errcap, "cannot create temp body");
        return -1;
    }
    size_t wrote = fwrite(body, 1, strlen(body), wb);
    (void)wrote;
    fclose(wb);
    int cfd = -1;
#endif
    FILE *cf = fdopen(cfd, "w");
    if (!cf) {
#ifndef _WIN32
        close(cfd);
        unlink(bpath);
        unlink(cpath);
        unlink(hpath);
#else
        remove(bpath);
#endif
        snprintf(errbuf, errcap, "cannot open curl config");
        return -1;
    }
    struct Str e;
    str_init(&e);
    cfg_escape(&e, url);
    fprintf(cf, "url = \"%s\"\n", e.data);
    str_clear(&e);
    fprintf(cf, "request = \"POST\"\n");
    fprintf(cf, "header = \"Content-Type: application/json\"\n");
    fprintf(cf, "header = \"Accept: text/event-stream\"\n");
    fprintf(cf, "header = \"User-Agent: mu/" MU_VERSION "\"\n");
    if (api_key && api_key[0]) {
        fprintf(cf, "header = \"Authorization: Bearer ");
        cfg_escape(&e, api_key);
        fprintf(cf, "%s\"\n", e.data);
        str_clear(&e);
    }
    fprintf(cf, "data-binary = \"@%s\"\n", bpath);
    fprintf(cf, "dump-header = \"%s\"\n", hpath);
    if (timeout_s > 0) fprintf(cf, "max-time = %d\n", timeout_s);
    fprintf(cf, "silent\n");
    fprintf(cf, "show-error\n");
    fprintf(cf, "no-buffer\n");
    str_free(&e);
    fclose(cf);

    struct Str cmd;
    str_init(&cmd);
    str_adds(&cmd, "curl --config \"");
    str_adds(&cmd, cpath);
    str_adds(&cmd, "\"");
    FILE *pipe = popen(cmd.data, "r");
    str_free(&cmd);
    if (!pipe) {
#ifndef _WIN32
        unlink(bpath);
        unlink(cpath);
        unlink(hpath);
#else
        remove(bpath);
        remove(cpath);
        remove(hpath);
#endif
        snprintf(errbuf, errcap, "cannot launch curl (is it installed?)");
        return -1;
    }
    char buf[4096];
    size_t r;
    while ((r = fread(buf, 1, sizeof buf, pipe)) > 0) {
        sse_feed(st, buf, r);
    }
    int rc = pclose(pipe);
    int status = 0;
    FILE *hf = fopen(hpath, "r");
    if (hf) {
        char hline[512];
        if (fgets(hline, sizeof hline, hf)) sscanf(hline, "HTTP/%*s %d", &status);
        if (status == 0 && fgets(hline, sizeof hline, hf)) sscanf(hline, "HTTP/%*s %d", &status);
        fclose(hf);
    }
#ifndef _WIN32
    unlink(bpath);
    unlink(cpath);
    unlink(hpath);
#else
    remove(bpath);
    remove(cpath);
    remove(hpath);
#endif
    if (rc != 0) {
        snprintf(errbuf, errcap, "curl failed (exit %d)", rc >> 8);
        return -1;
    }
    if (status != 0 && status != 200) {
        if (st->error[0]) snprintf(errbuf, errcap, "HTTP %d: %s", status, st->error);
        else snprintf(errbuf, errcap, "HTTP %d", status);
        return -2;
    }
    if (!st->done && !st->chunks) {
        snprintf(errbuf, errcap, "stream ended with no content");
        return -1;
    }
    return 0;
}

/* ------------------------------------------------------------- chat request */

struct Options {
    const char *prompt;
    const char *model;
    const char *base_url;
    const char *api_key;
    const char *system;
    const char *history_path;
    const char *mock_reply;
    int ring_cap;
    int max_tokens;
    int quiet;
    int raw;
    int mock;
    int use_history;
    int timeout_s;
};

static void build_request(struct Str *out, const struct Options *o, const struct Ring *ring, const char *user_text) {
    str_adds(out, "{\"model\":\"");
    json_escape_n(out, o->model, strlen(o->model));
    str_adds(out, "\",\"stream\":true,\"max_tokens\":");
    char num[32];
    snprintf(num, sizeof num, "%d", o->max_tokens);
    str_adds(out, num);
    str_adds(out, ",\"messages\":[{\"role\":\"system\",\"content\":\"");
    json_escape_n(out, o->system, strlen(o->system));
    str_adds(out, "\"}");
    for (int i = 0; i < ring->count; i++) {
        const char *m = ring_at(ring, i);
        if (!m) continue;
        str_addc(out, ',');
        str_adds(out, m);
    }
    str_adds(out, ",{\"role\":\"user\",\"content\":\"");
    json_escape_n(out, user_text, strlen(user_text));
    str_adds(out, "\"}]}");
}

static int send_prompt(const struct Options *o, const struct Ring *ring, const char *user_text, struct SseState *st, char *errbuf, size_t errcap) {
    st->start_time = now_sec();
    st->first_token_time = 0.0;
    st->chunks = 0;
    st->done = 0;
    st->error[0] = 0;
    str_clear(&st->reply);
    str_clear(&st->rawbuf);
    str_clear(&st->line);
    str_clear(&st->data);

    if (o->mock) {
        struct Str reply;
        str_init(&reply);
        if (o->mock_reply && o->mock_reply[0]) {
            str_adds(&reply, o->mock_reply);
        } else {
            str_adds(&reply, "Hello from mu mock! You said: ");
            str_adds(&reply, user_text);
        }
        mock_stream(st, reply.data);
        str_free(&reply);
        return 0;
    }

    struct Str endpoint;
    str_init(&endpoint);
    str_adds(&endpoint, o->base_url);
    size_t bl = strlen(o->base_url);
    while (bl > 0 && o->base_url[bl - 1] == '/') bl--;
    if (endpoint.len > bl) {
        endpoint.len = bl;
        endpoint.data[bl] = 0;
    }
    if (strstr(endpoint.data, "/chat/completions") == nullptr) str_adds(&endpoint, "/chat/completions");

    struct Str req;
    str_init(&req);
    build_request(&req, o, ring, user_text);

    int rc;
    int force_curl = 0;
    const char *transport = getenv("MU_TRANSPORT");
    if (transport && strcmp(transport, "curl") == 0) force_curl = 1;
#ifdef _WIN32
    force_curl = 1;
#endif
    if (!force_curl && strncmp(endpoint.data, "http://", 7) == 0) {
#ifndef _WIN32
        rc = http_socket_stream(endpoint.data, o->api_key, req.data, st, errbuf, errcap);
#else
        rc = -1;
#endif
    } else {
        rc = http_curl_stream(endpoint.data, o->api_key, req.data, o->timeout_s, st, errbuf, errcap);
    }
    str_free(&req);
    str_free(&endpoint);
    if (rc != 0) {
        if (rc == -2) {
            /* HTTP error status: keep errbuf and append API message if we have one */
            char api[1024];
            sse_error_from_raw(st, api, sizeof api);
            char tmp[1200];
            snprintf(tmp, sizeof tmp, "%s", errbuf);
            snprintf(errbuf, errcap, "%s: %s", tmp, api);
        }
        return -1;
    }
    return 0;
}

static void print_stats(const struct Options *o, const struct SseState *st, int include_prompt_len) {
    if (o->quiet) return;
    double total = now_sec() - st->start_time;
    double ttft = st->first_token_time > 0.0 ? st->first_token_time - st->start_time : total;
    double rate = total > 0.0 ? (double)st->chunks / total : 0.0;
    if (include_prompt_len)
        fprintf(stderr, "[mu] %ld chunks · ttft %.2fs · %.2fs total · %.0f tok/s\n", st->chunks, ttft, total, rate);
    else
        fprintf(stderr, "[mu] %ld chunks · ttft %.2fs · %.2fs total · %.0f tok/s\n", st->chunks, ttft, total, rate);
}

/* --------------------------------------------------------------------- CLI */

static void print_help(FILE *f) {
    fprintf(f,
        "mu " MU_VERSION " — thin LLM chat CLI over HTTP/SSE\n"
        "\n"
        "usage:\n"
        "  mu [options]                 interactive chat (reads lines from stdin)\n"
        "  mu -p \"prompt\" [options]     one-shot: stream one reply and exit\n"
        "\n"
        "options:\n"
        "  -p, --prompt <text>     one-shot prompt\n"
        "  -m, --model <name>      model (env MU_MODEL, default gpt-4o-mini)\n"
        "  -b, --base-url <url>    OpenAI-compatible base URL (env MU_BASE_URL,\n"
        "                          default https://api.openai.com/v1)\n"
        "  -k, --api-key <key>     API key (env MU_API_KEY or OPENAI_API_KEY)\n"
        "      --system <text>     system prompt (default \"You are mu, a concise assistant.\")\n"
        "      --ring <n>          context ring buffer size in messages (default 8, 0 = off)\n"
        "      --max-tokens <n>    max_tokens to request (default 512)\n"
        "      --history <path>    JSONL history file (env MU_HISTORY, default ~/.mu/history.jsonl)\n"
        "      --no-history        do not read or write the history file\n"
        "      --mock              offline: stream from the embedded mock SSE source\n"
        "      --mock-reply <text> fixed reply text for --mock\n"
        "      --timeout <sec>     curl transport timeout (default 120)\n"
        "      --raw               echo raw SSE lines to stderr\n"
        "      --quiet             suppress the [mu] stats line\n"
        "  -V, --version           print version\n"
        "  -h, --help              this help\n"
        "\n"
        "interactive commands:\n"
        "  /clear    wipe ring buffer and history file\n"
        "  /ring     show the messages currently held in the ring buffer\n"
        "  /history  show the history file path\n"
        "  /model <name>  switch model for the rest of the session\n"
        "  /help     this list\n"
        "  /exit     quit\n"
        "\n"
        "environment:\n"
        "  MU_API_KEY | OPENAI_API_KEY   bearer token (never logged)\n"
        "  MU_BASE_URL, MU_MODEL, MU_HISTORY, MU_TRANSPORT=curl\n");
}

static const char *arg_value(int argc, char **argv, int *i, const char *name, const char *inline_val) {
    if (inline_val) return inline_val;
    if (*i + 1 < argc) {
        (*i)++;
        return argv[*i];
    }
    fprintf(stderr, "mu: %s requires a value\n", name);
    exit(2);
}

static const char *eq_value(char *arg, const char *flag) {
    size_t n = strlen(flag);
    if (strncmp(arg, flag, n) == 0 && arg[n] == '=') return arg + n + 1;
    return nullptr;
}

static void default_history_path(char *buf, size_t cap) {
    const char *env = getenv("MU_HISTORY");
    if (env && env[0]) {
        snprintf(buf, cap, "%s", env);
        return;
    }
    const char *home = getenv("HOME");
#ifdef _WIN32
    if (!home || !home[0]) home = getenv("USERPROFILE");
#endif
    if (home && home[0]) snprintf(buf, cap, "%s/.mu/history.jsonl", home);
    else snprintf(buf, cap, ".mu-history.jsonl");
}

static void ensure_parent_dir(const char *path) {
#ifndef _WIN32
    char tmp[1024];
    snprintf(tmp, sizeof tmp, "%s", path);
    char *slash = strrchr(tmp, '/');
    if (!slash) return;
    *slash = 0;
    if (tmp[0]) mkdir(tmp, 0755);
#endif
}

static int is_tty_stdin(void) {
#ifdef _WIN32
    return 0;
#else
    return isatty(fileno(stdin)) ? 1 : 0;
#endif
}

/* Handle one /command. Returns 1 if handled. */
static int handle_command(const char *line, struct Options *o, struct Ring *ring, char *history_buf, size_t history_cap) {
    if (line[0] != '/') return 0;
    if (strcmp(line, "/exit") == 0 || strcmp(line, "/quit") == 0) {
        exit(0);
    }
    if (strcmp(line, "/help") == 0) {
        printf("/clear  wipe ring buffer and history file\n"
               "/ring   show the ring buffer contents\n"
               "/history  show the history file path\n"
               "/model <name>  switch model\n"
               "/exit   quit\n");
        fflush(stdout);
        return 1;
    }
    if (strcmp(line, "/clear") == 0) {
        ring_clear(ring);
        if (o->use_history) history_clear(history_buf);
        printf("cleared: ring buffer (0/%d) and %s\n", o->ring_cap, o->use_history ? history_buf : "(history disabled)");
        fflush(stdout);
        return 1;
    }
    if (strcmp(line, "/ring") == 0) {
        printf("ring buffer %d/%d:\n", ring->count, ring->cap);
        for (int i = 0; i < ring->count; i++) printf("  [%d] %s\n", i, ring_at(ring, i));
        fflush(stdout);
        return 1;
    }
    if (strcmp(line, "/history") == 0) {
        printf("%s\n", o->use_history ? history_buf : "(history disabled)");
        fflush(stdout);
        return 1;
    }
    if (strncmp(line, "/model ", 7) == 0) {
        const char *m = line + 7;
        while (*m == ' ') m++;
        if (*m) {
            static char model_buf[128];
            snprintf(model_buf, sizeof model_buf, "%s", m);
            o->model = model_buf;
            printf("model: %s\n", o->model);
        }
        fflush(stdout);
        (void)history_cap;
        return 1;
    }
    printf("unknown command (try /help)\n");
    fflush(stdout);
    return 1;
}

int main(int argc, char **argv) {
    struct Options o;
    memset(&o, 0, sizeof o);
    o.ring_cap = 8;
    o.max_tokens = 512;
    o.use_history = 1;
    o.timeout_s = 120;
    o.system = "You are mu, a concise assistant.";

    for (int i = 1; i < argc; i++) {
        char *a = argv[i];
        const char *v = nullptr;
        if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
            print_help(stdout);
            return 0;
        } else if (strcmp(a, "-V") == 0 || strcmp(a, "--version") == 0) {
            printf("mu %s\n", MU_VERSION);
            return 0;
        } else if (strcmp(a, "-p") == 0 || strcmp(a, "--prompt") == 0) {
            o.prompt = arg_value(argc, argv, &i, a, nullptr);
        } else if ((v = eq_value(a, "--prompt")) != nullptr) {
            o.prompt = v;
        } else if (strcmp(a, "-m") == 0 || strcmp(a, "--model") == 0) {
            o.model = arg_value(argc, argv, &i, a, nullptr);
        } else if ((v = eq_value(a, "--model")) != nullptr) {
            o.model = v;
        } else if (strcmp(a, "-b") == 0 || strcmp(a, "--base-url") == 0) {
            o.base_url = arg_value(argc, argv, &i, a, nullptr);
        } else if ((v = eq_value(a, "--base-url")) != nullptr) {
            o.base_url = v;
        } else if (strcmp(a, "-k") == 0 || strcmp(a, "--api-key") == 0) {
            o.api_key = arg_value(argc, argv, &i, a, nullptr);
        } else if (strcmp(a, "--system") == 0) {
            o.system = arg_value(argc, argv, &i, a, nullptr);
        } else if (strcmp(a, "--ring") == 0) {
            o.ring_cap = atoi(arg_value(argc, argv, &i, a, nullptr));
            if (o.ring_cap < 0) o.ring_cap = 0;
        } else if (strcmp(a, "--max-tokens") == 0) {
            o.max_tokens = atoi(arg_value(argc, argv, &i, a, nullptr));
            if (o.max_tokens <= 0) o.max_tokens = 512;
        } else if (strcmp(a, "--history") == 0) {
            o.history_path = arg_value(argc, argv, &i, a, nullptr);
        } else if (strcmp(a, "--no-history") == 0) {
            o.use_history = 0;
        } else if (strcmp(a, "--mock") == 0) {
            o.mock = 1;
        } else if (strcmp(a, "--mock-reply") == 0) {
            o.mock_reply = arg_value(argc, argv, &i, a, nullptr);
        } else if (strcmp(a, "--timeout") == 0) {
            o.timeout_s = atoi(arg_value(argc, argv, &i, a, nullptr));
        } else if (strcmp(a, "--raw") == 0) {
            o.raw = 1;
        } else if (strcmp(a, "--quiet") == 0 || strcmp(a, "-q") == 0) {
            o.quiet = 1;
        } else {
            fprintf(stderr, "mu: unknown option '%s' (try --help)\n", a);
            return 2;
        }
    }

    if (!o.model) {
        const char *env = getenv("MU_MODEL");
        o.model = (env && env[0]) ? env : "gpt-4o-mini";
    }
    if (!o.base_url) {
        const char *env = getenv("MU_BASE_URL");
        o.base_url = (env && env[0]) ? env : "https://api.openai.com/v1";
    }
    if (!o.api_key) {
        const char *env = getenv("MU_API_KEY");
        if (!env || !env[0]) env = getenv("OPENAI_API_KEY");
        o.api_key = (env && env[0]) ? env : "";
    }

    char history_buf[1024];
    if (o.history_path) snprintf(history_buf, sizeof history_buf, "%s", o.history_path);
    else default_history_path(history_buf, sizeof history_buf);
    if (!o.use_history) history_buf[0] = 0;
    else ensure_parent_dir(history_buf);

    struct Ring ring;
    ring_init(&ring, o.ring_cap);
    if (o.use_history) history_load(history_buf, &ring);

    struct SseState st;
    sse_init(&st, stdout, o.raw);

    /* ---------------- one-shot mode ---------------- */
    if (o.prompt) {
        if (!o.mock && o.use_history) history_append(history_buf, "user", o.prompt);
        char errbuf[1400];
        errbuf[0] = 0;
        if (send_prompt(&o, &ring, o.prompt, &st, errbuf, sizeof errbuf) != 0) {
            fprintf(stderr, "mu: %s\n", errbuf);
            sse_free(&st);
            ring_drop(&ring);
            return 1;
        }
        fputc('\n', stdout);
        fflush(stdout);
        if (!o.mock && o.use_history) history_append(history_buf, "assistant", str_c(&st.reply));
        print_stats(&o, &st, 0);
        sse_free(&st);
        ring_drop(&ring);
        return 0;
    }

    /* ---------------- interactive mode ---------------- */
    int tty = is_tty_stdin();
    if (tty) {
        printf("mu %s · model=%s · base=%s%s\n", MU_VERSION, o.model, o.base_url, o.mock ? " · mock" : "");
        printf("type /help for commands, /exit to quit\n");
        fflush(stdout);
    }
    char *line = nullptr;
    size_t linecap = 0;
    ssize_t n;
    for (;;) {
        if (tty) {
            fprintf(stderr, "mu> ");
            fflush(stderr);
        }
        n = getline(&line, &linecap, stdin);
        if (n < 0) break;
        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
        if (n == 0) continue;
        if (line[0] == '/') {
            if (strcmp(line, "/exit") == 0 || strcmp(line, "/quit") == 0) break;
            handle_command(line, &o, &ring, history_buf, sizeof history_buf);
            continue;
        }
        if (!o.mock && o.use_history) history_append(history_buf, "user", line);
        char errbuf[1400];
        errbuf[0] = 0;
        if (send_prompt(&o, &ring, line, &st, errbuf, sizeof errbuf) != 0) {
            fprintf(stderr, "mu: %s\n", errbuf);
            continue;
        }
        fputc('\n', stdout);
        fflush(stdout);
        print_stats(&o, &st, 0);
        if (!o.mock && o.use_history) history_append(history_buf, "assistant", str_c(&st.reply));
        if (o.ring_cap > 0) {
            struct Str msg;
            str_init(&msg);
            str_adds(&msg, "{\"role\":\"user\",\"content\":\"");
            json_escape_n(&msg, line, strlen(line));
            str_adds(&msg, "\"}");
            ring_push(&ring, msg.data);
            str_clear(&msg);
            str_adds(&msg, "{\"role\":\"assistant\",\"content\":\"");
            json_escape_n(&msg, str_c(&st.reply), st.reply.len);
            str_adds(&msg, "\"}");
            ring_push(&ring, msg.data);
            str_free(&msg);
        }
    }
    free(line);
    sse_free(&st);
    ring_drop(&ring);
    return 0;
}
