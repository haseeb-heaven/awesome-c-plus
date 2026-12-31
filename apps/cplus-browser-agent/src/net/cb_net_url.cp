/* cb_net_url.cp — URL parsing, RFC 3986 subset resolution and formatting.
 *
 * Wave 1, stream W1-9 (net + cli). The CbUrl class in cb_net.hp owns the
 * state and behaviour; this file holds the pure string helpers and the thin
 * cb_url_* compatibility wrappers. No sockets or files are touched here.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <stdint.h>

#include "../include/cb_base.hp"
#include "../include/cb_net.hp"

char * CPLUS_NULLABLE cb_url_strndup(const char *s, size_t n) {
    char *p;
    if (!s) return NULL;
    p = (char *)malloc(n + 1);
    if (!p) return NULL;
    if (n > 0) memcpy(p, s, n);
    memcpy(p + n, "", 1);
    return p;
}

char * CPLUS_NULLABLE cb_url_strdup(const char *s) {
    if (!s) return NULL;
    return cb_url_strndup(s, strlen(s));
}

char * CPLUS_NULLABLE cb_url_strndup_lower(const char *s, size_t n) {
    char *p = cb_url_strndup(s, n);
    size_t i;
    if (!p) return NULL;
    for (i = 0; i < n; i++) p[i] = (char)tolower((unsigned char)p[i]);
    return p;
}

int cb_url_is_alpha(int c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
int cb_url_is_digit(int c) { return c >= '0' && c <= '9'; }

int cb_url_scheme_char(int c) {
    return cb_url_is_alpha(c) || cb_url_is_digit(c) || c == '+' || c == '-' || c == '.';
}

/* Length of a leading "scheme:" prefix (including the colon), or 0. */
size_t cb_url_scheme_prefix(const char *s) {
    size_t i = 0;
    if (!s || !cb_url_is_alpha((unsigned char)s[0])) return 0;
    i = 1;
    while (s[i] && cb_url_scheme_char((unsigned char)s[i])) i++;
    if (s[i] == ':') return i + 1;
    return 0;
}

int cb_url_parse_port(const char *s, size_t n, uint16_t *out) {
    unsigned long v = 0;
    size_t i;
    if (n == 0) return 0;
    for (i = 0; i < n; i++) {
        if (!cb_url_is_digit((unsigned char)s[i])) return -1;
        v = v * 10u + (unsigned long)(s[i] - '0');
        if (v > 65535u) return -1;
    }
    if (v == 0) return -1;
    *out = (uint16_t)v;
    return 0;
}

/* Normalises a path (removing . and .. segments) into `out` (cleared first). */
void cb_url_normalize_path(const char *path, CbBuf *out) {
    const char *p = path ? path : "/";
    size_t start = 0;
    int trailing_slash = 0;
    size_t len = strlen(p);
    out->clear();
    if (len == 0 || p[0] != '/') {
        out->putc('/');
        if (len > 0) out->puts(p);
        return;
    }
    if (len > 1 && p[len - 1] == '/') trailing_slash = 1;
    while (p[start]) {
        size_t end;
        const char *seg;
        size_t seglen;
        if (p[start] == '/') {
            start++;
            continue;
        }
        end = start;
        while (p[end] && p[end] != '/') end++;
        seg = p + start;
        seglen = end - start;
        if (seglen == 1 && seg[0] == '.') {
            /* skip */
        } else if (seglen == 2 && seg[0] == '.' && seg[1] == '.') {
            /* pop last segment from out */
            size_t olen = out->length();
            while (olen > 0 && out->data[olen - 1] != '/') olen--;
            if (olen > 0) olen--;
            if (out->data && olen < out->len) {
                out->len = olen;
                if (out->data) out->data[olen] = '\0';
            }
        } else {
            out->putc('/');
            out->append(seg, seglen);
        }
        start = end;
    }
    if (out->length() == 0) out->putc('/');
    if (trailing_slash && out->length() > 1) out->putc('/');
}

/* compatibility wrappers: delegate to the CbUrl class methods */
void cb_url_drop(CbUrl *url) {
    if (!url) return;
    url->drop();
}

CbNetError cb_url_parse(CbUrl *url, const char *text) {
    if (!url) return CB_NET_ERR_URL;
    return url->parse(text);
}

void cb_url_to_string(const CbUrl *url, CbBuf *out) {
    CbUrl *m = (CbUrl *)url;
    if (!m) return;
    m->to_string(out);
}

CbNetError cb_url_resolve(const CbUrl *base, const char *href, CbBuf *out) {
    CbUrl *m = (CbUrl *)base;
    return m->resolve(href, out);
}
