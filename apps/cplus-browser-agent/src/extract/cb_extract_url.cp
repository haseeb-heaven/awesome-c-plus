/* cb_extract_url.cp — URL resolution (port of upstream pkg/extract/url.blood).
 * The base URL state is the CbxBase class in cb_extract.hp; the pure string
 * algorithms stay here.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "../include/cb_extract.hp"
#include "cb_extract_int.h"

unsigned char cbx_url_lower(unsigned char c) {
    if (c >= 'A' && c <= 'Z') return (unsigned char)(c + 32);
    return c;
}

int cbx_url_special_scheme(const char *s, size_t len) {
    static const char *const names[] = {"http", "https", "ws", "wss", "ftp", "file", NULL};
    int i;
    for (i = 0; names[i]; i++) {
        if (strlen(names[i]) == len && strncmp(names[i], s, len) == 0) return 1;
    }
    return 0;
}

size_t cbx_url_scheme_len(const char *s, size_t n) {
    size_t i;
    unsigned char c;
    if (n == 0) return 0;
    c = cbx_url_lower((unsigned char)s[0]);
    if (c < 'a' || c > 'z') return 0;
    for (i = 1; i < n; i++) {
        unsigned char d = cbx_url_lower((unsigned char)s[i]);
        if (d == ':') return i;
        if (!((d >= 'a' && d <= 'z') || (d >= '0' && d <= '9') || d == '+' || d == '-' || d == '.')) return 0;
    }
    return 0;
}

size_t cbx_url_find_any(const char *s, size_t from, size_t len, const char *set) {
    size_t i;
    for (i = from; i < len; i++) {
        if (strchr(set, s[i]) != NULL) return i;
    }
    return len;
}

#define ENC_PATH 1
#define ENC_QUERY 2
#define ENC_FRAG 3

int cbx_url_unsafe_byte(unsigned char c, int how) {
    if (c <= ' ' || c >= 0x7F || c == '"' || c == '<' || c == '>') return 1;
    if (how == ENC_PATH) return c == '`' || c == '{' || c == '}' || c == '^' || c == '#' || c == '?';
    if (how == ENC_QUERY) return c == 0x27 || c == '#';
    return c == '`';
}

void cbx_url_encode(CbBuf *out, const char *s, size_t len, int how) {
    static const char HEX[] = "0123456789ABCDEF";
    size_t from = 0, i;
    for (i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (!cbx_url_unsafe_byte(c, how)) continue;
        out->append(s + from, i - from);
        from = i + 1;
        if (c == '\t' || c == '\n' || c == '\r') continue;
        out->putc('%');
        out->putc(HEX[c >> 4]);
        out->putc(HEX[c & 15]);
    }
    out->append(s + from, len - from);
}

size_t cbx_url_dots_count(const char *seg, size_t len) {
    size_t n = 0, i = 0;
    while (i < len) {
        if (seg[i] == '.') {
            i++;
        } else if (i + 2 < len && seg[i] == '%' && seg[i + 1] == '2' && cbx_url_lower((unsigned char)seg[i + 2]) == 'e') {
            i += 3;
        } else {
            return 0;
        }
        n++;
        if (n > 2) return 0;
    }
    return n;
}

void cbx_url_push_path(CbBuf *out, size_t root, const char *s, size_t len, int back) {
    size_t i = 0;
    for (;;) {
        size_t j = i;
        int last;
        size_t d;
        while (j < len && s[j] != '/' && !(back && s[j] == '\\')) j++;
        last = j >= len;
        d = cbx_url_dots_count(s + i, j - i);
        if (d == 2) {
            size_t n = out->len;
            if (n > root + 1) {
                n -= 1;
                while (n > root + 1 && out->data[n - 1] != '/') n--;
                out->len = n;
                out->data[n] = 0;
            }
        } else if (d == 0) {
            cbx_url_encode(out, s + i, j - i, ENC_PATH);
            if (!last) out->putc('/');
        }
        if (last) return;
        i = j + 1;
    }
}

void cbx_url_push_query(CbBuf *out, const char *s, size_t len) {
    size_t f = cbx_url_find_any(s, 0, len, "#");
    cbx_url_encode(out, s, f, ENC_QUERY);
    if (f < len) {
        out->putc('#');
        cbx_url_encode(out, s + f + 1, len - f - 1, ENC_FRAG);
    }
}

void cbx_url_push_doc(CbBuf *out, const CbxBase *b) {
    if (!b->ok) return;
    out->append(b->scheme.data, b->scheme.len);
    out->append("://", 3);
    out->append(b->host.data, b->host.len);
    out->append(b->path.data, b->path.len);
    out->append(b->query.data, b->query.len);
}

void cbx_url_push_rest(CbBuf *out, const char *s, size_t len, const char *scheme, size_t scheme_len_v) {
    size_t h = cbx_url_find_any(s, 0, len, "/\\?#");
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
            out->putc((char)(k >= at ? cbx_url_lower(c) : c));
        }
    }
    root = out->len;
    out->putc('/');
    q = cbx_url_find_any(s, h, len, "?#");
    if (q > h) cbx_url_push_path(out, root, s + h + 1, q - h - 1, 1);
    cbx_url_push_query(out, s + q, len - q);
}

int cbx_url_resolve_rel(CbBuf *out, const CbxBase *b, const char *s, size_t len);

int cbx_url_resolve_impl(CbBuf *out, const CbxBase *b, const char *s, size_t len) {
    size_t i = 0, n = len, sl;
    if (i < n) {
        size_t j;
        for (j = i; j < n; j++) {
            if (s[j] == '\n' || s[j] == '\r' || s[j] == '\t') {
                CbBuf clean;
                int kind;
                clean.init();
                for (size_t k = i; k < n; k++) {
                    if (s[k] != '\n' && s[k] != '\r' && s[k] != '\t') clean.putc(s[k]);
                }
                kind = cbx_url_resolve_impl(out, b, clean.data ? clean.data : "", clean.len);
                return kind;
            }
            if (s[j] == ':' || s[j] == '/' || s[j] == '?' || s[j] == '#') break;
        }
    }
    sl = cbx_url_scheme_len(s + i, n - i);
    if (sl > 0) {
        char sch[16];
        size_t k;
        size_t slen = sl < 15 ? sl : 15;
        for (k = 0; k < slen; k++) sch[k] = (char)cbx_url_lower((unsigned char)s[i + k]);
        sch[slen] = 0;
        if ((slen == 4 && strcmp(sch, "data") == 0) || (slen == 4 && strcmp(sch, "blob") == 0) ||
            (slen == 8 && strcmp(sch, "vbscript") == 0) || (slen == 10 && strcmp(sch, "javascript") == 0)) {
            out->append(s + i, n - i);
            return CBX_HREF_INERT;
        }
        if (slen > 0 && cbx_url_special_scheme(sch, slen)) {
            size_t at = i + sl + 1, slashes = 0;
            while (at < n && (s[at] == '/' || s[at] == '\\')) {
                at++;
                slashes++;
            }
            if (slashes == 0 && b->ok && b->scheme.len == slen && strncmp(b->scheme.data, sch, slen) == 0) {
                return cbx_url_resolve_rel(out, b, s + at, n - at);
            }
            out->append(sch, slen);
            out->append("://", 3);
            if (slen == 4 && strcmp(sch, "file") == 0 && slashes >= 3) at -= 1;
            cbx_url_push_rest(out, s + at, n - at, sch, slen);
            return CBX_HREF_WEB;
        }
        for (k = 0; k < sl; k++) out->putc((char)cbx_url_lower((unsigned char)s[i + k]));
        cbx_url_encode(out, s + i + sl, n - i - sl, ENC_FRAG);
        return CBX_HREF_OTHER;
    }
    return cbx_url_resolve_rel(out, b, s + i, n - i);
}

int cbx_url_resolve_rel(CbBuf *out, const CbxBase *b, const char *s, size_t len) {
    int slash;
    size_t q, root;
    if (len == 0) {
        cbx_url_push_doc(out, b);
        return CBX_HREF_EMPTY;
    }
    slash = (s[0] == '/' || s[0] == '\\');
    if (!b->ok) {
        if (s[0] == '#' || s[0] == '?') {
            cbx_url_push_query(out, s, len);
        } else {
            q = cbx_url_find_any(s, 0, len, "?#");
            cbx_url_encode(out, s, q, ENC_PATH);
            cbx_url_push_query(out, s + q, len - q);
        }
        return s[0] == '#' ? CBX_HREF_FRAGMENT : CBX_HREF_WEB;
    }
    if (s[0] == '#') {
        cbx_url_push_doc(out, b);
        cbx_url_push_query(out, s, len);
        return CBX_HREF_FRAGMENT;
    }
    out->append(b->scheme.data, b->scheme.len);
    if (slash && len > 1 && (s[1] == '/' || s[1] == '\\')) {
        out->append("://", 3);
        cbx_url_push_rest(out, s + 2, len - 2, b->scheme.data, b->scheme.len);
        return CBX_HREF_WEB;
    }
    out->append("://", 3);
    out->append(b->host.data, b->host.len);
    root = out->len;
    if (s[0] == '?') {
        out->append(b->path.data, b->path.len);
        cbx_url_push_query(out, s, len);
        return CBX_HREF_WEB;
    }
    q = cbx_url_find_any(s, 0, len, "?#");
    if (slash) {
        out->putc('/');
        cbx_url_push_path(out, root, s + 1, q - 1, 1);
    } else {
        out->append(b->dir.data, b->dir.len);
        cbx_url_push_path(out, root, s, q, 1);
    }
    cbx_url_push_query(out, s + q, len - q);
    return CBX_HREF_WEB;
}

int cbx_url_resolve_string(CbBuf *out, const CbxBase *base, const char *href) {
    const char *s = href ? href : "";
    size_t i = 0, n = strlen(s);
    int kind;
    while (i < n && (unsigned char)s[i] <= ' ') i++;
    while (n > i && (unsigned char)s[n - 1] <= ' ') n--;
    if (i == n) {
        cbx_url_push_doc(out, base);
        return CBX_HREF_EMPTY;
    }
    kind = cbx_url_resolve_impl(out, base, s + i, n - i);
    return kind;
}

/* compatibility wrappers: delegate to the class methods */
void cbx_base_init(CbxBase *b) {
    b->init();
}

void cbx_base_drop(CbxBase *b) {
    b->drop();
}

int cbx_parse_base(const char *url, CbxBase *b) {
    return b->parse(url);
}

int cbx_base_of(const CbDom *dom, const char *given, CbxBase *b) {
    return b->base_of(dom, given);
}

int cbx_resolve_url(const CbxBase *base, const char *href, CbBuf *out) {
    CbxBase *m = (CbxBase *)base;
    return m->resolve(href, out);
}

void cbx_url_value(const CbxBase *base, const char *href, CbBuf *out) {
    CbxBase *m = (CbxBase *)base;
    m->value(href, out);
}

int cb_extract_resolve_url(const char *base_url, const char *href, CbBuf *out) {
    CbExtractor ex;
    ex.bind(NULL, NULL, NULL, out);
    return ex.url(base_url, href, out);
}
