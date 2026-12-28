/* cb_net_http.cp — HTTP/1.1 client over POSIX sockets + OpenSSL.
 *
 * Wave 1, stream W1-9 (net + cli). Implements cb_http_fetch,
 * cb_http_response_drop, cb_http_opts_init and cb_net_read_file from
 * cb_net.hp: GET/POST, TLS verification, redirects (301/302/303/307/308),
 * chunked transfer, Content-Length, gzip/deflate/br decoding, cookies,
 * custom headers, User-Agent, Accept-Language, --insecure and --timeout.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <stdint.h>
#include <errno.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <netdb.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <poll.h>

#include <openssl/ssl.h>
#include <openssl/err.h>
#include <openssl/x509v3.h>

#include "../include/cb_base.hp"
#include "../include/cb_net.hp"

/* Declared in cb_net_cookie.cp. */
void cb_cookie_jar_add_set_cookie(CbCookieJar *jar, const CbUrl *url, const char *header_value);

static double net_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1000000.0;
}

static char * CPLUS_NULLABLE net_strndup(const char *s, size_t n) {
    char *p;
    if (!s) return NULL;
    p = (char *)malloc(n + 1);
    if (!p) return NULL;
    if (n > 0) memcpy(p, s, n);
    memcpy(p + n, "", 1);
    return p;
}

static char * CPLUS_NULLABLE net_strdup(const char *s) {
    if (!s) return NULL;
    return net_strndup(s, strlen(s));
}

void cb_http_opts_init(CbHttpOpts *opts) {
    if (!opts) return;
    memset(opts, 0, sizeof(*opts));
    opts->method = "GET";
    opts->timeout_ms = 30000;
    opts->follow_redirects = 1;
    opts->max_redirects = 20;
}

void cb_http_response_drop(CbHttpResponse *resp) {
    uint32_t i;
    if (!resp) return;
    for (i = 0; i < resp->header_count; i++) {
        free(resp->headers[i].name);
        free(resp->headers[i].value);
    }
    free(resp->headers);
    free(resp->final_url);
    free(resp->content_type);
    free(resp->body);
    memset(resp, 0, sizeof(*resp));
}

static int resp_add_header(CbHttpResponse *resp, const char *name, size_t name_len, const char *value,
                           size_t value_len) {
    CbHttpHeader *grown;
    char *n, *v;
    if (resp->header_count == 0x7fffffff) return -1;
    grown = (CbHttpHeader *)realloc(resp->headers,
                                    (size_t)(resp->header_count + 1) * sizeof(CbHttpHeader));
    if (!grown) return -1;
    resp->headers = grown;
    n = net_strndup(name, name_len);
    v = net_strndup(value, value_len);
    if (!n || !v) {
        free(n);
        free(v);
        return -1;
    }
    resp->headers[resp->header_count].name = n;
    resp->headers[resp->header_count].value = v;
    resp->header_count++;
    return 0;
}

static void resp_clear_headers(CbHttpResponse *resp) {
    uint32_t i;
    for (i = 0; i < resp->header_count; i++) {
        free(resp->headers[i].name);
        free(resp->headers[i].value);
    }
    free(resp->headers);
    resp->headers = NULL;
    resp->header_count = 0;
    free(resp->content_type);
    resp->content_type = NULL;
}

static const char * CPLUS_NULLABLE resp_header(const CbHttpResponse *resp, const char *name) {
    uint32_t i;
    if (!resp || !name) return NULL;
    for (i = 0; i < resp->header_count; i++) {
        if (strcasecmp(resp->headers[i].name, name) == 0) return resp->headers[i].value;
    }
    return NULL;
}

/* ---------------- Connection ---------------- */

typedef struct NetConn {
    int fd;
    SSL_CTX *ctx;
    SSL *ssl;
    unsigned char rbuf[16384];
    size_t rpos;
    size_t rlen;
    int eof;
} NetConn;

static void conn_reset(NetConn *c) {
    memset(c, 0, sizeof(*c));
    c->fd = -1;
}

static void conn_close(NetConn *c) {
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
    c->rpos = 0;
    c->rlen = 0;
    c->eof = 0;
}

static int fd_wait(int fd, int want_write, double deadline) {
    for (;;) {
        struct pollfd pfd;
        int timeout = -1;
        int rc;
        if (deadline > 0) {
            double left = deadline - net_now_ms();
            if (left <= 0) return CB_NET_ERR_TIMEOUT;
            timeout = (int)left;
            if (timeout < 1) timeout = 1;
        }
        pfd.fd = fd;
        pfd.events = (short)(want_write ? POLLOUT : POLLIN);
        pfd.revents = 0;
        rc = poll(&pfd, 1, timeout);
        if (rc > 0) return 0;
        if (rc == 0) return CB_NET_ERR_TIMEOUT;
        if (errno == EINTR) continue;
        return CB_NET_ERR_CONNECT;
    }
}

static CbNetError conn_write_all(NetConn *c, const void *data, size_t len, double deadline) {
    const unsigned char *p = (const unsigned char *)data;
    size_t off = 0;
    while (off < len) {
        if (c->ssl) {
            size_t chunk = len - off;
            int n;
            if (chunk > (1u << 20)) chunk = (1u << 20);
            n = SSL_write(c->ssl, p + off, (int)chunk);
            if (n > 0) {
                off += (size_t)n;
                continue;
            }
            {
                int e = SSL_get_error(c->ssl, n);
                if (e == SSL_ERROR_WANT_READ || e == SSL_ERROR_WANT_WRITE) {
                    int rc = fd_wait(c->fd, e == SSL_ERROR_WANT_WRITE, deadline);
                    if (rc != 0) return rc == CB_NET_ERR_TIMEOUT ? CB_NET_ERR_TIMEOUT : CB_NET_ERR_SEND;
                    continue;
                }
            }
            return CB_NET_ERR_SEND;
        } else {
            ssize_t n;
#ifdef MSG_NOSIGNAL
            n = send(c->fd, p + off, len - off, MSG_NOSIGNAL);
#else
            n = send(c->fd, p + off, len - off, 0);
#endif
            if (n > 0) {
                off += (size_t)n;
                continue;
            }
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                int rc = fd_wait(c->fd, 1, deadline);
                if (rc != 0) return rc == CB_NET_ERR_TIMEOUT ? CB_NET_ERR_TIMEOUT : CB_NET_ERR_SEND;
                continue;
            }
            if (n < 0 && errno == EINTR) continue;
            return CB_NET_ERR_SEND;
        }
    }
    return CB_NET_OK;
}

/* Returns 0 with buffered data, 1 on EOF, negative error code. */
static int conn_fill(NetConn *c, double deadline) {
    if (c->rpos < c->rlen) return 0;
    if (c->eof) return 1;
    c->rpos = 0;
    c->rlen = 0;
    for (;;) {
        if (c->ssl) {
            int n = SSL_read(c->ssl, c->rbuf, (int)sizeof(c->rbuf));
            if (n > 0) {
                c->rlen = (size_t)n;
                return 0;
            }
            {
                int e = SSL_get_error(c->ssl, n);
                if (e == SSL_ERROR_WANT_READ || e == SSL_ERROR_WANT_WRITE) {
                    int rc = fd_wait(c->fd, e == SSL_ERROR_WANT_WRITE, deadline);
                    if (rc != 0) return rc == CB_NET_ERR_TIMEOUT ? CB_NET_ERR_TIMEOUT : CB_NET_ERR_RECV;
                    continue;
                }
                if (e == SSL_ERROR_ZERO_RETURN) {
                    c->eof = 1;
                    return 1;
                }
            }
            return CB_NET_ERR_RECV;
        } else {
            ssize_t n = recv(c->fd, c->rbuf, sizeof(c->rbuf), 0);
            if (n > 0) {
                c->rlen = (size_t)n;
                return 0;
            }
            if (n == 0) {
                c->eof = 1;
                return 1;
            }
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                int rc = fd_wait(c->fd, 0, deadline);
                if (rc != 0) return rc == CB_NET_ERR_TIMEOUT ? CB_NET_ERR_TIMEOUT : CB_NET_ERR_RECV;
                continue;
            }
            if (errno == EINTR) continue;
            return CB_NET_ERR_RECV;
        }
    }
}

/* Read one line (without CR/LF). Returns 0 ok, 1 EOF with no data, <0 error. */
static int conn_read_line(NetConn *c, CbBuf *line, double deadline) {
    cb_buf_clear(line);
    for (;;) {
        int rc;
        if (c->rpos >= c->rlen) {
            rc = conn_fill(c, deadline);
            if (rc != 0) {
                if (rc == 1) return cb_buf_len(line) ? 0 : 1;
                return rc;
            }
        }
        while (c->rpos < c->rlen) {
            unsigned char ch = c->rbuf[c->rpos++];
            if (ch == '\n') {
                size_t len = cb_buf_len(line);
                if (len > 0 && line->data[len - 1] == '\r') {
                    line->len = len - 1;
                    line->data[len - 1] = '\0';
                }
                return 0;
            }
            if (cb_buf_len(line) > 65536) return CB_NET_ERR_RECV;
            if (cb_buf_putc(line, (char)ch) != 0) return CB_NET_ERR_OOM;
        }
    }
}

static CbNetError conn_read_append(NetConn *c, CbBuf *out, size_t count, double deadline) {
    size_t got = 0;
    while (got < count) {
        int rc;
        size_t avail, take;
        if (c->rpos >= c->rlen) {
            rc = conn_fill(c, deadline);
            if (rc != 0) return rc == 1 ? CB_NET_ERR_RECV : (CbNetError)rc;
        }
        avail = c->rlen - c->rpos;
        take = avail < (count - got) ? avail : (count - got);
        if (cb_buf_append(out, (const char *)(c->rbuf + c->rpos), take) != 0) return CB_NET_ERR_OOM;
        c->rpos += take;
        got += take;
    }
    return CB_NET_OK;
}

static CbNetError conn_read_to_eof(NetConn *c, CbBuf *out, double deadline) {
    for (;;) {
        int rc;
        if (c->rpos >= c->rlen) {
            rc = conn_fill(c, deadline);
            if (rc != 0) return rc == 1 ? CB_NET_OK : (CbNetError)rc;
        }
        if (c->rlen > c->rpos) {
            if (cb_buf_append(out, (const char *)(c->rbuf + c->rpos), c->rlen - c->rpos) != 0)
                return CB_NET_ERR_OOM;
            c->rpos = c->rlen;
        }
    }
}

static int net_is_ip_literal(const char *host) {
    unsigned char buf[16];
    if (!host) return 0;
    if (inet_pton(AF_INET, host, buf) == 1) return 1;
    if (inet_pton(AF_INET6, host, buf) == 1) return 1;
    return 0;
}

static CbNetError tls_handshake(NetConn *c, const char *host, int insecure, double deadline) {
    SSL_CTX *ctx;
    SSL *ssl;
    if (!insecure) {
        /* Try the system trust store once; older OpenSSL builds need this. */
        SSL_CTX *probe_ctx = SSL_CTX_new(TLS_client_method());
        if (probe_ctx) {
            if (SSL_CTX_set_default_verify_paths(probe_ctx) != 1) {
                SSL_CTX_free(probe_ctx);
            } else {
                SSL_CTX_free(probe_ctx);
            }
        }
    }
    ctx = SSL_CTX_new(TLS_client_method());
    if (!ctx) return CB_NET_ERR_TLS;
    SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION);
    if (!insecure) {
        SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, NULL);
        if (SSL_CTX_set_default_verify_paths(ctx) != 1) {
            /* Continue: the handshake will fail verification with a clear error. */
        }
    } else {
        SSL_CTX_set_verify(ctx, SSL_VERIFY_NONE, NULL);
    }
    ssl = SSL_new(ctx);
    if (!ssl) {
        SSL_CTX_free(ctx);
        return CB_NET_ERR_TLS;
    }
    SSL_set_fd(ssl, c->fd);
    if (!net_is_ip_literal(host)) {
        SSL_set_tlsext_host_name(ssl, host);
        if (!insecure) SSL_set1_host(ssl, host);
    } else if (!insecure) {
        X509_VERIFY_PARAM *param = SSL_get0_param(ssl);
        X509_VERIFY_PARAM_set1_ip_asc(param, host);
    }
    for (;;) {
        int n = SSL_connect(ssl);
        if (n == 1) break;
        {
            int e = SSL_get_error(ssl, n);
            if (e == SSL_ERROR_WANT_READ || e == SSL_ERROR_WANT_WRITE) {
                int w = fd_wait(c->fd, e == SSL_ERROR_WANT_WRITE, deadline);
                if (w != 0) {
                    SSL_free(ssl);
                    SSL_CTX_free(ctx);
                    return w == CB_NET_ERR_TIMEOUT ? CB_NET_ERR_TIMEOUT : CB_NET_ERR_TLS;
                }
                continue;
            }
        }
        SSL_free(ssl);
        SSL_CTX_free(ctx);
        return CB_NET_ERR_TLS;
    }
    c->ctx = ctx;
    c->ssl = ssl;
    return CB_NET_OK;
}

static CbNetError conn_open(NetConn *c, const CbUrl *u, const CbHttpOpts *opts, double deadline) {
    struct addrinfo hints;
    struct addrinfo * CPLUS_NULLABLE res = NULL;
    struct addrinfo *ai;
    char portstr[16];
    int gai;
    int fd = -1;
    CbNetError last_err = CB_NET_ERR_CONNECT;

    conn_reset(c);
    snprintf(portstr, sizeof(portstr), "%u", (unsigned)u->port);
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    gai = getaddrinfo(u->host, portstr, &hints, &res);
    if (gai != 0 || !res) return CB_NET_ERR_DNS;

    for (ai = res; ai; ai = ai->ai_next) {
        int s = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        int rc;
        int flags;
        if (s < 0) continue;
        flags = fcntl(s, F_GETFL, 0);
        fcntl(s, F_SETFL, flags | O_NONBLOCK);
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
            if (w != 0) {
                close(s);
                if (w == CB_NET_ERR_TIMEOUT) {
                    last_err = CB_NET_ERR_TIMEOUT;
                    break;
                }
                continue;
            }
            {
                int soerr = 0;
                socklen_t sl = sizeof(soerr);
                getsockopt(s, SOL_SOCKET, SO_ERROR, &soerr, &sl);
                if (soerr != 0) {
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
    c->rpos = 0;
    c->rlen = 0;
    c->eof = 0;
    if (strcmp(u->scheme, "https") == 0) {
        CbNetError rc = tls_handshake(c, u->host, opts->insecure, deadline);
        if (rc != CB_NET_OK) {
            conn_close(c);
            return rc;
        }
    }
    return CB_NET_OK;
}

/* ---------------- Request construction ---------------- */

static int header_present(const CbHttpOpts *opts, const char *name) {
    uint32_t i;
    size_t nlen = strlen(name);
    for (i = 0; i < opts->header_count; i++) {
        const char *h = opts->headers[i];
        const char *colon;
        size_t hlen;
        if (!h) continue;
        colon = strchr(h, ':');
        hlen = colon ? (size_t)(colon - h) : strlen(h);
        while (hlen > 0 && (h[hlen - 1] == ' ' || h[hlen - 1] == '\t')) hlen--;
        if (hlen == nlen && strncasecmp(h, name, nlen) == 0) return 1;
    }
    return 0;
}

static int url_default_port(const CbUrl *u) {
    if (strcmp(u->scheme, "http") == 0) return u->port == 80;
    if (strcmp(u->scheme, "https") == 0) return u->port == 443;
    return 0;
}

static CbNetError build_request(const CbUrl *u, const CbHttpOpts *opts, const char *method,
                                const char * CPLUS_NULLABLE body, size_t body_len, CbCookieJar *jar,
                                CbBuf *req) {
    CbBuf cookie;
    char numbuf[64];
    uint32_t i;

    cb_buf_clear(req);
    cb_buf_puts(req, method);
    cb_buf_putc(req, ' ');
    cb_buf_puts(req, (u->path && u->path[0]) ? u->path : "/");
    if (u->query && u->query[0]) {
        cb_buf_putc(req, '?');
        cb_buf_puts(req, u->query);
    }
    cb_buf_puts(req, " HTTP/1.1\r\n");

    if (!header_present(opts, "Host")) {
        cb_buf_puts(req, "Host: ");
        if (strchr(u->host, ':')) {
            cb_buf_putc(req, '[');
            cb_buf_puts(req, u->host);
            cb_buf_putc(req, ']');
        } else {
            cb_buf_puts(req, u->host);
        }
        if (!url_default_port(u)) {
            snprintf(numbuf, sizeof(numbuf), ":%u", (unsigned)u->port);
            cb_buf_puts(req, numbuf);
        }
        cb_buf_puts(req, "\r\n");
    }
    if (!header_present(opts, "User-Agent")) {
        cb_buf_puts(req, "User-Agent: ");
        cb_buf_puts(req, (opts->user_agent && opts->user_agent[0]) ? opts->user_agent
                                                                   : (CB_NAME "/" CB_VERSION));
        cb_buf_puts(req, "\r\n");
    }
    if (!header_present(opts, "Accept")) cb_buf_puts(req, "Accept: */*\r\n");
    if (!header_present(opts, "Accept-Encoding"))
        cb_buf_puts(req, "Accept-Encoding: gzip, deflate, br\r\n");
    if (opts->accept_language && opts->accept_language[0] && !header_present(opts, "Accept-Language")) {
        cb_buf_puts(req, "Accept-Language: ");
        cb_buf_puts(req, opts->accept_language);
        cb_buf_puts(req, "\r\n");
    }
    if (!header_present(opts, "Connection")) cb_buf_puts(req, "Connection: close\r\n");

    if (!header_present(opts, "Cookie") && jar) {
        cb_buf_init(&cookie);
        if (cb_cookie_jar_header(jar, u, &cookie) > 0) {
            cb_buf_puts(req, "Cookie: ");
            cb_buf_puts(req, cb_buf_cstr(&cookie));
            cb_buf_puts(req, "\r\n");
        }
        cb_buf_drop(&cookie);
    }

    for (i = 0; i < opts->header_count; i++) {
        const char *h = opts->headers[i];
        if (!h) continue;
        cb_buf_puts(req, h);
        cb_buf_puts(req, "\r\n");
    }

    if (body && (body_len > 0 || strcmp(method, "POST") == 0)) {
        if (!header_present(opts, "Content-Type"))
            cb_buf_puts(req, "Content-Type: application/x-www-form-urlencoded\r\n");
        if (!header_present(opts, "Content-Length")) {
            snprintf(numbuf, sizeof(numbuf), "Content-Length: %zu\r\n", body_len);
            cb_buf_puts(req, numbuf);
        }
    }
    cb_buf_puts(req, "\r\n");
    if (body && body_len > 0) cb_buf_append(req, body, body_len);
    return cb_buf_len(req) > 0 ? CB_NET_OK : CB_NET_ERR_OOM;
}

/* ---------------- Response parsing ---------------- */

static CbNetError read_headers(NetConn *c, CbHttpResponse *resp, int *out_status, double deadline) {
    CbBuf line;
    cb_buf_init(&line);
    for (;;) {
        int rc = conn_read_line(c, &line, deadline);
        const char *s;
        int status;
        if (rc == 1) {
            cb_buf_drop(&line);
            return CB_NET_ERR_HTTP;
        }
        if (rc != 0) {
            cb_buf_drop(&line);
            return (CbNetError)rc;
        }
        s = cb_buf_cstr(&line);
        if (strncmp(s, "HTTP/", 5) != 0) {
            cb_buf_drop(&line);
            return CB_NET_ERR_HTTP;
        }
        {
            const char *sp = strchr(s, ' ');
            if (!sp) {
                cb_buf_drop(&line);
                return CB_NET_ERR_HTTP;
            }
            status = atoi(sp + 1);
            if (status < 100 || status > 999) {
                cb_buf_drop(&line);
                return CB_NET_ERR_HTTP;
            }
        }
        resp_clear_headers(resp);
        for (;;) {
            int rc2 = conn_read_line(c, &line, deadline);
            if (rc2 != 0) {
                cb_buf_drop(&line);
                return rc2 == 1 ? CB_NET_ERR_HTTP : (CbNetError)rc2;
            }
            if (cb_buf_len(&line) == 0) break;
            {
                const char *ls = cb_buf_cstr(&line);
                const char *colon = strchr(ls, ':');
                if (colon) {
                    const char *ns = ls;
                    size_t nlen = (size_t)(colon - ls);
                    const char *vs = colon + 1;
                    size_t vlen = cb_buf_len(&line) - (size_t)(vs - ls);
                    while (nlen > 0 && (ns[nlen - 1] == ' ' || ns[nlen - 1] == '\t')) nlen--;
                    while (vlen > 0 && (vs[0] == ' ' || vs[0] == '\t')) {
                        vs++;
                        vlen--;
                    }
                    while (vlen > 0 && (vs[vlen - 1] == ' ' || vs[vlen - 1] == '\t')) vlen--;
                    if (resp_add_header(resp, ns, nlen, vs, vlen) != 0) {
                        cb_buf_drop(&line);
                        return CB_NET_ERR_OOM;
                    }
                }
            }
        }
        if (status >= 100 && status < 200 && status != 101) {
            /* Informational response: discard its headers and read the next
             * status line. */
            continue;
        }
        *out_status = status;
        cb_buf_drop(&line);
        return CB_NET_OK;
    }
}

static CbNetError read_chunked_body(NetConn *c, CbBuf *body, double deadline) {
    CbBuf line;
    cb_buf_init(&line);
    for (;;) {
        int rc = conn_read_line(c, &line, deadline);
        char * CPLUS_NULLABLE endp = NULL;
        unsigned long long size;
        if (rc != 0) {
            cb_buf_drop(&line);
            return rc == 1 ? CB_NET_ERR_RECV : (CbNetError)rc;
        }
        size = strtoull(cb_buf_cstr(&line), &endp, 16);
        if (endp == cb_buf_cstr(&line)) {
            cb_buf_drop(&line);
            return CB_NET_ERR_HTTP;
        }
        if (size == 0) {
            /* Consume trailers until the empty line. */
            for (;;) {
                int rt = conn_read_line(c, &line, deadline);
                if (rt != 0) break;
                if (cb_buf_len(&line) == 0) break;
            }
            break;
        }
        if (size > (unsigned long long)0x7fffffff) {
            cb_buf_drop(&line);
            return CB_NET_ERR_HTTP;
        }
        {
            CbNetError rr = conn_read_append(c, body, (size_t)size, deadline);
            if (rr != CB_NET_OK) {
                cb_buf_drop(&line);
                return rr;
            }
        }
        /* trailing CRLF after the chunk payload */
        rc = conn_read_line(c, &line, deadline);
        if (rc != 0) {
            cb_buf_drop(&line);
            return rc == 1 ? CB_NET_OK : (CbNetError)rc;
        }
    }
    cb_buf_drop(&line);
    return CB_NET_OK;
}

static CbNetError read_response_body(NetConn *c, const CbHttpResponse *resp, int status, CbBuf *body,
                                     double deadline) {
    const char *te = resp_header(resp, "Transfer-Encoding");
    const char *cl = resp_header(resp, "Content-Length");
    cb_buf_clear(body);
    if (status == 204 || status == 304 || (status >= 100 && status < 200)) return CB_NET_OK;
    if (te && strcasestr(te, "chunked")) {
        return read_chunked_body(c, body, deadline);
    }
    if (cl && cl[0]) {
        long long want = strtoll(cl, NULL, 10);
        if (want < 0) return CB_NET_ERR_HTTP;
        if (want == 0) return CB_NET_OK;
        return conn_read_append(c, body, (size_t)want, deadline);
    }
    return conn_read_to_eof(c, body, deadline);
}

/* ---------------- Helpers: URL tidy and local files ---------------- */

static int net_starts_with_ci(const char *s, const char *prefix) {
    return strncasecmp(s, prefix, strlen(prefix)) == 0;
}

static int net_is_localhost_name(const char *host) {
    if (!host) return 0;
    return strcasecmp(host, "localhost") == 0 || strcmp(host, "127.0.0.1") == 0 ||
           strcmp(host, "::1") == 0 || strcasecmp(host, "localhost.localdomain") == 0;
}

/* Returns 1 when the URL is a local path / file:// URL (and stores the path). */
static int net_local_path(const char *url, CbBuf *path_out) {
    if (!url) return 0;
    if (net_starts_with_ci(url, "file://")) {
        const char *p = url + 7;
        cb_buf_clear(path_out);
        if (strncasecmp(p, "localhost/", 10) == 0) p += 9;
        cb_buf_puts(path_out, p);
        return 1;
    }
    if (strstr(url, "://")) return 0;
    if (url[0] == '/' || (url[0] == '.' && (url[1] == '/' || url[1] == '.')) || url[0] == '~') {
        cb_buf_clear(path_out);
        cb_buf_puts(path_out, url);
        return 1;
    }
    {
        struct stat st;
        if (stat(url, &st) == 0 && S_ISREG(st.st_mode)) {
            cb_buf_clear(path_out);
            cb_buf_puts(path_out, url);
            return 1;
        }
    }
    return 0;
}

/* Turn a bare host/path into an absolute URL (http:// for localhost). */
static int net_tidy_url(const char *input, CbBuf *out) {
    const char *s = input;
    size_t len;
    if (!input) return -1;
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
    len = strlen(s);
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' || s[len - 1] == '\r' || s[len - 1] == '\n'))
        len--;
    cb_buf_clear(out);
    if (len == 0) return -1;
    if (strstr(s, "://")) {
        cb_buf_append(out, s, len);
        return 0;
    }
    /* Check for a leading host[:port] to detect localhost. */
    {
        size_t host_end = 0;
        while (host_end < len && s[host_end] != '/' && s[host_end] != '?' && s[host_end] != '#') host_end++;
        if (host_end > 0 && s[0] == '[') {
            size_t close = host_end;
            size_t i;
            for (i = 0; i < host_end; i++) {
                if (s[i] == ']') {
                    close = i;
                    break;
                }
            }
            if (close < host_end) {
                char *host = net_strndup(s + 1, close - 1);
                int local = host && net_is_localhost_name(host);
                free(host);
                cb_buf_puts(out, local ? "http://" : "https://");
                cb_buf_append(out, s, len);
                return 0;
            }
        }
        {
            char *host = net_strndup(s, host_end);
            char *colon = host ? strchr(host, ':') : NULL;
            int local;
            if (colon) *colon = '\0';
            local = net_is_localhost_name(host);
            free(host);
            cb_buf_puts(out, local ? "http://" : "https://");
            cb_buf_append(out, s, len);
            return 0;
        }
    }
}

static const char *net_content_type_for_path(const char *path) {
    const char *dot = strrchr(path, '.');
    if (!dot) return "text/plain; charset=utf-8";
    if (strcasecmp(dot, ".html") == 0 || strcasecmp(dot, ".htm") == 0) return "text/html; charset=utf-8";
    if (strcasecmp(dot, ".xhtml") == 0) return "application/xhtml+xml";
    if (strcasecmp(dot, ".json") == 0) return "application/json";
    if (strcasecmp(dot, ".css") == 0) return "text/css; charset=utf-8";
    if (strcasecmp(dot, ".js") == 0) return "text/javascript; charset=utf-8";
    if (strcasecmp(dot, ".txt") == 0 || strcasecmp(dot, ".md") == 0) return "text/plain; charset=utf-8";
    if (strcasecmp(dot, ".png") == 0) return "image/png";
    if (strcasecmp(dot, ".jpg") == 0 || strcasecmp(dot, ".jpeg") == 0) return "image/jpeg";
    if (strcasecmp(dot, ".gif") == 0) return "image/gif";
    if (strcasecmp(dot, ".svg") == 0) return "image/svg+xml";
    if (strcasecmp(dot, ".csv") == 0) return "text/csv; charset=utf-8";
    return "text/plain; charset=utf-8";
}

static void net_set_err(char *err, size_t err_len, const char *msg) {
    if (err && err_len > 0) {
        snprintf(err, err_len, "%s", msg ? msg : "");
    }
}

CbNetError cb_net_read_file(const char *path, CbBuf *out) {
    FILE *f;
    unsigned char chunk[16384];
    size_t n;
    CbNetError rc = CB_NET_OK;
    if (!out) return CB_NET_ERR_OOM;
    cb_buf_clear(out);
    if (!path) return CB_NET_ERR_IO;
    f = fopen(path, "rb");
    if (!f) return CB_NET_ERR_IO;
    while ((n = fread(chunk, 1, sizeof(chunk), f)) > 0) {
        if (cb_buf_append(out, (const char *)chunk, n) != 0) {
            rc = CB_NET_ERR_OOM;
            break;
        }
    }
    if (rc == CB_NET_OK && ferror(f)) rc = CB_NET_ERR_IO;
    fclose(f);
    if (rc != CB_NET_OK) cb_buf_clear(out);
    return rc;
}

static CbNetError net_fetch_file(const char *path, const char *orig_url, CbHttpResponse *resp,
                                 char *err, size_t err_len) {
    CbBuf buf;
    CbNetError rc;
    cb_buf_init(&buf);
    rc = cb_net_read_file(path, &buf);
    if (rc != CB_NET_OK) {
        cb_buf_drop(&buf);
        net_set_err(err, err_len, "could not read local file");
        return rc;
    }
    resp->status = 200;
    resp->final_url = net_strdup(orig_url ? orig_url : path);
    resp->content_type = net_strdup(net_content_type_for_path(path));
    resp->body_len = cb_buf_len(&buf);
    resp->body = (unsigned char *)malloc(resp->body_len ? resp->body_len : 1);
    if (!resp->body || !resp->final_url || !resp->content_type) {
        cb_buf_drop(&buf);
        cb_http_response_drop(resp);
        return CB_NET_ERR_OOM;
    }
    if (resp->body_len > 0) memcpy(resp->body, cb_buf_cstr(&buf), resp->body_len);
    resp_add_header(resp, "Content-Type", 12, resp->content_type, strlen(resp->content_type));
    cb_buf_drop(&buf);
    return CB_NET_OK;
}

/* ---------------- cb_http_fetch ---------------- */

CbNetError cb_http_fetch(const char *url, const CbHttpOpts *opts, CbCookieJar *jar,
                         CbHttpResponse *resp, char *err, size_t err_len) {
    CbHttpOpts defaults;
    CbBuf cur_url;
    CbBuf file_path;
    CbBuf req;
    CbBuf raw_body;
    CbBuf decoded;
    NetConn conn;
    CbNetError rc = CB_NET_OK;
    const char *method;
    const char * CPLUS_NULLABLE body;
    size_t body_len;
    int redirects = 0;
    int max_redirects;
    int timeout_ms;
    double deadline;

    if (err && err_len > 0) err[0] = '\0';
    if (!resp) return CB_NET_ERR_OOM;
    memset(resp, 0, sizeof(*resp));
    if (!url || !url[0]) {
        net_set_err(err, err_len, "empty URL");
        return CB_NET_ERR_URL;
    }
    if (!opts) {
        cb_http_opts_init(&defaults);
        opts = &defaults;
    }
    timeout_ms = opts->timeout_ms > 0 ? opts->timeout_ms : 30000;
    deadline = net_now_ms() + (double)timeout_ms;
    max_redirects = opts->max_redirects > 0 ? opts->max_redirects : 20;
    method = (opts->method && opts->method[0]) ? opts->method : "GET";
    body = opts->body;
    body_len = opts->body_len;

    if (opts->proxy && opts->proxy[0]) {
        net_set_err(err, err_len, "proxy is not supported yet (Wave 2)");
        return CB_NET_ERR_UNSUPPORTED;
    }

    cb_buf_init(&cur_url);
    cb_buf_init(&file_path);
    cb_buf_init(&req);
    cb_buf_init(&raw_body);
    cb_buf_init(&decoded);
    conn_reset(&conn);

    if (net_local_path(url, &file_path)) {
        rc = net_fetch_file(cb_buf_cstr(&file_path), url, resp, err, err_len);
        cb_buf_drop(&cur_url);
        cb_buf_drop(&file_path);
        cb_buf_drop(&req);
        cb_buf_drop(&raw_body);
        cb_buf_drop(&decoded);
        return rc;
    }

    if (net_tidy_url(url, &cur_url) != 0) {
        net_set_err(err, err_len, "invalid URL");
        rc = CB_NET_ERR_URL;
        goto cleanup;
    }

    for (;;) {
        CbUrl u;
        int status = 0;
        rc = cb_url_parse(&u, cb_buf_cstr(&cur_url));
        if (rc != CB_NET_OK) {
            net_set_err(err, err_len, "invalid URL");
            goto cleanup;
        }
        rc = conn_open(&conn, &u, opts, deadline);
        if (rc != CB_NET_OK) {
            if (rc == CB_NET_ERR_DNS)
                net_set_err(err, err_len, "could not resolve host");
            else if (rc == CB_NET_ERR_TIMEOUT)
                net_set_err(err, err_len, "timeout");
            else if (rc == CB_NET_ERR_TLS)
                net_set_err(err, err_len, "TLS handshake failed");
            else
                net_set_err(err, err_len, "connect failed");
            cb_url_drop(&u);
            goto cleanup;
        }
        rc = build_request(&u, opts, method, body, body_len, jar, &req);
        if (rc != CB_NET_OK) {
            net_set_err(err, err_len, "out of memory");
            conn_close(&conn);
            cb_url_drop(&u);
            goto cleanup;
        }
        rc = conn_write_all(&conn, cb_buf_cstr(&req), cb_buf_len(&req), deadline);
        if (rc != CB_NET_OK) {
            net_set_err(err, err_len, rc == CB_NET_ERR_TIMEOUT ? "timeout" : "send failed");
            conn_close(&conn);
            cb_url_drop(&u);
            goto cleanup;
        }
        rc = read_headers(&conn, resp, &status, deadline);
        if (rc != CB_NET_OK) {
            net_set_err(err, err_len,
                        rc == CB_NET_ERR_TIMEOUT ? "timeout" : "invalid HTTP response");
            conn_close(&conn);
            cb_url_drop(&u);
            goto cleanup;
        }
        resp->status = status;
        /* Store Set-Cookie headers along the redirect chain. */
        if (jar) {
            uint32_t hi;
            for (hi = 0; hi < resp->header_count; hi++) {
                if (strcasecmp(resp->headers[hi].name, "Set-Cookie") == 0)
                    cb_cookie_jar_add_set_cookie(jar, &u, resp->headers[hi].value);
            }
        }
        {
            const char *ct = resp_header(resp, "Content-Type");
            if (ct) {
                free(resp->content_type);
                resp->content_type = net_strdup(ct);
            }
        }
        /* Redirect? */
        if (opts->follow_redirects && status >= 300 && status < 400 &&
            (status == 301 || status == 302 || status == 303 || status == 307 || status == 308)) {
            const char *loc = resp_header(resp, "Location");
            if (loc && loc[0]) {
                CbBuf next_url;
                cb_buf_init(&next_url);
                if (redirects >= max_redirects) {
                    cb_buf_drop(&next_url);
                    net_set_err(err, err_len, "too many redirects");
                    conn_close(&conn);
                    cb_url_drop(&u);
                    rc = CB_NET_ERR_TOO_MANY_REDIRECTS;
                    goto cleanup;
                }
                rc = cb_url_resolve(&u, loc, &next_url);
                if (rc != CB_NET_OK || cb_buf_len(&next_url) == 0) {
                    cb_buf_drop(&next_url);
                    net_set_err(err, err_len, "invalid redirect location");
                    conn_close(&conn);
                    cb_url_drop(&u);
                    rc = CB_NET_ERR_URL;
                    goto cleanup;
                }
                if (status == 303 || ((status == 301 || status == 302) && strcmp(method, "POST") == 0)) {
                    method = "GET";
                    body = NULL;
                    body_len = 0;
                }
                cb_buf_clear(&cur_url);
                cb_buf_append(&cur_url, cb_buf_cstr(&next_url), cb_buf_len(&next_url));
                cb_buf_drop(&next_url);
                redirects++;
                conn_close(&conn);
                cb_url_drop(&u);
                continue;
            }
        }

        /* Final response: read body. */
        rc = read_response_body(&conn, resp, status, &raw_body, deadline);
        if (rc != CB_NET_OK) {
            net_set_err(err, err_len,
                        rc == CB_NET_ERR_TIMEOUT ? "timeout"
                                                 : (rc == CB_NET_ERR_RECV ? "connection closed early"
                                                                          : "HTTP body read failed"));
            conn_close(&conn);
            cb_url_drop(&u);
            goto cleanup;
        }
        conn_close(&conn);

        {
            const char *ce = resp_header(resp, "Content-Encoding");
            if (ce && ce[0]) {
                rc = cb_net_decode_body(ce, (const unsigned char *)cb_buf_cstr(&raw_body),
                                        cb_buf_len(&raw_body), &decoded);
                if (rc != CB_NET_OK) {
                    net_set_err(err, err_len,
                                rc == CB_NET_ERR_UNSUPPORTED ? "unsupported content encoding"
                                                             : "content decoding failed");
                    cb_url_drop(&u);
                    goto cleanup;
                }
                resp->body_len = cb_buf_len(&decoded);
                resp->body = (unsigned char *)malloc(resp->body_len ? resp->body_len : 1);
                if (!resp->body) {
                    rc = CB_NET_ERR_OOM;
                    cb_url_drop(&u);
                    goto cleanup;
                }
                if (resp->body_len > 0) memcpy(resp->body, cb_buf_cstr(&decoded), resp->body_len);
            } else {
                resp->body_len = cb_buf_len(&raw_body);
                resp->body = (unsigned char *)malloc(resp->body_len ? resp->body_len : 1);
                if (!resp->body) {
                    rc = CB_NET_ERR_OOM;
                    cb_url_drop(&u);
                    goto cleanup;
                }
                if (resp->body_len > 0) memcpy(resp->body, cb_buf_cstr(&raw_body), resp->body_len);
            }
        }
        resp->final_url = net_strdup(cb_buf_cstr(&cur_url));
        if (!resp->final_url) {
            rc = CB_NET_ERR_OOM;
            cb_url_drop(&u);
            goto cleanup;
        }
        cb_url_drop(&u);
        rc = CB_NET_OK;
        goto cleanup;
    }

cleanup:
    conn_close(&conn);
    cb_buf_drop(&cur_url);
    cb_buf_drop(&file_path);
    cb_buf_drop(&req);
    cb_buf_drop(&raw_body);
    cb_buf_drop(&decoded);
    if (rc != CB_NET_OK) {
        cb_http_response_drop(resp);
    }
    return rc;
}
