/* cb_extract_url.cp — URL resolution (port of upstream pkg/extract/url.blood). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "../include/cb_extract.hp"
#include "cb_extract_int.h"

static unsigned char url_lower(unsigned char c) {
    if (c >= 'A' && c <= 'Z') return (unsigned char)(c + 32);
    return c;
}

void cbx_base_init(CbxBase *b) {
    memset(b, 0, sizeof(*b));
    cb_buf_init(&b->scheme);
    cb_buf_init(&b->host);
    cb_buf_init(&b->dir);
    cb_buf_init(&b->path);
    cb_buf_init(&b->query);
    b->ok = 0;
}

void cbx_base_drop(CbxBase *b) {
    cb_buf_drop(&b->scheme);
    cb_buf_drop(&b->host);
    cb_buf_drop(&b->dir);
    cb_buf_drop(&b->path);
    cb_buf_drop(&b->query);
    memset(b, 0, sizeof(*b));
}

static void base_set(CbxBase *b, const char *s, size_t len, CbBuf *slot) {
    cb_buf_clear(slot);
    cb_buf_append(slot, s, len);
}

static int special_scheme(const char *s, size_t len) {
    static const char *const names[] = {"http", "https", "ws", "wss", "ftp", "file", NULL};
    int i;
    for (i = 0; names[i]; i++) {
        if (strlen(names[i]) == len && strncmp(names[i], s, len) == 0) return 1;
    }
    return 0;
}

static size_t scheme_len(const char *s, size_t n) {
    size_t i;
    unsigned char c;
    if (n == 0) return 0;
    c = url_lower((unsigned char)s[0]);
    if (c < 'a' || c > 'z') return 0;
    for (i = 1; i < n; i++) {
        unsigned char d = url_lower((unsigned char)s[i]);
        if (d == ':') return i;
        if (!((d >= 'a' && d <= 'z') || (d >= '0' && d <= '9') || d == '+' || d == '-' || d == '.')) return 0;
    }
    return 0;
}

static size_t find_any(const char *s, size_t from, size_t len, const char *set) {
    size_t i;
    for (i = from; i < len; i++) {
        if (strchr(set, s[i]) != NULL) return i;
    }
    return len;
}

#define ENC_PATH 1
#define ENC_QUERY 2
#define ENC_FRAG 3

static int unsafe_byte(unsigned char c, int how) {
    if (c <= ' ' || c >= 0x7F || c == '"' || c == '<' || c == '>') return 1;
    if (how == ENC_PATH) return c == '`' || c == '{' || c == '}' || c == '^' || c == '#' || c == '?';
    if (how == ENC_QUERY) return c == 0x27 || c == '#';
    return c == '`';
}

static void url_encode(CbBuf *out, const char *s, size_t len, int how) {
    static const char HEX[] = "0123456789ABCDEF";
    size_t from = 0, i;
    for (i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (!unsafe_byte(c, how)) continue;
        cb_buf_append(out, s + from, i - from);
        from = i + 1;
        if (c == '\t' || c == '\n' || c == '\r') continue;
        cb_buf_putc(out, '%');
        cb_buf_putc(out, HEX[c >> 4]);
        cb_buf_putc(out, HEX[c & 15]);
    }
    cb_buf_append(out, s + from, len - from);
}

static size_t dots_count(const char *seg, size_t len) {
    size_t n = 0, i = 0;
    while (i < len) {
        if (seg[i] == '.') {
            i++;
        } else if (i + 2 < len && seg[i] == '%' && seg[i + 1] == '2' && url_lower((unsigned char)seg[i + 2]) == 'e') {
            i += 3;
        } else {
            return 0;
        }
        n++;
        if (n > 2) return 0;
    }
    return n;
}

static void push_path(CbBuf *out, size_t root, const char *s, size_t len, int back) {
    size_t i = 0;
    for (;;) {
        size_t j = i;
        int last;
        size_t d;
        while (j < len && s[j] != '/' && !(back && s[j] == '\\')) j++;
        last = j >= len;
        d = dots_count(s + i, j - i);
        if (d == 2) {
            size_t n = out->len;
            if (n > root + 1) {
                n -= 1;
                while (n > root + 1 && out->data[n - 1] != '/') n--;
                out->len = n;
                out->data[n] = 0;
            }
        } else if (d == 0) {
            url_encode(out, s + i, j - i, ENC_PATH);
            if (!last) cb_buf_putc(out, '/');
        }
        if (last) return;
        i = j + 1;
    }
}

static void push_query(CbBuf *out, const char *s, size_t len) {
    size_t f = find_any(s, 0, len, "#");
    url_encode(out, s, f, ENC_QUERY);
    if (f < len) {
        cb_buf_putc(out, '#');
        url_encode(out, s + f + 1, len - f - 1, ENC_FRAG);
    }
}

static void push_doc(CbBuf *out, const CbxBase *b) {
    if (!b->ok) return;
    cb_buf_append(out, b->scheme.data, b->scheme.len);
    cb_buf_append(out, "://", 3);
    cb_buf_append(out, b->host.data, b->host.len);
    cb_buf_append(out, b->path.data, b->path.len);
    cb_buf_append(out, b->query.data, b->query.len);
}

static void push_rest(CbBuf *out, const char *s, size_t len, const char *scheme, size_t scheme_len_v) {
    size_t h = find_any(s, 0, len, "/\\?#");
    size_t cut = h, at = 0, k, root;
    size_t q;
    if ((scheme_len_v == 4 && strncmp(scheme, "http", 4) == 0 && cut >= 3 &&
         strncmp(s + cut - 3, ":80", 3) == 0)) {
        cut -= 3;
    }
    if ((scheme_len_v == 5 && strncmp(scheme, "https", 5) == 0 && cut >= 4 &&
         strncmp(s + cut - 4, ":443", 4) == 0)) {
        cut -= 4;
    }
    for (k = 0; k < cut; k++) {
        if (s[k] == '@') at = k;
    }
    for (k = 0; k < cut; k++) {
        unsigned char c = (unsigned char)s[k];
        if (c > ' ' && c != '<' && c != '>' && c != '"') {
            cb_buf_putc(out, (char)(k >= at ? url_lower(c) : c));
        }
    }
    root = out->len;
    cb_buf_putc(out, '/');
    q = find_any(s, h, len, "?#");
    if (q > h) push_path(out, root, s + h + 1, q - h - 1, 1);
    push_query(out, s + q, len - q);
}

static int resolve_rel(CbBuf *out, const CbxBase *b, const char *s, size_t len);

static int resolve_impl(CbBuf *out, const CbxBase *b, const char *s, size_t len) {
    size_t i = 0, n = len, sl;
    if (i < n) {
        size_t j;
        for (j = i; j < n; j++) {
            if (s[j] == '\n' || s[j] == '\r' || s[j] == '\t') {
                CbBuf clean;
                int kind;
                cb_buf_init(&clean);
                for (size_t k = i; k < n; k++) {
                    if (s[k] != '\n' && s[k] != '\r' && s[k] != '\t') cb_buf_putc(&clean, s[k]);
                }
                kind = resolve_impl(out, b, clean.data ? clean.data : "", clean.len);
                cb_buf_drop(&clean);
                return kind;
            }
            if (s[j] == ':' || s[j] == '/' || s[j] == '?' || s[j] == '#') break;
        }
    }
    sl = scheme_len(s + i, n - i);
    if (sl > 0) {
        char sch[16];
        size_t k;
        size_t slen = sl < 15 ? sl : 15;
        for (k = 0; k < slen; k++) sch[k] = (char)url_lower((unsigned char)s[i + k]);
        sch[slen] = 0;
        if ((slen == 4 && strcmp(sch, "data") == 0) || (slen == 4 && strcmp(sch, "blob") == 0) ||
            (slen == 8 && strcmp(sch, "vbscript") == 0) || (slen == 10 && strcmp(sch, "javascript") == 0)) {
            cb_buf_append(out, s + i, n - i);
            return CBX_HREF_INERT;
        }
        if (slen > 0 && special_scheme(sch, slen)) {
            size_t at = i + sl + 1, slashes = 0;
            while (at < n && (s[at] == '/' || s[at] == '\\')) {
                at++;
                slashes++;
            }
            if (slashes == 0 && b->ok && b->scheme.len == slen && strncmp(b->scheme.data, sch, slen) == 0) {
                return resolve_rel(out, b, s + at, n - at);
            }
            cb_buf_append(out, sch, slen);
            cb_buf_append(out, "://", 3);
            if (slen == 4 && strcmp(sch, "file") == 0 && slashes >= 3) at -= 1;
            push_rest(out, s + at, n - at, sch, slen);
            return CBX_HREF_WEB;
        }
        for (k = 0; k < sl; k++) cb_buf_putc(out, (char)url_lower((unsigned char)s[i + k]));
        url_encode(out, s + i + sl, n - i - sl, ENC_FRAG);
        return CBX_HREF_OTHER;
    }
    return resolve_rel(out, b, s + i, n - i);
}

static int resolve_rel(CbBuf *out, const CbxBase *b, const char *s, size_t len) {
    int slash;
    size_t q, root;
    if (len == 0) {
        push_doc(out, b);
        return CBX_HREF_EMPTY;
    }
    slash = (s[0] == '/' || s[0] == '\\');
    if (!b->ok) {
        if (s[0] == '#' || s[0] == '?') {
            push_query(out, s, len);
        } else {
            q = find_any(s, 0, len, "?#");
            url_encode(out, s, q, ENC_PATH);
            push_query(out, s + q, len - q);
        }
        return s[0] == '#' ? CBX_HREF_FRAGMENT : CBX_HREF_WEB;
    }
    if (s[0] == '#') {
        push_doc(out, b);
        push_query(out, s, len);
        return CBX_HREF_FRAGMENT;
    }
    cb_buf_append(out, b->scheme.data, b->scheme.len);
    if (slash && len > 1 && (s[1] == '/' || s[1] == '\\')) {
        cb_buf_append(out, "://", 3);
        push_rest(out, s + 2, len - 2, b->scheme.data, b->scheme.len);
        return CBX_HREF_WEB;
    }
    cb_buf_append(out, "://", 3);
    cb_buf_append(out, b->host.data, b->host.len);
    root = out->len;
    if (s[0] == '?') {
        cb_buf_append(out, b->path.data, b->path.len);
        push_query(out, s, len);
        return CBX_HREF_WEB;
    }
    q = find_any(s, 0, len, "?#");
    if (slash) {
        cb_buf_putc(out, '/');
        push_path(out, root, s + 1, q - 1, 1);
    } else {
        cb_buf_append(out, b->dir.data, b->dir.len);
        push_path(out, root, s, q, 1);
    }
    push_query(out, s + q, len - q);
    return CBX_HREF_WEB;
}

int cbx_resolve_url(const CbxBase *base, const char *href, CbBuf *out) {
    const char *s = href ? href : "";
    size_t i = 0, n = strlen(s);
    int kind;
    while (i < n && (unsigned char)s[i] <= ' ') i++;
    while (n > i && (unsigned char)s[n - 1] <= ' ') n--;
    if (i == n) {
        push_doc(out, base);
        return CBX_HREF_EMPTY;
    }
    kind = resolve_impl(out, base, s + i, n - i);
    return kind;
}

int cbx_parse_base(const char *url, CbxBase *b) {
    CbBuf out;
    CbxBase none;
    int kind;
    size_t sl, host, path, q, end, cut;
    const char *u;
    size_t ulen;
    cbx_base_init(b);
    cb_buf_init(&out);
    cbx_base_init(&none);
    kind = cbx_resolve_url(&none, url ? url : "", &out);
    cbx_base_drop(&none);
    if (kind != CBX_HREF_WEB) {
        cb_buf_drop(&out);
        return 0;
    }
    u = out.data ? out.data : "";
    ulen = out.len;
    sl = scheme_len(u, ulen);
    if (sl == 0 || sl + 3 > ulen) {
        cb_buf_drop(&out);
        return 0;
    }
    host = sl + 3;
    path = find_any(u, host, ulen, "/?#");
    q = find_any(u, path, ulen, "?#");
    end = find_any(u, q, ulen, "#");
    base_set(b, u, sl, &b->scheme);
    base_set(b, u + host, path - host, &b->host);
    if (q > path) {
        base_set(b, u + path, q - path, &b->path);
    } else {
        base_set(b, "/", 1, &b->path);
    }
    base_set(b, u + q, end - q, &b->query);
    cut = b->path.len;
    while (cut > 0 && b->path.data[cut - 1] != '/') cut--;
    base_set(b, b->path.data ? b->path.data : "", cut, &b->dir);
    b->ok = 1;
    cb_buf_drop(&out);
    return 1;
}

void cbx_url_value(const CbxBase *base, const char *href, CbBuf *out) {
    CbBuf tmp;
    int kind;
    cb_buf_clear(out);
    cb_buf_init(&tmp);
    kind = cbx_resolve_url(base, href, &tmp);
    if (kind != CBX_HREF_INERT && kind != CBX_HREF_EMPTY && tmp.data) {
        cb_buf_append(out, tmp.data, tmp.len);
    }
    cb_buf_drop(&tmp);
}

int cbx_base_of(const CbDom *dom, const char *given, CbxBase *b) {
    if (given && given[0]) return cbx_parse_base(given, b);
    if (dom && dom->source_url && dom->source_url[0]) {
        uint32_t head, base, html;
        if (cbx_parse_base(dom->source_url, b)) {
            html = dom->root;
            head = cb_dom_find_first_tag(dom, html, "head");
            if (head != CB_NODE_NONE) {
                base = cb_dom_find_first_tag(dom, head, "base");
                if (base != CB_NODE_NONE && cb_dom_has_attr(dom, base, "href")) {
                    CbBuf resolved;
                    cb_buf_init(&resolved);
                    const char *href = cbx_attr(dom, base, "href");
                    if (cbx_resolve_url(b, href, &resolved) == CBX_HREF_WEB && resolved.data) {
                        CbxBase nb;
                        if (cbx_parse_base(resolved.data, &nb)) {
                            CbxBase old = *b;
                            *b = nb;
                            cbx_base_drop(&old);
                        }
                    }
                    cb_buf_drop(&resolved);
                }
            }
            return 1;
        }
    }
    return cbx_parse_base("", b);
}

int cb_extract_resolve_url(const char *base_url, const char *href, CbBuf *out) {
    CbxBase b;
    if (!out) return -1;
    cb_buf_clear(out);
    cbx_base_init(&b);
    cbx_parse_base(base_url ? base_url : "", &b);
    cbx_resolve_url(&b, href ? href : "", out);
    cbx_base_drop(&b);
    return 0;
}
