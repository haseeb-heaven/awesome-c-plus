/* fc_paint_svg.cp — inline <svg> serialization and SVG document rendering. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "../include/fc_paint.hp"
#include "../include/fc_svg.hp"
#include "fc_paint_internal.hp"

static void *fc_paint_mem_alloc(size_t n) { return malloc(n); }
static void *fc_paint_mem_calloc(size_t n, size_t size) { return calloc(n, size); }
static void *fc_paint_mem_realloc(void *p, size_t n) { return realloc(p, n); }
static void fc_paint_mem_free(void *p) { free(p); }

class PaintBuf {
    char *data;
    uint32_t len;
    uint32_t cap;

    PaintBuf(void) {
        this->data = (char *)0;
        this->len = 0u;
        this->cap = 0u;
    }

    int reserve(uint32_t extra) {
        if (this->len + extra + 1u > this->cap) {
            uint32_t ncap = this->cap == 0u ? 256u : this->cap;
            char *grown;
            while (ncap < this->len + extra + 1u) {
                if (ncap > 0x3FFFFFFFu)
                    return -1;
                ncap *= 2u;
            }
            grown = (char *)fc_paint_mem_realloc(this->data, ncap);
            if (grown == (char *)0)
                return -1;
            this->data = grown;
            this->cap = ncap;
        }
        return 0;
    }

    void append(const char *s, uint32_t len) {
        if (len == 0u || s == (const char *)0)
            return;
        if (this->reserve( len) != 0)
            return;
        memcpy(this->data + this->len, s, len);
        this->len += len;
        this->data[this->len] = '\0';
    }

    void cstr(const char *s) {
        if (s == (const char *)0)
            return;
        this->append( s, (uint32_t)strlen(s));
    }

    void escaped(const char *s, uint32_t len, int attr) {
        uint32_t i;
        for (i = 0u; i < len; i++) {
            char c = s[i];
            if (c == '&') {
                this->cstr( "&amp;");
            } else if (c == '<') {
                this->cstr( "&lt;");
            } else if (c == '>') {
                this->cstr( "&gt;");
            } else if (c == '"' && attr) {
                this->cstr( "&quot;");
            } else {
                this->append( &c, 1u);
            }
        }
    }

    void drop(void) {
        if (this->data != (char *)0)
            fc_paint_mem_free(this->data);
        this->data = (char *)0;
        this->len = 0u;
        this->cap = 0u;
    }
};

static void fc_paint_serialize_node(const fc_document *doc, fc_node_id id,
                                    PaintBuf *b, int is_root, int depth) {
    FCArena *fc_ref_0 = &doc->attrs;
    FCIntern *fc_ref_1 = doc->intern;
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
            b->cstr( "<svg viewBox=\"");
            b->escaped( vb, (uint32_t)strlen(vb), 1);
            b->cstr( "\">");
        } else {
            b->cstr( "<svg>");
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
                b->escaped( text, tlen, 0);
        } else if (cn->kind == FC_NODE_ELEMENT) {
            const fc_attr *attrs = (const fc_attr *)fc_ref_0->ptr( cn->attrs_off);
            tag = fc_dom_tag(doc, child);
            if (tag == (const char *)0)
                tag = "g";
            b->cstr( "<");
            b->cstr( tag);
            if (attrs != (const fc_attr *)0) {
                for (i = 0u; i < cn->attr_count; i++) {
                    const char *aname = fc_ref_1->str( attrs[i].name_id);
                    if (aname == (const char *)0)
                        continue;
                    if (attrs[i].value_off + attrs[i].value_len > doc->text.len ||
                        doc->text.data == (unsigned char *)0)
                        continue;
                    if (strcmp(aname, "data-falco-original") == 0 ||
                        strcmp(aname, "data-falco-standalone") == 0)
                        continue;
                    b->cstr( " ");
                    b->cstr( aname);
                    b->cstr( "=\"");
                    b->escaped( (const char *)(doc->text.data + attrs[i].value_off),
                                         attrs[i].value_len, 1);
                    b->cstr( "\"");
                }
            }
            if (cn->first_child == FC_NONE_ID) {
                b->cstr( "/>");
            } else {
                b->cstr( ">");
                fc_paint_serialize_node(doc, child, b, 0, depth + 1);
                b->cstr( "</");
                b->cstr( tag);
                b->cstr( ">");
            }
        }
        child = cn->next_sibling;
    }
    if (is_root)
        b->cstr( "</svg>");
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
    PaintBuf buf;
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
    buf.drop();
}
