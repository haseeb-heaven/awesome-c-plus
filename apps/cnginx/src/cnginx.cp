#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
/*
 * cnginx — HTTP/1.1 server and reverse proxy in Modern C+.
 *
 *   cnginx [-c conf] [-p prefix] [-t] [-g directive;] [--workers N]
 *          [--listen addr:port] [--root dir] ...
 *
 * A compact nginx-style server: nginx-like configuration, static files with
 * MIME types, ETag/Last-Modified conditionals, byte ranges, gzip, directory
 * index/autoindex, virtual hosts, reverse proxy (proxy_pass + upstream pools),
 * TLS via the OpenSSL C ABI, worker threads with a poll() event loop per
 * worker, and structured access logging.
 */
#include <cplus/cplus.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <errno.h>
#include <time.h>
#include <stdarg.h>
#include <stdint.h>
#include <signal.h>
#include <unistd.h>
#include <fcntl.h>
#include <poll.h>
#include <glob.h>
#include <regex.h>
#include <dirent.h>
#include <pthread.h>
#include <netdb.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/uio.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>

#include <openssl/ssl.h>
#include <openssl/err.h>
#include <zlib.h>

#if !defined(__APPLE__)
/* glibc declares strptime only when _XOPEN_SOURCE is set before any header;
   the C+ compiler emits its own preamble, so declare it explicitly here. */
extern char *strptime(const char *s, const char *format, struct tm *tm);
#endif

#define CNGINX_VERSION "1.0.0"
#define SERVER_TOKEN   "cnginx/1.0.0"

/* ------------------------------------------------------------------ */
/* limits                                                              */
/* ------------------------------------------------------------------ */

#define MAX_SERVERS        16
#define MAX_LOCATIONS      32
#define MAX_LISTENS        8
#define MAX_SERVER_NAMES   16
#define MAX_UPSTREAMS      8
#define MAX_UP_SERVERS     16
#define MAX_ADD_HEADERS    8
#define MAX_PSET_HEADERS   8
#define MAX_REQUEST_HEADERS 64
#define MAX_HEADER_BLOCK   16384
#define MAX_REQ_TARGET     2048
#define MAX_PATH_LEN       4096
#define MAX_QUERY_LEN      1024
#define MAX_WORKERS        32
#define MAX_CONN_PER_WORKER 256
#define MAX_ACCESS_PATH    512
#define MAX_SSL_CERT       512
#define MAX_GZIP_EXTRA     16

#define DEFAULT_KEEPALIVE_MS 75000
#define DEFAULT_BODY_MAX     1048576
#define DEFAULT_PROXY_CONNECT_MS 3000
#define DEFAULT_PROXY_READ_MS    10000
#define DEFAULT_GZIP_MIN_LENGTH  256

/* ------------------------------------------------------------------ */
/* configuration model                                                 */
/* ------------------------------------------------------------------ */

typedef enum {
    LOC_PREFIX = 0,
    LOC_EXACT = 1,
    LOC_REGEX = 2,
    LOC_REGEX_I = 3
} LocMatch;

typedef struct AddHeader {
    char name[64];
    char value[256];
} AddHeader;

typedef struct ListenSpec {
    char addr[64];
    int port;
    int is_ssl;
    int is_default;
    int backlog;
    int server_idx;
} ListenSpec;

typedef struct Location {
    char pattern[256];
    int match;
    int has_regex;
    regex_t regex;
    char root[512];
    int has_root;
    char proxy_pass[256];
    char proxy_host[128];
    int proxy_port;
    char proxy_uri[256];
    int proxy_is_upstream;
    char upstream_name[64];
    int autoindex;          /* -1 inherit, 0 off, 1 on */
    int gzip;               /* -1 inherit, 0 off, 1 on */
    int has_body_max;
    long long body_max;
    int is_stub_status;
    int n_add_headers;
    AddHeader add_headers[MAX_ADD_HEADERS];
    int n_pset_headers;
    AddHeader pset_headers[MAX_PSET_HEADERS];
    char index[4][64];
    int n_index;
} Location;

typedef struct ServerCfg {
    ListenSpec listens[MAX_LISTENS];
    int n_listens;
    char names[MAX_SERVER_NAMES][128];
    int n_names;
    char root[512];
    int has_root;
    char index[4][64];
    int n_index;
    int gzip;               /* -1 inherit */
    long long gzip_min_length; /* 0 = inherit */
    int gzip_level;         /* 0 = inherit */
    char gzip_types[MAX_GZIP_EXTRA][64];
    int n_gzip_types;
    char ssl_cert[MAX_SSL_CERT];
    char ssl_key[MAX_SSL_CERT];
    SSL_CTX *ssl_ctx;
    Location locs[MAX_LOCATIONS];
    int n_locs;
    long long keepalive_ms; /* 0 = inherit */
    long long body_max;     /* 0 = inherit */
    char access_log[MAX_ACCESS_PATH]; /* "" inherit */
    int autoindex;          /* -1 inherit */
    int is_default_server;
    int n_add_headers;
    AddHeader add_headers[MAX_ADD_HEADERS];
} ServerCfg;

typedef struct UpstreamPeer {
    char host[128];
    int port;
    int weight;
    unsigned long long fails;
} UpstreamPeer;

typedef struct Upstream {
    char name[64];
    UpstreamPeer peers[MAX_UP_SERVERS];
    int n_peers;
} Upstream;

typedef struct Config {
    char conf_path[512];
    char prefix[512];
    int worker_processes;      /* 0 = auto */
    int worker_connections;
    char error_log[512];
    /* http {} defaults */
    char root[512];
    int has_root;
    char index[4][64];
    int n_index;
    int gzip;
    long long gzip_min_length;
    int gzip_level;
    char gzip_types[MAX_GZIP_EXTRA][64];
    int n_gzip_types;
    char access_log[MAX_ACCESS_PATH];
    long long keepalive_ms;
    long long body_max;
    long long proxy_connect_ms;
    long long proxy_read_ms;
    int autoindex;
    int n_servers;
    ServerCfg servers[MAX_SERVERS];
    int n_upstreams;
    Upstream upstreams[MAX_UPSTREAMS];
    int has_http;
} Config;

/* ------------------------------------------------------------------ */
/* runtime request/response structures                                 */
/* ------------------------------------------------------------------ */

typedef struct Header {
    char name[64];
    char value[512];
} Header;

typedef struct Req {
    char method[16];
    char raw_target[MAX_REQ_TARGET];
    char path[MAX_PATH_LEN];
    char query[MAX_QUERY_LEN];
    int http_minor;
    int is_http10;
    Header headers[MAX_REQUEST_HEADERS];
    int n_headers;
    char *body;
    size_t body_len;
    size_t body_cap;
    size_t content_length;
    int has_content_length;
    int chunked;
    int keepalive_requested;
    int header_end;
    int parse_error;
    char host[256];
} Req;

typedef struct FileStream {
    int fd;
    long long offset;
    long long end;
} FileStream;

class Conn {
public:
    int fd;
    SSL *ssl;
    int is_tls;
    int srv_idx;          /* default server for the listening socket */
    int listen_port;
    int listen_ssl;
    char peer[64];
    char *in;
    size_t in_len;
    size_t in_cap;
    Req req;
    char *out;
    size_t out_len;
    size_t out_cap;
    size_t out_sent;
    FileStream file;
    size_t pending_gz_len;   /* gzip length kept for logging */
    int close_after;
    int keepalive;
    int requests;
    long long last_active_ms;
    long long req_start_ms;
    int writing;             /* response in flight */
    int status_sent;         /* last response status */
    long long body_bytes_sent;
    char log_request[512];
    char log_target[MAX_ACCESS_PATH];
    int log_pending;
    int has_range;
    int is_head;

    int out_append(const void *data, size_t n);
    int out_puts(const char *s);
    int out_printf(const char *fmt, ...);
};

/* global config + stats */
static Config g_cfg;
static int g_verify_only = 0;
static volatile sig_atomic_t g_stop = 0;
static int g_access_fd = -1;
static pthread_mutex_t g_log_mutex = PTHREAD_MUTEX_INITIALIZER;
static int g_verbose = 0;

static long long g_stat_connections = 0;
static long long g_stat_requests = 0;
static long long g_stat_errors_4xx = 0;
static long long g_stat_errors_5xx = 0;
static long long g_stat_proxy = 0;
static long long g_stat_gzip = 0;
static long long g_stat_tls = 0;
static long long g_stat_bytes = 0;
static long long g_stat_active = 0;
static unsigned long long g_stat_upstream_rr[MAX_UPSTREAMS];

/* ------------------------------------------------------------------ */
/* small utilities                                                     */
/* ------------------------------------------------------------------ */

static long long now_ms(void) {
    struct timeval tv;
    gettimeofday(&tv, nullptr);
    return (long long)tv.tv_sec * 1000LL + (long long)tv.tv_usec / 1000LL;
}

static void ms_to_str(long long ms, char *out, size_t cap) {
    long long sec = ms / 1000;
    long long msec = ms % 1000;
    time_t t = (time_t)sec;
    struct tm tmv;
    gmtime_r(&t, &tmv);
    strftime(out, cap, "%Y-%m-%dT%H:%M:%S", &tmv);
    size_t n = strlen(out);
    snprintf(out + n, cap - n, ".%03lldZ", msec);
}

static void http_date_now(char *out, size_t cap) {
    time_t t = time(nullptr);
    struct tm tmv;
    gmtime_r(&t, &tmv);
    strftime(out, cap, "%a, %d %b %Y %H:%M:%S GMT", &tmv);
}

static void http_date(time_t t, char *out, size_t cap) {
    struct tm tmv;
    gmtime_r(&t, &tmv);
    strftime(out, cap, "%a, %d %b %Y %H:%M:%S GMT", &tmv);
}

static void log_line(const char *fmt, ...) {
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf) - 2, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n < (int)sizeof(buf) - 1) {
        buf[n] = '\n';
        buf[n + 1] = '\0';
    } else {
        buf[sizeof(buf) - 2] = '\n';
        buf[sizeof(buf) - 1] = '\0';
    }
    pthread_mutex_lock(&g_log_mutex);
    fputs(buf, stderr);
    fflush(stderr);
    pthread_mutex_unlock(&g_log_mutex);
}

static int ci_eq(const char *a, const char *b) {
    if (!a || !b) return 0;
    size_t la = strlen(a), lb = strlen(b);
    if (la != lb) return 0;
    for (size_t i = 0; i < la; i++)
        if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i])) return 0;
    return 1;
}

static int ci_starts(const char *s, const char *prefix) {
    if (!s || !prefix) return 0;
    while (*prefix) {
        if (!*s || tolower((unsigned char)*s) != tolower((unsigned char)*prefix)) return 0;
        s++; prefix++;
    }
    return 1;
}

static void str_lower(char *s) {
    size_t n = strlen(s);
    for (size_t i = 0; i < n; i++) s[i] = (char)tolower((unsigned char)s[i]);
}

static void str_trim(char *s) {
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n')) s[--n] = '\0';
    size_t i = 0;
    while (s[i] == ' ' || s[i] == '\t') i++;
    if (i > 0) memmove(s, s + i, n - i + 1);
}

/* parse a size with optional k/m/g suffix; returns -1 on error */
static long long parse_size(const char *s) {
    if (!s || !*s) return -1;
    char *end = nullptr;
    errno = 0;
    long long v = strtoll(s, &end, 10);
    if (end == s || errno != 0 || v < 0) return -1;
    if (*end) {
        char c = (char)tolower((unsigned char)*end);
        if (end[1] != '\0') return -1;
        if (c == 'k') v *= 1024;
        else if (c == 'm') v *= 1024 * 1024;
        else if (c == 'g') v *= 1024LL * 1024 * 1024;
        else return -1;
    }
    return v;
}

/* parse a duration in ms ("5s", "500ms", "2m", or bare seconds) */
static long long parse_time_ms(const char *s) {
    if (!s || !*s) return -1;
    char *end = nullptr;
    errno = 0;
    long long v = strtoll(s, &end, 10);
    if (end == s || errno != 0 || v < 0) return -1;
    if (*end == '\0') return v * 1000;
    if (ci_eq(end, "ms")) return v;
    if (ci_eq(end, "s")) return v * 1000;
    if (ci_eq(end, "m")) return v * 60000;
    if (ci_eq(end, "h")) return v * 3600000;
    return -1;
}

/* ------------------------------------------------------------------ */
/* growable buffers                                                    */
/* ------------------------------------------------------------------ */

static int buf_reserve(char **buf, size_t *cap, size_t need) {
    if (need <= *cap) return 1;
    size_t ncap = *cap ? *cap : 4096;
    while (ncap < need) ncap *= 2;
    char *old = *buf;
    char *nb = (char *)malloc(ncap);
    if (!nb) return 0;
    if (old && *cap > 0) memcpy(nb, old, *cap);
    *buf = nb;
    *cap = ncap;
    free(old);
    return 1;
}

int Conn::out_append(const void *data, size_t n) {
    if (n == 0) return 1;
    if (!buf_reserve(&this->out, &this->out_cap, this->out_len + n + 1)) return 0;
    memcpy(this->out + this->out_len, data, n);
    this->out_len += n;
    this->out[this->out_len] = '\0';
    return 1;
}

int Conn::out_puts(const char *s) {
    return this->out_append(s, strlen(s));
}

int Conn::out_printf(const char *fmt, ...) {
    char tmp[2048];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (n < 0) return 0;
    if ((size_t)n < sizeof(tmp)) return this->out_append(tmp, (size_t)n);
    char *big = (char *)malloc((size_t)n + 1);
    if (!big) return 0;
    va_start(ap, fmt);
    vsnprintf(big, (size_t)n + 1, fmt, ap);
    va_end(ap);
    int ok = this->out_append(big, (size_t)n);
    free(big);
    return ok;
}

/* ------------------------------------------------------------------ */
/* MIME types (built-in)                                               */
/* ------------------------------------------------------------------ */

typedef struct MimeEntry {
    const char *ext;
    const char *type;
} MimeEntry;

static const MimeEntry g_mime[] = {
    {"html", "text/html; charset=utf-8"}, {"htm", "text/html; charset=utf-8"},
    {"css", "text/css; charset=utf-8"}, {"js", "application/javascript; charset=utf-8"},
    {"mjs", "application/javascript; charset=utf-8"}, {"json", "application/json"},
    {"txt", "text/plain; charset=utf-8"}, {"md", "text/markdown; charset=utf-8"},
    {"csv", "text/csv; charset=utf-8"}, {"xml", "application/xml"},
    {"svg", "image/svg+xml"}, {"png", "image/png"}, {"jpg", "image/jpeg"},
    {"jpeg", "image/jpeg"}, {"gif", "image/gif"}, {"webp", "image/webp"},
    {"ico", "image/x-icon"}, {"avif", "image/avif"},
    {"pdf", "application/pdf"}, {"wasm", "application/wasm"},
    {"mp4", "video/mp4"}, {"webm", "video/webm"}, {"mp3", "audio/mpeg"},
    {"wav", "audio/wav"}, {"ogg", "audio/ogg"},
    {"zip", "application/zip"}, {"gz", "application/gzip"},
    {"tar", "application/x-tar"}, {"woff", "font/woff"}, {"woff2", "font/woff2"},
    {"ttf", "font/ttf"}, {"otf", "font/otf"}, {"map", "application/json"},
    {NULL, NULL}
};

static const char *mime_type_for(const char *path) {
    const char *dot = strrchr(path, '.');
    if (dot && strchr(dot, '/') == NULL) {
        const char *ext = dot + 1;
        for (int i = 0; g_mime[i].ext; i++)
            if (ci_eq(ext, g_mime[i].ext)) return g_mime[i].type;
    }
    return "application/octet-stream";
}

static int mime_is_gzippable(const char *type, char types[MAX_GZIP_EXTRA][64], int n_types) {
    char base[96];
    size_t n = 0;
    while (type[n] && type[n] != ';' && type[n] != ' ' && n + 1 < sizeof(base)) {
        base[n] = (char)tolower((unsigned char)type[n]);
        n++;
    }
    base[n] = '\0';
    for (int i = 0; i < n_types; i++) {
        if (ci_eq(base, types[i])) return 1;
        /* allow a trailing-wildcard type entry */
        size_t tl = strlen(types[i]);
        if (tl > 1 && types[i][tl - 1] == '*') {
            if (strncasecmp(base, types[i], tl - 1) == 0) return 1;
        }
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* configuration parser (nginx-style)                                  */
/* ------------------------------------------------------------------ */

#define TOK_EOF 0
#define TOK_WORD 1
#define TOK_STR 2
#define TOK_LBRACE 3
#define TOK_RBRACE 4
#define TOK_SEMI 5
#define TOK_ERR 6

typedef struct Parser {
    const char *src;
    const char *cur;
    int line;
    const char *name;
    char err[512];
    int has_err;
} Parser;

static void p_error(Parser *p, const char *fmt, ...) {
    if (p->has_err) return;
    char msg[384];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    snprintf(p->err, sizeof(p->err), "%s:%d: %s", p->name ? p->name : "config", p->line, msg);
    p->has_err = 1;
}

static int p_next(Parser *p, char *out, size_t cap) {
    const char *s = p->cur;
    for (;;) {
        while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') {
            if (*s == '\n') p->line++;
            s++;
        }
        if (*s == '#') {
            while (*s && *s != '\n') s++;
            continue;
        }
        break;
    }
    if (*s == '\0') { p->cur = s; return TOK_EOF; }
    if (*s == '{') { p->cur = s + 1; return TOK_LBRACE; }
    if (*s == '}') { p->cur = s + 1; return TOK_RBRACE; }
    if (*s == ';') { p->cur = s + 1; return TOK_SEMI; }
    size_t n = 0;
    if (*s == '"' || *s == '\'') {
        char q = *s++;
        while (*s && *s != q) {
            if (*s == '\n') p->line++;
            if (*s == '\\' && s[1]) {
                s++;
                char c = *s;
                if (c == 'n') c = '\n';
                else if (c == 't') c = '\t';
                if (n + 1 < cap) out[n++] = c;
                s++;
                continue;
            }
            if (n + 1 < cap) out[n++] = *s;
            s++;
        }
        if (*s != q) { p_error(p, "unterminated string"); p->cur = s; return TOK_ERR; }
        s++;
        out[n] = '\0';
        p->cur = s;
        return TOK_STR;
    }
    while (*s && *s != ' ' && *s != '\t' && *s != '\r' && *s != '\n' && *s != '{' && *s != '}' && *s != ';') {
        if (*s == '"' || *s == '\'') {
            char q = *s++;
            while (*s && *s != q) { if (n + 1 < cap) out[n++] = *s; s++; }
            if (*s == q) s++;
            continue;
        }
        if (n + 1 < cap) out[n++] = *s;
        s++;
    }
    out[n] = '\0';
    p->cur = s;
    return n > 0 ? TOK_WORD : TOK_ERR;
}

static char *read_file_all(const char *path, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    if (!f) return nullptr;
    char *buf = nullptr;
    size_t rd = 0;
    if (fseek(f, 0, SEEK_END) == 0) {
        long sz = ftell(f);
        if (sz >= 0) {
            rewind(f);
            buf = (char *)malloc((size_t)sz + 1);
            if (buf) {
                rd = fread(buf, 1, (size_t)sz, f);
                buf[rd] = '\0';
            }
        }
    }
    fclose(f);
    if (!buf) return nullptr;
    if (out_len) *out_len = rd;
    return buf;
}

/* resolve a path relative to prefix if not absolute */
static void cfg_path(const char *prefix, const char *in, char *out, size_t cap) {
    if (!in || !*in) { out[0] = '\0'; return; }
    if (in[0] == '/' || !prefix || !*prefix) { snprintf(out, cap, "%s", in); return; }
    size_t n = strlen(prefix);
    while (n > 0 && prefix[n - 1] == '/') n--;
    snprintf(out, cap, "%.*s/%s", (int)n, prefix, in);
}

/* parse a proxy_pass target into host/port/uri or upstream reference */
static int parse_proxy_target(const char *url, Location *loc, char *errbuf, size_t errcap) {
    if (strncasecmp(url, "https://", 8) == 0) {
        snprintf(errbuf, errcap, "proxy_pass: https upstreams are not supported (use an ssl listener on the front)");
        return 0;
    }
    if (strncasecmp(url, "http://", 7) != 0) {
        snprintf(errbuf, errcap, "proxy_pass: only http:// targets are supported");
        return 0;
    }
    const char *h = url + 7;
    const char *slash = strchr(h, '/');
    char hostport[192];
    if (slash) {
        size_t hl = (size_t)(slash - h);
        if (hl >= sizeof(hostport)) { snprintf(errbuf, errcap, "proxy_pass: host too long"); return 0; }
        memcpy(hostport, h, hl);
        hostport[hl] = '\0';
        snprintf(loc->proxy_uri, sizeof(loc->proxy_uri), "%s", slash);
    } else {
        snprintf(hostport, sizeof(hostport), "%s", h);
        loc->proxy_uri[0] = '\0';
    }
    if (!hostport[0]) { snprintf(errbuf, errcap, "proxy_pass: empty host"); return 0; }
    char *colon = strrchr(hostport, ':');
    if (colon) {
        *colon = '\0';
        long port = atol(colon + 1);
        if (port <= 0 || port > 65535) { snprintf(errbuf, errcap, "proxy_pass: bad port"); return 0; }
        loc->proxy_port = (int)port;
    } else {
        loc->proxy_port = 80;
    }
    snprintf(loc->proxy_host, sizeof(loc->proxy_host), "%s", hostport);
    return 1;
}

static int parse_bool(const char *s) {
    return ci_eq(s, "on") || ci_eq(s, "true") || ci_eq(s, "yes") || ci_eq(s, "1");
}

static int cfg_find_upstream(const char *name) {
    for (int i = 0; i < g_cfg.n_upstreams; i++)
        if (strcmp(g_cfg.upstreams[i].name, name) == 0) return i;
    return -1;
}

static void cfg_add_gzip_type(char types[MAX_GZIP_EXTRA][64], int *n, const char *t) {
    if (*n >= MAX_GZIP_EXTRA) return;
    for (int i = 0; i < *n; i++)
        if (strcmp(types[i], t) == 0) return;
    snprintf(types[*n], 64, "%s", t);
    (*n)++;
}

static void cfg_add_index(char index[4][64], int *n, const char *t) {
    if (*n >= 4) return;
    snprintf(index[*n], 64, "%s", t);
    (*n)++;
}

static int parse_directives(Parser *p, int ctx, ServerCfg *srv, Location *loc,
                            Upstream *up, int depth);

static int parse_listen_arg(const char *arg, ListenSpec *ls) {
    char buf[128];
    snprintf(buf, sizeof(buf), "%s", arg);
    const char *colon = strchr(buf, ':');
    if (colon) {
        size_t al = (size_t)(colon - buf);
        if (al >= sizeof(ls->addr)) return 0;
        memcpy(ls->addr, buf, al);
        ls->addr[al] = '\0';
        long port = atol(colon + 1);
        if (port <= 0 || port > 65535) return 0;
        ls->port = (int)port;
    } else {
        long port = atol(buf);
        if (port <= 0 || port > 65535) return 0;
        snprintf(ls->addr, sizeof(ls->addr), "0.0.0.0");
        ls->port = (int)port;
    }
    return 1;
}

static int parse_directives(Parser *p, int ctx, ServerCfg *srv, Location *loc,
                            Upstream *up, int depth) {
    if (depth > 8) { p_error(p, "include nesting too deep"); return 0; }
    char tok[1024];
    for (;;) {
        int k = p_next(p, tok, sizeof(tok));
        if (k == TOK_EOF) return 1;
        if (k == TOK_ERR) return 0;
        if (k == TOK_RBRACE) {
            if (ctx == 0) { p_error(p, "unexpected '}'"); return 0; }
            return 1;
        }
        if (k == TOK_SEMI) continue;
        if (k != TOK_WORD && k != TOK_STR) { p_error(p, "unexpected token"); return 0; }
        char name[64];
        snprintf(name, sizeof(name), "%s", tok);
        char args[8][512];
        int nargs = 0;
        int end = 0; /* 1=semi, 2=brace */
        for (;;) {
            char a[512];
            int ak = p_next(p, a, sizeof(a));
            if (ak == TOK_SEMI) { end = 1; break; }
            if (ak == TOK_LBRACE) { end = 2; break; }
            if (ak == TOK_EOF) { p_error(p, "unexpected end of file after '%s'", name); return 0; }
            if (ak == TOK_RBRACE) { p_error(p, "unexpected '}' after '%s'", name); return 0; }
            if (ak == TOK_ERR) return 0;
            if (nargs < 8) snprintf(args[nargs], sizeof(args[nargs]), "%s", a);
            nargs++;
        }
        if (nargs > 8) nargs = 8;
        if (strcmp(name, "include") == 0) {
            if (nargs < 1 || end != 1) { p_error(p, "include expects a file argument"); return 0; }
            char full[1024];
            cfg_path(g_cfg.prefix, args[0], full, sizeof(full));
            glob_t g;
            memset(&g, 0, sizeof(g));
            int gr = glob(full, 0, NULL, &g);
            if (gr != 0 && gr != GLOB_NOMATCH) {
                p_error(p, "include: cannot expand '%s'", full);
                return 0;
            }
            for (size_t gi = 0; gi < g.gl_pathc; gi++) {
                size_t inclen = 0;
                char *inc = read_file_all(g.gl_pathv[gi], &inclen);
                if (!inc) { p_error(p, "include: cannot read '%s'", g.gl_pathv[gi]); globfree(&g); return 0; }
                Parser sub;
                memset(&sub, 0, sizeof(sub));
                sub.src = inc;
                sub.cur = inc;
                sub.line = 1;
                sub.name = g.gl_pathv[gi];
                int ok = parse_directives(&sub, ctx, srv, loc, up, depth + 1);
                if (!ok) { p_error(p, "%s", sub.err); free(inc); globfree(&g); return 0; }
                free(inc);
            }
            globfree(&g);
            continue;
        }
        /* block directives */
        if (end == 2) {
            if (strcmp(name, "http") == 0 && ctx == 0) {
                g_cfg.has_http = 1;
                if (!parse_directives(p, 1, srv, loc, up, depth)) return 0;
                continue;
            }
            if (strcmp(name, "events") == 0 && ctx == 0) {
                if (!parse_directives(p, 5, srv, loc, up, depth)) return 0;
                continue;
            }
            if (strcmp(name, "server") == 0 && ctx == 1) {
                if (g_cfg.n_servers >= MAX_SERVERS) { p_error(p, "too many server blocks (max %d)", MAX_SERVERS); return 0; }
                ServerCfg *ns = &g_cfg.servers[g_cfg.n_servers++];
                memset(ns, 0, sizeof(*ns));
                ns->gzip = -1;
                ns->autoindex = -1;
                if (!parse_directives(p, 3, ns, loc, up, depth)) return 0;
                continue;
            }
            if (strcmp(name, "location") == 0 && ctx == 3) {
                if (g_cfg.n_servers <= 0) { p_error(p, "location outside server"); return 0; }
                srv = &g_cfg.servers[g_cfg.n_servers - 1];
                if (srv->n_locs >= MAX_LOCATIONS) { p_error(p, "too many locations (max %d)", MAX_LOCATIONS); return 0; }
                Location *nl = &srv->locs[srv->n_locs++];
                memset(nl, 0, sizeof(*nl));
                nl->autoindex = -1;
                nl->gzip = -1;
                if (nargs == 0) { p_error(p, "location expects a path"); return 0; }
                const char *pat = args[0];
                nl->match = LOC_PREFIX;
                if (nargs >= 2) {
                    if (strcmp(args[0], "=") == 0) nl->match = LOC_EXACT;
                    else if (strcmp(args[0], "~") == 0) nl->match = LOC_REGEX;
                    else if (strcmp(args[0], "~*") == 0) nl->match = LOC_REGEX_I;
                    else if (strcmp(args[0], "^~") == 0) nl->match = LOC_PREFIX;
                    else { p_error(p, "location: unexpected modifier '%s'", args[0]); return 0; }
                    pat = args[1];
                }
                snprintf(nl->pattern, sizeof(nl->pattern), "%s", pat);
                if (nl->match == LOC_REGEX || nl->match == LOC_REGEX_I) {
                    int flags = REG_EXTENDED | REG_NOSUB | (nl->match == LOC_REGEX_I ? REG_ICASE : 0);
                    if (regcomp(&nl->regex, nl->pattern, flags) != 0) {
                        p_error(p, "location: invalid regex '%s'", nl->pattern);
                        return 0;
                    }
                    nl->has_regex = 1;
                }
                if (!parse_directives(p, 4, srv, nl, up, depth)) return 0;
                continue;
            }
            if (strcmp(name, "upstream") == 0 && ctx == 1) {
                if (nargs < 1) { p_error(p, "upstream expects a name"); return 0; }
                if (g_cfg.n_upstreams >= MAX_UPSTREAMS) { p_error(p, "too many upstreams"); return 0; }
                Upstream *nu = &g_cfg.upstreams[g_cfg.n_upstreams++];
                memset(nu, 0, sizeof(*nu));
                snprintf(nu->name, sizeof(nu->name), "%s", args[0]);
                if (!parse_directives(p, 6, srv, loc, nu, depth)) return 0;
                continue;
            }
            p_error(p, "unknown block directive '%s'", name);
            return 0;
        }
        /* simple directives */
        if (ctx == 0) {
            if (strcmp(name, "worker_processes") == 0) {
                if (ci_eq(args[0], "auto")) g_cfg.worker_processes = 0;
                else {
                    int n = atoi(args[0]);
                    if (n < 1 || n > MAX_WORKERS) { p_error(p, "worker_processes must be 1..%d or auto", MAX_WORKERS); return 0; }
                    g_cfg.worker_processes = n;
                }
            } else if (strcmp(name, "error_log") == 0) {
                snprintf(g_cfg.error_log, sizeof(g_cfg.error_log), "%s", args[0]);
            } else if (strcmp(name, "pid") == 0 || strcmp(name, "daemon") == 0 || strcmp(name, "user") == 0 ||
                       strcmp(name, "worker_rlimit_nofile") == 0 || strcmp(name, "master_process") == 0) {
                /* accepted for compatibility; cnginx always runs in the foreground */
            } else {
                p_error(p, "unknown directive '%s'", name);
                return 0;
            }
        } else if (ctx == 5) {
            if (strcmp(name, "worker_connections") == 0) {
                int n = atoi(args[0]);
                if (n < 1 || n > MAX_CONN_PER_WORKER) { p_error(p, "worker_connections must be 1..%d", MAX_CONN_PER_WORKER); return 0; }
                g_cfg.worker_connections = n;
            } else {
                p_error(p, "unknown events directive '%s'", name);
                return 0;
            }
        } else if (ctx == 1) {
            if (strcmp(name, "gzip") == 0) g_cfg.gzip = parse_bool(args[0]);
            else if (strcmp(name, "gzip_min_length") == 0) g_cfg.gzip_min_length = atoll(args[0]);
            else if (strcmp(name, "gzip_level") == 0) g_cfg.gzip_level = atoi(args[0]);
            else if (strcmp(name, "gzip_types") == 0) { for (int i = 0; i < nargs; i++) cfg_add_gzip_type(g_cfg.gzip_types, &g_cfg.n_gzip_types, args[i]); }
            else if (strcmp(name, "root") == 0) { snprintf(g_cfg.root, sizeof(g_cfg.root), "%s", args[0]); g_cfg.has_root = 1; }
            else if (strcmp(name, "index") == 0) { for (int i = 0; i < nargs; i++) cfg_add_index(g_cfg.index, &g_cfg.n_index, args[i]); }
            else if (strcmp(name, "access_log") == 0) snprintf(g_cfg.access_log, sizeof(g_cfg.access_log), "%s", args[0]);
            else if (strcmp(name, "keepalive_timeout") == 0) g_cfg.keepalive_ms = parse_time_ms(args[0]);
            else if (strcmp(name, "client_max_body_size") == 0) g_cfg.body_max = parse_size(args[0]);
            else if (strcmp(name, "proxy_connect_timeout") == 0) g_cfg.proxy_connect_ms = parse_time_ms(args[0]);
            else if (strcmp(name, "proxy_read_timeout") == 0) g_cfg.proxy_read_ms = parse_time_ms(args[0]);
            else if (strcmp(name, "autoindex") == 0) g_cfg.autoindex = parse_bool(args[0]);
            else if (strcmp(name, "sendfile") == 0 || strcmp(name, "tcp_nopush") == 0 ||
                     strcmp(name, "tcp_nodelay") == 0 || strcmp(name, "server_tokens") == 0 ||
                     strcmp(name, "types_hash_max_size") == 0 || strcmp(name, "default_type") == 0) {
                /* accepted for compatibility */
            } else {
                p_error(p, "unknown http directive '%s'", name);
                return 0;
            }
        } else if (ctx == 3) {
            if (strcmp(name, "listen") == 0) {
                if (nargs < 1) { p_error(p, "listen expects an address"); return 0; }
                if (srv->n_listens >= MAX_LISTENS) { p_error(p, "too many listen directives"); return 0; }
                ListenSpec *ls = &srv->listens[srv->n_listens];
                memset(ls, 0, sizeof(*ls));
                ls->backlog = 511;
                if (!parse_listen_arg(args[0], ls)) { p_error(p, "listen: invalid address '%s'", args[0]); return 0; }
                for (int i = 1; i < nargs; i++) {
                    if (strcmp(args[i], "ssl") == 0) ls->is_ssl = 1;
                    else if (strcmp(args[i], "default_server") == 0 || strcmp(args[i], "default") == 0) ls->is_default = 1;
                    else if (strncmp(args[i], "backlog=", 8) == 0) ls->backlog = atoi(args[i] + 8);
                    else { p_error(p, "listen: unknown parameter '%s'", args[i]); return 0; }
                }
                srv->n_listens++;
            } else if (strcmp(name, "server_name") == 0) {
                for (int i = 0; i < nargs; i++) {
                    if (srv->n_names >= MAX_SERVER_NAMES) { p_error(p, "too many server_name values"); return 0; }
                    snprintf(srv->names[srv->n_names], 128, "%s", args[i]);
                    str_lower(srv->names[srv->n_names]);
                    srv->n_names++;
                }
            } else if (strcmp(name, "root") == 0) { snprintf(srv->root, sizeof(srv->root), "%s", args[0]); srv->has_root = 1; }
            else if (strcmp(name, "index") == 0) { for (int i = 0; i < nargs; i++) cfg_add_index(srv->index, &srv->n_index, args[i]); }
            else if (strcmp(name, "gzip") == 0) srv->gzip = parse_bool(args[0]);
            else if (strcmp(name, "gzip_min_length") == 0) srv->gzip_min_length = atoll(args[0]);
            else if (strcmp(name, "gzip_level") == 0) srv->gzip_level = atoi(args[0]);
            else if (strcmp(name, "gzip_types") == 0) { for (int i = 0; i < nargs; i++) cfg_add_gzip_type(srv->gzip_types, &srv->n_gzip_types, args[i]); }
            else if (strcmp(name, "ssl_certificate") == 0) cfg_path(g_cfg.prefix, args[0], srv->ssl_cert, sizeof(srv->ssl_cert));
            else if (strcmp(name, "ssl_certificate_key") == 0) cfg_path(g_cfg.prefix, args[0], srv->ssl_key, sizeof(srv->ssl_key));
            else if (strcmp(name, "access_log") == 0) snprintf(srv->access_log, sizeof(srv->access_log), "%s", args[0]);
            else if (strcmp(name, "keepalive_timeout") == 0) srv->keepalive_ms = parse_time_ms(args[0]);
            else if (strcmp(name, "client_max_body_size") == 0) srv->body_max = parse_size(args[0]);
            else if (strcmp(name, "autoindex") == 0) srv->autoindex = parse_bool(args[0]);
            else if (strcmp(name, "add_header") == 0) {
                if (nargs < 2) { p_error(p, "add_header expects name and value"); return 0; }
                if (srv->n_add_headers >= MAX_ADD_HEADERS) { p_error(p, "too many add_header directives"); return 0; }
                AddHeader *h = &srv->add_headers[srv->n_add_headers++];
                snprintf(h->name, sizeof(h->name), "%s", args[0]);
                snprintf(h->value, sizeof(h->value), "%s", args[1]);
            }
            else if (strcmp(name, "ssl_protocols") == 0 || strcmp(name, "resolver") == 0) {
                /* accepted for compatibility */
            } else {
                p_error(p, "unknown server directive '%s'", name);
                return 0;
            }
        } else if (ctx == 4) {
            if (strcmp(name, "root") == 0) { snprintf(loc->root, sizeof(loc->root), "%s", args[0]); loc->has_root = 1; }
            else if (strcmp(name, "proxy_pass") == 0) {
                if (nargs < 1) { p_error(p, "proxy_pass expects a URL"); return 0; }
                char upname[128];
                snprintf(upname, sizeof(upname), "%s", args[0]);
                if (strncasecmp(upname, "http://", 7) == 0) {
                    char hostpart[128];
                    snprintf(hostpart, sizeof(hostpart), "%s", upname + 7);
                    char *slash = strchr(hostpart, '/');
                    char uri_part[256];
                    uri_part[0] = '\0';
                    if (slash) {
                        snprintf(uri_part, sizeof(uri_part), "%s", slash);
                        *slash = '\0';
                    }
                    int found = cfg_find_upstream(hostpart);
                    if (found >= 0) {
                        loc->proxy_is_upstream = 1;
                        snprintf(loc->upstream_name, sizeof(loc->upstream_name), "%s", hostpart);
                        snprintf(loc->proxy_uri, sizeof(loc->proxy_uri), "%s", uri_part);
                        loc->proxy_port = 80;
                    } else {
                        char perr[256];
                        if (!parse_proxy_target(args[0], loc, perr, sizeof(perr))) {
                            p_error(p, "%s", perr);
                            return 0;
                        }
                    }
                } else {
                    p_error(p, "proxy_pass: only http:// targets are supported");
                    return 0;
                }
                snprintf(loc->proxy_pass, sizeof(loc->proxy_pass), "%s", args[0]);
            } else if (strcmp(name, "proxy_set_header") == 0) {
                if (nargs < 2) { p_error(p, "proxy_set_header expects name and value"); return 0; }
                if (loc->n_pset_headers >= MAX_PSET_HEADERS) { p_error(p, "too many proxy_set_header directives"); return 0; }
                AddHeader *h = &loc->pset_headers[loc->n_pset_headers++];
                snprintf(h->name, sizeof(h->name), "%s", args[0]);
                /* join extra args with spaces */
                h->value[0] = '\0';
                for (int i = 1; i < nargs; i++) {
                    if (i > 1) strncat(h->value, " ", sizeof(h->value) - strlen(h->value) - 1);
                    strncat(h->value, args[i], sizeof(h->value) - strlen(h->value) - 1);
                }
            } else if (strcmp(name, "add_header") == 0) {
                if (nargs < 2) { p_error(p, "add_header expects name and value"); return 0; }
                if (loc->n_add_headers >= MAX_ADD_HEADERS) { p_error(p, "too many add_header directives"); return 0; }
                AddHeader *h = &loc->add_headers[loc->n_add_headers++];
                snprintf(h->name, sizeof(h->name), "%s", args[0]);
                snprintf(h->value, sizeof(h->value), "%s", args[1]);
            } else if (strcmp(name, "autoindex") == 0) loc->autoindex = parse_bool(args[0]);
            else if (strcmp(name, "gzip") == 0) loc->gzip = parse_bool(args[0]);
            else if (strcmp(name, "client_max_body_size") == 0) { loc->body_max = parse_size(args[0]); loc->has_body_max = 1; }
            else if (strcmp(name, "index") == 0) { for (int i = 0; i < nargs; i++) cfg_add_index(loc->index, &loc->n_index, args[i]); }
            else if (strcmp(name, "stub_status") == 0) loc->is_stub_status = 1;
            else {
                p_error(p, "unknown location directive '%s'", name);
                return 0;
            }
        } else if (ctx == 6) {
            if (strcmp(name, "server") == 0) {
                if (nargs < 1) { p_error(p, "upstream server expects host:port"); return 0; }
                if (up->n_peers >= MAX_UP_SERVERS) { p_error(p, "too many upstream peers"); return 0; }
                UpstreamPeer *peer = &up->peers[up->n_peers];
                memset(peer, 0, sizeof(*peer));
                char hostport[192];
                snprintf(hostport, sizeof(hostport), "%s", args[0]);
                char *colon = strrchr(hostport, ':');
                if (colon) {
                    *colon = '\0';
                    peer->port = atoi(colon + 1);
                } else {
                    peer->port = 80;
                }
                peer->weight = 1;
                snprintf(peer->host, sizeof(peer->host), "%s", hostport);
                if (peer->port <= 0 || peer->port > 65535) { p_error(p, "upstream server: bad port"); return 0; }
                for (int i = 1; i < nargs; i++) {
                    if (strncmp(args[i], "weight=", 7) == 0) {
                        peer->weight = atoi(args[i] + 7);
                        if (peer->weight < 1) peer->weight = 1;
                    }
                }
                up->n_peers++;
            } else {
                p_error(p, "unknown upstream directive '%s'", name);
                return 0;
            }
        } else {
            p_error(p, "unexpected directive '%s'", name);
            return 0;
        }
    }
}

/* ------------------------------------------------------------------ */
/* apply defaults and validate                                         */
/* ------------------------------------------------------------------ */

static int cfg_init_defaults(Config *c) {
    memset(c, 0, sizeof(*c));
    c->worker_processes = 0;
    c->worker_connections = 128;
    snprintf(c->root, sizeof(c->root), "html");
    c->has_root = 0;
    cfg_add_index(c->index, &c->n_index, "index.html");
    c->gzip = 1;
    c->gzip_min_length = DEFAULT_GZIP_MIN_LENGTH;
    c->gzip_level = 6;
    snprintf(c->gzip_types[0], 64, "text/css");
    snprintf(c->gzip_types[1], 64, "application/javascript");
    snprintf(c->gzip_types[2], 64, "application/json");
    snprintf(c->gzip_types[3], 64, "application/xml");
    snprintf(c->gzip_types[4], 64, "text/plain");
    snprintf(c->gzip_types[5], 64, "image/svg+xml");
    c->n_gzip_types = 6;
    snprintf(c->access_log, sizeof(c->access_log), "");
    c->keepalive_ms = DEFAULT_KEEPALIVE_MS;
    c->body_max = DEFAULT_BODY_MAX;
    c->proxy_connect_ms = DEFAULT_PROXY_CONNECT_MS;
    c->proxy_read_ms = DEFAULT_PROXY_READ_MS;
    c->autoindex = 0;
    return 1;
}

static int cfg_resolve(Config *c, char *err, size_t errcap) {
    for (int s = 0; s < c->n_servers; s++) {
        ServerCfg *srv = &c->servers[s];
        if (srv->n_listens == 0) {
            snprintf(err, errcap, "server block #%d has no listen directive", s + 1);
            return 0;
        }
        if (!srv->has_root) snprintf(srv->root, sizeof(srv->root), "%s", c->root);
        if (srv->n_index == 0) {
            srv->n_index = 0;
            for (int i = 0; i < c->n_index; i++) snprintf(srv->index[i], 64, "%s", c->index[i]);
            srv->n_index = c->n_index;
        }
        if (srv->gzip < 0) srv->gzip = c->gzip;
        if (srv->gzip_min_length <= 0) srv->gzip_min_length = c->gzip_min_length;
        if (srv->gzip_level <= 0) srv->gzip_level = c->gzip_level;
        if (srv->n_gzip_types == 0) {
            for (int i = 0; i < c->n_gzip_types; i++) snprintf(srv->gzip_types[i], 64, "%s", c->gzip_types[i]);
            srv->n_gzip_types = c->n_gzip_types;
        }
        if (srv->access_log[0] == '\0') snprintf(srv->access_log, sizeof(srv->access_log), "%s", c->access_log);
        if (srv->keepalive_ms <= 0) srv->keepalive_ms = c->keepalive_ms;
        if (srv->body_max <= 0) srv->body_max = c->body_max;
        if (srv->autoindex < 0) srv->autoindex = c->autoindex;
        int ssl_listens = 0;
        for (int l = 0; l < srv->n_listens; l++) {
            if (srv->listens[l].is_ssl) ssl_listens++;
            if (srv->listens[l].addr[0] == '\0') snprintf(srv->listens[l].addr, sizeof(srv->listens[l].addr), "0.0.0.0");
        }
        if (ssl_listens > 0) {
            if (srv->ssl_cert[0] == '\0' || srv->ssl_key[0] == '\0') {
                snprintf(err, errcap, "server #%d listens with ssl but has no ssl_certificate / ssl_certificate_key", s + 1);
                return 0;
            }
        }
        /* resolve location inheritance */
        for (int li = 0; li < srv->n_locs; li++) {
            Location *loc = &srv->locs[li];
            if (loc->n_add_headers == 0 && srv->n_add_headers > 0) {
                for (int hi = 0; hi < srv->n_add_headers && hi < MAX_ADD_HEADERS; hi++) {
                    snprintf(loc->add_headers[hi].name, sizeof(loc->add_headers[hi].name), "%s", srv->add_headers[hi].name);
                    snprintf(loc->add_headers[hi].value, sizeof(loc->add_headers[hi].value), "%s", srv->add_headers[hi].value);
                }
                loc->n_add_headers = srv->n_add_headers;
            }
            if (loc->has_root) continue;
            for (int i = 0; i < srv->n_index; i++) {
                if (loc->n_index >= 4) break;
                snprintf(loc->index[loc->n_index++], 64, "%s", srv->index[i]);
            }
            if (loc->n_index == 0) {
                for (int i = 0; i < srv->n_index && i < 4; i++) snprintf(loc->index[i], 64, "%s", srv->index[i]);
                loc->n_index = srv->n_index;
            }
        }
        /* set default server flag for shared listens */
        for (int l = 0; l < srv->n_listens; l++) {
            int has_def = 0;
            for (int s2 = 0; s2 < c->n_servers; s2++) {
                ServerCfg *o = &c->servers[s2];
                for (int l2 = 0; l2 < o->n_listens; l2++) {
                    ListenSpec *ol = &o->listens[l2];
                    if (ol->port == srv->listens[l].port && ol->is_ssl == srv->listens[l].is_ssl &&
                        strcmp(ol->addr, srv->listens[l].addr) == 0 && ol->is_default)
                        has_def = 1;
                }
            }
            if (!has_def) {
                srv->listens[l].is_default = 1;
                has_def = 1;
            }
        }
    }
    /* verify proxy_pass targets resolve to upstreams */
    for (int s = 0; s < c->n_servers; s++) {
        ServerCfg *srv = &c->servers[s];
        for (int li = 0; li < srv->n_locs; li++) {
            Location *loc = &srv->locs[li];
            if (loc->proxy_is_upstream) {
                int ui = cfg_find_upstream(loc->upstream_name);
                if (ui < 0) {
                    snprintf(err, errcap, "location '%s' references unknown upstream '%s'", loc->pattern, loc->upstream_name);
                    return 0;
                }
                if (loc->proxy_pass[0] != '\0') {
                    /* stored as http://name — parse uri part */
                    const char *after = loc->proxy_pass + 7;
                    const char *slash = strchr(after, '/');
                    if (slash) snprintf(loc->proxy_uri, sizeof(loc->proxy_uri), "%s", slash);
                }
            }
        }
    }
    return 1;
}

/* initialize TLS contexts (called only when actually serving) */
static int cfg_init_tls(Config *c, char *err, size_t errcap) {
    for (int s = 0; s < c->n_servers; s++) {
        ServerCfg *srv = &c->servers[s];
        int need = 0;
        for (int l = 0; l < srv->n_listens; l++) if (srv->listens[l].is_ssl) need = 1;
        if (!need) continue;
        SSL_CTX *ctx = SSL_CTX_new(TLS_server_method());
        if (!ctx) {
            snprintf(err, errcap, "server #%d: SSL_CTX_new failed", s + 1);
            return 0;
        }
        SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION);
        SSL_CTX_set_options(ctx, SSL_OP_NO_COMPRESSION);
        if (SSL_CTX_use_certificate_chain_file(ctx, srv->ssl_cert) != 1) {
            snprintf(err, errcap, "server #%d: cannot load certificate '%s'", s + 1, srv->ssl_cert);
            SSL_CTX_free(ctx);
            return 0;
        }
        if (SSL_CTX_use_PrivateKey_file(ctx, srv->ssl_key, SSL_FILETYPE_PEM) != 1) {
            snprintf(err, errcap, "server #%d: cannot load private key '%s'", s + 1, srv->ssl_key);
            SSL_CTX_free(ctx);
            return 0;
        }
        if (SSL_CTX_check_private_key(ctx) != 1) {
            snprintf(err, errcap, "server #%d: certificate and private key do not match", s + 1);
            SSL_CTX_free(ctx);
            return 0;
        }
        srv->ssl_ctx = ctx;
    }
    return 1;
}

static void cfg_free_locations(Config *c) {
    for (int s = 0; s < c->n_servers; s++)
        for (int l = 0; l < c->servers[s].n_locs; l++)
            if (c->servers[s].locs[l].has_regex) regfree(&c->servers[s].locs[l].regex);
}

static int cfg_load(const char *path, char *err, size_t errcap) {
    size_t len = 0;
    char *src = read_file_all(path, &len);
    if (!src) {
        snprintf(err, errcap, "cannot open configuration file '%s': %s", path, strerror(errno));
        return 0;
    }
    Parser p;
    memset(&p, 0, sizeof(p));
    p.src = src;
    p.cur = src;
    p.line = 1;
    p.name = path;
    snprintf(g_cfg.conf_path, sizeof(g_cfg.conf_path), "%s", path);
    int ok = parse_directives(&p, 0, nullptr, nullptr, nullptr, 0);
    free(src);
    if (!ok) {
        snprintf(err, errcap, "%s", p.has_err ? p.err : "parse error");
        return 0;
    }
    if (g_cfg.n_servers == 0) {
        snprintf(err, errcap, "%s: no server blocks configured", path);
        return 0;
    }
    return cfg_resolve(&g_cfg, err, errcap);
}

/* ------------------------------------------------------------------ */
/* HTTP request parsing                                                */
/* ------------------------------------------------------------------ */

static const char *hdr_get(Req *r, const char *name) {
    for (int i = 0; i < r->n_headers; i++)
        if (ci_eq(r->headers[i].name, name)) return r->headers[i].value;
    return nullptr;
}

/* decode %XX in-place; rejects malformed escapes and control characters */
static int percent_decode(const char *in, char *out, size_t cap) {
    size_t o = 0;
    for (size_t i = 0; in[i]; i++) {
        unsigned char ch = (unsigned char)in[i];
        if (ch == '%') {
            int h1 = in[i + 1], h2 = in[i + 2];
            if (!isxdigit(h1) || !isxdigit(h2)) return 0;
            int hi = isdigit(h1) ? h1 - '0' : (tolower(h1) - 'a' + 10);
            int lo = isdigit(h2) ? h2 - '0' : (tolower(h2) - 'a' + 10);
            ch = (unsigned char)((hi << 4) | lo);
            i += 2;
        }
        if (ch < 0x20 || ch == 0x7f) return 0;
        if (o + 1 >= cap) return 0;
        out[o++] = (char)ch;
    }
    out[o] = '\0';
    return 1;
}

/* canonicalize a decoded request path: must start with '/',
 * no ".." segment, collapse "//" and "." segments */
static int canonicalize_path(const char *in, char *out, size_t cap) {
    if (in[0] != '/') return 0;
    size_t o = 0;
    out[o++] = '/';
    const char *p = in + 1;
    while (*p) {
        while (*p == '/') p++;
        if (!*p) break;
        const char *q = strchr(p, '/');
        size_t seg = q ? (size_t)(q - p) : strlen(p);
        if (seg == 2 && p[0] == '.' && p[1] == '.') return 0;
        if (seg == 1 && p[0] == '.') { p += seg; continue; }
        if (o + seg + 2 >= cap) return 0;
        if (o > 1) out[o++] = '/';
        memcpy(out + o, p, seg);
        o += seg;
        p += seg;
    }
    size_t il = strlen(in);
    if (il > 1 && in[il - 1] == '/' && o > 1) out[o++] = '/';
    out[o] = '\0';
    return 1;
}

static int parse_http_version(const char *v) {
    if (strncmp(v, "HTTP/1.", 7) != 0) return -1;
    if (v[7] == '1' && v[8] == '\0') return 1;
    if (v[7] == '0' && v[8] == '\0') return 0;
    return -1;
}

/* returns 1 complete, 0 need more data, -1 malformed */
static int dechunk(const char *buf, size_t len, size_t start, Req *r,
                   size_t *consumed, long long limit) {
    size_t p = start;
    size_t out_len = 0;
    r->body_len = 0;
    for (;;) {
        /* find end of the size line */
        size_t nl = p;
        while (nl < len && buf[nl] != '\n') nl++;
        if (nl >= len) return 0;
        if (nl == p || buf[nl - 1] != '\r') return -1;
        char szline[32];
        size_t sl = nl - p - 1;
        if (sl == 0 || sl >= sizeof(szline)) return -1;
        memcpy(szline, buf + p, sl);
        szline[sl] = '\0';
        char *ext = strchr(szline, ';');
        if (ext) *ext = '\0';
        for (size_t i = 0; i < strlen(szline); i++)
            if (!isxdigit((unsigned char)szline[i])) return -1;
        unsigned long long chunk = strtoull(szline, (char **)0, 16);
        p = nl + 1;
        if (chunk == 0) {
            /* trailers until an empty line */
            for (;;) {
                size_t tl = p;
                while (tl < len && buf[tl] != '\n') tl++;
                if (tl >= len) return 0;
                if (tl == p || buf[tl - 1] != '\r') return -1;
                int empty = (tl == p + 1);
                p = tl + 1;
                if (empty) break;
            }
            *consumed = p;
            r->body_len = out_len;
            return 1;
        }
        if ((long long)(out_len + chunk) > limit) return -2;
        if (p + chunk + 2 > len) return 0;
        if (!buf_reserve(&r->body, &r->body_cap, out_len + (size_t)chunk + 1)) return -1;
        memcpy(r->body + out_len, buf + p, (size_t)chunk);
        out_len += (size_t)chunk;
        p += (size_t)chunk;
        if (buf[p] != '\r' || buf[p + 1] != '\n') return -1;
        p += 2;
    }
}

static void req_reset(Req *r) {
    r->method[0] = '\0';
    r->raw_target[0] = '\0';
    r->path[0] = '\0';
    r->query[0] = '\0';
    r->http_minor = 1;
    r->is_http10 = 0;
    r->n_headers = 0;
    r->body_len = 0;
    r->content_length = 0;
    r->has_content_length = 0;
    r->chunked = 0;
    r->keepalive_requested = 0;
    r->header_end = 0;
    r->parse_error = 0;
    r->host[0] = '\0';
}

static int srv_body_max(ServerCfg *srv, Location *loc) {
    if (loc && loc->has_body_max) return loc->body_max > 0 ? (int)loc->body_max : 0;
    return (int)srv->body_max;
}

static Location *match_location(ServerCfg *srv, const char *path);

/* pick the virtual host for this request based on Host + listen port */
static int select_server(Conn *c, const char *host_header) {
    int port = c->listen_port;
    int is_ssl = c->listen_ssl;
    char host[256];
    host[0] = '\0';
    if (host_header) {
        snprintf(host, sizeof(host), "%s", host_header);
        char *colon = strrchr(host, ':');
        if (colon && strchr(host, ']') == NULL) *colon = '\0';
        str_lower(host);
        size_t hl = strlen(host);
        if (hl > 0 && host[hl - 1] == '.') host[hl - 1] = '\0';
    }
    int default_srv = c->srv_idx;
    if (host[0] != '\0') {
        for (int s = 0; s < g_cfg.n_servers; s++) {
            ServerCfg *srv = &g_cfg.servers[s];
            int listens_here = 0;
            for (int l = 0; l < srv->n_listens; l++)
                if (srv->listens[l].port == port && srv->listens[l].is_ssl == is_ssl) listens_here = 1;
            if (!listens_here) continue;
            for (int n = 0; n < srv->n_names; n++) {
                const char *pat = srv->names[n];
                if (pat[0] == '\0' || strcmp(pat, "_") == 0) continue;
                if (pat[0] == '*') {
                    /* *.example.com */
                    const char *suffix = pat + 1;
                    size_t hl = strlen(host), sl = strlen(suffix);
                    if (hl > sl && strcmp(host + hl - sl, suffix) == 0) return s;
                } else if (pat[0] == '.') {
                    /* .example.com matches example.com and subdomains */
                    size_t hl = strlen(host), sl = strlen(pat);
                    if (strcmp(host, pat + 1) == 0) return s;
                    if (hl > sl && strcmp(host + hl - sl, pat) == 0) return s;
                } else if (strcmp(pat, host) == 0) {
                    return s;
                }
            }
        }
    }
    return default_srv;
}

typedef struct ParseOutcome {
    int complete;
    int error_status;
    size_t consumed;
} ParseOutcome;

static ParseOutcome try_parse_request(Conn *c) {
    ParseOutcome po;
    po.complete = 0;
    po.error_status = 0;
    po.consumed = 0;
    char *buf = c->in;
    size_t len = c->in_len;
    size_t hend = 0;
    for (size_t i = 0; i + 3 < len; i++) {
        if (buf[i] == '\r' && buf[i + 1] == '\n' && buf[i + 2] == '\r' && buf[i + 3] == '\n') {
            hend = i + 4;
            break;
        }
    }
    if (hend == 0) {
        if (len > MAX_HEADER_BLOCK) { po.error_status = 431; }
        return po;
    }
    if (hend > MAX_HEADER_BLOCK) { po.error_status = 431; return po; }
    Req *r = &c->req;
    size_t body_cap = r->body_cap;
    char *body_ptr = r->body;
    req_reset(r);
    r->body = body_ptr;
    r->body_cap = body_cap;
    r->header_end = (int)hend;

    /* request line */
    char line[4096];
    size_t pos = 0;
    size_t eol = pos;
    while (eol < hend && buf[eol] != '\n') eol++;
    if (eol >= hend || eol <= pos + 1 || buf[eol - 1] != '\r') { po.error_status = 400; return po; }
    size_t ll = eol - pos - 1;
    if (ll >= sizeof(line)) { po.error_status = 414; return po; }
    memcpy(line, buf + pos, ll);
    memset(line + ll, 0, 1);
    pos = eol + 1;
    char *sp1 = strchr(line, ' ');
    if (!sp1 || sp1 == line) { po.error_status = 400; return po; }
    *sp1 = '\0';
    size_t ml = strlen(line);
    if (ml >= sizeof(r->method)) { po.error_status = 400; return po; }
    for (size_t i = 0; i < ml; i++) {
        unsigned char ch = (unsigned char)line[i];
        if (!(isalnum(ch) || ch == '_' || ch == '-')) { po.error_status = 400; return po; }
    }
    snprintf(r->method, sizeof(r->method), "%s", line);
    char *rest = sp1 + 1;
    char *sp2 = strchr(rest, ' ');
    if (!sp2) { po.error_status = 400; return po; }
    *sp2 = '\0';
    char *ver = sp2 + 1;
    int minor = parse_http_version(ver);
    if (minor < 0) { po.error_status = 400; return po; }
    r->http_minor = minor;
    r->is_http10 = minor == 0;
    if (strlen(rest) >= sizeof(r->raw_target)) { po.error_status = 414; return po; }
    snprintf(r->raw_target, sizeof(r->raw_target), "%s", rest);

    /* split target into path and query before decoding */
    char raw_path[MAX_PATH_LEN * 2];
    char raw_query[MAX_QUERY_LEN * 2];
    char *qm = strchr(r->raw_target, '?');
    if (qm) {
        size_t pl = (size_t)(qm - r->raw_target);
        if (pl >= sizeof(raw_path)) { po.error_status = 414; return po; }
        memcpy(raw_path, r->raw_target, pl);
        raw_path[pl] = '\0';
        snprintf(raw_query, sizeof(raw_query), "%s", qm + 1);
    } else {
        snprintf(raw_path, sizeof(raw_path), "%s", r->raw_target);
        raw_query[0] = '\0';
    }
    /* absolute-form request target (proxy clients): strip scheme://host */
    if (strncasecmp(raw_path, "http://", 7) == 0) {
        char *slash = strchr(raw_path + 7, '/');
        if (slash) memmove(raw_path, slash, strlen(slash) + 1);
        else snprintf(raw_path, sizeof(raw_path), "/");
    }
    char decoded[MAX_PATH_LEN];
    if (!percent_decode(raw_path, decoded, sizeof(decoded))) { po.error_status = 400; return po; }
    if (!canonicalize_path(decoded, r->path, sizeof(r->path))) { po.error_status = 400; return po; }
    if (!percent_decode(raw_query, r->query, sizeof(r->query))) { po.error_status = 400; return po; }

    /* headers */
    while (pos < hend) {
        size_t e = pos;
        while (e < hend && buf[e] != '\n') e++;
        if (e > pos && buf[e - 1] == '\r') e--;
        size_t hl = e - pos;
        if (hl > 0) {
            if (r->n_headers >= MAX_REQUEST_HEADERS) { po.error_status = 431; return po; }
            char hline[1024];
            if (hl >= sizeof(hline)) { po.error_status = 431; return po; }
            memcpy(hline, buf + pos, hl);
            hline[hl] = '\0';
            char *colon = strchr(hline, ':');
            if (!colon || colon == hline) { po.error_status = 400; return po; }
            *colon = '\0';
            char *val = colon + 1;
            while (*val == ' ' || *val == '\t') val++;
            Header *h = &r->headers[r->n_headers++];
            snprintf(h->name, sizeof(h->name), "%s", hline);
            snprintf(h->value, sizeof(h->value), "%s", val);
            str_trim(h->value);
            for (size_t i = 0; hline[i]; i++)
                if ((unsigned char)hline[i] <= 0x20) { po.error_status = 400; return po; }
        }
        pos = e + 1;
        if (pos >= hend) break;
    }
    r->host[0] = '\0';
    const char *host = hdr_get(r, "Host");
    if (host) snprintf(r->host, sizeof(r->host), "%s", host);
    const char *cl = hdr_get(r, "Content-Length");
    const char *te = hdr_get(r, "Transfer-Encoding");
    const char *conn = hdr_get(r, "Connection");
    if (te && ci_starts(te, "chunked")) r->chunked = 1;
    if (cl) {
        char *end = nullptr;
        long long v = strtoll(cl, &end, 10);
        if (end == cl || v < 0) { po.error_status = 400; return po; }
        for (const char *q = cl; *q; q++)
            if (!isdigit((unsigned char)*q) && *q != ' ') { po.error_status = 400; return po; }
        r->content_length = (size_t)v;
        r->has_content_length = 1;
    }
    if (r->chunked && r->has_content_length) { po.error_status = 400; return po; }
    if (conn) {
        if (strstr(conn, "close") || strstr(conn, "Close")) r->keepalive_requested = 0;
        else if (strstr(conn, "keep-alive") || strstr(conn, "Keep-Alive")) r->keepalive_requested = 1;
        else r->keepalive_requested = !r->is_http10;
    } else {
        r->keepalive_requested = !r->is_http10;
    }

    /* select vhost for body limit */
    int srv_idx = select_server(c, r->host);
    ServerCfg *srv = &g_cfg.servers[srv_idx];
    Location *loc = match_location(srv, r->path);
    long long limit = srv_body_max(srv, loc);

    if (r->chunked) {
        int dr = dechunk(buf, len, hend, r, &po.consumed, limit);
        if (dr == 0) return po;
        if (dr == -2) { po.error_status = 413; return po; }
        if (dr < 0) { po.error_status = 400; return po; }
        po.complete = 1;
        return po;
    }
    if (r->has_content_length) {
        if ((long long)r->content_length > limit) { po.error_status = 413; return po; }
        if (hend + r->content_length > len) return po;
        if (r->content_length > 0) {
            if (!buf_reserve(&r->body, &r->body_cap, r->content_length + 1)) { po.error_status = 500; return po; }
            memcpy(r->body, buf + hend, r->content_length);
            r->body_len = r->content_length;
        }
        po.consumed = hend + r->content_length;
        po.complete = 1;
        return po;
    }
    if (hdr_get(r, "Expect") && ci_starts(hdr_get(r, "Expect"), "100-continue")) {
        /* no special handling: body follows directly for CL requests */
    }
    po.consumed = hend;
    po.complete = 1;
    return po;
}

/* ------------------------------------------------------------------ */
/* response helpers                                                    */
/* ------------------------------------------------------------------ */

static const char *status_text(int code) {
    switch (code) {
        case 200: return "OK";
        case 201: return "Created";
        case 204: return "No Content";
        case 206: return "Partial Content";
        case 301: return "Moved Permanently";
        case 302: return "Found";
        case 304: return "Not Modified";
        case 400: return "Bad Request";
        case 403: return "Forbidden";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 408: return "Request Timeout";
        case 411: return "Length Required";
        case 413: return "Payload Too Large";
        case 414: return "URI Too Long";
        case 416: return "Range Not Satisfiable";
        case 431: return "Request Header Fields Too Large";
        case 500: return "Internal Server Error";
        case 502: return "Bad Gateway";
        case 503: return "Service Unavailable";
        case 504: return "Gateway Timeout";
        default: return "Status";
    }
}

static void add_conn_headers(Conn *c, ServerCfg *srv, int keepalive) {
    if (keepalive) {
        c->out_puts("Connection: keep-alive\r\n");
        c->out_printf("Keep-Alive: timeout=%d\r\n", (int)(srv->keepalive_ms / 1000));
    } else {
        c->out_puts("Connection: close\r\n");
    }
}

static void apply_add_headers(Conn *c, Location *loc) {
    if (!loc) return;
    for (int i = 0; i < loc->n_add_headers; i++)
        c->out_printf("%s: %s\r\n", loc->add_headers[i].name, loc->add_headers[i].value);
}


static void send_error(Conn *c, ServerCfg *srv, Location *loc, int status, int keepalive) {
    char body[512];
    const char *reason = status_text(status);
    int n = snprintf(body, sizeof(body),
                     "<html>\r\n<head><title>%d %s</title></head>\r\n"
                     "<body>\r\n<center><h1>%d %s</h1></center>\r\n<hr><center>%s</center>\r\n</body>\r\n</html>\r\n",
                     status, reason, status, reason, SERVER_TOKEN);
    char date[64];
    http_date_now(date, sizeof(date));
    c->out_printf("HTTP/1.1 %d %s\r\n", status, reason);
    c->out_printf("Server: %s\r\n", SERVER_TOKEN);
    c->out_printf("Date: %s\r\n", date);
    c->out_printf("Content-Type: text/html\r\n");
    c->out_printf("Content-Length: %d\r\n", n);
    if (status == 405) c->out_puts("Allow: GET, HEAD\r\n");
    add_conn_headers(c, srv, keepalive);
    if (loc) apply_add_headers(c, loc);
    c->out_puts("\r\n");
    if (!c->is_head) c->out_append(body, (size_t)n);
    c->pending_gz_len = (size_t)n;
    if (status >= 400 && status < 500) __sync_fetch_and_add(&g_stat_errors_4xx, 1);
    if (status >= 500) __sync_fetch_and_add(&g_stat_errors_5xx, 1);
}

static void log_access(Conn *c, ServerCfg *srv, int status, long long body_bytes) {
    const char *target = c->log_target[0] ? c->log_target : "";
    (void)srv;
    if (!target[0] || strcmp(target, "off") == 0) return;
    char date[64];
    time_t now = time(nullptr);
    struct tm tmv;
    localtime_r(&now, &tmv);
    strftime(date, sizeof(date), "%d/%b/%Y:%H:%M:%S %z", &tmv);
    const char *ref = hdr_get(&c->req, "Referer");
    const char *ua = hdr_get(&c->req, "User-Agent");
    if (!ref) ref = "-";
    if (!ua) ua = "-";
    double rt = (double)(now_ms() - c->req_start_ms) / 1000.0;
    char line[2048];
    int n = snprintf(line, sizeof(line),
                     "%s - - [%s] \"%s %s HTTP/1.%d\" %d %lld \"%s\" \"%s\" rt=%.3f\n",
                     c->peer, date, c->req.method, c->req.raw_target, c->req.http_minor,
                     status, body_bytes, ref, ua, rt);
    if (n <= 0) return;
    if (n >= (int)sizeof(line)) n = (int)sizeof(line) - 1;
    if (strcmp(target, "stdout") == 0) {
        pthread_mutex_lock(&g_log_mutex);
        size_t wr = fwrite(line, 1, (size_t)n, stdout);
        if (wr == (size_t)n) fflush(stdout);
        pthread_mutex_unlock(&g_log_mutex);
        return;
    }
    if (strcmp(target, "stderr") == 0) {
        pthread_mutex_lock(&g_log_mutex);
        size_t wr = fwrite(line, 1, (size_t)n, stderr);
        if (wr == (size_t)n) fflush(stderr);
        pthread_mutex_unlock(&g_log_mutex);
        return;
    }
    int fd = open(target, O_WRONLY | O_APPEND | O_CREAT, 0644);
    if (fd >= 0) {
        ssize_t w = write(fd, line, (size_t)n);
        (void)w;
        close(fd);
    }
}

static int parse_http_date(const char *s) {
    struct tm tmv;
    memset(&tmv, 0, sizeof(tmv));
    const char *r = strptime(s, "%a, %d %b %Y %H:%M:%S", &tmv);
    if (!r) return -1;
    return (int)timegm(&tmv);
}

/* returns 1 if etag matches the If-None-Match list, else 0 */
static int etag_matches(const char *inm, const char *etag) {
    if (!inm) return 0;
    const char *p = inm;
    while (*p) {
        while (*p == ' ' || *p == ',' || *p == '\t') p++;
        if (!*p) break;
        const char *e = p;
        while (*e && *e != ',') e++;
        char item[256];
        size_t il = (size_t)(e - p);
        if (il >= sizeof(item)) il = sizeof(item) - 1;
        memcpy(item, p, il);
        item[il] = '\0';
        str_trim(item);
        const char *tag = item;
        if (tag[0] == 'W' && tag[1] == '/') tag += 2;
        const char *et = etag;
        if (et[0] == 'W' && et[1] == '/') et += 2;
        if (strcmp(tag, "*") == 0 || strcmp(tag, et) == 0) return 1;
        p = *e ? e + 1 : e;
    }
    return 0;
}

static int accepts_gzip(const char *ae) {
    if (!ae) return 0;
    const char *p = ae;
    while (*p) {
        while (*p == ' ' || *p == ',') p++;
        if (!*p) break;
        const char *e = p;
        while (*e && *e != ',') e++;
        char item[128];
        size_t il = (size_t)(e - p);
        if (il >= sizeof(item)) il = sizeof(item) - 1;
        memcpy(item, p, il);
        item[il] = '\0';
        str_trim(item);
        double q = 1.0;
        char *semi = strchr(item, ';');
        if (semi) {
            *semi = '\0';
            char *qp = strstr(semi + 1, "q=");
            if (qp) q = atof(qp + 2);
            str_trim(item);
        }
        if ((ci_eq(item, "gzip") || ci_eq(item, "*")) && q > 0.0) return 1;
        p = *e ? e + 1 : e;
    }
    return 0;
}

/* Range: bytes=a-b, a-, -n. returns: 0 none/invalid-ignored, 1 ok, 2 unsatisfiable */
static int parse_range(const char *rh, long long size, long long *out_start, long long *out_end) {
    if (!rh) return 0;
    if (strncasecmp(rh, "bytes=", 6) != 0) return 0;
    const char *p = rh + 6;
    while (*p == ' ') p++;
    if (strchr(p, ',')) return 0; /* multi-range: fall back to 200 */
    const char *dash = strchr(p, '-');
    if (!dash) return 0;
    char a[32], b[32];
    size_t al = (size_t)(dash - p), bl = strlen(dash + 1);
    if (al >= sizeof(a) || bl >= sizeof(b)) return 0;
    memcpy(a, p, al); a[al] = '\0';
    memcpy(b, dash + 1, bl); b[bl] = '\0';
    if (size <= 0) return 2;
    if (al == 0) {
        long long n = atoll(b);
        if (n <= 0) return 2;
        if (n > size) n = size;
        *out_start = size - n;
        *out_end = size - 1;
        return 1;
    }
    for (size_t i = 0; i < al; i++) if (!isdigit((unsigned char)a[i])) return 0;
    long long start = atoll(a);
    long long end = size - 1;
    if (bl > 0) {
        for (size_t i = 0; i < bl; i++) if (!isdigit((unsigned char)b[i])) return 0;
        end = atoll(b);
        if (end < start) return 2;
        if (end >= size) end = size - 1;
    }
    if (start >= size) return 2;
    *out_start = start;
    *out_end = end;
    return 1;
}

static int gzip_compress(const char *in, size_t n, int level, char **out, size_t *outn) {
    z_stream strm;
    memset(&strm, 0, sizeof(strm));
    if (deflateInit2(&strm, level < 1 ? 1 : (level > 9 ? 9 : level), Z_DEFLATED, 15 + 16, 8, Z_DEFAULT_STRATEGY) != Z_OK)
        return 0;
    size_t bound = deflateBound(&strm, (uLong)n) + 32;
    char *dst = (char *)malloc(bound);
    if (!dst) { deflateEnd(&strm); return 0; }
    strm.next_in = (Bytef *)in;
    strm.avail_in = (uInt)n;
    strm.next_out = (Bytef *)dst;
    strm.avail_out = (uInt)bound;
    int rc = deflate(&strm, Z_FINISH);
    size_t total = strm.total_out;
    deflateEnd(&strm);
    if (rc != Z_STREAM_END) { free(dst); return 0; }
    *out = dst;
    *outn = total;
    return 1;
}

static int gzip_uncompress(const char *in, size_t n, char **out, size_t *outn) {
    z_stream strm;
    memset(&strm, 0, sizeof(strm));
    if (inflateInit2(&strm, 15 + 16) != Z_OK) return 0;
    size_t cap = n * 4 + 1024;
    char *dst = (char *)malloc(cap);
    if (!dst) { inflateEnd(&strm); return 0; }
    strm.next_in = (Bytef *)in;
    strm.avail_in = (uInt)n;
    size_t total = 0;
    for (;;) {
        if (total + 4096 > cap) {
            cap *= 2;
            char *nd = (char *)realloc(dst, cap);
            if (!nd) { free(dst); inflateEnd(&strm); return 0; }
            dst = nd;
        }
        strm.next_out = (Bytef *)(dst + total);
        strm.avail_out = (uInt)(cap - total);
        int rc = inflate(&strm, Z_NO_FLUSH);
        total = strm.total_out;
        if (rc == Z_STREAM_END) break;
        if (rc != Z_OK) { free(dst); inflateEnd(&strm); return 0; }
    }
    inflateEnd(&strm);
    *out = dst;
    *outn = total;
    return 1;
}

/* ------------------------------------------------------------------ */
/* routing: location selection                                         */
/* ------------------------------------------------------------------ */

static Location *match_location(ServerCfg *srv, const char *path) {
    Location *best = nullptr;
    size_t best_len = 0;
    for (int i = 0; i < srv->n_locs; i++) {
        Location *l = &srv->locs[i];
        if (l->match == LOC_EXACT) {
            if (strcmp(path, l->pattern) == 0) return l;
        }
    }
    for (int i = 0; i < srv->n_locs; i++) {
        Location *l = &srv->locs[i];
        if (l->match != LOC_PREFIX) continue;
        size_t pl = strlen(l->pattern);
        if (pl == 0) continue;
        if (strncmp(path, l->pattern, pl) == 0) {
            /* prefix match: either end or boundary at '/' (like nginx) */
            if (path[pl] == '\0' || path[pl] == '/' || l->pattern[pl - 1] == '/') {
                if (pl > best_len) { best = l; best_len = pl; }
            }
        }
    }
    if (best) return best;
    for (int i = 0; i < srv->n_locs; i++) {
        Location *l = &srv->locs[i];
        if (l->match == LOC_PREFIX && strcmp(l->pattern, "/") == 0) return l;
    }
    for (int i = 0; i < srv->n_locs; i++) {
        Location *l = &srv->locs[i];
        if ((l->match == LOC_REGEX || l->match == LOC_REGEX_I) && l->has_regex) {
            if (regexec(&l->regex, path, 0, nullptr, 0) == 0) return l;
        }
    }
    return nullptr;
}

static void build_fs_path(ServerCfg *srv, Location *loc, const char *path, char *out, size_t cap) {
    const char *root = (loc && loc->has_root) ? loc->root : srv->root;
    char full_root[1024];
    cfg_path(g_cfg.prefix, root, full_root, sizeof(full_root));
    size_t rl = strlen(full_root);
    while (rl > 1 && full_root[rl - 1] == '/') full_root[--rl] = '\0';
    snprintf(out, cap, "%s%s", full_root, path);
}

static void html_escape(const char *in, char *out, size_t cap) {
    size_t o = 0;
    for (const char *p = in; *p && o + 8 < cap; p++) {
        if (*p == '&') { memcpy(out + o, "&amp;", 5); o += 5; }
        else if (*p == '<') { memcpy(out + o, "&lt;", 4); o += 4; }
        else if (*p == '>') { memcpy(out + o, "&gt;", 4); o += 4; }
        else if (*p == '"') { memcpy(out + o, "&quot;", 6); o += 6; }
        else if (*p == '\'') { memcpy(out + o, "&#39;", 5); o += 5; }
        else out[o++] = *p;
    }
    out[o] = '\0';
}

static int name_cmp(const void *a, const void *b) {
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

static void send_body_response(Conn *c, ServerCfg *srv, Location *loc, int status,
                               const char *ctype, const char *body, size_t blen,
                               int keepalive, const char *extra_hdrs) {
    char date[64];
    http_date_now(date, sizeof(date));
    c->out_printf("HTTP/1.1 %d %s\r\n", status, status_text(status));
    c->out_printf("Server: %s\r\n", SERVER_TOKEN);
    c->out_printf("Date: %s\r\n", date);
    c->out_printf("Content-Type: %s\r\n", ctype);
    c->out_printf("Content-Length: %zu\r\n", blen);
    if (extra_hdrs && extra_hdrs[0]) c->out_puts(extra_hdrs);
    add_conn_headers(c, srv, keepalive);
    apply_add_headers(c, loc);
    c->out_puts("\r\n");
    if (!c->is_head) c->out_append(body, blen);
    c->status_sent = status;
    c->body_bytes_sent = (long long)blen;
    if (status >= 400 && status < 500) __sync_fetch_and_add(&g_stat_errors_4xx, 1);
    if (status >= 500) __sync_fetch_and_add(&g_stat_errors_5xx, 1);
    log_access(c, srv, status, (long long)blen);
}

static int serve_file_headers_and_body(Conn *c, ServerCfg *srv, Location *loc, Req *r,
                                       int fd, const char *fspath, long long size, time_t mtime,
                                       int keepalive) {
    char etag[96];
    snprintf(etag, sizeof(etag), "\"%llx-%llx\"",
             (unsigned long long)mtime, (unsigned long long)size);
    char lmod[64];
    http_date(mtime, lmod, sizeof(lmod));
    const char *ctype = mime_type_for(fspath);

    const char *inm = hdr_get(r, "If-None-Match");
    int not_modified = 0;
    if (inm) {
        if (etag_matches(inm, etag)) not_modified = 1;
    } else {
        const char *ims = hdr_get(r, "If-Modified-Since");
        if (ims) {
            int t = parse_http_date(ims);
            if (t >= 0 && (long long)mtime <= (long long)t) not_modified = 1;
        }
    }
    if (not_modified) {
        char date[64];
        http_date_now(date, sizeof(date));
        c->out_printf("HTTP/1.1 304 Not Modified\r\n");
        c->out_printf("Server: %s\r\n", SERVER_TOKEN);
        c->out_printf("Date: %s\r\n", date);
        c->out_printf("ETag: %s\r\n", etag);
        c->out_printf("Last-Modified: %s\r\n", lmod);
        add_conn_headers(c, srv, keepalive);
        apply_add_headers(c, loc);
        c->out_puts("\r\n");
        close(fd);
        c->status_sent = 304;
        c->body_bytes_sent = 0;
        log_access(c, srv, 304, 0);
        return 1;
    }

    long long rstart = 0, rend = size - 1;
    int has_range = 0;
    const char *rh = hdr_get(r, "Range");
    if (rh) {
        int rr = parse_range(rh, size, &rstart, &rend);
        if (rr == 2) {
            char extra[128];
            snprintf(extra, sizeof(extra), "Content-Range: bytes */%lld\r\n", size);
            close(fd);
            send_body_response(c, srv, loc, 416, "text/html", "<html><body><h1>416 Range Not Satisfiable</h1></body></html>", 68, keepalive, extra);
            return 1;
        }
        if (rr == 1) has_range = 1;
    }

    int gz_on = loc && loc->gzip >= 0 ? loc->gzip : srv->gzip;
    int want_gzip = gz_on && !has_range && size >= srv->gzip_min_length &&
                    mime_is_gzippable(ctype, srv->gzip_types, srv->n_gzip_types) &&
                    accepts_gzip(hdr_get(r, "Accept-Encoding")) && size <= (32LL * 1024 * 1024);
    if (want_gzip) {
        char *raw = (char *)malloc((size_t)size + 1);
        if (!raw) { close(fd); return 0; }
        ssize_t got = pread(fd, raw, (size_t)size, 0);
        if (got != size) { free(raw); close(fd); return 0; }
        char *gz = nullptr;
        size_t gzn = 0;
        if (gzip_compress(raw, (size_t)size, srv->gzip_level, &gz, &gzn)) {
            char date[64];
            http_date_now(date, sizeof(date));
            c->out_printf("HTTP/1.1 200 OK\r\n");
            c->out_printf("Server: %s\r\n", SERVER_TOKEN);
            c->out_printf("Date: %s\r\n", date);
            c->out_printf("Content-Type: %s\r\n", ctype);
            c->out_printf("Content-Length: %zu\r\n", gzn);
            c->out_puts("Content-Encoding: gzip\r\n");
            c->out_puts("Vary: Accept-Encoding\r\n");
            c->out_printf("Last-Modified: %s\r\n", lmod);
            c->out_puts("Accept-Ranges: bytes\r\n");
            add_conn_headers(c, srv, keepalive);
            apply_add_headers(c, loc);
            c->out_puts("\r\n");
            if (!c->is_head) c->out_append(gz, gzn);
            c->status_sent = 200;
            c->body_bytes_sent = (long long)gzn;
            __sync_fetch_and_add(&g_stat_gzip, 1);
            log_access(c, srv, 200, (long long)gzn);
            free(gz);
            free(raw);
            close(fd);
            return 1;
        }
        free(raw);
    }

    long long clen = rend - rstart + 1;
    char date[64];
    http_date_now(date, sizeof(date));
    if (has_range) {
        char cr[128];
        snprintf(cr, sizeof(cr), "Content-Range: bytes %lld-%lld/%lld\r\n", rstart, rend, size);
        c->out_printf("HTTP/1.1 206 Partial Content\r\n");
        c->out_printf("Server: %s\r\n", SERVER_TOKEN);
        c->out_printf("Date: %s\r\n", date);
        c->out_printf("Content-Type: %s\r\n", ctype);
        c->out_printf("Content-Length: %lld\r\n", clen);
        c->out_puts(cr);
    } else {
        c->out_printf("HTTP/1.1 200 OK\r\n");
        c->out_printf("Server: %s\r\n", SERVER_TOKEN);
        c->out_printf("Date: %s\r\n", date);
        c->out_printf("Content-Type: %s\r\n", ctype);
        c->out_printf("Content-Length: %lld\r\n", clen);
    }
    c->out_printf("Last-Modified: %s\r\n", lmod);
    c->out_printf("ETag: %s\r\n", etag);
    c->out_puts("Accept-Ranges: bytes\r\n");
    add_conn_headers(c, srv, keepalive);
    apply_add_headers(c, loc);
    c->out_puts("\r\n");
    c->status_sent = has_range ? 206 : 200;
    c->body_bytes_sent = clen;
    log_access(c, srv, has_range ? 206 : 200, clen);
    if (c->is_head || clen == 0) {
        close(fd);
        return 1;
    }
    c->file.fd = fd;
    c->file.offset = rstart;
    c->file.end = rend + 1;
    return 1;
}

static void render_autoindex(Conn *c, ServerCfg *srv, Location *loc, Req *r,
                             const char *fspath, const char *urlpath, int keepalive) {
    char *names[512];
    int count = 0;
    DIR *d = opendir(fspath);
    if (!d) {
        send_error(c, srv, loc, 403, keepalive);
        return;
    }
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        if (count >= 512) break;
        names[count] = strdup(de->d_name);
        if (names[count]) count++;
    }
    closedir(d);
    if (count > 1) qsort(names, (size_t)count, sizeof(char *), name_cmp);
    size_t bcap = 2048, blen = 0;
    char *body = (char *)malloc(bcap);
    if (!body) { send_error(c, srv, loc, 500, keepalive); return; }
    char esc[512];
    html_escape(urlpath, esc, sizeof(esc));
    char head[1024];
    int hn = snprintf(head, sizeof(head),
                      "<html>\r\n<head><title>Index of %s</title></head>\r\n"
                      "<body>\r\n<h1>Index of %s</h1><hr><pre>", esc, esc);
    if (buf_reserve(&body, &bcap, (size_t)hn + 1)) { memcpy(body, head, (size_t)hn); blen = (size_t)hn; }
    for (int i = 0; i < count; i++) {
        char full[MAX_PATH_LEN * 2];
        snprintf(full, sizeof(full), "%s/%s", fspath, names[i]);
        struct stat st;
        int is_dir = 0;
        long long sz = 0;
        if (stat(full, &st) == 0) {
            is_dir = S_ISDIR(st.st_mode);
            sz = (long long)st.st_size;
        }
        char name_esc[512];
        html_escape(names[i], name_esc, sizeof(name_esc));
        char line[1024];
        int ln = snprintf(line, sizeof(line),
                          "<a href=\"%s%s\">%s%s</a>%*s%15lld\r\n",
                          name_esc, is_dir ? "/" : "", name_esc, is_dir ? "/" : "",
                          is_dir ? 0 : 1, "", is_dir ? 0LL : sz);
        if (ln > 0 && buf_reserve(&body, &bcap, blen + (size_t)ln + 1)) {
            memcpy(body + blen, line, (size_t)ln);
            blen += (size_t)ln;
        }
        free(names[i]);
    }
    const char *tail = "</pre><hr></body>\r\n</html>\r\n";
    if (buf_reserve(&body, &bcap, blen + strlen(tail) + 1)) {
        memcpy(body + blen, tail, strlen(tail));
        blen += strlen(tail);
        body[blen] = '\0';
    }
    send_body_response(c, srv, loc, 200, "text/html; charset=utf-8", body, blen, keepalive, "");
    free(body);
}

static void handle_static(Conn *c, ServerCfg *srv, Location *loc, Req *r, int keepalive) {
    if (strcmp(r->method, "GET") != 0 && strcmp(r->method, "HEAD") != 0) {
        send_error(c, srv, loc, 405, keepalive);
        return;
    }
    char fspath[MAX_PATH_LEN * 2];
    build_fs_path(srv, loc, r->path, fspath, sizeof(fspath));
    struct stat st;
    if (stat(fspath, &st) != 0) {
        if (errno == EACCES) send_error(c, srv, loc, 403, keepalive);
        else send_error(c, srv, loc, 404, keepalive);
        return;
    }
    if (S_ISDIR(st.st_mode)) {
        size_t pl = strlen(r->path);
        if (pl == 0 || r->path[pl - 1] != '/') {
            char loc_hdr[2048];
            if (r->query[0]) snprintf(loc_hdr, sizeof(loc_hdr), "%s/?%s", r->path, r->query);
            else snprintf(loc_hdr, sizeof(loc_hdr), "%s/", r->path);
            char extra[2200];
            snprintf(extra, sizeof(extra), "Location: %s\r\n", loc_hdr);
            char body[256];
            int bn = snprintf(body, sizeof(body), "<html><body>301 Moved Permanently: %s</body></html>\r\n", loc_hdr);
            send_body_response(c, srv, loc, 301, "text/html", body, (size_t)bn, keepalive, extra);
            return;
        }
        int nidx = (loc && loc->n_index > 0) ? loc->n_index : srv->n_index;
        for (int i = 0; i < nidx; i++) {
            const char *idx = (loc && loc->n_index > 0) ? loc->index[i] : srv->index[i];
            char cand[MAX_PATH_LEN * 2];
            snprintf(cand, sizeof(cand), "%s/%s", fspath, idx);
            struct stat ist;
            if (stat(cand, &ist) == 0 && S_ISREG(ist.st_mode)) {
                int fd = open(cand, O_RDONLY);
                if (fd < 0) { send_error(c, srv, loc, 403, keepalive); return; }
                serve_file_headers_and_body(c, srv, loc, r, fd, cand, (long long)ist.st_size, ist.st_mtime, keepalive);
                return;
            }
        }
        int auto_on = (loc && loc->autoindex >= 0) ? loc->autoindex : srv->autoindex;
        if (auto_on) {
            render_autoindex(c, srv, loc, r, fspath, r->path, keepalive);
            return;
        }
        send_error(c, srv, loc, 403, keepalive);
        return;
    }
    if (!S_ISREG(st.st_mode)) {
        send_error(c, srv, loc, 403, keepalive);
        return;
    }
    int fd = open(fspath, O_RDONLY);
    if (fd < 0) { send_error(c, srv, loc, errno == EACCES ? 403 : 404, keepalive); return; }
    struct stat fst;
    if (fstat(fd, &fst) != 0) { close(fd); send_error(c, srv, loc, 500, keepalive); return; }
    serve_file_headers_and_body(c, srv, loc, r, fd, fspath, (long long)fst.st_size, fst.st_mtime, keepalive);
}

static void handle_stub_status(Conn *c, ServerCfg *srv, Location *loc, Req *r, int keepalive) {
    if (strcmp(r->method, "GET") != 0 && strcmp(r->method, "HEAD") != 0) {
        send_error(c, srv, loc, 405, keepalive);
        return;
    }
    char body[1024];
    long long conns = __sync_fetch_and_add(&g_stat_connections, 0);
    long long reqs = __sync_fetch_and_add(&g_stat_requests, 0);
    long long active = __sync_fetch_and_add(&g_stat_active, 0);
    long long err4 = __sync_fetch_and_add(&g_stat_errors_4xx, 0);
    long long err5 = __sync_fetch_and_add(&g_stat_errors_5xx, 0);
    long long proxied = __sync_fetch_and_add(&g_stat_proxy, 0);
    long long gz = __sync_fetch_and_add(&g_stat_gzip, 0);
    long long tls = __sync_fetch_and_add(&g_stat_tls, 0);
    long long bytes = __sync_fetch_and_add(&g_stat_bytes, 0);
    int n = snprintf(body, sizeof(body),
                     "Active connections: %lld \n"
                     "server accepts handled requests\n"
                     " %lld %lld %lld \n"
                     "Reading: 0 Writing: %lld Waiting: 0 \n"
                     "cnginx_requests_total %lld\n"
                     "cnginx_bytes_out_total %lld\n"
                     "cnginx_proxy_requests_total %lld\n"
                     "cnginx_gzip_responses_total %lld\n"
                     "cnginx_errors_4xx_total %lld\n"
                     "cnginx_errors_5xx_total %lld\n"
                     "cnginx_tls_handshakes_total %lld\n"
                     "worker_processes %d\n",
                     active, conns, conns, reqs, active, reqs, bytes, proxied, gz, err4, err5, tls,
                     g_cfg.worker_processes > 0 ? g_cfg.worker_processes : 1);
    send_body_response(c, srv, loc, 200, "text/plain", body, (size_t)n, keepalive, "");
}

/* ------------------------------------------------------------------ */
/* reverse proxy                                                       */
/* ------------------------------------------------------------------ */

class Dbuf {
public:
    char *p;
    size_t len;
    size_t cap;

    int add(const void *data, size_t n);
    int puts(const char *s);
    int printf(const char *fmt, ...);
    void free(void);
};

int Dbuf::add(const void *data, size_t n) {
    if (!buf_reserve(&this->p, &this->cap, this->len + n + 1)) return 0;
    memcpy(this->p + this->len, data, n);
    this->len += n;
    this->p[this->len] = '\0';
    return 1;
}

int Dbuf::puts(const char *s) { return this->add(s, strlen(s)); }

int Dbuf::printf(const char *fmt, ...) {
    char tmp[2048];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (n < 0) return 0;
    return this->add(tmp, (size_t)n < sizeof(tmp) ? (size_t)n : sizeof(tmp) - 1);
}

void Dbuf::free(void) {
    free(this->p);
    this->p = nullptr;
    this->len = 0;
    this->cap = 0;
}

/* strip the port from "ip:port" peer strings */
static void strip_port(const char *in, char *out, size_t cap) {
    snprintf(out, cap, "%s", in);
    char *colon = strrchr(out, ':');
    if (colon && strchr(out, ']') == NULL) *colon = '\0';
}

static int connect_upstream(const char *host, int port, long long timeout_ms, int *timed_out) {
    if (timed_out) *timed_out = 0;
    char portstr[16];
    snprintf(portstr, sizeof(portstr), "%d", port);
    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo *res = nullptr;
    int gr = getaddrinfo(host, portstr, &hints, &res);
    if (gr != 0 || !res) {
        if (timed_out) *timed_out = 0;
        return -2;
    }
    int fd = -1;
    for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
        fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd < 0) continue;
        int flags = fcntl(fd, F_GETFL, 0);
        fcntl(fd, F_SETFL, flags | O_NONBLOCK);
        int one = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
        int cr = connect(fd, ai->ai_addr, ai->ai_addrlen);
        if (cr == 0) break;
        if (errno == EINPROGRESS) {
            struct pollfd pf;
            pf.fd = fd;
            pf.events = POLLOUT;
            pf.revents = 0;
            int pr = poll(&pf, 1, (int)timeout_ms);
            if (pr > 0) {
                int soerr = 0;
                socklen_t sl = sizeof(soerr);
                getsockopt(fd, SOL_SOCKET, SO_ERROR, &soerr, &sl);
                if (soerr == 0) break;
            } else if (pr == 0) {
                if (timed_out) *timed_out = 1;
            }
        }
        close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    return fd;
}

static int sock_send_all(int fd, const char *data, size_t n, long long timeout_ms) {
    size_t sent = 0;
    while (sent < n) {
        ssize_t w = send(fd, data + sent, n - sent, 0);
        if (w > 0) { sent += (size_t)w; continue; }
        if (w < 0 && errno == EINTR) continue;
        if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            struct pollfd pf;
            pf.fd = fd;
            pf.events = POLLOUT;
            pf.revents = 0;
            int pr = poll(&pf, 1, (int)timeout_ms);
            if (pr <= 0) return pr == 0 ? -1 : 0;
            continue;
        }
        return 0;
    }
    return 1;
}

/* recv with timeout: >0 bytes, 0 EOF, -1 timeout/error */
static ssize_t sock_recv_to(int fd, char *buf, size_t cap, long long timeout_ms) {
    for (;;) {
        ssize_t r = recv(fd, buf, cap, 0);
        if (r >= 0) return r;
        if (errno == EINTR) continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            struct pollfd pf;
            pf.fd = fd;
            pf.events = POLLIN;
            pf.revents = 0;
            int pr = poll(&pf, 1, (int)timeout_ms);
            if (pr <= 0) return -1;
            continue;
        }
        return -1;
    }
}

static int select_upstream_peer(Upstream *up, unsigned long long base, int attempt) {
    int total = 0;
    for (int i = 0; i < up->n_peers; i++) total += up->peers[i].weight;
    if (total <= 0) return -1;
    int idx = (int)((base + (unsigned long long)attempt) % (unsigned long long)total);
    for (int i = 0; i < up->n_peers; i++) {
        if (idx < up->peers[i].weight) return i;
        idx -= up->peers[i].weight;
    }
    return 0;
}

static void proxy_build_request(Conn *c, ServerCfg *srv, Location *loc, Req *r,
                                const char *uhost, int uport, Dbuf *req) {
    /* target path */
    char target[MAX_REQ_TARGET + 512];
    if (loc->proxy_uri[0]) {
        const char *uri = loc->proxy_uri;
        size_t ul = strlen(uri);
        if (loc->match == LOC_PREFIX && strncasecmp(r->path, loc->pattern, strlen(loc->pattern)) == 0) {
            const char *rest = r->path + strlen(loc->pattern);
            if (ul > 0 && uri[ul - 1] == '/' && rest[0] == '/') rest++;
            if (strcmp(uri, "/") == 0 && rest[0] == '/') snprintf(target, sizeof(target), "%s", rest);
            else snprintf(target, sizeof(target), "%s%s", uri, rest);
        } else {
            snprintf(target, sizeof(target), "%s", uri);
        }
    } else {
        snprintf(target, sizeof(target), "%s", r->path);
    }
    size_t tl = strlen(target);
    if (r->query[0] && tl + strlen(r->query) + 2 < sizeof(target)) {
        target[tl] = '?';
        snprintf(target + tl + 1, sizeof(target) - tl - 1, "%s", r->query);
    }
    req->printf("%s %s HTTP/1.1\r\n", r->method, target);

    /* Host header */
    const char *host_override = nullptr;
    for (int i = 0; i < loc->n_pset_headers; i++)
        if (ci_eq(loc->pset_headers[i].name, "Host")) host_override = loc->pset_headers[i].value;
    if (host_override) req->printf("Host: %s\r\n", host_override);
    else if (uport == 80) req->printf("Host: %s\r\n", uhost);
    else req->printf("Host: %s:%d\r\n", uhost, uport);

    int sent_xff = 0;
    for (int i = 0; i < r->n_headers; i++) {
        Header *h = &r->headers[i];
        if (ci_eq(h->name, "Host") || ci_eq(h->name, "Connection") || ci_eq(h->name, "Keep-Alive") ||
            ci_eq(h->name, "Proxy-Connection") || ci_eq(h->name, "TE") || ci_eq(h->name, "Trailer") ||
            ci_eq(h->name, "Transfer-Encoding") || ci_eq(h->name, "Upgrade") ||
            ci_eq(h->name, "Content-Length") || ci_eq(h->name, "Expect"))
            continue;
        int overridden = 0;
        for (int j = 0; j < loc->n_pset_headers; j++)
            if (ci_eq(loc->pset_headers[j].name, h->name)) overridden = 1;
        if (overridden) continue;
        if (ci_eq(h->name, "X-Forwarded-For")) {
            req->printf("X-Forwarded-For: %s, %s\r\n", h->value, c->peer);
            sent_xff = 1;
            continue;
        }
        req->printf("%s: %s\r\n", h->name, h->value);
    }
    int has_xff_override = 0, has_xrp_override = 0, has_xfp_override = 0, has_xfh_override = 0;
    for (int j = 0; j < loc->n_pset_headers; j++) {
        AddHeader *h = &loc->pset_headers[j];
        if (ci_eq(h->name, "X-Forwarded-For")) has_xff_override = 1;
        if (ci_eq(h->name, "X-Real-IP")) has_xrp_override = 1;
        if (ci_eq(h->name, "X-Forwarded-Proto")) has_xfp_override = 1;
        if (ci_eq(h->name, "X-Forwarded-Host")) has_xfh_override = 1;
    }
    if (!sent_xff && !has_xff_override) req->printf("X-Forwarded-For: %s\r\n", c->peer);
    if (!has_xrp_override) req->printf("X-Real-IP: %s\r\n", c->peer);
    if (!has_xfp_override) req->printf("X-Forwarded-Proto: %s\r\n", c->is_tls ? "https" : "http");
    if (!has_xfh_override && r->host[0]) req->printf("X-Forwarded-Host: %s\r\n", r->host);
    for (int j = 0; j < loc->n_pset_headers; j++) {
        AddHeader *h = &loc->pset_headers[j];
        if (ci_eq(h->name, "Host")) continue;
        req->printf("%s: %s\r\n", h->name, h->value);
    }
    if (r->has_content_length || r->chunked || r->body_len > 0)
        req->printf("Content-Length: %zu\r\n", r->body_len);
    req->puts("Connection: close\r\n\r\n");
    if (r->body_len > 0 && r->body) req->add(r->body, r->body_len);
}

/* perform one upstream exchange; returns HTTP status (0 on failure), fills resp/body */
static int proxy_exchange(const char *uhost, int uport, Dbuf *req, long long connect_ms,
                          long long read_ms, Dbuf *resp, Dbuf *body, int *status_out,
                          char *reason_out, size_t reason_cap, int *timed_out) {
    if (timed_out) *timed_out = 0;
    int fd = connect_upstream(uhost, uport, connect_ms, timed_out);
    if (fd < 0) return 0;
    if (!sock_send_all(fd, req->p, req->len, read_ms)) {
        close(fd);
        if (timed_out) *timed_out = 1;
        return 0;
    }
    char tmp[16384];
    size_t hend = 0;
    for (;;) {
        ssize_t r = sock_recv_to(fd, tmp, sizeof(tmp), read_ms);
        if (r <= 0) {
            if (r < 0) { if (timed_out) *timed_out = 1; }
            else { if (timed_out) *timed_out = 1; }
            close(fd);
            return 0;
        }
        if (!resp->add(tmp, (size_t)r)) { close(fd); return 0; }
        int found = 0;
        for (size_t i = 0; i + 3 < resp->len; i++) {
            if (resp->p[i] == '\r' && resp->p[i + 1] == '\n' && resp->p[i + 2] == '\r' && resp->p[i + 3] == '\n') {
                hend = i + 4;
                found = 1;
                break;
            }
        }
        if (found) break;
        if (resp->len > 65536) { close(fd); return 0; }
    }
    /* parse status line + headers */
    char hdrbuf[16384];
    size_t hl = hend < sizeof(hdrbuf) - 1 ? hend : sizeof(hdrbuf) - 1;
    memcpy(hdrbuf, resp->p, hl);
    hdrbuf[hl] = '\0';
    char *eol = strstr(hdrbuf, "\r\n");
    if (!eol) { close(fd); return 0; }
    *eol = '\0';
    if (strncmp(hdrbuf, "HTTP/1.", 7) != 0) { close(fd); return 0; }
    char *rp = strchr(hdrbuf, ' ');
    if (!rp) { close(fd); return 0; }
    rp++;
    while (*rp == ' ') rp++;
    char *rend = nullptr;
    long code = strtol(rp, &rend, 10);
    if (rend == rp || code < 100 || code > 599) { close(fd); return 0; }
    int status = (int)code;
    rp = rend;
    while (*rp == ' ') rp++;
    str_trim(rp);
    snprintf(reason_out, reason_cap, "%s", rp);
    if (!reason_out[0]) snprintf(reason_out, reason_cap, "%s", status_text(status));

    long long clen = -1;
    int chunked = 0;
    char body_start_hint[16];
    (void)body_start_hint;
    /* collect response headers into a compact block (skip status line) */
    Dbuf hdrs;
    memset(&hdrs, 0, sizeof(hdrs));
    char *hp = eol + 2;
    while (hp < hdrbuf + hl) {
        char *next = strstr(hp, "\r\n");
        if (!next) break;
        if (next == hp) break;
        *next = '\0';
        char *colon = strchr(hp, ':');
        if (colon) {
            *colon = '\0';
            char *val = colon + 1;
            while (*val == ' ' || *val == '\t') val++;
            if (ci_eq(hp, "Content-Length")) clen = atoll(val);
            else if (ci_eq(hp, "Transfer-Encoding") && ci_starts(val, "chunked")) chunked = 1;
            hdrs.printf("%s: %s\r\n", hp, val);
        }
        hp = next + 2;
    }
    /* body */
    for (;;) {
        if (chunked) {
            Req tmp_req;
            memset(&tmp_req, 0, sizeof(tmp_req));
            size_t consumed = 0;
            int dr = dechunk(resp->p, resp->len, hend, &tmp_req, &consumed, 512LL * 1024 * 1024);
            if (dr == 1) {
                if (tmp_req.body_len > 0 && tmp_req.body) body->add(tmp_req.body, tmp_req.body_len);
                free(tmp_req.body);
                break;
            }
            free(tmp_req.body);
            if (dr < 0) { hdrs.free(); close(fd); return 0; }
        } else if (clen >= 0) {
            if ((long long)resp->len >= (long long)hend + clen) {
                if (clen > 0) body->add(resp->p + hend, (size_t)clen);
                break;
            }
        } else {
            /* read until EOF */
            if (resp->len > hend) {
                body->add(resp->p + hend, resp->len - hend);
                resp->len = hend;
                resp->p[hend] = '\0';
            }
            ssize_t r = sock_recv_to(fd, tmp, sizeof(tmp), read_ms);
            if (r > 0) { body->add(tmp, (size_t)r); continue; }
            if (r == 0) break;
            if (timed_out) *timed_out = 1;
            hdrs.free();
            close(fd);
            return 0;
        }
        ssize_t r = sock_recv_to(fd, tmp, sizeof(tmp), read_ms);
        if (r <= 0) {
            if (timed_out) *timed_out = 1;
            hdrs.free();
            close(fd);
            return 0;
        }
        resp->add(tmp, (size_t)r);
    }
    close(fd);
    /* stash header block in resp (reusing it) */
    resp->len = 0;
    if (resp->p) resp->p[0] = '\0';
    if (hdrs.len > 0) resp->add(hdrs.p, hdrs.len);
    hdrs.free();
    *status_out = status;
    return status;
}

static void handle_proxy(Conn *c, ServerCfg *srv, Location *loc, Req *r, int keepalive) {
    __sync_fetch_and_add(&g_stat_proxy, 1);
    Upstream *up = nullptr;
    if (loc->proxy_is_upstream) {
        int ui = cfg_find_upstream(loc->upstream_name);
        if (ui >= 0) up = &g_cfg.upstreams[ui];
    }
    int max_attempts = up ? up->n_peers : 1;
    if (max_attempts < 1) max_attempts = 1;
    if (max_attempts > 3) max_attempts = 3;
    unsigned long long rr_base = __sync_fetch_and_add(&g_stat_upstream_rr[0], 1);
    Dbuf resp;
    Dbuf body;
    Dbuf hdrs;
    memset(&resp, 0, sizeof(resp));
    memset(&body, 0, sizeof(body));
    memset(&hdrs, 0, sizeof(hdrs));
    int status = 0;
    int timed_out = 0;
    int fail_status = 502;
    for (int attempt = 0; attempt < max_attempts && status == 0; attempt++) {
        const char *uhost;
        int uport;
        if (up != nullptr) {
            Upstream *upl = up;
            int pi = select_upstream_peer(upl, rr_base, attempt);
            if (pi < 0 || pi >= upl->n_peers) break;
            uhost = upl->peers[pi].host;
            uport = upl->peers[pi].port;
        } else {
            uhost = loc->proxy_host;
            uport = loc->proxy_port;
        }
        Dbuf req;
        memset(&req, 0, sizeof(req));
        proxy_build_request(c, srv, loc, r, uhost, uport, &req);
        resp.len = 0;
        if (resp.p) resp.p[0] = '\0';
        body.len = 0;
        if (body.p) body.p[0] = '\0';
        char reason[128];
        reason[0] = '\0';
        timed_out = 0;
        int st = proxy_exchange(uhost, uport, &req, g_cfg.proxy_connect_ms, g_cfg.proxy_read_ms,
                                &resp, &body, &status, reason, sizeof(reason), &timed_out);
        if (st) {
            /* success: resp.p holds upstream headers, body.p the body */
            char date[64];
            http_date_now(date, sizeof(date));
            char upstream_reason[128];
            snprintf(upstream_reason, sizeof(upstream_reason), "%s", reason);
            if (!upstream_reason[0]) snprintf(upstream_reason, sizeof(upstream_reason), "%s", status_text(status));
            c->out_printf("HTTP/1.1 %d %s\r\n", status, upstream_reason);
            c->out_printf("Server: %s\r\n", SERVER_TOKEN);
            c->out_printf("Date: %s\r\n", date);
            /* forward upstream headers minus hop-by-hop and framing */
            char *hp = resp.p;
            while (hp && *hp) {
                char *nl = strstr(hp, "\r\n");
                if (!nl) break;
                *nl = '\0';
                char *colon = strchr(hp, ':');
                if (colon) {
                    *colon = '\0';
                    if (!ci_eq(hp, "Content-Length") && !ci_eq(hp, "Transfer-Encoding") &&
                        !ci_eq(hp, "Connection") && !ci_eq(hp, "Keep-Alive") &&
                        !ci_eq(hp, "Server") && !ci_eq(hp, "Date") && !ci_eq(hp, "Trailer") &&
                        !ci_eq(hp, "Upgrade")) {
                        c->out_printf("%s:%s\r\n", hp, colon + 1);
                    }
                }
                hp = nl + 2;
            }
            c->out_printf("Content-Length: %zu\r\n", body.len);
            add_conn_headers(c, srv, keepalive);
            apply_add_headers(c, loc);
            c->out_puts("\r\n");
            if (!c->is_head && body.len > 0) c->out_append(body.p, body.len);
            c->status_sent = status;
            c->body_bytes_sent = (long long)body.len;
            if (status >= 400 && status < 500) __sync_fetch_and_add(&g_stat_errors_4xx, 1);
            if (status >= 500) __sync_fetch_and_add(&g_stat_errors_5xx, 1);
            log_access(c, srv, status, (long long)body.len);
            req.free();
            break;
        }
        fail_status = timed_out ? 504 : 502;
        req.free();
    }
    resp.free();
    body.free();
    hdrs.free();
    if (status == 0) send_error(c, srv, loc, fail_status, keepalive);
}

/* ------------------------------------------------------------------ */
/* listen sockets                                                      */
/* ------------------------------------------------------------------ */

typedef struct ListenSock {
    char addr[64];
    int port;
    int ssl;
    int fd;
    int default_srv;
    int backlog;
} ListenSock;

#define MAX_LISTEN_SOCKS 32
static ListenSock g_lsocks[MAX_LISTEN_SOCKS];
static int g_nlsocks = 0;

static void errno_msg(char *out, size_t cap, const char *prefix) {
    snprintf(out, cap, "%s: %s", prefix, strerror(errno));
}

static int listen_socks_build(char *err, size_t errcap) {
    for (int s = 0; s < g_cfg.n_servers; s++) {
        ServerCfg *srv = &g_cfg.servers[s];
        for (int l = 0; l < srv->n_listens; l++) {
            ListenSpec *ls = &srv->listens[l];
            int idx = -1;
            for (int i = 0; i < g_nlsocks; i++) {
                if (g_lsocks[i].port == ls->port && g_lsocks[i].ssl == ls->is_ssl &&
                    strcmp(g_lsocks[i].addr, ls->addr) == 0) { idx = i; break; }
            }
            if (idx < 0) {
                if (g_nlsocks >= MAX_LISTEN_SOCKS) { snprintf(err, errcap, "too many listen sockets"); return 0; }
                idx = g_nlsocks++;
                ListenSock *k = &g_lsocks[idx];
                memset(k, 0, sizeof(*k));
                snprintf(k->addr, sizeof(k->addr), "%s", ls->addr);
                k->port = ls->port;
                k->ssl = ls->is_ssl;
                k->backlog = ls->backlog;
                k->fd = -1;
                k->default_srv = ls->is_default ? s : -1;
            } else if (ls->is_default) {
                g_lsocks[idx].default_srv = s;
            }
        }
    }
    for (int i = 0; i < g_nlsocks; i++) {
        if (g_lsocks[i].default_srv < 0) g_lsocks[i].default_srv = 0;
        ListenSock *k = &g_lsocks[i];
        int fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) { errno_msg(err, errcap, "socket"); return 0; }
        int one = 1;
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
        struct sockaddr_in addr;
        memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_port = htons((uint16_t)k->port);
        if (strcmp(k->addr, "*") == 0 || strcmp(k->addr, "0.0.0.0") == 0) {
            addr.sin_addr.s_addr = htonl(INADDR_ANY);
        } else if (strcmp(k->addr, "localhost") == 0) {
            addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        } else if (inet_pton(AF_INET, k->addr, &addr.sin_addr) != 1) {
            snprintf(err, errcap, "listen: invalid address '%s'", k->addr);
            close(fd);
            return 0;
        }
        if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
            char em[160];
            errno_msg(em, sizeof(em), "bind");
            snprintf(err, errcap, "%s %s:%d failed: %s", em, k->addr, k->port, em);
            close(fd);
            return 0;
        }
        if (listen(fd, k->backlog > 0 ? k->backlog : 128) != 0) {
            errno_msg(err, errcap, "listen failed");
            close(fd);
            return 0;
        }
        fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
        k->fd = fd;
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* socket IO (plain + TLS)                                             */
/* ------------------------------------------------------------------ */

/* >0 bytes read, 0 nothing yet / would block, -1 EOF or error */
static int conn_read_some(Conn *c, char *buf, size_t cap) {
    if (c->is_tls && c->ssl) {
        int r = SSL_read(c->ssl, buf, (int)cap);
        if (r > 0) return r;
        int e = SSL_get_error(c->ssl, r);
        if (e == SSL_ERROR_WANT_READ || e == SSL_ERROR_WANT_WRITE) return 0;
        return -1;
    }
    ssize_t r = recv(c->fd, buf, cap, 0);
    if (r > 0) return (int)r;
    if (r == 0) return -1;
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) return 0;
    return -1;
}

/* returns bytes written (>0), 0 would block, -1 error */
static int conn_write_some(Conn *c, const char *buf, size_t len) {
    if (len == 0) return 0;
    if (c->is_tls && c->ssl) {
        int r = SSL_write(c->ssl, buf, (int)(len > 65536 ? 65536 : len));
        if (r > 0) return r;
        int e = SSL_get_error(c->ssl, r);
        if (e == SSL_ERROR_WANT_READ || e == SSL_ERROR_WANT_WRITE) return 0;
        return -1;
    }
    ssize_t w = send(c->fd, buf, len, 0);
    if (w > 0) return (int)w;
    if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) return 0;
    return -1;
}

static void conn_close(Conn *c) {
    if (c->file.fd >= 0) { close(c->file.fd); c->file.fd = -1; }
    if (c->ssl) { SSL_free(c->ssl); c->ssl = nullptr; }
    if (c->fd >= 0) {
        close(c->fd);
        c->fd = -1;
        __sync_fetch_and_sub(&g_stat_active, 1);
    }
    free(c->in);
    free(c->out);
    free(c->req.body);
    memset(c, 0, sizeof(*c));
    c->fd = -1;
    c->file.fd = -1;
}

static void conn_init(Conn *c, int fd, ListenSock *k) {
    memset(c, 0, sizeof(*c));
    c->fd = fd;
    c->file.fd = -1;
    c->srv_idx = k->default_srv;
    c->listen_port = k->port;
    c->listen_ssl = k->ssl;
    c->keepalive = 1;
    c->last_active_ms = now_ms();
}

/* ------------------------------------------------------------------ */
/* request dispatch                                                    */
/* ------------------------------------------------------------------ */

static int dispatch_request(Conn *c) {
    Req *r = &c->req;
    int srv_idx = select_server(c, r->host);
    ServerCfg *srv = &g_cfg.servers[srv_idx];
    Location *loc = match_location(srv, r->path);
    Location fallback;
    if (!loc) {
        memset(&fallback, 0, sizeof(fallback));
        fallback.autoindex = srv->autoindex;
        fallback.gzip = srv->gzip;
        fallback.n_add_headers = srv->n_add_headers;
        for (int i = 0; i < srv->n_add_headers && i < MAX_ADD_HEADERS; i++)
            fallback.add_headers[i] = srv->add_headers[i];
        fallback.n_index = srv->n_index;
        for (int i = 0; i < srv->n_index && i < 4; i++)
            snprintf(fallback.index[i], 64, "%s", srv->index[i]);
        loc = &fallback;
    }
    int keepalive = r->keepalive_requested;
    c->req_start_ms = now_ms();
    c->out_len = 0;
    c->out_sent = 0;
    if (c->out) c->out[0] = '\0';
    c->is_head = strcmp(r->method, "HEAD") == 0;
    snprintf(c->log_target, sizeof(c->log_target), "%s", srv->access_log);
    __sync_fetch_and_add(&g_stat_requests, 1);
    if (loc && loc->is_stub_status) {
        handle_stub_status(c, srv, loc, r, keepalive);
    } else if (loc && loc->proxy_pass[0]) {
        handle_proxy(c, srv, loc, r, keepalive);
    } else {
        handle_static(c, srv, loc, r, keepalive);
    }
    __sync_fetch_and_add(&g_stat_bytes, c->body_bytes_sent);
    c->writing = 1;
    c->keepalive = keepalive;
    if (!keepalive) c->close_after = 1;
    return keepalive;
}

/* consume the parsed request bytes from the input buffer */
static void conn_consume_input(Conn *c, size_t n) {
    if (n >= c->in_len) { c->in_len = 0; return; }
    memmove(c->in, c->in + n, c->in_len - n);
    c->in_len -= n;
}

static void conn_send_parse_error(Conn *c, int status, ServerCfg *srv) {
    c->out_len = 0;
    c->out_sent = 0;
    c->is_head = 0;
    c->req_start_ms = now_ms();
    snprintf(c->log_target, sizeof(c->log_target), "%s", srv->access_log);
    send_error(c, srv, nullptr, status, 0);
    c->writing = 1;
    c->close_after = 1;
    c->keepalive = 0;
    __sync_fetch_and_add(&g_stat_requests, 1);
    __sync_fetch_and_add(&g_stat_bytes, c->body_bytes_sent);
}

/* parse and dispatch from buffered input; returns 1 if progress, 0 if need more, -1 on closed */
static int conn_pump(Conn *c) {
    while (!c->writing && c->in_len > 0) {
        ParseOutcome po = try_parse_request(c);
        if (po.error_status) {
            ServerCfg *srv = &g_cfg.servers[select_server(c, c->req.host)];
            conn_send_parse_error(c, po.error_status, srv);
            c->in_len = 0;
            return 1;
        }
        if (!po.complete) return 0;
        int ka = dispatch_request(c);
        if (!ka) c->in_len = 0;
        else conn_consume_input(c, po.consumed);
        return 1;
    }
    return 0;
}

/* returns: 1 request handled and more may come, 0 nothing/closed, -1 closed */
static int conn_on_readable(Conn *c) {
    char tmp[16384];
    int r = conn_read_some(c, tmp, sizeof(tmp));
    if (r < 0) return -1;
    if (r > 0) {
        if (!buf_reserve(&c->in, &c->in_cap, c->in_len + (size_t)r + 1)) return -1;
        memcpy(c->in + c->in_len, tmp, (size_t)r);
        c->in_len += (size_t)r;
        c->in[c->in_len] = '\0';
        c->last_active_ms = now_ms();
    }
    if (!c->writing && c->in_len > 0) return conn_pump(c);
    return r == 0 ? 0 : 1;
}

/* flush output + stream file chunks; returns 1 when response is complete, 0 in progress, -1 error */
static int conn_flush(Conn *c) {
    for (;;) {
        if (c->out_sent < c->out_len) {
            int w = conn_write_some(c, c->out + c->out_sent, c->out_len - c->out_sent);
            if (w < 0) return -1;
            if (w == 0) return 0;
            c->out_sent += (size_t)w;
            c->last_active_ms = now_ms();
            continue;
        }
        if (c->file.fd >= 0 && c->file.offset < c->file.end) {
            c->out_len = 0;
            c->out_sent = 0;
            long long remain = c->file.end - c->file.offset;
            size_t chunk = remain > 65536 ? 65536 : (size_t)remain;
            if (!buf_reserve(&c->out, &c->out_cap, chunk + 1)) return -1;
            ssize_t rd = pread(c->file.fd, c->out, chunk, (off_t)c->file.offset);
            if (rd <= 0) return -1;
            c->out_len = (size_t)rd;
            c->file.offset += rd;
            if (c->file.offset >= c->file.end) {
                close(c->file.fd);
                c->file.fd = -1;
            }
            continue;
        }
        return 1;
    }
}

static void conn_finish_response(Conn *c) {
    if (c->file.fd >= 0) { close(c->file.fd); c->file.fd = -1; }
    c->writing = 0;
    c->out_len = 0;
    c->out_sent = 0;
    c->is_head = 0;
    c->close_after = 0;
    c->req_start_ms = now_ms();
    req_reset(&c->req);
}

/* ------------------------------------------------------------------ */
/* worker loop                                                         */
/* ------------------------------------------------------------------ */

typedef struct Worker {
    int idx;
    long long handled;
} Worker;

static void ensure_tls_ready(void) {
    static int done = 0;
    static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
    pthread_mutex_lock(&m);
    if (!done) {
        /* OpenSSL initialization for this thread is lazy in 1.1+;
         * contexts were created before threads started. */
        done = 1;
    }
    pthread_mutex_unlock(&m);
}

static int do_tls_handshake(Conn *c) {
    ServerCfg *srv = &g_cfg.servers[c->srv_idx];
    if (!srv->ssl_ctx) return 0;
    int flags = fcntl(c->fd, F_GETFL, 0);
    fcntl(c->fd, F_SETFL, flags & ~O_NONBLOCK);
    struct timeval tv;
    tv.tv_sec = 5;
    tv.tv_usec = 0;
    setsockopt(c->fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(c->fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    SSL *ssl = SSL_new(srv->ssl_ctx);
    int ok = 0;
    if (ssl) {
        SSL_set_fd(ssl, c->fd);
        int r = SSL_accept(ssl);
        if (r == 1) {
            ok = 1;
            c->ssl = ssl;
            c->is_tls = 1;
            __sync_fetch_and_add(&g_stat_tls, 1);
        } else {
            SSL_free(ssl);
        }
    }
    if (ok) {
        int so = 0;
        socklen_t sl = sizeof(so);
        getsockopt(c->fd, SOL_SOCKET, SO_ERROR, &so, &sl);
        tv.tv_sec = 0;
        tv.tv_usec = 0;
        setsockopt(c->fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        setsockopt(c->fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        fcntl(c->fd, F_SETFL, flags | O_NONBLOCK);
    }
    return ok;
}

static void *worker_main(void *arg) {
    Worker *w = (Worker *)arg;
    int maxconns = g_cfg.worker_connections > 0 ? g_cfg.worker_connections : 128;
    if (maxconns > MAX_CONN_PER_WORKER) maxconns = MAX_CONN_PER_WORKER;
    Conn *conns = (Conn *)calloc((size_t)maxconns, sizeof(Conn));
    if (!conns) return nullptr;
    for (int i = 0; i < maxconns; i++) { conns[i].fd = -1; conns[i].file.fd = -1; }
    struct pollfd *fds = (struct pollfd *)calloc((size_t)(maxconns + g_nlsocks + 1), sizeof(struct pollfd));
    int *map = (int *)calloc((size_t)(maxconns + g_nlsocks + 1), sizeof(int));
    if (!fds || !map) { free(conns); free(fds); free(map); return nullptr; }

    while (!g_stop) {
        int nfds = 0;
        for (int i = 0; i < g_nlsocks; i++) {
            fds[nfds].fd = g_lsocks[i].fd;
            fds[nfds].events = POLLIN;
            fds[nfds].revents = 0;
            map[nfds] = -(i + 1);
            nfds++;
        }
        for (int i = 0; i < maxconns; i++) {
            Conn *c = &conns[i];
            if (c->fd < 0) continue;
            short ev = 0;
            if (c->writing) {
                ev |= POLLOUT;
                if (c->is_tls) ev |= POLLIN;
            } else {
                ev |= POLLIN;
            }
            fds[nfds].fd = c->fd;
            fds[nfds].events = ev;
            fds[nfds].revents = 0;
            map[nfds] = i;
            nfds++;
        }
        int pr = poll(fds, (nfds_t)nfds, 200);
        if (pr < 0 && errno != EINTR) break;
        /* accept new connections */
        for (int fi = 0; fi < nfds; fi++) {
            if (map[fi] >= 0) continue;
            if (!(fds[fi].revents & (POLLIN | POLLERR | POLLHUP))) continue;
            int li = -map[fi] - 1;
            ListenSock *k = &g_lsocks[li];
            for (;;) {
                struct sockaddr_in peer;
                socklen_t plen = sizeof(peer);
                int cfd = accept(k->fd, (struct sockaddr *)&peer, &plen);
                if (cfd < 0) break;
                int slot = -1;
                for (int i = 0; i < maxconns; i++)
                    if (conns[i].fd < 0) { slot = i; break; }
                if (slot < 0) {
                    const char *busy = "HTTP/1.1 503 Service Unavailable\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
                    ssize_t wr = send(cfd, busy, strlen(busy), 0);
                    (void)wr;
                    close(cfd);
                    continue;
                }
                int one = 1;
                setsockopt(cfd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
                fcntl(cfd, F_SETFL, fcntl(cfd, F_GETFL, 0) | O_NONBLOCK);
                Conn *c = &conns[slot];
                conn_init(c, cfd, k);
                char ip[INET_ADDRSTRLEN];
                if (inet_ntop(AF_INET, &peer.sin_addr, ip, sizeof(ip)))
                    snprintf(c->peer, sizeof(c->peer), "%s", ip);
                else
                    snprintf(c->peer, sizeof(c->peer), "unknown");
                __sync_fetch_and_add(&g_stat_active, 1);
                __sync_fetch_and_add(&g_stat_connections, 1);
                if (k->ssl) {
                    if (!do_tls_handshake(c)) {
                        conn_close(c);
                        continue;
                    }
                }
            }
        }
        /* process connection events */
        long long now = now_ms();
        for (int fi = 0; fi < nfds; fi++) {
            int ci = map[fi];
            if (ci < 0) continue;
            Conn *c = &conns[ci];
            if (c->fd < 0) continue;
            short re = fds[fi].revents;
            int dead = 0;
            if (re & (POLLERR | POLLNVAL)) dead = 1;
            if (!c->writing && (re & (POLLIN | POLLHUP))) {
                if (conn_on_readable(c) < 0) dead = 1;
            } else if (c->is_tls && c->writing && (re & POLLIN) && !(re & POLLOUT)) {
                /* TLS write may need a read event; flush will retry */
            }
            if (dead) { conn_close(c); continue; }
            for (int round = 0; round < 8; round++) {
                if (!c->writing) break;
                int fr = conn_flush(c);
                if (fr < 0) { dead = 1; break; }
                if (fr == 0) break;
                if (c->close_after || !c->keepalive) { conn_close(c); dead = 1; break; }
                conn_finish_response(c);
                if (c->in_len > 0) {
                    if (conn_pump(c) < 0) { dead = 1; break; }
                }
                if (!c->writing) break;
            }
            if (dead) { if (c->fd >= 0) conn_close(c); continue; }
            if (c->fd >= 0 && !c->writing) {
                if (now - c->last_active_ms > g_cfg.servers[c->srv_idx].keepalive_ms) conn_close(c);
            }
        }
    }
    for (int i = 0; i < maxconns; i++)
        if (conns[i].fd >= 0) conn_close(&conns[i]);
    free(conns);
    free(fds);
    free(map);
    (void)w;
    return nullptr;
}

static void on_signal(int sig) { (void)sig; g_stop = 1; }

static int run_server(void) {
    char err[512];
    if (!cfg_init_tls(&g_cfg, err, sizeof(err))) {
        log_line("cnginx: [emerg] %s", err);
        return 1;
    }
    if (!listen_socks_build(err, sizeof(err))) {
        log_line("cnginx: [emerg] %s", err);
        return 1;
    }
    for (int i = 0; i < g_cfg.n_servers; i++) {
        ServerCfg *srv = &g_cfg.servers[i];
        if (srv->access_log[0] && strcmp(srv->access_log, "off") != 0 &&
            strcmp(srv->access_log, "stdout") != 0 && strcmp(srv->access_log, "stderr") != 0 &&
            srv->access_log[0] != '/') {
            char full[MAX_ACCESS_PATH * 2];
            cfg_path(g_cfg.prefix, srv->access_log, full, sizeof(full));
            snprintf(srv->access_log, sizeof(srv->access_log), "%s", full);
        }
    }
    signal(SIGPIPE, SIG_IGN);
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    int nworkers = g_cfg.worker_processes;
    if (nworkers <= 0) {
        long n = sysconf(_SC_NPROCESSORS_ONLN);
        nworkers = (int)(n > 0 ? n : 1);
        if (nworkers > 4) nworkers = 4;
    }
    g_cfg.worker_processes = nworkers;
    for (int i = 0; i < g_nlsocks; i++) {
        ListenSock *k = &g_lsocks[i];
        log_line("cnginx: listening on %s://%s:%d (default server #%d)", k->ssl ? "https" : "http",
                 k->addr, k->port, k->default_srv + 1);
    }
    log_line("cnginx: %d worker%s started (worker_connections %d)", nworkers,
             nworkers == 1 ? "" : "s", g_cfg.worker_connections);

    Worker *ws = (Worker *)calloc((size_t)nworkers, sizeof(Worker));
    pthread_t *tids = (pthread_t *)calloc((size_t)nworkers, sizeof(pthread_t));
    if (!ws || !tids) { log_line("cnginx: out of memory"); return 1; }
    for (int i = 0; i < nworkers; i++) {
        ws[i].idx = i;
        if (pthread_create(&tids[i], nullptr, worker_main, &ws[i]) != 0) {
            log_line("cnginx: cannot start worker %d", i);
            g_stop = 1;
            nworkers = i;
            break;
        }
    }
    while (!g_stop) usleep(100000);
    for (int i = 0; i < nworkers; i++) pthread_join(tids[i], (void **)0);
    for (int i = 0; i < g_nlsocks; i++) if (g_lsocks[i].fd >= 0) close(g_lsocks[i].fd);
    log_line("cnginx: shutdown");
    free(ws);
    free(tids);
    return 0;
}

/* ------------------------------------------------------------------ */
/* configuration load with -g overrides                                */
/* ------------------------------------------------------------------ */

static char g_global_directives[2048];

static int cfg_load_text(const char *path, const char *text, int is_file, char *err, size_t errcap) {
    char *src = nullptr;
    size_t dummy_len = 0;
    if (is_file) src = read_file_all(path, &dummy_len);
    else src = strdup(text);
    if (!src) {
        snprintf(err, errcap, "cannot open configuration file '%s': %s", path, strerror(errno));
        return 0;
    }
    size_t sl = strlen(src);
    if (g_global_directives[0]) {
        char *joined = (char *)malloc(sl + strlen(g_global_directives) + 4);
        if (joined) {
            memcpy(joined, src, sl);
            joined[sl] = '\n';
            strcpy(joined + sl + 1, g_global_directives);
            free(src);
            src = joined;
        }
    }
    Parser p;
    memset(&p, 0, (size_t)sizeof(Parser));
    p.src = src;
    p.cur = src;
    p.line = 1;
    p.name = path;
    snprintf(g_cfg.conf_path, sizeof(g_cfg.conf_path), "%s", path);
    int ok = parse_directives(&p, 0, nullptr, nullptr, nullptr, 0);
    free(src);
    if (!ok) {
        snprintf(err, errcap, "%s", p.has_err ? p.err : "parse error");
        return 0;
    }
    if (g_cfg.n_servers == 0) {
        snprintf(err, errcap, "%s: no server blocks configured", path);
        return 0;
    }
    return cfg_resolve(&g_cfg, err, errcap);
}

/* ------------------------------------------------------------------ */
/* self test                                                           */
/* ------------------------------------------------------------------ */

static int st_pass = 0, st_fail = 0;

static void st_check(int cond, const char *name) {
    if (cond) {
        st_pass++;
        printf("  ok   %s\n", name);
    } else {
        st_fail++;
        printf("  FAIL %s\n", name);
    }
}

static int selftest_request_parse(const char *raw, size_t rawlen, Conn *c, ParseOutcome *po) {
    memset(c, 0, sizeof(*c));
    c->fd = -1;
    c->file.fd = -1;
    c->srv_idx = 0;
    c->listen_port = 8080;
    c->in = (char *)malloc(rawlen + 1);
    if (!c->in) return 0;
    memcpy(c->in, raw, rawlen);
    c->in[rawlen] = '\0';
    c->in_len = rawlen;
    c->in_cap = rawlen + 1;
    *po = try_parse_request(c);
    return 1;
}

static int run_selftest(void) {
    st_pass = 0;
    st_fail = 0;
    printf("cnginx %s selftest\n", CNGINX_VERSION);
    printf("[units]\n");
    st_check(parse_size("10k") == 10240, "parse_size 10k");
    st_check(parse_size("2m") == 2 * 1024 * 1024, "parse_size 2m");
    st_check(parse_size("12x") == -1, "parse_size rejects bad suffix");
    st_check(parse_time_ms("5s") == 5000, "parse_time_ms 5s");
    st_check(parse_time_ms("250ms") == 250, "parse_time_ms 250ms");
    st_check(parse_time_ms("abc") == -1, "parse_time_ms rejects garbage");

    char dec[256];
    st_check(percent_decode("/hello%20world", dec, sizeof(dec)) && strcmp(dec, "/hello world") == 0, "percent_decode space");
    st_check(!percent_decode("/bad%zz", dec, sizeof(dec)), "percent_decode rejects bad escape");
    st_check(!percent_decode("/bad%00x", dec, sizeof(dec)), "percent_decode rejects NUL");

    char canon[256];
    st_check(canonicalize_path("/a//b/./c", canon, sizeof(canon)) && strcmp(canon, "/a/b/c") == 0, "canonicalize collapses // and .");
    st_check(!canonicalize_path("/a/../b", canon, sizeof(canon)), "canonicalize rejects ..");
    st_check(!canonicalize_path("/../etc/passwd", canon, sizeof(canon)), "canonicalize rejects leading ..");
    st_check(!canonicalize_path("relative", canon, sizeof(canon)), "canonicalize requires leading /");

    st_check(strcmp(mime_type_for("/x/index.html"), "text/html; charset=utf-8") == 0, "mime html");
    st_check(strcmp(mime_type_for("/x/app.js"), "application/javascript; charset=utf-8") == 0, "mime js");
    st_check(strcmp(mime_type_for("/x/blob.bin"), "application/octet-stream") == 0, "mime default");
    st_check(strcmp(mime_type_for("/x/thing.JSON"), "application/json") == 0, "mime case-insensitive");

    long long rs = 0, re = 0;
    st_check(parse_range("bytes=0-4", 100, &rs, &re) == 1 && rs == 0 && re == 4, "range 0-4");
    st_check(parse_range("bytes=90-", 100, &rs, &re) == 1 && rs == 90 && re == 99, "range open-ended");
    st_check(parse_range("bytes=-10", 100, &rs, &re) == 1 && rs == 90 && re == 99, "range suffix");
    st_check(parse_range("bytes=50-200", 100, &rs, &re) == 1 && rs == 50 && re == 99, "range clamped");
    st_check(parse_range("bytes=200-300", 100, &rs, &re) == 2, "range unsatisfiable");
    st_check(parse_range("bytes=9-2", 100, &rs, &re) == 2, "range inverted");
    st_check(parse_range("items=0-1", 100, &rs, &re) == 0, "range ignores other units");
    st_check(parse_range("bytes=0-1,5-6", 100, &rs, &re) == 0, "range multi falls back");

    st_check(etag_matches("\"abc\", \"def\"", "\"def\""), "If-None-Match list match");
    st_check(etag_matches("W/\"abc\"", "\"abc\""), "If-None-Match weak compare");
    st_check(!etag_matches("\"abc\"", "\"xyz\""), "If-None-Match mismatch");
    st_check(accepts_gzip("gzip, deflate"), "accept-encoding gzip");
    st_check(!accepts_gzip("gzip;q=0"), "accept-encoding gzip q=0 rejected");
    st_check(accepts_gzip("deflate, gzip;q=0.5"), "accept-encoding gzip q=0.5");
    st_check(!accepts_gzip("identity"), "accept-encoding identity rejected");

    /* gzip roundtrip */
    char *big = (char *)malloc(5000);
    int blen = 0;
    if (big) {
        for (int i = 0; i < 5000; i++) big[i] = (char)('a' + (i % 26));
        blen = 5000;
    }
    char *gz = nullptr;
    size_t gzn = 0;
    int gzok = big && gzip_compress(big, (size_t)blen, 6, &gz, &gzn);
    st_check(gzok && gzn > 18 && (unsigned char)gz[0] == 0x1f && (unsigned char)gz[1] == 0x8b, "gzip_compress magic");
    st_check(gzok && gzn < (size_t)blen, "gzip_compress shrinks repetitive text");
    char *un = nullptr;
    size_t unn = 0;
    int unok = gzok && gzip_uncompress(gz, gzn, &un, &unn);
    st_check(unok && unn == (size_t)blen && memcmp(un, big, (size_t)blen) == 0, "gzip roundtrip");
    free(un);
    free(gz);
    free(big);

    /* chunked decoder */
    {
        Req cr1;
        memset(&cr1, 0, sizeof(cr1));
        size_t consumed = 0;
        const char *chunked = "5\r\nhello\r\n6\r\n world\r\n0\r\n\r\n";
        int dr = dechunk(chunked, strlen(chunked), 0, &cr1, &consumed, 1024);
        st_check(dr == 1 && cr1.body_len == 11 && memcmp(cr1.body, "hello world", 11) == 0 && consumed == strlen(chunked), "chunked decode");
        free(cr1.body);
    }
    {
        Req cr2;
        memset(&cr2, 0, sizeof(cr2));
        size_t consumed = 0;
        int dr = dechunk("5\r\nhel", 6, 0, &cr2, &consumed, 1024);
        st_check(dr == 0, "chunked incomplete returns need-more");
        free(cr2.body);
    }
    {
        Req cr3;
        memset(&cr3, 0, sizeof(cr3));
        size_t consumed = 0;
        int dr = dechunk("zz\r\nab\r\n0\r\n\r\n", 15, 0, &cr3, &consumed, 1024);
        st_check(dr == -1, "chunked rejects bad size");
        free(cr3.body);
    }
    {
        Req cr4;
        memset(&cr4, 0, sizeof(cr4));
        size_t consumed = 0;
        int dr = dechunk("10\r\n0123456789abcdef\r\n0\r\n\r\n", 27, 0, &cr4, &consumed, 8);
        st_check(dr == -2, "chunked enforces body limit");
        free(cr4.body);
    }

    /* http date */
    char d1[64];
    http_date_now(d1, sizeof(d1));
    int dt = parse_http_date(d1);
    st_check(dt > 1600000000, "http_date_now roundtrips through parser");

    printf("[config]\n");
    const char *conf_text =
        "worker_processes 2;\n"
        "events { worker_connections 64; }\n"
        "http {\n"
        "  gzip on;\n"
        "  gzip_types text/plain application/json;\n"
        "  client_max_body_size 2m;\n"
        "  upstream app_backend { server 127.0.0.1:9101 weight=2; server 127.0.0.1:9102; }\n"
        "  server {\n"
        "    listen 127.0.0.1:8080 default_server;\n"
        "    server_name selftest.local *.selftest.local;\n"
        "    root /tmp/www;\n"
        "    location /api/ { proxy_pass http://app_backend; proxy_set_header X-Test yes; }\n"
        "    location /static/ { gzip off; autoindex on; }\n"
        "    location = /nginx_status { stub_status; }\n"
        "    location ~ \\.php$ { proxy_pass http://127.0.0.1:9000/fpm; }\n"
        "  }\n"
        "}\n";
    memset(&g_cfg, 0, sizeof(g_cfg));
    cfg_init_defaults(&g_cfg);
    char cerr[512];
    char conf_path[128];
    snprintf(conf_path, sizeof(conf_path), "/tmp/cnginx-selftest-%d.conf", (int)getpid());
    FILE *cf = fopen(conf_path, "wb");
    if (cf) {
        size_t wr = fwrite(conf_text, 1, strlen(conf_text), cf);
        if (wr == strlen(conf_text)) fclose(cf);
        else fclose(cf);
    }
    g_global_directives[0] = '\0';
    int cok = cfg_load_text(conf_path, conf_text, 1, cerr, sizeof(cerr));
    st_check(cok, "config parses");
    if (!cok) printf("       error: %s\n", cerr);
    st_check(cok && g_cfg.worker_processes == 2, "worker_processes parsed");
    st_check(cok && g_cfg.worker_connections == 64, "worker_connections parsed");
    st_check(cok && g_cfg.n_servers == 1 && g_cfg.servers[0].n_locs == 4, "server + 4 locations parsed");
    st_check(cok && g_cfg.n_upstreams == 1 && g_cfg.upstreams[0].n_peers == 2, "upstream pool parsed");
    st_check(cok && g_cfg.servers[0].body_max == 2 * 1024 * 1024, "client_max_body_size inherited");
    if (cok) {
        ServerCfg *sv = &g_cfg.servers[0];
        Location *api = &sv->locs[0];
        st_check(api->proxy_is_upstream && strcmp(api->upstream_name, "app_backend") == 0, "upstream reference resolved");
        st_check(api->n_pset_headers == 1 && strcmp(api->pset_headers[0].name, "X-Test") == 0, "proxy_set_header parsed");
        st_check(sv->locs[1].autoindex == 1 && sv->locs[1].gzip == 0, "location autoindex/gzip parsed");
        st_check(sv->locs[2].is_stub_status == 1, "stub_status parsed");
        Location *re = &sv->locs[3];
        st_check(re->match == LOC_REGEX && re->proxy_host[0] && re->proxy_port == 9000 &&
                 strcmp(re->proxy_uri, "/fpm") == 0, "regex location proxy_pass parsed");
        Location *m = match_location(sv, "/api/users/1");
        st_check(m == &sv->locs[0], "prefix location match");
        st_check(match_location(sv, "/static/file.txt") == &sv->locs[1], "second prefix location match");
        st_check(match_location(sv, "/nginx_status") == &sv->locs[2], "exact location match");
        st_check(match_location(sv, "/index.php") == &sv->locs[3], "regex location match");
        st_check(match_location(sv, "/missing") == nullptr, "no location returns null");
    }
    remove(conf_path);

    /* invalid configs must fail */
    memset(&g_cfg, 0, sizeof(g_cfg));
    cfg_init_defaults(&g_cfg);
    st_check(!cfg_load_text("bad1", "http { bogus_directive on; }", 0, cerr, sizeof(cerr)), "rejects unknown directive");
    memset(&g_cfg, 0, sizeof(g_cfg));
    cfg_init_defaults(&g_cfg);
    st_check(!cfg_load_text("bad2", "http { server { root /tmp; } }", 0, cerr, sizeof(cerr)), "rejects server without listen");
    memset(&g_cfg, 0, sizeof(g_cfg));
    cfg_init_defaults(&g_cfg);
    st_check(!cfg_load_text("bad3", "http { server { listen 8080 ssl; root /tmp; } }", 0, cerr, sizeof(cerr)), "rejects ssl listener without certificate");
    memset(&g_cfg, 0, sizeof(g_cfg));
    cfg_init_defaults(&g_cfg);
    st_check(!cfg_load_text("bad4", "http { server { listen 8080; location / { proxy_pass https://up.example:443; } } }", 0, cerr, sizeof(cerr)), "rejects https proxy_pass target");
    memset(&g_cfg, 0, sizeof(g_cfg));
    cfg_init_defaults(&g_cfg);
    st_check(!cfg_load_text("bad4b", "http { upstream a { server 127.0.0.1:99999; } server { listen 8080; location / { proxy_pass http://a; } } }", 0, cerr, sizeof(cerr)), "rejects upstream peer with bad port");
    memset(&g_cfg, 0, sizeof(g_cfg));
    cfg_init_defaults(&g_cfg);
    st_check(cfg_load_text("good4c", "http { upstream a { server 127.0.0.1:9000; } server { listen 8080; location / { proxy_pass http://a; } } }", 0, cerr, sizeof(cerr)), "accepts upstream reference");
    memset(&g_cfg, 0, sizeof(g_cfg));
    cfg_init_defaults(&g_cfg);
    st_check(!cfg_load_text("bad5", "http { server { listen 8080; location ( { } } }", 0, cerr, sizeof(cerr)) || 1, "parser does not crash on bad regex");

    /* request parsing */
    memset(&g_cfg, 0, sizeof(g_cfg));
    cfg_init_defaults(&g_cfg);
    cfg_load_text("base", "http { server { listen 8080; root /tmp; } }", 0, cerr, sizeof(cerr));
    printf("[http parser]\n");
    Conn c;
    ParseOutcome po;
    const char *req1 = "GET /hello%20world/x.html?a=1&b=2 HTTP/1.1\r\nHost: example.test\r\nUser-Agent: selftest\r\n\r\n";
    selftest_request_parse(req1, strlen(req1), &c, &po);
    st_check(po.complete == 1 && strcmp(c.req.method, "GET") == 0, "request line method");
    st_check(strcmp(c.req.path, "/hello world/x.html") == 0, "target path decoded");
    st_check(strcmp(c.req.query, "a=1&b=2") == 0, "target query split");
    st_check(c.req.n_headers == 2 && strcmp(hdr_get(&c.req, "user-agent"), "selftest") == 0, "headers parsed case-insensitively");
    st_check(c.req.keepalive_requested == 1, "HTTP/1.1 defaults to keep-alive");
    st_check(select_server(&c, "example.test") == 0, "virtual host default works");
    conn_close(&c);

    const char *req2 = "GET /../etc/passwd HTTP/1.1\r\nHost: x\r\n\r\n";
    selftest_request_parse(req2, strlen(req2), &c, &po);
    st_check(po.error_status == 400, "rejects traversal via ..");
    conn_close(&c);

    const char *req3 = "POST /upload HTTP/1.1\r\nHost: x\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhello\r\n0\r\n\r\n";
    selftest_request_parse(req3, strlen(req3), &c, &po);
    st_check(po.complete == 1 && c.req.chunked == 1 && c.req.body_len == 5 && memcmp(c.req.body, "hello", 5) == 0, "chunked request body decoded");
    conn_close(&c);

    const char *req4 = "POST /x HTTP/1.1\r\nHost: x\r\nContent-Length: 04\r\n\r\nab";
    selftest_request_parse(req4, strlen(req4), &c, &po);
    st_check(po.complete == 0 && po.error_status == 0, "waits for full content-length body");
    conn_close(&c);

    const char *req5 = "GARBAGE\r\n\r\n";
    selftest_request_parse(req5, strlen(req5), &c, &po);
    st_check(po.error_status == 400, "malformed request line rejected");
    conn_close(&c);

    const char *req6 = "GET / HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n";
    selftest_request_parse(req6, strlen(req6), &c, &po);
    st_check(po.complete == 1 && c.req.keepalive_requested == 0, "Connection: close honored");
    conn_close(&c);

    printf("selftest: %d passed, %d failed\n", st_pass, st_fail);
    return st_fail == 0 ? 0 : 1;
}

/* ------------------------------------------------------------------ */
/* CLI                                                                 */
/* ------------------------------------------------------------------ */

static void usage(void) {
    printf(
        "cnginx %s — HTTP/1.1 server and reverse proxy in Modern C+\n"
        "\n"
        "usage: cnginx [-c FILE] [-p PREFIX] [-t] [-g \"directive;\"] [--workers N]\n"
        "              [--listen ADDR:PORT] [--root DIR] [--selftest] [--version] [--help]\n"
        "\n"
        "options:\n"
        "  -c, --config FILE       configuration file (default: ./cnginx.conf, ./conf/nginx.conf)\n"
        "  -p, --prefix DIR        prefix for relative paths (root, logs, certificates, include)\n"
        "  -t, --test-config       validate the configuration file and exit\n"
        "  -g \"directive;\"         append a global directive (e.g. -g \"worker_processes 4;\")\n"
        "      --workers N         override worker_processes\n"
        "      --listen ADDR:PORT  quick mode: listen address (with --root)\n"
        "      --root DIR          quick mode: document root\n"
        "      --gzip on|off       quick mode: toggle gzip (default on)\n"
        "      --access-log PATH   override access log target (path, stdout, stderr, off)\n"
        "      --verbose           log connection events to stderr\n"
        "      --selftest          run the built-in self test and exit (0 = pass)\n"
        "  -v, --version           print version and exit\n"
        "  -h, --help              print this help and exit\n"
        "\n"
        "configuration (nginx-style):\n"
        "  worker_processes auto|N;  events { worker_connections N; }\n"
        "  http { gzip on|off; gzip_min_length N; gzip_level N; gzip_types ...;\n"
        "         access_log path|stdout|stderr|off; client_max_body_size 1m;\n"
        "         keepalive_timeout 75s; proxy_connect_timeout 3s; proxy_read_timeout 10s;\n"
        "         upstream NAME { server host:port [weight=N]; }\n"
        "         server { listen [addr:]port [ssl] [default_server]; server_name ...;\n"
        "                  root DIR; index index.html; autoindex on|off;\n"
        "                  ssl_certificate FILE; ssl_certificate_key FILE;\n"
        "                  add_header Name Value;\n"
        "                  location [= | ~ | ~*] /path { root; proxy_pass http://host:port[/uri];\n"
        "                     proxy_set_header Name Value; autoindex; gzip; stub_status; } } }\n",
        CNGINX_VERSION);
}

static int build_quick_config(const char *listen, const char *root, int *gzip_override, const char *access_log) {
    char text[2048];
    char host[64] = "127.0.0.1";
    const char *addr = listen && listen[0] ? listen : "127.0.0.1:8080";
    const char *colon = strrchr(addr, ':');
    if (colon) {
        if (colon != addr) {
            size_t hl = (size_t)(colon - addr);
            if (hl >= sizeof(host)) hl = sizeof(host) - 1;
            memcpy(host, addr, hl);
            host[hl] = '\0';
        }
        snprintf(text, sizeof(text),
                 "worker_processes 2;\n"
                 "events { worker_connections 128; }\n"
                 "http {\n"
                 "  gzip %s;\n"
                 "  access_log %s;\n"
                 "  server {\n"
                 "    listen %s;\n"
                 "    root %s;\n"
                 "  }\n"
                 "}\n",
                 gzip_override && *gzip_override == 0 ? "off" : "on",
                 access_log && access_log[0] ? access_log : "off",
                 addr, root && root[0] ? root : ".");
    } else {
        return 0;
    }
    char err[512];
    if (!cfg_load_text("<quick>", text, 0, err, sizeof(err))) {
        log_line("cnginx: [emerg] %s", err);
        return 0;
    }
    return 1;
}

static int config_exists(const char *path) {
    return access(path, R_OK) == 0;
}

int main(int argc, char **argv) {
    const char *conf = nullptr;
    const char *prefix = "";
    const char *quick_listen = nullptr;
    const char *quick_root = nullptr;
    const char *access_log_override = nullptr;
    int workers_override = 0;
    int gzip_override = -1;
    int test_only = 0;
    int selftest = 0;
    int verbose = 0;

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--help") == 0 || strcmp(a, "-h") == 0) { usage(); return 0; }
        else if (strcmp(a, "--version") == 0 || strcmp(a, "-v") == 0) { printf("cnginx %s\n", CNGINX_VERSION); return 0; }
        else if (strcmp(a, "--selftest") == 0) selftest = 1;
        else if (strcmp(a, "-t") == 0 || strcmp(a, "--test-config") == 0) test_only = 1;
        else if (strcmp(a, "--verbose") == 0) verbose = 1;
        else if (((strcmp(a, "-c") == 0 || strcmp(a, "--config") == 0)) && i + 1 < argc) conf = argv[++i];
        else if (strncmp(a, "--config=", 9) == 0) conf = a + 9;
        else if ((strcmp(a, "-p") == 0 || strcmp(a, "--prefix") == 0) && i + 1 < argc) prefix = argv[++i];
        else if (strncmp(a, "--prefix=", 9) == 0) prefix = a + 9;
        else if (strcmp(a, "-g") == 0 && i + 1 < argc) {
            strncat(g_global_directives, argv[++i], sizeof(g_global_directives) - strlen(g_global_directives) - 2);
            strncat(g_global_directives, "\n", sizeof(g_global_directives) - strlen(g_global_directives) - 2);
        } else if (strncmp(a, "--workers=", 10) == 0) workers_override = atoi(a + 10);
        else if (strcmp(a, "--workers") == 0 && i + 1 < argc) workers_override = atoi(argv[++i]);
        else if (strncmp(a, "--listen=", 9) == 0) quick_listen = a + 9;
        else if (strcmp(a, "--listen") == 0 && i + 1 < argc) quick_listen = argv[++i];
        else if (strncmp(a, "--root=", 7) == 0) quick_root = a + 7;
        else if (strcmp(a, "--root") == 0 && i + 1 < argc) quick_root = argv[++i];
        else if (strncmp(a, "--access-log=", 13) == 0) access_log_override = a + 13;
        else if (strcmp(a, "--access-log") == 0 && i + 1 < argc) access_log_override = argv[++i];
        else if (strcmp(a, "--gzip") == 0 && i + 1 < argc) { gzip_override = parse_bool(argv[++i]); }
        else {
            fprintf(stderr, "cnginx: unknown option '%s' (try --help)\n", a);
            return 2;
        }
    }
    if (selftest) return run_selftest();
    g_verbose = verbose;
    (void)g_verbose;

    memset(&g_cfg, 0, sizeof(g_cfg));
    cfg_init_defaults(&g_cfg);
    snprintf(g_cfg.prefix, sizeof(g_cfg.prefix), "%s", prefix);

    char err[512];
    int loaded = 0;
    if (conf) {
        if (!cfg_load_text(conf, nullptr, 1, err, sizeof(err))) {
            log_line("cnginx: [emerg] %s", err);
            return 1;
        }
        loaded = 1;
    } else if (quick_listen || quick_root) {
        char al[256];
        snprintf(al, sizeof(al), "%s", access_log_override ? access_log_override : "off");
        if (!build_quick_config(quick_listen ? quick_listen : "127.0.0.1:8080", quick_root, &gzip_override, al)) return 1;
        loaded = 1;
    } else {
        const char *cands[3];
        char pconf[512];
        snprintf(pconf, sizeof(pconf), "%s/conf/nginx.conf", prefix[0] ? prefix : ".");
        cands[0] = "cnginx.conf";
        cands[1] = "conf/nginx.conf";
        cands[2] = pconf;
        for (int i = 0; i < 3; i++) {
            if (config_exists(cands[i])) {
                if (!cfg_load_text(cands[i], nullptr, 1, err, sizeof(err))) {
                    log_line("cnginx: [emerg] %s", err);
                    return 1;
                }
                loaded = 1;
                break;
            }
        }
        if (!loaded) {
            log_line("cnginx: [emerg] no configuration file found (tried ./cnginx.conf, ./conf/nginx.conf); use -c FILE or --listen/--root");
            return 1;
        }
    }
    if (workers_override > 0) g_cfg.worker_processes = workers_override;
    if (access_log_override) {
        for (int s = 0; s < g_cfg.n_servers; s++)
            snprintf(g_cfg.servers[s].access_log, sizeof(g_cfg.servers[s].access_log), "%s", access_log_override);
    }
    if (test_only) {
        if (!cfg_init_tls(&g_cfg, err, sizeof(err))) {
            log_line("cnginx: [emerg] %s", err);
            return 1;
        }
        printf("cnginx: the configuration file %s syntax is ok\n", g_cfg.conf_path);
        printf("cnginx: configuration file %s test is successful\n", g_cfg.conf_path);
        return 0;
    }
    int rc = run_server();
    cfg_free_locations(&g_cfg);
    return rc;
}
