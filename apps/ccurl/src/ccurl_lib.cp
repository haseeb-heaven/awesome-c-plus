/* ccurl_lib.cp — HTTP/1.1 client engine for the ccurl library.
 *
 * Layers:
 *   - buffers, base64, percent-encoding, URL parse/resolve
 *   - zlib gzip/deflate decoding
 *   - cookie jar (RFC 6265 subset + Netscape cookies.txt)
 *   - connection: POSIX sockets + OpenSSL TLS 1.2/1.3, non-blocking I/O
 *     with deadline-driven poll()
 *   - request builder: methods, headers, chunked bodies, multipart forms
 *   - response reader: status line, headers, Content-Length / chunked /
 *     close-delimited bodies, 1xx skipping, trailers
 *   - redirect handling, connection reuse, Basic auth, progress callback
 *   - --selftest unit checks (no network)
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
#include <signal.h>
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
#include <cplus/cplus.h>
#include <cplus/vector.h>
#include <cplus/string.h>
#include "ccurl.hp"

#ifdef MSG_NOSIGNAL
#define CCURL_SEND_FLAGS MSG_NOSIGNAL
#else
#define CCURL_SEND_FLAGS 0
#endif

/* ------------------------------------------------------------------ */
/* Small utilities                                                     */
/* ------------------------------------------------------------------ */

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1000000.0;
}

static char * CPLUS_NULLABLE dup_alloc(const char *s) {
    size_t n;
    char *p;
    if (!s) return NULL;
    n = strlen(s) + 1;
    p = (char *)cplus_alloc(n);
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
    char *p = s;
    while (*p) {
        *p = (char)tolower((unsigned char)*p);
        p++;
    }
}

/* Case-insensitive substring search (portable strcasestr). */
static const char * CPLUS_NULLABLE ci_find(const char *hay, const char *needle) {
    size_t nl;
    if (!hay || !needle) return NULL;
    nl = strlen(needle);
    if (nl == 0) return hay;
    for (; *hay; hay++) {
        if (strncasecmp(hay, needle, nl) == 0) return hay;
    }
    return NULL;
}

/* Case-insensitive token test inside a header value ("close", "chunked"). */
static int has_token(const char *value, const char *token) {
    size_t tl = strlen(token);
    const char *p = value;
    while (p && *p) {
        while (*p == ' ' || *p == '\t' || *p == ',') p++;
        if (*p == '\0') break;
        const char *e = p;
        while (*e && *e != ',' && *e != ';' && *e != ' ' && *e != '\t') e++;
        if ((size_t)(e - p) == tl && strncasecmp(p, token, tl) == 0) return 1;
        p = e;
        while (*p && *p != ',') p++;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Cookie records and parsing helpers                                  */
/* ------------------------------------------------------------------ */

typedef struct cookie_item {
    char name[128];
    char value[512];
    char domain[256];
    char path[256];
    long long expires; /* unix seconds, 0 = session cookie */
    int secure;
    int httponly;
    int host_only;
} cookie_item;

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

static long long parse_http_date(const char *s) {
    static const char *months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                   "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    const char *p;
    int day = 0, year = 0, hh = 0, mm = 0, ss = 0, mi = -1, i;
    char mon[8] = {0};
    if (!s) return 0;
    p = strchr(s, ',');
    p = p ? p + 1 : s;
    while (*p == ' ') p++;
    if (sscanf(p, "%d %3s %d %d:%d:%d", &day, mon, &year, &hh, &mm, &ss) < 6) {
        if (sscanf(p, "%d-%3s-%d %d:%d:%d", &day, mon, &year, &hh, &mm, &ss) < 6)
            return -1;
    }
    if (year < 100) year += (year < 70) ? 2000 : 1900;
    for (i = 0; i < 12; i++) {
        if (strncasecmp(mon, months[i], 3) == 0) { mi = i; break; }
    }
    if (mi < 0 || day < 1 || day > 31) return -1;
    return days_from_civil(year, mi + 1, day) * 86400LL +
           (long long)hh * 3600 + (long long)mm * 60 + ss;
}

static int domain_matches(const char *host, const char *domain) {
    size_t hl = strlen(host), dl = strlen(domain);
    if (dl == 0 || dl > hl) return 0;
    if (strcasecmp(host, domain) == 0) return 1;
    if (hl > dl && strcasecmp(host + hl - dl, domain) == 0 &&
        host[hl - dl - 1] == '.')
        return 1;
    return 0;
}

static int path_matches(const char *req_path, const char *cpath) {
    size_t cl = strlen(cpath), rl = strlen(req_path);
    if (cl == 0) return 1;
    if (rl < cl) return 0;
    if (strncmp(req_path, cpath, cl) != 0) return 0;
    if (rl == cl) return 1;
    if (cpath[cl - 1] == '/') return 1;
    return req_path[cl] == '/';
}

/* ------------------------------------------------------------------ */
/* Byte buffer and text helpers (C+ stdlib containers)                 */
/* ------------------------------------------------------------------ */

class ByteBuf {
    vector<unsigned char, arena> bytes;

    ByteBuf() { }
    void drop(void) { this->bytes.drop(); }
    void clear(void) { this->bytes.clear(); }
    size_t len(void) { return this->bytes.len(); }
    unsigned char get(size_t i) { return this->bytes.get(i); }
    void pushb(unsigned char c) { this->bytes.push(c); }
    void append(const void *p, size_t n) {
        const unsigned char *q = (const unsigned char *)p;
        size_t i;
        for (i = 0; i < n; i++) this->bytes.push(q[i]);
    }
    void add_str(const char *s) { size_t n = strlen(s); size_t i; for (i = 0; i < n; i++) this->bytes.push((unsigned char)s[i]); }
};

static void bytes_printf(ByteBuf *b, const char *fmt, ...) {
    char tmp[8192];
    va_list ap;
    int n;
    size_t l;
    va_start(ap, fmt);
    n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (n < 0) return;
    l = (size_t)n;
    if (l >= sizeof(tmp)) l = sizeof(tmp) - 1;
    b->append(tmp, l);
}

class Text {
    string<arena> s;

    Text() { }
    void drop(void) { this->s.drop(); }
    void clear(void) { this->s.clear(); }
    void push(char ch) { this->s.push(ch); }
    void append(const char *p) { this->s.append(p); }
    void append_n(const char *p, size_t n) {
        size_t i;
        for (i = 0; i < n; i++) this->s.push(p[i]);
    }
    const char *c_str(void) { return this->s.c_str(); }
    size_t length(void) { return this->s.length(); }
    char pop(void) { return this->s.pop(); }
};

static void text_printf(Text *s, const char *fmt, ...) {
    char tmp[8192];
    va_list ap;
    int n;
    size_t l;
    va_start(ap, fmt);
    n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (n < 0) return;
    l = (size_t)n;
    if (l >= sizeof(tmp)) l = sizeof(tmp) - 1;
    s->append_n(tmp, l);
}

/* ------------------------------------------------------------------ */
/* Base64 and percent encoding                                         */
/* ------------------------------------------------------------------ */

int ccurl_base64_encode(const unsigned char *in, size_t len, char *out,
                        size_t outsz) {
    static const char tbl[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t i = 0, o = 0;
    if (!out || outsz == 0) return -1;
    while (i + 2 < len) {
        unsigned v = ((unsigned)in[i] << 16) | ((unsigned)in[i + 1] << 8) | in[i + 2];
        if (o + 5 > outsz) return -1;
        out[o++] = tbl[(v >> 18) & 63];
        out[o++] = tbl[(v >> 12) & 63];
        out[o++] = tbl[(v >> 6) & 63];
        out[o++] = tbl[v & 63];
        i += 3;
    }
    if (i < len) {
        unsigned v = (unsigned)in[i] << 16;
        int rem = (int)(len - i);
        if (rem == 2) v |= (unsigned)in[i + 1] << 8;
        if (o + 5 > outsz) return -1;
        out[o++] = tbl[(v >> 18) & 63];
        out[o++] = tbl[(v >> 12) & 63];
        out[o++] = rem == 2 ? tbl[(v >> 6) & 63] : '=';
        out[o++] = '=';
    }
    out[o] = '\0';
    return (int)o;
}

int ccurl_url_encode(const char *in, char *out, size_t outsz) {
    static const char hex[] = "0123456789ABCDEF";
    size_t o = 0;
    if (!in || !out || outsz == 0) return -1;
    for (; *in; in++) {
        unsigned char c = (unsigned char)*in;
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            if (o + 2 > outsz) return -1;
            out[o++] = (char)c;
        } else {
            if (o + 4 > outsz) return -1;
            out[o++] = '%';
            out[o++] = hex[c >> 4];
            out[o++] = hex[c & 15];
        }
    }
    out[o] = '\0';
    return (int)o;
}

/* ------------------------------------------------------------------ */
/* URL parsing                                                         */
/* ------------------------------------------------------------------ */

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

int ccurl_url_parse(const char *url, ccurl_url *out) {
    const char *p, *auth_end, *host_start, *host_end, *colon;
    const char *path_start;
    size_t sl;
    if (!out) return CCURL_ERR_URL_MALFORMED;
    memset(out, 0, sizeof(*out));
    if (!url || !*url) return CCURL_ERR_URL_MALFORMED;
    for (p = url; *p; p++) {
        if ((unsigned char)*p <= 0x20 || (unsigned char)*p == 0x7f)
            return CCURL_ERR_URL_MALFORMED;
    }
    p = strstr(url, "://");
    if (p) {
        sl = (size_t)(p - url);
        if (sl == 0 || sl >= sizeof(out->scheme)) return CCURL_ERR_URL_MALFORMED;
        memcpy(out->scheme, url, sl);
        out->scheme[sl] = '\0';
        lower_str(out->scheme);
        p += 3;
    } else {
        /* No "://": "host:port/path" defaults to http, but "ftp:..." or
         * "mailto:..." is an unsupported scheme. */
        const char *slash = strchr(url, '/');
        const char *c = strchr(url, ':');
        if (c && (!slash || c < slash)) {
            const char *q = c + 1;
            while (*q && *q != '/') q++;
            int numeric = (q > c + 1);
            const char *t;
            for (t = c + 1; t < q; t++) if (!isdigit((unsigned char)*t)) { numeric = 0; break; }
            if (!numeric) return CCURL_ERR_UNSUPPORTED_PROTOCOL;
        }
        strcpy(out->scheme, "http");
        p = url;
    }
    if (strcmp(out->scheme, "http") != 0 && strcmp(out->scheme, "https") != 0)
        return CCURL_ERR_UNSUPPORTED_PROTOCOL;
    out->is_tls = strcmp(out->scheme, "https") == 0;
    out->port = out->is_tls ? 443 : 80;

    auth_end = p;
    while (*auth_end && *auth_end != '/' && *auth_end != '?' && *auth_end != '#')
        auth_end++;
    if (auth_end == p) return CCURL_ERR_URL_MALFORMED;

    /* userinfo@host */
    host_start = p;
    {
        const char * CPLUS_NULLABLE at = NULL;
        const char *q;
        for (q = p; q < auth_end; q++) if (*q == '@') at = q;
        if (at) {
            const char *c = memchr(p, ':', (size_t)(at - p));
            size_t ul = c ? (size_t)(c - p) : (size_t)(at - p);
            if (ul >= sizeof(out->user)) return CCURL_ERR_URL_MALFORMED;
            memcpy(out->user, p, ul);
            out->user[ul] = '\0';
            if (c) {
                size_t pl = (size_t)(at - c - 1);
                if (pl >= sizeof(out->pass)) return CCURL_ERR_URL_MALFORMED;
                memcpy(out->pass, c + 1, pl);
                out->pass[pl] = '\0';
            }
            out->has_auth = 1;
            host_start = at + 1;
        }
    }
    if (host_start >= auth_end) return CCURL_ERR_URL_MALFORMED;

    if (*host_start == '[') {
        host_end = memchr(host_start, ']', (size_t)(auth_end - host_start));
        if (!host_end) return CCURL_ERR_URL_MALFORMED;
        {
            size_t hl = (size_t)(host_end - host_start - 1);
            if (hl == 0 || hl >= sizeof(out->host)) return CCURL_ERR_URL_MALFORMED;
            memcpy(out->host, host_start + 1, hl);
            out->host[hl] = '\0';
        }
        if (host_end + 1 < auth_end) {
            if (host_end[1] != ':') return CCURL_ERR_URL_MALFORMED;
            int prt = parse_port(host_end + 2, (size_t)(auth_end - host_end - 2));
            if (prt < 0) return CCURL_ERR_URL_MALFORMED;
            out->port = prt;
        }
    } else {
        colon = memchr(host_start, ':', (size_t)(auth_end - host_start));
        host_end = colon ? colon : auth_end;
        {
            size_t hl = (size_t)(host_end - host_start);
            if (hl == 0 || hl >= sizeof(out->host)) return CCURL_ERR_URL_MALFORMED;
            memcpy(out->host, host_start, hl);
            out->host[hl] = '\0';
        }
        if (colon) {
            int prt = parse_port(colon + 1, (size_t)(auth_end - colon - 1));
            if (prt < 0) return CCURL_ERR_URL_MALFORMED;
            out->port = prt;
        }
    }
    lower_str(out->host);

    /* request target: path + query, fragment dropped */
    path_start = auth_end;
    if (*path_start == '\0' || *path_start == '#') {
        strcpy(out->path, "/");
    } else if (*path_start == '?') {
        Text tb = Text();
        const char *e = path_start;
        size_t ti;
        tb.push('/');
        while (*e && *e != '#') e++;
        for (ti = 0; ti < (size_t)(e - path_start); ti++) tb.push(path_start[ti]);
        if (tb.length() >= sizeof(out->path)) { tb.drop(); return CCURL_ERR_URL_MALFORMED; }
        memcpy(out->path, tb.c_str(), tb.length() + 1);
        tb.drop();
    } else {
        const char *e = path_start;
        size_t pl;
        while (*e && *e != '#') e++;
        pl = (size_t)(e - path_start);
        if (pl >= sizeof(out->path)) return CCURL_ERR_URL_MALFORMED;
        memcpy(out->path, path_start, pl);
        out->path[pl] = '\0';
    }
    return CCURL_OK;
}

/* Remove "." and ".." segments from an absolute path (RFC 3986 5.2.4). */
static void normalize_path(const char *in, Text *out) {
    vector<int, arena> seg_start;
    vector<int, arena> seg_len;
    const char *p = in;
    int trailing_slash = 0;
    while (*p) {
        const char *e;
        while (*p == '/') p++;
        if (*p == '\0') break;
        e = p;
        while (*e && *e != '/') e++;
        if ((size_t)(e - p) == 1 && p[0] == '.') {
            /* skip */
        } else if ((size_t)(e - p) == 2 && p[0] == '.' && p[1] == '.') {
            if (seg_start.len() > 0) {
                int dropped_start = seg_start.pop();
                int dropped_len = seg_len.pop();
                (void)dropped_start;
                (void)dropped_len;
            }
        } else {
            seg_start.push((int)(p - in));
            seg_len.push((int)(e - p));
        }
        trailing_slash = (*e == '/');
        p = e;
    }
    out->clear();
    out->push('/');
    for (size_t i = 0; i < seg_start.len(); i++) {
        int st = seg_start.get(i);
        int ln = seg_len.get(i);
        if (i > 0) out->push('/');
        out->append_n(in + st, (size_t)ln);
    }
    if (trailing_slash && out->length() > 1 && seg_start.len() > 0) out->push('/');
    seg_start.drop();
    seg_len.drop();
}

int ccurl_url_resolve(const char *base, const char *location, char *out,
                      size_t outsz) {
    const char *bs, *auth_start, *q, *path_end;
    size_t prefix_len;
    if (!base || !location || !out || outsz == 0) return -1;
    if (*location == '\0') {
        if (strlen(base) + 1 > outsz) return -1;
        strcpy(out, base);
        return 0;
    }
    if (strstr(location, "://")) {
        if (strlen(location) + 1 > outsz) return -1;
        strcpy(out, location);
        return 0;
    }
    bs = strstr(base, "://");
    if (!bs) return -1;
    auth_start = bs + 3;
    if (location[0] == '/' && location[1] == '/') {
        Text tb = Text();
        size_t i;
        for (i = 0; i < (size_t)(bs - base) + 1; i++) tb.push(base[i]);
        tb.append(location);
        if (tb.length() + 1 > outsz) { tb.drop(); return -1; }
        memcpy(out, tb.c_str(), tb.length() + 1);
        tb.drop();
        return 0;
    }
    q = auth_start;
    while (*q && *q != '/' && *q != '?' && *q != '#') q++;
    if (location[0] == '/') {
        if ((size_t)(q - base) + strlen(location) + 1 > outsz) return -1;
        snprintf(out, outsz, "%.*s%s", (int)(q - base), base, location);
        return 0;
    }
    if (location[0] == '?') {
        path_end = q;
        while (*path_end && *path_end != '?' && *path_end != '#') path_end++;
        if ((size_t)(path_end - base) + strlen(location) + 1 > outsz) return -1;
        snprintf(out, outsz, "%.*s%s", (int)(path_end - base), base, location);
        return 0;
    }
    if (location[0] == '#') {
        path_end = q;
        while (*path_end && *path_end != '#') path_end++;
        if ((size_t)(path_end - base) + 1 > outsz) return -1;
        snprintf(out, outsz, "%.*s", (int)(path_end - base), base);
        return 0;
    }
    /* relative path: replace the last segment of the base path */
    prefix_len = (size_t)(q - base);
    {
        char base_path[2048];
        const char *pe = q;
        const char *last_slash;
        Text tb = Text();
        Text res = Text();
        Text npath = Text();
        const char *full;
        const char *slash;
        size_t pre;
        size_t i;
        while (*pe && *pe != '?' && *pe != '#') pe++;
        if ((size_t)(pe - q) >= sizeof(base_path)) return -1;
        memcpy(base_path, q, (size_t)(pe - q));
        base_path[pe - q] = '\0';
        last_slash = strrchr(base_path, '/');
        if (last_slash) base_path[last_slash - base_path + 1] = '\0';
        else strcpy(base_path, "/");
        for (i = 0; i < prefix_len; i++) tb.push(base[i]);
        tb.append(base_path);
        {
            const char *le = location;
            while (*le && *le != '#') le++;
            for (i = 0; i < (size_t)(le - location); i++) tb.push(location[i]);
        }
        if (tb.length() >= 8192) { tb.drop(); res.drop(); return -1; }
        full = tb.c_str();
        slash = strstr(full + prefix_len, "/");
        if (slash) {
            pre = (size_t)(slash - full);
            normalize_path(slash, &npath);
            for (i = 0; i < pre; i++) res.push(full[i]);
            res.append(npath.c_str());
        } else {
            res.append(full);
        }
        if (res.length() + 1 > outsz) {
            npath.drop();
            res.drop();
            tb.drop();
            return -1;
        }
        memcpy(out, res.c_str(), res.length() + 1);
        npath.drop();
        res.drop();
        tb.drop();
        return 0;
    }
}

/* ------------------------------------------------------------------ */
/* gzip / deflate                                                      */
/* ------------------------------------------------------------------ */

static int inflate_with(const unsigned char *src, size_t len, int wbits,
                        ByteBuf *out) {
    z_stream zs;
    int rc;
    size_t in_off = 0;
    unsigned char inbuf[4096];
    memset(&zs, 0, sizeof(zs));
    if (inflateInit2(&zs, wbits) != Z_OK) return -1;
    zs.next_in = (Bytef *)0;
    zs.avail_in = 0;
    for (;;) {
        unsigned char tmp[32768];
        size_t have;
        if (zs.avail_in == 0 && in_off < len) {
            size_t n = len - in_off;
            if (n > sizeof(inbuf)) n = sizeof(inbuf);
            memcpy(inbuf, src + in_off, n);
            in_off += n;
            zs.next_in = (Bytef *)inbuf;
            zs.avail_in = (uInt)n;
        }
        zs.next_out = tmp;
        zs.avail_out = (uInt)sizeof(tmp);
        rc = inflate(&zs, Z_NO_FLUSH);
        have = sizeof(tmp) - zs.avail_out;
        if (have) out->append(tmp, have);
        if (rc == Z_STREAM_END) break;
        if (rc != Z_OK) break;
        if (zs.avail_in == 0 && in_off >= len && have == 0) break;
    }
    inflateEnd(&zs);
    if (rc != Z_STREAM_END) return -1;
    return 0;
}

/* encoding: 0 = gzip (or zlib-wrapped), 1 = deflate (zlib or raw). */
static int gunzip_raw(const unsigned char *src, size_t len, int encoding,
                      ByteBuf *out) {
    if (encoding == 0) return inflate_with(src, len, 15 + 32, out);
    if (inflate_with(src, len, 15, out) == 0) return 0;
    out->clear();
    return inflate_with(src, len, -15, out);
}

int ccurl_gunzip(const unsigned char *src, size_t len, int encoding,
                 unsigned char **out, size_t *out_len) {
    ByteBuf buf = ByteBuf();
    size_t n, i;
    unsigned char *p;
    if (!src || !out || !out_len) return -1;
    if (gunzip_raw(src, len, encoding, &buf) != 0) { buf.drop(); return -1; }
    n = buf.len();
    p = (unsigned char *)cplus_alloc(n > 0 ? n : 1);
    if (!p) { buf.drop(); return -1; }
    for (i = 0; i < n; i++) p[i] = buf.get(i);
    *out = p;
    *out_len = n;
    buf.drop();
    return 0;
}

/* ------------------------------------------------------------------ */
/* Cookie jar                                                          */
/* ------------------------------------------------------------------ */

class CookieJar {
    vector<cookie_item, arena> items;

    CookieJar() { }

    void drop(void) { this->items.drop(); }

    int count(void) { return (int)this->items.len(); }

    void store(cookie_item *c) {
        int i;
        /* delete on expiry */
        if (c->expires != 0 && c->expires <= (long long)time(NULL)) {
            for (i = 0; i < (int)this->items.len(); i++) {
                cookie_item it = this->items.get((size_t)i);
                if (strcmp(it.name, c->name) == 0 &&
                    strcasecmp(it.domain, c->domain) == 0 &&
                    strcmp(it.path, c->path) == 0) {
                    this->items.erase((size_t)i);
                    return;
                }
            }
            return;
        }
        for (i = 0; i < (int)this->items.len(); i++) {
            cookie_item it = this->items.get((size_t)i);
            if (strcmp(it.name, c->name) == 0 &&
                strcasecmp(it.domain, c->domain) == 0 &&
                strcmp(it.path, c->path) == 0) {
                this->items.set((size_t)i, *c);
                return;
            }
        }
        this->items.push(*c);
    }

    /* Parse one Set-Cookie header value. Returns 1 if stored. */
    int parse_set_cookie(const char *value, const char *host,
                         const char *req_path, int is_tls) {
        cookie_item c;
        const char *semi, *eq;
        char attr_val[512];
        int have_max_age = 0;
        long long max_age = 0;
        memset(&c, 0, sizeof(c));
        if (!value) return 0;
        while (*value == ' ' || *value == '\t') value++;
        semi = strchr(value, ';');
        eq = strchr(value, '=');
        if (!eq || (semi && eq > semi)) return 0;
        {
            size_t nl = (size_t)(eq - value);
            if (nl == 0 || nl >= sizeof(c.name)) return 0;
            memcpy(c.name, value, nl);
            c.name[nl] = '\0';
            /* trim trailing spaces in name */
            while (nl > 0 && (c.name[nl - 1] == ' ' || c.name[nl - 1] == '\t')) c.name[--nl] = '\0';
        }
        {
            const char *ve = semi ? semi : value + strlen(value);
            size_t vl = (size_t)(ve - eq - 1);
            if (vl >= sizeof(c.value)) vl = sizeof(c.value) - 1;
            memcpy(c.value, eq + 1, vl);
            c.value[vl] = '\0';
        }
        copy_str(c.domain, sizeof(c.domain), host);
        lower_str(c.domain);
        c.host_only = 1;
        c.path[0] = '\0';
        /* Default path: directory of the request path. */
        {
            const char *slash = strrchr(req_path, '/');
            if (!slash) strcpy(c.path, "/");
            else {
                size_t pl = (size_t)(slash - req_path) + 1;
                if (pl >= sizeof(c.path)) pl = sizeof(c.path) - 1;
                memcpy(c.path, req_path, pl);
                c.path[pl] = '\0';
                if (pl > 1 && c.path[pl - 1] == '/') c.path[pl - 1] = '\0';
                if (c.path[0] == '\0') strcpy(c.path, "/");
            }
        }
        for (semi = strchr(value, ';'); semi; semi = strchr(semi + 1, ';')) {
            const char *a = semi + 1;
            const char *ae;
            const char *aeq;
            while (*a == ' ' || *a == '\t') a++;
            ae = strchr(a, ';');
            if (!ae) ae = a + strlen(a);
            aeq = memchr(a, '=', (size_t)(ae - a));
            if (!aeq) {
                size_t ll = (size_t)(ae - a);
                while (ll > 0 && (a[ll - 1] == ' ' || a[ll - 1] == '\t')) ll--;
                copy_str(attr_val, sizeof(attr_val), "");
                if (ll < sizeof(attr_val)) {
                    memcpy(attr_val, a, ll);
                    attr_val[ll] = '\0';
                }
                if (strcasecmp(attr_val, "Secure") == 0) c.secure = 1;
                else if (strcasecmp(attr_val, "HttpOnly") == 0) c.httponly = 1;
                continue;
            }
            {
                size_t nl = (size_t)(aeq - a);
                size_t vl = (size_t)(ae - aeq - 1);
                char name[64], val[512];
                while (nl > 0 && (a[nl - 1] == ' ' || a[nl - 1] == '\t')) nl--;
                if (nl >= sizeof(name)) nl = sizeof(name) - 1;
                memcpy(name, a, nl);
                name[nl] = '\0';
                if (vl >= sizeof(val)) vl = sizeof(val) - 1;
                memcpy(val, aeq + 1, vl);
                val[vl] = '\0';
                while (vl > 0 && (val[vl - 1] == ' ' || val[vl - 1] == '\t')) val[--vl] = '\0';
                if (strcasecmp(name, "Domain") == 0) {
                    const char *d = val;
                    if (*d == '.') d++;
                    lower_str(val);
                    if (*d && domain_matches(host, d)) {
                        copy_str(c.domain, sizeof(c.domain), d);
                        c.host_only = 0;
                    } else {
                        return 0; /* cookie for a foreign domain */
                    }
                } else if (strcasecmp(name, "Path") == 0) {
                    if (val[0] == '/') copy_str(c.path, sizeof(c.path), val);
                } else if (strcasecmp(name, "Expires") == 0) {
                    long long t = parse_http_date(val);
                    if (t >= 0 && !have_max_age) c.expires = (t <= 0 ? 1 : t);
                } else if (strcasecmp(name, "Max-Age") == 0) {
                    long long ma = strtoll(val, NULL, 10);
                    have_max_age = 1;
                    max_age = ma;
                }
            }
        }
        if (have_max_age) {
            if (max_age <= 0) c.expires = 1; /* in the past -> delete */
            else c.expires = (long long)time(NULL) + max_age;
        }
        if (c.secure && !is_tls) return 0;
        this->store(&c);
        return 1;
    }

    int header(const char *host, const char *path, int is_tls, char *out,
               size_t outsz) {
        size_t o = 0;
        long long now = (long long)time(NULL);
        int i;
        if (outsz == 0) return 0;
        out[0] = '\0';
        for (i = 0; i < (int)this->items.len(); i++) {
            cookie_item c = this->items.get((size_t)i);
            int ok;
            if (c.expires != 0 && c.expires <= now) continue;
            if (c.secure && !is_tls) continue;
            ok = c.host_only ? (strcasecmp(host, c.domain) == 0)
                             : domain_matches(host, c.domain);
            if (!ok) continue;
            if (!path_matches(path, c.path)) continue;
            {
                int n = snprintf(out + o, outsz - o, "%s%s=%s", o ? "; " : "", c.name, c.value);
                if (n < 0 || (size_t)n >= outsz - o) return -1;
                o += (size_t)n;
            }
        }
        return (int)o;
    }

    int load_file(const char *path) {
        FILE *f = fopen(path, "r");
        char line[8192];
        if (!f) return -1;
        while (fgets(line, sizeof(line), f)) {
            char *p = line;
            char *field[7];
            int nf = 0;
            size_t l = strlen(p);
            while (l > 0 && (p[l - 1] == '\n' || p[l - 1] == '\r')) p[--l] = '\0';
            if (l == 0) continue;
            if (p[0] == '#') {
                if (strncmp(p, "#HttpOnly_", 10) != 0) continue;
                p += 10;
            }
            field[nf] = p;
            nf = 1;
            for (char *q = p; *q && nf < 7; q++) {
                if (*q == '\t') {
                    *q = '\0';
                    field[nf++] = q + 1;
                }
            }
            if (nf < 7) continue;
            {
                cookie_item c;
                memset(&c, 0, sizeof(c));
                copy_str(c.domain, sizeof(c.domain), field[0]);
                if (c.domain[0] == '.') memmove(c.domain, c.domain + 1, strlen(c.domain));
                lower_str(c.domain);
                c.host_only = (strcasecmp(field[1], "TRUE") != 0) ? 1 : 0;
                copy_str(c.path, sizeof(c.path), field[2]);
                c.secure = (strcasecmp(field[3], "TRUE") == 0);
                c.expires = strtoll(field[4], NULL, 10);
                copy_str(c.name, sizeof(c.name), field[5]);
                copy_str(c.value, sizeof(c.value), field[6]);
                c.httponly = 0;
                if (c.name[0] == '\0') continue;
                if (c.expires != 0 && c.expires <= (long long)time(NULL)) continue;
                this->store(&c);
            }
        }
        fclose(f);
        return 0;
    }

    int save_file(const char *path) {
        FILE *f = fopen(path, "w");
        int i;
        if (!f) return -1;
        fprintf(f, "# Netscape HTTP Cookie File\n");
        fprintf(f, "# https://curl.se/docs/http-cookies.html\n");
        fprintf(f, "# Written by ccurl %s. This file was generated by a program.\n\n", CCURL_VERSION);
        for (i = 0; i < (int)this->items.len(); i++) {
            cookie_item c = this->items.get((size_t)i);
            fprintf(f, "%s%s\t%s\t%s\t%s\t%lld\t%s\t%s\n",
                    c.httponly ? "#HttpOnly_" : "", c.domain,
                    c.host_only ? "FALSE" : "TRUE", c.path,
                    c.secure ? "TRUE" : "FALSE", c.expires, c.name, c.value);
        }
        if (fclose(f) != 0) return -1;
        return 0;
    }
};

static CookieJar *jar_new(void) {
    CookieJar tmp = CookieJar();
    CookieJar *p = (CookieJar *)cplus_alloc(sizeof(CookieJar));
    if (!p) return NULL;
    *p = cplus_move(tmp);
    return p;
}

/* ------------------------------------------------------------------ */
/* Options / response lifecycle                                        */
/* ------------------------------------------------------------------ */

void ccurl_opts_init(ccurl_opts *o) {
    memset(o, 0, sizeof(*o));
    strcpy(o->user_agent, CCURL_USER_AGENT);
    o->keep_alive = 1;
}

void ccurl_opts_free(ccurl_opts *o) {
    int i;
    if (!o) return;
    if (o->body) { cplus_release(o->body); o->body = NULL; }
    o->body_len = 0;
    for (i = 0; i < o->header_count; i++) {
        if (o->headers[i]) { cplus_release(o->headers[i]); o->headers[i] = NULL; }
    }
    o->header_count = 0;
}

int ccurl_opts_add_header(ccurl_opts *o, const char *line) {
    if (!o || !line) return CCURL_ERR_INIT;
    if (o->header_count >= CCURL_MAX_HEADERS) return CCURL_ERR_OUT_OF_MEMORY;
    if (strchr(line, '\r') || strchr(line, '\n')) return CCURL_ERR_URL_MALFORMED;
    o->headers[o->header_count] = dup_alloc(line);
    if (!o->headers[o->header_count]) return CCURL_ERR_OUT_OF_MEMORY;
    o->header_count++;
    return CCURL_OK;
}

int ccurl_opts_add_header_kv(ccurl_opts *o, const char *name, const char *value) {
    char line[1536];
    snprintf(line, sizeof(line), "%s: %s", name, value);
    return ccurl_opts_add_header(o, line);
}

int ccurl_opts_set_body(ccurl_opts *o, const void *data, size_t len) {
    if (o->body) { cplus_release(o->body); o->body = NULL; }
    o->body = (char *)cplus_alloc(len + 1);
    if (!o->body) { o->body_len = 0; return CCURL_ERR_OUT_OF_MEMORY; }
    if (len) memcpy(o->body, data, len);
    o->body[len] = '\0';
    o->body_len = len;
    return CCURL_OK;
}

int ccurl_opts_append_body(ccurl_opts *o, const void *data, size_t len,
                           int join_with_amp) {
    size_t add = len + (join_with_amp && o->body_len > 0 ? 1 : 0);
    char *nb;
    if (o->body) nb = (char *)cplus_realloc(o->body, o->body_len + add + 1);
    else nb = (char *)cplus_alloc(o->body_len + add + 1);
    if (!nb) return CCURL_ERR_OUT_OF_MEMORY;
    o->body = nb;
    if (join_with_amp && o->body_len > 0) o->body[o->body_len++] = '&';
    if (len) memcpy(o->body + o->body_len, data, len);
    o->body_len += len;
    o->body[o->body_len] = '\0';
    return CCURL_OK;
}

int ccurl_opts_set_upload(ccurl_opts *o, const char *path) {
    if (!o || !path) return CCURL_ERR_INIT;
    copy_str(o->upload_path, sizeof(o->upload_path), path);
    return CCURL_OK;
}

static void guess_content_type(const char *filename, char *out, size_t outsz) {
    const char *dot = strrchr(filename, '.');
    if (!dot) { copy_str(out, outsz, "application/octet-stream"); return; }
    if (strcasecmp(dot, ".png") == 0) copy_str(out, outsz, "image/png");
    else if (strcasecmp(dot, ".jpg") == 0 || strcasecmp(dot, ".jpeg") == 0) copy_str(out, outsz, "image/jpeg");
    else if (strcasecmp(dot, ".gif") == 0) copy_str(out, outsz, "image/gif");
    else if (strcasecmp(dot, ".txt") == 0) copy_str(out, outsz, "text/plain");
    else if (strcasecmp(dot, ".html") == 0 || strcasecmp(dot, ".htm") == 0) copy_str(out, outsz, "text/html");
    else if (strcasecmp(dot, ".json") == 0) copy_str(out, outsz, "application/json");
    else if (strcasecmp(dot, ".pdf") == 0) copy_str(out, outsz, "application/pdf");
    else if (strcasecmp(dot, ".csv") == 0) copy_str(out, outsz, "text/csv");
    else if (strcasecmp(dot, ".zip") == 0) copy_str(out, outsz, "application/zip");
    else copy_str(out, outsz, "application/octet-stream");
}

int ccurl_opts_add_form(ccurl_opts *o, const char *spec) {
    const char *eq;
    ccurl_form_part *p;
    char *v;
    if (!o || !spec) return CCURL_ERR_INIT;
    if (o->form_count >= CCURL_MAX_FORM_PARTS) return CCURL_ERR_OUT_OF_MEMORY;
    eq = strchr(spec, '=');
    if (!eq || eq == spec) return CCURL_ERR_URL_MALFORMED;
    p = &o->forms[o->form_count];
    memset(p, 0, sizeof(*p));
    {
        size_t nl = (size_t)(eq - spec);
        if (nl >= sizeof(p->name)) return CCURL_ERR_URL_MALFORMED;
        memcpy(p->name, spec, nl);
        p->name[nl] = '\0';
    }
    v = dup_alloc(eq + 1);
    if (!v) return CCURL_ERR_OUT_OF_MEMORY;
    /* optional ;type=... for file parts */
    if (v[0] == '@' || v[0] == '<') {
        char *tp = strstr(v, ";type=");
        if (tp) {
            copy_str(p->content_type, sizeof(p->content_type), tp + 6);
            *tp = '\0';
        }
        p->kind = (v[0] == '@') ? CCURL_FORM_FILE : CCURL_FORM_FILE_CONTENT;
        copy_str(p->filename, sizeof(p->filename), v + 1);
        if (p->content_type[0] == '\0' && p->kind == CCURL_FORM_FILE)
            guess_content_type(p->filename, p->content_type, sizeof(p->content_type));
        else if (p->content_type[0] == '\0')
            strcpy(p->content_type, "application/octet-stream");
        cplus_release(v);
    } else {
        p->kind = CCURL_FORM_LITERAL;
        copy_str(p->value, sizeof(p->value), v);
        cplus_release(v);
    }
    o->form_count++;
    return CCURL_OK;
}

void ccurl_response_init(ccurl_response *r) {
    memset(r, 0, sizeof(*r));
}

void ccurl_response_free(ccurl_response *r) {
    if (!r) return;
    if (r->headers) { cplus_release(r->headers); r->headers = NULL; }
    if (r->body) { cplus_release(r->body); r->body = NULL; }
    memset(r, 0, sizeof(*r));
}

const char *ccurl_version(void) {
    static char vbuf[128];
    snprintf(vbuf, sizeof(vbuf), "%s (%s, zlib %s)", CCURL_VERSION,
             OpenSSL_version(OPENSSL_VERSION), zlibVersion());
    return vbuf;
}

const char *ccurl_strerror(int code) {
    switch (code) {
        case CCURL_OK: return "No error";
        case CCURL_ERR_UNSUPPORTED_PROTOCOL: return "Unsupported protocol (only http and https)";
        case CCURL_ERR_INIT: return "Failed to initialize";
        case CCURL_ERR_URL_MALFORMED: return "URL using bad/illegal format";
        case CCURL_ERR_RESOLVE: return "Could not resolve host";
        case CCURL_ERR_CONNECT: return "Failed to connect to host";
        case CCURL_ERR_PARTIAL_FILE: return "Transfer closed with outstanding read data remaining";
        case CCURL_ERR_HTTP_ERROR: return "The requested URL returned an HTTP error";
        case CCURL_ERR_WRITE: return "Failed writing received data to disk/application";
        case CCURL_ERR_READ: return "Failed to open/read local data from file/application";
        case CCURL_ERR_OUT_OF_MEMORY: return "Out of memory";
        case CCURL_ERR_TIMEOUT: return "Operation timed out";
        case CCURL_ERR_TLS: return "SSL connect error";
        case CCURL_ERR_TOO_MANY_REDIRECTS: return "Maximum number of redirects exceeded";
        case CCURL_ERR_UNKNOWN_OPTION: return "Unknown option";
        case CCURL_ERR_EMPTY_REPLY: return "Empty reply from server";
        case CCURL_ERR_SEND: return "Send failure";
        case CCURL_ERR_RECV: return "Failure receiving network data";
        case CCURL_ERR_PEER_VERIFY: return "SSL peer certificate or SSH remote key was not OK";
        case CCURL_ERR_BAD_ENCODING: return "Unrecognized or bad HTTP Content-Encoding";
        case CCURL_ERR_CA_CERT: return "Problem with the CA cert bundle";
        default: return "Unknown error";
    }
}

/* ------------------------------------------------------------------ */
/* Local file helper                                                   */
/* ------------------------------------------------------------------ */

static int read_entire_file(const char *path, ByteBuf *out) {
    FILE *f;
    unsigned char tmp[8192];
    size_t n;
    out->clear();
    if (!path) return -1;
    f = fopen(path, "rb");
    if (!f) return -1;
    for (;;) {
        n = fread(tmp, 1, sizeof(tmp), f);
        if (n > 0) out->append(tmp, n);
        if (n == 0) break;
    }
    if (ferror(f)) { fclose(f); return -1; }
    fclose(f);
    return 0;
}

/* ------------------------------------------------------------------ */
/* Connection: sockets + TLS                                           */
/* ------------------------------------------------------------------ */

#define CCURL_RBUF_SIZE 16384

/* Wait for fd readiness until deadline (0 = forever). Returns 0 ready,
 * CCURL_ERR_TIMEOUT or CCURL_ERR_CONNECT on poll failure. */
static int fd_wait(int fd, int want_write, double deadline) {
    for (;;) {
        struct pollfd pfd;
        int timeout = -1;
        int rc;
        if (deadline > 0) {
            double left = deadline - now_ms();
            if (left <= 0) return CCURL_ERR_TIMEOUT;
            timeout = (int)left;
            if (timeout < 1) timeout = 1;
        }
        pfd.fd = fd;
        pfd.events = (short)(want_write ? POLLOUT : POLLIN);
        pfd.revents = 0;
        rc = poll(&pfd, 1, timeout);
        if (rc > 0) return 0;
        if (rc == 0) return CCURL_ERR_TIMEOUT;
        if (errno == EINTR) continue;
        return CCURL_ERR_CONNECT;
    }
}

static int is_ip_literal(const char *host) {
    unsigned char buf[16];
    if (!host) return 0;
    if (inet_pton(AF_INET, host, buf) == 1) return 1;
    if (inet_pton(AF_INET6, host, buf) == 1) return 1;
    return 0;
}

class Conn {
    int fd;
    SSL_CTX *ctx;
    SSL *ssl;
    int is_tls;
    int tls_verify;
    char cacert[1024];
    char host[256];
    int port;
    char peer_ip[64];
    vector<unsigned char, arena> rbuf;
    size_t rpos;
    size_t rlen;
    int tls_version_major;

    Conn() {
        this->fd = -1;
        this->ctx = NULL;
        this->ssl = NULL;
        this->is_tls = 0;
        this->tls_verify = 0;
        this->cacert[0] = '\0';
        this->host[0] = '\0';
        this->port = 0;
        this->peer_ip[0] = '\0';
        this->rpos = 0;
        this->rlen = 0;
        this->tls_version_major = 0;
    }

    void reset_fields(void) {
        this->fd = -1;
        this->ctx = NULL;
        this->ssl = NULL;
        this->is_tls = 0;
        this->tls_verify = 0;
        this->cacert[0] = '\0';
        this->host[0] = '\0';
        this->port = 0;
        this->peer_ip[0] = '\0';
        this->rpos = 0;
        this->rlen = 0;
        this->rbuf.clear();
    }

    void close_conn(void) {
        if (this->ssl) {
            SSL_shutdown(this->ssl);
            SSL_free(this->ssl);
            this->ssl = NULL;
        }
        if (this->ctx) {
            SSL_CTX_free(this->ctx);
            this->ctx = NULL;
        }
        if (this->fd >= 0) {
            close(this->fd);
            this->fd = -1;
        }
        this->is_tls = 0;
        this->host[0] = '\0';
        this->port = 0;
        this->rpos = 0;
        this->rlen = 0;
    }

    void drop(void) {
        Conn_close_conn(this);
        this->rbuf.drop();
    }

    int write_raw(const void *data, size_t len, double deadline) {
        const unsigned char *p = (const unsigned char *)data;
        size_t off = 0;
        while (off < len) {
            if (this->ssl) {
                size_t chunk = len - off;
                int n;
                if (chunk > (1u << 20)) chunk = (1u << 20);
                n = SSL_write(this->ssl, p + off, (int)chunk);
                if (n > 0) { off += (size_t)n; continue; }
                {
                    int e = SSL_get_error(this->ssl, n);
                    if (e == SSL_ERROR_WANT_READ || e == SSL_ERROR_WANT_WRITE) {
                        int rc = fd_wait(this->fd, e == SSL_ERROR_WANT_WRITE, deadline);
                        if (rc != 0) return rc == CCURL_ERR_TIMEOUT ? rc : CCURL_ERR_SEND;
                        continue;
                    }
                }
                return CCURL_ERR_SEND;
            } else {
                ssize_t n = send(this->fd, p + off, len - off, CCURL_SEND_FLAGS);
                if (n > 0) { off += (size_t)n; continue; }
                if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                    int rc = fd_wait(this->fd, 1, deadline);
                    if (rc != 0) return rc == CCURL_ERR_TIMEOUT ? rc : CCURL_ERR_SEND;
                    continue;
                }
                if (n < 0 && errno == EINTR) continue;
                return CCURL_ERR_SEND;
            }
        }
        return CCURL_OK;
    }

    /* Returns 0 with buffered data, 1 on EOF, negative error code. */
    int fill(double deadline) {
        if (this->rpos < this->rlen) return 0;
        this->rpos = 0;
        this->rlen = 0;
        this->rbuf.clear();
        for (;;) {
            unsigned char tmp[CCURL_RBUF_SIZE];
            if (this->ssl) {
                int n = SSL_read(this->ssl, tmp, (int)sizeof(tmp));
                if (n > 0) {
                    int i;
                    for (i = 0; i < n; i++) this->rbuf.push(tmp[i]);
                    this->rlen = (size_t)n;
                    return 0;
                }
                {
                    int e = SSL_get_error(this->ssl, n);
                    if (e == SSL_ERROR_WANT_READ || e == SSL_ERROR_WANT_WRITE) {
                        int rc = fd_wait(this->fd, e == SSL_ERROR_WANT_WRITE, deadline);
                        if (rc != 0) return rc == CCURL_ERR_TIMEOUT ? rc : CCURL_ERR_RECV;
                        continue;
                    }
                    if (e == SSL_ERROR_ZERO_RETURN) return 1;
                }
                return CCURL_ERR_RECV;
            } else {
                ssize_t n = recv(this->fd, tmp, sizeof(tmp), 0);
                if (n > 0) {
                    ssize_t i;
                    for (i = 0; i < n; i++) this->rbuf.push(tmp[i]);
                    this->rlen = (size_t)n;
                    return 0;
                }
                if (n == 0) return 1;
                if (errno == EAGAIN || errno == EWOULDBLOCK) {
                    int rc = fd_wait(this->fd, 0, deadline);
                    if (rc != 0) return rc == CCURL_ERR_TIMEOUT ? rc : CCURL_ERR_RECV;
                    continue;
                }
                if (errno == EINTR) continue;
                return CCURL_ERR_RECV;
            }
        }
    }

    /* Read one CRLF/LF-terminated line into `line`. Returns 0 ok, 1 EOF with no
     * data, negative error code. */
    int read_line(Text *line, double deadline) {
        line->clear();
        for (;;) {
            int rc;
            if (this->rpos >= this->rlen) {
                rc = Conn_fill(this, deadline);
                if (rc != 0) return rc == 1 ? (line->length() ? 0 : 1) : rc;
            }
            while (this->rpos < this->rlen) {
                unsigned char ch = this->rbuf.get(this->rpos++);
                if (ch == '\n') {
                    if (line->length() > 0 && line->c_str()[line->length() - 1] == '\r') {
                        char dropped = line->pop();
                        (void)dropped;
                    }
                    return 0;
                }
                if (line->length() > 65536) return CCURL_ERR_RECV;
                line->push((char)ch);
            }
        }
    }

    /* Read up to n bytes; *got holds the number read (short only on EOF). */
    int read_bytes(unsigned char *out, size_t n, size_t *got, double deadline) {
        size_t off = 0;
        while (off < n) {
            int rc;
            size_t avail, take, i;
            if (this->rpos >= this->rlen) {
                rc = Conn_fill(this, deadline);
                if (rc == 1) break;
                if (rc < 0) { *got = off; return rc; }
            }
            avail = this->rlen - this->rpos;
            take = avail < (n - off) ? avail : (n - off);
            for (i = 0; i < take; i++) out[off + i] = this->rbuf.get(this->rpos + i);
            this->rpos += take;
            off += take;
        }
        *got = off;
        return CCURL_OK;
    }

    int tls_handshake(const ccurl_url *u, const ccurl_opts *o, double deadline) {
        SSL_CTX *ctx;
        SSL *ssl;
        int rc;
        if (o->cacert[0]) {
            struct stat st;
            if (stat(o->cacert, &st) != 0) return CCURL_ERR_CA_CERT;
        }
        ctx = SSL_CTX_new(TLS_client_method());
        if (!ctx) return CCURL_ERR_TLS;
        SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION);
        if (!o->insecure) {
            SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, NULL);
            if (o->cacert[0]) {
                if (SSL_CTX_load_verify_locations(ctx, o->cacert, NULL) != 1) {
                    SSL_CTX_free(ctx);
                    return CCURL_ERR_CA_CERT;
                }
            } else {
                if (SSL_CTX_set_default_verify_paths(ctx) != 1) {
                    SSL_CTX_free(ctx);
                    return CCURL_ERR_TLS;
                }
            }
        } else {
            SSL_CTX_set_verify(ctx, SSL_VERIFY_NONE, NULL);
        }
        ssl = SSL_new(ctx);
        if (!ssl) { SSL_CTX_free(ctx); return CCURL_ERR_TLS; }
        SSL_set_fd(ssl, this->fd);
        if (!is_ip_literal(u->host)) {
            SSL_set_tlsext_host_name(ssl, u->host);
            if (!o->insecure) SSL_set1_host(ssl, u->host);
        } else if (!o->insecure) {
            X509_VERIFY_PARAM *param = SSL_get0_param(ssl);
            X509_VERIFY_PARAM_set1_ip_asc(param, u->host);
        }
        for (;;) {
            int n = SSL_connect(ssl);
            if (n == 1) break;
            rc = SSL_get_error(ssl, n);
            if (rc == SSL_ERROR_WANT_READ || rc == SSL_ERROR_WANT_WRITE) {
                int w = fd_wait(this->fd, rc == SSL_ERROR_WANT_WRITE, deadline);
                if (w != 0) {
                    SSL_free(ssl);
                    SSL_CTX_free(ctx);
                    return w == CCURL_ERR_TIMEOUT ? CCURL_ERR_TIMEOUT : CCURL_ERR_TLS;
                }
                continue;
            }
            if (o->insecure) {
                SSL_free(ssl);
                SSL_CTX_free(ctx);
                return CCURL_ERR_TLS;
            }
            {
                long vr = SSL_get_verify_result(ssl);
                SSL_free(ssl);
                SSL_CTX_free(ctx);
                if (vr != X509_V_OK) return CCURL_ERR_PEER_VERIFY;
            }
            return CCURL_ERR_TLS;
        }
        this->ctx = ctx;
        this->ssl = ssl;
        this->is_tls = 1;
        this->tls_verify = !o->insecure;
        copy_str(this->cacert, sizeof(this->cacert), o->cacert);
        return CCURL_OK;
    }

    int open_conn(const ccurl_url *u, const ccurl_opts *o,
                  double t_start, double deadline, ccurl_response *r) {
        struct addrinfo hints, *res = NULL, *ai;
        char portstr[16];
        int gai, fd = -1, last_err = CCURL_ERR_CONNECT;
        double cdeadline = deadline;
        double t_connect = 0.0;
        char ipbuf[64] = {0};
        snprintf(portstr, sizeof(portstr), "%d", u->port);
        memset(&hints, 0, sizeof(hints));
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;
        gai = getaddrinfo(u->host, portstr, &hints, &res);
        if (gai != 0 || !res) {
            if (o->verbose) fprintf(stderr, "* Could not resolve host: %s\n", u->host);
            return CCURL_ERR_RESOLVE;
        }
        if (o->connect_timeout_ms > 0) {
            double cd = now_ms() + (double)o->connect_timeout_ms;
            if (cdeadline <= 0 || cd < cdeadline) cdeadline = cd;
        }
        if (o->verbose) fprintf(stderr, "*   Trying %s:%d...\n", u->host, u->port);
        for (ai = res; ai; ai = ai->ai_next) {
            int s = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
            int rc;
            if (s < 0) continue;
            {
                int flags = fcntl(s, F_GETFL, 0);
                fcntl(s, F_SETFL, flags | O_NONBLOCK);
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
                int w = fd_wait(s, 1, cdeadline);
                if (w != 0) {
                    close(s);
                    if (w == CCURL_ERR_TIMEOUT) { last_err = CCURL_ERR_TIMEOUT; break; }
                    continue;
                }
                {
                    int soerr = 0;
                    socklen_t sl = sizeof(soerr);
                    getsockopt(s, SOL_SOCKET, SO_ERROR, &soerr, &sl);
                    if (soerr != 0) { close(s); continue; }
                }
            }
            fd = s;
            t_connect = now_ms();
            if (ai->ai_family == AF_INET) {
                struct sockaddr_in *sin = (struct sockaddr_in *)ai->ai_addr;
                inet_ntop(AF_INET, &sin->sin_addr, ipbuf, sizeof(ipbuf));
            } else if (ai->ai_family == AF_INET6) {
                struct sockaddr_in6 *sin6 = (struct sockaddr_in6 *)ai->ai_addr;
                inet_ntop(AF_INET6, &sin6->sin6_addr, ipbuf, sizeof(ipbuf));
            }
            break;
        }
        freeaddrinfo(res);
        if (fd < 0) return last_err;

        this->fd = fd;
        copy_str(this->host, sizeof(this->host), u->host);
        this->port = u->port;
        copy_str(this->peer_ip, sizeof(this->peer_ip), ipbuf);
        this->rpos = 0;
        this->rlen = 0;
        r->time_connect_ms = t_connect - t_start;
        copy_str(r->remote_ip, sizeof(r->remote_ip), ipbuf);
        r->remote_port = u->port;
        if (o->verbose)
            fprintf(stderr, "* Connected to %s (%s) port %d\n", u->host,
                    ipbuf[0] ? ipbuf : "?", u->port);

        if (u->is_tls) {
            int rc = Conn_tls_handshake(this, u, o, deadline);
            if (rc != CCURL_OK) {
                if (o->verbose) {
                    unsigned long e = ERR_get_error();
                    if (e) fprintf(stderr, "* TLS error: %s\n", ERR_error_string(e, NULL));
                    else fprintf(stderr, "* TLS handshake failed (%s)\n", ccurl_strerror(rc));
                }
                Conn_close_conn(this);
                return rc;
            }
            r->time_appconnect_ms = now_ms() - t_start;
            if (o->verbose) {
                fprintf(stderr, "* TLS connection using %s / %s (verify: %s)\n",
                        SSL_get_version(this->ssl), SSL_get_cipher_name(this->ssl),
                        o->insecure ? "NONE" : "OK");
            }
        }
        return CCURL_OK;
    }
};

static Conn *conn_new(void) {
    Conn tmp = Conn();
    Conn *p = (Conn *)cplus_alloc(sizeof(Conn));
    if (!p) return NULL;
    *p = cplus_move(tmp);
    return p;
}

/* Stream a Text buffer through the connection. */
static int conn_write_string(Conn *c, Text *s, double deadline) {
    unsigned char tmp[4096];
    const char *p = s->c_str();
    size_t len = s->length();
    size_t off = 0;
    while (off < len) {
        size_t n = len - off;
        size_t i;
        int rc;
        if (n > sizeof(tmp)) n = sizeof(tmp);
        for (i = 0; i < n; i++) tmp[i] = (unsigned char)p[off + i];
        rc = c->write_raw(tmp, n, deadline);
        if (rc != CCURL_OK) return rc;
        off += n;
    }
    return CCURL_OK;
}

/* Stream a slice of a byte buffer through the connection. */
static int conn_write_bytes_vec(Conn *c, ByteBuf *v,
                                size_t off, size_t len, double deadline) {
    unsigned char tmp[4096];
    while (len > 0) {
        size_t n = len > sizeof(tmp) ? sizeof(tmp) : len;
        size_t i;
        int rc;
        for (i = 0; i < n; i++) tmp[i] = v->get(off + i);
        rc = c->write_raw(tmp, n, deadline);
        if (rc != CCURL_OK) return rc;
        off += n;
        len -= n;
    }
    return CCURL_OK;
}

/* ------------------------------------------------------------------ */
/* Manual text fragments                                               */
/* ------------------------------------------------------------------ */

static void verbose_block(const ccurl_opts *o, const char *prefix,
                          const char *data, size_t len) {
    size_t i = 0;
    if (!o->verbose || !data) return;
    while (i < len) {
        size_t j = i;
        while (j < len && data[j] != '\n') j++;
        fprintf(stderr, "%s%.*s\n", prefix, (int)(j - i), data + i);
        i = j + 1;
    }
}

static int custom_header_named(const ccurl_opts *o, const char *name) {
    size_t nl = strlen(name);
    int i;
    for (i = 0; i < o->header_count; i++) {
        const char *h = o->headers[i];
        const char *c = strchr(h, ':');
        size_t hn = c ? (size_t)(c - h) : strlen(h);
        while (hn > 0 && (h[hn - 1] == ' ' || h[hn - 1] == ';')) hn--;
        if (hn == nl && strncasecmp(h, name, nl) == 0) return 1;
    }
    return 0;
}

/* A "Name;" or "Name:" custom header with an empty value suppresses the
 * automatic header and is not sent. Returns 1 if the line should be sent. */
static int custom_header_sendable(const char *line) {
    const char *c = strchr(line, ':');
    const char *v;
    if (!c) return 0;
    v = c + 1;
    while (*v == ' ' || *v == '\t') v++;
    if (*v == '\0') return 0;
    return 1;
}

/* ------------------------------------------------------------------ */
/* Session                                                             */
/* ------------------------------------------------------------------ */

class ccurl_session {
    Conn *conn;
    int conn_valid;
    CookieJar *jar;
    char jar_loaded_path[1024];
    long n_requests;
    long n_reuses;
    long n_connections;

    ccurl_session() {
        this->conn = NULL;
        this->jar = NULL;
        this->conn_valid = 0;
        this->jar_loaded_path[0] = '\0';
        this->n_requests = 0;
        this->n_reuses = 0;
        this->n_connections = 0;
    }

    void drop(void) {
        if (this->conn) { Conn_close_conn(this->conn); this->conn = NULL; }
        if (this->jar) { CookieJar_drop(this->jar); this->jar = NULL; }
        this->conn_valid = 0;
    }
};

ccurl_session *ccurl_session_new(void) {
    ccurl_session tmp = ccurl_session();
    ccurl_session *s;
    tmp.conn = conn_new();
    tmp.jar = jar_new();
    if (!tmp.conn || !tmp.jar) return NULL;
    s = (ccurl_session *)cplus_alloc(sizeof(ccurl_session));
    if (!s) return NULL;
    *s = cplus_move(tmp);
    signal(SIGPIPE, SIG_IGN);
    return s;
}

void ccurl_session_free(ccurl_session *s) {
    if (!s) return;
    s->drop();
}

int ccurl_session_cookie_load(ccurl_session *s, const char *path) {
    int rc;
    if (!s || !path) return CCURL_ERR_INIT;
    rc = CookieJar_load_file(s->jar, path);
    if (rc != 0) return CCURL_ERR_READ;
    copy_str(s->jar_loaded_path, sizeof(s->jar_loaded_path), path);
    return CCURL_OK;
}

int ccurl_session_cookie_save(ccurl_session *s, const char *path) {
    if (!s || !path) return CCURL_ERR_INIT;
    if (CookieJar_save_file(s->jar, path) != 0) return CCURL_ERR_WRITE;
    return CCURL_OK;
}

int ccurl_session_cookie_add(ccurl_session *s, const char *set_cookie,
                             const char *host, const char *path, int is_tls) {
    if (!s || !set_cookie || !host) return CCURL_ERR_INIT;
    return CookieJar_parse_set_cookie(s->jar, set_cookie, host, path ? path : "/", is_tls);
}

int ccurl_session_cookie_header(ccurl_session *s, const char *host,
                                const char *path, int is_tls, char *out,
                                size_t outsz) {
    if (!s) return -1;
    return CookieJar_header(s->jar, host, path ? path : "/", is_tls, out, outsz);
}

void ccurl_session_stats(ccurl_session *s, long *requests, long *reuses,
                         long *connections) {
    if (requests) *requests = s ? s->n_requests : 0;
    if (reuses) *reuses = s ? s->n_reuses : 0;
    if (connections) *connections = s ? s->n_connections : 0;
}

/* ------------------------------------------------------------------ */
/* Request construction                                                */
/* ------------------------------------------------------------------ */

static int build_multipart_body(const ccurl_opts *o, const char *boundary,
                                ByteBuf *out, char *ct, size_t ctsz) {
    int i;
    for (i = 0; i < o->form_count; i++) {
        const ccurl_form_part *p = &o->forms[i];
        ByteBuf file_data = ByteBuf();
        const char * CPLUS_NULLABLE data = NULL;
        size_t dlen = 0;
        int own_data = 0;
        if (p->kind == CCURL_FORM_LITERAL) {
            data = p->value;
            dlen = strlen(p->value);
        } else {
            if (read_entire_file(p->filename, &file_data) != 0)
                return CCURL_ERR_READ;
            dlen = file_data.len();
            own_data = 1;
        }
        bytes_printf(out, "--%s\r\n", boundary);
        if (p->kind == CCURL_FORM_LITERAL) {
            bytes_printf(out, "Content-Disposition: form-data; name=\"%s\"\r\n\r\n", p->name);
        } else {
            const char *base = strrchr(p->filename, '/');
            base = base ? base + 1 : p->filename;
            bytes_printf(out,
                        "Content-Disposition: form-data; name=\"%s\"; filename=\"%s\"\r\n",
                        p->name, base);
            bytes_printf(out, "Content-Type: %s\r\n\r\n",
                        p->content_type[0] ? p->content_type : "application/octet-stream");
        }
        if (own_data) {
            for (size_t k = 0; k < dlen; k++) out->pushb(file_data.get(k));
            file_data.drop();
        } else if (data && dlen) {
            out->append(data, dlen);
        }
        out->add_str("\r\n");
    }
    bytes_printf(out, "--%s--\r\n", boundary);
    snprintf(ct, ctsz, "multipart/form-data; boundary=%s", boundary);
    return CCURL_OK;
}

static void build_host_header(const ccurl_url *u, char *out, size_t outsz) {
    int ipv6 = strchr(u->host, ':') != NULL;
    int default_port = u->is_tls ? (u->port == 443) : (u->port == 80);
    if (ipv6) {
        if (default_port) snprintf(out, outsz, "[%s]", u->host);
        else snprintf(out, outsz, "[%s]:%d", u->host, u->port);
    } else {
        if (default_port) snprintf(out, outsz, "%s", u->host);
        else snprintf(out, outsz, "%s:%d", u->host, u->port);
    }
}

static int build_request_head(Text *head, const ccurl_url *u,
                              const ccurl_opts *o, const char *method,
                              int has_body, size_t body_len, int is_chunked,
                              const char * CPLUS_NULLABLE default_ct, int auth_ok,
                              const char *effective_user,
                              const char * CPLUS_NULLABLE session_cookie) {
    char hostval[300];
    int i;
    build_host_header(u, hostval, sizeof(hostval));
    head->clear();
    text_printf(head, "%s %s HTTP/1.1\r\n", method, u->path);
    if (!custom_header_named(o, "Host"))
        text_printf(head, "Host: %s\r\n", hostval);
    if (!custom_header_named(o, "User-Agent") && o->user_agent[0])
        text_printf(head, "User-Agent: %s\r\n", o->user_agent);
    if (!custom_header_named(o, "Accept"))
        head->append("Accept: */*\r\n");
    if (o->compressed && !custom_header_named(o, "Accept-Encoding"))
        head->append("Accept-Encoding: gzip, deflate\r\n");
    if (o->referer[0] && !custom_header_named(o, "Referer"))
        text_printf(head, "Referer: %s\r\n", o->referer);
    if (auth_ok && effective_user[0] && !custom_header_named(o, "Authorization")) {
        char b64[512];
        if (ccurl_base64_encode((const unsigned char *)effective_user,
                                strlen(effective_user), b64, sizeof(b64)) > 0)
            text_printf(head, "Authorization: Basic %s\r\n", b64);
    }
    if (!custom_header_named(o, "Cookie")) {
        const char *ck = o->cookie_header[0] ? o->cookie_header
                                             : (session_cookie ? session_cookie : "");
        if (ck[0]) text_printf(head, "Cookie: %s\r\n", ck);
    }
    if (has_body || strcmp(method, "POST") == 0 || strcmp(method, "PUT") == 0) {
        const char *ct = o->content_type[0] ? o->content_type : default_ct;
        if (ct && ct[0] && !custom_header_named(o, "Content-Type"))
            text_printf(head, "Content-Type: %s\r\n", ct);
        if (is_chunked) {
            if (!custom_header_named(o, "Transfer-Encoding"))
                head->append("Transfer-Encoding: chunked\r\n");
        } else if (has_body) {
            if (!custom_header_named(o, "Content-Length"))
                text_printf(head, "Content-Length: %zu\r\n", body_len);
        } else {
            if (!custom_header_named(o, "Content-Length"))
                head->append("Content-Length: 0\r\n");
        }
    }
    for (i = 0; i < o->header_count; i++) {
        const char *h = o->headers[i];
        if (!custom_header_sendable(h)) continue;
        head->append(h);
        head->append("\r\n");
    }
    if (!custom_header_named(o, "Connection"))
        head->append(o->keep_alive ? "Connection: keep-alive\r\n" : "Connection: close\r\n");
    head->append("\r\n");
    return CCURL_OK;
}

/* ------------------------------------------------------------------ */
/* Response reading                                                    */
/* ------------------------------------------------------------------ */

class Hop {
    int status;
    char version[16];
    char reason[128];
    char content_type[256];
    char location[2048];
    int is_chunked;
    long long content_length;
    int conn_close;
    vector<unsigned char, arena> body; /* raw (still encoded) body */
    size_t raw_bytes;
    size_t request_bytes;

    Hop() {
        this->status = 0;
        strcpy(this->version, "HTTP/1.1");
        this->reason[0] = '\0';
        this->content_type[0] = '\0';
        this->location[0] = '\0';
        this->is_chunked = 0;
        this->content_length = -1;
        this->conn_close = 0;
        this->raw_bytes = 0;
        this->request_bytes = 0;
    }

    void drop(void) { this->body.drop(); }

    void reset(void) {
        this->status = 0;
        strcpy(this->version, "HTTP/1.1");
        this->reason[0] = '\0';
        this->content_type[0] = '\0';
        this->location[0] = '\0';
        this->is_chunked = 0;
        this->content_length = -1;
        this->conn_close = 0;
        this->body.clear();
        this->raw_bytes = 0;
        this->request_bytes = 0;
    }

    void copy_body(ByteBuf *src) {
        size_t i;
        this->body.clear();
        for (i = 0; i < src->len(); i++) this->body.push(src->get(i));
    }
};

static int parse_status_line(const char *line, char *ver, size_t versz,
                             int *status, char *reason, size_t reasonsz) {
    const char *p;
    int code;
    if (strncmp(line, "HTTP/", 5) != 0) return -1;
    p = line + 5;
    {
        const char *sp = p;
        while (*sp && *sp != ' ') sp++;
        if ((size_t)(sp - p) >= versz) return -1;
        memcpy(ver, line, (size_t)(sp - line));
        ver[sp - line] = '\0';
        if (*sp == '\0') { *status = 0; reason[0] = '\0'; return -1; }
        p = sp + 1;
    }
    if (!isdigit((unsigned char)p[0]) || !isdigit((unsigned char)p[1]) ||
        !isdigit((unsigned char)p[2]))
        return -1;
    code = (p[0] - '0') * 100 + (p[1] - '0') * 10 + (p[2] - '0');
    p += 3;
    if (*p == ' ') p++;
    copy_str(reason, reasonsz, p);
    *status = code;
    return 0;
}

/* Parse "Name: value" out of a header line. Returns 0 ok. */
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
    while (vl > 0 && (v[vl - 1] == '\r' || v[vl - 1] == '\n' || v[vl - 1] == ' ' || v[vl - 1] == '\t')) vl--;
    if (vl >= vsz) vl = vsz - 1;
    memcpy(value, v, vl);
    value[vl] = '\0';
    return 0;
}

static void progress_tick(const ccurl_opts *o, size_t received, size_t total,
                          double *last_ms) {
    double now;
    if (!o->progress) return;
    now = now_ms();
    if (now - *last_ms >= 50.0 || (total > 0 && received >= total)) {
        *last_ms = now;
        o->progress(o->progress_ud, received, total);
    }
}

static int read_chunked_body(Conn *c, Hop *h, double deadline,
                             const ccurl_opts *o, double t_start) {
    Text line = Text();
    double last_cb = 0.0;
    int rc = CCURL_OK;
    for (;;) {
        char * CPLUS_NULLABLE endp = NULL;
        long long sz;
        rc = c->read_line(&line, deadline);
        if (rc != 0) { rc = rc == 1 ? CCURL_ERR_RECV : rc; break; }
        errno = 0;
        sz = strtoll(line.c_str(), &endp, 16);
        if (errno != 0 || endp == line.c_str() || sz < 0) { rc = CCURL_ERR_RECV; break; }
        if (sz == 0) {
            /* trailers until blank line */
            for (;;) {
                rc = c->read_line(&line, deadline);
                if (rc != 0) { rc = rc == 1 ? CCURL_OK : rc; break; }
                if (line.length() == 0) break;
            }
            break;
        }
        {
            size_t left = (size_t)sz;
            size_t got = 0;
            unsigned char tmp[8192];
            while (left > 0) {
                size_t want = left < sizeof(tmp) ? left : sizeof(tmp);
                rc = c->read_bytes(tmp, want, &got, deadline);
                if (rc != CCURL_OK) break;
                if (got == 0) { rc = CCURL_ERR_PARTIAL_FILE; break; }
                for (size_t k = 0; k < got; k++) h->body.push(tmp[k]);
                h->raw_bytes += got;
                left -= got;
                progress_tick(o, h->raw_bytes, 0, &last_cb);
            }
            if (rc != CCURL_OK) break;
            /* CRLF after chunk data */
            {
                size_t got2 = 0;
                unsigned char crlf[2];
                rc = c->read_bytes(crlf, 2, &got2, deadline);
                if (rc != CCURL_OK) break;
                if (got2 < 2) { rc = CCURL_ERR_PARTIAL_FILE; break; }
                if (crlf[0] == '\r' && crlf[1] == '\n') { /* ok */ }
                else if (crlf[0] == '\n') { /* tolerant: put back second byte */ if (c->rpos > 0) c->rpos--; }
                else { rc = CCURL_ERR_RECV; break; }
            }
        }
    }
    line.drop();
    (void)t_start;
    return rc;
}

static int read_fixed_body(Conn *c, Hop *h, double deadline,
                           const ccurl_opts *o) {
    size_t left = (size_t)h->content_length;
    size_t got = 0;
    double last_cb = 0.0;
    unsigned char tmp[16384];
    while (left > 0) {
        size_t want = left < sizeof(tmp) ? left : sizeof(tmp);
        int rc = c->read_bytes(tmp, want, &got, deadline);
        if (rc != CCURL_OK) return rc;
        if (got == 0) return CCURL_ERR_PARTIAL_FILE;
        for (size_t k = 0; k < got; k++) h->body.push(tmp[k]);
        h->raw_bytes += got;
        left -= got;
        progress_tick(o, h->raw_bytes, (size_t)h->content_length, &last_cb);
    }
    return CCURL_OK;
}

static int read_eof_body(Conn *c, Hop *h, double deadline,
                         const ccurl_opts *o) {
    size_t got = 0;
    double last_cb = 0.0;
    unsigned char tmp[16384];
    for (;;) {
        int rc = c->read_bytes(tmp, sizeof(tmp), &got, deadline);
        if (rc != CCURL_OK) return rc;
        if (got == 0) break;
        for (size_t k = 0; k < got; k++) h->body.push(tmp[k]);
        h->raw_bytes += got;
        progress_tick(o, h->raw_bytes, 0, &last_cb);
    }
    return CCURL_OK;
}

/* Send one request on an open connection and read the full response.
 * Appends every response header block into `all_headers`. */
static int do_one_request(Conn *c, ccurl_session *s, const ccurl_url *u,
                          const ccurl_opts *o, const char *method,
                          ByteBuf *body, size_t body_len,
                          int auth_ok, const char *effective_user,
                          const char *form_content_type,
                          double deadline, double t_start,
                          Text *all_headers, Hop *h) {
    Text head = Text();
    Text line = Text();
    Text hblock = Text();
    int is_chunked;
    int has_body;
    int rc = CCURL_OK;
    const char * CPLUS_NULLABLE default_ct = NULL;
    char jar_cookie[2048];

    h->reset();
    has_body = (body && (body_len > 0 || o->chunked_request)) ? 1 : 0;
    is_chunked = (o->chunked_request || custom_header_named(o, "Transfer-Encoding")) && has_body;
    if (o->form_count > 0) default_ct = form_content_type;
    else if (o->upload_path[0]) default_ct = "application/octet-stream";
    else if (o->body) default_ct = "application/x-www-form-urlencoded";

    /* Cookie header: -b literal, else session jar. */
    jar_cookie[0] = '\0';
    if (!o->cookie_header[0]) {
        ccurl_session_cookie_header(s, u->host, u->path, u->is_tls, jar_cookie, sizeof(jar_cookie));
    }
    build_request_head(&head, u, o, method, has_body, body_len, is_chunked,
                       default_ct, auth_ok, effective_user,
                       jar_cookie[0] ? jar_cookie : NULL);

    if (o->verbose) {
        fprintf(stderr, "> %s %s HTTP/1.1\n", method, u->path);
        verbose_block(o, "> ", head.c_str() + 2 + strlen(method), head.length() - 2);
    }
    rc = conn_write_string(c, &head, deadline);
    h->request_bytes = head.length();
    if (rc != CCURL_OK) goto out;
    if (has_body) {
        if (is_chunked) {
            size_t off = 0;
            while (off < body_len) {
                size_t n = body_len - off;
                char szline[32];
                if (n > 8192) n = 8192;
                snprintf(szline, sizeof(szline), "%zx\r\n", n);
                rc = c->write_raw(szline, strlen(szline), deadline);
                if (rc != CCURL_OK) goto out;
                rc = conn_write_bytes_vec(c, body, off, n, deadline);
                if (rc != CCURL_OK) goto out;
                rc = c->write_raw("\r\n", 2, deadline);
                if (rc != CCURL_OK) goto out;
                off += n;
                h->request_bytes += strlen(szline) + n + 2;
            }
            rc = c->write_raw("0\r\n\r\n", 5, deadline);
            if (rc != CCURL_OK) goto out;
            h->request_bytes += 5;
        } else if (body_len > 0) {
            rc = conn_write_bytes_vec(c, body, 0, body_len, deadline);
            if (rc != CCURL_OK) goto out;
            h->request_bytes += body_len;
        }
    }

    /* ---- status line + headers (skip 1xx interim responses) ---- */
    for (;;) {
        hblock.clear();
        rc = c->read_line(&line, deadline);
        if (rc == 1) { rc = CCURL_ERR_EMPTY_REPLY; goto out; }
        if (rc != 0) goto out;
        while (line.length() == 0) {
            rc = c->read_line(&line, deadline);
            if (rc == 1) { rc = CCURL_ERR_EMPTY_REPLY; goto out; }
            if (rc != 0) goto out;
        }
        if (parse_status_line(line.c_str(), h->version, sizeof(h->version),
                              &h->status, h->reason, sizeof(h->reason)) != 0) {
            rc = CCURL_ERR_RECV;
            goto out;
        }
        if (o->verbose) fprintf(stderr, "< %s\n", line.c_str());
        hblock.append(line.c_str());
        hblock.append("\r\n");
        h->is_chunked = 0;
        h->content_length = -1;
        h->conn_close = o->keep_alive ? 0 : 1;
        {
            int saw_keepalive = 0;
            for (;;) {
                char hname[128], hval[2048];
                rc = c->read_line(&line, deadline);
                if (rc != 0) { rc = rc == 1 ? CCURL_ERR_RECV : rc; goto out; }
                if (line.length() == 0) break;
                if (o->verbose) fprintf(stderr, "< %s\n", line.c_str());
                hblock.append(line.c_str());
                hblock.append("\r\n");
                if (split_header(line.c_str(), hname, sizeof(hname), hval, sizeof(hval)) != 0)
                    continue;
                if (strcasecmp(hname, "Content-Length") == 0) {
                    char * CPLUS_NULLABLE e = NULL;
                    long long cl = strtoll(hval, &e, 10);
                    if (e != hval && cl >= 0) h->content_length = cl;
                } else if (strcasecmp(hname, "Transfer-Encoding") == 0) {
                    if (has_token(hval, "chunked")) h->is_chunked = 1;
                } else if (strcasecmp(hname, "Connection") == 0) {
                    if (has_token(hval, "close")) h->conn_close = 1;
                    if (has_token(hval, "keep-alive")) saw_keepalive = 1;
                } else if (strcasecmp(hname, "Content-Type") == 0) {
                    copy_str(h->content_type, sizeof(h->content_type), hval);
                } else if (strcasecmp(hname, "Location") == 0) {
                    copy_str(h->location, sizeof(h->location), hval);
                } else if (strcasecmp(hname, "Set-Cookie") == 0) {
                    ccurl_session_cookie_add(s, hval, u->host, u->path, u->is_tls);
                }
            }
            if (strcmp(h->version, "HTTP/1.0") == 0 && !saw_keepalive) h->conn_close = 1;
        }
        if (o->verbose) fprintf(stderr, "< \n");
        hblock.append("\r\n");
        if (h->status >= 100 && h->status < 200 && h->status != 101) continue;
        break;
    }
    all_headers->append(hblock.c_str());

    /* ---- body ---- */
    {
        int no_body = (strcmp(method, "HEAD") == 0) || h->status == 204 ||
                      h->status == 304 || (h->status >= 100 && h->status < 200);
        if (!no_body) {
            if (h->is_chunked) {
                rc = read_chunked_body(c, h, deadline, o, t_start);
            } else if (h->content_length >= 0) {
                rc = read_fixed_body(c, h, deadline, o);
            } else {
                h->conn_close = 1;
                rc = read_eof_body(c, h, deadline, o);
            }
            if (rc != CCURL_OK) goto out;
        }
    }
out:
    head.drop();
    line.drop();
    hblock.drop();
    return rc;
}

/* ------------------------------------------------------------------ */
/* perform                                                             */
/* ------------------------------------------------------------------ */

static int is_redirect_status(int status) {
    return status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
}

int ccurl_perform(ccurl_session *s, const ccurl_opts *o, const char *url,
                  ccurl_response *r) {
    ByteBuf body = ByteBuf();
    ByteBuf sendbuf = ByteBuf();
    ByteBuf prep = ByteBuf();
    Text all_headers = Text();
    Text current_url = Text();
    Text effective_user = Text();
    char form_ct[256];
    char boundary[64];
    int has_send = 0;
    size_t send_len = 0;
    int redirects = 0;
    int max_redirs;
    int auth_ok = 1;
    int method_uses_body;
    char method[16];
    double t_start, deadline = 0.0;
    double ttfb_ms = 0.0;
    double time_connect_ms = 0.0, time_appconnect_ms = 0.0;
    size_t total_request_bytes = 0;
    int last_reused = 0;
    int rc = CCURL_OK;
    Hop h = Hop();
    int first_body_done = 0;

    if (!s || !o || !url || !r) return CCURL_ERR_INIT;
    ccurl_response_free(r);
    ccurl_response_init(r);
    form_ct[0] = '\0';
    t_start = now_ms();
    if (o->max_time_ms > 0) deadline = t_start + (double)o->max_time_ms;
    max_redirs = o->max_redirects > 0 ? o->max_redirects : CCURL_DEFAULT_MAX_REDIRS;

    if (strlen(url) >= 4096) { rc = CCURL_ERR_URL_MALFORMED; goto done; }
    current_url.append(url);

    if (o->cookies_in[0] && strcmp(s->jar_loaded_path, o->cookies_in) != 0) {
        rc = ccurl_session_cookie_load(s, o->cookies_in);
        if (rc != CCURL_OK) goto done;
    }
    if (o->user[0]) effective_user.append(o->user);

    /* ---- prepare the request body ---- */
    if (o->form_count > 0) {
        unsigned long seed = (unsigned long)getpid() * 2654435761UL;
        snprintf(boundary, sizeof(boundary), "----ccurlBoundary%08lx%04x",
                 seed & 0xffffffffUL, (unsigned)(now_ms() * 1000.0) & 0xffff);
        if (o->form_boundary[0]) copy_str(boundary, sizeof(boundary), o->form_boundary);
        rc = build_multipart_body(o, boundary, &prep, form_ct, sizeof(form_ct));
        if (rc != CCURL_OK) goto done;
        has_send = 1;
        send_len = prep.len();
    } else if (o->upload_path[0]) {
        if (read_entire_file(o->upload_path, &body) != 0) {
            rc = CCURL_ERR_READ;
            goto done;
        }
        has_send = 1;
        send_len = body.len();
    } else if (o->body) {
        sendbuf.append(o->body, o->body_len);
        has_send = 1;
        send_len = sendbuf.len();
    }

    if (o->headers_only) strcpy(method, "HEAD");
    else if (o->method[0]) copy_str(method, sizeof(method), o->method);
    else if (o->upload_path[0]) strcpy(method, "PUT");
    else if (o->form_count > 0 || (has_send && send_len > 0)) strcpy(method, "POST");
    else strcpy(method, "GET");
    method_uses_body = has_send;

    /* ---- redirect loop ---- */
    for (;;) {
        ccurl_url u;
        int attempt = 0;
        int reused = 0;

        rc = ccurl_url_parse(current_url.c_str(), &u);
        if (rc != CCURL_OK) goto done;
        if (u.has_auth && effective_user.length() == 0) {
            effective_user.clear();
            effective_user.append(u.user);
            effective_user.push(':');
            effective_user.append(u.pass);
        }

        for (;;) {
            ByteBuf *send = NULL;
            if (o->form_count > 0) send = &prep;
            else if (o->upload_path[0]) send = &body;
            else if (o->body) send = &sendbuf;

            /* reuse a cached connection to the same endpoint, else open one */
            if (s->conn_valid) {
                int matches = s->conn->is_tls == u.is_tls &&
                              s->conn->port == u.port &&
                              strcmp(s->conn->host, u.host) == 0;
                if (matches && u.is_tls) {
                    matches = (s->conn->tls_verify == !o->insecure &&
                               strcmp(s->conn->cacert, o->cacert) == 0);
                }
                if (!matches) {
                    s->conn->close_conn();
                    s->conn_valid = 0;
                }
            }
            if (s->conn_valid) {
                reused = 1;
            } else {
                s->conn->reset_fields();
                rc = s->conn->open_conn(&u, o, t_start, deadline, r);
                if (rc != CCURL_OK) { s->conn_valid = 0; goto done; }
                s->n_connections++;
                reused = 0;
                if (s->n_connections == 1 || (time_connect_ms == 0.0 && !first_body_done)) {
                    time_connect_ms = r->time_connect_ms;
                    time_appconnect_ms = r->time_appconnect_ms;
                }
            }
            rc = do_one_request(s->conn, s, &u, o, method,
                                method_uses_body ? send : NULL,
                                method_uses_body ? send_len : 0,
                                auth_ok, effective_user.c_str(), form_ct, deadline, t_start,
                                &all_headers, &h);
            if (rc != CCURL_OK && reused && attempt == 0 &&
                (rc == CCURL_ERR_EMPTY_REPLY || rc == CCURL_ERR_SEND || rc == CCURL_ERR_RECV)) {
                /* stale keep-alive connection: reconnect once */
                s->conn->close_conn();
                s->conn_valid = 0;
                attempt = 1;
                all_headers.clear();
                continue;
            }
            break;
        }
        if (rc != CCURL_OK) {
            s->conn->close_conn();
            s->conn_valid = 0;
            goto done;
        }
        last_reused = reused;
        total_request_bytes += h.request_bytes;
        if (!first_body_done) {
            ttfb_ms = now_ms() - t_start;
            first_body_done = 1;
        }

        /* ---- redirect? ---- */
        if (o->follow_redirects && is_redirect_status(h.status) && h.location[0]) {
            char next_url[4096];
            ccurl_url nu;
            if (h.conn_close) { s->conn->close_conn(); s->conn_valid = 0; }
            else { s->conn_valid = 1; }
            redirects++;
            if (redirects > max_redirs) { rc = CCURL_ERR_TOO_MANY_REDIRECTS; goto done; }
            if (ccurl_url_resolve(current_url.c_str(), h.location, next_url, sizeof(next_url)) != 0) {
                rc = CCURL_ERR_URL_MALFORMED;
                goto done;
            }
            if (ccurl_url_parse(next_url, &nu) != CCURL_OK) {
                rc = CCURL_ERR_URL_MALFORMED;
                goto done;
            }
            if (strcasecmp(nu.host, u.host) != 0 || nu.port != u.port)
                auth_ok = 0;
            if (h.status == 303 && strcmp(method, "HEAD") != 0) {
                strcpy(method, "GET");
                method_uses_body = 0;
            } else if ((h.status == 301 || h.status == 302) && strcmp(method, "POST") == 0) {
                strcpy(method, "GET");
                method_uses_body = 0;
            }
            current_url.clear();
            current_url.append(next_url);
            h.reset();
            if (o->verbose) fprintf(stderr, "* Redirecting to: %s (status %d)\n", current_url.c_str(), redirects);
            continue;
        }

        /* ---- final response ---- */
        break;
    }

    /* ---- decompress ---- */
    if (o->compressed && h.body.len() > 0) {
        char cenc[128] = "";
        const char * CPLUS_NULLABLE enc_header = NULL;
        /* find Content-Encoding in the final header block (last block) */
        if (all_headers.length() > 0) {
            const char *p = all_headers.c_str();
            const char * CPLUS_NULLABLE last_http = NULL;
            const char *scan = p;
            const char *end = p + all_headers.length();
            while (scan < end) {
                const char *nl = memchr(scan, '\n', (size_t)(end - scan));
                if (!nl) break;
                if ((size_t)(nl - scan) >= 5 && strncmp(scan, "HTTP/", 5) == 0) last_http = scan;
                scan = nl + 1;
            }
            if (last_http) {
                const char *q = last_http;
                while (q < end) {
                    const char *nl = memchr(q, '\n', (size_t)(end - q));
                    const char *lend = nl ? nl : end;
                    if ((size_t)(lend - q) > 17 && strncasecmp(q, "Content-Encoding:", 17) == 0) {
                        size_t vl = (size_t)(lend - q - 17);
                        while (vl > 0 && (q[17 + vl - 1] == '\r' || q[17 + vl - 1] == ' ')) vl--;
                        if (vl >= sizeof(cenc)) vl = sizeof(cenc) - 1;
                        memcpy(cenc, q + 17, vl);
                        cenc[vl] = '\0';
                        while (cenc[0] == ' ') memmove(cenc, cenc + 1, strlen(cenc));
                        enc_header = cenc;
                        break;
                    }
                    if (!nl) break;
                    q = nl + 1;
                }
            }
        }
        if (enc_header && (strcasecmp(enc_header, "gzip") == 0 ||
                           strcasecmp(enc_header, "x-gzip") == 0 ||
                           strcasecmp(enc_header, "deflate") == 0)) {
            int enc = strcasecmp(enc_header, "deflate") == 0 ? 1 : 0;
            size_t blen = h.body.len();
            size_t bi;
            unsigned char *rawp = (unsigned char *)cplus_alloc(blen > 0 ? blen : 1);
            ByteBuf decoded = ByteBuf();
            if (!rawp) { rc = CCURL_ERR_OUT_OF_MEMORY; goto done; }
            for (bi = 0; bi < blen; bi++) rawp[bi] = h.body.get(bi);
            if (gunzip_raw(rawp, blen, enc, &decoded) != 0) {
                cplus_release(rawp);
                decoded.drop();
                rc = CCURL_ERR_BAD_ENCODING;
                goto done;
            }
            cplus_release(rawp);
            h.copy_body(&decoded);
            decoded.drop();
        }
    }

    /* ---- fill response ---- */
    r->status = h.status;
    copy_str(r->http_version, sizeof(r->http_version), h.version);
    copy_str(r->reason, sizeof(r->reason), h.reason);
    r->headers = dup_alloc(all_headers.c_str());
    r->header_len = all_headers.length();
    if (!r->headers) r->headers = dup_alloc("");
    if (h.body.len() > 0) {
        size_t bi;
        r->body = (unsigned char *)cplus_alloc(h.body.len());
        if (r->body) {
            for (bi = 0; bi < h.body.len(); bi++) r->body[bi] = h.body.get(bi);
            r->body_len = h.body.len();
        } else {
            r->body_len = 0;
        }
    } else {
        r->body = NULL;
        r->body_len = 0;
    }
    copy_str(r->content_type, sizeof(r->content_type), h.content_type);
    copy_str(r->location, sizeof(r->location), h.location);
    copy_str(r->effective_url, sizeof(r->effective_url), current_url.c_str());
    r->redirect_count = redirects;
    r->reused_connection = last_reused;
    r->request_bytes = total_request_bytes;
    r->raw_body_bytes = h.raw_bytes;
    r->time_connect_ms = time_connect_ms;
    r->time_appconnect_ms = time_appconnect_ms;
    r->time_starttransfer_ms = ttfb_ms;
    r->time_total_ms = now_ms() - t_start;
    if (r->time_total_ms > 0)
        r->speed_bps = (double)r->raw_body_bytes / (r->time_total_ms / 1000.0);

    if (o->keep_alive && !h.conn_close) s->conn_valid = 1;
    else { s->conn->close_conn(); s->conn_valid = 0; }
    s->n_requests++;
    if (last_reused) s->n_reuses++;

    if (o->cookies_out[0]) {
        rc = ccurl_session_cookie_save(s, o->cookies_out);
        if (rc != CCURL_OK) goto done;
    }
    if (o->fail_on_error && r->status >= 400) {
        rc = CCURL_ERR_HTTP_ERROR;
        goto done;
    }
    rc = CCURL_OK;

done:
    if (o->verbose && rc == CCURL_OK && r->status > 0) {
        fprintf(stderr, "* Connection %s\n", last_reused ? "reused (keep-alive)" : "closed");
    }
    if (rc != CCURL_OK && rc != CCURL_ERR_HTTP_ERROR) {
        /* leave a clean, empty response on transport failures */
        if (s) { if (s->conn_valid) s->conn->close_conn(); s->conn_valid = 0; }
    }
    return rc;
}

int ccurl_fetch(ccurl_session *s, const char *url, ccurl_response *r) {
    ccurl_opts o;
    int rc;
    ccurl_opts_init(&o);
    o.follow_redirects = 1;
    o.compressed = 1;
    rc = ccurl_perform(s, &o, url, r);
    ccurl_opts_free(&o);
    return rc;
}

/* ------------------------------------------------------------------ */
/* --write-out formatter                                               */
/* ------------------------------------------------------------------ */

int ccurl_format_writeout(const char *fmt, const ccurl_opts *o,
                          const ccurl_response *r, char *out, size_t outsz) {
    size_t opos = 0;
    const char *p;
    if (!fmt || !out || outsz == 0) return -1;
    out[0] = '\0';
    for (p = fmt; *p; p++) {
        char piece[512];
        if (*p == '\\' && p[1]) {
            p++;
            if (*p == 'n') piece[0] = '\n', piece[1] = '\0';
            else if (*p == 'r') piece[0] = '\r', piece[1] = '\0';
            else if (*p == 't') piece[0] = '\t', piece[1] = '\0';
            else if (*p == '\\') piece[0] = '\\', piece[1] = '\0';
            else { piece[0] = '\\'; piece[1] = *p; piece[2] = '\0'; }
        } else if (*p == '%' && p[1] == '%') {
            p++;
            piece[0] = '%'; piece[1] = '\0';
        } else if (*p == '%' && p[1] == '{') {
            const char * CPLUS_NULLABLE e = strchr(p + 2, '}');
            char var[64];
            size_t vl;
            if (!e) { piece[0] = '%'; piece[1] = '\0'; }
            else {
                vl = (size_t)(e - p - 2);
                if (vl >= sizeof(var)) vl = sizeof(var) - 1;
                memcpy(var, p + 2, vl);
                var[vl] = '\0';
                p = e;
                if (strcmp(var, "http_code") == 0) snprintf(piece, sizeof(piece), "%d", r->status);
                else if (strcmp(var, "http_version") == 0) {
                    const char *v = r->http_version;
                    if (strncmp(v, "HTTP/", 5) == 0) v += 5;
                    snprintf(piece, sizeof(piece), "%s", v);
                } else if (strcmp(var, "size_download") == 0) snprintf(piece, sizeof(piece), "%zu", r->body_len);
                else if (strcmp(var, "size_header") == 0) snprintf(piece, sizeof(piece), "%zu", r->header_len);
                else if (strcmp(var, "size_request") == 0) snprintf(piece, sizeof(piece), "%zu", r->request_bytes);
                else if (strcmp(var, "time_total") == 0) snprintf(piece, sizeof(piece), "%.6f", r->time_total_ms / 1000.0);
                else if (strcmp(var, "time_connect") == 0) snprintf(piece, sizeof(piece), "%.6f", r->time_connect_ms / 1000.0);
                else if (strcmp(var, "time_appconnect") == 0) snprintf(piece, sizeof(piece), "%.6f", r->time_appconnect_ms / 1000.0);
                else if (strcmp(var, "time_starttransfer") == 0) snprintf(piece, sizeof(piece), "%.6f", r->time_starttransfer_ms / 1000.0);
                else if (strcmp(var, "speed_download") == 0) snprintf(piece, sizeof(piece), "%.0f", r->speed_bps);
                else if (strcmp(var, "num_redirects") == 0) snprintf(piece, sizeof(piece), "%d", r->redirect_count);
                else if (strcmp(var, "url_effective") == 0) snprintf(piece, sizeof(piece), "%s", r->effective_url);
                else if (strcmp(var, "content_type") == 0) snprintf(piece, sizeof(piece), "%s", r->content_type);
                else if (strcmp(var, "remote_ip") == 0) snprintf(piece, sizeof(piece), "%s", r->remote_ip);
                else if (strcmp(var, "remote_port") == 0) snprintf(piece, sizeof(piece), "%d", r->remote_port);
                else if (strcmp(var, "method") == 0) snprintf(piece, sizeof(piece), "%s", (o && o->headers_only) ? "HEAD" : (o && o->method[0] ? o->method : (o && (o->body || o->upload_path[0] || o->form_count) ? "POST" : "GET")));
                else if (strcmp(var, "redirect_url") == 0) snprintf(piece, sizeof(piece), "%s", r->location);
                else if (strcmp(var, "reused") == 0) snprintf(piece, sizeof(piece), "%d", r->reused_connection);
                else snprintf(piece, sizeof(piece), "%%{%s}", var);
            }
        } else {
            piece[0] = *p;
            piece[1] = '\0';
        }
        {
            size_t pl = strlen(piece);
            if (opos + pl + 1 > outsz) return -1;
            memcpy(out + opos, piece, pl);
            opos += pl;
            out[opos] = '\0';
        }
    }
    return (int)opos;
}

/* ------------------------------------------------------------------ */
/* --selftest                                                          */
/* ------------------------------------------------------------------ */

static int st_pass = 0;
static int st_fail = 0;
static int st_verbose = 0;

static void st_check(int cond, const char *name) {
    if (cond) {
        st_pass++;
        if (st_verbose) printf("ok %d - %s\n", st_pass + st_fail, name);
    } else {
        st_fail++;
        printf("not ok %d - %s\n", st_pass + st_fail, name);
    }
}

static int st_deflate(const char *src, int raw, unsigned char **out, size_t *out_len) {
    z_stream zs;
    ByteBuf buf = ByteBuf();
    size_t i;
    unsigned char *p;
    memset(&zs, 0, sizeof(zs));
    if (deflateInit2(&zs, Z_DEFAULT_COMPRESSION, Z_DEFLATED, raw ? -15 : 15, 8, Z_DEFAULT_STRATEGY) != Z_OK)
        return -1;
    {
        int rc;
        zs.next_in = (Bytef *)src;
        zs.avail_in = (uInt)strlen(src);
        for (;;) {
            unsigned char tmp[4096];
            size_t have;
            zs.next_out = tmp;
            zs.avail_out = sizeof(tmp);
            rc = deflate(&zs, Z_FINISH);
            have = sizeof(tmp) - zs.avail_out;
            buf.append(tmp, have);
            if (rc == Z_STREAM_END) break;
            if (rc != Z_OK) { buf.drop(); deflateEnd(&zs); return -1; }
        }
        deflateEnd(&zs);
        p = (unsigned char *)cplus_alloc(buf.len() > 0 ? buf.len() : 1);
        if (!p) { buf.drop(); return -1; }
        for (i = 0; i < buf.len(); i++) p[i] = buf.get(i);
        *out = p;
        *out_len = buf.len();
        buf.drop();
        return 0;
    }
}

int ccurl_selftest(int verbose) {
    ccurl_url u;
    char buf[1024];
    st_pass = 0;
    st_fail = 0;
    st_verbose = verbose;

    /* --- URL parsing --- */
    st_check(ccurl_url_parse("http://example.com", &u) == CCURL_OK &&
             strcmp(u.host, "example.com") == 0 && u.port == 80 && !u.is_tls &&
             strcmp(u.path, "/") == 0, "url: bare http URL gets default port and /");
    st_check(ccurl_url_parse("https://Example.COM:8443/a/b?x=1#frag", &u) == CCURL_OK &&
             u.is_tls && u.port == 8443 && strcmp(u.host, "example.com") == 0 &&
             strcmp(u.path, "/a/b?x=1") == 0, "url: https with port, query, fragment dropped, host lowercased");
    st_check(ccurl_url_parse("https://example.com/", &u) == CCURL_OK && u.port == 443,
             "url: https default port 443");
    st_check(ccurl_url_parse("example.com/path", &u) == CCURL_OK &&
             strcmp(u.scheme, "http") == 0 && strcmp(u.path, "/path") == 0,
             "url: missing scheme defaults to http");
    st_check(ccurl_url_parse("localhost:8080/x", &u) == CCURL_OK && u.port == 8080 &&
             strcmp(u.host, "localhost") == 0, "url: host:port without scheme");
    st_check(ccurl_url_parse("http://user:secret@example.com/", &u) == CCURL_OK &&
             u.has_auth && strcmp(u.user, "user") == 0 && strcmp(u.pass, "secret") == 0 &&
             strcmp(u.host, "example.com") == 0, "url: userinfo parsed");
    st_check(ccurl_url_parse("http://[::1]:8080/x", &u) == CCURL_OK &&
             strcmp(u.host, "::1") == 0 && u.port == 8080, "url: IPv6 literal with brackets");
    st_check(ccurl_url_parse("ftp://example.com/", &u) == CCURL_ERR_UNSUPPORTED_PROTOCOL,
             "url: unsupported scheme rejected (exit 1)");
    st_check(ccurl_url_parse("http://", &u) == CCURL_ERR_URL_MALFORMED, "url: empty host rejected");
    st_check(ccurl_url_parse("http://example.com:99999/", &u) == CCURL_ERR_URL_MALFORMED,
             "url: out-of-range port rejected");
    st_check(ccurl_url_parse("http://exa mple.com/", &u) == CCURL_ERR_URL_MALFORMED,
             "url: space in URL rejected");
    st_check(ccurl_url_parse("", &u) == CCURL_ERR_URL_MALFORMED, "url: empty string rejected");
    st_check(ccurl_url_parse("http://example.com?q=1", &u) == CCURL_OK &&
             strcmp(u.path, "/?q=1") == 0, "url: query-only path becomes /?q=1");

    /* --- redirect resolution --- */
    st_check(ccurl_url_resolve("http://h/a/b/c", "/x/y", buf, sizeof(buf)) == 0 &&
             strcmp(buf, "http://h/x/y") == 0, "resolve: absolute path");
    st_check(ccurl_url_resolve("http://h/a/b/c", "d", buf, sizeof(buf)) == 0 &&
             strcmp(buf, "http://h/a/b/d") == 0, "resolve: relative path replaces last segment");
    st_check(ccurl_url_resolve("http://h/a/b/c", "../d", buf, sizeof(buf)) == 0 &&
             strcmp(buf, "http://h/a/d") == 0, "resolve: parent traversal normalised");
    st_check(ccurl_url_resolve("http://h/a/b", "//other/x", buf, sizeof(buf)) == 0 &&
             strcmp(buf, "http://other/x") == 0, "resolve: protocol-relative URL");
    st_check(ccurl_url_resolve("http://h/a/b?z=1", "?q=2", buf, sizeof(buf)) == 0 &&
             strcmp(buf, "http://h/a/b?q=2") == 0, "resolve: query-only reference");
    st_check(ccurl_url_resolve("http://h/a/b", "https://x/y", buf, sizeof(buf)) == 0 &&
             strcmp(buf, "https://x/y") == 0, "resolve: absolute URL");
    st_check(ccurl_url_resolve("http://h/a/b/c/", "./d/./e", buf, sizeof(buf)) == 0 &&
             strcmp(buf, "http://h/a/b/c/d/e") == 0, "resolve: dot segments");

    /* --- base64 / urlencode --- */
    ccurl_base64_encode((const unsigned char *)"", 0, buf, sizeof(buf));
    st_check(strcmp(buf, "") == 0, "base64: empty");
    ccurl_base64_encode((const unsigned char *)"f", 1, buf, sizeof(buf));
    st_check(strcmp(buf, "Zg==") == 0, "base64: f");
    ccurl_base64_encode((const unsigned char *)"fo", 2, buf, sizeof(buf));
    st_check(strcmp(buf, "Zm8=") == 0, "base64: fo");
    ccurl_base64_encode((const unsigned char *)"user:pass", 9, buf, sizeof(buf));
    st_check(strcmp(buf, "dXNlcjpwYXNz") == 0, "base64: user:pass");
    ccurl_url_encode("a b/c?d=e&f", buf, sizeof(buf));
    st_check(strcmp(buf, "a%20b%2Fc%3Fd%3De%26f") == 0, "urlencode: reserved bytes");
    ccurl_url_encode("Az09-_.~", buf, sizeof(buf));
    st_check(strcmp(buf, "Az09-_.~") == 0, "urlencode: unreserved kept");

    /* --- gzip / deflate --- */
    {
        const char *sample = "ccurl selftest payload; the quick brown fox jumps over the lazy dog. 0123456789 0123456789 0123456789";
        unsigned char * CPLUS_NULLABLE comp = NULL, * CPLUS_NULLABLE dec = NULL;
        size_t clen = 0, dlen = 0;
        if (st_deflate(sample, 0, &comp, &clen) == 0) {
            int ok = ccurl_gunzip(comp, clen, 1, &dec, &dlen) == 0 &&
                     dlen == strlen(sample) && memcmp(dec, sample, dlen) == 0;
            st_check(ok, "deflate: zlib stream round-trip");
            if (dec) { cplus_release(dec); dec = NULL; }
            cplus_release(comp); comp = NULL;
        } else st_check(0, "deflate: zlib stream round-trip");
        if (st_deflate(sample, 1, &comp, &clen) == 0) {
            int ok = ccurl_gunzip(comp, clen, 1, &dec, &dlen) == 0 &&
                     dlen == strlen(sample) && memcmp(dec, sample, dlen) == 0;
            st_check(ok, "deflate: raw stream fallback");
            if (dec) { cplus_release(dec); dec = NULL; }
            cplus_release(comp); comp = NULL;
        } else st_check(0, "deflate: raw stream fallback");
        {
            /* gzip via zlib's gzip wrapper */
            z_stream zs;
            unsigned char gz[2048];
            size_t glen = 0;
            memset(&zs, 0, sizeof(zs));
            if (deflateInit2(&zs, Z_DEFAULT_COMPRESSION, Z_DEFLATED, 15 + 16, 8, Z_DEFAULT_STRATEGY) == Z_OK) {
                zs.next_in = (Bytef *)sample;
                zs.avail_in = (uInt)strlen(sample);
                zs.next_out = gz;
                zs.avail_out = sizeof(gz);
                deflate(&zs, Z_FINISH);
                glen = sizeof(gz) - zs.avail_out;
                deflateEnd(&zs);
                st_check(ccurl_gunzip(gz, glen, 0, &dec, &dlen) == 0 &&
                         dlen == strlen(sample) && memcmp(dec, sample, dlen) == 0,
                         "gzip: round-trip");
                if (dec) { cplus_release(dec); dec = NULL; }
            }
            st_check(ccurl_gunzip((const unsigned char *)"not compressed at all", 22, 0, &dec, &dlen) != 0,
                     "gzip: garbage rejected");
        }
    }

    /* --- header parsing helpers --- */
    {
        char name[64], val[256];
        st_check(split_header("Content-Type:  text/plain; charset=utf-8 ", name, sizeof(name), val, sizeof(val)) == 0 &&
                 strcmp(name, "Content-Type") == 0 && strcmp(val, "text/plain; charset=utf-8") == 0,
                 "header: split and trim");
        st_check(split_header("NoColonHere", name, sizeof(name), val, sizeof(val)) != 0,
                 "header: line without colon rejected");
        st_check(has_token("gzip, deflate, br", "deflate") == 1 &&
                 has_token("gzip, deflate", "br") == 0 &&
                 has_token("keep-alive", "close") == 0 &&
                 has_token("chunked", "chunked") == 1, "header: token matching");
        st_check(ci_find("Transfer-Encoding: chunked", "chunked") != NULL, "header: case-insensitive find");
    }

    /* --- status line --- */
    {
        char ver[16], reason[128];
        int status = 0;
        st_check(parse_status_line("HTTP/1.1 200 OK", ver, sizeof(ver), &status, reason, sizeof(reason)) == 0 &&
                 status == 200 && strcmp(ver, "HTTP/1.1") == 0 && strcmp(reason, "OK") == 0,
                 "status: 200 OK");
        st_check(parse_status_line("HTTP/1.1 404 Not Found", ver, sizeof(ver), &status, reason, sizeof(reason)) == 0 &&
                 status == 404 && strcmp(reason, "Not Found") == 0, "status: 404 Not Found");
        st_check(parse_status_line("HTTP/2 200", ver, sizeof(ver), &status, reason, sizeof(reason)) == 0 &&
                 status == 200 && strcmp(ver, "HTTP/2") == 0, "status: HTTP/2 form");
        st_check(parse_status_line("garbage", ver, sizeof(ver), &status, reason, sizeof(reason)) != 0,
                 "status: garbage rejected");
    }

    /* --- cookies --- */
    {
        ccurl_session *s = ccurl_session_new();
        char hdr[512];
        st_check(s != NULL, "session: created");
        ccurl_session_cookie_add(s, "sid=abc123; Path=/; HttpOnly", "example.com", "/app/page", 0);
        st_check(ccurl_session_cookie_header(s, "example.com", "/app/x", 0, hdr, sizeof(hdr)) > 0 &&
                 strcmp(hdr, "sid=abc123") == 0, "cookie: host-only cookie sent back");
        st_check(ccurl_session_cookie_header(s, "sub.example.com", "/app/x", 0, hdr, sizeof(hdr)) == 0,
                 "cookie: host-only cookie not sent to subdomain");
        ccurl_session_cookie_add(s, "pref=dark; Domain=example.com; Path=/", "www.example.com", "/", 0);
        st_check(ccurl_session_cookie_header(s, "api.example.com", "/", 0, hdr, sizeof(hdr)) > 0 &&
                 strstr(hdr, "pref=dark") != NULL, "cookie: domain cookie matched on sibling host");
        st_check(strstr(hdr, "sid=abc123") == NULL, "cookie: path scoping hides /app cookie at /");
        ccurl_session_cookie_add(s, "gone=1; Max-Age=0", "example.com", "/", 0);
        st_check(ccurl_session_cookie_header(s, "example.com", "/", 0, hdr, sizeof(hdr)) >= 0 &&
                 strstr(hdr, "gone=") == NULL, "cookie: Max-Age=0 deletes");
        ccurl_session_cookie_add(s, "evil=1; Domain=other.com", "example.com", "/", 0);
        st_check(ccurl_session_cookie_header(s, "example.com", "/", 0, hdr, sizeof(hdr)) >= 0 &&
                 strstr(hdr, "evil=") == NULL, "cookie: foreign Domain rejected");
        ccurl_session_cookie_add(s, "sec=1; Secure", "example.com", "/", 1);
        st_check(ccurl_session_cookie_header(s, "example.com", "/", 0, hdr, sizeof(hdr)) >= 0 &&
                 strstr(hdr, "sec=") == NULL, "cookie: Secure cookie withheld on http");
        st_check(ccurl_session_cookie_header(s, "example.com", "/", 1, hdr, sizeof(hdr)) > 0 &&
                 strstr(hdr, "sec=1") != NULL, "cookie: Secure cookie sent on https");
        ccurl_session_cookie_add(s, "exp=1; Expires=Thu, 01 Jan 1970 00:00:00 GMT", "example.com", "/", 0);
        st_check(ccurl_session_cookie_header(s, "example.com", "/", 0, hdr, sizeof(hdr)) >= 0 &&
                 strstr(hdr, "exp=") == NULL, "cookie: expired cookie dropped");
        ccurl_session_cookie_add(s, "future=9; Max-Age=3600", "example.com", "/", 0);
        st_check(ccurl_session_cookie_header(s, "example.com", "/", 0, hdr, sizeof(hdr)) > 0 &&
                 strstr(hdr, "future=9") != NULL, "cookie: Max-Age kept");
        {
            const char *jar = "/tmp/ccurl_selftest_cookies.txt";
            char hdr2[512];
            st_check(ccurl_session_cookie_save(s, jar) == CCURL_OK, "cookie: jar saved");
            {
                ccurl_session *s2 = ccurl_session_new();
                st_check(ccurl_session_cookie_load(s2, jar) == CCURL_OK &&
                         ccurl_session_cookie_header(s2, "example.com", "/app/x", 1, hdr2, sizeof(hdr2)) > 0 &&
                         strstr(hdr2, "sid=abc123") != NULL, "cookie: jar reload round-trip");
                ccurl_session_free(s2);
            }
            remove(jar);
        }
        ccurl_session_free(s);
    }

    /* --- multipart & options --- */
    {
        ccurl_opts o;
        ccurl_form_part *p;
        ccurl_opts_init(&o);
        st_check(o.keep_alive == 1 && strcmp(o.user_agent, CCURL_USER_AGENT) == 0,
                 "opts: defaults");
        st_check(ccurl_opts_add_header(&o, "X-Test: 1") == CCURL_OK && o.header_count == 1 &&
                 custom_header_named(&o, "x-test") == 1, "opts: custom header added");
        st_check(ccurl_opts_add_header(&o, "Bad: a\r\nInjected: b") != CCURL_OK,
                 "opts: CRLF header injection rejected");
        st_check(ccurl_opts_add_form(&o, "field=hello world") == CCURL_OK &&
                 o.form_count == 1 && o.forms[0].kind == CCURL_FORM_LITERAL &&
                 strcmp(o.forms[0].value, "hello world") == 0, "form: literal part");
        st_check(ccurl_opts_add_form(&o, "upload=@/tmp/some.png") == CCURL_OK &&
                 o.forms[1].kind == CCURL_FORM_FILE &&
                 strcmp(o.forms[1].content_type, "image/png") == 0, "form: file part guesses content type");
        p = &o.forms[1];
        st_check(strcmp(p->filename, "/tmp/some.png") == 0, "form: file path kept");
        st_check(ccurl_opts_append_body(&o, "a=1", 3, 0) == CCURL_OK &&
                 ccurl_opts_append_body(&o, "b=2", 3, 1) == CCURL_OK &&
                 o.body_len == 7 && strcmp(o.body, "a=1&b=2") == 0, "opts: bodies joined with &");
        ccurl_opts_free(&o);
    }

    /* --- body framing helpers --- */
    {
        ccurl_url u;
        ccurl_opts o;
        Text head = Text();
        ccurl_opts_init(&o);
        ccurl_url_parse("http://example.com:8080/p?q=1", &u);
        build_request_head(&head, &u, &o, "POST", 1, 11, 0,
                           "application/x-www-form-urlencoded", 1, "user:pass", NULL);
        st_check(strstr(head.c_str(), "POST /p?q=1 HTTP/1.1\r\n") == head.c_str() &&
                 strstr(head.c_str(), "Host: example.com:8080\r\n") != NULL &&
                 strstr(head.c_str(), "Content-Length: 11\r\n") != NULL &&
                 strstr(head.c_str(), "Authorization: Basic dXNlcjpwYXNz\r\n") != NULL,
                 "request: request line, host, length, basic auth");
        head.clear();
        build_request_head(&head, &u, &o, "POST", 1, 5, 1, "text/plain", 0, "", NULL);
        st_check(strstr(head.c_str(), "Transfer-Encoding: chunked\r\n") != NULL &&
                 strstr(head.c_str(), "Content-Length:") == NULL,
                 "request: chunked request has no Content-Length");
        head.clear();
        build_request_head(&head, &u, &o, "GET", 0, 0, 0, NULL, 0, "", NULL);
        st_check(strstr(head.c_str(), "Content-Length:") == NULL &&
                 strstr(head.c_str(), "Authorization:") == NULL,
                 "request: GET has no body headers");
        {
            char hosth[64];
            build_host_header(&u, hosth, sizeof(hosth));
            st_check(strcmp(hosth, "example.com:8080") == 0, "request: Host includes non-default port");
        }
        {
            ccurl_url u2;
            char hosth[64];
            ccurl_url_parse("https://example.com/", &u2);
            build_host_header(&u2, hosth, sizeof(hosth));
            st_check(strcmp(hosth, "example.com") == 0, "request: Host omits default port");
        }
        head.drop();
        ccurl_opts_free(&o);
    }

    /* --- date parsing --- */
    st_check(parse_http_date("Thu, 01 Jan 1970 00:00:00 GMT") == 0, "date: epoch");
    st_check(parse_http_date("Wed, 21 Oct 2015 07:28:00 GMT") == 1445412480LL, "date: RFC 1123");
    st_check(parse_http_date("garbage") < 0, "date: garbage rejected");

    /* --- write-out --- */
    {
        ccurl_response r;
        ccurl_opts o;
        char out[512];
        ccurl_response_init(&r);
        ccurl_opts_init(&o);
        r.status = 201;
        r.body_len = 1234;
        r.header_len = 99;
        r.time_total_ms = 12.5;
        r.redirect_count = 2;
        strcpy(r.effective_url, "http://example.com/x");
        st_check(ccurl_format_writeout("code=%{http_code} size=%{size_download} redirs=%{num_redirects}\\n",
                                       &o, &r, out, sizeof(out)) > 0 &&
                 strcmp(out, "code=201 size=1234 redirs=2\n") == 0, "writeout: numeric vars");
        st_check(ccurl_format_writeout("%{url_effective} t=%{time_total} %%\\t!", &o, &r, out, sizeof(out)) > 0 &&
                 strcmp(out, "http://example.com/x t=0.012500 %\t!") == 0, "writeout: url, time, escapes");
    }

    printf("# selftest: %d passed, %d failed\n", st_pass, st_fail);
    if (st_verbose && st_fail == 0) printf("# all checks passed\n");
    return st_fail;
}
