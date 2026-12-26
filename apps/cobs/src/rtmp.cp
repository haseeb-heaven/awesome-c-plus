/* cobs — RTMP 1.0 publish client + FLV/AVC tag writer + AMF0 codec.
 *
 * Implements the subset a live broadcaster needs: simple handshake, chunk
 * stream (fmt 0/1/2/3), Set Chunk Size, AMF0 command encoding/decoding,
 * connect / createStream / publish, and FLV AVC video tags. No playback, no
 * RTMPE, no client-side authentication.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "cplus/cplus.h"
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>

#include "rtmp.hp"

/* ------------------------------------------------------------------ */
/* byte buffer (local)                                                 */
/* ------------------------------------------------------------------ */

typedef struct {
    uint8_t *p;
    size_t len;
    size_t cap;
    int oom;
} RB;

static void rb_init(RB *b) {
    b->p = NULL;
    b->len = 0;
    b->cap = 0;
    b->oom = 0;
}

static void rb_free(RB *b) {
    free(b->p);
    b->p = NULL;
    b->len = 0;
    b->cap = 0;
    b->oom = 0;
}

static int rb_need(RB *b, size_t extra) {
    if (b->oom) return 0;
    if (b->len + extra <= b->cap) return 1;
    size_t ncap = b->cap > 0 ? b->cap * 2 : 256;
    while (ncap < b->len + extra) ncap *= 2;
    uint8_t *np = (uint8_t *)realloc(b->p, ncap);
    if (np == NULL) {
        b->oom = 1;
        return 0;
    }
    b->p = np;
    b->cap = ncap;
    return 1;
}

static void rb_u8(RB *b, uint32_t v) {
    if (!rb_need(b, 1)) return;
    b->p[b->len] = (uint8_t)(v & 0xFF);
    b->len += 1;
}

static void rb_u16(RB *b, uint32_t v) {
    if (!rb_need(b, 2)) return;
    b->p[b->len] = (uint8_t)((v >> 8) & 0xFF);
    b->p[b->len + 1] = (uint8_t)(v & 0xFF);
    b->len += 2;
}

static void rb_u32(RB *b, uint32_t v) {
    if (!rb_need(b, 4)) return;
    b->p[b->len] = (uint8_t)((v >> 24) & 0xFF);
    b->p[b->len + 1] = (uint8_t)((v >> 16) & 0xFF);
    b->p[b->len + 2] = (uint8_t)((v >> 8) & 0xFF);
    b->p[b->len + 3] = (uint8_t)(v & 0xFF);
    b->len += 4;
}

static void rb_bytes(RB *b, const void *src, size_t n) {
    if (!rb_need(b, n)) return;
    memcpy(b->p + b->len, src, n);
    b->len += n;
}

static uint16_t rb_rd16(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static uint32_t rb_rd32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

/* ------------------------------------------------------------------ */
/* AMF0                                                                */
/* ------------------------------------------------------------------ */

static void amf_number(RB *b, double v) {
    rb_u8(b, 0x00);
    uint64_t bits = 0;
    memcpy(&bits, &v, 8);
    rb_u32(b, (uint32_t)(bits >> 32));
    rb_u32(b, (uint32_t)(bits & 0xFFFFFFFFu));
}

static void amf_boolean(RB *b, int v) {
    rb_u8(b, 0x01);
    rb_u8(b, v ? 1 : 0);
}

static void amf_null(RB *b) {
    rb_u8(b, 0x05);
}

static void amf_string(RB *b, const char *s) {
    size_t n = strlen(s);
    if (n > 65535) n = 65535;
    rb_u8(b, 0x02);
    rb_u16(b, (uint32_t)n);
    rb_bytes(b, s, n);
}

static void amf_key(RB *b, const char *k) {
    size_t n = strlen(k);
    if (n > 65535) n = 65535;
    rb_u16(b, (uint32_t)n);
    rb_bytes(b, k, n);
}

static void amf_obj_begin(RB *b) {
    rb_u8(b, 0x03);
}

static void amf_obj_end(RB *b) {
    rb_u8(b, 0x00);
    rb_u8(b, 0x00);
    rb_u8(b, 0x09);
}

typedef struct {
    int type; /* 0 number, 1 bool, 2 string, 3 object, 5 null, 6 undefined */
    double num;
    char str[512];
} AmfVal;

typedef struct {
    AmfVal vals[16];
    int nvals;
    char method[64];
    char code[256];
    char desc[256];
    int ok;
} AmfDoc;

static double amf_rd_double(const uint8_t *p) {
    uint64_t bits = ((uint64_t)rb_rd32(p) << 32) | (uint64_t)rb_rd32(p + 4);
    double v = 0.0;
    memcpy(&v, &bits, 8);
    return v;
}

static int amf_parse_value(const uint8_t *p, size_t len, size_t *off, AmfDoc *doc,
                           int depth, int top, CPLUS_NULLABLE const char *key);

static int amf_parse_object(const uint8_t *p, size_t len, size_t *off, AmfDoc *doc, int depth) {
    while (*off + 2 <= len) {
        uint32_t kl = rb_rd16(p + *off);
        *off += 2;
        if (kl == 0 && *off < len && p[*off] == 0x09) {
            *off += 1;
            return 1;
        }
        if (*off + kl > len) return 0;
        char key[128];
        size_t kn = kl < 127 ? kl : 127;
        memcpy(key, p + *off, kn);
        key[kn] = '\0';
        *off += kl;
        if (!amf_parse_value(p, len, off, doc, depth + 1, 0, key)) return 0;
    }
    return 0;
}

static int amf_parse_value(const uint8_t *p, size_t len, size_t *off, AmfDoc *doc,
                           int depth, int top, CPLUS_NULLABLE const char *key) {
    (void)key;
    if (depth > 8 || *off >= len) return 0;
    uint8_t t = p[*off];
    *off += 1;
    CPLUS_NULLABLE AmfVal *slot = NULL;
    if (top && doc->nvals < 16) {
        slot = &doc->vals[doc->nvals];
        memset(slot, 0, sizeof(*slot));
    }
    if (t == 0x00) {
        if (*off + 8 > len) return 0;
        double d = amf_rd_double(p + *off);
        *off += 8;
        if (slot != NULL) { slot->type = 0; slot->num = d; doc->nvals++; }
        return 1;
    }
    if (t == 0x01) {
        if (*off + 1 > len) return 0;
        uint8_t v = p[*off];
        *off += 1;
        if (slot != NULL) { slot->type = 1; slot->num = (double)v; doc->nvals++; }
        return 1;
    }
    if (t == 0x02) {
        if (*off + 2 > len) return 0;
        uint32_t sl = rb_rd16(p + *off);
        *off += 2;
        if (*off + sl > len) return 0;
        char tmp[512];
        size_t cn = sl < 511 ? sl : 511;
        memcpy(tmp, p + *off, cn);
        tmp[cn] = '\0';
        *off += sl;
        if (slot != NULL) {
            slot->type = 2;
            snprintf(slot->str, sizeof(slot->str), "%s", tmp);
            doc->nvals++;
            if (doc->nvals == 1) snprintf(doc->method, sizeof(doc->method), "%s", tmp);
        }
        if (key != NULL) {
            if (strcmp(key, "code") == 0) snprintf(doc->code, sizeof(doc->code), "%s", tmp);
            else if (strcmp(key, "description") == 0) snprintf(doc->desc, sizeof(doc->desc), "%s", tmp);
        }
        return 1;
    }
    if (t == 0x03) {
        if (slot != NULL) { slot->type = 3; doc->nvals++; }
        return amf_parse_object(p, len, off, doc, depth);
    }
    if (t == 0x05 || t == 0x06) {
        if (slot != NULL) { slot->type = t; doc->nvals++; }
        return 1;
    }
    if (t == 0x08) {
        if (*off + 4 > len) return 0;
        *off += 4;
        if (slot != NULL) { slot->type = 8; doc->nvals++; }
        return amf_parse_object(p, len, off, doc, depth);
    }
    if (t == 0x0A) {
        if (*off + 4 > len) return 0;
        uint32_t n = rb_rd32(p + *off);
        *off += 4;
        if (slot != NULL) { slot->type = 10; doc->nvals++; }
        for (uint32_t i = 0; i < n && i < 256; i++) {
            if (!amf_parse_value(p, len, off, doc, depth + 1, 0, NULL)) return 0;
        }
        return 1;
    }
    if (t == 0x0B) {
        if (*off + 10 > len) return 0;
        *off += 10;
        if (slot != NULL) { slot->type = 11; doc->nvals++; }
        return 1;
    }
    return 0;
}

static int amf_decode(const uint8_t *p, size_t len, AmfDoc *doc) {
    memset(doc, 0, sizeof(*doc));
    size_t off = 0;
    if (len >= 1 && p[0] == 0x00) {
        /* AMF3 marker: not used by RTMP command messages we handle */
    }
    while (off < len) {
        if (!amf_parse_value(p, len, &off, doc, 0, doc->nvals < 16, NULL)) break;
    }
    doc->ok = doc->nvals > 0;
    return doc->ok;
}

/* ------------------------------------------------------------------ */
/* socket + chunk stream                                               */
/* ------------------------------------------------------------------ */

typedef struct {
    int active;
    uint32_t ts;
    uint32_t len;
    uint8_t type;
    uint32_t sid;
    uint32_t got;
    uint8_t *buf;
    size_t cap;
} RInStream;

struct CobsRtmp {
    int fd;
    int chunk_out;
    int chunk_in;
    uint32_t stream_id;
    int published;
    uint64_t bytes_sent;
    uint64_t messages_sent;
    uint64_t video_frames;
    uint64_t video_bytes;
    char host[256];
    int port;
    char app[256];
    char key[256];
    char last_code[256];
    RB scratch;
    RInStream in[64];
};

static int net_send_all(int fd, const uint8_t *buf, size_t n) {
    size_t off = 0;
    while (off < n) {
        ssize_t k = send(fd, buf + off, n - off, 0);
        if (k < 0) {
            if (errno == EINTR) continue;
            return 0;
        }
        if (k == 0) return 0;
        off += (size_t)k;
    }
    return 1;
}

static int net_recv_all(int fd, uint8_t *buf, size_t n) {
    size_t off = 0;
    while (off < n) {
        ssize_t k = recv(fd, buf + off, n - off, 0);
        if (k < 0) {
            if (errno == EINTR) continue;
            return 0;
        }
        if (k == 0) return 0;
        off += (size_t)k;
    }
    return 1;
}

static void rtmp_set_err(char *err, size_t cap, const char *msg) {
    if (err != NULL && cap > 0) snprintf(err, cap, "%s", msg);
}

int rtmp_parse_url(const char *url, char *host, size_t hostcap, int *port,
                   char *app, size_t appcap, char *err, size_t errcap) {
    if (url == NULL || strncmp(url, "rtmp://", 7) != 0) {
        rtmp_set_err(err, errcap, "URL must start with rtmp://");
        return RTMP_ERR_ARG;
    }
    const char *p = url + 7;
    const char *slash = strchr(p, '/');
    size_t hp_len = slash != NULL ? (size_t)(slash - p) : strlen(p);
    if (hp_len == 0) {
        rtmp_set_err(err, errcap, "URL has no host");
        return RTMP_ERR_ARG;
    }
    char hp[256];
    if (hp_len >= sizeof(hp)) {
        rtmp_set_err(err, errcap, "host is too long");
        return RTMP_ERR_ARG;
    }
    memcpy(hp, p, hp_len);
    hp[hp_len] = '\0';
    int prt = 1935;
    char *colon = strchr(hp, ':');
    if (colon != NULL) {
        *colon = '\0';
        CPLUS_NULLABLE char *end = NULL;
        long v = strtol(colon + 1, &end, 10);
        if (end == colon + 1 || v < 1 || v > 65535) {
            rtmp_set_err(err, errcap, "URL has an invalid port");
            return RTMP_ERR_ARG;
        }
        prt = (int)v;
    }
    if (hp[0] == '\0') {
        rtmp_set_err(err, errcap, "URL has no host");
        return RTMP_ERR_ARG;
    }
    snprintf(host, hostcap, "%s", hp);
    *port = prt;
    const char *app_start = slash != NULL ? slash + 1 : "";
    size_t alen = strlen(app_start);
    while (alen > 0 && app_start[alen - 1] == '/') alen--;
    if (alen == 0) {
        snprintf(app, appcap, "live");
    } else {
        size_t cn = alen < appcap - 1 ? alen : appcap - 1;
        memcpy(app, app_start, cn);
        app[cn] = '\0';
    }
    return RTMP_OK;
}

static int rtmp_tcp_connect(const char *host, int port, char *err, size_t errcap) {
    char portstr[16];
    snprintf(portstr, sizeof(portstr), "%d", port);
    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo * CPLUS_NULLABLE res = NULL;
    int gai = getaddrinfo(host, portstr, &hints, &res);
    if (gai != 0 || res == NULL) {
        rtmp_set_err(err, errcap, "cannot resolve host");
        return -1;
    }
    int fd = -1;
    for (struct addrinfo *ai = res; ai != NULL; ai = ai->ai_next) {
        int s = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (s < 0) continue;
        if (connect(s, ai->ai_addr, ai->ai_addrlen) == 0) {
            fd = s;
            break;
        }
        close(s);
    }
    freeaddrinfo(res);
    if (fd < 0) {
        rtmp_set_err(err, errcap, "cannot connect to the RTMP server");
        return -1;
    }
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
    struct timeval tv;
    tv.tv_sec = 8;
    tv.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    tv.tv_sec = 8;
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    return fd;
}

static int rtmp_handshake(int fd, char *err, size_t errcap) {
    uint8_t c0c1[1537];
    memset(c0c1, 0, sizeof(c0c1));
    c0c1[0] = 0x03;
    for (size_t i = 9; i < 1537; i++) c0c1[i] = (uint8_t)(rand() & 0xFF);
    if (!net_send_all(fd, c0c1, sizeof(c0c1))) {
        rtmp_set_err(err, errcap, "handshake: failed to send C0/C1");
        return 0;
    }
    uint8_t s0[1];
    uint8_t *s1 = (uint8_t *)malloc(1536);
    uint8_t *s2 = (uint8_t *)malloc(1536);
    if (s1 == NULL || s2 == NULL) {
        free(s1);
        free(s2);
        rtmp_set_err(err, errcap, "out of memory");
        return 0;
    }
    int ok = net_recv_all(fd, s0, 1) && net_recv_all(fd, s1, 1536) && net_recv_all(fd, s2, 1536);
    if (!ok) {
        free(s1);
        free(s2);
        rtmp_set_err(err, errcap, "handshake: server closed the connection");
        return 0;
    }
    if (s0[0] != 0x03) {
        free(s1);
        free(s2);
        rtmp_set_err(err, errcap, "handshake: unsupported RTMP version");
        return 0;
    }
    if (!net_send_all(fd, s1, 1536)) {
        free(s1);
        free(s2);
        rtmp_set_err(err, errcap, "handshake: failed to send C2");
        return 0;
    }
    free(s1);
    free(s2);
    return 1;
}

static int rtmp_send_message(CobsRtmp *r, int csid, int type, uint32_t stream_id,
                             uint32_t ts_ms, const uint8_t *payload, size_t len) {
    if (len > 0xFFFFFFu) return 0;
    uint8_t hdr[16];
    size_t hlen = 0;
    hdr[hlen] = (uint8_t)(csid & 0x3F);
    hlen++;
    hdr[hlen] = (uint8_t)((ts_ms >> 16) & 0xFF);
    hdr[hlen + 1] = (uint8_t)((ts_ms >> 8) & 0xFF);
    hdr[hlen + 2] = (uint8_t)(ts_ms & 0xFF);
    hlen += 3;
    hdr[hlen] = (uint8_t)((len >> 16) & 0xFF);
    hdr[hlen + 1] = (uint8_t)((len >> 8) & 0xFF);
    hdr[hlen + 2] = (uint8_t)(len & 0xFF);
    hlen += 3;
    hdr[hlen] = (uint8_t)type;
    hlen++;
    hdr[hlen] = (uint8_t)(stream_id & 0xFF);
    hdr[hlen + 1] = (uint8_t)((stream_id >> 8) & 0xFF);
    hdr[hlen + 2] = (uint8_t)((stream_id >> 16) & 0xFF);
    hdr[hlen + 3] = (uint8_t)((stream_id >> 24) & 0xFF);
    hlen += 4;
    if (!net_send_all(r->fd, hdr, hlen)) return 0;
    size_t sent = 0;
    size_t chunk = r->chunk_out > 0 ? (size_t)r->chunk_out : 128;
    while (sent < len) {
        size_t n = len - sent;
        if (n > chunk) n = chunk;
        if (!net_send_all(r->fd, payload + sent, n)) return 0;
        sent += n;
        if (sent < len) {
            uint8_t cont = (uint8_t)(0xC0 | (csid & 0x3F));
            if (!net_send_all(r->fd, &cont, 1)) return 0;
        }
    }
    r->bytes_sent += (uint64_t)(hlen + len);
    r->messages_sent++;
    return 1;
}

static int rtmp_read_message(CobsRtmp *r, uint8_t **payload, uint32_t *plen,
                             uint8_t *ptype, uint32_t *pts, uint32_t *psid) {
    uint8_t b0 = 0;
    if (!net_recv_all(r->fd, &b0, 1)) return 0;
    int fmt = (b0 >> 6) & 3;
    int csid = b0 & 0x3F;
    if (csid == 0) {
        uint8_t e = 0;
        if (!net_recv_all(r->fd, &e, 1)) return 0;
        csid = 64 + (int)e;
    } else if (csid == 1) {
        uint8_t e[2] = { 0, 0 };
        if (!net_recv_all(r->fd, e, 2)) return 0;
        csid = 64 + (int)e[0] + 256 * (int)e[1];
    }
    if (csid < 0 || csid >= 64) return 0;
    RInStream *s = &r->in[csid];
    if (!s->active) {
        memset(s, 0, sizeof(*s));
        s->active = 1;
    }
    if (fmt == 0) {
        uint8_t m[11] = { 0 };
        if (!net_recv_all(r->fd, m, 11)) return 0;
        s->ts = ((uint32_t)m[0] << 16) | ((uint32_t)m[1] << 8) | (uint32_t)m[2];
        s->len = ((uint32_t)m[3] << 16) | ((uint32_t)m[4] << 8) | (uint32_t)m[5];
        s->type = m[6];
        s->sid = (uint32_t)m[7] | ((uint32_t)m[8] << 8) | ((uint32_t)m[9] << 16) | ((uint32_t)m[10] << 24);
        s->got = 0;
    } else if (fmt == 1) {
        uint8_t m[7] = { 0 };
        if (!net_recv_all(r->fd, m, 7)) return 0;
        uint32_t delta = ((uint32_t)m[0] << 16) | ((uint32_t)m[1] << 8) | (uint32_t)m[2];
        s->ts += delta;
        s->len = ((uint32_t)m[3] << 16) | ((uint32_t)m[4] << 8) | (uint32_t)m[5];
        s->type = m[6];
        s->got = 0;
    } else if (fmt == 2) {
        uint8_t m[3] = { 0 };
        if (!net_recv_all(r->fd, m, 3)) return 0;
        uint32_t delta = ((uint32_t)m[0] << 16) | ((uint32_t)m[1] << 8) | (uint32_t)m[2];
        s->ts += delta;
        s->got = 0;
    }
    if (s->len == 0) return 0;
    if (s->cap < (size_t)s->len) {
        uint8_t *nb = (uint8_t *)realloc(s->buf, (size_t)s->len);
        if (nb == NULL) return 0;
        s->buf = nb;
        s->cap = (size_t)s->len;
    }
    size_t want = (size_t)s->len - (size_t)s->got;
    if (want > (size_t)r->chunk_in) want = (size_t)r->chunk_in;
    if (want > 0) {
        if (!net_recv_all(r->fd, s->buf + s->got, want)) return 0;
        s->got += (uint32_t)want;
    }
    if (s->got >= s->len) {
        *payload = s->buf;
        *plen = s->len;
        *ptype = s->type;
        *pts = s->ts;
        *psid = s->sid;
        s->got = 0;
        return 1;
    }
    return -1; /* partial message: keep reading */
}

static int rtmp_set_chunk_out(CobsRtmp *r, int size) {
    /* protocol control message on csid 2: fmt 0, type 1, 4-byte chunk size */
    uint8_t hdr[12];
    hdr[0] = 2;
    hdr[1] = 0;
    hdr[2] = 0;
    hdr[3] = 0;
    hdr[4] = 0;
    hdr[5] = 0;
    hdr[6] = 4;
    hdr[7] = 1;
    hdr[8] = 0;
    hdr[9] = 0;
    hdr[10] = 0;
    hdr[11] = 0;
    uint8_t body[4];
    body[0] = (uint8_t)((size >> 24) & 0xFF);
    body[1] = (uint8_t)((size >> 16) & 0xFF);
    body[2] = (uint8_t)((size >> 8) & 0xFF);
    body[3] = (uint8_t)(size & 0xFF);
    if (!net_send_all(r->fd, hdr, 12) || !net_send_all(r->fd, body, 4)) return 0;
    r->bytes_sent += 16;
    r->messages_sent++;
    r->chunk_out = size;
    return 1;
}

static int rtmp_pump(CobsRtmp *r, int want_tx, CPLUS_NULLABLE const char *want_method, AmfDoc *doc,
                     char *err, size_t errcap) {
    uint8_t *payload = NULL;
    uint32_t plen = 0;
    uint8_t ptype = 0;
    uint32_t pts = 0, psid = 0;
    for (int guard = 0; guard < 64; guard++) {
        int rc = rtmp_read_message(r, &payload, &plen, &ptype, &pts, &psid);
        if (rc == 0) {
            rtmp_set_err(err, errcap, "server closed the connection or timed out");
            return 0;
        }
        if (rc < 0) continue;
        if (ptype == 1 && plen >= 4) {
            uint32_t cs = rb_rd32(payload);
            if (cs >= 64 && cs <= 0x7FFFFFFF) r->chunk_in = (int)cs;
            continue;
        }
        if (ptype == 20 || ptype == 17) {
            size_t skip = ptype == 17 ? 1 : 0;
            AmfDoc d;
            if (plen <= skip) continue;
            if (!amf_decode(payload + skip, plen - skip, &d)) continue;
            if (d.nvals >= 1 && d.vals[0].type == 2) {
                if (strcmp(d.vals[0].str, "_error") == 0) {
                    *doc = d;
                    snprintf(r->last_code, sizeof(r->last_code), "%s", d.code[0] ? d.code : "error");
                    return 2;
                }
            }
            if (d.nvals >= 2 && d.vals[1].type == 0) {
                int tx = (int)d.vals[1].num;
                if (want_tx >= 0 && tx == want_tx) {
                    *doc = d;
                    return 1;
                }
            }
            if (want_method != NULL && d.nvals >= 1 && d.vals[0].type == 2 &&
                strcmp(d.vals[0].str, want_method) == 0) {
                *doc = d;
                return 1;
            }
        }
    }
    rtmp_set_err(err, errcap, "server did not answer the command");
    return 0;
}

/* ------------------------------------------------------------------ */
/* public API                                                          */
/* ------------------------------------------------------------------ */

CobsRtmp *rtmp_connect(const char *url, const char *key, char *err, size_t errcap) {
    if (err != NULL && errcap > 0) err[0] = '\0';
    CobsRtmp *r = (CobsRtmp *)calloc(1, sizeof(CobsRtmp));
    if (r == NULL) {
        rtmp_set_err(err, errcap, "out of memory");
        return NULL;
    }
    r->fd = -1;
    rb_init(&r->scratch);
    if (rtmp_parse_url(url, r->host, sizeof(r->host), &r->port, r->app, sizeof(r->app), err, errcap) != RTMP_OK) {
        rtmp_close(r);
        return NULL;
    }
    if (key == NULL || key[0] == '\0') key = "live";
    snprintf(r->key, sizeof(r->key), "%s", key);

    r->fd = rtmp_tcp_connect(r->host, r->port, err, errcap);
    if (r->fd < 0) {
        rtmp_close(r);
        return NULL;
    }
    if (!rtmp_handshake(r->fd, err, errcap)) {
        rtmp_close(r);
        return NULL;
    }
    r->chunk_in = 128;
    r->chunk_out = 128;
    if (!rtmp_set_chunk_out(r, 65536)) {
        rtmp_set_err(err, errcap, "failed to send Set Chunk Size");
        rtmp_close(r);
        return NULL;
    }

    /* connect */
    RB b;
    rb_init(&b);
    amf_string(&b, "connect");
    amf_number(&b, 1.0);
    amf_obj_begin(&b);
    amf_key(&b, "app");
    amf_string(&b, r->app);
    amf_key(&b, "type");
    amf_string(&b, "nonprivate");
    amf_key(&b, "flashVer");
    amf_string(&b, "FMLE/3.0 (compatible; cobs 1.0)");
    amf_key(&b, "tcUrl");
    amf_string(&b, url);
    amf_obj_end(&b);
    if (b.oom || !rtmp_send_message(r, 3, 20, 0, 0, b.p, b.len)) {
        rb_free(&b);
        rtmp_set_err(err, errcap, "failed to send connect");
        rtmp_close(r);
        return NULL;
    }
    rb_free(&b);

    AmfDoc doc;
    int got = rtmp_pump(r, 1, NULL, &doc, err, errcap);
    if (got == 2 || (got == 1 && doc.nvals >= 1 && strcmp(doc.vals[0].str, "_result") != 0)) {
        char msg[400];
        snprintf(msg, sizeof(msg), "server rejected connect: %s %s", doc.code, doc.desc);
        rtmp_set_err(err, errcap, msg);
        rtmp_close(r);
        return NULL;
    }
    if (got != 1) {
        rtmp_close(r);
        return NULL;
    }
    snprintf(r->last_code, sizeof(r->last_code), "%s", doc.code);
    if (doc.code[0] != '\0' && strstr(doc.code, "Success") == NULL) {
        char msg[400];
        snprintf(msg, sizeof(msg), "server rejected connect: %s %s", doc.code, doc.desc);
        rtmp_set_err(err, errcap, msg);
        rtmp_close(r);
        return NULL;
    }

    /* releaseStream + FCPublish (best effort, as FMLE sends them) */
    rb_init(&b);
    amf_string(&b, "releaseStream");
    amf_number(&b, 2.0);
    amf_null(&b);
    amf_string(&b, r->key);
    rtmp_send_message(r, 3, 20, 0, 0, b.p, b.len);
    rb_free(&b);

    rb_init(&b);
    amf_string(&b, "FCPublish");
    amf_number(&b, 3.0);
    amf_null(&b);
    amf_string(&b, r->key);
    rtmp_send_message(r, 3, 20, 0, 0, b.p, b.len);
    rb_free(&b);

    rb_init(&b);
    amf_string(&b, "createStream");
    amf_number(&b, 4.0);
    amf_null(&b);
    if (b.oom || !rtmp_send_message(r, 3, 20, 0, 0, b.p, b.len)) {
        rb_free(&b);
        rtmp_set_err(err, errcap, "failed to send createStream");
        rtmp_close(r);
        return NULL;
    }
    rb_free(&b);

    got = rtmp_pump(r, 4, NULL, &doc, err, errcap);
    if (got != 1) {
        if (got == 2) {
            char msg[400];
            snprintf(msg, sizeof(msg), "server rejected createStream: %s %s", doc.code, doc.desc);
            rtmp_set_err(err, errcap, msg);
        }
        rtmp_close(r);
        return NULL;
    }
    int stream_id = 0;
    if (doc.nvals >= 4 && doc.vals[3].type == 0) stream_id = (int)doc.vals[3].num;
    if (stream_id <= 0) {
        rtmp_set_err(err, errcap, "server returned no stream id");
        rtmp_close(r);
        return NULL;
    }
    r->stream_id = (uint32_t)stream_id;

    /* publish */
    rb_init(&b);
    amf_string(&b, "publish");
    amf_number(&b, 0.0);
    amf_null(&b);
    amf_string(&b, r->key);
    amf_string(&b, "live");
    if (b.oom || !rtmp_send_message(r, 3, 20, (uint32_t)stream_id, 0, b.p, b.len)) {
        rb_free(&b);
        rtmp_set_err(err, errcap, "failed to send publish");
        rtmp_close(r);
        return NULL;
    }
    rb_free(&b);

    got = rtmp_pump(r, -1, "onStatus", &doc, err, errcap);
    if (got != 1) {
        if (got == 2) {
            char msg[400];
            snprintf(msg, sizeof(msg), "server rejected publish: %s %s", doc.code, doc.desc);
            rtmp_set_err(err, errcap, msg);
        }
        rtmp_close(r);
        return NULL;
    }
    snprintf(r->last_code, sizeof(r->last_code), "%s", doc.code);
    if (strcmp(doc.code, "NetStream.Publish.Start") != 0) {
        char msg[400];
        snprintf(msg, sizeof(msg), "publish refused: %s %s", doc.code, doc.desc);
        rtmp_set_err(err, errcap, msg);
        rtmp_close(r);
        return NULL;
    }
    r->published = 1;
    return r;
}

int rtmp_send_avc_header(CobsRtmp *r, const uint8_t *sps, int sps_len,
                         const uint8_t *pps, int pps_len, char *err, size_t errcap) {
    if (r == NULL || !r->published || sps == NULL || pps == NULL || sps_len < 4 || pps_len < 1) {
        rtmp_set_err(err, errcap, "invalid AVC parameter sets");
        return RTMP_ERR_ARG;
    }
    RB b;
    rb_init(&b);
    rb_u8(&b, 0x17);
    rb_u8(&b, 0x00);
    rb_u8(&b, 0x00);
    rb_u8(&b, 0x00);
    rb_u8(&b, 0x00);
    rb_u8(&b, 0x01);
    rb_u8(&b, sps[1]);
    rb_u8(&b, sps[2]);
    rb_u8(&b, sps[3]);
    rb_u8(&b, 0xFF);
    rb_u8(&b, 0xE1);
    rb_u16(&b, (uint32_t)sps_len);
    rb_bytes(&b, sps, (size_t)sps_len);
    rb_u8(&b, 1);
    rb_u16(&b, (uint32_t)pps_len);
    rb_bytes(&b, pps, (size_t)pps_len);
    int ok = !b.oom && rtmp_send_message(r, 4, 9, r->stream_id, 0, b.p, b.len);
    rb_free(&b);
    if (!ok) {
        rtmp_set_err(err, errcap, "failed to send the AVC sequence header");
        return RTMP_ERR_NET;
    }
    return RTMP_OK;
}

int rtmp_send_video(CobsRtmp *r, const uint8_t *avcc, size_t len, int64_t pts_us,
                    int is_key, char *err, size_t errcap) {
    if (r == NULL || !r->published || avcc == NULL || len == 0) {
        rtmp_set_err(err, errcap, "stream is not published");
        return RTMP_ERR_ARG;
    }
    if (r->scratch.cap < len + 5) {
        uint8_t *nb = (uint8_t *)realloc(r->scratch.p, len + 5);
        if (nb == NULL) {
            rtmp_set_err(err, errcap, "out of memory");
            return RTMP_ERR_NET;
        }
        r->scratch.p = nb;
        r->scratch.cap = len + 5;
    }
    if (r->scratch.p == NULL) {
        rtmp_set_err(err, errcap, "out of memory");
        return RTMP_ERR_NET;
    }
    r->scratch.p[0] = is_key ? 0x17 : 0x27;
    r->scratch.p[1] = 0x01;
    r->scratch.p[2] = 0x00;
    r->scratch.p[3] = 0x00;
    r->scratch.p[4] = 0x00;
    memcpy(r->scratch.p + 5, avcc, len);
    uint32_t ts_ms = (uint32_t)(pts_us / 1000);
    if (ts_ms > 0xFFFFFFu) ts_ms &= 0xFFFFFFu;
    if (!rtmp_send_message(r, 4, 9, r->stream_id, ts_ms, r->scratch.p, len + 5)) {
        rtmp_set_err(err, errcap, "connection lost while publishing video");
        return RTMP_ERR_NET;
    }
    r->video_frames++;
    r->video_bytes += (uint64_t)len;
    return RTMP_OK;
}

void rtmp_drain(CobsRtmp *r) {
    if (r == NULL || r->fd < 0) return;
    uint8_t buf[4096];
    for (int i = 0; i < 16; i++) {
        ssize_t k = recv(r->fd, buf, sizeof(buf), MSG_DONTWAIT);
        if (k <= 0) break;
    }
}

void rtmp_close(CobsRtmp *r) {
    if (r == NULL) return;
    if (r->fd >= 0) {
        if (r->published) {
            RB b;
            rb_init(&b);
            amf_string(&b, "FCUnpublish");
            amf_number(&b, 0.0);
            amf_null(&b);
            amf_string(&b, r->key);
            rtmp_send_message(r, 3, 20, 0, 0, b.p, b.len);
            rb_free(&b);
            rb_init(&b);
            amf_string(&b, "deleteStream");
            amf_number(&b, 0.0);
            amf_null(&b);
            amf_number(&b, (double)r->stream_id);
            rtmp_send_message(r, 3, 20, 0, 0, b.p, b.len);
            rb_free(&b);
        }
        close(r->fd);
        r->fd = -1;
    }
    for (int i = 0; i < 64; i++) free(r->in[i].buf);
    rb_free(&r->scratch);
    free(r);
}

int64_t rtmp_bytes_sent(const CobsRtmp *r) {
    return r != NULL ? (int64_t)r->bytes_sent : 0;
}

int64_t rtmp_video_frames(const CobsRtmp *r) {
    return r != NULL ? (int64_t)r->video_frames : 0;
}

int rtmp_last_server_code(const CobsRtmp *r, char *buf, size_t cap) {
    if (r == NULL || buf == NULL || cap == 0) return 0;
    snprintf(buf, cap, "%s", r->last_code);
    return 1;
}

/* ------------------------------------------------------------------ */
/* offline selftest                                                    */
/* ------------------------------------------------------------------ */

int rtmp_selftest(char *report, size_t cap) {
    int passed = 0;
    int total = 0;
    char detail[512];
    detail[0] = '\0';

    char host[128], app[128], err[128];
    int port = 0;
    total++;
    if (rtmp_parse_url("rtmp://example.com/live", host, sizeof(host), &port, app, sizeof(app), err, sizeof(err)) == RTMP_OK &&
        strcmp(host, "example.com") == 0 && port == 1935 && strcmp(app, "live") == 0) {
        passed++;
    } else {
        strncat(detail, "url1 ", sizeof(detail) - strlen(detail) - 1);
    }
    total++;
    if (rtmp_parse_url("rtmp://ingest.example.org:1936/app/sub/", host, sizeof(host), &port, app, sizeof(app), err, sizeof(err)) == RTMP_OK &&
        strcmp(host, "ingest.example.org") == 0 && port == 1936 && strcmp(app, "app/sub") == 0) {
        passed++;
    } else {
        strncat(detail, "url2 ", sizeof(detail) - strlen(detail) - 1);
    }
    total++;
    if (rtmp_parse_url("http://example.com/live", host, sizeof(host), &port, app, sizeof(app), err, sizeof(err)) != RTMP_OK) passed++;
    else strncat(detail, "url3 ", sizeof(detail) - strlen(detail) - 1);
    total++;
    if (rtmp_parse_url("rtmp://example.com:notaport/live", host, sizeof(host), &port, app, sizeof(app), err, sizeof(err)) != RTMP_OK) passed++;
    else strncat(detail, "url4 ", sizeof(detail) - strlen(detail) - 1);
    total++;
    if (rtmp_parse_url("rtmp://hostonly", host, sizeof(host), &port, app, sizeof(app), err, sizeof(err)) == RTMP_OK &&
        strcmp(app, "live") == 0) passed++;
    else strncat(detail, "url5 ", sizeof(detail) - strlen(detail) - 1);

    /* AMF0 round trip */
    RB b;
    rb_init(&b);
    amf_string(&b, "connect");
    amf_number(&b, 1.0);
    amf_obj_begin(&b);
    amf_key(&b, "app");
    amf_string(&b, "live");
    amf_key(&b, "code");
    amf_string(&b, "NetConnection.Connect.Success");
    amf_key(&b, "description");
    amf_string(&b, "ok");
    amf_obj_end(&b);
    AmfDoc doc;
    total++;
    if (!b.oom && amf_decode(b.p, b.len, &doc) && doc.nvals == 3 &&
        strcmp(doc.vals[0].str, "connect") == 0 && doc.vals[1].num == 1.0 &&
        doc.vals[2].type == 3 && strcmp(doc.code, "NetConnection.Connect.Success") == 0 &&
        strcmp(doc.desc, "ok") == 0) {
        passed++;
    } else {
        strncat(detail, "amf ", sizeof(detail) - strlen(detail) - 1);
    }
    rb_free(&b);

    total++;
    if (amf_decode((const uint8_t *)"\x02\x00\x17NetStream.Publish.Start", 26, &doc) && doc.nvals == 1 && strcmp(doc.method, "NetStream.Publish.Start") == 0) passed++;
    else strncat(detail, "amfstr ", sizeof(detail) - strlen(detail) - 1);

    if (report != NULL && cap > 0) {
        snprintf(report, cap, "%d/%d URL + AMF0 checks passed%s%s", passed, total,
                 detail[0] != '\0' ? " (failed: " : "", detail[0] != '\0' ? ")" : "");
    }
    return passed == total ? 0 : 1;
}
