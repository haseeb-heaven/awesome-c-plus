/* fc_html_ser.cp — decoding (BOM/Content-Type/<meta>), HTML serialization,
 * <style> text collection and the strict XML parser.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "fc_html_internal.hp"

/* ------------------------------------------------------------------ */
/* encoding detection and decoding                                    */
/* ------------------------------------------------------------------ */

enum {
    ENC_UTF8 = 0,
    ENC_UTF16LE,
    ENC_UTF16BE,
    ENC_WIN1252
};

static int ser_ci_eq(const char *a, const char *b, uint32_t n) {
    uint32_t i;
    for (i = 0u; i < n; i++) {
        unsigned char x = (unsigned char)a[i];
        unsigned char y = (unsigned char)b[i];
        if (x >= 'A' && x <= 'Z')
            x = (unsigned char)(x + 32);
        if (y >= 'A' && y <= 'Z')
            y = (unsigned char)(y + 32);
        if (x != y)
            return 0;
    }
    return 1;
}

static int ser_ci_find(const char *hay, uint32_t hlen, const char *needle) {
    uint32_t nlen = (uint32_t)strlen(needle);
    uint32_t i;
    if (nlen == 0u || hlen < nlen)
        return -1;
    for (i = 0u; i + nlen <= hlen; i++) {
        if (ser_ci_eq(hay + i, needle, nlen))
            return (int)i;
    }
    return -1;
}

static int ser_encoding_from_name(const char *name, uint32_t len) {
    char buf[64];
    uint32_t i;
    while (len > 0u && (name[0] == ' ' || name[0] == '\t' || name[0] == '"' || name[0] == '\'')) {
        name++;
        len--;
    }
    while (len > 0u && (name[len - 1u] == ' ' || name[len - 1u] == '\t' ||
                        name[len - 1u] == '"' || name[len - 1u] == '\'' ||
                        name[len - 1u] == ';' || name[len - 1u] == '\r' || name[len - 1u] == '\n'))
        len--;
    if (len >= sizeof(buf))
        len = sizeof(buf) - 1u;
    for (i = 0u; i < len; i++) {
        unsigned char c = (unsigned char)name[i];
        buf[i] = (char)((c >= 'A' && c <= 'Z') ? c + 32 : c);
    }
    buf[len] = '\0';
    if (strcmp(buf, "utf-8") == 0 || strcmp(buf, "utf8") == 0 ||
        strcmp(buf, "us-ascii") == 0 || strcmp(buf, "ascii") == 0)
        return ENC_UTF8;
    if (strcmp(buf, "utf-16") == 0 || strcmp(buf, "utf-16le") == 0 || strcmp(buf, "utf16") == 0)
        return ENC_UTF16LE;
    if (strcmp(buf, "utf-16be") == 0)
        return ENC_UTF16BE;
    if (strcmp(buf, "windows-1252") == 0 || strcmp(buf, "cp1252") == 0 ||
        strcmp(buf, "iso-8859-1") == 0 || strcmp(buf, "iso8859-1") == 0 ||
        strcmp(buf, "latin1") == 0 || strcmp(buf, "latin-1") == 0)
        return ENC_WIN1252;
    return ENC_UTF8;
}

static int ser_charset_from_content_type(const char *ct, int *found) {
    uint32_t len;
    int pos;
    *found = 0;
    if (ct == (const char *)0)
        return ENC_UTF8;
    len = (uint32_t)strlen(ct);
    pos = ser_ci_find(ct, len, "charset");
    if (pos < 0)
        return ENC_UTF8;
    {
        uint32_t i = (uint32_t)pos + 7u;
        while (i < len && (ct[i] == ' ' || ct[i] == '\t'))
            i++;
        if (i >= len || ct[i] != '=')
            return ENC_UTF8;
        i++;
        while (i < len && (ct[i] == ' ' || ct[i] == '\t'))
            i++;
        {
            uint32_t start = i;
            if (i < len && (ct[i] == '"' || ct[i] == '\'')) {
                unsigned char q = (unsigned char)ct[i++];
                start = i;
                while (i < len && (unsigned char)ct[i] != q)
                    i++;
            } else {
                while (i < len && ct[i] != ';' && ct[i] != ' ' && ct[i] != '\t' &&
                       ct[i] != '\r' && ct[i] != '\n')
                    i++;
            }
            *found = 1;
            return ser_encoding_from_name(ct + start, i - start);
        }
    }
}

static int ser_prescan_meta(const unsigned char *bytes, uint32_t len, int *found) {
    uint32_t scan = len < 1024u ? len : 1024u;
    uint32_t i = 0u;
    *found = 0;
    while (i + 5u < scan) {
        if (bytes[i] == '<' && (bytes[i + 1u] == 'm' || bytes[i + 1u] == 'M') &&
            (bytes[i + 2u] == 'e' || bytes[i + 2u] == 'E') &&
            (bytes[i + 3u] == 't' || bytes[i + 3u] == 'T') &&
            (bytes[i + 4u] == 'a' || bytes[i + 4u] == 'A')) {
            uint32_t end = i + 5u;
            int pos;
            while (end < scan && bytes[end] != '>')
                end++;
            {
                uint32_t tlen = end - i;
                const char *tag = (const char *)(bytes + i);
                pos = ser_ci_find(tag, tlen, "charset");
                if (pos >= 0) {
                    uint32_t j = (uint32_t)pos + 7u;
                    while (j < tlen && (tag[j] == ' ' || tag[j] == '\t'))
                        j++;
                    if (j < tlen && tag[j] == '=') {
                        uint32_t start;
                        j++;
                        while (j < tlen && (tag[j] == ' ' || tag[j] == '\t'))
                            j++;
                        start = j;
                        if (j < tlen && (tag[j] == '"' || tag[j] == '\'')) {
                            unsigned char q = (unsigned char)tag[j++];
                            start = j;
                            while (j < tlen && (unsigned char)tag[j] != q)
                                j++;
                        } else {
                            while (j < tlen && tag[j] != ' ' && tag[j] != '\t' &&
                                   tag[j] != '\r' && tag[j] != '\n' && tag[j] != '>')
                                j++;
                        }
                        *found = 1;
                        return ser_encoding_from_name(tag + start, j - start);
                    }
                }
                pos = ser_ci_find(tag, tlen, "http-equiv");
                if (pos >= 0 && ser_ci_find(tag, tlen, "content") >= 0) {
                    int cp = ser_ci_find(tag, tlen, "content");
                    uint32_t j = (uint32_t)cp + 7u;
                    while (j < tlen && (tag[j] == ' ' || tag[j] == '\t'))
                        j++;
                    if (j < tlen && tag[j] == '=') {
                        uint32_t start;
                        j++;
                        while (j < tlen && (tag[j] == ' ' || tag[j] == '\t'))
                            j++;
                        if (j < tlen && (tag[j] == '"' || tag[j] == '\'')) {
                            unsigned char q = (unsigned char)tag[j++];
                            start = j;
                            while (j < tlen && (unsigned char)tag[j] != q)
                                j++;
                            {
                                int cf = 0;
                                int enc = ser_charset_from_content_type(tag + start, &cf);
                                if (cf) {
                                    *found = 1;
                                    return enc;
                                }
                            }
                        }
                    }
                }
            }
            i = end + 1u;
        } else {
            i++;
        }
    }
    return ENC_UTF8;
}

static int ser_valid_utf8(const unsigned char *s, uint32_t len) {
    uint32_t i = 0u;
    while (i < len) {
        unsigned char c = s[i];
        if (c < 0x80u) {
            i++;
        } else if (c >= 0xC2u && c <= 0xDFu) {
            if (i + 1u >= len || (s[i + 1u] & 0xC0u) != 0x80u)
                return 0;
            i += 2u;
        } else if (c >= 0xE0u && c <= 0xEFu) {
            if (i + 2u >= len || (s[i + 1u] & 0xC0u) != 0x80u || (s[i + 2u] & 0xC0u) != 0x80u)
                return 0;
            if (c == 0xE0u && s[i + 1u] < 0xA0u)
                return 0;
            if (c == 0xEDu && s[i + 1u] >= 0xA0u)
                return 0;
            i += 3u;
        } else if (c >= 0xF0u && c <= 0xF4u) {
            if (i + 3u >= len || (s[i + 1u] & 0xC0u) != 0x80u ||
                (s[i + 2u] & 0xC0u) != 0x80u || (s[i + 3u] & 0xC0u) != 0x80u)
                return 0;
            if (c == 0xF0u && s[i + 1u] < 0x90u)
                return 0;
            if (c == 0xF4u && s[i + 1u] >= 0x90u)
                return 0;
            i += 4u;
        } else {
            return 0;
        }
    }
    return 1;
}

static uint32_t ser_decode_utf16(const unsigned char *bytes, uint32_t len, int little, char **out) {
    fc_sbuf b;
    uint32_t i = 0u;
    fc_sbuf_init(&b);
    while (i + 1u < len) {
        uint32_t unit;
        if (little)
            unit = (uint32_t)bytes[i] | ((uint32_t)bytes[i + 1u] << 8);
        else
            unit = ((uint32_t)bytes[i] << 8) | (uint32_t)bytes[i + 1u];
        if (unit >= 0xD800u && unit <= 0xDBFFu && i + 3u < len) {
            uint32_t low;
            if (little)
                low = (uint32_t)bytes[i + 2u] | ((uint32_t)bytes[i + 3u] << 8);
            else
                low = ((uint32_t)bytes[i + 2u] << 8) | (uint32_t)bytes[i + 3u];
            if (low >= 0xDC00u && low <= 0xDFFFu) {
                uint32_t cp = 0x10000u + ((unit - 0xD800u) << 10) + (low - 0xDC00u);
                fc_sbuf_append_utf8(&b, cp);
                i += 4u;
                continue;
            }
        }
        if (unit >= 0xD800u && unit <= 0xDFFFu)
            fc_sbuf_append_utf8(&b, 0xFFFDu);
        else
            fc_sbuf_append_utf8(&b, unit);
        i += 2u;
    }
    *out = fc_sbuf_cstr(&b);
    if (*out == (char *)0)
        *out = (char *)calloc(1u, 1u);
    return b.len;
}

static uint32_t ser_decode_win1252(const unsigned char *bytes, uint32_t len, char **out) {
    static const uint32_t map80[32] = {
        0x20ACu, 0x0081u, 0x201Au, 0x0192u, 0x201Eu, 0x2026u, 0x2020u, 0x2021u,
        0x02C6u, 0x2030u, 0x0160u, 0x2039u, 0x0152u, 0x008Du, 0x017Du, 0x008Fu,
        0x0090u, 0x2018u, 0x2019u, 0x201Cu, 0x201Du, 0x2022u, 0x2013u, 0x2014u,
        0x02DCu, 0x2122u, 0x0161u, 0x203Au, 0x0153u, 0x009Du, 0x017Eu, 0x0178u
    };
    fc_sbuf b;
    uint32_t i;
    fc_sbuf_init(&b);
    for (i = 0u; i < len; i++) {
        unsigned char c = bytes[i];
        if (c >= 0x80u && c <= 0x9Fu)
            fc_sbuf_append_utf8(&b, map80[c - 0x80u]);
        else
            fc_sbuf_append_utf8(&b, c);
    }
    *out = fc_sbuf_cstr(&b);
    if (*out == (char *)0)
        *out = (char *)calloc(1u, 1u);
    return b.len;
}

int fc_html_decode(const unsigned char *bytes, uint32_t len, const char *content_type,
                   char **out_utf8, uint32_t *out_len) {
    int enc = ENC_UTF8;
    int found = 0;
    uint32_t start = 0u;
    if (out_utf8 == (char **)0 || out_len == (uint32_t *)0)
        return -1;
    *out_utf8 = (char *)0;
    *out_len = 0u;
    if (bytes == (const unsigned char *)0)
        return -1;
    if (len >= 3u && bytes[0] == 0xEFu && bytes[1] == 0xBBu && bytes[2] == 0xBFu) {
        enc = ENC_UTF8;
        start = 3u;
    } else if (len >= 2u && bytes[0] == 0xFFu && bytes[1] == 0xFEu) {
        enc = ENC_UTF16LE;
        start = 2u;
    } else if (len >= 2u && bytes[0] == 0xFEu && bytes[1] == 0xFFu) {
        enc = ENC_UTF16BE;
        start = 2u;
    } else {
        enc = ser_charset_from_content_type(content_type, &found);
        if (!found)
            enc = ser_prescan_meta(bytes, len, &found);
        if (!found) {
            if (ser_valid_utf8(bytes, len))
                enc = ENC_UTF8;
            else
                enc = ENC_WIN1252;
        }
    }
    if (enc == ENC_UTF16LE)
        *out_len = ser_decode_utf16(bytes + start, len - start, 1, out_utf8);
    else if (enc == ENC_UTF16BE)
        *out_len = ser_decode_utf16(bytes + start, len - start, 0, out_utf8);
    else if (enc == ENC_WIN1252)
        *out_len = ser_decode_win1252(bytes + start, len - start, out_utf8);
    else
        *out_len = fc_utf8_decode_lossy(bytes + start, len - start, out_utf8, out_len);
    if (*out_utf8 == (char *)0)
        return -1;
    (*out_utf8)[*out_len] = '\0';
    return 0;
}

/* ------------------------------------------------------------------ */
/* serialization                                                      */
/* ------------------------------------------------------------------ */

static int ser_is_void(const char *tag) {
    static const char *voids[] = {
        "area", "base", "br", "col", "embed", "hr", "img", "input", "link", "meta",
        "param", "source", "track", "wbr", (const char *)0
    };
    int i;
    for (i = 0; voids[i] != (const char *)0; i++) {
        if (strcmp(voids[i], tag) == 0)
            return 1;
    }
    return 0;
}

static int ser_is_raw(const char *tag) {
    return strcmp(tag, "script") == 0 || strcmp(tag, "style") == 0 ||
           strcmp(tag, "xmp") == 0 || strcmp(tag, "iframe") == 0 ||
           strcmp(tag, "noembed") == 0 || strcmp(tag, "noframes") == 0 ||
           strcmp(tag, "plaintext") == 0;
}

static void ser_escape_text(fc_sbuf *b, const char *s, uint32_t len) {
    uint32_t i;
    for (i = 0u; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '&')
            fc_sbuf_append(b, "&amp;", 5u);
        else if (c == '<')
            fc_sbuf_append(b, "&lt;", 4u);
        else if (c == '>')
            fc_sbuf_append(b, "&gt;", 4u);
        else if (c == 0xC2u && i + 1u < len && (unsigned char)s[i + 1u] == 0xA0u) {
            fc_sbuf_append(b, "&nbsp;", 6u);
            i++;
        } else {
            fc_sbuf_append_byte(b, (char)c);
        }
    }
}

static void ser_escape_attr(fc_sbuf *b, const char *s, uint32_t len) {
    uint32_t i;
    for (i = 0u; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '&')
            fc_sbuf_append(b, "&amp;", 5u);
        else if (c == '"')
            fc_sbuf_append(b, "&quot;", 6u);
        else if (c == 0xC2u && i + 1u < len && (unsigned char)s[i + 1u] == 0xA0u) {
            fc_sbuf_append(b, "&nbsp;", 6u);
            i++;
        } else {
            fc_sbuf_append_byte(b, (char)c);
        }
    }
}

static void ser_serialize_node(const fc_document *doc, fc_node_id id, fc_sbuf *b) {
    const fc_node *n = fc_dom_node(doc, id);
    uint32_t i;
    if (n == (const fc_node *)0)
        return;
    if (n->kind == FC_NODE_DOCUMENT || n->kind == FC_NODE_FRAGMENT) {
        fc_node_id cur = n->first_child;
        while (cur != FC_NONE_ID) {
            const fc_node *cn = fc_dom_node(doc, cur);
            fc_node_id next;
            if (cn == (const fc_node *)0)
                break;
            next = cn->next_sibling;
            ser_serialize_node(doc, cur, b);
            cur = next;
        }
        return;
    }
    if (n->kind == FC_NODE_TEXT) {
        uint32_t len = 0u;
        const char *txt = fc_dom_text(doc, id, &len);
        ser_escape_text(b, txt, len);
        return;
    }
    if (n->kind == FC_NODE_COMMENT) {
        uint32_t len = 0u;
        const char *txt = fc_dom_text(doc, id, &len);
        fc_sbuf_append(b, "<!--", 4u);
        if (len > 0u)
            fc_sbuf_append(b, txt, len);
        fc_sbuf_append(b, "-->", 3u);
        return;
    }
    if (n->kind == FC_NODE_DOCTYPE) {
        uint32_t len = 0u;
        const char *nm = fc_dom_text(doc, id, &len);
        fc_sbuf_append(b, "<!DOCTYPE ", 10u);
        if (len > 0u)
            fc_sbuf_append(b, nm, len);
        else
            fc_sbuf_append(b, "html", 4u);
        fc_sbuf_append_byte(b, '>');
        return;
    }
    if (n->kind == FC_NODE_ELEMENT) {
        const char *tag = fc_dom_tag(doc, id);
        const fc_attr *attrs;
        int raw;
        fc_node_id cur;
        fc_sbuf_append_byte(b, '<');
        fc_sbuf_append(b, tag, (uint32_t)strlen(tag));
        attrs = (const fc_attr *)fc_arena_ptr(&doc->attrs, n->attrs_off);
        for (i = 0u; attrs != (const fc_attr *)0 && i < n->attr_count; i++) {
            const char *an = fc_intern_str(doc->intern, attrs[i].name_id);
            const char *av = "";
            uint32_t alen = 0u;
            if (attrs[i].value_len > 0u) {
                av = (const char *)fc_arena_ptr(&doc->text, attrs[i].value_off);
                alen = attrs[i].value_len;
                if (av == (const char *)0) {
                    av = "";
                    alen = 0u;
                }
            }
            fc_sbuf_append_byte(b, ' ');
            if (an != (const char *)0)
                fc_sbuf_append(b, an, (uint32_t)strlen(an));
            fc_sbuf_append(b, "=\"", 2u);
            ser_escape_attr(b, av, alen);
            fc_sbuf_append_byte(b, '"');
        }
        fc_sbuf_append_byte(b, '>');
        if (ser_is_void(tag))
            return;
        raw = ser_is_raw(tag);
        cur = n->first_child;
        while (cur != FC_NONE_ID) {
            const fc_node *cn = fc_dom_node(doc, cur);
            fc_node_id next;
            if (cn == (const fc_node *)0)
                break;
            next = cn->next_sibling;
            if (raw && cn->kind == FC_NODE_TEXT) {
                uint32_t len = 0u;
                const char *txt = fc_dom_text(doc, cur, &len);
                if (len > 0u)
                    fc_sbuf_append(b, txt, len);
            } else {
                ser_serialize_node(doc, cur, b);
            }
            cur = next;
        }
        fc_sbuf_append(b, "</", 2u);
        fc_sbuf_append(b, tag, (uint32_t)strlen(tag));
        fc_sbuf_append_byte(b, '>');
    }
}

uint32_t fc_html_serialize(const fc_document *doc, fc_node_id node, fc_arena *out) {
    fc_sbuf b;
    uint32_t off;
    if (doc == (const fc_document *)0 || out == (fc_arena *)0)
        return 0u;
    fc_sbuf_init(&b);
    ser_serialize_node(doc, node, &b);
    if (b.len == 0u) {
        fc_sbuf_free(&b);
        return 0u;
    }
    off = fc_arena_copy(out, b.data, b.len);
    if (off == FC_NONE_ID) {
        fc_sbuf_free(&b);
        return 0u;
    }
    {
        uint32_t n = b.len;
        fc_sbuf_free(&b);
        return n;
    }
}

/* ------------------------------------------------------------------ */
/* <style> text collection                                            */
/* ------------------------------------------------------------------ */

static void collect_style_walk(const fc_document *doc, fc_node_id id, fc_sbuf *b, int *count, int inside) {
    const fc_node *n = fc_dom_node(doc, id);
    fc_node_id cur;
    if (n == (const fc_node *)0)
        return;
    if (n->kind == FC_NODE_ELEMENT && strcmp(fc_dom_tag(doc, id), "style") == 0) {
        if (*count > 0)
            fc_sbuf_append_byte(b, '\n');
        (*count)++;
        cur = n->first_child;
        while (cur != FC_NONE_ID) {
            const fc_node *cn = fc_dom_node(doc, cur);
            fc_node_id next;
            if (cn == (const fc_node *)0)
                break;
            next = cn->next_sibling;
            collect_style_walk(doc, cur, b, count, 1);
            cur = next;
        }
        return;
    }
    if (n->kind == FC_NODE_TEXT) {
        uint32_t len = 0u;
        const char *txt = fc_dom_text(doc, id, &len);
        if (inside && len > 0u)
            fc_sbuf_append(b, txt, len);
        return;
    }
    cur = n->first_child;
    while (cur != FC_NONE_ID) {
        const fc_node *cn = fc_dom_node(doc, cur);
        fc_node_id next;
        if (cn == (const fc_node *)0)
            break;
        next = cn->next_sibling;
        collect_style_walk(doc, cur, b, count, inside);
        cur = next;
    }
}

uint32_t fc_html_collect_style(const fc_document *doc, char *out, uint32_t cap) {
    fc_sbuf b;
    int count = 0;
    uint32_t copy_len;
    if (doc == (const fc_document *)0 || out == (char *)0 || cap == 0u)
        return 0u;
    fc_sbuf_init(&b);
    collect_style_walk(doc, 0u, &b, &count, 0);
    copy_len = b.len;
    if (copy_len + 1u > cap)
        copy_len = cap - 1u;
    if (copy_len > 0u && b.data != (char *)0)
        memcpy(out, b.data, copy_len);
    out[copy_len] = '\0';
    fc_sbuf_free(&b);
    return copy_len;
}

/* ------------------------------------------------------------------ */
/* strict XML parser (used for standalone .svg input)                 */
/* ------------------------------------------------------------------ */

typedef struct fc_xp {
    const char *src;
    uint32_t len;
    uint32_t pos;
    fc_document *doc;
    fc_node_id *stack;
    uint32_t stack_len;
    uint32_t stack_cap;
} fc_xp;

static int xp_is_ws(unsigned char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static void xp_skip_ws(fc_xp *x) {
    while (x->pos < x->len && xp_is_ws((unsigned char)x->src[x->pos]))
        x->pos++;
}

static void xp_push(fc_xp *x, fc_node_id id) {
    if (x->stack_len >= x->stack_cap) {
        uint32_t ncap = x->stack_cap == 0u ? 32u : x->stack_cap * 2u;
        fc_node_id *grown = (fc_node_id *)realloc(x->stack, ncap * sizeof(fc_node_id));
        if (grown == (fc_node_id *)0)
            return;
        x->stack = grown;
        x->stack_cap = ncap;
    }
    x->stack[x->stack_len++] = id;
}

static fc_node_id xp_current(fc_xp *x) {
    if (x->stack_len == 0u)
        return FC_NONE_ID;
    return x->stack[x->stack_len - 1u];
}

static int xp_starts(fc_xp *x, const char *lit) {
    uint32_t n = (uint32_t)strlen(lit);
    if (x->pos + n > x->len)
        return 0;
    if (memcmp(x->src + x->pos, lit, n) == 0) {
        x->pos += n;
        return 1;
    }
    return 0;
}

static int xp_read_name(fc_xp *x, fc_sbuf *out) {
    uint32_t start = x->pos;
    while (x->pos < x->len) {
        unsigned char c = (unsigned char)x->src[x->pos];
        if (xp_is_ws(c) || c == '>' || c == '/' || c == '=' || c == '<')
            break;
        x->pos++;
    }
    if (x->pos == start)
        return -1;
    return fc_sbuf_append(out, x->src + start, x->pos - start);
}

static int xp_decode_text(const char *src, uint32_t len, fc_sbuf *out, int in_attr) {
    uint32_t i = 0u;
    while (i < len) {
        if (src[i] == '&') {
            char dec[16];
            uint32_t dlen = 0u, consumed = 0u;
            if (fc_html_entity_at((const unsigned char *)src, len, i, dec, &dlen, &consumed, in_attr) &&
                dlen > 0u) {
                fc_sbuf_append(out, dec, dlen);
                i += consumed;
                continue;
            }
        }
        fc_sbuf_append_byte(out, src[i++]);
    }
    return 0;
}

static int xp_parse_element_children(fc_xp *x);

static int xp_parse_element(fc_xp *x) {
    fc_sbuf name;
    fc_node_id el;
    int self_close = 0;
    fc_sbuf_init(&name);
    if (xp_read_name(x, &name) != 0) {
        fc_sbuf_free(&name);
        return -1;
    }
    el = fc_dom_create_element(x->doc, fc_sbuf_cstr(&name));
    if (el == FC_NONE_ID) {
        fc_sbuf_free(&name);
        return -1;
    }
    if (x->stack_len == 0u) {
        if (x->doc->root == FC_NONE_ID)
            x->doc->root = el;
    }
    {
        fc_node_id parent = xp_current(x);
        if (parent != FC_NONE_ID)
            fc_dom_append(x->doc, parent, el);
        else
            fc_dom_append(x->doc, 0u, el);
    }
    xp_push(x, el);
    for (;;) {
        fc_sbuf an;
        fc_sbuf av;
        xp_skip_ws(x);
        if (x->pos >= x->len) {
            fc_sbuf_free(&name);
            return -1;
        }
        if (x->src[x->pos] == '/') {
            x->pos++;
            if (x->pos >= x->len || x->src[x->pos] != '>') {
                fc_sbuf_free(&name);
                return -1;
            }
            x->pos++;
            self_close = 1;
            break;
        }
        if (x->src[x->pos] == '>') {
            x->pos++;
            break;
        }
        fc_sbuf_init(&an);
        fc_sbuf_init(&av);
        if (xp_read_name(x, &an) != 0) {
            fc_sbuf_free(&an);
            fc_sbuf_free(&av);
            fc_sbuf_free(&name);
            return -1;
        }
        xp_skip_ws(x);
        if (x->pos < x->len && x->src[x->pos] == '=') {
            unsigned char q = 0u;
            uint32_t vstart;
            x->pos++;
            xp_skip_ws(x);
            if (x->pos >= x->len) {
                fc_sbuf_free(&an);
                fc_sbuf_free(&av);
                fc_sbuf_free(&name);
                return -1;
            }
            q = (unsigned char)x->src[x->pos];
            if (q != '"' && q != '\'') {
                fc_sbuf_free(&an);
                fc_sbuf_free(&av);
                fc_sbuf_free(&name);
                return -1;
            }
            x->pos++;
            vstart = x->pos;
            while (x->pos < x->len && (unsigned char)x->src[x->pos] != q)
                x->pos++;
            if (x->pos >= x->len) {
                fc_sbuf_free(&an);
                fc_sbuf_free(&av);
                fc_sbuf_free(&name);
                return -1;
            }
            xp_decode_text(x->src + vstart, x->pos - vstart, &av, 1);
            x->pos++;
        }
        fc_dom_set_attr_exact(x->doc, el, fc_sbuf_cstr(&an), fc_sbuf_cstr(&av));
        fc_sbuf_free(&an);
        fc_sbuf_free(&av);
    }
    if (self_close) {
        x->stack_len--;
        fc_sbuf_free(&name);
        return 0;
    }
    if (xp_parse_element_children(x) != 0) {
        fc_sbuf_free(&name);
        return -1;
    }
    if (x->stack_len == 0u)
        return -1;
    {
        fc_node_id top = xp_current(x);
        if (top != el) {
            fc_sbuf_free(&name);
            return -1;
        }
    }
    x->stack_len--;
    fc_sbuf_free(&name);
    return 0;
}

static int xp_parse_element_children(fc_xp *x) {
    for (;;) {
        if (x->pos >= x->len)
            return -1;
        if (x->src[x->pos] == '<') {
            if (x->pos + 1u < x->len && x->src[x->pos + 1u] == '/') {
                x->pos += 2u;
                {
                    fc_sbuf en;
                    fc_node_id top;
                    fc_sbuf_init(&en);
                    if (xp_read_name(x, &en) != 0) {
                        fc_sbuf_free(&en);
                        return -1;
                    }
                    xp_skip_ws(x);
                    if (x->pos >= x->len || x->src[x->pos] != '>') {
                        fc_sbuf_free(&en);
                        return -1;
                    }
                    x->pos++;
                    top = xp_current(x);
                    if (top == FC_NONE_ID ||
                        strcmp(fc_dom_tag(x->doc, top), fc_sbuf_cstr(&en)) != 0) {
                        fc_sbuf_free(&en);
                        return -1;
                    }
                    fc_sbuf_free(&en);
                    return 0;
                }
            }
            if (x->pos + 3u < x->len && memcmp(x->src + x->pos, "<!--", 4u) == 0) {
                uint32_t start;
                x->pos += 4u;
                start = x->pos;
                while (x->pos + 2u < x->len && memcmp(x->src + x->pos, "-->", 3u) != 0)
                    x->pos++;
                if (x->pos + 2u >= x->len)
                    return -1;
                {
                    fc_node_id c = fc_dom_create(x->doc, FC_NODE_COMMENT, 0u);
                    if (c != FC_NONE_ID) {
                        fc_dom_set_text(x->doc, c, x->src + start, x->pos - start);
                        fc_dom_append(x->doc, xp_current(x), c);
                    }
                }
                x->pos += 3u;
                continue;
            }
            if (x->pos + 8u < x->len && memcmp(x->src + x->pos, "<![CDATA[", 9u) == 0) {
                uint32_t start;
                x->pos += 9u;
                start = x->pos;
                while (x->pos + 2u < x->len && memcmp(x->src + x->pos, "]]>", 3u) != 0)
                    x->pos++;
                if (x->pos + 2u >= x->len)
                    return -1;
                {
                    fc_node_id t = fc_dom_create_text(x->doc, x->src + start, x->pos - start);
                    if (t != FC_NONE_ID)
                        fc_dom_append(x->doc, xp_current(x), t);
                }
                x->pos += 3u;
                continue;
            }
            x->pos++;
            if (xp_parse_element(x) != 0)
                return -1;
            continue;
        }
        {
            uint32_t start = x->pos;
            fc_sbuf text;
            fc_node_id t;
            while (x->pos < x->len && x->src[x->pos] != '<')
                x->pos++;
            if (x->pos > start) {
                fc_sbuf_init(&text);
                xp_decode_text(x->src + start, x->pos - start, &text, 0);
                t = fc_dom_create_text(x->doc, fc_sbuf_cstr(&text), text.len);
                if (t != FC_NONE_ID)
                    fc_dom_append(x->doc, xp_current(x), t);
                fc_sbuf_free(&text);
            }
        }
    }
}

int fc_html_parse_xml(fc_document *doc, const char *src, uint32_t len) {
    fc_xp x;
    int result = 0;
    if (doc == (fc_document *)0 || src == (const char *)0)
        return -1;
    if (fc_dom_reset(doc) != 0)
        return -1;
    if (fc_dom_create(doc, FC_NODE_DOCUMENT, 0u) == FC_NONE_ID)
        return -1;
    memset(&x, 0, sizeof(x));
    x.src = src;
    x.len = len;
    x.doc = doc;
    for (;;) {
        xp_skip_ws(&x);
        if (x.pos >= x.len)
            break;
        if (x.src[x.pos] != '<') {
            result = -1;
            break;
        }
        if (x.pos + 1u < x.len && x.src[x.pos + 1u] == '?') {
            x.pos += 2u;
            while (x.pos + 1u < x.len && !(x.src[x.pos] == '?' && x.src[x.pos + 1u] == '>'))
                x.pos++;
            if (x.pos + 1u >= x.len) {
                result = -1;
                break;
            }
            x.pos += 2u;
            continue;
        }
        if (x.pos + 3u < x.len && memcmp(x.src + x.pos, "<!--", 4u) == 0) {
            uint32_t start;
            x.pos += 4u;
            start = x.pos;
            while (x.pos + 2u < x.len && memcmp(x.src + x.pos, "-->", 3u) != 0)
                x.pos++;
            if (x.pos + 2u >= x.len) {
                result = -1;
                break;
            }
            {
                fc_node_id c = fc_dom_create(doc, FC_NODE_COMMENT, 0u);
                if (c != FC_NONE_ID) {
                    fc_dom_set_text(doc, c, x.src + start, x.pos - start);
                    fc_dom_append(doc, 0u, c);
                }
            }
            x.pos += 3u;
            continue;
        }
        if (x.pos + 8u < x.len && ser_ci_eq(x.src + x.pos, "<!DOCTYPE", 9u)) {
            while (x.pos < x.len && x.src[x.pos] != '>')
                x.pos++;
            if (x.pos >= x.len) {
                result = -1;
                break;
            }
            x.pos++;
            continue;
        }
        x.pos++;
        if (xp_parse_element(&x) != 0) {
            result = -1;
            break;
        }
        if (x.stack_len != 0u) {
            result = -1;
            break;
        }
    }
    if (x.stack != (fc_node_id *)0)
        free(x.stack);
    if (result != 0) {
        doc->root = FC_NONE_ID;
        return -1;
    }
    return 0;
}
