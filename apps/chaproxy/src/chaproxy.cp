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
 *
 * The server is a set of C+ classes: Proxy owns the event loop and all
 * request/response logic, Conn owns one client connection, Probe owns one
 * health check, PollMap builds the poll() table, Selftest is the built-in
 * test suite and Cli parses the command line.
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

struct Proxy;

/* ------------------------------------------------------------------ */
/* One client connection                                               */
/* ------------------------------------------------------------------ */

class Conn {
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

  public:
    Conn();
    void init(void);
    void close_upstream(void);
    void reset_request(void);
    int query_token_ok(const char *token);
    short client_poll_events(void);
    short upstream_poll_events(void);
};

Conn::Conn() {
    this->state = CS_FREE;
    this->fd = -1;
    this->upstream_fd = -1;
    this->is_admin = 0;
    this->slot = 0;
    this->deadline_ms = 0;
    this->last_activity_ms = 0;
    this->peer[0] = 0;
    this->out_sent = 0;
    this->req_parsed = 0;
    this->body_chunked = 0;
    this->body_expected = -1;
    this->body_done = 0;
    this->req_keepalive = 0;
    this->req_sent_100 = 0;
    this->req_start_us = 0;
    this->pool_idx = -1;
    this->server_idx = -1;
    this->attempt_no = 0;
    memset(this->attempted, 0, sizeof(this->attempted));
    this->active_counted = 0;
    this->attempt_start_us = 0;
    this->ureq_sent = 0;
    this->resp_parsed = 0;
    this->resp_framing = RF_NONE;
    this->resp_remaining = 0;
    this->resp_complete = 0;
    this->resp_framing_error = 0;
    this->resp_keepalive = 0;
    this->resp_upstream_close = 0;
    this->resp_extra = 0;
    this->attempt_reused = 0;
    this->c2u_sent = 0;
    this->u2c_sent = 0;
    this->client_eof = 0;
    this->upstream_eof = 0;
    this->shut_wr_sent = 0;
    this->shut_rd_sent = 0;
    this->tcp_aborted = 0;
    this->tcp_counted_ok = 0;
}

/* Reset a connection slot to its initial free state. */
void Conn::init(void) {
    this->state = CS_FREE;
    this->fd = -1;
    this->upstream_fd = -1;
    this->is_admin = 0;
    this->slot = 0;
    this->deadline_ms = 0;
    this->last_activity_ms = 0;
    this->peer[0] = 0;
    this->in.reset();
    this->out.reset();
    this->out_sent = 0;
    this->req_parsed = 0;
    this->req.reset();
    this->body_chunked = 0;
    this->body_dec.init();
    this->body.reset();
    this->body_expected = -1;
    this->body_done = 0;
    this->req_keepalive = 0;
    this->req_sent_100 = 0;
    this->req_start_us = 0;
    this->pool_idx = -1;
    this->server_idx = -1;
    this->attempt_no = 0;
    memset(this->attempted, 0, sizeof(this->attempted));
    this->active_counted = 0;
    this->attempt_start_us = 0;
    this->ureq.reset();
    this->ureq_sent = 0;
    this->up_buf.reset();
    this->resp_parsed = 0;
    this->resp.reset();
    this->resp_framing = RF_NONE;
    this->resp_remaining = 0;
    this->resp_dec.init();
    this->resp_complete = 0;
    this->resp_framing_error = 0;
    this->resp_keepalive = 0;
    this->resp_upstream_close = 0;
    this->resp_extra = 0;
    this->attempt_reused = 0;
    this->c2u.reset();
    this->c2u_sent = 0;
    this->u2c.reset();
    this->u2c_sent = 0;
    this->client_eof = 0;
    this->upstream_eof = 0;
    this->shut_wr_sent = 0;
    this->shut_rd_sent = 0;
    this->tcp_aborted = 0;
    this->tcp_counted_ok = 0;
}

void Conn::close_upstream(void) {
    if (this->upstream_fd >= 0) {
        close(this->upstream_fd);
        this->upstream_fd = -1;
    }
}

void Conn::reset_request(void) {
    this->req.reset();
    this->resp.reset();
    this->body.reset();
    this->ureq.reset();
    this->up_buf.reset();
    this->req_parsed = 0;
    this->body_chunked = 0;
    this->body_dec.init();
    this->body_expected = -1;
    this->body_done = 0;
    this->req_keepalive = 0;
    this->req_sent_100 = 0;
    this->pool_idx = -1;
    this->server_idx = -1;
    this->attempt_no = 0;
    memset(this->attempted, 0, sizeof(this->attempted));
    this->active_counted = 0;
    this->ureq_sent = 0;
    this->resp_parsed = 0;
    this->resp_framing = RF_NONE;
    this->resp_remaining = 0;
    this->resp_dec.init();
    this->resp_complete = 0;
    this->resp_framing_error = 0;
    this->resp_keepalive = 0;
    this->resp_upstream_close = 0;
    this->resp_extra = 0;
    this->attempt_reused = 0;
}

int Conn::query_token_ok(const char *token) {
    const char *q = this->req.query;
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

short Conn::client_poll_events(void) {
    short ev = 0;
    switch (this->state) {
    case CS_HTTP_READ:
        if (this->in.len < IN_HIGH_WATER)
            ev |= POLLIN;
        if (this->out.len > this->out_sent)
            ev |= POLLOUT;
        break;
    case CS_ADMIN_READ:
        if (this->in.len < IN_HIGH_WATER)
            ev |= POLLIN;
        if (this->out.len > this->out_sent)
            ev |= POLLOUT;
        break;
    case CS_HTTP_RESP:
    case CS_HTTP_STREAM:
        if (this->out.len > this->out_sent)
            ev |= POLLOUT;
        break;
    case CS_TCP_RELAY:
        if (!this->client_eof && this->c2u.len - this->c2u_sent < OUT_HIGH_WATER)
            ev |= POLLIN;
        if (this->u2c.len > this->u2c_sent)
            ev |= POLLOUT;
        break;
    case CS_DRAIN_CLOSE:
        ev |= POLLOUT;
        break;
    default:
        break;
    }
    return ev;
}

short Conn::upstream_poll_events(void) {
    short ev = 0;
    switch (this->state) {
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
        if (this->out.len - this->out_sent < OUT_HIGH_WATER)
            ev |= POLLIN;
        break;
    case CS_TCP_RELAY:
        if (!this->upstream_eof && this->u2c.len - this->u2c_sent < OUT_HIGH_WATER)
            ev |= POLLIN;
        if (this->c2u.len > this->c2u_sent)
            ev |= POLLOUT;
        break;
    default:
        break;
    }
    return ev;
}

/* ------------------------------------------------------------------ */
/* One active health probe                                             */
/* ------------------------------------------------------------------ */

class Probe {
    int server_idx;
    int fd;
    int phase; /* 0 idle, 1 connecting, 2 sending, 3 reading */
    long long deadline_ms;
    Buf out;
    size_t sent;
    Buf in;

  public:
    Probe();
    void init(int idx);
    short poll_events(void);
    void start(struct Proxy *p, long long now);
    void finish(struct Proxy *p, int ok);
    void try_send(struct Proxy *p);
    void evaluate(struct Proxy *p, int eof);
    void read_in(struct Proxy *p);
    void connected(struct Proxy *p);
    void handle(struct Proxy *p, short rev);
};

/* ------------------------------------------------------------------ */
/* poll() table                                                        */
/* ------------------------------------------------------------------ */

class PollMap {
    struct pollfd *pfds;
    int *kinds;
    int *refs;
    int cap;

  public:
    PollMap() {
        this->pfds = nullptr;
        this->kinds = nullptr;
        this->refs = nullptr;
        this->cap = 0;
    }

    int init(int capacity) {
        this->cap = capacity;
        this->pfds = (struct pollfd *)stdlib_calloc((size_t)capacity, sizeof(struct pollfd));
        this->kinds = (int *)stdlib_calloc((size_t)capacity, sizeof(int));
        this->refs = (int *)stdlib_calloc((size_t)capacity, sizeof(int));
        if (!this->pfds || !this->kinds || !this->refs)
            return -1;
        return 0;
    }

    void drop(void) {
        if (this->pfds)
            stdlib_release(this->pfds);
        if (this->kinds)
            stdlib_release(this->kinds);
        if (this->refs)
            stdlib_release(this->refs);
        this->pfds = nullptr;
        this->kinds = nullptr;
        this->refs = nullptr;
        this->cap = 0;
    }

    void set(int idx, int fd, short events, short revents, int kind, int ref) {
        this->pfds[idx].fd = fd;
        this->pfds[idx].events = events;
        this->pfds[idx].revents = revents;
        this->kinds[idx] = kind;
        this->refs[idx] = ref;
    }
};

/* ------------------------------------------------------------------ */
/* Proxy: configuration, counters, event loop and request handling     */
/* ------------------------------------------------------------------ */

class Proxy {
    Config cfg;
    GlobalStats stats;
    long long start_ms;
    int listen_fd;
    int stats_fd;
    Conn *conns;
    int max_conns;
    Probe probes[MAX_SERVERS];

  public:
    Proxy();

    void add_status(int status);
    int retry_allowed(Conn *c);

    void release_attempt(Conn *c, int failed);
    void close_conn(Conn *c);
    void queue_response(Conn *c, int status, const char *content_type, const char *body,
                        size_t body_len, int keepalive);
    void send_error(Conn *c, int status, const char *msg, int count_upstream_error);

    int start_attempt(Conn *c);
    int begin_request(Conn *c);
    void fail_attempt(Conn *c, int status, const char *msg, int allow_retry);
    int try_send_upstream(Conn *c);
    void upstream_connected(Conn *c);
    void process_body_bytes(Conn *c, const char *data, size_t len);
    void abort_stream(Conn *c);
    void complete(Conn *c);
    void process_response_head(Conn *c);
    void read_response_head(Conn *c);
    void stream_upstream(Conn *c);

    int stats_authorized(Conn *c);
    int stats_serve(Conn *c, Buf *body, const char **ctype);
    void serve_stats_inband(Conn *c);
    void on_client_data(Conn *c);

    int tcp_start_attempt(Conn *c);
    void tcp_begin_or_close(Conn *c);
    void tcp_attempt_failed(Conn *c);
    void tcp_connected(Conn *c);
    void tcp_relay_pump(Conn *c, short client_rev, short upstream_rev);

    int flush_out(Conn *c);
    void read_client(Conn *c, short rev);
    void handle_events(Conn *c, short crev, short urev);
    void on_timeout(Conn *c);
    void admin_process(Conn *c);

    int open_listener(struct sockaddr_in *addr, const char *label);
    void describe_peer(int fd, char *out, size_t cap);
    Conn *conn_alloc(int fd, int is_admin);
    void accept_clients(int lfd, int is_admin);
    int run(void);
};

Probe::Probe() {
    this->server_idx = 0;
    this->fd = -1;
    this->phase = 0;
    this->deadline_ms = 0;
    this->sent = 0;
}

void Probe::init(int idx) {
    this->server_idx = idx;
    this->fd = -1;
    this->phase = 0;
    this->deadline_ms = 0;
    this->sent = 0;
    this->out.reset();
    this->in.reset();
}

short Probe::poll_events(void) {
    if (this->phase == 1 || this->phase == 2)
        return POLLOUT;
    if (this->phase == 3)
        return POLLIN;
    return 0;
}

void Probe::finish(struct Proxy *p, int ok) {
    int sidx = this->server_idx;
    Server *s = &p->cfg.servers[sidx];
    int change;
    if (this->fd >= 0) {
        close(this->fd);
        this->fd = -1;
    }
    this->phase = 0;
    this->out.reset();
    this->in.reset();
    change = p->cfg.apply_health_check(sidx, ok);
    if (change != 0) {
        Pool *hpool = &p->cfg.pools[s->pool_idx];
        LOG_INFO("health: %s/%s is now %s", hpool->name_cstr(), s->label_cstr(),
                 s->healthy ? "healthy" : "unhealthy");
        if (change < 0)
            s->close_idle();
    }
    s->next_check_ms = p->cfg.health_interval_ms > 0
                           ? cp_now_ms() + p->cfg.health_interval_ms
                           : 0;
}

void Probe::try_send(struct Proxy *p) {
    while (this->sent < this->out.len) {
        ssize_t n = send(this->fd, this->out.data + this->sent, this->out.len - this->sent,
                         cp_send_flags());
        if (n > 0) {
            this->sent += (size_t)n;
        } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            return;
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else {
            this->finish(p, 0);
            return;
        }
    }
    this->phase = 3;
}

void Probe::evaluate(struct Proxy *p, int eof) {
    int ok = 0;
    if (this->in.len >= 12 && strncmp(this->in.data, "HTTP/", 5) == 0) {
        const char *sp = (const char *)memchr(this->in.data, ' ', this->in.len);
        if (sp && sp + 4 <= this->in.data + this->in.len) {
            if (sp[1] >= '1' && sp[1] <= '5' && sp[2] >= '0' && sp[2] <= '9' &&
                sp[3] >= '0' && sp[3] <= '9') {
                int st = (sp[1] - '0') * 100 + (sp[2] - '0') * 10 + (sp[3] - '0');
                int exp = p->cfg.health_expected_status;
                if (exp == 0)
                    ok = st >= 200 && st < 300;
                else
                    ok = st == exp;
                this->finish(p, ok);
                return;
            }
        }
    }
    if (eof)
        this->finish(p, 0);
}

void Probe::read_in(struct Proxy *p) {
    char tmp[1024];
    for (;;) {
        ssize_t n = recv(this->fd, tmp, sizeof(tmp), 0);
        if (n > 0) {
            this->in.append(tmp, (size_t)n);
            if (this->in.len >= 12) {
                this->evaluate(p, 0);
                return;
            }
            if (this->in.len > 8192) {
                this->finish(p, 0);
                return;
            }
        } else if (n == 0) {
            this->evaluate(p, 1);
            return;
        } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
            return;
        } else if (errno == EINTR) {
            continue;
        } else {
            this->finish(p, 0);
            return;
        }
    }
}

void Probe::connected(struct Proxy *p) {
    if (p->cfg.health_protocol == HC_TCP) {
        this->finish(p, 1);
        return;
    }
    this->phase = 2;
    this->try_send(p);
}

void Probe::start(struct Proxy *p, long long now) {
    Server *s = &p->cfg.servers[this->server_idx];
    int fd;
    int rc;
    this->fd = -1;
    this->sent = 0;
    this->out.reset();
    this->in.reset();
    fd = socket(s->addr.ss_family, SOCK_STREAM, 0);
    if (fd < 0) {
        this->finish(p, 0);
        return;
    }
    cp_set_nonblock(fd);
    cp_suppress_sigpipe(fd);
    this->fd = fd;
    rc = connect(fd, (struct sockaddr *)&s->addr, s->addr_len);
    if (rc != 0 && errno != EINPROGRESS) {
        this->finish(p, 0);
        return;
    }
    this->deadline_ms = now + p->cfg.health_timeout_ms;
    if (p->cfg.health_protocol == HC_HTTP) {
        const char *host = p->cfg.health_host_len() > 0 ? p->cfg.health_host_cstr()
                                                        : s->label_cstr();
        this->out.printfmt("GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: chaproxy-health/%s\r\n"
                           "Accept: */*\r\nConnection: close\r\n\r\n",
                           p->cfg.health_path_cstr(), host, CHAPROXY_VERSION);
    }
    if (rc == 0) {
        this->connected(p);
    } else {
        this->phase = 1;
    }
}

void Probe::handle(struct Proxy *p, short rev) {
    if (this->phase == 1) {
        int soerr = 0;
        socklen_t slen = sizeof(soerr);
        if (getsockopt(this->fd, SOL_SOCKET, SO_ERROR, &soerr, &slen) != 0)
            soerr = errno ? errno : ECONNREFUSED;
        if (soerr == 0)
            this->connected(p);
        else
            this->finish(p, 0);
    } else if (this->phase == 2) {
        this->try_send(p);
    } else if (this->phase == 3) {
        if (rev & (POLLIN | POLLHUP | POLLERR))
            this->read_in(p);
    }
}

static volatile sig_atomic_t g_stop = 0;

static void on_signal(int sig) {
    (void)sig;
    g_stop = 1;
}

static int method_is_idempotent(const char *m) {
    return strcmp(m, "GET") == 0 || strcmp(m, "HEAD") == 0 || strcmp(m, "OPTIONS") == 0 ||
           strcmp(m, "PUT") == 0 || strcmp(m, "DELETE") == 0 || strcmp(m, "TRACE") == 0;
}

Proxy::Proxy() {
    this->cfg.init_defaults();
    this->stats.reset();
    this->start_ms = 0;
    this->listen_fd = -1;
    this->stats_fd = -1;
    this->conns = nullptr;
    this->max_conns = 0;
    for (int i = 0; i < MAX_SERVERS; i++)
        this->probes[i].init(i);
}

void Proxy::add_status(int status) {
    this->stats.add_status(status);
}

int Proxy::retry_allowed(Conn *c) {
    return this->cfg.retry_all_methods || method_is_idempotent(c->req.method);
}

/* Release the in-flight upstream attempt.  `failed` records a server failure. */
void Proxy::release_attempt(Conn *c, int failed) {
    if (c->active_counted && c->pool_idx >= 0 && c->server_idx >= 0) {
        Server *s = &this->cfg.servers[c->server_idx];
        Pool *pool = &this->cfg.pools[c->pool_idx];
        if (s->st.active > 0)
            s->st.active--;
        if (pool->inflight > 0)
            pool->inflight--;
        if (failed)
            s->st.failures++;
        c->active_counted = 0;
    }
    c->close_upstream();
}

void Proxy::close_conn(Conn *c) {
    if (c->state == CS_FREE)
        return;
    if (c->active_counted) {
        /* unexpected close: release accounting without flagging a server error */
        this->release_attempt(c, 0);
    }
    c->close_upstream();
    if (c->fd >= 0) {
        close(c->fd);
        c->fd = -1;
    }
    c->reset_request();
    c->in.reset();
    c->out.reset();
    c->out_sent = 0;
    c->c2u.reset();
    c->c2u_sent = 0;
    c->u2c.reset();
    c->u2c_sent = 0;
    c->client_eof = 0;
    c->upstream_eof = 0;
    c->shut_wr_sent = 0;
    c->shut_rd_sent = 0;
    c->tcp_aborted = 0;
    c->tcp_counted_ok = 0;
    if (this->stats.active_connections > 0)
        this->stats.active_connections--;
    c->is_admin = 0;
    c->state = CS_FREE;
}

/* ------------------------------------------------------------------ */
/* response helpers                                                    */
/* ------------------------------------------------------------------ */

void Proxy::queue_response(Conn *c, int status, const char *content_type, const char *body,
                           size_t body_len, int keepalive) {
    c->out.printfmt("HTTP/1.1 %d %s\r\n", status, http_reason(status));
    c->out.printfmt("Content-Type: %s\r\n", content_type);
    c->out.printfmt("Content-Length: %zu\r\n", body_len);
    c->out.printfmt("X-Chaproxy-Version: %s\r\n", CHAPROXY_VERSION);
    c->out.printfmt("Connection: %s\r\n", keepalive ? "keep-alive" : "close");
    c->out.append_str("\r\n");
    if (body_len > 0 && body)
        c->out.append(body, body_len);
    this->add_status(status);
    if (keepalive)
        c->deadline_ms = cp_now_ms() + this->cfg.idle_timeout_ms;
}

/* Send a proxy-generated error/status response and close the connection. */
void Proxy::send_error(Conn *c, int status, const char *msg, int count_upstream_error) {
    char body[600];
    int n;
    n = snprintf(body, sizeof(body), "%d %s%s%s\n", status, http_reason(status),
                 msg && msg[0] ? ": " : "", msg ? msg : "");
    if (n < 0)
        n = 0;
    if (status >= 400 && status < 500)
        this->stats.client_errors++;
    if (status >= 500) {
        this->stats.failed++;
        if (count_upstream_error)
            this->stats.upstream_errors++;
    }
    this->queue_response(c, status, "text/plain; charset=utf-8", body, (size_t)n, 0);
    c->state = CS_DRAIN_CLOSE;
    c->deadline_ms = cp_now_ms() + this->cfg.idle_timeout_ms;
}

/* ------------------------------------------------------------------ */
/* HTTP upstream attempts                                              */
/* ------------------------------------------------------------------ */

int Proxy::start_attempt(Conn *c) {
    Config *cfg = &this->cfg;
    int sidx;
    Server *s;
    Pool *pool;
    int fd;
    int rc;

    sidx = cfg->select_server(c->pool_idx, c->attempted);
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
        this->stats.retries++;
    }
    s->st.active++;
    pool->inflight++;
    c->active_counted = 1;
    c->attempt_start_us = cp_now_us();

    c->attempt_reused = 0;
    c->ureq.reset();
    c->ureq_sent = 0;
    if (c->req.build_upstream(&c->ureq, &c->body, c->peer, cfg->preserve_host,
                              s->label_cstr(), cfg->upstream_keepalive) != 0)
        return -1;
    c->up_buf.reset();
    c->resp.reset();
    c->resp_parsed = 0;
    c->resp_framing = RF_NONE;
    c->resp_remaining = 0;
    c->resp_complete = 0;
    c->resp_framing_error = 0;
    c->resp_dec.init();

    {
        long long now = cp_now_ms();
        int idle_fd = s->take_idle(now, cfg->idle_timeout_ms);
        if (idle_fd >= 0) {
            int r;
            c->upstream_fd = idle_fd;
            c->attempt_reused = 1;
            c->state = CS_HTTP_SEND;
            c->deadline_ms = now + cfg->response_timeout_ms;
            r = this->try_send_upstream(c);
            if (r == 1) {
                c->state = CS_HTTP_RESP;
            } else if (r < 0) {
                return -1;
            }
            LOG_DEBUG("request %s %s -> %s (attempt %d, reused connection)", c->req.method,
                      c->req.target, s->label_cstr(), c->attempt_no);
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
    LOG_DEBUG("request %s %s -> %s (attempt %d)", c->req.method, c->req.target,
              s->label_cstr(), c->attempt_no);
    return 1;
}

/* Start an attempt, transparently moving past immediate connect errors while
 * the retry budget allows.  Returns 1 when an attempt is in flight. */
int Proxy::begin_request(Conn *c) {
    for (;;) {
        int r = this->start_attempt(c);
        if (r == 1)
            return 1;
        if (r == 0)
            return 0;
        /* r == -1: a server was selected but the connect failed synchronously */
        Server *dbs = c->server_idx >= 0 ? &this->cfg.servers[c->server_idx] : nullptr;
        LOG_DEBUG("connect to %s failed immediately", dbs ? dbs->label_cstr() : "?");
        this->release_attempt(c, 1);
        if (c->attempt_no > this->cfg.retries)
            return 0;
    }
}

void Proxy::fail_attempt(Conn *c, int status, const char *msg, int allow_retry) {
    Config *cfg = &this->cfg;
    int pool_idx = c->pool_idx;
    int prev_server = c->server_idx;
    int was_reused = c->attempt_reused;
    Server *pvs = prev_server >= 0 ? &cfg->servers[prev_server] : nullptr;
    LOG_DEBUG("attempt %d to %s failed: %s", c->attempt_no,
              pvs ? pvs->label_cstr() : "?", msg);
    this->release_attempt(c, 1);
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
        if (this->begin_request(c) == 1)
            return;
    }
    if (pool_idx >= 0)
        cfg->pools[pool_idx].failed++;
    this->send_error(c, status, msg, 1);
}

/* Try to write the buffered upstream request.  Returns 1 when complete. */
int Proxy::try_send_upstream(Conn *c) {
    while (c->ureq_sent < c->ureq.len) {
        ssize_t n = send(c->upstream_fd, c->ureq.data + c->ureq_sent,
                         c->ureq.len - c->ureq_sent, cp_send_flags());
        if (n > 0) {
            c->ureq_sent += (size_t)n;
            this->stats.bytes_upstream_out += (unsigned long long)n;
            if (c->server_idx >= 0) {
                Server *s = &this->cfg.servers[c->server_idx];
                s->st.bytes_in += (unsigned long long)n;
                this->cfg.pools[c->pool_idx].bytes_in += (unsigned long long)n;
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

void Proxy::upstream_connected(Conn *c) {
    int r;
    c->state = CS_HTTP_SEND;
    c->deadline_ms = cp_now_ms() + this->cfg.response_timeout_ms;
    r = this->try_send_upstream(c);
    if (r == 1) {
        c->state = CS_HTTP_RESP;
        c->deadline_ms = cp_now_ms() + this->cfg.response_timeout_ms;
    } else if (r < 0) {
        this->fail_attempt(c, 502, "upstream write failed", this->retry_allowed(c));
    }
}

void Proxy::process_body_bytes(Conn *c, const char *data, size_t len) {
    if (len == 0)
        return;
    if (c->resp_framing == RF_LENGTH) {
        size_t take = len;
        if ((long long)take > c->resp_remaining)
            take = (size_t)c->resp_remaining;
        c->out.append(data, take);
        c->resp_remaining -= (long long)take;
        if (take < len)
            c->resp_extra = 1;
        if (c->resp_remaining <= 0)
            c->resp_complete = 1;
    } else if (c->resp_framing == RF_CHUNKED) {
        size_t used = 0;
        int st = 0;
        int r;
        c->out.append(data, len);
        r = c->resp_dec.decode(data, len, &used, nullptr, -1, &st);
        if (r == 1) {
            c->resp_complete = 1;
            if (used < len)
                c->resp_extra = 1;
        } else if (r < 0) {
            c->resp_framing_error = 1;
        }
    } else if (c->resp_framing == RF_CLOSE) {
        c->out.append(data, len);
    }
}

void Proxy::abort_stream(Conn *c) {
    if (c->pool_idx >= 0)
        this->cfg.pools[c->pool_idx].failed++;
    this->stats.failed++;
    this->stats.upstream_errors++;
    this->release_attempt(c, 1);
    if (c->out.len > c->out_sent) {
        /* deliver the bytes already forwarded for this response, then close:
         * the client sees the response end early and knows it is truncated */
        c->reset_request();
        c->state = CS_DRAIN_CLOSE;
        c->deadline_ms = cp_now_ms() + this->cfg.idle_timeout_ms;
    } else {
        this->close_conn(c);
    }
}

void Proxy::complete(Conn *c) {
    int keep;
    int pool_idx = c->pool_idx;
    int server_idx = c->server_idx;
    int reuse = 0;
    if (this->cfg.upstream_keepalive && c->upstream_fd >= 0 && c->resp_parsed &&
        !c->resp_upstream_close && c->resp_framing != RF_CLOSE && !c->resp_framing_error &&
        !c->resp_extra)
        reuse = 1;
    if (reuse && server_idx >= 0) {
        int fd = c->upstream_fd;
        c->upstream_fd = -1;
        this->release_attempt(c, 0);
        Server *rs = &this->cfg.servers[server_idx];
        rs->put_idle(fd, cp_now_ms(), this->cfg.upstream_keepalive);
    } else {
        this->release_attempt(c, 0);
    }
    if (pool_idx >= 0) {
        this->cfg.pools[pool_idx].succeeded++;
    }
    this->stats.succeeded++;
    keep = c->resp_keepalive && c->req_keepalive && this->cfg.keepalive;
    c->up_buf.reset();
    c->reset_request();
    if (keep) {
        c->state = CS_HTTP_READ;
        c->deadline_ms = cp_now_ms() + this->cfg.idle_timeout_ms;
        if (c->in.len > 0)
            this->on_client_data(c);
    } else {
        c->state = CS_DRAIN_CLOSE;
        c->deadline_ms = cp_now_ms() + this->cfg.idle_timeout_ms;
    }
}

void Proxy::process_response_head(Conn *c) {
    ssize_t hend;
    RespFraming fr = RespFraming();
    Server *s;
    Pool *pool;
    unsigned long long lat;

    hend = http_head_end(c->up_buf.cstr(), c->up_buf.len);
    if (hend < 0)
        return;
    c->resp.reset();
    if (c->resp.set_raw(c->up_buf.data, (size_t)hend) != 0) {
        this->fail_attempt(c, 502, "out of memory parsing response", 0);
        return;
    }
    if (c->resp.parse_head() != 0) {
        this->fail_attempt(c, 502, "malformed upstream response", this->retry_allowed(c));
        return;
    }
    c->resp_parsed = 1;
    {
        const char *uconn = c->resp.header("Connection");
        c->resp_upstream_close = http_header_has_token(uconn, "close") ||
                                 strcmp(c->resp.version, "HTTP/1.0") == 0;
    }

    s = &this->cfg.servers[c->server_idx];
    pool = &this->cfg.pools[c->pool_idx];
    lat = cp_now_us() - c->attempt_start_us;
    s->st.latency_us_sum += lat;
    s->st.latency_count++;
    this->add_status(c->resp.status);
    s->add_status(c->resp.status);

    if (c->resp.build_client_head(&c->out, c->req.method, c->req_keepalive,
                                  this->cfg.keepalive, this->cfg.idle_timeout_ms,
                                  s->label_cstr(), c->attempt_no, &fr) != 0) {
        this->fail_attempt(c, 502, "out of memory building response", 0);
        return;
    }
    c->resp_framing = fr.mode;
    c->resp_remaining = fr.remaining;
    c->resp_keepalive = fr.keepalive;
    c->resp_dec.init();

    if (fr.mode == RF_NONE) {
        if (c->up_buf.len - (size_t)hend > 0)
            c->resp_extra = 1;
        c->resp_complete = 1;
    } else {
        size_t body_len = c->up_buf.len - (size_t)hend;
        if (body_len > 0)
            this->process_body_bytes(c, c->up_buf.data + hend, body_len);
    }
    c->up_buf.reset();
    if (c->resp_complete) {
        if (c->resp_framing_error)
            this->abort_stream(c);
        else
            this->complete(c);
        return;
    }
    c->state = CS_HTTP_STREAM;
    c->deadline_ms = cp_now_ms() + this->cfg.idle_timeout_ms;
    LOG_DEBUG("streaming response %d from %s", c->resp.status, s->label_cstr());
}

void Proxy::read_response_head(Conn *c) {
    char tmp[READ_CHUNK];
    int iter;
    for (iter = 0; iter < 8; iter++) {
        ssize_t n = recv(c->upstream_fd, tmp, sizeof(tmp), 0);
        if (n > 0) {
            c->up_buf.append(tmp, (size_t)n);
            this->stats.bytes_upstream_in += (unsigned long long)n;
            if (c->server_idx >= 0) {
                this->cfg.servers[c->server_idx].st.bytes_out += (unsigned long long)n;
                this->cfg.pools[c->pool_idx].bytes_out += (unsigned long long)n;
            }
            if (http_head_end(c->up_buf.cstr(), c->up_buf.len) >= 0) {
                this->process_response_head(c);
                return;
            }
            if (c->up_buf.len > HTTP_MAX_HEAD_BYTES) {
                this->fail_attempt(c, 502, "upstream response head too large",
                                   this->retry_allowed(c));
                return;
            }
        } else if (n == 0) {
            this->fail_attempt(c, 502, "upstream closed without a response",
                               this->retry_allowed(c));
            return;
        } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
            return;
        } else if (errno == EINTR) {
            continue;
        } else {
            this->fail_attempt(c, 502, "upstream read error", this->retry_allowed(c));
            return;
        }
    }
}

void Proxy::stream_upstream(Conn *c) {
    char tmp[READ_CHUNK];
    int iter;
    long long now = cp_now_ms();
    for (iter = 0; iter < 8; iter++) {
        ssize_t n;
        if (c->out.len - c->out_sent > OUT_HIGH_WATER)
            break;
        n = recv(c->upstream_fd, tmp, sizeof(tmp), 0);
        if (n > 0) {
            this->stats.bytes_upstream_in += (unsigned long long)n;
            if (c->server_idx >= 0) {
                this->cfg.servers[c->server_idx].st.bytes_out += (unsigned long long)n;
                this->cfg.pools[c->pool_idx].bytes_out += (unsigned long long)n;
            }
            this->process_body_bytes(c, tmp, (size_t)n);
            c->deadline_ms = now + this->cfg.idle_timeout_ms;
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
            this->abort_stream(c);
        else
            this->complete(c);
    } else if (c->resp_framing_error) {
        this->abort_stream(c);
    }
}

/* ------------------------------------------------------------------ */
/* stats endpoints                                                     */
/* ------------------------------------------------------------------ */

int Proxy::stats_authorized(Conn *c) {
    const char *auth;
    if (this->cfg.stats_token_len() == 0)
        return 1;
    auth = c->req.header("Authorization");
    if (auth && strncasecmp(auth, "Bearer ", 7) == 0 &&
        strcmp(auth + 7, this->cfg.stats_token_cstr()) == 0)
        return 1;
    if (c->query_token_ok(this->cfg.stats_token_cstr()))
        return 1;
    return 0;
}

/* Render the admin endpoint for the parsed request into `body`.  Returns the
 * HTTP status and sets *ctype. */
int Proxy::stats_serve(Conn *c, Buf *body, const char **ctype) {
    const char *path = c->req.path;
    long long now = cp_now_ms();
    if (strcmp(path, "/health") == 0 || strcmp(path, "/healthz") == 0) {
        body->reset();
        body->append_str("ok\n");
        *ctype = "text/plain; charset=utf-8";
        return 200;
    }
    if (!this->stats_authorized(c)) {
        body->reset();
        body->append_str("401 Unauthorized: stats token required\n");
        *ctype = "text/plain; charset=utf-8";
        return 401;
    }
    if (strcmp(path, "/stats.json") == 0) {
        this->stats.render_json(&this->cfg, this->start_ms, now, body);
        *ctype = "application/json; charset=utf-8";
        return 200;
    }
    if (strcmp(path, "/metrics") == 0) {
        this->stats.render_prometheus(&this->cfg, this->start_ms, now, body);
        *ctype = "text/plain; version=0.0.4; charset=utf-8";
        return 200;
    }
    if (strcmp(path, "/stats") == 0 || strcmp(path, "/") == 0) {
        this->stats.render_text(&this->cfg, this->start_ms, now, body);
        if (strcmp(path, "/") == 0)
            this->stats.render_index(body);
        *ctype = "text/plain; charset=utf-8";
        return 200;
    }
    body->reset();
    body->append_str("404 Not Found: unknown admin endpoint\n");
    *ctype = "text/plain; charset=utf-8";
    return 404;
}

void Proxy::serve_stats_inband(Conn *c) {
    Buf body = Buf();
    const char *ctype = "application/json; charset=utf-8";
    int status = 200;
    int keep = c->req_keepalive && this->cfg.keepalive && c->body.len == 0 &&
               (c->req.method_is("GET") || c->req.method_is("HEAD"));
    if (!c->req.method_is("GET") && !c->req.method_is("HEAD")) {
        body.append_str("405 Method Not Allowed\n");
        status = 405;
        ctype = "text/plain; charset=utf-8";
        keep = 0;
    } else if (!this->stats_authorized(c)) {
        body.append_str("401 Unauthorized: stats token required\n");
        status = 401;
        ctype = "text/plain; charset=utf-8";
    } else {
        this->stats.render_json(&this->cfg, this->start_ms, cp_now_ms(), &body);
    }
    if (status == 401)
        this->stats.client_errors++;
    this->queue_response(c, status, ctype, body.cstr(), body.size(), keep);
    body.drop();
    if (keep) {
        c->reset_request();
        c->state = CS_HTTP_READ;
        c->deadline_ms = cp_now_ms() + this->cfg.idle_timeout_ms;
    } else {
        c->reset_request();
        c->state = CS_DRAIN_CLOSE;
        c->deadline_ms = cp_now_ms() + this->cfg.idle_timeout_ms;
    }
}

/* ------------------------------------------------------------------ */
/* request intake                                                      */
/* ------------------------------------------------------------------ */

void Proxy::on_client_data(Conn *c) {
    Config *cfg = &this->cfg;
    while (c->state == CS_HTTP_READ) {
        if (!c->req_parsed) {
            ssize_t hend = http_head_end(c->in.cstr(), c->in.len);
            int status = 0;
            if (hend < 0) {
                if (c->in.len > HTTP_MAX_HEAD_BYTES) {
                    this->send_error(c, 431, "request header fields too large", 0);
                    return;
                }
                return;
            }
            if ((size_t)hend > HTTP_MAX_HEAD_BYTES) {
                this->send_error(c, 431, "request header fields too large", 0);
                return;
            }
            c->req.reset();
            if (c->req.set_raw(c->in.data, (size_t)hend) != 0) {
                this->send_error(c, 500, "out of memory", 0);
                return;
            }
            if (c->req.parse_head(&status) != 0) {
                this->send_error(c, status ? status : 400, "malformed request", 0);
                return;
            }
            c->in.consume((size_t)hend);
            c->req_parsed = 1;
            c->req_keepalive = c->req.keepalive;
            if (c->req.chunked) {
                c->body_chunked = 1;
                c->body_dec.init();
            } else if (c->req.content_length > 0) {
                if (c->req.content_length > cfg->max_body_bytes) {
                    this->send_error(c, 413, "request body exceeds max_body_bytes", 0);
                    return;
                }
                c->body_expected = c->req.content_length;
            } else {
                c->body_done = 1;
            }
            if (c->req.expect_continue && !c->body_done && !c->req_sent_100) {
                c->out.append_str("HTTP/1.1 100 Continue\r\n\r\n");
                c->req_sent_100 = 1;
            }
        }
        if (!c->body_done) {
            if (c->body_chunked) {
                size_t used = 0;
                int st = 0;
                int r = c->body_dec.decode(c->in.data, c->in.len, &used, &c->body,
                                           cfg->max_body_bytes, &st);
                c->in.consume(used);
                if (r < 0) {
                    this->send_error(c, st ? st : 400, "malformed chunked body", 0);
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
                    c->body.append(c->in.data, take);
                    c->in.consume(take);
                }
                if ((long long)c->body.len >= c->body_expected)
                    c->body_done = 1;
            }
            if (!c->body_done)
                return;
        }

        if (cfg->stats_path_len() > 0 &&
            strcmp(c->req.path, cfg->stats_path_cstr()) == 0) {
            this->serve_stats_inband(c);
            continue;
        }

        if (cfg->mode == MODE_TCP) {
            this->send_error(c, 400, "this listener is in tcp mode", 0);
            return;
        }

        {
            int rpool = cfg->match_route(c->req.path);
            if (rpool < 0) {
                this->send_error(c, 404, "no route for request path", 0);
                return;
            }
            c->pool_idx = rpool;
            this->stats.requests_total++;
            cfg->pools[rpool].requests++;
            c->req_start_us = cp_now_us();
        }
        if (this->begin_request(c) != 1) {
            int status = c->attempt_no > 0 ? 502 : 503;
            const char *msg = c->attempt_no > 0 ? "all upstream attempts failed"
                                                 : "no healthy upstream servers";
            if (c->active_counted)
                this->release_attempt(c, 1);
            if (c->pool_idx >= 0)
                cfg->pools[c->pool_idx].failed++;
            this->send_error(c, status, msg, 1);
            return;
        }
        return;
    }
}

/* ------------------------------------------------------------------ */
/* TCP relay                                                           */
/* ------------------------------------------------------------------ */

int Proxy::tcp_start_attempt(Conn *c) {
    Config *cfg = &this->cfg;
    for (;;) {
        int sidx = cfg->select_server(c->pool_idx, c->attempted);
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
            this->stats.requests_total++;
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
            this->stats.retries++;
        }
        s->st.active++;
        pool->inflight++;
        c->active_counted = 1;
        c->attempt_start_us = cp_now_us();
        fd = socket(s->addr.ss_family, SOCK_STREAM, 0);
        if (fd < 0) {
            this->release_attempt(c, 1);
            this->stats.tcp_failures++;
            if (c->attempt_no > cfg->retries)
                return 0;
            continue;
        }
        cp_set_nonblock(fd);
        cp_suppress_sigpipe(fd);
        rc = connect(fd, (struct sockaddr *)&s->addr, s->addr_len);
        if (rc != 0 && errno != EINPROGRESS) {
            close(fd);
            this->release_attempt(c, 1);
            this->stats.tcp_failures++;
            LOG_DEBUG("tcp connect to %s failed (%s)", s->label_cstr(), strerror(errno));
            if (c->attempt_no > cfg->retries)
                return 0;
            continue;
        }
        c->upstream_fd = fd;
        c->state = CS_TCP_CONNECT;
        c->deadline_ms = cp_now_ms() + cfg->connect_timeout_ms;
        LOG_DEBUG("tcp client %s -> %s (attempt %d)", c->peer, s->label_cstr(),
                  c->attempt_no);
        return 1;
    }
}

void Proxy::tcp_begin_or_close(Conn *c) {
    if (c->pool_idx < 0) {
        this->close_conn(c);
        return;
    }
    if (this->tcp_start_attempt(c) == 1)
        return;
    this->cfg.pools[c->pool_idx].failed++;
    this->stats.failed++;
    this->stats.tcp_failures++;
    this->close_conn(c);
}

void Proxy::tcp_attempt_failed(Conn *c) {
    int pool_idx = c->pool_idx;
    this->release_attempt(c, 1);
    this->stats.tcp_failures++;
    if (c->attempt_no <= this->cfg.retries) {
        if (this->tcp_start_attempt(c) == 1)
            return;
    }
    if (pool_idx >= 0)
        this->cfg.pools[pool_idx].failed++;
    this->stats.failed++;
    this->close_conn(c);
}

void Proxy::tcp_connected(Conn *c) {
    c->state = CS_TCP_RELAY;
    c->deadline_ms = cp_now_ms() + this->cfg.idle_timeout_ms;
    c->last_activity_ms = cp_now_ms();
    if (!c->tcp_counted_ok) {
        this->cfg.pools[c->pool_idx].succeeded++;
        this->stats.succeeded++;
        c->tcp_counted_ok = 1;
    }
}

void Proxy::tcp_relay_pump(Conn *c, short client_rev, short upstream_rev) {
    long long now = cp_now_ms();
    char tmp[READ_CHUNK];
    int iter;
    int idle = this->cfg.idle_timeout_ms;

    /* client -> upstream */
    if (!c->client_eof && (client_rev & (POLLIN | POLLHUP | POLLERR))) {
        if (c->c2u.len - c->c2u_sent < OUT_HIGH_WATER) {
            for (iter = 0; iter < 4; iter++) {
                ssize_t n = recv(c->fd, tmp, sizeof(tmp), 0);
                if (n > 0) {
                    c->c2u.append(tmp, (size_t)n);
                    this->stats.bytes_client_in += (unsigned long long)n;
                    this->stats.tcp_bytes_c2u += (unsigned long long)n;
                    if (c->server_idx >= 0) {
                        Server *s = &this->cfg.servers[c->server_idx];
                        s->st.bytes_in += (unsigned long long)n;
                        this->cfg.pools[c->pool_idx].bytes_in += (unsigned long long)n;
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
                    c->u2c.append(tmp, (size_t)n);
                    this->stats.bytes_client_out += (unsigned long long)n;
                    this->stats.tcp_bytes_u2c += (unsigned long long)n;
                    if (c->server_idx >= 0) {
                        Server *s = &this->cfg.servers[c->server_idx];
                        s->st.bytes_out += (unsigned long long)n;
                        this->cfg.pools[c->pool_idx].bytes_out += (unsigned long long)n;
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
            c->c2u.reset();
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
            c->u2c.reset();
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
                this->cfg.pools[c->pool_idx].failed++;
                this->stats.tcp_failures++;
            }
        }
        this->close_conn(c);
    }
}

/* ------------------------------------------------------------------ */
/* connection events                                                   */
/* ------------------------------------------------------------------ */

/* Flush queued bytes to the client.  Returns 0 on success/EAGAIN, -1 on a
 * fatal write error. */
int Proxy::flush_out(Conn *c) {
    while (c->out_sent < c->out.len) {
        ssize_t n = send(c->fd, c->out.data + c->out_sent, c->out.len - c->out_sent,
                         cp_send_flags());
        if (n > 0) {
            c->out_sent += (size_t)n;
            this->stats.bytes_client_out += (unsigned long long)n;
            c->last_activity_ms = cp_now_ms();
            c->deadline_ms = c->last_activity_ms + this->cfg.idle_timeout_ms;
        } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            return 0;
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else {
            return -1;
        }
    }
    c->out.reset();
    c->out_sent = 0;
    return 0;
}

void Proxy::read_client(Conn *c, short rev) {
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
            c->in.append(tmp, (size_t)n);
            this->stats.bytes_client_in += (unsigned long long)n;
            c->last_activity_ms = cp_now_ms();
            c->deadline_ms = c->last_activity_ms + this->cfg.idle_timeout_ms;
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
            this->close_conn(c);
            return;
        }
    }
    if (c->is_admin || c->state == CS_ADMIN_READ) {
        this->admin_process(c);
    } else if (c->state == CS_HTTP_READ) {
        this->on_client_data(c);
    }
}

void Proxy::handle_events(Conn *c, short crev, short urev) {
    long long now = cp_now_ms();

    if (crev & POLLERR) {
        this->close_conn(c);
        return;
    }

    switch (c->state) {
    case CS_ADMIN_READ:
        if (c->out.len > c->out_sent && (crev & POLLOUT)) {
            if (this->flush_out(c) != 0) {
                this->close_conn(c);
                return;
            }
        }
        if (crev & (POLLIN | POLLHUP)) {
            this->read_client(c, POLLIN);
            if (c->state == CS_FREE)
                return;
        }
        break;

    case CS_HTTP_READ:
        if (c->out.len > c->out_sent && (crev & POLLOUT)) {
            if (this->flush_out(c) != 0) {
                this->close_conn(c);
                return;
            }
        }
        if (crev & (POLLIN | POLLHUP)) {
            this->read_client(c, POLLIN);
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
                this->close_conn(c);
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
                this->upstream_connected(c);
            } else {
                errno = soerr;
                this->fail_attempt(c, 502, "upstream connect failed", 1);
            }
        }
        break;

    case CS_HTTP_SEND:
        if (urev & (POLLOUT | POLLERR | POLLHUP)) {
            int r = this->try_send_upstream(c);
            if (r == 1) {
                c->state = CS_HTTP_RESP;
                c->deadline_ms = now + this->cfg.response_timeout_ms;
            } else if (r < 0) {
                this->fail_attempt(c, 502, "upstream write failed",
                                   this->retry_allowed(c));
            }
        }
        break;

    case CS_HTTP_RESP:
        if (urev & (POLLIN | POLLHUP | POLLERR)) {
            this->read_response_head(c);
            if (c->state == CS_FREE)
                return;
            if (c->state != CS_HTTP_RESP && c->state != CS_HTTP_STREAM)
                break;
        }
        break;

    case CS_HTTP_STREAM:
        if (urev & (POLLIN | POLLHUP | POLLERR)) {
            this->stream_upstream(c);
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
                this->tcp_connected(c);
            } else {
                errno = soerr;
                this->tcp_attempt_failed(c);
            }
            if (c->state == CS_FREE)
                return;
        }
        break;

    case CS_TCP_RELAY:
        this->tcp_relay_pump(c, crev, urev);
        if (c->state == CS_FREE)
            return;
        break;

    case CS_DRAIN_CLOSE:
        if (crev & POLLOUT) {
            if (this->flush_out(c) != 0) {
                this->close_conn(c);
                return;
            }
            if (c->out.len <= c->out_sent)
                this->close_conn(c);
        }
        break;

    default:
        break;
    }

    /* generic client-side flush after state machines */
    if (c->state == CS_HTTP_READ || c->state == CS_HTTP_RESP || c->state == CS_HTTP_STREAM ||
        c->state == CS_DRAIN_CLOSE) {
        if (c->out.len > c->out_sent && (crev & POLLOUT)) {
            if (this->flush_out(c) != 0) {
                this->close_conn(c);
                return;
            }
            if (c->state == CS_DRAIN_CLOSE && c->out.len <= c->out_sent) {
                this->close_conn(c);
                return;
            }
        }
    }
}

void Proxy::on_timeout(Conn *c) {
    switch (c->state) {
    case CS_HTTP_READ:
    case CS_ADMIN_READ:
        LOG_DEBUG("closing idle client %s", c->peer);
        this->close_conn(c);
        break;
    case CS_HTTP_CONNECT:
        this->fail_attempt(c, 504, "upstream connect timeout", 1);
        break;
    case CS_HTTP_SEND:
    case CS_HTTP_RESP:
        this->fail_attempt(c, 504, "upstream response timeout", this->retry_allowed(c));
        break;
    case CS_HTTP_STREAM:
        this->abort_stream(c);
        break;
    case CS_TCP_CONNECT:
        this->tcp_attempt_failed(c);
        break;
    case CS_TCP_RELAY:
        this->close_conn(c);
        break;
    case CS_DRAIN_CLOSE:
        this->close_conn(c);
        break;
    default:
        this->close_conn(c);
        break;
    }
}

/* ------------------------------------------------------------------ */
/* admin listener                                                      */
/* ------------------------------------------------------------------ */

void Proxy::admin_process(Conn *c) {
    ssize_t hend;
    int status = 400;
    Buf body = Buf();
    const char *ctype = "text/plain; charset=utf-8";

    if (c->state != CS_ADMIN_READ)
        return;
    hend = http_head_end(c->in.cstr(), c->in.len);
    if (hend < 0) {
        if (c->in.len > 8192) {
            body.append_str("400 Bad Request: admin request head too large\n");
            this->queue_response(c, 400, ctype, body.cstr(), body.size(), 0);
            body.drop();
            this->stats.client_errors++;
            c->state = CS_DRAIN_CLOSE;
            c->deadline_ms = cp_now_ms() + this->cfg.idle_timeout_ms;
        }
        return;
    }
    c->req.reset();
    if (c->req.set_raw(c->in.data, (size_t)hend) != 0) {
        body.drop();
        c->state = CS_ADMIN_READ;
        this->close_conn(c);
        return;
    }
    c->in.consume((size_t)hend);
    if (c->req.parse_head(&status) != 0) {
        body.printfmt("%d %s: malformed admin request\n", status ? status : 400,
                      http_reason(status ? status : 400));
        this->stats.client_errors++;
        this->queue_response(c, status ? status : 400, ctype, body.cstr(), body.size(), 0);
    } else if (!c->req.method_is("GET")) {
        body.append_str("405 Method Not Allowed: admin endpoints accept GET only\n");
        this->stats.client_errors++;
        this->queue_response(c, 405, ctype, body.cstr(), body.size(), 0);
    } else {
        int st = this->stats_serve(c, &body, &ctype);
        if (st == 401 || st == 404)
            this->stats.client_errors++;
        this->queue_response(c, st, ctype, body.cstr(), body.size(), 0);
    }
    body.drop();
    c->req.reset();
    c->state = CS_DRAIN_CLOSE;
    c->deadline_ms = cp_now_ms() + this->cfg.idle_timeout_ms;
}

/* ------------------------------------------------------------------ */
/* listening sockets                                                   */
/* ------------------------------------------------------------------ */

int Proxy::open_listener(struct sockaddr_in *addr, const char *label) {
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

Conn *Proxy::conn_alloc(int fd, int is_admin) {
    int i;
    Conn *c;
    for (i = 0; i < this->max_conns; i++) {
        if (this->conns[i].state == CS_FREE) {
            c = &this->conns[i];
            c->state = is_admin ? CS_ADMIN_READ : CS_HTTP_READ;
            if (!is_admin && this->cfg.mode == MODE_TCP)
                c->state = CS_HTTP_READ; /* temporary until routed below */
            c->fd = fd;
            c->upstream_fd = -1;
            c->is_admin = is_admin;
            c->slot = i;
            c->deadline_ms = cp_now_ms() + this->cfg.idle_timeout_ms;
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
            c->in.reset();
            c->out.reset();
            c->c2u.reset();
            c->u2c.reset();
            c->out_sent = 0;
            c->c2u_sent = 0;
            c->u2c_sent = 0;
            return c;
        }
    }
    return nullptr;
}

void Proxy::describe_peer(int fd, char *out, size_t cap) {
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

void Proxy::accept_clients(int lfd, int is_admin) {
    for (;;) {
        int cfd = accept(lfd, nullptr, nullptr);
        Conn *c;
        if (cfd < 0)
            break;
        cp_set_nonblock(cfd);
        cp_suppress_sigpipe(cfd);
        c = this->conn_alloc(cfd, is_admin);
        if (!c) {
            const char *busy = "HTTP/1.1 503 Service Unavailable\r\nContent-Length: 6\r\n"
                               "Connection: close\r\n\r\nbusy\n";
            (void)send(cfd, busy, strlen(busy), cp_send_flags());
            close(cfd);
            continue;
        }
        this->describe_peer(cfd, c->peer, sizeof(c->peer));
        this->stats.accepts++;
        this->stats.connections_total++;
        this->stats.active_connections++;
        if (is_admin)
            continue;
        if (this->cfg.mode == MODE_TCP) {
            int rpool = this->cfg.npools > 0 ? 0 : -1;
            this->stats.tcp_connections++;
            if (rpool < 0) {
                this->close_conn(c);
                continue;
            }
            c->pool_idx = rpool;
            c->state = CS_TCP_CONNECT;
            c->attempt_no = 0;
            memset(c->attempted, 0, sizeof(c->attempted));
            this->tcp_begin_or_close(c);
        } else {
            c->state = CS_HTTP_READ;
        }
    }
}

/* ------------------------------------------------------------------ */
/* event loop                                                          */
/* ------------------------------------------------------------------ */

int Proxy::run(void) {
    Config *cfg = &this->cfg;
    Conn *conns = nullptr;
    Probe *probes = nullptr;
    PollMap map = PollMap();
    short *crev_arr = nullptr;
    short *urev_arr = nullptr;
    int i;
    int stop = 0;

    this->start_ms = cp_now_ms();
    this->stats.active_connections = 0;

    this->listen_fd = this->open_listener(&cfg->listen_addr, cfg->listen_label_cstr());
    if (this->listen_fd < 0)
        return 1;
    this->stats_fd = -1;
    if (cfg->stats_port > 0) {
        this->stats_fd = this->open_listener(&cfg->stats_addr, cfg->stats_label_cstr());
        if (this->stats_fd < 0) {
            close(this->listen_fd);
            return 1;
        }
    }

    this->max_conns = cfg->max_connections;
    if (this->max_conns < 1)
        this->max_conns = 1;
    this->conns = (Conn *)stdlib_calloc((size_t)this->max_conns, sizeof(Conn));
    if (!this->conns) {
        LOG_ERROR("out of memory allocating connection table");
        close(this->listen_fd);
        if (this->stats_fd >= 0)
            close(this->stats_fd);
        return 1;
    }
    conns = this->conns;
    probes = this->probes;
    for (i = 0; i < this->max_conns; i++)
        conns[i].init();
    for (i = 0; i < cfg->nservers; i++) {
        probes[i].init(i);
        cfg->servers[i].next_check_ms = cfg->health_interval_ms > 0 ? cp_now_ms() : 0;
    }

    if (map.init(2 + MAX_SERVERS + 2 * this->max_conns) != 0) {
        LOG_ERROR("out of memory allocating poll table");
        stop = 1;
    }
    crev_arr = (short *)stdlib_calloc((size_t)this->max_conns, sizeof(short));
    urev_arr = (short *)stdlib_calloc((size_t)this->max_conns, sizeof(short));
    if (!crev_arr || !urev_arr) {
        LOG_ERROR("out of memory allocating poll table");
        stop = 1;
    }

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    signal(SIGPIPE, SIG_IGN);

    LOG_INFO("chaproxy %s listening on %s (mode=%s algorithm=%s pools=%d servers=%d)",
             CHAPROXY_VERSION, cfg->listen_label_cstr(), cfg_mode_name(cfg->mode),
             cfg_algo_name(cfg->algorithm), cfg->npools, cfg->nservers);
    if (cfg->stats_port > 0)
        LOG_INFO("stats endpoint on http://%s/ (stats, stats.json, metrics, health)",
                 cfg->stats_label_cstr());
    if (cfg->stats_path_len() > 0)
        LOG_INFO("in-band stats path %s", cfg->stats_path_cstr());
    for (i = 0; i < cfg->npools; i++) {
        int j;
        Pool *lp = &cfg->pools[i];
        LOG_INFO("upstream %s (%s):", lp->name_cstr(),
                 cfg_algo_name(cfg->pool_algorithm(i)));
        for (j = 0; j < cfg->pools[i].server_count; j++) {
            Server *s = &cfg->servers[cfg->pools[i].server_start + j];
            LOG_INFO("  server %s weight=%d state=healthy", s->label_cstr(), s->weight);
        }
    }

    while (!stop && !g_stop) {
        int nfds = 0;
        long long now = cp_now_ms();
        long long next_deadline = now + 250;
        int timeout_ms;
        int pr;

        /* start due health probes */
        for (i = 0; i < cfg->nservers; i++) {
            Probe *probe = &probes[i];
            if (cfg->health_interval_ms > 0 && probe->phase == 0 &&
                now >= cfg->servers[i].next_check_ms) {
                probe->start(this, now);
            }
        }

        if (!crev_arr || !urev_arr)
            break;
        memset(crev_arr, 0, sizeof(short) * (size_t)this->max_conns);
        memset(urev_arr, 0, sizeof(short) * (size_t)this->max_conns);

        map.set(nfds, this->listen_fd, POLLIN, 0, 0, 0);
        nfds++;
        if (this->stats_fd >= 0) {
            map.set(nfds, this->stats_fd, POLLIN, 0, 1, 0);
            nfds++;
        }
        for (i = 0; i < cfg->nservers; i++) {
            Probe *probe = &probes[i];
            if (probe->phase != 0) {
                map.set(nfds, probe->fd, probe->poll_events(), 0, 2, i);
                nfds++;
                if (probe->deadline_ms < next_deadline)
                    next_deadline = probe->deadline_ms;
            }
        }
        for (i = 0; i < this->max_conns; i++) {
            Conn *c = &conns[i];
            short cev, uev;
            if (c->state == CS_FREE)
                continue;
            cev = c->client_poll_events();
            if (cev != 0 && c->fd >= 0) {
                map.set(nfds, c->fd, cev, 0, 3, i);
                nfds++;
            }
            if (c->upstream_fd >= 0) {
                uev = c->upstream_poll_events();
                if (uev != 0) {
                    map.set(nfds, c->upstream_fd, uev, 0, 4, i);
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
                if (map.pfds[i].revents == 0)
                    continue;
                if (map.kinds[i] == 0)
                    this->accept_clients(this->listen_fd, 0);
                else if (map.kinds[i] == 1)
                    this->accept_clients(this->stats_fd, 1);
            }
            for (i = 0; i < nfds; i++) {
                if (map.pfds[i].revents != 0 && map.kinds[i] == 2) {
                    Probe *probe = &probes[map.refs[i]];
                    if (probe->phase != 0)
                        probe->handle(this, map.pfds[i].revents);
                }
            }
            for (i = 0; i < nfds; i++) {
                if (map.pfds[i].revents == 0)
                    continue;
                if (map.kinds[i] == 3)
                    crev_arr[map.refs[i]] |= map.pfds[i].revents;
                else if (map.kinds[i] == 4)
                    urev_arr[map.refs[i]] |= map.pfds[i].revents;
            }
            for (i = 0; i < this->max_conns; i++) {
                Conn *c = &conns[i];
                if (c->state == CS_FREE)
                    continue;
                if (crev_arr[i] == 0 && urev_arr[i] == 0)
                    continue;
                this->handle_events(c, crev_arr[i], urev_arr[i]);
            }
        }

        now = cp_now_ms();
        for (i = 0; i < cfg->nservers; i++) {
            Probe *probe = &probes[i];
            if (probe->phase != 0 && probe->deadline_ms > 0 && now >= probe->deadline_ms)
                probe->finish(this, 0);
        }
        for (i = 0; i < this->max_conns; i++) {
            Conn *c = &conns[i];
            if (c->state == CS_FREE)
                continue;
            if (c->deadline_ms > 0 && now >= c->deadline_ms)
                this->on_timeout(c);
        }
    }

    /* shutdown */
    for (i = 0; i < this->max_conns; i++) {
        if (conns[i].state != CS_FREE)
            this->close_conn(&conns[i]);
    }
    close(this->listen_fd);
    if (this->stats_fd >= 0)
        close(this->stats_fd);
    for (i = 0; i < cfg->nservers; i++) {
        Server *cs = &cfg->servers[i];
        cs->close_idle();
    }
    map.drop();
    if (crev_arr)
        stdlib_release(crev_arr);
    if (urev_arr)
        stdlib_release(urev_arr);
    LOG_INFO("chaproxy stopped: %llu requests, %llu succeeded, %llu failed, %llu retries",
             this->stats.requests_total, this->stats.succeeded, this->stats.failed,
             this->stats.retries);
    return 0;
}

/* ------------------------------------------------------------------ */
/* selftest                                                            */
/* ------------------------------------------------------------------ */

class Selftest {
    int pass;
    int fail;
    int checks;

  public:
    Selftest() {
        this->pass = 0;
        this->fail = 0;
        this->checks = 0;
    }

    void check(const char *name, int cond);
    int contains(const Buf *b, const char *needle);
    int parse_req_text(HttpReq *req, const char *text, int *status);
    int parse_resp_text(HttpResp *resp, const char *text);
    int config(const char *text, Config *cfg, char *err, size_t errsz);
    int run(void);
};

void Selftest::check(const char *name, int cond) {
    this->checks++;
    if (cond) {
        this->pass++;
    } else {
        this->fail++;
        printf("  FAIL: %s\n", name);
    }
}

int Selftest::contains(const Buf *b, const char *needle) {
    return b->data && strstr(b->data, needle) != nullptr;
}

int Selftest::parse_req_text(HttpReq *req, const char *text, int *status) {
    req->reset();
    if (req->set_raw(text, strlen(text)) != 0)
        return -1;
    return req->parse_head(status);
}

int Selftest::parse_resp_text(HttpResp *resp, const char *text) {
    resp->reset();
    if (resp->set_raw(text, strlen(text)) != 0)
        return -1;
    return resp->parse_head();
}

int Selftest::config(const char *text, Config *cfg, char *err, size_t errsz) {
    cfg->init_defaults();
    return cfg->parse_text(text, err, errsz);
}

int Selftest::run(void) {
    char err[256];
    Config cfgobj = Config();
    Config *cfg = &cfgobj;
    this->pass = 0;
    this->fail = 0;
    this->checks = 0;
    cp_log_set_stderr_ready(0);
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
        int rc = this->config(text, cfg, err, sizeof(err));
        this->check("config: valid file parses", rc == 0);
        this->check("config: listen port", cfg->listen_port == 18080);
        this->check("config: stats port", cfg->stats_port == 18081);
        this->check("config: pool count", cfg->npools == 1);
        this->check("config: server count", cfg->nservers == 2);
        this->check("config: weight parsed", cfg->servers[1].weight == 2);
        this->check("config: server resolved",
                    cfg->servers[0].addr_len > 0 && cfg->servers[0].addr.ss_family == AF_INET);
        this->check("config: route hit", cfg->nroutes == 1 && cfg->match_route("/app/x") == 0);
        this->check("config: route miss", cfg->match_route("/other") == -1);
        this->check("config: retries parsed", cfg->retries == 2);
    }
    {
        const char *text = "listen 127.0.0.1:18080\nupstream only\nserver 127.0.0.1:19001\n";
        int rc = this->config(text, cfg, err, sizeof(err));
        this->check("config: default route added",
                    rc == 0 && cfg->nroutes == 1 && cfg->match_route("/anything") == 0);
    }
    {
        const char *text = "mode tcp\nlisten 127.0.0.1:17000\nupstream echo\n"
                           "server 127.0.0.1:19001\n";
        int rc = this->config(text, cfg, err, sizeof(err));
        this->check("config: tcp mode parses", rc == 0 && cfg->mode == MODE_TCP);
        this->check("config: tcp health protocol auto", cfg->health_protocol == HC_TCP);
    }
    {
        const char *text = "listen 127.0.0.1:8080\nbogus 1\n";
        int rc = this->config(text, cfg, err, sizeof(err));
        this->check("config: unknown directive rejected", rc == -1);
        this->check("config: error names the line", strstr(err, "line 2") != nullptr);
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
            int rc = this->config(cases[k][1], cfg, err, sizeof(err));
            snprintf(label, sizeof(label), "config rejected: %s", cases[k][0]);
            this->check(label, rc == -1);
        }
    }

    /* ---- address parsing ---- */
    {
        char host[64];
        int port = 0;
        this->check("hostport: host:port",
                    cp_parse_hostport("127.0.0.1:8080", host, sizeof(host), &port) == 0 &&
                        strcmp(host, "127.0.0.1") == 0 && port == 8080);
        this->check("hostport: bare port",
                    cp_parse_hostport("9090", host, sizeof(host), &port) == 0 &&
                        host[0] == 0 && port == 9090);
        this->check("hostport: ipv6 bracket",
                    cp_parse_hostport("[::1]:9000", host, sizeof(host), &port) == 0 &&
                        strcmp(host, "::1") == 0 && port == 9000);
        this->check("hostport: invalid port",
                    cp_parse_hostport("127.0.0.1:99999", host, sizeof(host), &port) == -1);
        this->check("hostport: invalid text",
                    cp_parse_hostport("nope", host, sizeof(host), &port) == -1);
    }

    /* ---- balancing algorithms ---- */
    {
        const char *text = "upstream two\nserver 127.0.0.1:9001\n"
                           "server 127.0.0.1:9002 weight=2\n";
        int rc = this->config(text, cfg, err, sizeof(err));
        int counts[2] = {0, 0};
        int k;
        int first_seq_ok = (rc == 0);
        for (k = 0; k < 6; k++) {
            int pick = cfg->select_server(0, (const unsigned char *)0);
            if (pick < 0 || pick > 1) {
                first_seq_ok = 0;
                break;
            }
            counts[pick]++;
        }
        this->check("balance: weighted round-robin picks 2:1 distribution",
                    first_seq_ok && counts[0] == 2 && counts[1] == 4);
    }
    {
        const char *text = "algorithm least_connections\nupstream three\n"
                           "server 127.0.0.1:9001\n"
                           "server 127.0.0.1:9002\nserver 127.0.0.1:9003\n";
        int rc = this->config(text, cfg, err, sizeof(err));
        int p1, p2, p3;
        this->check("balance: least-connections config", rc == 0);
        cfg->servers[0].st.active = 5;
        cfg->servers[1].st.active = 2;
        cfg->servers[2].st.active = 2;
        cfg->pools[0].rr_cursor = 0;
        p1 = cfg->select_server(0, (const unsigned char *)0);
        p2 = cfg->select_server(0, (const unsigned char *)0);
        this->check("balance: least-connections picks lowest active", p1 == 1);
        this->check("balance: least-connections tie-break rotates", p2 == 2);
        cfg->servers[2].st.active = 0;
        cfg->pools[0].rr_cursor = 0;
        p3 = cfg->select_server(0, (const unsigned char *)0);
        this->check("balance: least-connections picks zero active", p3 == 2);
        this->check("balance: global algorithm applied",
                    cfg->pool_algorithm(0) == ALGO_LEAST_CONNECTIONS);
    }
    {
        const char *text = "upstream two\nserver 127.0.0.1:9001\nserver 127.0.0.1:9002\n";
        unsigned char excl[MAX_SERVERS];
        int pick;
        this->check("balance: config", this->config(text, cfg, err, sizeof(err)) == 0);
        memset(excl, 0, sizeof(excl));
        excl[0] = 1;
        pick = cfg->select_server(0, excl);
        this->check("balance: excluded server skipped", pick == 1);
        excl[1] = 1;
        this->check("balance: all excluded returns -1", cfg->select_server(0, excl) == -1);
        memset(excl, 0, sizeof(excl));
        cfg->servers[0].healthy = 0;
        pick = cfg->select_server(0, excl);
        this->check("balance: unhealthy server skipped", pick == 1);
        cfg->servers[1].healthy = 0;
        pick = cfg->select_server(0, excl);
        this->check("balance: fail_open uses unhealthy servers", pick >= 0);
        cfg->fail_open = 0;
        this->check("balance: fail_open=false returns -1", cfg->select_server(0, excl) == -1);
    }
    {
        const char *text = "upstream three\nserver 127.0.0.1:9001\n"
                           "server 127.0.0.1:9002\nserver 127.0.0.1:9003\n";
        this->check("health: config", this->config(text, cfg, err, sizeof(err)) == 0);
        cfg->healthy_threshold = 2;
        cfg->unhealthy_threshold = 2;
        this->check("health: starts healthy", cfg->servers[0].healthy == 1);
        this->check("health: one failure keeps healthy",
                    cfg->apply_health_check(0, 0) == 0 && cfg->servers[0].healthy == 1);
        this->check("health: second failure marks unhealthy",
                    cfg->apply_health_check(0, 0) == -1 && cfg->servers[0].healthy == 0);
        this->check("health: one success stays unhealthy",
                    cfg->apply_health_check(0, 1) == 0 && cfg->servers[0].healthy == 0);
        this->check("health: second success marks healthy",
                    cfg->apply_health_check(0, 1) == 1 && cfg->servers[0].healthy == 1);
        this->check("health: checks counted",
                    cfg->servers[0].st.health_checks == 4 &&
                        cfg->servers[0].st.health_failures == 2);
    }

    /* ---- routing ---- */
    {
        const char *text = "upstream a\nserver 127.0.0.1:9001\n"
                           "upstream b\nserver 127.0.0.1:9002\n"
                           "upstream c\nserver 127.0.0.1:9003\n"
                           "route / a\nroute /api/ b\nroute /api/v2/ c\n";
        this->check("route: config", this->config(text, cfg, err, sizeof(err)) == 0);
        this->check("route: longest prefix /api/v2/", cfg->match_route("/api/v2/x") == 2);
        this->check("route: prefix /api/", cfg->match_route("/api/x") == 1);
        this->check("route: fallback /", cfg->match_route("/other") == 0);
        this->check("route: /api without slash matches /", cfg->match_route("/api") == 0);
    }

    /* ---- HTTP request parsing ---- */
    {
        HttpReq req = HttpReq();
        int st = 0;
        int rc;
        rc = this->parse_req_text(&req,
                                  "GET /hello?x=1&y=2 HTTP/1.1\r\nHost: example.com\r\n"
                                  "User-Agent: selftest\r\n\r\n",
                                  &st);
        this->check("http: valid GET parses", rc == 0 && st == 200);
        this->check("http: method parsed", strcmp(req.method, "GET") == 0);
        this->check("http: path and query split",
                    strcmp(req.path, "/hello") == 0 && strcmp(req.query, "x=1&y=2") == 0);
        this->check("http: host captured",
                    req.has_host && strcmp(req.host_value, "example.com") == 0);
        this->check("http: keepalive default", req.keepalive == 1);
        this->check("http: header lookup", req.header("user-agent") != nullptr);
        req.reset();

        rc = this->parse_req_text(&req,
                                  "POST /submit HTTP/1.1\r\nHost: h\r\nContent-Length: 5\r\n\r\n",
                                  &st);
        this->check("http: content-length parsed", rc == 0 && req.content_length == 5);
        req.reset();

        rc = this->parse_req_text(
            &req, "PUT /up HTTP/1.1\r\nHost: h\r\nTransfer-Encoding: chunked\r\n\r\n", &st);
        this->check("http: chunked request detected",
                    rc == 0 && req.chunked == 1 && req.content_length == -1);
        req.reset();

        rc = this->parse_req_text(&req, "GET / HTTP/1.0\r\n\r\n", &st);
        this->check("http: HTTP/1.0 without host accepted",
                    rc == 0 && req.keepalive == 0 && strcmp(req.version, "HTTP/1.0") == 0);
        req.reset();

        rc = this->parse_req_text(&req, "GET / HTTP/1.1\r\nUser-Agent: x\r\n\r\n", &st);
        this->check("http: HTTP/1.1 without host rejected", rc == -1 && st == 400);
        req.reset();

        rc = this->parse_req_text(&req, "GET / HTTP/2.0\r\nHost: h\r\n\r\n", &st);
        this->check("http: HTTP/2.0 version rejected with 505", rc == -1 && st == 505);
        req.reset();

        rc = this->parse_req_text(
            &req, "POST / HTTP/1.1\r\nHost: h\r\nContent-Length: abc\r\n\r\n", &st);
        this->check("http: bad content-length rejected", rc == -1 && st == 400);
        req.reset();

        rc = this->parse_req_text(&req,
                                  "POST / HTTP/1.1\r\nHost: h\r\nContent-Length: 3\r\n"
                                  "Transfer-Encoding: chunked\r\n\r\n",
                                  &st);
        this->check("http: CL + TE rejected", rc == -1 && st == 400);
        req.reset();

        rc = this->parse_req_text(
            &req, "POST / HTTP/1.1\r\nHost: h\r\nTransfer-Encoding: gzip\r\n\r\n", &st);
        this->check("http: unsupported transfer-encoding 501", rc == -1 && st == 501);
        req.reset();

        rc = this->parse_req_text(&req,
                                  "POST / HTTP/1.1\r\nHost: h\r\nContent-Length: 1\r\n"
                                  "Content-Length: 2\r\n\r\n",
                                  &st);
        this->check("http: duplicate content-length rejected", rc == -1 && st == 400);
        req.reset();

        rc = this->parse_req_text(&req, "GET / HTTP/1.1\r\nHost: a\r\nHost: b\r\n\r\n", &st);
        this->check("http: duplicate host rejected", rc == -1 && st == 400);
        req.reset();

        rc = this->parse_req_text(&req, "GET / HTTP/1.1\r\nHost: h\r\nBadHeader\r\n\r\n", &st);
        this->check("http: header without colon rejected", rc == -1 && st == 400);
        req.reset();

        rc = this->parse_req_text(
            &req, "GET / HTTP/1.1\r\nHost: h\r\nX-Folded: a\r\n b\r\n\r\n", &st);
        this->check("http: obsolete folding rejected", rc == -1 && st == 400);
        req.reset();

        rc = this->parse_req_text(
            &req, "GET / HTTP/1.1\r\nHost: h\r\nConnection: close\r\n\r\n", &st);
        this->check("http: connection close honoured", rc == 0 && req.keepalive == 0);
        req.reset();

        rc = this->parse_req_text(&req,
                                  "POST /x HTTP/1.1\r\nHost: h\r\nContent-Length: 1\r\n"
                                  "Expect: 100-continue\r\n\r\n",
                                  &st);
        this->check("http: expect 100-continue detected",
                    rc == 0 && req.expect_continue == 1);
        req.reset();

        rc = this->parse_req_text(
            &req, "GET http://example.com/abs/path?q=1 HTTP/1.1\r\nHost: h\r\n\r\n", &st);
        this->check("http: absolute-form target rewritten",
                    rc == 0 && strcmp(req.path, "/abs/path") == 0 &&
                        strcmp(req.query, "q=1") == 0);
        req.reset();
    }

    /* ---- chunked decoding ---- */
    {
        ChunkDec dec = ChunkDec();
        Buf out = Buf();
        int st = 0;
        size_t used = 0;
        int r;
        dec.init();
        r = dec.decode("5\r\nhello\r\n0\r\n\r\n", 15, &used, &out, -1, &st);
        this->check("chunk: single chunk decoded",
                    r == 1 && out.len == 5 && memcmp(out.data, "hello", 5) == 0 &&
                        used == 15);
        out.reset();
        dec.init();
        r = dec.decode("5;ext=1\r\nhello\r\n6\r\n world\r\n0\r\nX-Trailer: yes\r\n\r\n", 48,
                       &used, &out, -1, &st);
        this->check("chunk: extensions and trailers",
                    r == 1 && out.len == 11 && memcmp(out.data, "hello world", 11) == 0);
        out.reset();
        dec.init();
        r = dec.decode("zz\r\n", 4, &used, &out, -1, &st);
        this->check("chunk: bad size rejected", r == -1 && st == 400);
        out.reset();
        dec.init();
        r = dec.decode("5\r\nhello", 8, &used, &out, -1, &st);
        this->check("chunk: partial feed needs more", r == 0 && out.len == 5);
        r = dec.decode("\r\n0\r\n\r\n", 7, &used, &out, -1, &st);
        this->check("chunk: continued feed completes", r == 1 && out.len == 5);
        out.reset();
        dec.init();
        r = dec.decode("5\r\nhello\r\n0\r\n\r\n", 15, &used, &out, 3, &st);
        this->check("chunk: max_out enforced", r == -1 && st == 413);
        dec.init();
        r = dec.decode("1\r\na\r\n0\r\n\r\n", 11, &used, nullptr, -1, &st);
        this->check("chunk: scan mode detects end", r == 1 && used == 11);
        out.drop();
    }

    /* ---- request rewriting ---- */
    {
        HttpReq req = HttpReq();
        Buf body = Buf();
        Buf out = Buf();
        int st = 0;
        int rc;
        body.append("hi", 2);
        rc = this->parse_req_text(&req,
                                  "POST /submit?x=1 HTTP/1.1\r\nHost: example.com\r\n"
                                  "X-Custom: yes\r\nConnection: keep-alive\r\n"
                                  "Content-Length: 2\r\n\r\n",
                                  &st);
        this->check("rewrite: request parsed", rc == 0);
        req.build_upstream(&out, &body, "127.0.0.1", 1, "127.0.0.1:9001", 0);
        this->check("rewrite: request line keeps query",
                    strncmp(out.data, "POST /submit?x=1 HTTP/1.1\r\n", 27) == 0);
        this->check("rewrite: host preserved", this->contains(&out, "\r\nHost: example.com\r\n"));
        this->check("rewrite: custom header kept", this->contains(&out, "X-Custom: yes\r\n"));
        this->check("rewrite: content-length set",
                    this->contains(&out, "Content-Length: 2\r\n"));
        this->check("rewrite: x-forwarded-for added",
                    this->contains(&out, "X-Forwarded-For: 127.0.0.1\r\n"));
        this->check("rewrite: via added", this->contains(&out, "Via: 1.1 chaproxy\r\n"));
        this->check("rewrite: connection close to upstream",
                    this->contains(&out, "Connection: close\r\n") &&
                        !this->contains(&out, "Connection: keep-alive"));
        this->check("rewrite: body appended",
                    out.len >= 2 && memcmp(out.data + out.len - 2, "hi", 2) == 0);
        req.build_upstream(&out, &body, "10.0.0.7", 0, "127.0.0.1:9001", 0);
        this->check("rewrite: preserve_host=false rewrites host",
                    this->contains(&out, "\r\nHost: 127.0.0.1:9001\r\n") &&
                        !this->contains(&out, "\r\nHost: example.com\r\n"));
        req.reset();
        body.drop();
        out.drop();
    }

    /* ---- response rewriting ---- */
    {
        HttpResp resp = HttpResp();
        RespFraming fr = RespFraming();
        Buf out = Buf();
        int rc;
        rc = this->parse_resp_text(&resp,
                                   "HTTP/1.1 200 OK\r\nContent-Length: 5\r\n"
                                   "Connection: close\r\nX-A: 1\r\n\r\n");
        this->check("response: parsed",
                    rc == 0 && resp.status == 200 && resp.content_length == 5);
        resp.build_client_head(&out, "GET", 1, 1, 15000, "127.0.0.1:9001", 1, &fr);
        this->check("response: length framing", fr.mode == RF_LENGTH && fr.remaining == 5);
        this->check("response: keep-alive kept",
                    fr.keepalive == 1 && this->contains(&out, "Connection: keep-alive"));
        this->check("response: hop headers dropped",
                    !this->contains(&out, "Connection: close") &&
                        this->contains(&out, "X-A: 1\r\n"));
        this->check("response: upstream label added",
                    this->contains(&out, "X-Chaproxy-Upstream: 127.0.0.1:9001\r\n") &&
                        this->contains(&out, "X-Chaproxy-Attempts: 1\r\n"));
        resp.reset();

        rc = this->parse_resp_text(&resp, "HTTP/1.1 200 OK\r\n\r\n");
        resp.build_client_head(&out, "GET", 1, 1, 15000, "u", 1, &fr);
        this->check("response: no length falls back to close",
                    rc == 0 && fr.mode == RF_CLOSE && fr.keepalive == 0 &&
                        this->contains(&out, "Connection: close"));
        resp.reset();

        rc = this->parse_resp_text(&resp,
                                   "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n");
        resp.build_client_head(&out, "GET", 1, 1, 15000, "u", 1, &fr);
        this->check("response: chunked framing", rc == 0 && fr.mode == RF_CHUNKED);
        resp.reset();

        rc = this->parse_resp_text(&resp, "HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\n");
        resp.build_client_head(&out, "HEAD", 1, 1, 15000, "u", 1, &fr);
        this->check("response: HEAD has no body", rc == 0 && fr.mode == RF_NONE);
        resp.reset();

        rc = this->parse_resp_text(&resp, "HTTP/1.1 204 No Content\r\n\r\n");
        resp.build_client_head(&out, "GET", 1, 1, 15000, "u", 1, &fr);
        this->check("response: 204 has no body", rc == 0 && fr.mode == RF_NONE);
        resp.reset();

        rc = this->parse_resp_text(&resp, "HTTP/1.1 500 Internal Server Error\r\n"
                                          "Content-Length: 0\r\n\r\n");
        resp.build_client_head(&out, "POST", 0, 1, 15000, "u", 2, &fr);
        this->check("response: client close honoured",
                    rc == 0 && fr.mode == RF_LENGTH && fr.keepalive == 0);
        resp.reset();

        rc = this->parse_resp_text(&resp, "garbage\r\n\r\n");
        this->check("response: malformed rejected", rc == -1);
        resp.reset();
        out.drop();
    }

    /* ---- stats rendering ---- */
    {
        const char *text = "listen 127.0.0.1:18080\nupstream app\nserver 127.0.0.1:9001\n";
        Buf out = Buf();
        GlobalStats g = GlobalStats();
        int rc = this->config(text, cfg, err, sizeof(err));
        g.requests_total = 7;
        g.succeeded = 6;
        g.failed = 1;
        g.status_2xx = 6;
        g.status_5xx = 1;
        g.render_json(cfg, 1000, 3000, &out);
        this->check("stats: json renders",
                    rc == 0 && this->contains(&out, "\"mode\": \"http\"") &&
                        this->contains(&out, "\"requests\": {\"total\": 7") &&
                        this->contains(&out, "\"address\": \"127.0.0.1:9001\"") &&
                        this->contains(&out, "\"healthy\": true"));
        g.render_prometheus(cfg, 1000, 3000, &out);
        this->check("stats: prometheus renders",
                    this->contains(&out, "chaproxy_requests_total 7") &&
                        this->contains(
                            &out,
                            "chaproxy_server_healthy{pool=\"app\",server=\"127.0.0.1:9001\"} 1"));
        g.render_text(cfg, 1000, 3000, &out);
        this->check("stats: text renders",
                    this->contains(&out, "pool app") &&
                        this->contains(&out, "server 127.0.0.1:9001"));
        out.drop();
    }

    cp_log_set_stderr_ready(1);
    printf("selftest: %d checks, %d passed, %d failed\n", this->checks, this->pass, this->fail);
    if (this->fail == 0)
        printf("selftest: OK\n");
    else
        printf("selftest: FAILED\n");
    return this->fail == 0 ? 0 : 1;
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

class Cli {
    const char *config_path;
    int check_only;
    int selftest;
    int verbose;
    int quiet;

  public:
    Cli() {
        this->config_path = nullptr;
        this->check_only = 0;
        this->selftest = 0;
        this->verbose = 0;
        this->quiet = 0;
    }

    int run(int argc, char **argv);
};

int Cli::run(int argc, char **argv) {
    int i;
    char err[512];

    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--help") == 0 || strcmp(a, "-h") == 0) {
            fputs(CHAPROXY_USAGE, stdout);
            return 0;
        } else if (strcmp(a, "--version") == 0 || strcmp(a, "-V") == 0) {
            printf("chaproxy %s (C+ 0.4.0-alpha, Modern C+)\n", CHAPROXY_VERSION);
            return 0;
        } else if (strcmp(a, "--selftest") == 0) {
            this->selftest = 1;
        } else if (strcmp(a, "--check") == 0) {
            this->check_only = 1;
        } else if (strcmp(a, "--verbose") == 0 || strcmp(a, "-v") == 0) {
            this->verbose = 1;
        } else if (strcmp(a, "--quiet") == 0 || strcmp(a, "-q") == 0) {
            this->quiet = 1;
        } else if (strcmp(a, "--config") == 0 || strcmp(a, "-c") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "chaproxy: --config requires a file path\n");
                return 2;
            }
            this->config_path = argv[++i];
        } else if (strncmp(a, "--config=", 9) == 0) {
            this->config_path = a + 9;
        } else {
            fprintf(stderr, "chaproxy: unknown option '%s'\nTry 'chaproxy --help'.\n", a);
            return 2;
        }
    }
    if (this->selftest) {
        Selftest t = Selftest();
        return t.run();
    }
    if (!this->config_path) {
        fprintf(stderr, "chaproxy: missing --config <file>\nTry 'chaproxy --help'.\n");
        return 2;
    }
    {
        Proxy proxy = Proxy();
        if (proxy.cfg.load_file(this->config_path, err, sizeof(err)) != 0) {
            fprintf(stderr, "chaproxy: config error: %s\n", err);
            return 2;
        }
        if (this->verbose)
            cp_log_set_level(2);
        if (this->quiet)
            cp_log_set_level(0);
        proxy.cfg.log_level = cp_log_get_level();
        if (this->check_only) {
            printf("config OK: listen=%s mode=%s algorithm=%s pools=%d servers=%d routes=%d "
                   "retries=%d stats_listen=%s stats_path=%s\n",
                   proxy.cfg.listen_label_cstr(), cfg_mode_name(proxy.cfg.mode),
                   cfg_algo_name(proxy.cfg.algorithm), proxy.cfg.npools, proxy.cfg.nservers,
                   proxy.cfg.nroutes, proxy.cfg.retries,
                   proxy.cfg.stats_port > 0 ? proxy.cfg.stats_label_cstr() : "off",
                   proxy.cfg.stats_path_len() > 0 ? proxy.cfg.stats_path_cstr() : "off");
            return 0;
        }
        return proxy.run();
    }
}

int main(int argc, char **argv) {
    cp_log_init();
    Cli cli = Cli();
    return cli.run(argc, argv);
}
