/* cb_net_url.cp — URL parsing, RFC 3986 subset resolution and formatting.
 *
 * Wave 1, stream W1-9 (net + cli). Implements the URL helpers declared in
 * cb_net.hp. No sockets or files are touched here.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <stdint.h>

#include "../include/cb_base.hp"
#include "../include/cb_net.hp"

static char * CPLUS_NULLABLE cb_strndup(const char *s, size_t n) {
    char *p;
    if (!s) return NULL;
    p = (char *)malloc(n + 1);
    if (!p) return NULL;
    if (n > 0) memcpy(p, s, n);
    memcpy(p + n, "", 1);
    return p;
}

static char * CPLUS_NULLABLE cb_strdup(const char *s) {
    if (!s) return NULL;
    return cb_strndup(s, strlen(s));
}

static char * CPLUS_NULLABLE cb_strndup_lower(const char *s, size_t n) {
    char *p = cb_strndup(s, n);
    size_t i;
    if (!p) return NULL;
    for (i = 0; i < n; i++) p[i] = (char)tolower((unsigned char)p[i]);
    return p;
}

static int cb_is_alpha(int c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
static int cb_is_digit(int c) { return c >= '0' && c <= '9'; }

static int cb_scheme_char(int c) {
    return cb_is_alpha(c) || cb_is_digit(c) || c == '+' || c == '-' || c == '.';
}

/* Length of a leading "scheme:" prefix (including the colon), or 0. */
static size_t cb_url_scheme_prefix(const char *s) {
    size_t i = 0;
    if (!s || !cb_is_alpha((unsigned char)s[0])) return 0;
    i = 1;
    while (s[i] && cb_scheme_char((unsigned char)s[i])) i++;
    if (s[i] == ':') return i + 1;
    return 0;
}

void cb_url_drop(CbUrl *url) {
    if (!url) return;
    free(url->scheme);
    free(url->host);
    free(url->path);
    free(url->query);
    free(url->fragment);
    free(url->userinfo);
    memset(url, 0, sizeof(*url));
}

static int cb_parse_port(const char *s, size_t n, uint16_t *out) {
    unsigned long v = 0;
    size_t i;
    if (n == 0) return 0;
    for (i = 0; i < n; i++) {
        if (!cb_is_digit((unsigned char)s[i])) return -1;
        v = v * 10u + (unsigned long)(s[i] - '0');
        if (v > 65535u) return -1;
    }
    if (v == 0) return -1;
    *out = (uint16_t)v;
    return 0;
}

CbNetError cb_url_parse(CbUrl *url, const char *text) {
    char * CPLUS_NULLABLE work = NULL;
    char *p, *rest, * CPLUS_NULLABLE hash, * CPLUS_NULLABLE qmark, * CPLUS_NULLABLE slash, *at, *hostpart;
    char * CPLUS_NULLABLE authority = NULL;
    size_t scheme_len, tlen, i;
    uint16_t port = 0;
    int is_https = 0;

    if (!url) return CB_NET_ERR_URL;
    memset(url, 0, sizeof(*url));
    if (!text) return CB_NET_ERR_URL;

    /* Trim surrounding whitespace. */
    while (*text == ' ' || *text == '\t' || *text == '\r' || *text == '\n') text++;
    tlen = strlen(text);
    while (tlen > 0 && (text[tlen - 1] == ' ' || text[tlen - 1] == '\t' || text[tlen - 1] == '\r' ||
                        text[tlen - 1] == '\n'))
        tlen--;
    if (tlen == 0) return CB_NET_ERR_URL;
    work = cb_strndup(text, tlen);
    if (!work) return CB_NET_ERR_URL;

    p = strstr(work, "://");
    if (!p) {
        free(work);
        return CB_NET_ERR_URL;
    }
    scheme_len = (size_t)(p - work);
    if (scheme_len == 0) {
        free(work);
        return CB_NET_ERR_URL;
    }
    for (i = 0; i < scheme_len; i++) {
        if (i == 0 ? !cb_is_alpha((unsigned char)work[i]) : !cb_scheme_char((unsigned char)work[i])) {
            free(work);
            return CB_NET_ERR_URL;
        }
    }
    url->scheme = cb_strndup_lower(work, scheme_len);
    if (!url->scheme) {
        free(work);
        return CB_NET_ERR_URL;
    }
    if (strcmp(url->scheme, "http") == 0) {
        port = 80;
    } else if (strcmp(url->scheme, "https") == 0) {
        port = 443;
        is_https = 1;
    } else {
        cb_url_drop(url);
        free(work);
        return CB_NET_ERR_URL;
    }

    rest = p + 3;

    /* Fragment is split first: everything after the first '#'. */
    hash = strchr(rest, '#');
    if (hash) {
        if (hash[1] != '\0') {
            url->fragment = cb_strdup(hash + 1);
            if (!url->fragment) goto fail;
        }
        *hash = '\0';
    }

    /* Query is everything after the first '?' in the authority+path part. */
    qmark = strchr(rest, '?');
    if (qmark) {
        if (qmark[1] != '\0') {
            url->query = cb_strdup(qmark + 1);
            if (!url->query) goto fail;
        }
        *qmark = '\0';
    }

    slash = strchr(rest, '/');
    if (slash) {
        authority = cb_strndup(rest, (size_t)(slash - rest));
        url->path = cb_strdup(slash);
    } else {
        authority = cb_strdup(rest);
        url->path = cb_strdup("/");
    }
    if (!authority || !url->path) {
        goto fail;
    }

    at = strrchr(authority, '@');
    if (at) {
        if (at != authority) {
            url->userinfo = cb_strndup(authority, (size_t)(at - authority));
            if (!url->userinfo) {
                goto fail;
            }
        }
        hostpart = at + 1;
    } else {
        hostpart = authority;
    }

    if (hostpart[0] == '[') {
        char *close = strchr(hostpart, ']');
        if (!close) {
            goto fail;
        }
        url->host = cb_strndup_lower(hostpart + 1, (size_t)(close - hostpart - 1));
        if (!url->host) {
            goto fail;
        }
        if (close[1] == ':') {
            if (cb_parse_port(close + 2, strlen(close + 2), &port) != 0) {
                goto fail;
            }
        } else if (close[1] != '\0') {
            goto fail;
        }
    } else {
        char *colon = strrchr(hostpart, ':');
        if (colon) {
            if (cb_parse_port(colon + 1, strlen(colon + 1), &port) != 0) {
                goto fail;
            }
            url->host = cb_strndup_lower(hostpart, (size_t)(colon - hostpart));
        } else {
            url->host = cb_strndup_lower(hostpart, strlen(hostpart));
        }
        if (!url->host) {
            goto fail;
        }
    }
    free(authority);
    authority = NULL;
    free(work);
    work = NULL;

    if (url->host[0] == '\0') goto fail;
    url->port = port;
    (void)is_https;
    return CB_NET_OK;

fail:
    free(authority);
    free(work);
    cb_url_drop(url);
    return CB_NET_ERR_URL;
}

static int cb_url_is_default_port(const CbUrl *url) {
    if (!url || !url->scheme) return 0;
    if (strcmp(url->scheme, "http") == 0) return url->port == 80;
    if (strcmp(url->scheme, "https") == 0) return url->port == 443;
    return 0;
}

static void cb_url_write_authority(const CbUrl *url, CbBuf *out) {
    char portbuf[16];
    if (url->userinfo && url->userinfo[0]) {
        cb_buf_puts(out, url->userinfo);
        cb_buf_putc(out, '@');
    }
    if (url->host && strchr(url->host, ':')) {
        cb_buf_putc(out, '[');
        cb_buf_puts(out, url->host);
        cb_buf_putc(out, ']');
    } else if (url->host) {
        cb_buf_puts(out, url->host);
    }
    if (!cb_url_is_default_port(url)) {
        snprintf(portbuf, sizeof(portbuf), ":%u", (unsigned)url->port);
        cb_buf_puts(out, portbuf);
    }
}

void cb_url_to_string(const CbUrl *url, CbBuf *out) {
    if (!out) return;
    cb_buf_clear(out);
    if (!url || !url->scheme) return;
    cb_buf_puts(out, url->scheme);
    cb_buf_puts(out, "://");
    cb_url_write_authority(url, out);
    if (url->path && url->path[0]) {
        if (url->path[0] != '/') cb_buf_putc(out, '/');
        cb_buf_puts(out, url->path);
    } else {
        cb_buf_putc(out, '/');
    }
    if (url->query) {
        cb_buf_putc(out, '?');
        cb_buf_puts(out, url->query);
    }
    if (url->fragment) {
        cb_buf_putc(out, '#');
        cb_buf_puts(out, url->fragment);
    }
}

/* Normalises a path (removing . and .. segments) into `out` (cleared first). */
static void cb_url_normalize_path(const char *path, CbBuf *out) {
    const char *p = path ? path : "/";
    size_t start = 0;
    int trailing_slash = 0;
    size_t len = strlen(p);
    cb_buf_clear(out);
    if (len == 0 || p[0] != '/') {
        cb_buf_putc(out, '/');
        if (len > 0) cb_buf_puts(out, p);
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
            size_t olen = cb_buf_len(out);
            while (olen > 0 && out->data[olen - 1] != '/') olen--;
            if (olen > 0) olen--;
            if (out->data && olen < out->len) {
                out->len = olen;
                if (out->data) out->data[olen] = '\0';
            }
        } else {
            cb_buf_putc(out, '/');
            cb_buf_append(out, seg, seglen);
        }
        start = end;
    }
    if (cb_buf_len(out) == 0) cb_buf_putc(out, '/');
    if (trailing_slash && cb_buf_len(out) > 1) cb_buf_putc(out, '/');
}

CbNetError cb_url_resolve(const CbUrl *base, const char *href, CbBuf *out) {
    char * CPLUS_NULLABLE h = NULL;
    size_t hlen, prefix;
    const char *p;
    CbBuf tmp;
    CbNetError rc = CB_NET_OK;
    char * CPLUS_NULLABLE keepq = NULL;

    if (!out) return CB_NET_ERR_URL;
    cb_buf_clear(out);
    if (!href) return CB_NET_ERR_URL;
    while (*href == ' ' || *href == '\t' || *href == '\r' || *href == '\n') href++;
    hlen = strlen(href);
    while (hlen > 0 && (href[hlen - 1] == ' ' || href[hlen - 1] == '\t' || href[hlen - 1] == '\r' ||
                        href[hlen - 1] == '\n'))
        hlen--;
    h = cb_strndup(href, hlen);
    if (!h) return CB_NET_ERR_OOM;

    prefix = cb_url_scheme_prefix(h);
    if (prefix > 0) {
        /* Absolute URL with a scheme (http, https, mailto, data, ...). */
        cb_buf_append(out, h, hlen);
        free(h);
        return CB_NET_OK;
    }

    if (!base || !base->scheme || !base->host) {
        cb_buf_append(out, h, hlen);
        free(h);
        return CB_NET_OK;
    }

    cb_buf_init(&tmp);

    if (hlen == 0) {
        cb_buf_puts(out, base->scheme);
        cb_buf_puts(out, "://");
        cb_url_write_authority(base, out);
        cb_url_normalize_path(base->path ? base->path : "/", &tmp);
        cb_buf_puts(out, cb_buf_cstr(&tmp));
        if (base->query) {
            cb_buf_putc(out, '?');
            cb_buf_puts(out, base->query);
        }
        cb_buf_drop(&tmp);
        free(h);
        return CB_NET_OK;
    }

    if (h[0] == '/' && h[1] == '/') {
        cb_buf_puts(out, base->scheme);
        cb_buf_putc(out, ':');
        p = strchr(h, '#');
        if (p) {
            cb_buf_append(out, h, (size_t)(p - h));
            cb_buf_append(out, p, hlen - (size_t)(p - h));
        } else {
            cb_buf_append(out, h, hlen);
        }
        cb_buf_drop(&tmp);
        free(h);
        return CB_NET_OK;
    }

    cb_buf_puts(out, base->scheme);
    cb_buf_puts(out, "://");
    cb_url_write_authority(base, out);

    if (h[0] == '#') {
        cb_url_normalize_path(base->path ? base->path : "/", &tmp);
        cb_buf_puts(out, cb_buf_cstr(&tmp));
        if (base->query) {
            cb_buf_putc(out, '?');
            cb_buf_puts(out, base->query);
        }
        cb_buf_append(out, h, hlen);
        cb_buf_drop(&tmp);
        free(h);
        return CB_NET_OK;
    }

    if (h[0] == '?') {
        cb_url_normalize_path(base->path ? base->path : "/", &tmp);
        cb_buf_puts(out, cb_buf_cstr(&tmp));
        cb_buf_append(out, h, hlen);
        cb_buf_drop(&tmp);
        free(h);
        return CB_NET_OK;
    }

    if (h[0] == '/') {
        char *cut = strchr(h, '?');
        keepq = NULL;
        if (cut) {
            *cut = '\0';
            keepq = cut;
        }
        cb_url_normalize_path(h, &tmp);
        cb_buf_puts(out, cb_buf_cstr(&tmp));
        if (keepq) {
            cb_buf_putc(out, '?');
            cb_buf_puts(out, keepq + 1);
        }
        cb_buf_drop(&tmp);
        free(h);
        return CB_NET_OK;
    }

    {
        /* Relative path: merge with the base directory. */
        char *cut = strchr(h, '?');
        keepq = NULL;
        const char *bpath = (base->path && base->path[0]) ? base->path : "/";
        const char *lastslash = strrchr(bpath, '/');
        size_t dirlen = lastslash ? (size_t)(lastslash - bpath + 1) : 1;
        char *merged;
        if (cut) {
            *cut = '\0';
            keepq = cut;
        }
        merged = (char *)malloc(dirlen + strlen(h) + 2);
        if (!merged) {
            free(h);
            cb_buf_drop(&tmp);
            return CB_NET_ERR_OOM;
        }
        if (!lastslash) {
            merged[0] = '/';
            strcpy(merged + 1, h);
        } else {
            memcpy(merged, bpath, dirlen);
            strcpy(merged + dirlen, h);
        }
        cb_url_normalize_path(merged, &tmp);
        cb_buf_puts(out, cb_buf_cstr(&tmp));
        if (keepq) {
            cb_buf_putc(out, '?');
            cb_buf_puts(out, keepq + 1);
        }
        free(merged);
    }

    cb_buf_drop(&tmp);
    free(h);
    return rc;
}
