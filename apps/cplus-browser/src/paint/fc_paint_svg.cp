/* fc_paint_svg.cp — inline <svg> serialization and SVG document rendering. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "../include/fc_paint.hp"
#include "../include/fc_svg.hp"
#include "fc_paint_internal.hp"

typedef struct fc_paint_buf {
    char *data;
    uint32_t len;
    uint32_t cap;
} fc_paint_buf;

static int fc_paint_buf_reserve(fc_paint_buf *b, uint32_t extra) {
    if (b->len + extra + 1u > b->cap) {
        uint32_t ncap = b->cap == 0u ? 256u : b->cap;
        char *grown;
        while (ncap < b->len + extra + 1u) {
            if (ncap > 0x3FFFFFFFu)
                return -1;
            ncap *= 2u;
        }
        grown = (char *)realloc(b->data, ncap);
        if (grown == (char *)0)
            return -1;
        b->data = grown;
        b->cap = ncap;
    }
    return 0;
}

static void fc_paint_buf_append(fc_paint_buf *b, const char *s, uint32_t len) {
    if (len == 0u || s == (const char *)0)
        return;
    if (fc_paint_buf_reserve(b, len) != 0)
        return;
    memcpy(b->data + b->len, s, len);
    b->len += len;
    b->data[b->len] = '\0';
}

static void fc_paint_buf_cstr(fc_paint_buf *b, const char *s) {
    if (s == (const char *)0)
        return;
    fc_paint_buf_append(b, s, (uint32_t)strlen(s));
}

static void fc_paint_buf_escaped(fc_paint_buf *b, const char *s, uint32_t len, int attr) {
    uint32_t i;
    for (i = 0u; i < len; i++) {
        char c = s[i];
        if (c == '&') {
            fc_paint_buf_cstr(b, "&amp;");
        } else if (c == '<') {
            fc_paint_buf_cstr(b, "&lt;");
        } else if (c == '>') {
            fc_paint_buf_cstr(b, "&gt;");
        } else if (c == '"' && attr) {
            fc_paint_buf_cstr(b, "&quot;");
        } else {
            fc_paint_buf_append(b, &c, 1u);
        }
    }
}

static void fc_paint_serialize_node(const fc_document *doc, fc_node_id id,
                                    fc_paint_buf *b, int is_root, int depth) {
    const fc_node *n;
    uint32_t i;
    uint32_t child;
    const char *tag;

    if (doc == (const fc_document *)0 || depth > 64)
        return;
    if (is_root) {
        const char *vb = fc_dom_get_attr(doc, id, "viewBox");
        if (vb == (const char *)0)
            vb = fc_dom_get_attr(doc, id, "viewbox");
        if (vb != (const char *)0) {
            fc_paint_buf_cstr(b, "<svg viewBox=\"");
            fc_paint_buf_escaped(b, vb, (uint32_t)strlen(vb), 1);
            fc_paint_buf_cstr(b, "\">");
        } else {
            fc_paint_buf_cstr(b, "<svg>");
        }
    }
    n = fc_dom_node(doc, id);
    if (n == (const fc_node *)0)
        return;
    child = n->first_child;
    while (child != FC_NONE_ID) {
        const fc_node *cn = fc_dom_node(doc, child);
        if (cn == (const fc_node *)0)
            break;
        if (cn->kind == FC_NODE_TEXT) {
            uint32_t tlen = 0u;
            const char *text = fc_dom_text(doc, child, &tlen);
            if (text != (const char *)0 && tlen > 0u)
                fc_paint_buf_escaped(b, text, tlen, 0);
        } else if (cn->kind == FC_NODE_ELEMENT) {
            const fc_attr *attrs = (const fc_attr *)fc_arena_ptr(&doc->attrs, cn->attrs_off);
            tag = fc_dom_tag(doc, child);
            if (tag == (const char *)0)
                tag = "g";
            fc_paint_buf_cstr(b, "<");
            fc_paint_buf_cstr(b, tag);
            if (attrs != (const fc_attr *)0) {
                for (i = 0u; i < cn->attr_count; i++) {
                    const char *aname = fc_intern_str(doc->intern, attrs[i].name_id);
                    if (aname == (const char *)0)
                        continue;
                    if (attrs[i].value_off + attrs[i].value_len > doc->text.len ||
                        doc->text.data == (unsigned char *)0)
                        continue;
                    if (strcmp(aname, "data-falco-original") == 0 ||
                        strcmp(aname, "data-falco-standalone") == 0)
                        continue;
                    fc_paint_buf_cstr(b, " ");
                    fc_paint_buf_cstr(b, aname);
                    fc_paint_buf_cstr(b, "=\"");
                    fc_paint_buf_escaped(b, (const char *)(doc->text.data + attrs[i].value_off),
                                         attrs[i].value_len, 1);
                    fc_paint_buf_cstr(b, "\"");
                }
            }
            if (cn->first_child == FC_NONE_ID) {
                fc_paint_buf_cstr(b, "/>");
            } else {
                fc_paint_buf_cstr(b, ">");
                fc_paint_serialize_node(doc, child, b, 0, depth + 1);
                fc_paint_buf_cstr(b, "</");
                fc_paint_buf_cstr(b, tag);
                fc_paint_buf_cstr(b, ">");
            }
        }
        child = cn->next_sibling;
    }
    if (is_root)
        fc_paint_buf_cstr(b, "</svg>");
}

void fc_paint_svg_document(fc_paint_ctx *ctx, const char *svg_xml, uint32_t len,
                           const fc_rect *r) {
    fc_svg_doc *svg;
    fc_canvas tmp;
    fc_rect viewport;
    uint32_t w;
    uint32_t h;
    fc_color transparent;
    int rc;

    if (ctx == (fc_paint_ctx *)0 || ctx->canvas == (fc_canvas *)0 ||
        svg_xml == (const char *)0 || len == 0u || r == (const fc_rect *)0)
        return;
    if (r->w <= 0.0f || r->h <= 0.0f)
        return;
    w = (uint32_t)ceilf(r->w);
    h = (uint32_t)ceilf(r->h);
    if (w == 0u)
        w = 1u;
    if (h == 0u)
        h = 1u;
    svg = fc_svg_parse(svg_xml, len);
    if (svg == (fc_svg_doc *)0)
        return;
    transparent.r = 0.0f;
    transparent.g = 0.0f;
    transparent.b = 0.0f;
    transparent.a = 0.0f;
    if (fc_canvas_init(&tmp, w, h, transparent) != 0) {
        fc_svg_drop(svg);
        return;
    }
    viewport.x = 0.0f;
    viewport.y = 0.0f;
    viewport.w = (float)w;
    viewport.h = (float)h;
    rc = fc_svg_render(svg, &tmp, &viewport);
    if (rc == 0)
        fc_canvas_blit(ctx->canvas, &tmp,
                       (int32_t)floorf(r->x + 0.5f),
                       (int32_t)floorf(r->y + 0.5f), 1.0f);
    fc_canvas_drop(&tmp);
    fc_svg_drop(svg);
}

static void fc_paint_unescape(char *s, const char *needle, char repl) {
    uint32_t nlen = (uint32_t)strlen(needle);
    char *q = s;
    while ((q = strstr(q, needle)) != (char *)0) {
        size_t rest;
        *q = repl;
        rest = strlen(q + nlen);
        memmove(q + 1, q + nlen, rest + 1u);
        q += 1;
    }
}

void fc_paint_inline_svg(fc_paint_ctx *ctx, fc_node_id node, const fc_rect *r) {
    const char *original;
    fc_paint_buf buf;
    if (ctx == (fc_paint_ctx *)0 || ctx->doc == (const fc_document *)0 || r == (const fc_rect *)0)
        return;
    if (node == FC_NONE_ID)
        return;
    original = fc_dom_get_attr(ctx->doc, node, "data-falco-original");
    if (original != (const char *)0 && *original != '\0') {
        char *copy = (char *)malloc(strlen(original) + 1u);
        uint32_t len;
        if (copy == (char *)0)
            return;
        strcpy(copy, original);
        fc_paint_unescape(copy, "&amp;", '&');
        fc_paint_unescape(copy, "&quot;", '"');
        len = (uint32_t)strlen(copy);
        fc_paint_svg_document(ctx, copy, len, r);
        free(copy);
        return;
    }
    memset(&buf, 0, sizeof(buf));
    fc_paint_serialize_node(ctx->doc, node, &buf, 1, 0);
    if (buf.data != (char *)0 && buf.len > 0u)
        fc_paint_svg_document(ctx, buf.data, buf.len, r);
    if (buf.data != (char *)0)
        free(buf.data);
}
