/* fc_net.cp — networking module for cplus-browser (C+ port of Falco net/).
 *
 * Implements the frozen contract in include/fc_net.hp:
 *   - HTTP/1.1 GET over POSIX sockets + OpenSSL TLS 1.2/1.3
 *   - redirects (301/302/303/307/308, up to max_redirects)
 *   - Content-Length, chunked transfer encoding, close-delimited bodies
 *   - gzip / deflate (zlib and raw) / brotli content decoding (zlib + brotli)
 *   - cookies (RFC 6265 subset), URL parsing and RFC 3986 reference resolution
 *   - file:// and data: URLs, local file reader, in-memory GET cache
 *
 * Error codes returned by fc_net_fetch (and the helper entry points):
 *   0  ok
 *   1  invalid argument / out of memory
 *   2  malformed URL
 *   3  unsupported scheme
 *   4  host resolution failed
 *   5  connect failed
 *   6  TLS handshake or certificate verification failed
 *   7  timeout
 *   8  socket read/write failure
 *   9  malformed HTTP response
 *  10  local file read failed
 *  11  decompression failed
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdint.h>
#include <stdarg.h>
#include <ctype.h>
#include <errno.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <netdb.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <poll.h>
#include <openssl/ssl.h>
#include <openssl/err.h>
#include <openssl/x509v3.h>
#include <zlib.h>
#include <brotli/decode.h>
#include "cplus/cplus.h"
#include "../include/fc_net.hp"
#include "fc_net_ext.hp"

static void *fc_net_mem_alloc(size_t n) { return malloc(n); }
static void *fc_net_mem_calloc(size_t n, size_t size) { return calloc(n, size); }
static void *fc_net_mem_realloc(void *p, size_t n) { return realloc(p, n); }
static void fc_net_mem_free(void *p) { free(p); }

/* One-shot request override used by fc_net_fetch_method (form POST). */
static const char * CPLUS_NULLABLE g_fc_req_method = NULL;
static const unsigned char * CPLUS_NULLABLE g_fc_req_body = NULL;
static uint32_t g_fc_req_body_len = 0u;
static int g_fc_req_first = 0;

#define FC_NET_OK 0
#define FC_NET_ERR_ARG 1
#define FC_NET_ERR_URL 2
#define FC_NET_ERR_SCHEME 3
#define FC_NET_ERR_RESOLVE 4
#define FC_NET_ERR_CONNECT 5
#define FC_NET_ERR_TLS 6
#define FC_NET_ERR_TIMEOUT 7
#define FC_NET_ERR_IO 8
#define FC_NET_ERR_PROTOCOL 9
#define FC_NET_ERR_FILE 10
#define FC_NET_ERR_INFLATE 11

#define FC_NET_DEFAULT_TIMEOUT_MS 15000
#define FC_NET_DEFAULT_MAX_REDIRECTS 10
#define FC_NET_MAX_HEADER_LINE 32768
#define FC_NET_MAX_HEADERS 512
#define FC_NET_MAX_RESPONSE_BODY ((size_t)512u * 1024u * 1024u)

static const char FC_NET_DEFAULT_UA[] =
    "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 "
    "(KHTML, like Gecko) Chrome/120.0.0.0 Safari/537.36";

#ifdef MSG_NOSIGNAL
#define FC_NET_SEND_FLAGS MSG_NOSIGNAL
#else
#define FC_NET_SEND_FLAGS 0
#endif

/* ------------------------------------------------------------------ */
/* Small utilities                                                     */
/* ------------------------------------------------------------------ */

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1000000.0;
}

static char * CPLUS_NULLABLE xstrdup(const char *s) {
    size_t n;
    char *p;
    if (!s) return NULL;
    n = strlen(s) + 1;
    p = (char *)malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

static void copy_str(char *dst, size_t dstsz, const char *src) {
    if (dstsz == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    strncpy(dst, src, dstsz - 1);
    dst[dstsz - 1] = '\0';
}

static void lower_str(char *s) {
    while (*s) {
        *((unsigned char *)s) = (unsigned char)tolower((unsigned char)*s);
        s++;
    }
}

static int ci_eq(const char *a, const char *b) {
    if (!a || !b) return 0;
    return strcasecmp(a, b) == 0;
}

static int ci_starts(const char *s, const char *prefix) {
    size_t n;
    if (!s || !prefix) return 0;
    n = strlen(prefix);
    return strncasecmp(s, prefix, n) == 0;
}

/* Case-insensitive token test inside a header value ("close", "chunked"). */
static int has_token(const char *value, const char *token) {
    size_t tl = strlen(token);
    const char *p = value;
    while (p && *p) {
        while (*p == ' ' || *p == '\t' || *p == ',') p++;
        if (*p == '\0') break;
        const char *e = p;
        size_t l = 0;
        while (*e && *e != ',' && *e != ';' && *e != ' ' && *e != '\t') { e++; l++; }
        if (l == tl && strncasecmp(p, token, tl) == 0) return 1;
        p = e;
        while (*p && *p != ',') p++;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Growable byte buffer                                                */
/* ------------------------------------------------------------------ */

class FCNetBuf {
    unsigned char *data;
    size_t n;
    size_t cap;

    FCNetBuf(void) {
        this->data = NULL;
        this->n = 0;
        this->cap = 0;
    }

    void init(void) {
        this->data = NULL;
        this->n = 0;
        this->cap = 0;
    }

    int reserve(size_t extra) {
        size_t need, ncap;
        unsigned char *nd;
        if (extra > (size_t)-1 - this->n - 2) return -1;
        need = this->n + extra + 1;
        if (need <= this->cap) return 0;
        ncap = this->cap ? this->cap : 256;
        while (ncap < need) {
            if (ncap > ((size_t)-1) / 2) { ncap = need; break; }
            ncap *= 2;
        }
        nd = (unsigned char *)fc_net_mem_realloc(this->data, ncap);
        if (!nd) return -1;
        this->data = nd;
        this->cap = ncap;
        return 0;
    }

    int append(const void *p, size_t n) {
        if (this->reserve(n) != 0) return -1;
        if (n) memcpy(this->data + this->n, p, n);
        this->n += n;
        this->data[this->n] = '\0';
        return 0;
    }

    int puts(const char *s) { return this->append(s, strlen(s)); }

    int putc(int ch) {
        unsigned char c = (unsigned char)ch;
        return this->append(&c, 1);
    }

    int printf(const char *fmt, ...) {
        char tmp[512];
        va_list ap;
        int n;
        va_start(ap, fmt);
        n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
        va_end(ap);
        if (n < 0) return -1;
        if ((size_t)n >= sizeof(tmp)) {
            char *big = (char *)fc_net_mem_alloc((size_t)n + 1);
            if (!big) return -1;
            va_start(ap, fmt);
            vsnprintf(big, (size_t)n + 1, fmt, ap);
            va_end(ap);
            {
                int rc = this->append(big, (size_t)n);
                fc_net_mem_free(big);
                return rc;
            }
        }
        return this->append(tmp, (size_t)n);
    }

    void reset(void) { this->n = 0; if (this->data) this->data[0] = '\0'; }

    void drop(void) {
        fc_net_mem_free(this->data);
        this->data = NULL;
        this->n = 0;
        this->cap = 0;
    }

    unsigned char *detach(void) {
        unsigned char *p = this->data;
        this->data = NULL;
        this->n = 0;
        this->cap = 0;
        return p;
    }
};

/* ------------------------------------------------------------------ */
/* URL parsing and RFC 3986 reference resolution                       */
/* ------------------------------------------------------------------ */

typedef struct fc_url_parts {
    char scheme[16];
    char host[256];
    int port;
    int is_tls;
    char path[4096]; /* request target: path + query, fragment dropped */
} fc_url_parts;

static int parse_port(const char *s, size_t len) {
    long v = 0;
    size_t i;
    if (len == 0 || len > 5) return -1;
    for (i = 0; i < len; i++) {
        if (s[i] < '0' || s[i] > '9') return -1;
        v = v * 10 + (s[i] - '0');
    }
    if (v < 1 || v > 65535) return -1;
    return (int)v;
}

static int url_has_scheme(const char *s) {
    const char *p;
    if (!s || !isalpha((unsigned char)s[0])) return 0;
    for (p = s + 1; *p; p++) {
        if (*p == ':') return 1;
        if (!(isalnum((unsigned char)*p) || *p == '+' || *p == '-' || *p == '.'))
            return 0;
    }
    return 0;
}

/* Percent-encode bytes in a request target that cannot appear raw. */
static int url_path_encode(const char *in, char *out, size_t cap) {
    static const char hex[] = "0123456789ABCDEF";
    size_t o = 0;
    const unsigned char *p = (const unsigned char *)in;
    for (; *p; p++) {
        unsigned char c = *p;
        int safe = (c > 0x20 && c < 0x7f && c != '"' && c != '#' && c != '<' &&
                    c != '>' && c != '\\' && c != '^' && c != '`' && c != '{' &&
                    c != '|' && c != '}');
        if (safe) {
            if (o + 2 > cap) return -1;
            out[o++] = (char)c;
        } else {
            if (o + 4 > cap) return -1;
            out[o++] = '%';
            out[o++] = hex[c >> 4];
            out[o++] = hex[c & 15];
        }
    }
    out[o] = '\0';
    return 0;
}

static int percent_decode(const char *in, size_t len, char *out, size_t cap,
                          size_t *out_len) {
    size_t i = 0, o = 0;
    while (i < len) {
        if (in[i] == '%' && i + 2 < len && isxdigit((unsigned char)in[i + 1]) &&
            isxdigit((unsigned char)in[i + 2])) {
            int hi = tolower((unsigned char)in[i + 1]);
            int lo = tolower((unsigned char)in[i + 2]);
            unsigned v = (unsigned)((hi >= 'a' ? hi - 'a' + 10 : hi - '0') * 16 +
                                    (lo >= 'a' ? lo - 'a' + 10 : lo - '0'));
            if (o + 1 >= cap) return -1;
            out[o++] = (char)(unsigned char)v;
            i += 3;
        } else {
            if (o + 1 >= cap) return -1;
            out[o++] = in[i++];
        }
    }
    out[o] = '\0';
    if (out_len) *out_len = o;
    return 0;
}

/* Parse an http/https URL into scheme, host, port and request target. */
static int fc_url_parse(const char *url, fc_url_parts *out) {
    const char *p, *auth_end, *host_start, *host_end;
    if (!out) return FC_NET_ERR_URL;
    memset(out, 0, sizeof(*out));
    if (!url || !*url) return FC_NET_ERR_URL;
    for (p = url; *p; p++) {
        if ((unsigned char)*p <= 0x20 || (unsigned char)*p == 0x7f)
            return FC_NET_ERR_URL;
    }
    p = strstr(url, "://");
    if (!p) return FC_NET_ERR_URL;
    {
        size_t sl = (size_t)(p - url);
        if (sl == 0 || sl >= sizeof(out->scheme)) return FC_NET_ERR_URL;
        memcpy(out->scheme, url, sl);
        out->scheme[sl] = '\0';
        lower_str(out->scheme);
    }
    if (strcmp(out->scheme, "http") != 0 && strcmp(out->scheme, "https") != 0)
        return FC_NET_ERR_SCHEME;
    out->is_tls = strcmp(out->scheme, "https") == 0;
    out->port = out->is_tls ? 443 : 80;

    p += 3;
    auth_end = p;
    while (*auth_end && *auth_end != '/' && *auth_end != '?' && *auth_end != '#')
        auth_end++;
    if (auth_end == p) return FC_NET_ERR_URL;

    host_start = p;
    {
        const char *q;
        const char * CPLUS_NULLABLE at = NULL;
        for (q = p; q < auth_end; q++) if (*q == '@') at = q;
        if (at) host_start = at + 1;
    }
    if (host_start >= auth_end) return FC_NET_ERR_URL;

    if (*host_start == '[') {
        host_end = memchr(host_start, ']', (size_t)(auth_end - host_start));
        if (!host_end) return FC_NET_ERR_URL;
        {
            size_t hl = (size_t)(host_end - host_start - 1);
            if (hl == 0 || hl >= sizeof(out->host)) return FC_NET_ERR_URL;
            memcpy(out->host, host_start + 1, hl);
            out->host[hl] = '\0';
        }
        if (host_end + 1 < auth_end) {
            int prt;
            if (host_end[1] != ':') return FC_NET_ERR_URL;
            prt = parse_port(host_end + 2, (size_t)(auth_end - host_end - 2));
            if (prt < 0) return FC_NET_ERR_URL;
            out->port = prt;
        }
    } else {
        const char *colon = memchr(host_start, ':', (size_t)(auth_end - host_start));
        host_end = colon ? colon : auth_end;
        {
            size_t hl = (size_t)(host_end - host_start);
            if (hl == 0 || hl >= sizeof(out->host)) return FC_NET_ERR_URL;
            memcpy(out->host, host_start, hl);
            out->host[hl] = '\0';
        }
        if (colon) {
            int prt = parse_port(colon + 1, (size_t)(auth_end - colon - 1));
            if (prt < 0) return FC_NET_ERR_URL;
            out->port = prt;
        }
    }
    lower_str(out->host);

    if (*auth_end == '\0' || *auth_end == '#') {
        copy_str(out->path, sizeof(out->path), "/");
    } else if (*auth_end == '?') {
        const char *e = auth_end;
        size_t tl, o = 0;
        while (*e && *e != '#') e++;
        tl = (size_t)(e - auth_end);
        if (tl + 2 > sizeof(out->path)) return FC_NET_ERR_URL;
        out->path[o++] = '/';
        memcpy(out->path + o, auth_end, tl);
        out->path[tl + 1] = '\0';
    } else {
        const char *e = auth_end;
        size_t pl;
        while (*e && *e != '#') e++;
        pl = (size_t)(e - auth_end);
        if (pl >= sizeof(out->path)) return FC_NET_ERR_URL;
        memcpy(out->path, auth_end, pl);
        out->path[pl] = '\0';
    }
    if (out->path[0] != '/') return FC_NET_ERR_URL;
    return FC_NET_OK;
}

/* Remove "." and ".." segments from an absolute path (RFC 3986 5.2.4). */
static int normalize_path(const char *in, char *out, size_t outsz) {
    const char *segs[256];
    size_t lens[256];
    int n = 0;
    const char *p = in;
    size_t o = 0, ilen = strlen(in);
    int ends_dir = 0;
    if (ilen > 0) {
        if (in[ilen - 1] == '/') ends_dir = 1;
        if (ilen >= 2 && strcmp(in + ilen - 2, "/.") == 0) ends_dir = 1;
        if (ilen >= 3 && strcmp(in + ilen - 3, "/..") == 0) ends_dir = 1;
    }
    while (*p) {
        const char *e;
        while (*p == '/') p++;
        if (*p == '\0') break;
        e = p;
        while (*e && *e != '/') e++;
        if ((size_t)(e - p) == 1 && p[0] == '.') {
            /* skip */
        } else if ((size_t)(e - p) == 2 && p[0] == '.' && p[1] == '.') {
            if (n > 0) n--;
        } else if (n < 256) {
            segs[n] = p;
            lens[n] = (size_t)(e - p);
            n++;
        }
        p = e;
    }
    if (outsz < 2) { if (outsz) out[0] = '\0'; return -1; }
    out[0] = '/';
    o = 1;
    for (int i = 0; i < n; i++) {
        size_t need = lens[i] + 2;
        if (o + need >= outsz) { out[o] = '\0'; return -1; }
        if (i > 0) out[o++] = '/';
        memcpy(out + o, segs[i], lens[i]);
        o += lens[i];
    }
    if (ends_dir && o > 1 && o + 1 < outsz) out[o++] = '/';
    out[o] = '\0';
    return 0;
}

/* Normalize the dot-segments of "prefix/path?query#frag" where `prefix` is
 * scheme://authority and `rest` starts with '/', '?' or '#' or is empty. */
static int normalize_url_rest(const char *prefix, const char *rest, char *out,
                              uint32_t cap) {
    char path[4096];
    char npath[4096];
    char tail[4096];
    const char *e;
    size_t plen, tlen, pre = strlen(prefix);
    if (!rest || !*rest) {
        if (pre + 2 > cap) return -1;
        snprintf(out, cap, "%s/", prefix);
        return 0;
    }
    e = rest;
    while (*e && *e != '?' && *e != '#') e++;
    plen = (size_t)(e - rest);
    if (plen >= sizeof(path)) return -1;
    memcpy(path, rest, plen);
    path[plen] = '\0';
    tlen = strlen(e);
    if (tlen >= sizeof(tail)) return -1;
    memcpy(tail, e, tlen + 1);
    if (plen == 0) {
        if (pre + 2 > cap) return -1;
        snprintf(out, cap, "%s/%s", prefix, tail);
        return 0;
    }
    if (normalize_path(path, npath, sizeof(npath)) != 0) return -1;
    if (pre + strlen(npath) + tlen + 1 > cap) return -1;
    snprintf(out, cap, "%s%s%s", prefix, npath, tail);
    return 0;
}

int fc_net_resolve_url(const char *base, const char *rel, char *out, uint32_t cap) {
    const char *bs, *auth_end;
    size_t prefix_len;
    if (!out || cap == 0) return -1;
    out[0] = '\0';
    if (!rel) return -1;
    if (!base) base = "";

    /* Reference with its own scheme. */
    if (url_has_scheme(rel)) {
        const char *sep = strstr(rel, "://");
        if (sep) {
            char prefix[1024];
            const char *ra = sep + 3;
            const char *re = ra;
            size_t plen = 0;
            while (*re && *re != '/' && *re != '?' && *re != '#') { re++; plen++; }
            plen += (size_t)(sep - rel) + 3;
            if (plen >= sizeof(prefix)) return -1;
            memcpy(prefix, rel, plen);
            prefix[plen] = '\0';
            return normalize_url_rest(prefix, re, out, cap);
        }
        if (strlen(rel) + 1 > cap) return -1;
        strcpy(out, rel);
        return 0;
    }

    bs = strstr(base, "://");
    if (!bs) {
        if (*rel) {
            if (strlen(rel) + 1 > cap) return -1;
            strcpy(out, rel);
            return 0;
        }
        if (strlen(base) + 1 > cap) return -1;
        strcpy(out, base);
        return 0;
    }

    auth_end = bs + 3;
    while (*auth_end && *auth_end != '/' && *auth_end != '?' && *auth_end != '#')
        auth_end++;
    prefix_len = (size_t)(auth_end - base);

    if (*rel == '\0') {
        /* Same document, drop the base fragment. */
        const char *h = strchr(base, '#');
        size_t n = h ? (size_t)(h - base) : strlen(base);
        if (n + 1 > cap) return -1;
        memcpy(out, base, n);
        out[n] = '\0';
        return 0;
    }

    if (rel[0] == '/' && rel[1] == '/') {
        /* Protocol-relative reference. */
        char prefix[1024];
        char schemepart[32];
        const char *ra = rel + 2;
        const char *ra_end = ra;
        size_t sl = (size_t)(bs - base) + 1;
        if (sl >= sizeof(schemepart)) return -1;
        memcpy(schemepart, base, sl);
        schemepart[sl] = '\0'; /* "http:" */
        while (*ra_end && *ra_end != '/' && *ra_end != '?' && *ra_end != '#')
            ra_end++;
        if (sl + (size_t)(ra_end - rel) + 1 > sizeof(prefix)) return -1;
        snprintf(prefix, sizeof(prefix), "%s%.*s", schemepart,
                 (int)(ra_end - rel), rel);
        return normalize_url_rest(prefix, ra_end, out, cap);
    }

    {
        char prefix[1024];
        if (prefix_len + 1 > sizeof(prefix)) return -1;
        memcpy(prefix, base, prefix_len);
        prefix[prefix_len] = '\0';

        if (rel[0] == '#') {
            const char *h = strchr(base, '#');
            size_t n = h ? (size_t)(h - base) : strlen(base);
            if (n + strlen(rel) + 1 > cap) return -1;
            memcpy(out, base, n);
            strcpy(out + n, rel);
            return 0;
        }
        if (rel[0] == '?') {
            const char *pe = auth_end;
            size_t pl, tl;
            while (*pe && *pe != '?' && *pe != '#') pe++;
            pl = (size_t)(pe - auth_end);
            tl = strlen(rel);
            if (prefix_len + pl + tl + 2 > cap) return -1;
            memcpy(out, prefix, prefix_len);
            memcpy(out + prefix_len, auth_end, pl);
            memcpy(out + prefix_len + pl, rel, tl);
            out[prefix_len + pl + tl] = '\0';
            return 0;
        }
        if (rel[0] == '/') {
            if (normalize_url_rest(prefix, rel, out, cap) != 0) return -1;
            return 0;
        }
        /* Relative path: merge with the base directory. */
        {
            const char *pe = auth_end;
            const char * CPLUS_NULLABLE slash;
            char dir[4096];
            char merged[8192];
            size_t dp, rel_len, tail_len;
            while (*pe && *pe != '?' && *pe != '#') pe++;
            slash = NULL;
            for (const char *q = auth_end; q < pe; q++) if (*q == '/') slash = q;
            if (slash) dp = (size_t)(slash - auth_end) + 1;
            else { dir[0] = '/'; dp = 1; }
            if (slash) {
                if (dp >= sizeof(dir)) return -1;
                memcpy(dir, auth_end, dp);
            }
            if (dp + strlen(rel) + 1 > sizeof(merged)) return -1;
            memcpy(merged, dir, dp);
            strcpy(merged + dp, rel);
            {
                const char *qe = merged;
                rel_len = 0;
                while (*qe && *qe != '?' && *qe != '#') { qe++; rel_len++; }
                tail_len = strlen(qe);
                {
                    char relpath[8192];
                    char npath[8192];
                    if (rel_len >= sizeof(relpath)) return -1;
                    memcpy(relpath, merged, rel_len);
                    relpath[rel_len] = '\0';
                    if (normalize_path(relpath, npath, sizeof(npath)) != 0) return -1;
                    if (prefix_len + strlen(npath) + tail_len + 1 > cap) return -1;
                    snprintf(out, cap, "%s%s%s", prefix, npath, qe);
                    return 0;
                }
            }
        }
    }
}

int fc_net_is_url(const char *s) {
    if (!s) return 0;
    if (ci_starts(s, "http://") || ci_starts(s, "https://")) return 1;
    if (ci_starts(s, "ws://") || ci_starts(s, "wss://")) return 1;
    if (ci_starts(s, "file://")) return 1;
    if (ci_starts(s, "data:")) return 1;
    return 0;
}

/* ------------------------------------------------------------------ */
/* Local file helpers and content-type sniffing                        */
/* ------------------------------------------------------------------ */

int fc_net_read_file(const char *path, unsigned char **out, uint32_t *out_len) {
    FILE *f;
    FCNetBuf b;
    unsigned char tmp[8192];
    size_t n;
    int fail = 0;
    if (!out || !out_len) return FC_NET_ERR_ARG;
    *out = NULL;
    *out_len = 0;
    if (!path || !*path) return FC_NET_ERR_ARG;
    f = fopen(path, "rb");
    if (!f) return FC_NET_ERR_FILE;
    b.init();
    for (;;) {
        n = fread(tmp, 1, sizeof(tmp), f);
        if (n > 0 && b.append( tmp, n) != 0) { fail = 1; break; }
        if (n == 0) break;
    }
    if (ferror(f)) fail = 1;
    fclose(f);
    if (fail) { b.drop(); return FC_NET_ERR_FILE; }
    if (b.n > 0xFFFFFFFFu) { b.drop(); return FC_NET_ERR_ARG; }
    {
        uint32_t nread = (uint32_t)b.n;
        unsigned char *p = b.detach();
        if (!p) {
            p = (unsigned char *)calloc(1, 1);
            if (!p) return FC_NET_ERR_ARG;
        }
        *out = p;
        *out_len = nread;
    }
    return FC_NET_OK;
}

static const char *sniff_content_type(const unsigned char *bytes, size_t len) {
    if (!bytes) return "application/octet-stream";
    if (len >= 4 && bytes[0] == 0x89 && bytes[1] == 'P' && bytes[2] == 'N' && bytes[3] == 'G')
        return "image/png";
    if (len >= 3 && bytes[0] == 0xFF && bytes[1] == 0xD8 && bytes[2] == 0xFF)
        return "image/jpeg";
    if (len >= 6 && (memcmp(bytes, "GIF87a", 6) == 0 || memcmp(bytes, "GIF89a", 6) == 0))
        return "image/gif";
    if (len >= 12 && memcmp(bytes, "RIFF", 4) == 0 && memcmp(bytes + 8, "WEBP", 4) == 0)
        return "image/webp";
    if (len >= 2 && bytes[0] == 'B' && bytes[1] == 'M') return "image/bmp";
    if (len >= 5 && memcmp(bytes, "<?xml", 5) == 0) return "image/svg+xml";
    if (len >= 4 && memcmp(bytes, "<svg", 4) == 0) return "image/svg+xml";
    if (len >= 9 && strncasecmp((const char *)bytes, "<!DOCTYPE", 9) == 0)
        return "text/html";
    if (len >= 5 && strncasecmp((const char *)bytes, "<html", 5) == 0)
        return "text/html";
    if (len >= 1 && (bytes[0] == '{' || bytes[0] == '[')) return "application/json";
    return "application/octet-stream";
}

static const char * CPLUS_NULLABLE content_type_for_path(const char *path) {
    const char *dot = strrchr(path, '.');
    if (!dot) return NULL;
    dot++;
    if (ci_eq(dot, "html") || ci_eq(dot, "htm")) return "text/html";
    if (ci_eq(dot, "css")) return "text/css";
    if (ci_eq(dot, "js") || ci_eq(dot, "mjs")) return "text/javascript";
    if (ci_eq(dot, "json")) return "application/json";
    if (ci_eq(dot, "txt")) return "text/plain";
    if (ci_eq(dot, "xml")) return "application/xml";
    if (ci_eq(dot, "svg")) return "image/svg+xml";
    if (ci_eq(dot, "png")) return "image/png";
    if (ci_eq(dot, "jpg") || ci_eq(dot, "jpeg")) return "image/jpeg";
    if (ci_eq(dot, "gif")) return "image/gif";
    if (ci_eq(dot, "webp")) return "image/webp";
    if (ci_eq(dot, "ico")) return "image/x-icon";
    if (ci_eq(dot, "bmp")) return "image/bmp";
    return NULL;
}

/* ------------------------------------------------------------------ */
/* Decompression: gzip / deflate / brotli                              */
/* ------------------------------------------------------------------ */

static int inflate_with(const unsigned char *src, size_t len, int wbits,
                        unsigned char **out, uint32_t *out_len) {
    z_stream zs;
    FCNetBuf b;
    int rc;
    memset(&zs, 0, sizeof(zs));
    if (inflateInit2(&zs, wbits) != Z_OK) return -1;
    b.init();
    zs.next_in = (Bytef *)src;
    zs.avail_in = (uInt)len;
    for (;;) {
        unsigned char tmp[32768];
        size_t have;
        zs.next_out = tmp;
        zs.avail_out = (uInt)sizeof(tmp);
        rc = inflate(&zs, Z_NO_FLUSH);
        have = sizeof(tmp) - zs.avail_out;
        if (have && b.append( tmp, have) != 0) { rc = Z_MEM_ERROR; break; }
        if (rc == Z_STREAM_END) break;
        if (rc != Z_OK) break;
        if (zs.avail_in == 0 && have == 0) break;
    }
    inflateEnd(&zs);
    if (rc != Z_STREAM_END) {
        b.drop();
        return -1;
    }
    if (b.n > 0xFFFFFFFFu) { b.drop(); return -1; }
    {
        uint32_t n = (uint32_t)b.n;
        unsigned char *p = b.detach();
        if (!p) {
            p = (unsigned char *)calloc(1, 1);
            if (!p) return -1;
        }
        *out = p;
        *out_len = n;
    }
    return 0;
}

int fc_net_inflate_gzip(const unsigned char *in, uint32_t in_len,
                        unsigned char **out, uint32_t *out_len) {
    if (!in || !out || !out_len) return -1;
    *out = NULL;
    *out_len = 0;
    return inflate_with(in, (size_t)in_len, 15 + 16, out, out_len);
}

int fc_net_inflate_deflate(const unsigned char *in, uint32_t in_len,
                           unsigned char **out, uint32_t *out_len) {
    if (!in || !out || !out_len) return -1;
    *out = NULL;
    *out_len = 0;
    if (inflate_with(in, (size_t)in_len, 15, out, out_len) == 0) return 0;
    return inflate_with(in, (size_t)in_len, -15, out, out_len);
}

int fc_net_inflate_brotli(const unsigned char *in, uint32_t in_len,
                          unsigned char **out, uint32_t *out_len) {
    BrotliDecoderState *st;
    const uint8_t *next_in;
    size_t avail_in;
    FCNetBuf b;
    BrotliDecoderResult r;
    if (!in || !out || !out_len) return -1;
    *out = NULL;
    *out_len = 0;
    st = BrotliDecoderCreateInstance(NULL, NULL, NULL);
    if (!st) return -1;
    b.init();
    next_in = (const uint8_t *)in;
    avail_in = (size_t)in_len;
    for (;;) {
        uint8_t tmp[32768];
        uint8_t *next_out = tmp;
        size_t avail_out = sizeof(tmp);
        size_t total_out = 0;
        r = BrotliDecoderDecompressStream(st, &avail_in, &next_in, &avail_out,
                                          &next_out, &total_out);
        {
            size_t have = sizeof(tmp) - avail_out;
            if (have && b.append( tmp, have) != 0) { r = BROTLI_DECODER_RESULT_ERROR; break; }
        }
        if (r == BROTLI_DECODER_RESULT_SUCCESS) break;
        if (r == BROTLI_DECODER_RESULT_NEEDS_MORE_INPUT && avail_in == 0) break;
        if (r == BROTLI_DECODER_RESULT_NEEDS_MORE_OUTPUT) continue;
        break;
    }
    BrotliDecoderDestroyInstance(st);
    if (r != BROTLI_DECODER_RESULT_SUCCESS) {
        b.drop();
        return -1;
    }
    if (b.n > 0xFFFFFFFFu) { b.drop(); return -1; }
    {
        uint32_t n = (uint32_t)b.n;
        unsigned char *p = b.detach();
        if (!p) {
            p = (unsigned char *)calloc(1, 1);
            if (!p) return -1;
        }
        *out = p;
        *out_len = n;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Cookies (RFC 6265 subset)                                           */
/* ------------------------------------------------------------------ */

typedef struct fc_cookie_entry {
    char *name;
    char *value;
    char *domain;
    char *path;
    int64_t expires_at; /* unix seconds; 0 = session cookie */
    int secure;
    int http_only;
    int host_only;
} fc_cookie_entry;

struct fc_cookie_jar {
    fc_cookie_entry *items;
    uint32_t count;
    uint32_t cap;
};

static void cookie_entry_free(fc_cookie_entry *e) {
    free(e->name);
    free(e->value);
    free(e->domain);
    free(e->path);
    memset(e, 0, sizeof(*e));
}

static void jar_remove_at(fc_cookie_jar *jar, uint32_t idx) {
    cookie_entry_free(&jar->items[idx]);
    if (idx + 1 < jar->count) {
        memmove(&jar->items[idx], &jar->items[idx + 1],
                (size_t)(jar->count - idx - 1) * sizeof(fc_cookie_entry));
    }
    jar->count--;
}

fc_cookie_jar *fc_cookie_jar_new(void) {
    fc_cookie_jar *jar = (fc_cookie_jar *)calloc(1, sizeof(fc_cookie_jar));
    return jar;
}

void fc_cookie_jar_drop(fc_cookie_jar *jar) {
    uint32_t i;
    if (!jar) return;
    for (i = 0; i < jar->count; i++) cookie_entry_free(&jar->items[i]);
    free(jar->items);
    free(jar);
}

static int domain_matches(const char *host, const char *domain) {
    size_t hl, dl;
    if (!host || !domain) return 0;
    hl = strlen(host);
    dl = strlen(domain);
    if (hl == 0 || dl == 0) return 0;
    if (strcasecmp(host, domain) == 0) return 1;
    if (hl > dl && host[hl - dl - 1] == '.' && strcasecmp(host + hl - dl, domain) == 0)
        return 1;
    return 0;
}

static int path_matches(const char *req_path, const char *cpath) {
    size_t cl;
    if (!req_path || !cpath) return 0;
    cl = strlen(cpath);
    if (cl == 0) return 1;
    if (strncmp(req_path, cpath, cl) != 0) return 0;
    if (req_path[cl] == '\0') return 1;
    if (cpath[cl - 1] == '/') return 1;
    if (req_path[cl] == '/') return 1;
    return 0;
}

static long long days_from_civil(int y, int m, int d) {
    long long era;
    unsigned yoe, doy, doe;
    y -= m <= 2;
    era = (y >= 0 ? y : y - 399) / 400;
    yoe = (unsigned)(y - era * 400);
    doy = (unsigned)((153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1);
    doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (long long)doe - 719468;
}

static int month_index(const char *m) {
    static const char names[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    int i;
    for (i = 0; i < 12; i++) {
        if (strncasecmp(m, names + i * 3, 3) == 0) return i + 1;
    }
    return 0;
}

/* Parse IMF-fixdate, RFC 850 or asctime cookie dates into unix seconds. */
static int64_t parse_http_date(const char *s) {
    int day = 0, year = 0, hh = 0, mm = 0, ss = 0, mon = 0;
    char monstr[8];
    long long days;
    if (!s) return -1;
    if (sscanf(s, "%*3s, %d %3s %d %d:%d:%d", &day, monstr, &year, &hh, &mm, &ss) == 6) {
        /* IMF-fixdate */
    } else if (sscanf(s, "%*[^,], %d-%3s-%d %d:%d:%d", &day, monstr, &year, &hh, &mm, &ss) == 6) {
        if (year < 100) year += (year < 70) ? 2000 : 1900;
    } else if (sscanf(s, "%*3s %3s %d %d:%d:%d %d", monstr, &day, &hh, &mm, &ss, &year) == 6) {
        /* asctime */
    } else {
        return -1;
    }
    mon = month_index(monstr);
    if (mon < 1 || day < 1 || day > 31 || hh < 0 || hh > 23 || mm < 0 || mm > 59 ||
        ss < 0 || ss > 60 || year < 1970 || year > 9999)
        return -1;
    days = days_from_civil(year, mon, day);
    return days * 86400LL + hh * 3600LL + mm * 60LL + ss;
}

/* Extract lowercased host, path and TLS flag from a URL for cookie use. */
static int cookie_url_parts(const char *url, char *host, size_t hostsz,
                            char *path, size_t pathsz, int *is_tls) {
    const char *p, *auth_end, *e;
    if (!url || !*url) return -1;
    if (hostsz) host[0] = '\0';
    if (pathsz) path[0] = '/';
    if (is_tls) *is_tls = 0;
    p = strstr(url, "://");
    if (!p) return -1;
    {
        size_t sl = (size_t)(p - url);
        char scheme[16];
        if (sl == 0 || sl >= sizeof(scheme)) return -1;
        memcpy(scheme, url, sl);
        scheme[sl] = '\0';
        lower_str(scheme);
        if (is_tls) *is_tls = (strcmp(scheme, "https") == 0 || strcmp(scheme, "wss") == 0);
    }
    p += 3;
    auth_end = p;
    while (*auth_end && *auth_end != '/' && *auth_end != '?' && *auth_end != '#')
        auth_end++;
    if (auth_end == p) return -1;
    {
        const char *host_start = p;
        const char *q;
        for (q = p; q < auth_end; q++) if (*q == '@') host_start = q + 1;
        if (*host_start == '[') {
            const char *rb = memchr(host_start, ']', (size_t)(auth_end - host_start));
            if (rb) {
                size_t hl = (size_t)(rb - host_start - 1);
                if (hl >= hostsz) return -1;
                memcpy(host, host_start + 1, hl);
                host[hl] = '\0';
            }
        } else {
            const char *colon = memchr(host_start, ':', (size_t)(auth_end - host_start));
            const char *he = colon ? colon : auth_end;
            size_t hl = (size_t)(he - host_start);
            if (hl >= hostsz) return -1;
            memcpy(host, host_start, hl);
            host[hl] = '\0';
        }
        lower_str(host);
    }
    e = auth_end;
    while (*e && *e != '?' && *e != '#') e++;
    if (e > auth_end) {
        size_t pl = (size_t)(e - auth_end);
        if (pl >= pathsz) pl = pathsz - 1;
        memcpy(path, auth_end, pl);
        path[pl] = '\0';
    } else {
        copy_str(path, pathsz, "/");
    }
    return 0;
}

int fc_cookie_jar_store(fc_cookie_jar *jar, const char *set_cookie_header,
                        const char *url) {
    char host[256];
    char path[2048];
    int is_tls = 0;
    char nv[4096];
    const char *semi;
    const char *eq;
    char name[512], value[2048];
    char domain[256];
    char cpath[512];
    int host_only = 1;
    int secure = 0, http_only = 0;
    int has_expiry = 0;
    int64_t expires_at = 0;
    int64_t now = (int64_t)time(NULL);
    const char *attr;
    fc_cookie_entry *slot;

    if (!jar || !set_cookie_header || !url) return -1;
    if (cookie_url_parts(url, host, sizeof(host), path, sizeof(path), &is_tls) != 0)
        return -1;

    semi = strchr(set_cookie_header, ';');
    {
        size_t nvl = semi ? (size_t)(semi - set_cookie_header) : strlen(set_cookie_header);
        if (nvl >= sizeof(nv)) return -1;
        memcpy(nv, set_cookie_header, nvl);
        nv[nvl] = '\0';
    }
    eq = strchr(nv, '=');
    if (!eq) return -1;
    {
        size_t nl = (size_t)(eq - nv);
        const char *v = eq + 1;
        while (nl > 0 && (nv[nl - 1] == ' ' || nv[nl - 1] == '\t')) nl--;
        while (*v == ' ' || *v == '\t') v++;
        if (nl == 0 || nl >= sizeof(name)) return -1;
        memcpy(name, nv, nl);
        name[nl] = '\0';
        copy_str(value, sizeof(value), v);
    }

    copy_str(domain, sizeof(domain), host);
    /* Default path: up to the last '/' of the request path (or "/"). */
    {
        const char *qs = strchr(path, '?');
        size_t pl = qs ? (size_t)(qs - path) : strlen(path);
        const char * CPLUS_NULLABLE last = NULL;
        size_t i;
        for (i = 0; i < pl; i++) if (path[i] == '/') last = path + i;
        if (!last || last == path) {
            copy_str(cpath, sizeof(cpath), "/");
        } else {
            size_t dpl = (size_t)(last - path);
            if (dpl >= sizeof(cpath)) dpl = sizeof(cpath) - 1;
            memcpy(cpath, path, dpl);
            cpath[dpl] = '\0';
        }
    }

    if (semi) {
        attr = semi + 1;
        while (*attr) {
            const char *end = strchr(attr, ';');
            char item[1024];
            size_t il = end ? (size_t)(end - attr) : strlen(attr);
            if (il >= sizeof(item)) il = sizeof(item) - 1;
            memcpy(item, attr, il);
            item[il] = '\0';
            {
                char *p = item;
                char *veq;
                while (*p == ' ' || *p == '\t') p++;
                {
                    size_t l = strlen(p);
                    while (l > 0 && (p[l - 1] == ' ' || p[l - 1] == '\t')) p[--l] = '\0';
                }
                veq = strchr(p, '=');
                if (veq) {
                    char *val = veq + 1;
                    *veq = '\0';
                    {
                        size_t kl = strlen(p);
                        while (kl > 0 && (p[kl - 1] == ' ' || p[kl - 1] == '\t')) p[--kl] = '\0';
                    }
                    while (*val == ' ' || *val == '\t') val++;
                    if (ci_eq(p, "Domain") && *val) {
                        char d[256];
                        copy_str(d, sizeof(d), val);
                        lower_str(d);
                        if (d[0] == '.') {
                            memmove(d, d + 1, strlen(d));
                        }
                        if (d[0] && domain_matches(host, d)) {
                            copy_str(domain, sizeof(domain), d);
                            host_only = 0;
                        } else {
                            return -1; /* Domain must cover the request host */
                        }
                    } else if (ci_eq(p, "Path") && val[0] == '/') {
                        copy_str(cpath, sizeof(cpath), val);
                    } else if (ci_eq(p, "Max-Age")) {
                        char * CPLUS_NULLABLE endp = NULL;
                        long long ma;
                        errno = 0;
                        ma = strtoll(val, &endp, 10);
                        if (endp != val && errno == 0) {
                            has_expiry = 1;
                            expires_at = (ma <= 0) ? 1 : now + ma;
                        }
                    } else if (ci_eq(p, "Expires")) {
                        int64_t ex = parse_http_date(val);
                        if (ex >= 0 && !(has_expiry && expires_at <= 1)) {
                            /* Max-Age takes precedence when both are present. */
                            if (!has_expiry) {
                                has_expiry = 1;
                                expires_at = ex;
                            }
                        }
                    }
                } else {
                    if (ci_eq(p, "Secure")) secure = 1;
                    else if (ci_eq(p, "HttpOnly")) http_only = 1;
                }
            }
            if (!end) break;
            attr = end + 1;
        }
    }

    /* Remove any existing cookie with the same name, domain and path. */
    for (uint32_t i = 0; i < jar->count; ) {
        fc_cookie_entry *e = &jar->items[i];
        if (strcmp(e->name, name) == 0 && strcasecmp(e->domain, domain) == 0 &&
            strcmp(e->path, cpath) == 0) {
            jar_remove_at(jar, i);
        } else {
            i++;
        }
    }
    if (has_expiry && expires_at <= now) return 0; /* deletion */

    if (jar->count == jar->cap) {
        uint32_t ncap = jar->cap ? jar->cap * 2 : 16;
        fc_cookie_entry *ni;
        if (ncap < jar->cap) return -1;
        ni = (fc_cookie_entry *)realloc(jar->items, (size_t)ncap * sizeof(fc_cookie_entry));
        if (!ni) return -1;
        jar->items = ni;
        jar->cap = ncap;
    }
    slot = &jar->items[jar->count];
    memset(slot, 0, sizeof(*slot));
    slot->name = xstrdup(name);
    slot->value = xstrdup(value);
    slot->domain = xstrdup(domain);
    slot->path = xstrdup(cpath);
    if (!slot->name || !slot->value || !slot->domain || !slot->path) {
        cookie_entry_free(slot);
        return -1;
    }
    slot->expires_at = has_expiry ? expires_at : 0;
    slot->secure = secure;
    slot->http_only = http_only;
    slot->host_only = host_only;
    jar->count++;
    return 0;
}

int fc_cookie_jar_header(fc_cookie_jar *jar, const char *url, char *out,
                         uint32_t cap) {
    char host[256];
    char path[2048];
    int is_tls = 0;
    uint32_t *idx = NULL;
    uint32_t n = 0;
    int64_t now = (int64_t)time(NULL);
    FCNetBuf b;
    if (!out || cap == 0) return -1;
    out[0] = '\0';
    if (!jar || jar->count == 0) return 0;
    if (!url) return -1;
    if (cookie_url_parts(url, host, sizeof(host), path, sizeof(path), &is_tls) != 0)
        return 0;
    idx = (uint32_t *)malloc((size_t)jar->count * sizeof(uint32_t));
    if (!idx) return -1;
    for (uint32_t i = 0; i < jar->count; i++) {
        fc_cookie_entry *e = &jar->items[i];
        int match = 0;
        if (e->expires_at != 0 && e->expires_at <= now) continue;
        if (e->secure && !is_tls) continue;
        match = e->host_only ? (strcasecmp(host, e->domain) == 0)
                             : domain_matches(host, e->domain);
        if (!match) continue;
        if (!path_matches(path, e->path)) continue;
        idx[n++] = i;
    }
    /* Longest path first; insertion order breaks ties. */
    for (uint32_t i = 1; i < n; i++) {
        uint32_t v = idx[i];
        size_t vl = strlen(jar->items[v].path);
        uint32_t j = i;
        while (j > 0 && strlen(jar->items[idx[j - 1]].path) < vl) {
            idx[j] = idx[j - 1];
            j--;
        }
        idx[j] = v;
    }
    b.init();
    for (uint32_t i = 0; i < n; i++) {
        fc_cookie_entry *e = &jar->items[idx[i]];
        if (i > 0) b.puts( "; ");
        b.puts( e->name);
        b.putc( '=');
        b.puts( e->value);
    }
    free(idx);
    if (b.n + 1 > cap) { b.drop(); return -1; }
    if (b.n) memcpy(out, b.data, b.n);
    out[b.n] = '\0';
    {
        int rc = (int)b.n;
        b.drop();
        return rc;
    }
}

/* ------------------------------------------------------------------ */
/* Base64 + data: URLs                                                 */
/* ------------------------------------------------------------------ */

static int b64_value(int c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+' || c == '-') return 62;
    if (c == '/' || c == '_') return 63;
    return -1;
}

static int base64_decode(const char *in, size_t in_len, unsigned char **out,
                         uint32_t *out_len) {
    FCNetBuf b;
    int vals[4];
    int nv = 0;
    b.init();
    for (size_t i = 0; i < in_len; i++) {
        int c = (unsigned char)in[i];
        int v;
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') continue;
        if (c == '=') {
            vals[nv++] = -2;
        } else {
            v = b64_value(c);
            if (v < 0) { b.drop(); return -1; }
            vals[nv++] = v;
        }
        if (nv == 4) {
            if (vals[0] < 0 || vals[1] < 0) { b.drop(); return -1; }
            {
                unsigned char o1 = (unsigned char)((vals[0] << 2) | (vals[1] >> 4));
                b.putc( o1);
                if (vals[2] >= 0) {
                    unsigned char o2 = (unsigned char)(((vals[1] & 15) << 4) | (vals[2] >> 2));
                    b.putc( o2);
                    if (vals[3] >= 0) {
                        unsigned char o3 = (unsigned char)(((vals[2] & 3) << 6) | vals[3]);
                        b.putc( o3);
                    }
                }
            }
            nv = 0;
        }
    }
    if (nv == 2 || nv == 3) {
        if (vals[0] < 0 || vals[1] < 0) { b.drop(); return -1; }
        b.putc( (unsigned char)((vals[0] << 2) | (vals[1] >> 4)));
        if (nv == 3 && vals[2] >= 0)
            b.putc( (unsigned char)(((vals[1] & 15) << 4) | (vals[2] >> 2)));
    } else if (nv != 0) {
        b.drop();
        return -1;
    }
    {
        uint32_t n = (uint32_t)b.n;
        unsigned char *p = b.detach();
        if (!p) {
            p = (unsigned char *)calloc(1, 1);
            if (!p) return -1;
        }
        *out = p;
        *out_len = n;
    }
    return 0;
}

static int fetch_data_url(const char *url, fc_http_response *resp) {
    const char *p = url + 5; /* after "data:" */
    const char *comma = strchr(p, ',');
    char meta[512];
    const char *semi;
    size_t mlen = 0;
    int is_base64 = 0;
    if (!comma) return FC_NET_ERR_URL;
    {
        size_t ml = (size_t)(comma - p);
        if (ml >= sizeof(meta)) return FC_NET_ERR_URL;
        memcpy(meta, p, ml);
        meta[ml] = '\0';
    }
    semi = strchr(meta, ';');
    mlen = semi ? (size_t)(semi - meta) : strlen(meta);
    {
        const char *q = semi ? semi + 1 : NULL;
        while (q && *q) {
            const char *e = strchr(q, ';');
            size_t l = e ? (size_t)(e - q) : strlen(q);
            if (l == 6 && strncasecmp(q, "base64", 6) == 0) is_base64 = 1;
            q = e ? e + 1 : NULL;
        }
    }
    {
        const char *data = comma + 1;
        size_t dlen = strlen(data);
        unsigned char * CPLUS_NULLABLE body = NULL;
        uint32_t body_len = 0;
        if (is_base64) {
            if (base64_decode(data, dlen, &body, &body_len) != 0)
                return FC_NET_ERR_URL;
        } else {
            FCNetBuf b;
            size_t outn = 0;
            char *tmp = (char *)malloc(dlen * 2 + 4);
            if (!tmp) return FC_NET_ERR_ARG;
            if (percent_decode(data, dlen, tmp, dlen * 2 + 4, &outn) != 0) {
                free(tmp);
                return FC_NET_ERR_URL;
            }
            b.init();
            if (b.append( tmp, outn) != 0) { free(tmp); b.drop(); return FC_NET_ERR_ARG; }
            free(tmp);
            body_len = (uint32_t)b.n;
            body = b.detach();
            if (!body) {
                body = (unsigned char *)calloc(1, 1);
                if (!body) return FC_NET_ERR_ARG;
            }
        }
        resp->status = 200;
        resp->body = body;
        resp->body_len = body_len;
        if (mlen > 0) {
            size_t l = mlen < sizeof(resp->content_type) - 1 ? mlen : sizeof(resp->content_type) - 1;
            memcpy(resp->content_type, meta, l);
            resp->content_type[l] = '\0';
        } else {
            copy_str(resp->content_type, sizeof(resp->content_type),
                     "text/plain;charset=US-ASCII");
        }
        copy_str(resp->final_url, sizeof(resp->final_url), url);
        return FC_NET_OK;
    }
}

static int fetch_file_url(const char *url, fc_http_response *resp) {
    const char *p = url + 7; /* after "file://" */
    char decoded[4096];
    size_t dlen = 0;
    unsigned char * CPLUS_NULLABLE body = NULL;
    uint32_t body_len = 0;
    const char *ct;
    int rc;
    if (ci_starts(p, "localhost/")) p += 9;
    if (*p != '/') return FC_NET_ERR_SCHEME; /* remote file hosts are unsupported */
    if (percent_decode(p, strlen(p), decoded, sizeof(decoded), &dlen) != 0)
        return FC_NET_ERR_URL;
    rc = fc_net_read_file(decoded, &body, &body_len);
    if (rc != FC_NET_OK) return rc;
    resp->status = 200;
    resp->body = body;
    resp->body_len = body_len;
    ct = content_type_for_path(decoded);
    copy_str(resp->content_type, sizeof(resp->content_type),
             ct ? ct : sniff_content_type(body, body_len));
    copy_str(resp->final_url, sizeof(resp->final_url), url);
    return FC_NET_OK;
}

/* ------------------------------------------------------------------ */
/* In-memory GET response cache (when fc_net_opts.use_cache is set)    */
/* ------------------------------------------------------------------ */

#define FC_CACHE_SLOTS 256

typedef struct fc_cache_slot {
    int used;
    char *url;
    int status;
    unsigned char *body;
    uint32_t body_len;
    char content_type[128];
    int64_t stamp;
} fc_cache_slot;

static fc_cache_slot fc_cache_table[FC_CACHE_SLOTS];
static int64_t fc_cache_clock = 0;

static void cache_clear(void) {
    int i;
    for (i = 0; i < FC_CACHE_SLOTS; i++) {
        if (fc_cache_table[i].used) {
            free(fc_cache_table[i].url);
            free(fc_cache_table[i].body);
            memset(&fc_cache_table[i], 0, sizeof(fc_cache_table[i]));
        }
    }
}

static int cache_lookup(const char *url, fc_http_response *resp) {
    int i;
    for (i = 0; i < FC_CACHE_SLOTS; i++) {
        fc_cache_slot *s = &fc_cache_table[i];
        if (!s->used || !s->url) continue;
        if (strcmp(s->url, url) == 0) {
            s->stamp = ++fc_cache_clock;
            resp->status = s->status;
            resp->body_len = s->body_len;
            if (s->body_len) {
                resp->body = (unsigned char *)malloc(s->body_len);
                if (!resp->body) return 0;
                memcpy(resp->body, s->body, s->body_len);
            }
            copy_str(resp->content_type, sizeof(resp->content_type), s->content_type);
            copy_str(resp->final_url, sizeof(resp->final_url), url);
            return 1;
        }
    }
    return 0;
}

static void cache_store(const char *url, const fc_http_response *resp) {
    int i, victim = -1;
    int64_t oldest = 0;
    fc_cache_slot * CPLUS_NULLABLE s = NULL;
    unsigned char * CPLUS_NULLABLE copy;
    for (i = 0; i < FC_CACHE_SLOTS; i++) {
        if (fc_cache_table[i].used && fc_cache_table[i].url &&
            strcmp(fc_cache_table[i].url, url) == 0) {
            s = &fc_cache_table[i];
            break;
        }
    }
    if (!s) {
        for (i = 0; i < FC_CACHE_SLOTS; i++) {
            if (!fc_cache_table[i].used) { s = &fc_cache_table[i]; break; }
        }
    }
    if (!s) {
        for (i = 0; i < FC_CACHE_SLOTS; i++) {
            if (victim < 0 || fc_cache_table[i].stamp < oldest) {
                victim = i;
                oldest = fc_cache_table[i].stamp;
            }
        }
        if (victim < 0) return;
        s = &fc_cache_table[victim];
        free(s->url);
        free(s->body);
        memset(s, 0, sizeof(*s));
    }
    copy = NULL;
    if (resp->body_len) {
        copy = (unsigned char *)malloc(resp->body_len);
        if (!copy) return;
        memcpy(copy, resp->body, resp->body_len);
    }
    free(s->url);
    free(s->body);
    memset(s, 0, sizeof(*s));
    s->url = xstrdup(url);
    if (!s->url) { free(copy); return; }
    s->used = 1;
    s->status = resp->status;
    s->body = copy;
    s->body_len = resp->body_len;
    copy_str(s->content_type, sizeof(s->content_type), resp->content_type);
    s->stamp = ++fc_cache_clock;
}

int fc_net_cache_put(const char *url, const unsigned char *body, uint32_t len,
                     const char *content_type, const char *final_url) {
    fc_http_response tmp;
    if (url == (const char *)0 || *url == '\0' || body == (const unsigned char *)0)
        return -1;
    memset(&tmp, 0, sizeof(tmp));
    tmp.status = 200;
    tmp.body = (unsigned char *)body;
    tmp.body_len = len;
    copy_str(tmp.content_type, sizeof(tmp.content_type), content_type);
    copy_str(tmp.final_url, sizeof(tmp.final_url),
             final_url != (const char *)0 ? final_url : url);
    cache_store(url, &tmp);
    return 0;
}

/* ------------------------------------------------------------------ */
/* Connection: POSIX socket + OpenSSL TLS                              */
/* ------------------------------------------------------------------ */

#define FC_CONN_RBUF_SIZE 16384

typedef struct fc_conn {
    int fd;
    SSL_CTX *ctx;
    SSL *ssl;
    int is_tls;
    unsigned char rbuf[FC_CONN_RBUF_SIZE];
    size_t rpos;
    size_t rlen;
} fc_conn;

static void conn_init(fc_conn *c) {
    memset(c, 0, sizeof(*c));
    c->fd = -1;
}

static void conn_close(fc_conn *c) {
    if (!c) return;
    if (c->ssl) {
        SSL_shutdown(c->ssl);
        SSL_free(c->ssl);
        c->ssl = NULL;
    }
    if (c->ctx) {
        SSL_CTX_free(c->ctx);
        c->ctx = NULL;
    }
    if (c->fd >= 0) {
        close(c->fd);
        c->fd = -1;
    }
    c->is_tls = 0;
    c->rpos = c->rlen = 0;
}

static int fd_wait(int fd, int want_write, double deadline) {
    for (;;) {
        struct pollfd pfd;
        int timeout = -1;
        int rc;
        if (deadline > 0) {
            double left = deadline - now_ms();
            if (left <= 0) return FC_NET_ERR_TIMEOUT;
            timeout = (int)left;
            if (timeout < 1) timeout = 1;
        }
        pfd.fd = fd;
        pfd.events = (short)(want_write ? POLLOUT : POLLIN);
        pfd.revents = 0;
        rc = poll(&pfd, 1, timeout);
        if (rc > 0) return FC_NET_OK;
        if (rc == 0) return FC_NET_ERR_TIMEOUT;
        if (errno == EINTR) continue;
        return FC_NET_ERR_CONNECT;
    }
}

static int conn_write_all(fc_conn *c, const void *data, size_t len,
                          double deadline) {
    const unsigned char *p = (const unsigned char *)data;
    size_t off = 0;
    while (off < len) {
        if (c->ssl) {
            size_t chunk = len - off;
            int n;
            if (chunk > (1u << 20)) chunk = (1u << 20);
            n = SSL_write(c->ssl, p + off, (int)chunk);
            if (n > 0) { off += (size_t)n; continue; }
            {
                int e = SSL_get_error(c->ssl, n);
                if (e == SSL_ERROR_WANT_READ || e == SSL_ERROR_WANT_WRITE) {
                    int rc = fd_wait(c->fd, e == SSL_ERROR_WANT_WRITE, deadline);
                    if (rc != FC_NET_OK) return rc == FC_NET_ERR_TIMEOUT ? rc : FC_NET_ERR_IO;
                    continue;
                }
            }
            return FC_NET_ERR_IO;
        } else {
            ssize_t n = send(c->fd, p + off, len - off, FC_NET_SEND_FLAGS);
            if (n > 0) { off += (size_t)n; continue; }
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                int rc = fd_wait(c->fd, 1, deadline);
                if (rc != FC_NET_OK) return rc == FC_NET_ERR_TIMEOUT ? rc : FC_NET_ERR_IO;
                continue;
            }
            if (n < 0 && errno == EINTR) continue;
            return FC_NET_ERR_IO;
        }
    }
    return FC_NET_OK;
}

/* Returns 0 with buffered data, 1 on EOF, negative error code. */
static int conn_fill(fc_conn *c, double deadline) {
    if (c->rpos < c->rlen) return 0;
    c->rpos = c->rlen = 0;
    for (;;) {
        if (c->ssl) {
            int n = SSL_read(c->ssl, c->rbuf, (int)sizeof(c->rbuf));
            if (n > 0) { c->rlen = (size_t)n; return 0; }
            {
                int e = SSL_get_error(c->ssl, n);
                if (e == SSL_ERROR_WANT_READ || e == SSL_ERROR_WANT_WRITE) {
                    int rc = fd_wait(c->fd, e == SSL_ERROR_WANT_WRITE, deadline);
                    if (rc != FC_NET_OK) return rc == FC_NET_ERR_TIMEOUT ? rc : FC_NET_ERR_IO;
                    continue;
                }
                if (e == SSL_ERROR_ZERO_RETURN) return 1;
            }
            return FC_NET_ERR_IO;
        } else {
            ssize_t n = recv(c->fd, c->rbuf, sizeof(c->rbuf), 0);
            if (n > 0) { c->rlen = (size_t)n; return 0; }
            if (n == 0) return 1;
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                int rc = fd_wait(c->fd, 0, deadline);
                if (rc != FC_NET_OK) return rc == FC_NET_ERR_TIMEOUT ? rc : FC_NET_ERR_IO;
                continue;
            }
            if (errno == EINTR) continue;
            return FC_NET_ERR_IO;
        }
    }
}

static int conn_read_line(fc_conn *c, FCNetBuf *line, double deadline) {
    line->reset();
    for (;;) {
        int rc;
        if (c->rpos >= c->rlen) {
            rc = conn_fill(c, deadline);
            if (rc != 0) return rc == 1 ? (line->n ? 0 : 1) : rc;
        }
        while (c->rpos < c->rlen) {
            unsigned char ch = c->rbuf[c->rpos++];
            if (ch == '\n') {
                if (line->n > 0 && line->data[line->n - 1] == '\r') line->n--;
                if (line->data) line->data[line->n] = '\0';
                return 0;
            }
            if (line->n > FC_NET_MAX_HEADER_LINE) return FC_NET_ERR_PROTOCOL;
            if (line->append( &ch, 1) != 0) return FC_NET_ERR_ARG;
        }
    }
}

static int conn_read_bytes(fc_conn *c, unsigned char *out, size_t n,
                           size_t *got, double deadline) {
    size_t off = 0;
    while (off < n) {
        int rc;
        size_t avail, take;
        if (c->rpos >= c->rlen) {
            rc = conn_fill(c, deadline);
            if (rc == 1) break;
            if (rc > 0) { *got = off; return rc; }
        }
        avail = c->rlen - c->rpos;
        take = avail < (n - off) ? avail : (n - off);
        memcpy(out + off, c->rbuf + c->rpos, take);
        c->rpos += take;
        off += take;
    }
    *got = off;
    return FC_NET_OK;
}

static int is_ip_literal(const char *host) {
    unsigned char buf[16];
    if (!host) return 0;
    if (inet_pton(AF_INET, host, buf) == 1) return 1;
    if (inet_pton(AF_INET6, host, buf) == 1) return 1;
    return 0;
}

static int tls_handshake(fc_conn *c, const fc_url_parts *u, int insecure,
                         double deadline) {
    SSL_CTX *ctx;
    SSL *ssl;
    ctx = SSL_CTX_new(TLS_client_method());
    if (!ctx) return FC_NET_ERR_TLS;
    SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION);
    if (!insecure) {
        SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, NULL);
        if (SSL_CTX_set_default_verify_paths(ctx) != 1) {
            SSL_CTX_free(ctx);
            return FC_NET_ERR_TLS;
        }
    } else {
        SSL_CTX_set_verify(ctx, SSL_VERIFY_NONE, NULL);
    }
    ssl = SSL_new(ctx);
    if (!ssl) { SSL_CTX_free(ctx); return FC_NET_ERR_TLS; }
    SSL_set_fd(ssl, c->fd);
    if (!is_ip_literal(u->host)) {
        SSL_set_tlsext_host_name(ssl, u->host);
        if (!insecure) SSL_set1_host(ssl, u->host);
    } else if (!insecure) {
        X509_VERIFY_PARAM *param = SSL_get0_param(ssl);
        X509_VERIFY_PARAM_set1_ip_asc(param, u->host);
    }
    for (;;) {
        int n = SSL_connect(ssl);
        int rc;
        if (n == 1) break;
        rc = SSL_get_error(ssl, n);
        if (rc == SSL_ERROR_WANT_READ || rc == SSL_ERROR_WANT_WRITE) {
            int w = fd_wait(c->fd, rc == SSL_ERROR_WANT_WRITE, deadline);
            if (w != FC_NET_OK) {
                SSL_free(ssl);
                SSL_CTX_free(ctx);
                return w == FC_NET_ERR_TIMEOUT ? FC_NET_ERR_TIMEOUT : FC_NET_ERR_TLS;
            }
            continue;
        }
        SSL_free(ssl);
        SSL_CTX_free(ctx);
        return FC_NET_ERR_TLS;
    }
    c->ctx = ctx;
    c->ssl = ssl;
    c->is_tls = 1;
    return FC_NET_OK;
}

static int conn_open(fc_conn *c, const fc_url_parts *u, int insecure,
                     double deadline) {
    struct addrinfo hints, *res = NULL, *ai;
    char portstr[16];
    int gai, fd = -1, last_err = FC_NET_ERR_CONNECT;
    snprintf(portstr, sizeof(portstr), "%d", u->port);
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    gai = getaddrinfo(u->host, portstr, &hints, &res);
    if (gai != 0 || !res) return FC_NET_ERR_RESOLVE;
    for (ai = res; ai; ai = ai->ai_next) {
        int s = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        int rc;
        if (s < 0) continue;
        {
            int flags = fcntl(s, F_GETFL, 0);
            if (flags >= 0) fcntl(s, F_SETFL, flags | O_NONBLOCK);
        }
#ifdef SO_NOSIGPIPE
        {
            int one = 1;
            setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
        }
#endif
        rc = connect(s, ai->ai_addr, ai->ai_addrlen);
        if (rc != 0 && errno != EINPROGRESS) {
            close(s);
            continue;
        }
        if (rc != 0) {
            int w = fd_wait(s, 1, deadline);
            if (w != FC_NET_OK) {
                close(s);
                if (w == FC_NET_ERR_TIMEOUT) { last_err = FC_NET_ERR_TIMEOUT; break; }
                continue;
            }
            {
                int soerr = 0;
                socklen_t sl = sizeof(soerr);
                if (getsockopt(s, SOL_SOCKET, SO_ERROR, &soerr, &sl) != 0 || soerr != 0) {
                    close(s);
                    continue;
                }
            }
        }
        fd = s;
        break;
    }
    freeaddrinfo(res);
    if (fd < 0) return last_err;
    c->fd = fd;
    c->rpos = c->rlen = 0;
    if (u->is_tls) {
        int rc = tls_handshake(c, u, insecure, deadline);
        if (rc != FC_NET_OK) {
            conn_close(c);
            return rc;
        }
    }
    return FC_NET_OK;
}

/* ------------------------------------------------------------------ */
/* Request construction                                                */
/* ------------------------------------------------------------------ */

static int extra_has_header(const char *extra, const char *name) {
    size_t nl;
    const char *p;
    if (!extra || !name) return 0;
    nl = strlen(name);
    p = extra;
    while (*p) {
        const char *e = p;
        while (*e && *e != '\n') e++;
        while (*p == ' ' || *p == '\t') p++;
        if ((size_t)(e - p) > nl && strncasecmp(p, name, nl) == 0 && p[nl] == ':')
            return 1;
        p = *e ? e + 1 : e;
    }
    return 0;
}

static int build_request(FCNetBuf *head, const fc_url_parts *u, const fc_net_opts *o,
                         fc_cookie_jar * CPLUS_NULLABLE jar, const char *url) {
    char enc_path[12288];
    const char *ua = (o->user_agent && o->user_agent[0]) ? o->user_agent : FC_NET_DEFAULT_UA;
    char hostport[300];
    int default_port = u->is_tls ? 443 : 80;
    int ipv6 = (strchr(u->host, ':') != NULL);
    const char *method = "GET";

    if (g_fc_req_first && g_fc_req_method && g_fc_req_method[0])
        method = g_fc_req_method;

    if (url_path_encode(u->path, enc_path, sizeof(enc_path)) != 0)
        return FC_NET_ERR_URL;
    if (head->printf( "%s %s HTTP/1.1\r\n", method, enc_path) != 0) return FC_NET_ERR_ARG;

    if (u->port == default_port) {
        snprintf(hostport, sizeof(hostport), "%s%s%s", ipv6 ? "[" : "", u->host,
                 ipv6 ? "]" : "");
    } else {
        snprintf(hostport, sizeof(hostport), "%s%s%s:%d", ipv6 ? "[" : "", u->host,
                 ipv6 ? "]" : "", u->port);
    }
    if (!extra_has_header(o->extra_headers, "Host")) {
        if (head->printf( "Host: %s\r\n", hostport) != 0) return FC_NET_ERR_ARG;
    }
    if (!extra_has_header(o->extra_headers, "User-Agent")) {
        if (head->printf( "User-Agent: %s\r\n", ua) != 0) return FC_NET_ERR_ARG;
    }
    if (!extra_has_header(o->extra_headers, "Accept")) {
        if (head->puts( "Accept: text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8\r\n") != 0)
            return FC_NET_ERR_ARG;
    }
    if (!extra_has_header(o->extra_headers, "Accept-Language")) {
        if (head->puts( "Accept-Language: en-US,en;q=0.9\r\n") != 0)
            return FC_NET_ERR_ARG;
    }
    if (o->decompress && !extra_has_header(o->extra_headers, "Accept-Encoding")) {
        if (head->puts( "Accept-Encoding: gzip, deflate, br\r\n") != 0)
            return FC_NET_ERR_ARG;
    }
    if (!extra_has_header(o->extra_headers, "Connection")) {
        if (head->puts( "Connection: close\r\n") != 0) return FC_NET_ERR_ARG;
    }
    if (!extra_has_header(o->extra_headers, "Cookie")) {
        if (o->cookie && o->cookie[0]) {
            if (head->printf( "Cookie: %s\r\n", o->cookie) != 0) return FC_NET_ERR_ARG;
        } else if (jar) {
            char ck[4096];
            if (fc_cookie_jar_header(jar, url, ck, sizeof(ck)) > 0) {
                if (head->printf( "Cookie: %s\r\n", ck) != 0) return FC_NET_ERR_ARG;
            }
        }
    }
    if (o->extra_headers && o->extra_headers[0]) {
        const char *p = o->extra_headers;
        while (*p) {
            const char *e = p;
            while (*e && *e != '\n' && *e != '\r') e++;
            if (e > p) {
                if (head->append( p, (size_t)(e - p)) != 0) return FC_NET_ERR_ARG;
                if (head->puts( "\r\n") != 0) return FC_NET_ERR_ARG;
            }
            if (*e == '\r' && e[1] == '\n') p = e + 2;
            else if (*e) p = e + 1;
            else p = e;
        }
    }
    if (g_fc_req_first && g_fc_req_body != NULL) {
        if (!extra_has_header(o->extra_headers, "Content-Type")) {
            if (head->puts( "Content-Type: application/x-www-form-urlencoded\r\n") != 0)
                return FC_NET_ERR_ARG;
        }
        if (!extra_has_header(o->extra_headers, "Content-Length")) {
            if (head->printf( "Content-Length: %u\r\n", g_fc_req_body_len) != 0)
                return FC_NET_ERR_ARG;
        }
    }
    if (head->puts( "\r\n") != 0) return FC_NET_ERR_ARG;
    return FC_NET_OK;
}

/* ------------------------------------------------------------------ */
/* Response reading                                                    */
/* ------------------------------------------------------------------ */

typedef struct fc_hop {
    int status;
    fc_http_header *headers;
    uint32_t header_count;
    uint32_t header_cap;
    char content_type[128];
    char location[2048];
    char content_encoding[128];
    char cache_control[128];
    int64_t content_length;
    int chunked;
    FCNetBuf body;
} fc_hop;

static void hop_init(fc_hop *h) {
    FCNetBuf *fc_ref_0 = &h->body;
    memset(h, 0, sizeof(*h));
    h->content_length = -1;
    fc_ref_0->init();
}

static void hop_free(fc_hop *h) {
    FCNetBuf *fc_ref_0 = &h->body;
    if (!h) return;
    for (uint32_t i = 0; i < h->header_count; i++) {
        free(h->headers[i].name);
        free(h->headers[i].value);
    }
    free(h->headers);
    h->headers = NULL;
    h->header_count = 0;
    h->header_cap = 0;
    fc_ref_0->drop();
}

static void hop_clear_headers(fc_hop *h) {
    for (uint32_t i = 0; i < h->header_count; i++) {
        free(h->headers[i].name);
        free(h->headers[i].value);
    }
    h->header_count = 0;
}

static int hop_add_header(fc_hop *h, const char *name, const char *value) {
    fc_http_header *nh;
    if (h->header_count >= FC_NET_MAX_HEADERS) return FC_NET_ERR_PROTOCOL;
    if (h->header_count == h->header_cap) {
        uint32_t ncap = h->header_cap ? h->header_cap * 2 : 16;
        nh = (fc_http_header *)realloc(h->headers, (size_t)ncap * sizeof(fc_http_header));
        if (!nh) return FC_NET_ERR_ARG;
        h->headers = nh;
        h->header_cap = ncap;
    }
    nh = &h->headers[h->header_count];
    nh->name = xstrdup(name);
    nh->value = xstrdup(value);
    if (!nh->name || !nh->value) {
        free(nh->name);
        free(nh->value);
        return FC_NET_ERR_ARG;
    }
    h->header_count++;
    return FC_NET_OK;
}

static int parse_status_line(const char *line, int *status) {
    const char *p;
    if (!line || strncmp(line, "HTTP/", 5) != 0) return -1;
    p = line + 5;
    while (*p && *p != ' ') p++;
    while (*p == ' ') p++;
    if (!isdigit((unsigned char)p[0]) || !isdigit((unsigned char)p[1]) ||
        !isdigit((unsigned char)p[2]))
        return -1;
    *status = (p[0] - '0') * 100 + (p[1] - '0') * 10 + (p[2] - '0');
    return 0;
}

/* Split "Name: value" into two heap-free views. Returns 0 ok. */
static int split_header(const char *line, char *name, size_t nsz,
                        char *value, size_t vsz) {
    const char *c = strchr(line, ':');
    const char *v;
    size_t nl, vl;
    if (!c) return -1;
    nl = (size_t)(c - line);
    while (nl > 0 && (line[nl - 1] == ' ' || line[nl - 1] == '\t')) nl--;
    if (nl == 0 || nl >= nsz) return -1;
    memcpy(name, line, nl);
    name[nl] = '\0';
    v = c + 1;
    while (*v == ' ' || *v == '\t') v++;
    vl = strlen(v);
    while (vl > 0 && (v[vl - 1] == '\r' || v[vl - 1] == '\n' || v[vl - 1] == ' ' || v[vl - 1] == '\t'))
        vl--;
    if (vl >= vsz) vl = vsz - 1;
    memcpy(value, v, vl);
    value[vl] = '\0';
    return 0;
}

static int read_chunked_body(fc_conn *c, fc_hop *h, double deadline) {
    FCNetBuf line;
    int rc = FC_NET_OK;
    line.init();
    for (;;) {
        char * CPLUS_NULLABLE endp = NULL;
        long long sz;
        rc = conn_read_line(c, &line, deadline);
        if (rc != 0) { rc = rc == 1 ? FC_NET_ERR_IO : rc; break; }
        errno = 0;
        sz = strtoll((const char *)(line.data ? line.data : (const unsigned char *)""), &endp, 16);
        if (errno != 0 || endp == (char *)line.data || sz < 0) { rc = FC_NET_ERR_PROTOCOL; break; }
        if (sz == 0) {
            for (;;) {
                rc = conn_read_line(c, &line, deadline);
                if (rc != 0) { rc = rc == 1 ? FC_NET_OK : rc; break; }
                if (line.n == 0) break;
            }
            break;
        }
        {
            size_t left = (size_t)sz;
            if (h->body.n + left > FC_NET_MAX_RESPONSE_BODY) { rc = FC_NET_ERR_PROTOCOL; break; }
            if (h->body.reserve( left + 2) != 0) { rc = FC_NET_ERR_ARG; break; }
            while (left > 0) {
                unsigned char tmp[16384];
                size_t want = left < sizeof(tmp) ? left : sizeof(tmp);
                size_t got = 0;
                rc = conn_read_bytes(c, tmp, want, &got, deadline);
                if (rc != FC_NET_OK) break;
                if (got == 0) { rc = FC_NET_ERR_IO; break; }
                if (h->body.append( tmp, got) != 0) { rc = FC_NET_ERR_ARG; break; }
                left -= got;
            }
            if (rc != FC_NET_OK) break;
            {
                unsigned char crlf[2];
                size_t got2 = 0;
                rc = conn_read_bytes(c, crlf, 2, &got2, deadline);
                if (rc != FC_NET_OK) break;
                if (got2 < 2) { rc = FC_NET_ERR_IO; break; }
                if (crlf[0] == '\r' && crlf[1] == '\n') { /* ok */ }
                else if (crlf[0] == '\n') { if (c->rpos > 0 && crlf[1] != '\0') c->rpos--; }
                else { rc = FC_NET_ERR_PROTOCOL; break; }
            }
        }
    }
    line.drop();
    return rc;
}

static int read_fixed_body(fc_conn *c, fc_hop *h, size_t length, double deadline) {
    size_t left = length;
    if (left > FC_NET_MAX_RESPONSE_BODY) return FC_NET_ERR_PROTOCOL;
    if (h->body.reserve( left) != 0) return FC_NET_ERR_ARG;
    while (left > 0) {
        unsigned char tmp[16384];
        size_t want = left < sizeof(tmp) ? left : sizeof(tmp);
        size_t got = 0;
        int rc = conn_read_bytes(c, tmp, want, &got, deadline);
        if (rc != FC_NET_OK) return rc;
        if (got == 0) return FC_NET_ERR_IO;
        if (h->body.append( tmp, got) != 0) return FC_NET_ERR_ARG;
        left -= got;
    }
    return FC_NET_OK;
}

static int read_eof_body(fc_conn *c, fc_hop *h, double deadline) {
    for (;;) {
        unsigned char tmp[16384];
        size_t got = 0;
        int rc = conn_read_bytes(c, tmp, sizeof(tmp), &got, deadline);
        if (rc != FC_NET_OK) return rc;
        if (got == 0) break;
        if (h->body.n + got > FC_NET_MAX_RESPONSE_BODY) return FC_NET_ERR_PROTOCOL;
        if (h->body.append( tmp, got) != 0) return FC_NET_ERR_ARG;
    }
    return FC_NET_OK;
}

static int read_response(fc_conn *c, fc_hop *h, double deadline) {
    FCNetBuf line;
    int rc;
    line.init();
    for (;;) {
        /* status line (skip stray blank lines) */
        int blanks = 0;
        for (;;) {
            rc = conn_read_line(c, &line, deadline);
            if (rc == 1) { rc = FC_NET_ERR_PROTOCOL; goto out; }
            if (rc != 0) goto out;
            if (line.n > 0) break;
            if (++blanks > 8) { rc = FC_NET_ERR_PROTOCOL; goto out; }
        }
        rc = parse_status_line((const char *)line.data, &h->status);
        if (rc != 0) { rc = FC_NET_ERR_PROTOCOL; goto out; }
        hop_clear_headers(h);
        h->content_length = -1;
        h->chunked = 0;
        h->content_type[0] = '\0';
        h->location[0] = '\0';
        h->content_encoding[0] = '\0';
        h->cache_control[0] = '\0';
        for (;;) {
            char hname[256], hval[4096];
            rc = conn_read_line(c, &line, deadline);
            if (rc != 0) { rc = rc == 1 ? FC_NET_ERR_PROTOCOL : rc; goto out; }
            if (line.n == 0) break;
            if (split_header((const char *)line.data, hname, sizeof(hname), hval, sizeof(hval)) != 0)
                continue;
            rc = hop_add_header(h, hname, hval);
            if (rc != FC_NET_OK) goto out;
            if (ci_eq(hname, "Content-Length")) {
                char * CPLUS_NULLABLE endp = NULL;
                long long cl;
                errno = 0;
                cl = strtoll(hval, &endp, 10);
                if (endp != hval && errno == 0 && cl >= 0) h->content_length = cl;
            } else if (ci_eq(hname, "Transfer-Encoding")) {
                if (has_token(hval, "chunked")) h->chunked = 1;
            } else if (ci_eq(hname, "Content-Type")) {
                copy_str(h->content_type, sizeof(h->content_type), hval);
            } else if (ci_eq(hname, "Location")) {
                copy_str(h->location, sizeof(h->location), hval);
            } else if (ci_eq(hname, "Content-Encoding")) {
                copy_str(h->content_encoding, sizeof(h->content_encoding), hval);
            } else if (ci_eq(hname, "Cache-Control")) {
                copy_str(h->cache_control, sizeof(h->cache_control), hval);
            }
        }
        if (h->status >= 100 && h->status < 200 && h->status != 101) {
            hop_clear_headers(h);
            h->content_length = -1;
            h->chunked = 0;
            continue;
        }
        break;
    }
    if (h->status == 204 || h->status == 304 || (h->status >= 100 && h->status < 200)) {
        rc = FC_NET_OK;
        goto out;
    }
    if (h->chunked) {
        rc = read_chunked_body(c, h, deadline);
    } else if (h->content_length >= 0) {
        rc = read_fixed_body(c, h, (size_t)h->content_length, deadline);
    } else {
        rc = read_eof_body(c, h, deadline);
    }
out:
    line.drop();
    return rc;
}

/* Decode one encoding layer; replaces body on success, leaves it on error. */
static int decode_layer(FCNetBuf *body, const char *enc) {
    unsigned char * CPLUS_NULLABLE dec = NULL;
    uint32_t declen = 0;
    int rc;
    if (ci_eq(enc, "identity") || enc[0] == '\0') return 0;
    if (ci_eq(enc, "gzip") || ci_eq(enc, "x-gzip")) {
        rc = fc_net_inflate_gzip(body->data, (uint32_t)body->n, &dec, &declen);
    } else if (ci_eq(enc, "deflate")) {
        rc = fc_net_inflate_deflate(body->data, (uint32_t)body->n, &dec, &declen);
    } else if (ci_eq(enc, "br")) {
        rc = fc_net_inflate_brotli(body->data, (uint32_t)body->n, &dec, &declen);
    } else {
        return -1;
    }
    if (rc != 0 || !dec) { free(dec); return -1; }
    free(body->data);
    body->data = dec;
    body->n = declen;
    body->cap = (size_t)declen + 1;
    return 0;
}

static void decode_response_body(fc_hop *h, int decompress) {
    if (!decompress || h->body.n == 0) return;
    if (h->content_encoding[0]) {
        /* Encodings are listed in the order applied; decode in reverse. */
        char encs[8][32];
        int n = 0;
        const char *p = h->content_encoding;
        while (*p && n < 8) {
            const char *e = p;
            size_t l;
            while (*e && *e != ',') e++;
            while (*p == ' ' || *p == '\t') p++;
            l = (size_t)(e - p);
            while (l > 0 && (p[l - 1] == ' ' || p[l - 1] == '\t')) l--;
            if (l > 0 && l < sizeof(encs[0])) {
                memcpy(encs[n], p, l);
                encs[n][l] = '\0';
                n++;
            }
            p = *e ? e + 1 : e;
        }
        for (int i = n - 1; i >= 0; i--) {
            if (decode_layer(&h->body, encs[i]) != 0) break;
        }
        return;
    }
    /* Raw gzip payload without Content-Encoding (upstream svgz behaviour). */
    if (h->body.n >= 2 && h->body.data[0] == 0x1f && h->body.data[1] == 0x8b) {
        unsigned char * CPLUS_NULLABLE dec = NULL;
        uint32_t declen = 0;
        if (fc_net_inflate_gzip(h->body.data, (uint32_t)h->body.n, &dec, &declen) == 0 && dec) {
            free(h->body.data);
            h->body.data = dec;
            h->body.n = declen;
            h->body.cap = (size_t)declen + 1;
        } else {
            free(dec);
        }
    }
}

/* ------------------------------------------------------------------ */
/* Options                                                             */
/* ------------------------------------------------------------------ */

void fc_net_opts_default(fc_net_opts *opts) {
    if (!opts) return;
    memset(opts, 0, sizeof(*opts));
    opts->user_agent = FC_NET_DEFAULT_UA;
    opts->extra_headers = NULL;
    opts->cookie = NULL;
    opts->timeout_ms = FC_NET_DEFAULT_TIMEOUT_MS;
    opts->follow_redirects = 1;
    opts->max_redirects = FC_NET_DEFAULT_MAX_REDIRECTS;
    opts->insecure = 0;
    opts->decompress = 1;
    opts->use_cache = 0;
}

const char *fc_net_strerror(int code) {
    switch (code) {
        case FC_NET_OK: return "ok";
        case FC_NET_ERR_ARG: return "invalid argument or out of memory";
        case FC_NET_ERR_URL: return "malformed URL";
        case FC_NET_ERR_SCHEME: return "unsupported URL scheme";
        case FC_NET_ERR_RESOLVE: return "could not resolve host";
        case FC_NET_ERR_CONNECT: return "connect failed";
        case FC_NET_ERR_TLS: return "TLS handshake or certificate verification failed";
        case FC_NET_ERR_TIMEOUT: return "operation timed out";
        case FC_NET_ERR_IO: return "socket read/write failure";
        case FC_NET_ERR_PROTOCOL: return "malformed HTTP response";
        case FC_NET_ERR_FILE: return "local file read failed";
        case FC_NET_ERR_INFLATE: return "decompression failed";
        default: return "unknown error";
    }
}

/* ------------------------------------------------------------------ */
/* fc_net_fetch                                                        */
/* ------------------------------------------------------------------ */

static int is_redirect_status(int status) {
    return status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
}

static int fetch_one_hop(const char *url, const fc_net_opts *o,
                         fc_cookie_jar * CPLUS_NULLABLE jar, fc_hop *hop,
                         double deadline) {
    fc_url_parts parts;
    fc_conn conn;
    FCNetBuf head;
    int rc;
    rc = fc_url_parse(url, &parts);
    if (rc != FC_NET_OK) return rc;
    conn_init(&conn);
    rc = conn_open(&conn, &parts, o->insecure, deadline);
    if (rc != FC_NET_OK) { conn_close(&conn); return rc; }
    head.init();
    rc = build_request(&head, &parts, o, jar, url);
    if (rc == FC_NET_OK) rc = conn_write_all(&conn, head.data, head.n, deadline);
    if (rc == FC_NET_OK && g_fc_req_first && g_fc_req_body != NULL && g_fc_req_body_len > 0u)
        rc = conn_write_all(&conn, g_fc_req_body, (size_t)g_fc_req_body_len, deadline);
    if (g_fc_req_first)
        g_fc_req_first = 0;
    head.drop();
    if (rc == FC_NET_OK) rc = read_response(&conn, hop, deadline);
    conn_close(&conn);
    if (rc != FC_NET_OK) return rc;
    /* Record cookies from this hop before any redirect is followed. */
    if (jar) {
        for (uint32_t i = 0; i < hop->header_count; i++) {
            if (ci_eq(hop->headers[i].name, "Set-Cookie")) {
                (void)fc_cookie_jar_store(jar, hop->headers[i].value, url);
            }
        }
    }
    decode_response_body(hop, o->decompress);
    return FC_NET_OK;
}

int fc_net_fetch(const char *url, const fc_net_opts * CPLUS_NULLABLE opts_in,
                 fc_cookie_jar * CPLUS_NULLABLE jar, fc_http_response *resp) {
    fc_net_opts def;
    const fc_net_opts *o;
    double t0;
    char * CPLUS_NULLABLE current = NULL;
    char * CPLUS_NULLABLE cache_key = NULL;
    int redirects = 0;
    int rc = FC_NET_OK;

    if (!resp) return FC_NET_ERR_ARG;
    memset(resp, 0, sizeof(*resp));
    if (!url || !*url) return FC_NET_ERR_ARG;
    if (opts_in) o = opts_in;
    else { fc_net_opts_default(&def); o = &def; }
    t0 = now_ms();

    if (ci_starts(url, "data:")) {
        rc = fetch_data_url(url, resp);
        resp->elapsed_ms = (int64_t)(now_ms() - t0);
        return rc;
    }
    if (ci_starts(url, "file://")) {
        rc = fetch_file_url(url, resp);
        resp->elapsed_ms = (int64_t)(now_ms() - t0);
        return rc;
    }
    if (!ci_starts(url, "http://") && !ci_starts(url, "https://"))
        return FC_NET_ERR_SCHEME;

    current = xstrdup(url);
    cache_key = xstrdup(url);
    if (!current || !cache_key) {
        free(current);
        free(cache_key);
        return FC_NET_ERR_ARG;
    }

    for (;;) {
        fc_hop hop;
    FCNetBuf *fc_ref_0 = &hop.body;
        double deadline;
        int timeout_ms = o->timeout_ms > 0 ? o->timeout_ms : FC_NET_DEFAULT_TIMEOUT_MS;

        if (o->use_cache && redirects == 0) {
            if (cache_lookup(cache_key, resp)) {
                free(current);
                free(cache_key);
                resp->elapsed_ms = (int64_t)(now_ms() - t0);
                return FC_NET_OK;
            }
        }

        hop_init(&hop);
        deadline = now_ms() + (double)timeout_ms;
        rc = fetch_one_hop(current, o, jar, &hop, deadline);
        if (rc != FC_NET_OK) {
            hop_free(&hop);
            break;
        }

        if (is_redirect_status(hop.status) && o->follow_redirects && hop.location[0] &&
            redirects < o->max_redirects) {
            char next[4096];
            char *loc = xstrdup(hop.location);
            if (!loc) { rc = FC_NET_ERR_ARG; hop_free(&hop); break; }
            if (fc_net_resolve_url(current, loc, next, sizeof(next)) != 0) {
                free(loc);
                rc = FC_NET_ERR_URL;
                hop_free(&hop);
                break;
            }
            free(loc);
            hop_free(&hop);
            free(current);
            current = xstrdup(next);
            if (!current) { rc = FC_NET_ERR_ARG; break; }
            redirects++;
            continue;
        }

        resp->status = hop.status;
        resp->body_len = (uint32_t)hop.body.n;
        if (hop.body.n > 0) {
            resp->body = hop.body.data;
            hop.body.data = NULL;
            hop.body.n = hop.body.cap = 0;
        } else {
            fc_ref_0->drop();
            resp->body = NULL;
        }
        if (hop.content_type[0]) {
            copy_str(resp->content_type, sizeof(resp->content_type), hop.content_type);
        } else {
            copy_str(resp->content_type, sizeof(resp->content_type),
                     sniff_content_type(resp->body, resp->body_len));
        }
        copy_str(resp->final_url, sizeof(resp->final_url), current);
        resp->headers = hop.headers;
        resp->header_count = hop.header_count;
        hop.headers = NULL;
        hop.header_count = 0;
        hop.header_cap = 0;
        resp->elapsed_ms = (int64_t)(now_ms() - t0);

        if (o->use_cache && resp->status == 200 &&
            !has_token(hop.cache_control, "no-store") &&
            !has_token(hop.cache_control, "no-cache")) {
            cache_store(cache_key, resp);
        }
        free(current);
        free(cache_key);
        return FC_NET_OK;
    }

    free(current);
    free(cache_key);
    resp->elapsed_ms = (int64_t)(now_ms() - t0);
    return rc;
}

void fc_net_response_drop(fc_http_response *resp) {
    if (!resp) return;
    for (uint32_t i = 0; i < resp->header_count; i++) {
        free(resp->headers[i].name);
        free(resp->headers[i].value);
    }
    free(resp->headers);
    free(resp->body);
    memset(resp, 0, sizeof(*resp));
}

/* ------------------------------------------------------------------ */
/* Selftest (no network): URL resolve, cookies, inflate, data:/file:   */
/* ------------------------------------------------------------------ */

static int st_pass = 0;
static int st_fail = 0;

static void st_check(int cond, const char *name) {
    if (cond) st_pass++;
    else {
        st_fail++;
        fprintf(stderr, "fc_net selftest FAIL: %s\n", name);
    }
}

int fc_net_selftest(int verbose) {
    char out[512];
    st_pass = 0;
    st_fail = 0;

    st_check(fc_net_is_url("http://x/") == 1, "is_url http");
    st_check(fc_net_is_url("HTTPS://x/") == 1, "is_url https case");
    st_check(fc_net_is_url("file:///tmp/x") == 1, "is_url file");
    st_check(fc_net_is_url("data:text/plain,hi") == 1, "is_url data");
    st_check(fc_net_is_url("ftp://x/") == 0, "is_url ftp false");
    st_check(fc_net_is_url("page.html") == 0, "is_url path false");

    st_check(fc_net_resolve_url("https://example.com/old", "https://example.com/new", out, sizeof(out)) == 0 &&
             strcmp(out, "https://example.com/new") == 0, "resolve absolute");
    st_check(fc_net_resolve_url("https://example.com/page.html", "/new", out, sizeof(out)) == 0 &&
             strcmp(out, "https://example.com/new") == 0, "resolve root-relative");
    st_check(fc_net_resolve_url("https://example.com/dir/page.html", "other.html", out, sizeof(out)) == 0 &&
             strcmp(out, "https://example.com/dir/other.html") == 0, "resolve relative");
    st_check(fc_net_resolve_url("http://a.example/dir/page", "//cdn.example/x", out, sizeof(out)) == 0 &&
             strcmp(out, "http://cdn.example/x") == 0, "resolve protocol-relative");
    st_check(fc_net_resolve_url("http://a.example/a/b/../c", "d", out, sizeof(out)) == 0 &&
             strcmp(out, "http://a.example/a/d") == 0, "resolve dot segments");
    st_check(fc_net_resolve_url("http://a.example/p?q=1#frag", "#two", out, sizeof(out)) == 0 &&
             strcmp(out, "http://a.example/p?q=1#two") == 0, "resolve fragment");
    st_check(fc_net_resolve_url("http://a.example/p?q=1", "?r=2", out, sizeof(out)) == 0 &&
             strcmp(out, "http://a.example/p?r=2") == 0, "resolve query");

    /* Cookies */
    {
        fc_cookie_jar *jar = fc_cookie_jar_new();
        st_check(jar != NULL, "jar new");
        if (jar) {
            st_check(fc_cookie_jar_store(jar, "a=1; Path=/", "http://example.com/") == 0, "cookie store a");
            st_check(fc_cookie_jar_store(jar, "b=2; Path=/sub; HttpOnly", "http://example.com/") == 0, "cookie store b");
            st_check(fc_cookie_jar_store(jar, "c=3; Secure", "http://example.com/") == 0, "cookie store c");
            st_check(fc_cookie_jar_store(jar, "d=4; Domain=evil.example", "http://example.com/") != 0, "cookie domain reject");
            st_check(fc_cookie_jar_header(jar, "http://example.com/", out, sizeof(out)) > 0 &&
                     strcmp(out, "a=1") == 0, "cookie header http excludes secure");
            st_check(fc_cookie_jar_header(jar, "https://example.com/sub/x", out, sizeof(out)) > 0 &&
                     strcmp(out, "b=2; a=1; c=3") == 0, "cookie header https path order");
            st_check(fc_cookie_jar_store(jar, "a=9; Path=/; Max-Age=0", "http://example.com/") == 0, "cookie delete");
            st_check(fc_cookie_jar_header(jar, "http://example.com/", out, sizeof(out)) == 0, "cookie gone");
            fc_cookie_jar_drop(cplus_move(jar));
        }
    }

    /* Inflate: "hello" streams. */
    {
        static const unsigned char gz[] = {0x1f,0x8b,0x08,0x00,0x00,0x00,0x00,0x00,
                                           0x00,0xff,0xcb,0x48,0xcd,0xc9,0xc9,0x07,
                                           0x00,0x86,0xa6,0x10,0x36,0x05,0x00,0x00,0x00};
        static const unsigned char zl[] = {0x78,0x9c,0xcb,0x48,0xcd,0xc9,0xc9,0x07,
                                           0x00,0x06,0x2c,0x02,0x15};
        static const unsigned char rf[] = {0xcb,0x48,0xcd,0xc9,0xc9,0x07,0x00};
        unsigned char * CPLUS_NULLABLE d = NULL;
        uint32_t dl = 0;
        st_check(fc_net_inflate_gzip(gz, (uint32_t)sizeof(gz), &d, &dl) == 0 && dl == 5 && memcmp(d, "hello", 5) == 0, "inflate gzip");
        free(d); d = NULL; dl = 0;
        st_check(fc_net_inflate_deflate(zl, (uint32_t)sizeof(zl), &d, &dl) == 0 && dl == 5 && memcmp(d, "hello", 5) == 0, "inflate zlib");
        free(d); d = NULL; dl = 0;
        st_check(fc_net_inflate_deflate(rf, (uint32_t)sizeof(rf), &d, &dl) == 0 && dl == 5 && memcmp(d, "hello", 5) == 0, "inflate raw deflate");
        free(d); d = NULL; dl = 0;
        st_check(fc_net_inflate_gzip((const unsigned char *)"bad", 3, &d, &dl) != 0, "inflate gzip bad input");
        free(d);
    }

    /* data: URLs */
    {
        fc_http_response r;
        memset(&r, 0, sizeof(r));
        st_check(fc_net_fetch("data:text/plain;base64,SGVsbG8=", NULL, NULL, &r) == 0 &&
                 r.status == 200 && r.body_len == 5 && memcmp(r.body, "Hello", 5) == 0 &&
                 strcmp(r.content_type, "text/plain") == 0, "data base64");
        fc_net_response_drop(&r);
        memset(&r, 0, sizeof(r));
        st_check(fc_net_fetch("data:,<b>hi%20there</b>", NULL, NULL, &r) == 0 &&
                 r.body_len == 15 && memcmp(r.body, "<b>hi there</b>", 15) == 0, "data percent");
        fc_net_response_drop(&r);
    }

    if (verbose)
        fprintf(stderr, "fc_net: %s (%d checks, %d failures)\n",
                st_fail == 0 ? "PASS" : "FAIL", st_pass + st_fail, st_fail);
    return st_fail;
}

int fc_net_fetch_method(const char *url, const fc_net_opts *opts, fc_cookie_jar *jar,
                        const char *method, const unsigned char *body, uint32_t body_len,
                        fc_http_response *resp) {
    fc_net_opts def;
    fc_net_opts merged;
    const fc_net_opts *src;
    int rc;
    if (opts != (const fc_net_opts *)0) {
        src = opts;
    } else {
        fc_net_opts_default(&def);
        src = &def;
    }
    merged = *src;
    if (method != (const char *)0 && strcmp(method, "GET") != 0)
        merged.use_cache = 0;
    g_fc_req_method = method;
    g_fc_req_body = body;
    g_fc_req_body_len = body_len;
    g_fc_req_first = 1;
    rc = fc_net_fetch(url, &merged, jar, resp);
    g_fc_req_method = NULL;
    g_fc_req_body = NULL;
    g_fc_req_body_len = 0u;
    g_fc_req_first = 0;
    return rc;
}
