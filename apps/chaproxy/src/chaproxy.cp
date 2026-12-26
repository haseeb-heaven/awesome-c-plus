/*
 * chaproxy — an HTTP + TCP load balancer written in Modern C+.
 *
 *   chaproxy --config chaproxy.conf [--verbose|--quiet]
 *   chaproxy --config chaproxy.conf --check
 *   chaproxy --selftest
 *   chaproxy --version
 *
 * HTTP mode terminates HTTP/1.x from clients, buffers each request (which
 * makes retries safe and lets chunked request bodies become a Content-Length),
 * selects an upstream with smooth weighted round-robin or least-connections,
 * forwards forwarding headers, rewrites hop-by-hop headers, streams the
 * response back with keep-alive on the client side and fails over to another
 * upstream when an attempt fails before any response bytes arrived.
 *
 * TCP mode is a non-blocking bidirectional byte relay with the same upstream
 * pools, retries, timeouts and health checks.
 *
 * Everything runs on one thread and one poll() loop.  Active health checks
 * are non-blocking probes driven by the same loop.
 */
#include <cplus/cplus.h>

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include "util.hp"
#include "config.hp"
#include "http.hp"
#include "balance.hp"
#include "stats.hp"

#define OUT_HIGH_WATER (256u * 1024u)
#define IN_HIGH_WATER (1024u * 1024u)
#define READ_CHUNK 16384

enum {
    CS_FREE = 0,
    CS_HTTP_READ,
    CS_HTTP_CONNECT,
    CS_HTTP_SEND,
    CS_HTTP_RESP,
    CS_HTTP_STREAM,
    CS_TCP_CONNECT,
    CS_TCP_RELAY,
    CS_ADMIN_READ,
    CS_DRAIN_CLOSE
};

typedef struct Conn {
    int state;
    int fd;
    int upstream_fd;
    int is_admin;
    int slot;
    long long deadline_ms;
    long long last_activity_ms;
    char peer[64];

    Buf in;
    Buf out;
    size_t out_sent;

    int req_parsed;
    HttpReq req;
    int body_chunked;
    ChunkDec body_dec;
    Buf body;
    long long body_expected;
    int body_done;
    int req_keepalive;
    int req_sent_100;
    unsigned long long req_start_us;

    int pool_idx;
    int server_idx;
    int attempt_no;
    unsigned char attempted[MAX_SERVERS];
    int active_counted;
    unsigned long long attempt_start_us;

    Buf ureq;
    size_t ureq_sent;

    Buf up_buf;
    int resp_parsed;
    HttpResp resp;
    int resp_framing;
    long long resp_remaining;
    ChunkDec resp_dec;
    int resp_complete;
    int resp_framing_error;
    int resp_keepalive;
    int resp_upstream_close;
    int resp_extra;
    int attempt_reused;

    Buf c2u;
    size_t c2u_sent;
    Buf u2c;
    size_t u2c_sent;
    int client_eof;
    int upstream_eof;
    int shut_wr_sent;
    int shut_rd_sent;
    int tcp_aborted;
    int tcp_counted_ok;
} Conn;

typedef struct Probe {
    int server_idx;
    int fd;
    int phase; /* 0 idle, 1 connecting, 2 sending, 3 reading */
    long long deadline_ms;
    Buf out;
    size_t sent;
    Buf in;
} Probe;

typedef struct Proxy {
    Config cfg;
    GlobalStats stats;
    long long start_ms;
    int listen_fd;
    int stats_fd;
    Conn *conns;
    int max_conns;
    Probe probes[MAX_SERVERS];
} Proxy;

static volatile sig_atomic_t g_stop = 0;

static void on_signal(int sig) {
    (void)sig;
    g_stop = 1;
}

static void http_on_client_data(Proxy *p, Conn *c);
static void admin_process(Proxy *p, Conn *c);

/* ------------------------------------------------------------------ */
/* accounting helpers                                                  */
/* ------------------------------------------------------------------ */

static void stats_add_status(Proxy *p, int status) {
    int cls = status / 100;
    if (cls == 2)
        p->stats.status_2xx++;
    else if (cls == 3)
        p->stats.status_3xx++;
    else if (cls == 4)
        p->stats.status_4xx++;
    else if (cls == 5)
        p->stats.status_5xx++;
}

static int method_is_idempotent(const char *m) {
    return strcmp(m, "GET") == 0 || strcmp(m, "HEAD") == 0 || strcmp(m, "OPTIONS") == 0 ||
           strcmp(m, "PUT") == 0 || strcmp(m, "DELETE") == 0 || strcmp(m, "TRACE") == 0;
}

static int http_retry_allowed(Proxy *p, Conn *c) {
    return p->cfg.retry_all_methods || method_is_idempotent(c->req.method);
}

static void conn_close_upstream(Conn *c) {
    if (c->upstream_fd >= 0) {
        close(c->upstream_fd);
        c->upstream_fd = -1;
    }
}

static void http_reset_request(Conn *c) {
    http_req_reset(&c->req);
    http_resp_reset(&c->resp);
    buf_reset(&c->body);
    buf_reset(&c->ureq);
    buf_reset(&c->up_buf);
    c->req_parsed = 0;
    c->body_chunked = 0;
    chunk_dec_init(&c->body_dec);
    c->body_expected = -1;
    c->body_done = 0;
    c->req_keepalive = 0;
    c->req_sent_100 = 0;
    c->pool_idx = -1;
    c->server_idx = -1;
    c->attempt_no = 0;
    memset(c->attempted, 0, sizeof(c->attempted));
    c->active_counted = 0;
    c->ureq_sent = 0;
    c->resp_parsed = 0;
    c->resp_framing = RF_NONE;
    c->resp_remaining = 0;
    chunk_dec_init(&c->resp_dec);
    c->resp_complete = 0;
    c->resp_framing_error = 0;
    c->resp_keepalive = 0;
    c->resp_upstream_close = 0;
    c->resp_extra = 0;
    c->attempt_reused = 0;
}

/* Release the in-flight upstream attempt.  `failed` records a server failure. */
static void http_release_attempt(Proxy *p, Conn *c, int failed) {
    if (c->active_counted && c->pool_idx >= 0 && c->server_idx >= 0) {
        Server *s = &p->cfg.servers[c->server_idx];
        Pool *pool = &p->cfg.pools[c->pool_idx];
        if (s->st.active > 0)
            s->st.active--;
        if (pool->inflight > 0)
            pool->inflight--;
        if (failed)
            s->st.failures++;
        c->active_counted = 0;
    }
    conn_close_upstream(c);
}

/* ---- upstream keep-alive idle pool (one small stack per server) ---- */

static int server_take_idle(Proxy *p, Server *s, long long now) {
    while (s->idle_count > 0) {
        int idx = s->idle_count - 1;
        int fd = s->idle_fds[idx];
        long long since = s->idle_since[idx];
        s->idle_count--;
        if (fd < 0)
            continue;
        if (now - since > p->cfg.idle_timeout_ms || now - since > 60000) {
            close(fd);
            continue;
        }
        {
            struct pollfd pf;
            pf.fd = fd;
            pf.events = POLLIN;
            pf.revents = 0;
            if (poll(&pf, 1, 0) > 0) {
                /* readable means EOF/error or unexpected data: do not reuse */
                close(fd);
                continue;
            }
        }
        return fd;
    }
    return -1;
}

static void server_put_idle(Proxy *p, Server *s, int fd, long long now) {
    if (!p->cfg.upstream_keepalive || fd < 0) {
        if (fd >= 0)
            close(fd);
        return;
    }
    if (s->idle_count >= UPSTREAM_IDLE_MAX) {
        close(s->idle_fds[0]);
        memmove(&s->idle_fds[0], &s->idle_fds[1], sizeof(int) * (size_t)(s->idle_count - 1));
        memmove(&s->idle_since[0], &s->idle_since[1],
                sizeof(long long) * (size_t)(s->idle_count - 1));
        s->idle_count--;
    }
    s->idle_fds[s->idle_count] = fd;
    s->idle_since[s->idle_count] = now;
    s->idle_count++;
}

static void server_close_idle(Server *s) {
    int i;
    for (i = 0; i < s->idle_count; i++)
        if (s->idle_fds[i] >= 0)
            close(s->idle_fds[i]);
    s->idle_count = 0;
}

static void conn_close(Proxy *p, Conn *c) {
    if (c->state == CS_FREE)
        return;
    if (c->active_counted) {
        /* unexpected close: release accounting without flagging a server error */
        http_release_attempt(p, c, 0);
    }
    conn_close_upstream(c);
    if (c->fd >= 0) {
        close(c->fd);
        c->fd = -1;
    }
    http_reset_request(c);
    buf_reset(&c->in);
    buf_reset(&c->out);
    c->out_sent = 0;
    buf_reset(&c->c2u);
    c->c2u_sent = 0;
    buf_reset(&c->u2c);
    c->u2c_sent = 0;
    c->client_eof = 0;
    c->upstream_eof = 0;
    c->shut_wr_sent = 0;
    c->shut_rd_sent = 0;
    c->tcp_aborted = 0;
    c->tcp_counted_ok = 0;
    if (p->stats.active_connections > 0)
        p->stats.active_connections--;
    c->is_admin = 0;
    c->state = CS_FREE;
}

/* ------------------------------------------------------------------ */
/* response helpers                                                    */
/* ------------------------------------------------------------------ */

static void conn_queue_response(Proxy *p, Conn *c, int status, const char *content_type,
                                const char *body, size_t body_len, int keepalive) {
    buf_printf(&c->out, "HTTP/1.1 %d %s\r\n", status, http_reason(status));
    buf_printf(&c->out, "Content-Type: %s\r\n", content_type);
    buf_printf(&c->out, "Content-Length: %zu\r\n", body_len);
    buf_printf(&c->out, "X-Chaproxy-Version: %s\r\n", CHAPROXY_VERSION);
    buf_printf(&c->out, "Connection: %s\r\n", keepalive ? "keep-alive" : "close");
    buf_append_str(&c->out, "\r\n");
    if (body_len > 0 && body)
        buf_append(&c->out, body, body_len);
    stats_add_status(p, status);
    if (keepalive)
        c->deadline_ms = cp_now_ms() + p->cfg.idle_timeout_ms;
}

/* Send a proxy-generated error/status response and close the connection. */
static void http_send_error(Proxy *p, Conn *c, int status, const char *msg,
                            int count_upstream_error) {
    char body[600];
    int n;
    n = snprintf(body, sizeof(body), "%d %s%s%s\n", status, http_reason(status),
                 msg && msg[0] ? ": " : "", msg ? msg : "");
    if (n < 0)
        n = 0;
    if (status >= 400 && status < 500)
        p->stats.client_errors++;
    if (status >= 500) {
        p->stats.failed++;
        if (count_upstream_error)
            p->stats.upstream_errors++;
    }
    conn_queue_response(p, c, status, "text/plain; charset=utf-8", body, (size_t)n, 0);
    c->state = CS_DRAIN_CLOSE;
    c->deadline_ms = cp_now_ms() + p->cfg.idle_timeout_ms;
}

/* ------------------------------------------------------------------ */
/* HTTP upstream attempts                                              */
/* ------------------------------------------------------------------ */

static int http_try_send_upstream(Proxy *p, Conn *c);

static int http_start_attempt(Proxy *p, Conn *c) {
    Config *cfg = &p->cfg;
    int sidx;
    Server *s;
    Pool *pool;
    int fd;
    int rc;

    sidx = balance_select(cfg, c->pool_idx, c->attempted);
    if (sidx < 0)
        return 0;
    c->attempted[sidx] = 1;
    c->attempt_no++;
    c->server_idx = sidx;
    s = &cfg->servers[sidx];
    pool = &cfg->pools[c->pool_idx];
    s->st.requests++;
    if (c->attempt_no > 1) {
        s->st.retries++;
        pool->retries++;
        p->stats.retries++;
    }
    s->st.active++;
    pool->inflight++;
    c->active_counted = 1;
    c->attempt_start_us = cp_now_us();

    c->attempt_reused = 0;
    buf_reset(&c->ureq);
    c->ureq_sent = 0;
    if (http_build_upstream_request(&c->ureq, &c->req, &c->body, c->peer,
                                    cfg->preserve_host, s->label,
                                    cfg->upstream_keepalive) != 0)
        return -1;
    buf_reset(&c->up_buf);
    http_resp_reset(&c->resp);
    c->resp_parsed = 0;
    c->resp_framing = RF_NONE;
    c->resp_remaining = 0;
    c->resp_complete = 0;
    c->resp_framing_error = 0;
    chunk_dec_init(&c->resp_dec);

    {
        long long now = cp_now_ms();
        int idle_fd = server_take_idle(p, s, now);
        if (idle_fd >= 0) {
            int r;
            c->upstream_fd = idle_fd;
            c->attempt_reused = 1;
            c->state = CS_HTTP_SEND;
            c->deadline_ms = now + cfg->response_timeout_ms;
            r = http_try_send_upstream(p, c);
            if (r == 1) {
                c->state = CS_HTTP_RESP;
            } else if (r < 0) {
                return -1;
            }
            LOG_DEBUG("request %s %s -> %s (attempt %d, reused connection)", c->req.method,
                      c->req.target, s->label, c->attempt_no);
            return 1;
        }
    }

    fd = socket(s->addr.ss_family, SOCK_STREAM, 0);
    if (fd < 0)
        return -1;
    cp_set_nonblock(fd);
    cp_suppress_sigpipe(fd);
    rc = connect(fd, (struct sockaddr *)&s->addr, s->addr_len);
    if (rc != 0 && errno != EINPROGRESS) {
        close(fd);
        return -1;
    }
    c->upstream_fd = fd;
    c->state = CS_HTTP_CONNECT;
    c->deadline_ms = cp_now_ms() + cfg->connect_timeout_ms;
    LOG_DEBUG("request %s %s -> %s (attempt %d)", c->req.method, c->req.target, s->label,
              c->attempt_no);
    return 1;
}

/* Start an attempt, transparently moving past immediate connect errors while
 * the retry budget allows.  Returns 1 when an attempt is in flight. */
static int http_begin_request(Proxy *p, Conn *c) {
    for (;;) {
        int r = http_start_attempt(p, c);
        if (r == 1)
            return 1;
        if (r == 0)
            return 0;
        /* r == -1: a server was selected but the connect failed synchronously */
        LOG_DEBUG("connect to %s failed immediately",
                  c->server_idx >= 0 ? p->cfg.servers[c->server_idx].label : "?");
        http_release_attempt(p, c, 1);
        if (c->attempt_no > p->cfg.retries)
            return 0;
    }
}

static void http_fail_attempt(Proxy *p, Conn *c, int status, const char *msg,
                              int allow_retry) {
    Config *cfg = &p->cfg;
    int pool_idx = c->pool_idx;
    int prev_server = c->server_idx;
    int was_reused = c->attempt_reused;
    LOG_DEBUG("attempt %d to %s failed: %s", c->attempt_no,
              prev_server >= 0 ? cfg->servers[prev_server].label : "?", msg);
    http_release_attempt(p, c, 1);
    c->attempt_reused = 0;
    if (was_reused && c->attempt_no >= 1) {
        /* the upstream had closed a pooled connection: retry once on a fresh
         * socket without spending the request's retry budget */
        c->attempt_no--;
        if (prev_server >= 0)
            c->attempted[prev_server] = 0;
        allow_retry = 1;
    }
    if (allow_retry && c->attempt_no <= cfg->retries) {
        if (http_begin_request(p, c) == 1)
            return;
    }
    if (pool_idx >= 0)
        cfg->pools[pool_idx].failed++;
    http_send_error(p, c, status, msg, 1);
}

static void http_upstream_connected(Proxy *p, Conn *c);

/* Try to write the buffered upstream request.  Returns 1 when complete. */
static int http_try_send_upstream(Proxy *p, Conn *c) {
    while (c->ureq_sent < c->ureq.len) {
        ssize_t n = send(c->upstream_fd, c->ureq.data + c->ureq_sent,
                         c->ureq.len - c->ureq_sent, cp_send_flags());
        if (n > 0) {
            c->ureq_sent += (size_t)n;
            p->stats.bytes_upstream_out += (unsigned long long)n;
            if (c->server_idx >= 0) {
                Server *s = &p->cfg.servers[c->server_idx];
                s->st.bytes_in += (unsigned long long)n;
                p->cfg.pools[c->pool_idx].bytes_in += (unsigned long long)n;
            }
        } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            return 0;
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else {
            return -1;
        }
    }
    return 1;
}

static void http_upstream_connected(Proxy *p, Conn *c) {
    int r;
    c->state = CS_HTTP_SEND;
    c->deadline_ms = cp_now_ms() + p->cfg.response_timeout_ms;
    r = http_try_send_upstream(p, c);
    if (r == 1) {
        c->state = CS_HTTP_RESP;
        c->deadline_ms = cp_now_ms() + p->cfg.response_timeout_ms;
    } else if (r < 0) {
        http_fail_attempt(p, c, 502, "upstream write failed", http_retry_allowed(p, c));
    }
}

static void http_process_body_bytes(Proxy *p, Conn *c, const char *data, size_t len) {
    (void)p;
    if (len == 0)
        return;
    if (c->resp_framing == RF_LENGTH) {
        size_t take = len;
        if ((long long)take > c->resp_remaining)
            take = (size_t)c->resp_remaining;
        buf_append(&c->out, data, take);
        c->resp_remaining -= (long long)take;
        if (take < len)
            c->resp_extra = 1;
        if (c->resp_remaining <= 0)
            c->resp_complete = 1;
    } else if (c->resp_framing == RF_CHUNKED) {
        size_t used = 0;
        int st = 0;
        int r;
        buf_append(&c->out, data, len);
        r = chunk_decode(&c->resp_dec, data, len, &used, nullptr, -1, &st);
        if (r == 1) {
            c->resp_complete = 1;
            if (used < len)
                c->resp_extra = 1;
        } else if (r < 0) {
            c->resp_framing_error = 1;
        }
    } else if (c->resp_framing == RF_CLOSE) {
        buf_append(&c->out, data, len);
    }
}

static void http_abort_stream(Proxy *p, Conn *c) {
    if (c->pool_idx >= 0)
        p->cfg.pools[c->pool_idx].failed++;
    p->stats.failed++;
    p->stats.upstream_errors++;
    http_release_attempt(p, c, 1);
    if (c->out.len > c->out_sent) {
        /* deliver the bytes already forwarded for this response, then close:
         * the client sees the response end early and knows it is truncated */
        http_reset_request(c);
        c->state = CS_DRAIN_CLOSE;
        c->deadline_ms = cp_now_ms() + p->cfg.idle_timeout_ms;
    } else {
        conn_close(p, c);
    }
}

static void http_complete(Proxy *p, Conn *c) {
    int keep;
    int pool_idx = c->pool_idx;
    int server_idx = c->server_idx;
    int reuse = 0;
    if (p->cfg.upstream_keepalive && c->upstream_fd >= 0 && c->resp_parsed &&
        !c->resp_upstream_close && c->resp_framing != RF_CLOSE && !c->resp_framing_error &&
        !c->resp_extra)
        reuse = 1;
    if (reuse && server_idx >= 0) {
        int fd = c->upstream_fd;
        c->upstream_fd = -1;
        http_release_attempt(p, c, 0);
        server_put_idle(p, &p->cfg.servers[server_idx], fd, cp_now_ms());
    } else {
        http_release_attempt(p, c, 0);
    }
    if (pool_idx >= 0) {
        p->cfg.pools[pool_idx].succeeded++;
    }
    p->stats.succeeded++;
    keep = c->resp_keepalive && c->req_keepalive && p->cfg.keepalive;
    buf_reset(&c->up_buf);
    http_reset_request(c);
    if (keep) {
        c->state = CS_HTTP_READ;
        c->deadline_ms = cp_now_ms() + p->cfg.idle_timeout_ms;
        if (c->in.len > 0)
            http_on_client_data(p, c);
    } else {
        c->state = CS_DRAIN_CLOSE;
        c->deadline_ms = cp_now_ms() + p->cfg.idle_timeout_ms;
    }
}

static void http_process_response_head(Proxy *p, Conn *c) {
    ssize_t hend;
    RespFraming fr;
    Server *s;
    Pool *pool;
    unsigned long long lat;

    hend = http_head_end(c->up_buf.data, c->up_buf.len);
    if (hend < 0)
        return;
    http_resp_reset(&c->resp);
    c->resp.raw = (char *)malloc((size_t)hend + 1);
    if (!c->resp.raw) {
        http_fail_attempt(p, c, 502, "out of memory parsing response", 0);
        return;
    }
    memcpy(c->resp.raw, c->up_buf.data, (size_t)hend);
    c->resp.raw[hend] = 0;
    c->resp.raw_len = (size_t)hend;
    if (http_parse_resp_head(&c->resp) != 0) {
        http_fail_attempt(p, c, 502, "malformed upstream response", http_retry_allowed(p, c));
        return;
    }
    c->resp_parsed = 1;
    {
        const char *uconn = http_header_get(c->resp.headers, c->resp.nheaders, "Connection");
        c->resp_upstream_close = http_header_has_token(uconn, "close") ||
                                 strcmp(c->resp.version, "HTTP/1.0") == 0;
    }

    s = &p->cfg.servers[c->server_idx];
    pool = &p->cfg.pools[c->pool_idx];
    lat = cp_now_us() - c->attempt_start_us;
    s->st.latency_us_sum += lat;
    s->st.latency_count++;
    stats_add_status(p, c->resp.status);
    switch (c->resp.status / 100) {
    case 2: s->st.status_2xx++; break;
    case 3: s->st.status_3xx++; break;
    case 4: s->st.status_4xx++; break;
    case 5: s->st.status_5xx++; break;
    default: break;
    }

    if (http_build_client_response_head(&c->out, &c->resp, c->req.method, c->req_keepalive,
                                        p->cfg.keepalive, p->cfg.idle_timeout_ms, s->label,
                                        c->attempt_no, &fr) != 0) {
        http_fail_attempt(p, c, 502, "out of memory building response", 0);
        return;
    }
    c->resp_framing = fr.mode;
    c->resp_remaining = fr.remaining;
    c->resp_keepalive = fr.keepalive;
    chunk_dec_init(&c->resp_dec);

    if (fr.mode == RF_NONE) {
        if (c->up_buf.len - (size_t)hend > 0)
            c->resp_extra = 1;
        c->resp_complete = 1;
    } else {
        size_t body_len = c->up_buf.len - (size_t)hend;
        if (body_len > 0)
            http_process_body_bytes(p, c, c->up_buf.data + hend, body_len);
    }
    buf_reset(&c->up_buf);
    if (c->resp_complete) {
        if (c->resp_framing_error)
            http_abort_stream(p, c);
        else
            http_complete(p, c);
        return;
    }
    c->state = CS_HTTP_STREAM;
    c->deadline_ms = cp_now_ms() + p->cfg.idle_timeout_ms;
    LOG_DEBUG("streaming response %d from %s", c->resp.status, s->label);
}

static void http_read_response_head(Proxy *p, Conn *c) {
    char tmp[READ_CHUNK];
    int iter;
    for (iter = 0; iter < 8; iter++) {
        ssize_t n = recv(c->upstream_fd, tmp, sizeof(tmp), 0);
        if (n > 0) {
            buf_append(&c->up_buf, tmp, (size_t)n);
            p->stats.bytes_upstream_in += (unsigned long long)n;
            if (c->server_idx >= 0) {
                p->cfg.servers[c->server_idx].st.bytes_out += (unsigned long long)n;
                p->cfg.pools[c->pool_idx].bytes_out += (unsigned long long)n;
            }
            if (http_head_end(c->up_buf.data, c->up_buf.len) >= 0) {
                http_process_response_head(p, c);
                return;
            }
            if (c->up_buf.len > HTTP_MAX_HEAD_BYTES) {
                http_fail_attempt(p, c, 502, "upstream response head too large",
                                  http_retry_allowed(p, c));
                return;
            }
        } else if (n == 0) {
            http_fail_attempt(p, c, 502, "upstream closed without a response",
                              http_retry_allowed(p, c));
            return;
        } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
            return;
        } else if (errno == EINTR) {
            continue;
        } else {
            http_fail_attempt(p, c, 502, "upstream read error", http_retry_allowed(p, c));
            return;
        }
    }
}

static void http_stream_upstream(Proxy *p, Conn *c) {
    char tmp[READ_CHUNK];
    int iter;
    long long now = cp_now_ms();
    for (iter = 0; iter < 8; iter++) {
        ssize_t n;
        if (c->out.len - c->out_sent > OUT_HIGH_WATER)
            break;
        n = recv(c->upstream_fd, tmp, sizeof(tmp), 0);
        if (n > 0) {
            p->stats.bytes_upstream_in += (unsigned long long)n;
            if (c->server_idx >= 0) {
                p->cfg.servers[c->server_idx].st.bytes_out += (unsigned long long)n;
                p->cfg.pools[c->pool_idx].bytes_out += (unsigned long long)n;
            }
            http_process_body_bytes(p, c, tmp, (size_t)n);
            c->deadline_ms = now + p->cfg.idle_timeout_ms;
            if (c->resp_complete || c->resp_framing_error)
                break;
        } else if (n == 0) {
            if (c->resp_framing == RF_CLOSE)
                c->resp_complete = 1;
            else
                c->resp_framing_error = 1;
            break;
        } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
            return;
        } else if (errno == EINTR) {
            continue;
        } else {
            c->resp_framing_error = 1;
            break;
        }
    }
    if (c->resp_complete) {
        if (c->resp_framing_error)
            http_abort_stream(p, c);
        else
            http_complete(p, c);
    } else if (c->resp_framing_error) {
        http_abort_stream(p, c);
    }
}

/* ------------------------------------------------------------------ */
/* stats endpoints                                                     */
/* ------------------------------------------------------------------ */

static int stats_query_token_ok(Conn *c, const char *token) {
    const char *q = c->req.query;
    size_t tlen = strlen(token);
    if (!q || !*q)
        return 0;
    while (*q) {
        if (strncmp(q, "token=", 6) == 0) {
            const char *v = q + 6;
            const char *amp = strchr(v, '&');
            size_t len = amp ? (size_t)(amp - v) : strlen(v);
            if (len == tlen && strncmp(v, token, len) == 0)
                return 1;
        }
        {
            const char *amp = strchr(q, '&');
            if (!amp)
                break;
            q = amp + 1;
        }
    }
    return 0;
}

static int stats_authorized(Proxy *p, Conn *c) {
    const char *auth;
    if (p->cfg.stats_token[0] == 0)
        return 1;
    auth = http_header_get(c->req.headers, c->req.nheaders, "Authorization");
    if (auth && strncasecmp(auth, "Bearer ", 7) == 0 &&
        strcmp(auth + 7, p->cfg.stats_token) == 0)
        return 1;
    if (stats_query_token_ok(c, p->cfg.stats_token))
        return 1;
    return 0;
}

/* Render the admin endpoint for the parsed request into `body`.  Returns the
 * HTTP status and sets *ctype. */
static int stats_serve(Proxy *p, Conn *c, Buf *body, const char **ctype) {
    const char *path = c->req.path;
    long long now = cp_now_ms();
    if (strcmp(path, "/health") == 0 || strcmp(path, "/healthz") == 0) {
        buf_reset(body);
        buf_append_str(body, "ok\n");
        *ctype = "text/plain; charset=utf-8";
        return 200;
    }
    if (!stats_authorized(p, c)) {
        buf_reset(body);
        buf_append_str(body, "401 Unauthorized: stats token required\n");
        *ctype = "text/plain; charset=utf-8";
        return 401;
    }
    if (strcmp(path, "/stats.json") == 0) {
        stats_render_json(&p->cfg, &p->stats, p->start_ms, now, body);
        *ctype = "application/json; charset=utf-8";
        return 200;
    }
    if (strcmp(path, "/metrics") == 0) {
        stats_render_prometheus(&p->cfg, &p->stats, p->start_ms, now, body);
        *ctype = "text/plain; version=0.0.4; charset=utf-8";
        return 200;
    }
    if (strcmp(path, "/stats") == 0 || strcmp(path, "/") == 0) {
        stats_render_text(&p->cfg, &p->stats, p->start_ms, now, body);
        if (strcmp(path, "/") == 0)
            stats_render_index(body);
        *ctype = "text/plain; charset=utf-8";
        return 200;
    }
    buf_reset(body);
    buf_append_str(body, "404 Not Found: unknown admin endpoint\n");
    *ctype = "text/plain; charset=utf-8";
    return 404;
}

static void http_serve_stats_inband(Proxy *p, Conn *c) {
    Buf body;
    const char *ctype = "application/json; charset=utf-8";
    int status = 200;
    int keep = c->req_keepalive && p->cfg.keepalive && c->body.len == 0 &&
               (strcmp(c->req.method, "GET") == 0 || strcmp(c->req.method, "HEAD") == 0);
    buf_init(&body);
    if (strcmp(c->req.method, "GET") != 0 && strcmp(c->req.method, "HEAD") != 0) {
        buf_append_str(&body, "405 Method Not Allowed\n");
        status = 405;
        ctype = "text/plain; charset=utf-8";
        keep = 0;
    } else if (!stats_authorized(p, c)) {
        buf_append_str(&body, "401 Unauthorized: stats token required\n");
        status = 401;
        ctype = "text/plain; charset=utf-8";
    } else {
        stats_render_json(&p->cfg, &p->stats, p->start_ms, cp_now_ms(), &body);
    }
    if (status == 401)
        p->stats.client_errors++;
    conn_queue_response(p, c, status, ctype, body.data ? body.data : "", body.len, keep);
    buf_free(&body);
    if (keep) {
        http_reset_request(c);
        c->state = CS_HTTP_READ;
        c->deadline_ms = cp_now_ms() + p->cfg.idle_timeout_ms;
    } else {
        http_reset_request(c);
        c->state = CS_DRAIN_CLOSE;
        c->deadline_ms = cp_now_ms() + p->cfg.idle_timeout_ms;
    }
}

/* ------------------------------------------------------------------ */
/* request intake                                                      */
/* ------------------------------------------------------------------ */

static void http_on_client_data(Proxy *p, Conn *c) {
    Config *cfg = &p->cfg;
    while (c->state == CS_HTTP_READ) {
        if (!c->req_parsed) {
            ssize_t hend = http_head_end(c->in.data, c->in.len);
            int status = 0;
            if (hend < 0) {
                if (c->in.len > HTTP_MAX_HEAD_BYTES) {
                    http_send_error(p, c, 431, "request header fields too large", 0);
                    return;
                }
                return;
            }
            if ((size_t)hend > HTTP_MAX_HEAD_BYTES) {
                http_send_error(p, c, 431, "request header fields too large", 0);
                return;
            }
            http_req_reset(&c->req);
            c->req.raw = (char *)malloc((size_t)hend + 1);
            if (!c->req.raw) {
                http_send_error(p, c, 500, "out of memory", 0);
                return;
            }
            memcpy(c->req.raw, c->in.data, (size_t)hend);
            c->req.raw[hend] = 0;
            c->req.raw_len = (size_t)hend;
            if (http_parse_req_head(&c->req, &status) != 0) {
                http_send_error(p, c, status ? status : 400, "malformed request", 0);
                return;
            }
            buf_consume(&c->in, (size_t)hend);
            c->req_parsed = 1;
            c->req_keepalive = c->req.keepalive;
            if (c->req.chunked) {
                c->body_chunked = 1;
                chunk_dec_init(&c->body_dec);
            } else if (c->req.content_length > 0) {
                if (c->req.content_length > cfg->max_body_bytes) {
                    http_send_error(p, c, 413, "request body exceeds max_body_bytes", 0);
                    return;
                }
                c->body_expected = c->req.content_length;
            } else {
                c->body_done = 1;
            }
            if (c->req.expect_continue && !c->body_done && !c->req_sent_100) {
                buf_append_str(&c->out, "HTTP/1.1 100 Continue\r\n\r\n");
                c->req_sent_100 = 1;
            }
        }
        if (!c->body_done) {
            if (c->body_chunked) {
                size_t used = 0;
                int st = 0;
                int r = chunk_decode(&c->body_dec, c->in.data, c->in.len, &used, &c->body,
                                     cfg->max_body_bytes, &st);
                buf_consume(&c->in, used);
                if (r < 0) {
                    http_send_error(p, c, st ? st : 400, "malformed chunked body", 0);
                    return;
                }
                if (r == 1)
                    c->body_done = 1;
            } else {
                size_t take = c->in.len;
                long long remain = c->body_expected - (long long)c->body.len;
                long long avail = (long long)take;
                if (avail > remain)
                    take = (size_t)remain;
                if (take > 0) {
                    buf_append(&c->body, c->in.data, take);
                    buf_consume(&c->in, take);
                }
                if ((long long)c->body.len >= c->body_expected)
                    c->body_done = 1;
            }
            if (!c->body_done)
                return;
        }

        if (cfg->stats_path[0] && strcmp(c->req.path, cfg->stats_path) == 0) {
            http_serve_stats_inband(p, c);
            continue;
        }

        if (cfg->mode == MODE_TCP) {
            http_send_error(p, c, 400, "this listener is in tcp mode", 0);
            return;
        }

        {
            int rpool = route_match(cfg, c->req.path);
            if (rpool < 0) {
                http_send_error(p, c, 404, "no route for request path", 0);
                return;
            }
            c->pool_idx = rpool;
            p->stats.requests_total++;
            cfg->pools[rpool].requests++;
            c->req_start_us = cp_now_us();
        }
        if (http_begin_request(p, c) != 1) {
            int status = c->attempt_no > 0 ? 502 : 503;
            const char *msg = c->attempt_no > 0 ? "all upstream attempts failed"
                                                 : "no healthy upstream servers";
            if (c->active_counted)
                http_release_attempt(p, c, 1);
            if (c->pool_idx >= 0)
                cfg->pools[c->pool_idx].failed++;
            http_send_error(p, c, status, msg, 1);
            return;
        }
        return;
    }
}

/* ------------------------------------------------------------------ */
/* TCP relay                                                           */
/* ------------------------------------------------------------------ */

static void tcp_attempt_failed(Proxy *p, Conn *c);

static int tcp_start_attempt(Proxy *p, Conn *c) {
    Config *cfg = &p->cfg;
    for (;;) {
        int sidx = balance_select(cfg, c->pool_idx, c->attempted);
        Server *s;
        Pool *pool;
        int fd;
        int rc;
        if (sidx < 0) {
            if (c->attempt_no == 0) {
                c->pool_idx = -1;
                return 0;
            }
            return 0;
        }
        c->attempted[sidx] = 1;
        if (c->attempt_no == 0) {
            p->stats.requests_total++;
            cfg->pools[c->pool_idx].requests++;
        }
        c->attempt_no++;
        c->server_idx = sidx;
        s = &cfg->servers[sidx];
        pool = &cfg->pools[c->pool_idx];
        s->st.requests++;
        if (c->attempt_no > 1) {
            s->st.retries++;
            pool->retries++;
            p->stats.retries++;
        }
        s->st.active++;
        pool->inflight++;
        c->active_counted = 1;
        c->attempt_start_us = cp_now_us();
        fd = socket(s->addr.ss_family, SOCK_STREAM, 0);
        if (fd < 0) {
            http_release_attempt(p, c, 1);
            p->stats.tcp_failures++;
            if (c->attempt_no > cfg->retries)
                return 0;
            continue;
        }
        cp_set_nonblock(fd);
        cp_suppress_sigpipe(fd);
        rc = connect(fd, (struct sockaddr *)&s->addr, s->addr_len);
        if (rc != 0 && errno != EINPROGRESS) {
            close(fd);
            http_release_attempt(p, c, 1);
            p->stats.tcp_failures++;
            LOG_DEBUG("tcp connect to %s failed (%s)", s->label, strerror(errno));
            if (c->attempt_no > cfg->retries)
                return 0;
            continue;
        }
        c->upstream_fd = fd;
        c->state = CS_TCP_CONNECT;
        c->deadline_ms = cp_now_ms() + cfg->connect_timeout_ms;
        LOG_DEBUG("tcp client %s -> %s (attempt %d)", c->peer, s->label, c->attempt_no);
        return 1;
    }
}

static void tcp_begin_or_close(Proxy *p, Conn *c) {
    if (c->pool_idx < 0) {
        conn_close(p, c);
        return;
    }
    if (tcp_start_attempt(p, c) == 1)
        return;
    p->cfg.pools[c->pool_idx].failed++;
    p->stats.failed++;
    p->stats.tcp_failures++;
    conn_close(p, c);
}

static void tcp_attempt_failed(Proxy *p, Conn *c) {
    int pool_idx = c->pool_idx;
    http_release_attempt(p, c, 1);
    p->stats.tcp_failures++;
    if (c->attempt_no <= p->cfg.retries) {
        if (tcp_start_attempt(p, c) == 1)
            return;
    }
    if (pool_idx >= 0)
        p->cfg.pools[pool_idx].failed++;
    p->stats.failed++;
    conn_close(p, c);
}

static void tcp_connected(Proxy *p, Conn *c) {
    c->state = CS_TCP_RELAY;
    c->deadline_ms = cp_now_ms() + p->cfg.idle_timeout_ms;
    c->last_activity_ms = cp_now_ms();
    if (!c->tcp_counted_ok) {
        p->cfg.pools[c->pool_idx].succeeded++;
        p->stats.succeeded++;
        c->tcp_counted_ok = 1;
    }
}

static void tcp_relay_pump(Proxy *p, Conn *c, short client_rev, short upstream_rev) {
    long long now = cp_now_ms();
    char tmp[READ_CHUNK];
    int iter;
    int idle = p->cfg.idle_timeout_ms;

    /* client -> upstream */
    if (!c->client_eof && (client_rev & (POLLIN | POLLHUP | POLLERR))) {
        if (c->c2u.len - c->c2u_sent < OUT_HIGH_WATER) {
            for (iter = 0; iter < 4; iter++) {
                ssize_t n = recv(c->fd, tmp, sizeof(tmp), 0);
                if (n > 0) {
                    buf_append(&c->c2u, tmp, (size_t)n);
                    p->stats.bytes_client_in += (unsigned long long)n;
                    p->stats.tcp_bytes_c2u += (unsigned long long)n;
                    if (c->server_idx >= 0) {
                        Server *s = &p->cfg.servers[c->server_idx];
                        s->st.bytes_in += (unsigned long long)n;
                        p->cfg.pools[c->pool_idx].bytes_in += (unsigned long long)n;
                    }
                    c->deadline_ms = now + idle;
                    if (c->c2u.len - c->c2u_sent >= OUT_HIGH_WATER)
                        break;
                } else if (n == 0) {
                    c->client_eof = 1;
                    break;
                } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
                    break;
                } else if (errno == EINTR) {
                    continue;
                } else {
                    c->tcp_aborted = 1;
                    break;
                }
            }
        }
    }
    /* upstream -> client */
    if (!c->upstream_eof && (upstream_rev & (POLLIN | POLLHUP | POLLERR))) {
        if (c->u2c.len - c->u2c_sent < OUT_HIGH_WATER) {
            for (iter = 0; iter < 4; iter++) {
                ssize_t n = recv(c->upstream_fd, tmp, sizeof(tmp), 0);
                if (n > 0) {
                    buf_append(&c->u2c, tmp, (size_t)n);
                    p->stats.bytes_client_out += (unsigned long long)n;
                    p->stats.tcp_bytes_u2c += (unsigned long long)n;
                    if (c->server_idx >= 0) {
                        Server *s = &p->cfg.servers[c->server_idx];
                        s->st.bytes_out += (unsigned long long)n;
                        p->cfg.pools[c->pool_idx].bytes_out += (unsigned long long)n;
                    }
                    c->deadline_ms = now + idle;
                    if (c->u2c.len - c->u2c_sent >= OUT_HIGH_WATER)
                        break;
                } else if (n == 0) {
                    c->upstream_eof = 1;
                    break;
                } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
                    break;
                } else if (errno == EINTR) {
                    continue;
                } else {
                    c->tcp_aborted = 1;
                    break;
                }
            }
        }
    }

    /* flush client -> upstream */
    if (c->c2u.len > c->c2u_sent && (upstream_rev & POLLOUT)) {
        while (c->c2u_sent < c->c2u.len) {
            ssize_t n = send(c->upstream_fd, c->c2u.data + c->c2u_sent,
                             c->c2u.len - c->c2u_sent, cp_send_flags());
            if (n > 0) {
                c->c2u_sent += (size_t)n;
                c->deadline_ms = cp_now_ms() + idle;
            } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                break;
            } else if (n < 0 && errno == EINTR) {
                continue;
            } else {
                c->tcp_aborted = 1;
                break;
            }
        }
        if (c->c2u_sent >= c->c2u.len) {
            buf_reset(&c->c2u);
            c->c2u_sent = 0;
        }
    }
    /* flush upstream -> client */
    if (c->u2c.len > c->u2c_sent && (client_rev & POLLOUT)) {
        while (c->u2c_sent < c->u2c.len) {
            ssize_t n = send(c->fd, c->u2c.data + c->u2c_sent, c->u2c.len - c->u2c_sent,
                             cp_send_flags());
            if (n > 0) {
                c->u2c_sent += (size_t)n;
                c->deadline_ms = cp_now_ms() + idle;
            } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                break;
            } else if (n < 0 && errno == EINTR) {
                continue;
            } else {
                c->tcp_aborted = 1;
                break;
            }
        }
        if (c->u2c_sent >= c->u2c.len) {
            buf_reset(&c->u2c);
            c->u2c_sent = 0;
        }
    }

    /* half-close propagation */
    if (c->client_eof && c->c2u.len == c->c2u_sent && !c->shut_wr_sent && c->upstream_fd >= 0) {
        shutdown(c->upstream_fd, SHUT_WR);
        c->shut_wr_sent = 1;
    }
    if (c->upstream_eof && c->u2c.len == c->u2c_sent && !c->shut_rd_sent) {
        shutdown(c->fd, SHUT_WR);
        c->shut_rd_sent = 1;
    }
    if (c->tcp_aborted ||
        (c->client_eof && c->upstream_eof && c->c2u.len == c->c2u_sent &&
         c->u2c.len == c->u2c_sent)) {
        if (c->server_idx >= 0 && c->pool_idx >= 0) {
            if (c->tcp_aborted) {
                p->cfg.pools[c->pool_idx].failed++;
                p->stats.tcp_failures++;
            }
        }
        conn_close(p, c);
    }
}

/* ------------------------------------------------------------------ */
/* connection events                                                   */
/* ------------------------------------------------------------------ */

static short client_poll_events(Proxy *p, Conn *c) {
    short ev = 0;
    switch (c->state) {
    case CS_HTTP_READ:
        if (c->in.len < IN_HIGH_WATER)
            ev |= POLLIN;
        if (c->out.len > c->out_sent)
            ev |= POLLOUT;
        break;
    case CS_ADMIN_READ:
        if (c->in.len < IN_HIGH_WATER)
            ev |= POLLIN;
        if (c->out.len > c->out_sent)
            ev |= POLLOUT;
        break;
    case CS_HTTP_RESP:
    case CS_HTTP_STREAM:
        if (c->out.len > c->out_sent)
            ev |= POLLOUT;
        break;
    case CS_TCP_RELAY:
        if (!c->client_eof && c->c2u.len - c->c2u_sent < OUT_HIGH_WATER)
            ev |= POLLIN;
        if (c->u2c.len > c->u2c_sent)
            ev |= POLLOUT;
        break;
    case CS_DRAIN_CLOSE:
        ev |= POLLOUT;
        break;
    default:
        break;
    }
    (void)p;
    return ev;
}

static short upstream_poll_events(Conn *c) {
    short ev = 0;
    switch (c->state) {
    case CS_HTTP_CONNECT:
    case CS_TCP_CONNECT:
        ev |= POLLOUT;
        break;
    case CS_HTTP_SEND:
        ev |= POLLOUT;
        break;
    case CS_HTTP_RESP:
        ev |= POLLIN;
        break;
    case CS_HTTP_STREAM:
        if (c->out.len - c->out_sent < OUT_HIGH_WATER)
            ev |= POLLIN;
        break;
    case CS_TCP_RELAY:
        if (!c->upstream_eof && c->u2c.len - c->u2c_sent < OUT_HIGH_WATER)
            ev |= POLLIN;
        if (c->c2u.len > c->c2u_sent)
            ev |= POLLOUT;
        break;
    default:
        break;
    }
    return ev;
}

/* Flush queued bytes to the client.  Returns 0 on success/EAGAIN, -1 on a
 * fatal write error. */
static int conn_flush_out(Proxy *p, Conn *c) {
    while (c->out_sent < c->out.len) {
        ssize_t n = send(c->fd, c->out.data + c->out_sent, c->out.len - c->out_sent,
                         cp_send_flags());
        if (n > 0) {
            c->out_sent += (size_t)n;
            p->stats.bytes_client_out += (unsigned long long)n;
            c->last_activity_ms = cp_now_ms();
            c->deadline_ms = c->last_activity_ms + p->cfg.idle_timeout_ms;
        } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            return 0;
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else {
            return -1;
        }
    }
    buf_reset(&c->out);
    c->out_sent = 0;
    return 0;
}

static void conn_read_client(Proxy *p, Conn *c, short rev) {
    char tmp[READ_CHUNK];
    int iter;
    if (!(rev & (POLLIN | POLLHUP | POLLERR)))
        return;
    for (iter = 0; iter < 4; iter++) {
        ssize_t n;
        if (c->in.len >= IN_HIGH_WATER)
            break;
        n = recv(c->fd, tmp, sizeof(tmp), 0);
        if (n > 0) {
            buf_append(&c->in, tmp, (size_t)n);
            p->stats.bytes_client_in += (unsigned long long)n;
            c->last_activity_ms = cp_now_ms();
            c->deadline_ms = c->last_activity_ms + p->cfg.idle_timeout_ms;
        } else if (n == 0) {
            /* client half-closed: process what we have, then close when the
             * reply (if any) is flushed */
            c->client_eof = 1;
            break;
        } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
            break;
        } else if (errno == EINTR) {
            continue;
        } else {
            conn_close(p, c);
            return;
        }
    }
    if (c->is_admin || c->state == CS_ADMIN_READ) {
        admin_process(p, c);
    } else if (c->state == CS_HTTP_READ) {
        http_on_client_data(p, c);
    }
}

static void conn_handle_events(Proxy *p, Conn *c, short crev, short urev) {
    long long now = cp_now_ms();

    if (crev & POLLERR) {
        conn_close(p, c);
        return;
    }

    switch (c->state) {
    case CS_ADMIN_READ:
        if (c->out.len > c->out_sent && (crev & POLLOUT)) {
            if (conn_flush_out(p, c) != 0) {
                conn_close(p, c);
                return;
            }
        }
        if (crev & (POLLIN | POLLHUP)) {
            conn_read_client(p, c, POLLIN);
            if (c->state == CS_FREE)
                return;
        }
        break;

    case CS_HTTP_READ:
        if (c->out.len > c->out_sent && (crev & POLLOUT)) {
            if (conn_flush_out(p, c) != 0) {
                conn_close(p, c);
                return;
            }
        }
        if (crev & (POLLIN | POLLHUP)) {
            conn_read_client(p, c, POLLIN);
            if (c->state == CS_FREE)
                return;
            if (c->state != CS_HTTP_READ)
                break;
        }
        if (c->client_eof && c->state == CS_HTTP_READ) {
            /* nothing left to serve on this connection */
            if (c->out.len > c->out_sent)
                c->state = CS_DRAIN_CLOSE;
            else
                conn_close(p, c);
            return;
        }
        break;

    case CS_HTTP_CONNECT:
        if (urev & (POLLOUT | POLLERR | POLLHUP)) {
            int soerr = 0;
            socklen_t slen = sizeof(soerr);
            if (getsockopt(c->upstream_fd, SOL_SOCKET, SO_ERROR, &soerr, &slen) != 0)
                soerr = errno ? errno : ECONNREFUSED;
            if (soerr == 0) {
                http_upstream_connected(p, c);
            } else {
                errno = soerr;
                http_fail_attempt(p, c, 502, "upstream connect failed", 1);
            }
        }
        break;

    case CS_HTTP_SEND:
        if (urev & (POLLOUT | POLLERR | POLLHUP)) {
            int r = http_try_send_upstream(p, c);
            if (r == 1) {
                c->state = CS_HTTP_RESP;
                c->deadline_ms = now + p->cfg.response_timeout_ms;
            } else if (r < 0) {
                http_fail_attempt(p, c, 502, "upstream write failed",
                                  http_retry_allowed(p, c));
            }
        }
        break;

    case CS_HTTP_RESP:
        if (urev & (POLLIN | POLLHUP | POLLERR)) {
            http_read_response_head(p, c);
            if (c->state == CS_FREE)
                return;
            if (c->state != CS_HTTP_RESP && c->state != CS_HTTP_STREAM)
                break;
        }
        break;

    case CS_HTTP_STREAM:
        if (urev & (POLLIN | POLLHUP | POLLERR)) {
            http_stream_upstream(p, c);
            if (c->state == CS_FREE)
                return;
            if (c->state != CS_HTTP_STREAM)
                break;
        }
        break;

    case CS_TCP_CONNECT:
        if (urev & (POLLOUT | POLLERR | POLLHUP)) {
            int soerr = 0;
            socklen_t slen = sizeof(soerr);
            if (getsockopt(c->upstream_fd, SOL_SOCKET, SO_ERROR, &soerr, &slen) != 0)
                soerr = errno ? errno : ECONNREFUSED;
            if (soerr == 0) {
                tcp_connected(p, c);
            } else {
                errno = soerr;
                tcp_attempt_failed(p, c);
            }
            if (c->state == CS_FREE)
                return;
        }
        break;

    case CS_TCP_RELAY:
        tcp_relay_pump(p, c, crev, urev);
        if (c->state == CS_FREE)
            return;
        break;

    case CS_DRAIN_CLOSE:
        if (crev & POLLOUT) {
            if (conn_flush_out(p, c) != 0) {
                conn_close(p, c);
                return;
            }
            if (c->out.len <= c->out_sent)
                conn_close(p, c);
        }
        break;

    default:
        break;
    }

    /* generic client-side flush after state machines */
    if (c->state == CS_HTTP_READ || c->state == CS_HTTP_RESP || c->state == CS_HTTP_STREAM ||
        c->state == CS_DRAIN_CLOSE) {
        if (c->out.len > c->out_sent && (crev & POLLOUT)) {
            if (conn_flush_out(p, c) != 0) {
                conn_close(p, c);
                return;
            }
            if (c->state == CS_DRAIN_CLOSE && c->out.len <= c->out_sent) {
                conn_close(p, c);
                return;
            }
        }
    }
}

static void conn_on_timeout(Proxy *p, Conn *c) {
    switch (c->state) {
    case CS_HTTP_READ:
    case CS_ADMIN_READ:
        LOG_DEBUG("closing idle client %s", c->peer);
        conn_close(p, c);
        break;
    case CS_HTTP_CONNECT:
        http_fail_attempt(p, c, 504, "upstream connect timeout", 1);
        break;
    case CS_HTTP_SEND:
    case CS_HTTP_RESP:
        http_fail_attempt(p, c, 504, "upstream response timeout", http_retry_allowed(p, c));
        break;
    case CS_HTTP_STREAM:
        http_abort_stream(p, c);
        break;
    case CS_TCP_CONNECT:
        tcp_attempt_failed(p, c);
        break;
    case CS_TCP_RELAY:
        conn_close(p, c);
        break;
    case CS_DRAIN_CLOSE:
        conn_close(p, c);
        break;
    default:
        conn_close(p, c);
        break;
    }
}

/* ------------------------------------------------------------------ */
/* admin listener                                                      */
/* ------------------------------------------------------------------ */

static void admin_process(Proxy *p, Conn *c) {
    ssize_t hend;
    int status = 400;
    Buf body;
    const char *ctype = "text/plain; charset=utf-8";

    if (c->state != CS_ADMIN_READ)
        return;
    hend = http_head_end(c->in.data, c->in.len);
    if (hend < 0) {
        if (c->in.len > 8192) {
            buf_init(&body);
            buf_append_str(&body, "400 Bad Request: admin request head too large\n");
            conn_queue_response(p, c, 400, ctype, body.data, body.len, 0);
            buf_free(&body);
            p->stats.client_errors++;
            c->state = CS_DRAIN_CLOSE;
            c->deadline_ms = cp_now_ms() + p->cfg.idle_timeout_ms;
        }
        return;
    }
    http_req_reset(&c->req);
    c->req.raw = (char *)malloc((size_t)hend + 1);
    if (!c->req.raw) {
        c->state = CS_ADMIN_READ;
        conn_close(p, c);
        return;
    }
    memcpy(c->req.raw, c->in.data, (size_t)hend);
    c->req.raw[hend] = 0;
    c->req.raw_len = (size_t)hend;
    buf_consume(&c->in, (size_t)hend);
    buf_init(&body);
    if (http_parse_req_head(&c->req, &status) != 0) {
        buf_printf(&body, "%d %s: malformed admin request\n", status ? status : 400,
                   http_reason(status ? status : 400));
        p->stats.client_errors++;
        conn_queue_response(p, c, status ? status : 400, ctype, body.data, body.len, 0);
    } else if (strcmp(c->req.method, "GET") != 0) {
        buf_append_str(&body, "405 Method Not Allowed: admin endpoints accept GET only\n");
        p->stats.client_errors++;
        conn_queue_response(p, c, 405, ctype, body.data, body.len, 0);
    } else {
        int st = stats_serve(p, c, &body, &ctype);
        if (st == 401 || st == 404)
            p->stats.client_errors++;
        conn_queue_response(p, c, st, ctype, body.data ? body.data : "", body.len, 0);
    }
    buf_free(&body);
    http_req_reset(&c->req);
    c->state = CS_DRAIN_CLOSE;
    c->deadline_ms = cp_now_ms() + p->cfg.idle_timeout_ms;
}

/* ------------------------------------------------------------------ */
/* health probes                                                       */
/* ------------------------------------------------------------------ */

static void probe_finish(Proxy *p, Probe *pr, int ok) {
    int sidx = pr->server_idx;
    Server *s = &p->cfg.servers[sidx];
    int change;
    if (pr->fd >= 0) {
        close(pr->fd);
        pr->fd = -1;
    }
    pr->phase = 0;
    buf_reset(&pr->out);
    buf_reset(&pr->in);
    change = health_apply_check(&p->cfg, sidx, ok);
    if (change != 0) {
        LOG_INFO("health: %s/%s is now %s", p->cfg.pools[s->pool_idx].name, s->label,
                 s->healthy ? "healthy" : "unhealthy");
        if (change < 0)
            server_close_idle(s);
    }
    s->next_check_ms = p->cfg.health_interval_ms > 0
                           ? cp_now_ms() + p->cfg.health_interval_ms
                           : 0;
}

static void probe_try_send(Proxy *p, Probe *pr) {
    while (pr->sent < pr->out.len) {
        ssize_t n = send(pr->fd, pr->out.data + pr->sent, pr->out.len - pr->sent,
                         cp_send_flags());
        if (n > 0) {
            pr->sent += (size_t)n;
        } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            return;
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else {
            probe_finish(p, pr, 0);
            return;
        }
    }
    pr->phase = 3;
}

static void probe_evaluate(Proxy *p, Probe *pr, int eof) {
    int ok = 0;
    if (pr->in.len >= 12 && strncmp(pr->in.data, "HTTP/", 5) == 0) {
        const char *sp = (const char *)memchr(pr->in.data, ' ', pr->in.len);
        if (sp && sp + 4 <= pr->in.data + pr->in.len) {
            if (sp[1] >= '1' && sp[1] <= '5' && sp[2] >= '0' && sp[2] <= '9' &&
                sp[3] >= '0' && sp[3] <= '9') {
                int st = (sp[1] - '0') * 100 + (sp[2] - '0') * 10 + (sp[3] - '0');
                int exp = p->cfg.health_expected_status;
                if (exp == 0)
                    ok = st >= 200 && st < 300;
                else
                    ok = st == exp;
                probe_finish(p, pr, ok);
                return;
            }
        }
    }
    if (eof)
        probe_finish(p, pr, 0);
}

static void probe_read(Proxy *p, Probe *pr) {
    char tmp[1024];
    for (;;) {
        ssize_t n = recv(pr->fd, tmp, sizeof(tmp), 0);
        if (n > 0) {
            buf_append(&pr->in, tmp, (size_t)n);
            if (pr->in.len >= 12) {
                probe_evaluate(p, pr, 0);
                return;
            }
            if (pr->in.len > 8192) {
                probe_finish(p, pr, 0);
                return;
            }
        } else if (n == 0) {
            probe_evaluate(p, pr, 1);
            return;
        } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
            return;
        } else if (errno == EINTR) {
            continue;
        } else {
            probe_finish(p, pr, 0);
            return;
        }
    }
}

static void probe_connected(Proxy *p, Probe *pr) {
    if (p->cfg.health_protocol == HC_TCP) {
        probe_finish(p, pr, 1);
        return;
    }
    pr->phase = 2;
    probe_try_send(p, pr);
}

static void probe_start(Proxy *p, Probe *pr, long long now) {
    Server *s = &p->cfg.servers[pr->server_idx];
    int fd;
    int rc;
    pr->fd = -1;
    pr->sent = 0;
    buf_reset(&pr->out);
    buf_reset(&pr->in);
    fd = socket(s->addr.ss_family, SOCK_STREAM, 0);
    if (fd < 0) {
        probe_finish(p, pr, 0);
        return;
    }
    cp_set_nonblock(fd);
    cp_suppress_sigpipe(fd);
    pr->fd = fd;
    rc = connect(fd, (struct sockaddr *)&s->addr, s->addr_len);
    if (rc != 0 && errno != EINPROGRESS) {
        probe_finish(p, pr, 0);
        return;
    }
    pr->deadline_ms = now + p->cfg.health_timeout_ms;
    if (p->cfg.health_protocol == HC_HTTP) {
        const char *host = p->cfg.health_host[0] ? p->cfg.health_host : s->label;
        buf_printf(&pr->out,
                   "GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: chaproxy-health/%s\r\n"
                   "Accept: */*\r\nConnection: close\r\n\r\n",
                   p->cfg.health_path, host, CHAPROXY_VERSION);
    }
    if (rc == 0) {
        probe_connected(p, pr);
    } else {
        pr->phase = 1;
    }
}

static short probe_poll_events(const Probe *pr) {
    if (pr->phase == 1 || pr->phase == 2)
        return POLLOUT;
    if (pr->phase == 3)
        return POLLIN;
    return 0;
}

static void probe_handle(Proxy *p, Probe *pr, short rev) {
    if (pr->phase == 1) {
        int soerr = 0;
        socklen_t slen = sizeof(soerr);
        if (getsockopt(pr->fd, SOL_SOCKET, SO_ERROR, &soerr, &slen) != 0)
            soerr = errno ? errno : ECONNREFUSED;
        if (soerr == 0)
            probe_connected(p, pr);
        else
            probe_finish(p, pr, 0);
    } else if (pr->phase == 2) {
        probe_try_send(p, pr);
    } else if (pr->phase == 3) {
        if (rev & (POLLIN | POLLHUP | POLLERR))
            probe_read(p, pr);
    }
}

/* ------------------------------------------------------------------ */
/* listening sockets                                                   */
/* ------------------------------------------------------------------ */

static int open_listener(struct sockaddr_in *addr, const char *label) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    if (fd < 0) {
        LOG_ERROR("socket: %s", strerror(errno));
        return -1;
    }
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    cp_suppress_sigpipe(fd);
    if (bind(fd, (struct sockaddr *)addr, sizeof(*addr)) != 0) {
        LOG_ERROR("cannot bind %s: %s", label, strerror(errno));
        close(fd);
        return -1;
    }
    if (listen(fd, 256) != 0) {
        LOG_ERROR("cannot listen on %s: %s", label, strerror(errno));
        close(fd);
        return -1;
    }
    cp_set_nonblock(fd);
    return fd;
}

static Conn *conn_alloc(Proxy *p, int fd, int is_admin) {
    int i;
    Conn *c;
    for (i = 0; i < p->max_conns; i++) {
        if (p->conns[i].state == CS_FREE) {
            c = &p->conns[i];
            c->state = is_admin ? CS_ADMIN_READ : CS_HTTP_READ;
            if (!is_admin && p->cfg.mode == MODE_TCP)
                c->state = CS_HTTP_READ; /* temporary until routed below */
            c->fd = fd;
            c->upstream_fd = -1;
            c->is_admin = is_admin;
            c->slot = i;
            c->deadline_ms = cp_now_ms() + p->cfg.idle_timeout_ms;
            c->last_activity_ms = cp_now_ms();
            c->peer[0] = 0;
            c->pool_idx = -1;
            c->server_idx = -1;
            c->attempt_no = 0;
            c->active_counted = 0;
            c->req_parsed = 0;
            c->body_done = 0;
            c->client_eof = 0;
            c->upstream_eof = 0;
            c->shut_wr_sent = 0;
            c->shut_rd_sent = 0;
            c->tcp_aborted = 0;
            c->tcp_counted_ok = 0;
            buf_reset(&c->in);
            buf_reset(&c->out);
            buf_reset(&c->c2u);
            buf_reset(&c->u2c);
            c->out_sent = 0;
            c->c2u_sent = 0;
            c->u2c_sent = 0;
            return c;
        }
    }
    return nullptr;
}

static void describe_peer(int fd, char *out, size_t cap) {
    struct sockaddr_storage ss;
    socklen_t slen = sizeof(ss);
    if (getpeername(fd, (struct sockaddr *)&ss, &slen) != 0) {
        cp_copy(out, cap, "unknown");
        return;
    }
    if (ss.ss_family == AF_INET) {
        char ip[INET_ADDRSTRLEN];
        struct sockaddr_in sin;
        memcpy(&sin, &ss, sizeof(sin));
        if (inet_ntop(AF_INET, &sin.sin_addr, ip, sizeof(ip)))
            snprintf(out, cap, "%s", ip);
        else
            cp_copy(out, cap, "ipv4");
    } else if (ss.ss_family == AF_INET6) {
        char ip[INET6_ADDRSTRLEN];
        struct sockaddr_in6 sin6;
        memcpy(&sin6, &ss, sizeof(sin6));
        if (inet_ntop(AF_INET6, &sin6.sin6_addr, ip, sizeof(ip)))
            snprintf(out, cap, "%s", ip);
        else
            cp_copy(out, cap, "ipv6");
    } else {
        cp_copy(out, cap, "unknown");
    }
}

static void accept_clients(Proxy *p, int lfd, int is_admin) {
    for (;;) {
        int cfd = accept(lfd, nullptr, nullptr);
        Conn *c;
        if (cfd < 0)
            break;
        cp_set_nonblock(cfd);
        cp_suppress_sigpipe(cfd);
        c = conn_alloc(p, cfd, is_admin);
        if (!c) {
            const char *busy = "HTTP/1.1 503 Service Unavailable\r\nContent-Length: 6\r\n"
                               "Connection: close\r\n\r\nbusy\n";
            (void)send(cfd, busy, strlen(busy), cp_send_flags());
            close(cfd);
            continue;
        }
        describe_peer(cfd, c->peer, sizeof(c->peer));
        p->stats.accepts++;
        p->stats.connections_total++;
        p->stats.active_connections++;
        if (is_admin)
            continue;
        if (p->cfg.mode == MODE_TCP) {
            int rpool = p->cfg.npools > 0 ? 0 : -1;
            p->stats.tcp_connections++;
            if (rpool < 0) {
                conn_close(p, c);
                continue;
            }
            c->pool_idx = rpool;
            c->state = CS_TCP_CONNECT;
            c->attempt_no = 0;
            memset(c->attempted, 0, sizeof(c->attempted));
            tcp_begin_or_close(p, c);
        } else {
            c->state = CS_HTTP_READ;
        }
    }
}

/* ------------------------------------------------------------------ */
/* event loop                                                          */
/* ------------------------------------------------------------------ */

typedef struct PollMap {
    struct pollfd *pfds;
    int *kind; /* 0 listen, 1 stats listen, 2 probe, 3 conn client, 4 conn upstream */
    int *ref;
    int cap;
} PollMap;

static int run_proxy(Proxy *p) {
    Config *cfg = &p->cfg;
    Conn *conns = nullptr;
    Probe *probes = nullptr;
    PollMap map;
    struct pollfd *pfds = nullptr;
    int *pkind = nullptr;
    int *pref = nullptr;
    short *crev_arr = nullptr;
    short *urev_arr = nullptr;
    int i;
    int stop = 0;

    p->start_ms = cp_now_ms();
    p->stats.active_connections = 0;

    p->listen_fd = open_listener(&cfg->listen_addr, cfg->listen_label);
    if (p->listen_fd < 0)
        return 1;
    p->stats_fd = -1;
    if (cfg->stats_port > 0) {
        p->stats_fd = open_listener(&cfg->stats_addr, cfg->stats_label);
        if (p->stats_fd < 0) {
            close(p->listen_fd);
            return 1;
        }
    }

    p->max_conns = cfg->max_connections;
    if (p->max_conns < 1)
        p->max_conns = 1;
    p->conns = (Conn *)calloc((size_t)p->max_conns, sizeof(Conn));
    if (!p->conns) {
        LOG_ERROR("out of memory allocating connection table");
        close(p->listen_fd);
        if (p->stats_fd >= 0)
            close(p->stats_fd);
        return 1;
    }
    conns = p->conns;
    probes = p->probes;
    for (i = 0; i < p->max_conns; i++) {
        conns[i].state = CS_FREE;
        conns[i].fd = -1;
        conns[i].upstream_fd = -1;
        buf_init(&conns[i].in);
        buf_init(&conns[i].out);
        buf_init(&conns[i].body);
        buf_init(&conns[i].ureq);
        buf_init(&conns[i].up_buf);
        buf_init(&conns[i].c2u);
        buf_init(&conns[i].u2c);
        conns[i].req.content_length = -1;
        conns[i].resp.content_length = -1;
        conns[i].body_expected = -1;
    }
    for (i = 0; i < cfg->nservers; i++) {
        Probe *pr = &probes[i];
        pr->server_idx = i;
        pr->fd = -1;
        pr->phase = 0;
        buf_init(&pr->out);
        buf_init(&pr->in);
        cfg->servers[i].next_check_ms = cfg->health_interval_ms > 0 ? cp_now_ms() : 0;
    }

    map.cap = 2 + MAX_SERVERS + 2 * p->max_conns;
    map.pfds = (struct pollfd *)calloc((size_t)map.cap, sizeof(struct pollfd));
    map.kind = (int *)calloc((size_t)map.cap, sizeof(int));
    map.ref = (int *)calloc((size_t)map.cap, sizeof(int));
    pfds = map.pfds;
    pkind = map.kind;
    pref = map.ref;
    crev_arr = (short *)calloc((size_t)p->max_conns, sizeof(short));
    urev_arr = (short *)calloc((size_t)p->max_conns, sizeof(short));
    if (!map.pfds || !map.kind || !map.ref || !crev_arr || !urev_arr) {
        LOG_ERROR("out of memory allocating poll table");
        stop = 1;
    }

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    signal(SIGPIPE, SIG_IGN);

    LOG_INFO("chaproxy %s listening on %s (mode=%s algorithm=%s pools=%d servers=%d)",
             CHAPROXY_VERSION, cfg->listen_label, cfg_mode_name(cfg->mode),
             cfg_algo_name(cfg->algorithm), cfg->npools, cfg->nservers);
    if (cfg->stats_port > 0)
        LOG_INFO("stats endpoint on http://%s/ (stats, stats.json, metrics, health)",
                 cfg->stats_label);
    if (cfg->stats_path[0])
        LOG_INFO("in-band stats path %s", cfg->stats_path);
    for (i = 0; i < cfg->npools; i++) {
        int j;
        LOG_INFO("upstream %s (%s):", cfg->pools[i].name,
                 cfg_algo_name(balance_pool_algorithm(cfg, i)));
        for (j = 0; j < cfg->pools[i].server_count; j++) {
            Server *s = &cfg->servers[cfg->pools[i].server_start + j];
            LOG_INFO("  server %s weight=%d state=healthy", s->label, s->weight);
        }
    }

    while (!stop && !g_stop) {
        int nfds = 0;
        long long now = cp_now_ms();
        long long next_deadline = now + 250;
        int timeout_ms;
        int pr;
        int added;

        /* start due health probes */
        for (i = 0; i < cfg->nservers; i++) {
            Probe *probe = &probes[i];
            if (cfg->health_interval_ms > 0 && probe->phase == 0 &&
                now >= cfg->servers[i].next_check_ms) {
                probe_start(p, probe, now);
            }
        }

        memset(crev_arr, 0, sizeof(short) * (size_t)p->max_conns);
        memset(urev_arr, 0, sizeof(short) * (size_t)p->max_conns);

        pfds[nfds].fd = p->listen_fd;
        pfds[nfds].events = POLLIN;
        pfds[nfds].revents = 0;
        pkind[nfds] = 0;
        pref[nfds] = 0;
        nfds++;
        if (p->stats_fd >= 0) {
            pfds[nfds].fd = p->stats_fd;
            pfds[nfds].events = POLLIN;
            pfds[nfds].revents = 0;
            pkind[nfds] = 1;
            pref[nfds] = 0;
            nfds++;
        }
        for (i = 0; i < cfg->nservers; i++) {
            Probe *probe = &probes[i];
            if (probe->phase != 0) {
                pfds[nfds].fd = probe->fd;
                pfds[nfds].events = probe_poll_events(probe);
                pfds[nfds].revents = 0;
                pkind[nfds] = 2;
                pref[nfds] = i;
                nfds++;
                if (probe->deadline_ms < next_deadline)
                    next_deadline = probe->deadline_ms;
            }
        }
        for (i = 0; i < p->max_conns; i++) {
            Conn *c = &conns[i];
            short cev, uev;
            if (c->state == CS_FREE)
                continue;
            cev = client_poll_events(p, c);
            if (cev != 0 && c->fd >= 0) {
                pfds[nfds].fd = c->fd;
                pfds[nfds].events = cev;
                pfds[nfds].revents = 0;
                pkind[nfds] = 3;
                pref[nfds] = i;
                nfds++;
            }
            if (c->upstream_fd >= 0) {
                uev = upstream_poll_events(c);
                if (uev != 0) {
                    pfds[nfds].fd = c->upstream_fd;
                    pfds[nfds].events = uev;
                    pfds[nfds].revents = 0;
                    pkind[nfds] = 4;
                    pref[nfds] = i;
                    nfds++;
                }
            }
            if (c->deadline_ms > 0 && c->deadline_ms < next_deadline)
                next_deadline = c->deadline_ms;
        }
        timeout_ms = (int)(next_deadline - now);
        if (timeout_ms < 0)
            timeout_ms = 0;
        if (timeout_ms > 250)
            timeout_ms = 250;

        pr = poll(map.pfds, (nfds_t)nfds, timeout_ms);
        if (pr < 0 && errno != EINTR) {
            LOG_ERROR("poll: %s", strerror(errno));
            break;
        }
        now = cp_now_ms();

        if (pr > 0) {
            for (i = 0; i < nfds; i++) {
                if (pfds[i].revents == 0)
                    continue;
                if (pkind[i] == 0)
                    accept_clients(p, p->listen_fd, 0);
                else if (pkind[i] == 1)
                    accept_clients(p, p->stats_fd, 1);
            }
            for (i = 0; i < nfds; i++) {
                if (pfds[i].revents != 0 && pkind[i] == 2) {
                    Probe *probe = &probes[pref[i]];
                    if (probe->phase != 0)
                        probe_handle(p, probe, pfds[i].revents);
                }
            }
            for (i = 0; i < nfds; i++) {
                if (pfds[i].revents == 0)
                    continue;
                if (pkind[i] == 3)
                    crev_arr[pref[i]] |= pfds[i].revents;
                else if (pkind[i] == 4)
                    urev_arr[pref[i]] |= pfds[i].revents;
            }
            for (i = 0; i < p->max_conns; i++) {
                Conn *c = &conns[i];
                if (c->state == CS_FREE)
                    continue;
                if (crev_arr[i] == 0 && urev_arr[i] == 0)
                    continue;
                conn_handle_events(p, c, crev_arr[i], urev_arr[i]);
            }
        }

        now = cp_now_ms();
        for (i = 0; i < cfg->nservers; i++) {
            Probe *probe = &probes[i];
            if (probe->phase != 0 && probe->deadline_ms > 0 && now >= probe->deadline_ms)
                probe_finish(p, probe, 0);
        }
        for (i = 0; i < p->max_conns; i++) {
            Conn *c = &conns[i];
            if (c->state == CS_FREE)
                continue;
            if (c->deadline_ms > 0 && now >= c->deadline_ms)
                conn_on_timeout(p, c);
        }
    }

    /* shutdown */
    for (i = 0; i < p->max_conns; i++) {
        if (conns[i].state != CS_FREE)
            conn_close(p, &conns[i]);
    }
    close(p->listen_fd);
    if (p->stats_fd >= 0)
        close(p->stats_fd);
    for (i = 0; i < cfg->nservers; i++)
        server_close_idle(&cfg->servers[i]);
    free(map.pfds);
    free(map.kind);
    free(map.ref);
    free(crev_arr);
    free(urev_arr);
    LOG_INFO("chaproxy stopped: %llu requests, %llu succeeded, %llu failed, %llu retries",
             p->stats.requests_total, p->stats.succeeded, p->stats.failed, p->stats.retries);
    return 0;
}

/* ------------------------------------------------------------------ */
/* selftest                                                            */
/* ------------------------------------------------------------------ */

typedef struct Selftest {
    int pass;
    int fail;
    int checks;
} Selftest;

static void st_check(Selftest *t, const char *name, int cond) {
    t->checks++;
    if (cond) {
        t->pass++;
    } else {
        t->fail++;
        printf("  FAIL: %s\n", name);
    }
}

static int st_contains(const Buf *b, const char *needle) {
    return b->data && strstr(b->data, needle) != NULL;
}

static int st_parse_req_text(HttpReq *req, const char *text, int *status) {
    http_req_reset(req);
    req->raw = (char *)malloc(strlen(text) + 1);
    if (!req->raw)
        return -1;
    strcpy(req->raw, text);
    req->raw_len = strlen(text);
    return http_parse_req_head(req, status);
}

static int st_parse_resp_text(HttpResp *resp, const char *text) {
    http_resp_reset(resp);
    resp->raw = (char *)malloc(strlen(text) + 1);
    if (!resp->raw)
        return -1;
    strcpy(resp->raw, text);
    resp->raw_len = strlen(text);
    return http_parse_resp_head(resp);
}

static int st_config(const char *text, Config *cfg, char *err, size_t errsz) {
    cfg_defaults(cfg);
    return config_parse_text(cfg, text, err, errsz);
}

static int run_selftest(void) {
    Selftest t;
    char err[256];
    Config *cfg = (Config *)calloc(1, sizeof(Config));
    t.pass = 0;
    t.fail = 0;
    t.checks = 0;
    if (!cfg) {
        printf("selftest: out of memory\n");
        return 1;
    }
    g_log_stderr_ready = 0;
    printf("chaproxy %s selftest\n", CHAPROXY_VERSION);

    /* ---- configuration parser ---- */
    {
        const char *text =
            "# chaproxy sample\n"
            "listen 127.0.0.1:18080\n"
            "stats_listen 127.0.0.1:18081\n"
            "algorithm round_robin\n"
            "retries 2\n"
            "upstream app\n"
            "  server 127.0.0.1:19001\n"
            "  server 127.0.0.1:19002 weight=2\n"
            "route /app/ app\n";
        int rc = st_config(text, cfg, err, sizeof(err));
        st_check(&t, "config: valid file parses", rc == 0);
        st_check(&t, "config: listen port", cfg->listen_port == 18080);
        st_check(&t, "config: stats port", cfg->stats_port == 18081);
        st_check(&t, "config: pool count", cfg->npools == 1);
        st_check(&t, "config: server count", cfg->nservers == 2);
        st_check(&t, "config: weight parsed", cfg->servers[1].weight == 2);
        st_check(&t, "config: server resolved",
                 cfg->servers[0].addr_len > 0 && cfg->servers[0].addr.ss_family == AF_INET);
        st_check(&t, "config: route hit", cfg->nroutes == 1 && route_match(cfg, "/app/x") == 0);
        st_check(&t, "config: route miss", route_match(cfg, "/other") == -1);
        st_check(&t, "config: retries parsed", cfg->retries == 2);
    }
    {
        const char *text = "listen 127.0.0.1:18080\nupstream only\nserver 127.0.0.1:19001\n";
        int rc = st_config(text, cfg, err, sizeof(err));
        st_check(&t, "config: default route added", rc == 0 && cfg->nroutes == 1 &&
                                                  route_match(cfg, "/anything") == 0);
    }
    {
        const char *text = "mode tcp\nlisten 127.0.0.1:17000\nupstream echo\n"
                           "server 127.0.0.1:19001\n";
        int rc = st_config(text, cfg, err, sizeof(err));
        st_check(&t, "config: tcp mode parses", rc == 0 && cfg->mode == MODE_TCP);
        st_check(&t, "config: tcp health protocol auto", cfg->health_protocol == HC_TCP);
    }
    {
        const char *text = "listen 127.0.0.1:8080\nbogus 1\n";
        int rc = st_config(text, cfg, err, sizeof(err));
        st_check(&t, "config: unknown directive rejected", rc == -1);
        st_check(&t, "config: error names the line", strstr(err, "line 2") != NULL);
    }
    {
        static const char *cases[][2] = {
            {"invalid server address", "upstream app\nserver notaport\n"},
            {"weight out of range", "upstream app\nserver 127.0.0.1:9001 weight=0\n"},
            {"route unknown upstream", "upstream app\nserver 127.0.0.1:9001\nroute / nope\n"},
            {"duplicate upstream",
             "upstream app\nserver 127.0.0.1:9001\nupstream app\nserver 127.0.0.1:9002\n"},
            {"empty upstream", "upstream app\n"},
            {"route before upstream", "route / app\nupstream app\nserver 127.0.0.1:9001\n"},
            {"unknown mode", "mode udp\n"},
            {"unknown algorithm", "algorithm fastest\n"},
            {"retries out of range", "retries 42\n"},
            {"server outside upstream", "server 127.0.0.1:9001\n"},
            {"route in tcp mode",
             "upstream app\nserver 127.0.0.1:9001\nroute / app\nmode tcp\n"},
            {"duplicate listen",
             "listen 127.0.0.1:8080\nlisten 127.0.0.1:8081\nupstream a\n"
             "server 127.0.0.1:9001\n"},
            {"unterminated quote", "stats_token \"abc\n"},
            {"unknown upstream option", "upstream app bogus\nserver 127.0.0.1:9001\n"},
            {"invalid listen address",
             "listen notanaddr\nupstream a\nserver 127.0.0.1:9001\n"},
            {"stats_listen same port",
             "listen 127.0.0.1:8080\nupstream a\nserver 127.0.0.1:9001\n"
             "stats_listen 127.0.0.1:8080\n"},
            {"expected status out of range", "health_check_expected_status 700\n"},
            {"upstream without name", "upstream\n"},
            {"unknown health protocol", "health_check_protocol icmp\n"},
            {"bad health path", "health_check_path health\n"},
            {"unknown directive in block", "upstream a\nserver 127.0.0.1:9001\nfoo\n"},
            {"no pools at all", "listen 127.0.0.1:8080\n"},
        };
        size_t k;
        for (k = 0; k < sizeof(cases) / sizeof(cases[0]); k++) {
            char label[160];
            int rc = st_config(cases[k][1], cfg, err, sizeof(err));
            snprintf(label, sizeof(label), "config rejected: %s", cases[k][0]);
            st_check(&t, label, rc == -1);
        }
    }

    /* ---- address parsing ---- */
    {
        char host[64];
        int port = 0;
        st_check(&t, "hostport: host:port",
                 cp_parse_hostport("127.0.0.1:8080", host, sizeof(host), &port) == 0 &&
                     strcmp(host, "127.0.0.1") == 0 && port == 8080);
        st_check(&t, "hostport: bare port",
                 cp_parse_hostport("9090", host, sizeof(host), &port) == 0 && host[0] == 0 &&
                     port == 9090);
        st_check(&t, "hostport: ipv6 bracket",
                 cp_parse_hostport("[::1]:9000", host, sizeof(host), &port) == 0 &&
                     strcmp(host, "::1") == 0 && port == 9000);
        st_check(&t, "hostport: invalid port",
                 cp_parse_hostport("127.0.0.1:99999", host, sizeof(host), &port) == -1);
        st_check(&t, "hostport: invalid text",
                 cp_parse_hostport("nope", host, sizeof(host), &port) == -1);
    }

    /* ---- balancing algorithms ---- */
    {
        const char *text = "upstream two\nserver 127.0.0.1:9001\n"
                           "server 127.0.0.1:9002 weight=2\n";
        int rc = st_config(text, cfg, err, sizeof(err));
        int counts[2] = {0, 0};
        int k;
        int first_seq_ok = (rc == 0);
        for (k = 0; k < 6; k++) {
            int pick = balance_select(cfg, 0, (const unsigned char *)0);
            if (pick < 0 || pick > 1) {
                first_seq_ok = 0;
                break;
            }
            counts[pick]++;
        }
        st_check(&t, "balance: weighted round-robin picks 2:1 distribution",
                 first_seq_ok && counts[0] == 2 && counts[1] == 4);
    }
    {
        const char *text = "algorithm least_connections\nupstream three\n"
                           "server 127.0.0.1:9001\n"
                           "server 127.0.0.1:9002\nserver 127.0.0.1:9003\n";
        int rc = st_config(text, cfg, err, sizeof(err));
        int p1, p2, p3;
        st_check(&t, "balance: least-connections config", rc == 0);
        cfg->servers[0].st.active = 5;
        cfg->servers[1].st.active = 2;
        cfg->servers[2].st.active = 2;
        cfg->pools[0].rr_cursor = 0;
        p1 = balance_select(cfg, 0, (const unsigned char *)0);
        p2 = balance_select(cfg, 0, (const unsigned char *)0);
        st_check(&t, "balance: least-connections picks lowest active", p1 == 1);
        st_check(&t, "balance: least-connections tie-break rotates", p2 == 2);
        cfg->servers[2].st.active = 0;
        cfg->pools[0].rr_cursor = 0;
        p3 = balance_select(cfg, 0, (const unsigned char *)0);
        st_check(&t, "balance: least-connections picks zero active", p3 == 2);
        st_check(&t, "balance: global algorithm applied",
                 balance_pool_algorithm(cfg, 0) == ALGO_LEAST_CONNECTIONS);
    }
    {
        const char *text = "upstream two\nserver 127.0.0.1:9001\nserver 127.0.0.1:9002\n";
        unsigned char excl[MAX_SERVERS];
        int pick;
        st_check(&t, "balance: config", st_config(text, cfg, err, sizeof(err)) == 0);
        memset(excl, 0, sizeof(excl));
        excl[0] = 1;
        pick = balance_select(cfg, 0, excl);
        st_check(&t, "balance: excluded server skipped", pick == 1);
        excl[1] = 1;
        st_check(&t, "balance: all excluded returns -1",
                 balance_select(cfg, 0, excl) == -1);
        memset(excl, 0, sizeof(excl));
        cfg->servers[0].healthy = 0;
        pick = balance_select(cfg, 0, excl);
        st_check(&t, "balance: unhealthy server skipped", pick == 1);
        cfg->servers[1].healthy = 0;
        pick = balance_select(cfg, 0, excl);
        st_check(&t, "balance: fail_open uses unhealthy servers", pick >= 0);
        cfg->fail_open = 0;
        st_check(&t, "balance: fail_open=false returns -1",
                 balance_select(cfg, 0, excl) == -1);
    }
    {
        const char *text = "upstream three\nserver 127.0.0.1:9001\n"
                           "server 127.0.0.1:9002\nserver 127.0.0.1:9003\n";
        st_check(&t, "health: config", st_config(text, cfg, err, sizeof(err)) == 0);
        cfg->healthy_threshold = 2;
        cfg->unhealthy_threshold = 2;
        st_check(&t, "health: starts healthy", cfg->servers[0].healthy == 1);
        st_check(&t, "health: one failure keeps healthy",
                 health_apply_check(cfg, 0, 0) == 0 && cfg->servers[0].healthy == 1);
        st_check(&t, "health: second failure marks unhealthy",
                 health_apply_check(cfg, 0, 0) == -1 && cfg->servers[0].healthy == 0);
        st_check(&t, "health: one success stays unhealthy",
                 health_apply_check(cfg, 0, 1) == 0 && cfg->servers[0].healthy == 0);
        st_check(&t, "health: second success marks healthy",
                 health_apply_check(cfg, 0, 1) == 1 && cfg->servers[0].healthy == 1);
        st_check(&t, "health: checks counted",
                 cfg->servers[0].st.health_checks == 4 &&
                     cfg->servers[0].st.health_failures == 2);
    }

    /* ---- routing ---- */
    {
        const char *text = "upstream a\nserver 127.0.0.1:9001\n"
                           "upstream b\nserver 127.0.0.1:9002\n"
                           "upstream c\nserver 127.0.0.1:9003\n"
                           "route / a\nroute /api/ b\nroute /api/v2/ c\n";
        st_check(&t, "route: config", st_config(text, cfg, err, sizeof(err)) == 0);
        st_check(&t, "route: longest prefix /api/v2/", route_match(cfg, "/api/v2/x") == 2);
        st_check(&t, "route: prefix /api/", route_match(cfg, "/api/x") == 1);
        st_check(&t, "route: fallback /", route_match(cfg, "/other") == 0);
        st_check(&t, "route: /api without slash matches /",
                 route_match(cfg, "/api") == 0);
    }

    /* ---- HTTP request parsing ---- */
    {
        HttpReq req;
        int st = 0;
        int rc;
        memset(&req, 0, sizeof(req));
        rc = st_parse_req_text(&req,
                                   "GET /hello?x=1&y=2 HTTP/1.1\r\nHost: example.com\r\n"
                                   "User-Agent: selftest\r\n\r\n",
                                   &st);
        st_check(&t, "http: valid GET parses", rc == 0 && st == 200);
        st_check(&t, "http: method parsed", strcmp(req.method, "GET") == 0);
        st_check(&t, "http: path and query split",
                 strcmp(req.path, "/hello") == 0 && strcmp(req.query, "x=1&y=2") == 0);
        st_check(&t, "http: host captured",
                 req.has_host && strcmp(req.host_value, "example.com") == 0);
        st_check(&t, "http: keepalive default", req.keepalive == 1);
        st_check(&t, "http: header lookup", http_header_get(req.headers, req.nheaders,
                                                           "user-agent") != NULL);
        http_req_reset(&req);

        rc = st_parse_req_text(&req,
                               "POST /submit HTTP/1.1\r\nHost: h\r\nContent-Length: 5\r\n\r\n",
                               &st);
        st_check(&t, "http: content-length parsed", rc == 0 && req.content_length == 5);
        http_req_reset(&req);

        rc = st_parse_req_text(&req,
                               "PUT /up HTTP/1.1\r\nHost: h\r\nTransfer-Encoding: chunked\r\n\r\n",
                               &st);
        st_check(&t, "http: chunked request detected", rc == 0 && req.chunked == 1 &&
                                                       req.content_length == -1);
        http_req_reset(&req);

        rc = st_parse_req_text(&req, "GET / HTTP/1.0\r\n\r\n", &st);
        st_check(&t, "http: HTTP/1.0 without host accepted",
                 rc == 0 && req.keepalive == 0 && strcmp(req.version, "HTTP/1.0") == 0);
        http_req_reset(&req);

        rc = st_parse_req_text(&req, "GET / HTTP/1.1\r\nUser-Agent: x\r\n\r\n", &st);
        st_check(&t, "http: HTTP/1.1 without host rejected", rc == -1 && st == 400);
        http_req_reset(&req);

        rc = st_parse_req_text(&req, "GET / HTTP/2.0\r\nHost: h\r\n\r\n", &st);
        st_check(&t, "http: HTTP/2.0 version rejected with 505", rc == -1 && st == 505);
        http_req_reset(&req);

        rc = st_parse_req_text(&req,
                               "POST / HTTP/1.1\r\nHost: h\r\nContent-Length: abc\r\n\r\n", &st);
        st_check(&t, "http: bad content-length rejected", rc == -1 && st == 400);
        http_req_reset(&req);

        rc = st_parse_req_text(&req,
                               "POST / HTTP/1.1\r\nHost: h\r\nContent-Length: 3\r\n"
                               "Transfer-Encoding: chunked\r\n\r\n",
                               &st);
        st_check(&t, "http: CL + TE rejected", rc == -1 && st == 400);
        http_req_reset(&req);

        rc = st_parse_req_text(&req,
                               "POST / HTTP/1.1\r\nHost: h\r\nTransfer-Encoding: gzip\r\n\r\n",
                               &st);
        st_check(&t, "http: unsupported transfer-encoding 501", rc == -1 && st == 501);
        http_req_reset(&req);

        rc = st_parse_req_text(&req,
                               "POST / HTTP/1.1\r\nHost: h\r\nContent-Length: 1\r\n"
                               "Content-Length: 2\r\n\r\n",
                               &st);
        st_check(&t, "http: duplicate content-length rejected", rc == -1 && st == 400);
        http_req_reset(&req);

        rc = st_parse_req_text(&req, "GET / HTTP/1.1\r\nHost: a\r\nHost: b\r\n\r\n", &st);
        st_check(&t, "http: duplicate host rejected", rc == -1 && st == 400);
        http_req_reset(&req);

        rc = st_parse_req_text(&req, "GET / HTTP/1.1\r\nHost: h\r\nBadHeader\r\n\r\n", &st);
        st_check(&t, "http: header without colon rejected", rc == -1 && st == 400);
        http_req_reset(&req);

        rc = st_parse_req_text(&req,
                               "GET / HTTP/1.1\r\nHost: h\r\nX-Folded: a\r\n b\r\n\r\n", &st);
        st_check(&t, "http: obsolete folding rejected", rc == -1 && st == 400);
        http_req_reset(&req);

        rc = st_parse_req_text(&req,
                               "GET / HTTP/1.1\r\nHost: h\r\nConnection: close\r\n\r\n", &st);
        st_check(&t, "http: connection close honoured", rc == 0 && req.keepalive == 0);
        http_req_reset(&req);

        rc = st_parse_req_text(&req,
                               "POST /x HTTP/1.1\r\nHost: h\r\nContent-Length: 1\r\n"
                               "Expect: 100-continue\r\n\r\n",
                               &st);
        st_check(&t, "http: expect 100-continue detected",
                 rc == 0 && req.expect_continue == 1);
        http_req_reset(&req);

        rc = st_parse_req_text(&req,
                               "GET http://example.com/abs/path?q=1 HTTP/1.1\r\nHost: h\r\n\r\n",
                               &st);
        st_check(&t, "http: absolute-form target rewritten",
                 rc == 0 && strcmp(req.path, "/abs/path") == 0 &&
                     strcmp(req.query, "q=1") == 0);
        http_req_reset(&req);
    }

    /* ---- chunked decoding ---- */
    {
        ChunkDec dec;
        Buf out;
        int st = 0;
        size_t used = 0;
        int r;
        buf_init(&out);
        chunk_dec_init(&dec);
        r = chunk_decode(&dec, "5\r\nhello\r\n0\r\n\r\n", 15, &used, &out, -1, &st);
        st_check(&t, "chunk: single chunk decoded",
                 r == 1 && out.len == 5 && memcmp(out.data, "hello", 5) == 0 && used == 15);
        buf_reset(&out);
        chunk_dec_init(&dec);
        r = chunk_decode(&dec,
                         "5;ext=1\r\nhello\r\n6\r\n world\r\n0\r\nX-Trailer: yes\r\n\r\n", 48,
                         &used, &out, -1, &st);
        st_check(&t, "chunk: extensions and trailers",
                 r == 1 && out.len == 11 && memcmp(out.data, "hello world", 11) == 0);
        buf_reset(&out);
        chunk_dec_init(&dec);
        r = chunk_decode(&dec, "zz\r\n", 4, &used, &out, -1, &st);
        st_check(&t, "chunk: bad size rejected", r == -1 && st == 400);
        buf_reset(&out);
        chunk_dec_init(&dec);
        r = chunk_decode(&dec, "5\r\nhello", 8, &used, &out, -1, &st);
        st_check(&t, "chunk: partial feed needs more", r == 0 && out.len == 5);
        r = chunk_decode(&dec, "\r\n0\r\n\r\n", 7, &used, &out, -1, &st);
        st_check(&t, "chunk: continued feed completes", r == 1 && out.len == 5);
        buf_reset(&out);
        chunk_dec_init(&dec);
        r = chunk_decode(&dec, "5\r\nhello\r\n0\r\n\r\n", 15, &used, &out, 3, &st);
        st_check(&t, "chunk: max_out enforced", r == -1 && st == 413);
        chunk_dec_init(&dec);
        r = chunk_decode(&dec, "1\r\na\r\n0\r\n\r\n", 11, &used, nullptr, -1, &st);
        st_check(&t, "chunk: scan mode detects end", r == 1 && used == 11);
        buf_free(&out);
    }

    /* ---- request rewriting ---- */
    {
        HttpReq req;
        Buf body, out;
        int st = 0;
        int rc;
        memset(&req, 0, sizeof(req));
        buf_init(&body);
        buf_init(&out);
        buf_append(&body, "hi", 2);
        rc = st_parse_req_text(&req,
                               "POST /submit?x=1 HTTP/1.1\r\nHost: example.com\r\n"
                               "X-Custom: yes\r\nConnection: keep-alive\r\n"
                               "Content-Length: 2\r\n\r\n",
                               &st);
        st_check(&t, "rewrite: request parsed", rc == 0);
        http_build_upstream_request(&out, &req, &body, "127.0.0.1", 1, "127.0.0.1:9001", 0);
        st_check(&t, "rewrite: request line keeps query",
                 strncmp(out.data, "POST /submit?x=1 HTTP/1.1\r\n", 27) == 0);
        st_check(&t, "rewrite: host preserved", st_contains(&out, "\r\nHost: example.com\r\n"));
        st_check(&t, "rewrite: custom header kept", st_contains(&out, "X-Custom: yes\r\n"));
        st_check(&t, "rewrite: content-length set", st_contains(&out, "Content-Length: 2\r\n"));
        st_check(&t, "rewrite: x-forwarded-for added",
                 st_contains(&out, "X-Forwarded-For: 127.0.0.1\r\n"));
        st_check(&t, "rewrite: via added", st_contains(&out, "Via: 1.1 chaproxy\r\n"));
        st_check(&t, "rewrite: connection close to upstream",
                 st_contains(&out, "Connection: close\r\n") &&
                     !st_contains(&out, "Connection: keep-alive"));
        st_check(&t, "rewrite: body appended", out.len >= 2 &&
                                                   memcmp(out.data + out.len - 2, "hi", 2) == 0);
        http_build_upstream_request(&out, &req, &body, "10.0.0.7", 0, "127.0.0.1:9001", 0);
        st_check(&t, "rewrite: preserve_host=false rewrites host",
                 st_contains(&out, "\r\nHost: 127.0.0.1:9001\r\n") &&
                     !st_contains(&out, "\r\nHost: example.com\r\n"));
        http_req_reset(&req);
        buf_free(&body);
        buf_free(&out);
    }

    /* ---- response rewriting ---- */
    {
        HttpResp resp;
        RespFraming fr;
        Buf out;
        int rc;
        memset(&resp, 0, sizeof(resp));
        buf_init(&out);
        rc = st_parse_resp_text(&resp,
                                "HTTP/1.1 200 OK\r\nContent-Length: 5\r\n"
                                "Connection: close\r\nX-A: 1\r\n\r\n");
        st_check(&t, "response: parsed", rc == 0 && resp.status == 200 &&
                                             resp.content_length == 5);
        http_build_client_response_head(&out, &resp, "GET", 1, 1, 15000, "127.0.0.1:9001", 1,
                                        &fr);
        st_check(&t, "response: length framing", fr.mode == RF_LENGTH && fr.remaining == 5);
        st_check(&t, "response: keep-alive kept", fr.keepalive == 1 &&
                                                      st_contains(&out, "Connection: keep-alive"));
        st_check(&t, "response: hop headers dropped",
                 !st_contains(&out, "Connection: close") && st_contains(&out, "X-A: 1\r\n"));
        st_check(&t, "response: upstream label added",
                 st_contains(&out, "X-Chaproxy-Upstream: 127.0.0.1:9001\r\n") &&
                     st_contains(&out, "X-Chaproxy-Attempts: 1\r\n"));
        http_resp_reset(&resp);

        rc = st_parse_resp_text(&resp, "HTTP/1.1 200 OK\r\n\r\n");
        http_build_client_response_head(&out, &resp, "GET", 1, 1, 15000, "u", 1, &fr);
        st_check(&t, "response: no length falls back to close",
                 rc == 0 && fr.mode == RF_CLOSE && fr.keepalive == 0 &&
                     st_contains(&out, "Connection: close"));
        http_resp_reset(&resp);

        rc = st_parse_resp_text(&resp,
                                "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n");
        http_build_client_response_head(&out, &resp, "GET", 1, 1, 15000, "u", 1, &fr);
        st_check(&t, "response: chunked framing", rc == 0 && fr.mode == RF_CHUNKED);
        http_resp_reset(&resp);

        rc = st_parse_resp_text(&resp, "HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\n");
        http_build_client_response_head(&out, &resp, "HEAD", 1, 1, 15000, "u", 1, &fr);
        st_check(&t, "response: HEAD has no body", rc == 0 && fr.mode == RF_NONE);
        http_resp_reset(&resp);

        rc = st_parse_resp_text(&resp, "HTTP/1.1 204 No Content\r\n\r\n");
        http_build_client_response_head(&out, &resp, "GET", 1, 1, 15000, "u", 1, &fr);
        st_check(&t, "response: 204 has no body", rc == 0 && fr.mode == RF_NONE);
        http_resp_reset(&resp);

        rc = st_parse_resp_text(&resp, "HTTP/1.1 500 Internal Server Error\r\n"
                                       "Content-Length: 0\r\n\r\n");
        http_build_client_response_head(&out, &resp, "POST", 0, 1, 15000, "u", 2, &fr);
        st_check(&t, "response: client close honoured",
                 rc == 0 && fr.mode == RF_LENGTH && fr.keepalive == 0);
        http_resp_reset(&resp);

        rc = st_parse_resp_text(&resp, "garbage\r\n\r\n");
        st_check(&t, "response: malformed rejected", rc == -1);
        http_resp_reset(&resp);
        buf_free(&out);
    }

    /* ---- stats rendering ---- */
    {
        const char *text = "listen 127.0.0.1:18080\nupstream app\nserver 127.0.0.1:9001\n";
        Buf out;
        GlobalStats g;
        int rc = st_config(text, cfg, err, sizeof(err));
        memset(&g, 0, sizeof(g));
        g.requests_total = 7;
        g.succeeded = 6;
        g.failed = 1;
        g.status_2xx = 6;
        g.status_5xx = 1;
        buf_init(&out);
        stats_render_json(cfg, &g, 1000, 3000, &out);
        st_check(&t, "stats: json renders", rc == 0 && st_contains(&out, "\"mode\": \"http\"") &&
                                                st_contains(&out, "\"requests\": {\"total\": 7") &&
                                                st_contains(&out, "\"address\": \"127.0.0.1:9001\"") &&
                                                st_contains(&out, "\"healthy\": true"));
        stats_render_prometheus(cfg, &g, 1000, 3000, &out);
        st_check(&t, "stats: prometheus renders",
                 st_contains(&out, "chaproxy_requests_total 7") &&
                     st_contains(&out,
                                 "chaproxy_server_healthy{pool=\"app\",server=\"127.0.0.1:9001\"} 1"));
        stats_render_text(cfg, &g, 1000, 3000, &out);
        st_check(&t, "stats: text renders",
                 st_contains(&out, "pool app") && st_contains(&out, "server 127.0.0.1:9001"));
        buf_free(&out);
    }

    free(cfg);
    g_log_stderr_ready = 1;
    printf("selftest: %d checks, %d passed, %d failed\n", t.checks, t.pass, t.fail);
    if (t.fail == 0)
        printf("selftest: OK\n");
    else
        printf("selftest: FAILED\n");
    return t.fail == 0 ? 0 : 1;
}

/* ------------------------------------------------------------------ */
/* CLI                                                                 */
/* ------------------------------------------------------------------ */

static const char *CHAPROXY_USAGE =
    "chaproxy " CHAPROXY_VERSION " - HTTP + TCP load balancer in Modern C+\n"
    "\n"
    "Usage:\n"
    "  chaproxy --config <file> [--verbose|--quiet]   start the load balancer\n"
    "  chaproxy --config <file> --check               validate the config and exit\n"
    "  chaproxy --selftest                            run built-in self tests\n"
    "  chaproxy --version                             print version and exit\n"
    "  chaproxy --help                                show this help\n"
    "\n"
    "Options:\n"
    "  -c, --config <file>   configuration file (directive list in the README)\n"
    "      --check           parse and validate the config, then exit (0 ok, 2 error)\n"
    "      --selftest        run parser / balancer / health / rewrite checks in-process\n"
    "  -v, --verbose         log every request and upstream attempt\n"
    "  -q, --quiet           log errors only\n"
    "  -V, --version         print version\n"
    "  -h, --help            show this help\n"
    "\n"
    "Signals:\n"
    "  SIGINT / SIGTERM      graceful shutdown (exit 0)\n"
    "\n"
    "Stats endpoints (admin listener and in-band stats path):\n"
    "  GET /stats  /stats.json  /metrics  /health\n";

int main(int argc, char **argv) {
    const char *config_path = nullptr;
    int check_only = 0;
    int selftest = 0;
    int verbose = 0;
    int quiet = 0;
    int i;
    static Proxy proxy;
    char err[512];

    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--help") == 0 || strcmp(a, "-h") == 0) {
            fputs(CHAPROXY_USAGE, stdout);
            return 0;
        } else if (strcmp(a, "--version") == 0 || strcmp(a, "-V") == 0) {
            printf("chaproxy %s (C+ 0.3.3-alpha, Modern C+)\n", CHAPROXY_VERSION);
            return 0;
        } else if (strcmp(a, "--selftest") == 0) {
            selftest = 1;
        } else if (strcmp(a, "--check") == 0) {
            check_only = 1;
        } else if (strcmp(a, "--verbose") == 0 || strcmp(a, "-v") == 0) {
            verbose = 1;
        } else if (strcmp(a, "--quiet") == 0 || strcmp(a, "-q") == 0) {
            quiet = 1;
        } else if (strcmp(a, "--config") == 0 || strcmp(a, "-c") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "chaproxy: --config requires a file path\n");
                return 2;
            }
            config_path = argv[++i];
        } else if (strncmp(a, "--config=", 9) == 0) {
            config_path = a + 9;
        } else {
            fprintf(stderr, "chaproxy: unknown option '%s'\nTry 'chaproxy --help'.\n", a);
            return 2;
        }
    }
    if (selftest)
        return run_selftest();
    if (!config_path) {
        fprintf(stderr, "chaproxy: missing --config <file>\nTry 'chaproxy --help'.\n");
        return 2;
    }
    memset(&proxy, 0, sizeof(proxy));
    cfg_defaults(&proxy.cfg);
    if (config_load_file(&proxy.cfg, config_path, err, sizeof(err)) != 0) {
        fprintf(stderr, "chaproxy: config error: %s\n", err);
        return 2;
    }
    if (verbose)
        g_log_level = 2;
    if (quiet)
        g_log_level = 0;
    proxy.cfg.log_level = g_log_level;
    if (check_only) {
        printf("config OK: listen=%s mode=%s algorithm=%s pools=%d servers=%d routes=%d "
               "retries=%d stats_listen=%s stats_path=%s\n",
               proxy.cfg.listen_label, cfg_mode_name(proxy.cfg.mode),
               cfg_algo_name(proxy.cfg.algorithm), proxy.cfg.npools, proxy.cfg.nservers,
               proxy.cfg.nroutes, proxy.cfg.retries,
               proxy.cfg.stats_port > 0 ? proxy.cfg.stats_label : "off",
               proxy.cfg.stats_path[0] ? proxy.cfg.stats_path : "off");
        return 0;
    }
    return run_proxy(&proxy);
}
