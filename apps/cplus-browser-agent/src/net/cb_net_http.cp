/* cb_net_http.cp — HTTP/1.1 client over POSIX sockets + OpenSSL.
 *
 * Wave 1, stream W1-9 (net + cli). Implements cb_http_fetch,
 * cb_http_response_drop, cb_http_opts_init and cb_net_read_file from
 * cb_net.hp: GET/POST, TLS verification, redirects (301/302/303/307/308),
 * chunked transfer, Content-Length, gzip/deflate/br decoding, cookies,
 * custom headers, User-Agent, Accept-Language, --insecure and --timeout.
 *
 * The connection state lives in the NetConn class (cb_net_conn.hp); the
 * response and URL classes live in cb_net.hp. The functions here are the
 * pure helpers, request builder and public compatibility wrappers.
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
#include "cb_net_internal.hp"
#include "cb_net_conn.hp"

double net_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1000000.0;
}

char * CPLUS_NULLABLE net_strndup(const char *s, size_t n) {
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
    if (!resp) return;
    resp->drop();
}

const char * CPLUS_NULLABLE cb_http_response_header(const CbHttpResponse *resp, const char *name) {
    CbHttpResponse *m = (CbHttpResponse *)resp;
    if (!m) return NULL;
    return m->header(name);
}

/* ---------------- Connection helpers ---------------- */

int fd_wait(int fd, int want_write, double deadline) {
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

int net_is_ip_literal(const char *host) {
    unsigned char buf[16];
    if (!host) return 0;
    if (inet_pton(AF_INET, host, buf) == 1) return 1;
    if (inet_pton(AF_INET6, host, buf) == 1) return 1;
    return 0;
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

    req->clear();
    req->puts(method);
    req->putc(' ');
    req->puts((u->path && u->path[0]) ? u->path : "/");
    if (u->query && u->query[0]) {
        req->putc('?');
        req->puts(u->query);
    }
    req->puts(" HTTP/1.1\r\n");

    if (!header_present(opts, "Host")) {
        req->puts("Host: ");
        if (strchr(u->host, ':')) {
            req->putc('[');
            req->puts(u->host);
            req->putc(']');
        } else {
            req->puts(u->host);
        }
        if (!url_default_port(u)) {
            snprintf(numbuf, sizeof(numbuf), ":%u", (unsigned)u->port);
            req->puts(numbuf);
        }
        req->puts("\r\n");
    }
    if (!header_present(opts, "User-Agent")) {
        req->puts("User-Agent: ");
        req->puts((opts->user_agent && opts->user_agent[0]) ? opts->user_agent
                                                                   : (CB_NAME "/" CB_VERSION));
        req->puts("\r\n");
    }
    if (!header_present(opts, "Accept")) req->puts("Accept: */*\r\n");
    if (!header_present(opts, "Accept-Encoding"))
        req->puts("Accept-Encoding: gzip, deflate, br\r\n");
    if (opts->accept_language && opts->accept_language[0] && !header_present(opts, "Accept-Language")) {
        req->puts("Accept-Language: ");
        req->puts(opts->accept_language);
        req->puts("\r\n");
    }
    if (!header_present(opts, "Connection")) req->puts("Connection: close\r\n");

    if (!header_present(opts, "Cookie") && jar) {
        cookie.init();
        if (cb_cookie_jar_header(jar, u, &cookie) > 0) {
            req->puts("Cookie: ");
            req->puts(cookie.cstr());
            req->puts("\r\n");
        }
    }

    for (i = 0; i < opts->header_count; i++) {
        const char *h = opts->headers[i];
        if (!h) continue;
        req->puts(h);
        req->puts("\r\n");
    }

    if (body && (body_len > 0 || strcmp(method, "POST") == 0)) {
        if (!header_present(opts, "Content-Type"))
            req->puts("Content-Type: application/x-www-form-urlencoded\r\n");
        if (!header_present(opts, "Content-Length")) {
            snprintf(numbuf, sizeof(numbuf), "Content-Length: %zu\r\n", body_len);
            req->puts(numbuf);
        }
    }
    req->puts("\r\n");
    if (body && body_len > 0) req->append(body, body_len);
    return req->length() > 0 ? CB_NET_OK : CB_NET_ERR_OOM;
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
        path_out->clear();
        if (strncasecmp(p, "localhost/", 10) == 0) p += 9;
        path_out->puts(p);
        return 1;
    }
    if (strstr(url, "://")) return 0;
    if (url[0] == '/' || (url[0] == '.' && (url[1] == '/' || url[1] == '.')) || url[0] == '~') {
        path_out->clear();
        path_out->puts(url);
        return 1;
    }
    {
        struct stat st;
        if (stat(url, &st) == 0 && S_ISREG(st.st_mode)) {
            path_out->clear();
            path_out->puts(url);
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
    out->clear();
    if (len == 0) return -1;
    if (strstr(s, "://")) {
        out->append(s, len);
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
                out->puts(local ? "http://" : "https://");
                out->append(s, len);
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
            out->puts(local ? "http://" : "https://");
            out->append(s, len);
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
    out->clear();
    if (!path) return CB_NET_ERR_IO;
    f = fopen(path, "rb");
    if (!f) return CB_NET_ERR_IO;
    while ((n = fread(chunk, 1, sizeof(chunk), f)) > 0) {
        if (out->append((const char *)chunk, n) != 0) {
            rc = CB_NET_ERR_OOM;
            break;
        }
    }
    if (rc == CB_NET_OK && ferror(f)) rc = CB_NET_ERR_IO;
    fclose(f);
    if (rc != CB_NET_OK) out->clear();
    return rc;
}

static CbNetError net_fetch_file(const char *path, const char *orig_url, CbHttpResponse *resp,
                                 char *err, size_t err_len) {
    CbBuf buf;
    CbNetError rc;
    buf.init();
    rc = cb_net_read_file(path, &buf);
    if (rc != CB_NET_OK) {
        net_set_err(err, err_len, "could not read local file");
        return rc;
    }
    resp->status = 200;
    resp->final_url = net_strdup(orig_url ? orig_url : path);
    resp->content_type = net_strdup(net_content_type_for_path(path));
    resp->body_len = buf.length();
    resp->body = (unsigned char *)malloc(resp->body_len ? resp->body_len : 1);
    if (!resp->body || !resp->final_url || !resp->content_type) {
        cb_http_response_drop(resp);
        return CB_NET_ERR_OOM;
    }
    if (resp->body_len > 0) memcpy(resp->body, buf.cstr(), resp->body_len);
    resp->add_header("Content-Type", 12, resp->content_type, strlen(resp->content_type));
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
    CbNetError rc = CB_NET_OK;
    const char *method;
    const char * CPLUS_NULLABLE body;
    size_t body_len;
    int redirects = 0;
    int max_redirects;
    int timeout_ms;
    double deadline;
    NetConn conn;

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

    cur_url.init();
    file_path.init();
    req.init();
    raw_body.init();
    decoded.init();
    conn.reset();

    if (net_local_path(url, &file_path)) {
        rc = net_fetch_file(file_path.cstr(), url, resp, err, err_len);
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
        rc = cb_url_parse(&u, cur_url.cstr());
        if (rc != CB_NET_OK) {
            net_set_err(err, err_len, "invalid URL");
            goto cleanup;
        }
        rc = conn.open(&u, opts, deadline);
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
            conn.close_conn();
            cb_url_drop(&u);
            goto cleanup;
        }
        rc = conn.write_all(req.cstr(), req.length(), deadline);
        if (rc != CB_NET_OK) {
            net_set_err(err, err_len, rc == CB_NET_ERR_TIMEOUT ? "timeout" : "send failed");
            conn.close_conn();
            cb_url_drop(&u);
            goto cleanup;
        }
        rc = conn.read_headers(resp, &status, deadline);
        if (rc != CB_NET_OK) {
            net_set_err(err, err_len,
                        rc == CB_NET_ERR_TIMEOUT ? "timeout" : "invalid HTTP response");
            conn.close_conn();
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
            const char *ct = resp->header("Content-Type");
            if (ct) {
                cb_free_mem(resp->content_type);
                resp->content_type = net_strdup(ct);
            }
        }
        /* Redirect? */
        if (opts->follow_redirects && status >= 300 && status < 400 &&
            (status == 301 || status == 302 || status == 303 || status == 307 || status == 308)) {
            const char *loc = resp->header("Location");
            if (loc && loc[0]) {
                CbBuf next_url;
                next_url.init();
                if (redirects >= max_redirects) {
                    net_set_err(err, err_len, "too many redirects");
                    conn.close_conn();
                    cb_url_drop(&u);
                    rc = CB_NET_ERR_TOO_MANY_REDIRECTS;
                    goto cleanup;
                }
                rc = cb_url_resolve(&u, loc, &next_url);
                if (rc != CB_NET_OK || next_url.length() == 0) {
                    net_set_err(err, err_len, "invalid redirect location");
                    conn.close_conn();
                    cb_url_drop(&u);
                    rc = CB_NET_ERR_URL;
                    goto cleanup;
                }
                if (status == 303 || ((status == 301 || status == 302) && strcmp(method, "POST") == 0)) {
                    method = "GET";
                    body = NULL;
                    body_len = 0;
                }
                cur_url.clear();
                cur_url.append(next_url.cstr(), next_url.length());
                redirects++;
                conn.close_conn();
                cb_url_drop(&u);
                continue;
            }
        }

        /* Final response: read body. */
        rc = conn.read_body(resp, status, &raw_body, deadline);
        if (rc != CB_NET_OK) {
            net_set_err(err, err_len,
                        rc == CB_NET_ERR_TIMEOUT ? "timeout"
                                                 : (rc == CB_NET_ERR_RECV ? "connection closed early"
                                                                          : "HTTP body read failed"));
            conn.close_conn();
            cb_url_drop(&u);
            goto cleanup;
        }
        conn.close_conn();

        {
            const char *ce = resp->header("Content-Encoding");
            if (ce && ce[0]) {
                rc = cb_net_decode_body(ce, (const unsigned char *)raw_body.cstr(),
                                        raw_body.length(), &decoded);
                if (rc != CB_NET_OK) {
                    net_set_err(err, err_len,
                                rc == CB_NET_ERR_UNSUPPORTED ? "unsupported content encoding"
                                                             : "content decoding failed");
                    cb_url_drop(&u);
                    goto cleanup;
                }
                resp->body_len = decoded.length();
                resp->body = (unsigned char *)malloc(resp->body_len ? resp->body_len : 1);
                if (!resp->body) {
                    rc = CB_NET_ERR_OOM;
                    cb_url_drop(&u);
                    goto cleanup;
                }
                if (resp->body_len > 0) memcpy(resp->body, decoded.cstr(), resp->body_len);
            } else {
                resp->body_len = raw_body.length();
                resp->body = (unsigned char *)malloc(resp->body_len ? resp->body_len : 1);
                if (!resp->body) {
                    rc = CB_NET_ERR_OOM;
                    cb_url_drop(&u);
                    goto cleanup;
                }
                if (resp->body_len > 0) memcpy(resp->body, raw_body.cstr(), resp->body_len);
            }
        }
        resp->final_url = net_strdup(cur_url.cstr());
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
    conn.close_conn();
    if (rc != CB_NET_OK) {
        cb_http_response_drop(resp);
    }
    return rc;
}
