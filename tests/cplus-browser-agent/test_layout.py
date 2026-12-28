"""Layout module tests (W1-6) for cplus-browser-agent.

Builds a self-contained harness that compiles the real src/layout/*.cp
sources against the frozen cb_* headers, an in-memory DOM/style/font stub
(deterministic 8 px per character at 16 px) and a coordinate test driver.
Every fixture uses fixed dimensions and asserts exact box geometry.
Zero external network.
"""
from __future__ import annotations

import os
import shutil
import subprocess
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import pytest

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
APP = ROOT / "apps" / "cplus-browser-agent"
SRC = APP / "src"
INC = SRC / "include"
LAYOUT = SRC / "layout"
BASE = SRC / "base" / "cb_base.cp"

LAYOUT_FILES = [
    "cb_layout_box.cp",
    "cb_layout_block.cp",
    "cb_layout_inline.cp",
    "cb_layout_flex.cp",
    "cb_layout_pos.cp",
]

STUB_API_HP = r"""#ifndef TST_STUB_API_HP
#define TST_STUB_API_HP

#include <stdint.h>
#include "{INC}/cb_base.hp"
#include "{INC}/cb_dom.hp"
#include "{INC}/cb_css.hp"
#include "{INC}/cb_fonts.hp"

struct CbStyleTable {
    uint32_t node[2048];
    uint32_t prop[2048];
    char value[2048][128];
    uint32_t count;
    CbIntern *intern;
};

void tst_styles_init(CbStyleTable *t, CbDom *d);
void tst_style(CbStyleTable *t, uint32_t node, const char *prop, const char *value);
void tst_stylef(CbStyleTable *t, uint32_t node, const char *prop, const char *fmt, ...);

#endif
"""

STUB_CP = r"""/* Test stubs for the layout module: an in-memory DOM builder, a flat
 * property-bag style table and deterministic font metrics. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <stdint.h>
#include "stub_api.hp"

/* ---------------- DOM ---------------- */

int cb_dom_init(CbDom *dom) {
    if (!dom) return -1;
    memset(dom, 0, sizeof(*dom));
    if (cb_intern_init(&dom->intern, 256) != 0) return -1;
    dom->node_capacity = 16;
    dom->nodes = (CbNode *)calloc(dom->node_capacity, sizeof(CbNode));
    if (!dom->nodes) return -1;
    dom->node_count = 1; /* slot 0 reserved */
    dom->attr_capacity = 16;
    dom->attrs = (CbAttr *)calloc(dom->attr_capacity, sizeof(CbAttr));
    if (!dom->attrs) return -1;
    dom->attr_count = 0;
    {
        uint32_t root = cb_dom_new_node(dom, CB_NT_DOCUMENT);
        dom->root = root;
    }
    return 0;
}

void cb_dom_clear(CbDom *dom) {
    if (!dom) return;
    dom->node_count = 1;
    dom->attr_count = 0;
    cb_intern_clear(&dom->intern);
}

void cb_dom_drop(CbDom *dom) {
    if (!dom) return;
    free(dom->nodes);
    free(dom->attrs);
    cb_intern_drop(&dom->intern);
    memset(dom, 0, sizeof(*dom));
}

CbIntern *cb_dom_intern(CbDom *dom) {
    return dom ? &dom->intern : NULL;
}

static CbNode *tst_grow_nodes(CbDom *dom) {
    if (dom->node_count >= dom->node_capacity) {
        uint32_t ncap = dom->node_capacity ? dom->node_capacity * 2 : 16;
        CbNode *nn = (CbNode *)realloc(dom->nodes, (size_t)ncap * sizeof(CbNode));
        if (!nn) return NULL;
        memset(nn + dom->node_capacity, 0, (size_t)(ncap - dom->node_capacity) * sizeof(CbNode));
        dom->nodes = nn;
        dom->node_capacity = ncap;
    }
    return &dom->nodes[dom->node_count];
}

uint32_t cb_dom_new_node(CbDom *dom, CbNodeType type) {
    CbNode *n;
    uint32_t id;
    if (!dom) return CB_NODE_NONE;
    n = tst_grow_nodes(dom);
    if (!n) return CB_NODE_NONE;
    id = dom->node_count++;
    memset(n, 0, sizeof(CbNode));
    n->type = (uint32_t)type;
    n->parent = CB_NODE_NONE;
    n->first_child = CB_NODE_NONE;
    n->last_child = CB_NODE_NONE;
    n->next = CB_NODE_NONE;
    n->prev = CB_NODE_NONE;
    return id;
}

uint32_t cb_dom_new_element(CbDom *dom, const char *tag) {
    char buf[128];
    size_t i, len;
    uint32_t id;
    CbNode *n;
    if (!dom || !tag) return CB_NODE_NONE;
    len = strlen(tag);
    if (len >= sizeof(buf)) len = sizeof(buf) - 1;
    for (i = 0; i < len; i++) {
        char c = tag[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        buf[i] = c;
    }
    buf[len] = '\0';
    id = cb_dom_new_node(dom, CB_NT_ELEMENT);
    if (id == CB_NODE_NONE) return id;
    n = &dom->nodes[id];
    n->tag = cb_intern_get(&dom->intern, buf);
    return id;
}

uint32_t cb_dom_new_text(CbDom *dom, const char *utf8, size_t len) {
    uint32_t id;
    CbNode *n;
    if (!dom) return CB_NODE_NONE;
    id = cb_dom_new_node(dom, CB_NT_TEXT);
    if (id == CB_NODE_NONE) return id;
    n = &dom->nodes[id];
    n->text = cb_intern_getn(&dom->intern, utf8 ? utf8 : "", len);
    return id;
}

int cb_dom_append_child(CbDom *dom, uint32_t parent, uint32_t child) {
    CbNode *p, *c;
    if (!dom || parent == CB_NODE_NONE || child == CB_NODE_NONE) return -1;
    if (parent >= dom->node_count || child >= dom->node_count) return -1;
    if (dom->nodes[child].parent != CB_NODE_NONE) {
        /* detach */
        CbNode *oldp = &dom->nodes[dom->nodes[child].parent];
        uint32_t prev = dom->nodes[child].prev;
        uint32_t next = dom->nodes[child].next;
        if (prev != CB_NODE_NONE) dom->nodes[prev].next = next;
        else oldp->first_child = next;
        if (next != CB_NODE_NONE) dom->nodes[next].prev = prev;
        else oldp->last_child = prev;
        oldp->child_count--;
    }
    p = &dom->nodes[parent];
    c = &dom->nodes[child];
    c->parent = parent;
    c->next = CB_NODE_NONE;
    c->prev = p->last_child;
    if (p->last_child != CB_NODE_NONE) dom->nodes[p->last_child].next = child;
    else p->first_child = child;
    p->last_child = child;
    p->child_count++;
    return 0;
}

CbNode *cb_dom_node(CbDom *dom, uint32_t id) {
    if (!dom || id == CB_NODE_NONE || id >= dom->node_count) return NULL;
    return &dom->nodes[id];
}

const CbNode *cb_dom_node_const(const CbDom *dom, uint32_t id) {
    if (!dom || id == CB_NODE_NONE || id >= dom->node_count) return NULL;
    return &dom->nodes[id];
}

const char *cb_dom_tag(const CbDom *dom, uint32_t node) {
    const CbNode *n = cb_dom_node_const(dom, node);
    if (!n || n->type != CB_NT_ELEMENT) return "";
    return cb_intern_str(&dom->intern, n->tag);
}

const char *cb_dom_text(const CbDom *dom, uint32_t node) {
    const CbNode *n = cb_dom_node_const(dom, node);
    if (!n) return "";
    return cb_intern_str(&dom->intern, n->text);
}

int cb_dom_set_attr(CbDom *dom, uint32_t node, const char *name, const char *value) {
    CbNode *n;
    uint32_t i;
    uint32_t nid, vid;
    CbAttr *na;
    if (!dom || !name) return -1;
    n = cb_dom_node(dom, node);
    if (!n) return -1;
    nid = cb_intern_get(&dom->intern, name);
    vid = cb_intern_get(&dom->intern, value ? value : "");
    for (i = n->attr_offset; i < n->attr_offset + n->attr_count; i++) {
        if (dom->attrs[i].name == nid) {
            dom->attrs[i].value = vid;
            return 0;
        }
    }
    if (dom->attr_count >= dom->attr_capacity) {
        uint32_t ncap = dom->attr_capacity ? dom->attr_capacity * 2 : 16;
        na = (CbAttr *)realloc(dom->attrs, (size_t)ncap * sizeof(CbAttr));
        if (!na) return -1;
        dom->attrs = na;
        dom->attr_capacity = ncap;
    }
    if (n->attr_count == 0) n->attr_offset = dom->attr_count;
    dom->attrs[dom->attr_count].name = nid;
    dom->attrs[dom->attr_count].value = vid;
    dom->attrs[dom->attr_count].ns = 0;
    dom->attr_count++;
    n->attr_count++;
    return 0;
}

const char *cb_dom_attr(const CbDom *dom, uint32_t node, const char *name) {
    const CbNode *n = cb_dom_node_const(dom, node);
    uint32_t i;
    uint32_t nid;
    if (!dom || !n || !name) return "";
    nid = cb_intern_get(&dom->intern, name);
    for (i = n->attr_offset; i < n->attr_offset + n->attr_count; i++) {
        if (dom->attrs[i].name == nid) return cb_intern_str(&dom->intern, dom->attrs[i].value);
    }
    return "";
}

int cb_dom_has_attr(const CbDom *dom, uint32_t node, const char *name) {
    const char *v = cb_dom_attr(dom, node, name);
    return v && v[0] != '\0';
}

/* ---------------- CSS style table ---------------- */

static void tst_lower(char *dst, const char *src, size_t cap) {
    size_t i = 0;
    if (!cap) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    while (src[i] && i + 1 < cap) {
        char c = src[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        dst[i] = c;
        i++;
    }
    dst[i] = '\0';
}

void tst_styles_init(CbStyleTable *t, CbDom *d) {
    memset(t, 0, sizeof(*t));
    t->intern = cb_dom_intern(d);
}

void tst_style(CbStyleTable *t, uint32_t node, const char *prop, const char *value) {
    uint32_t pid;
    uint32_t i;
    if (!t || !prop) return;
    pid = cb_intern_get(t->intern, prop);
    for (i = 0; i < t->count; i++) {
        if (t->node[i] == node && t->prop[i] == pid) {
            snprintf(t->value[i], sizeof(t->value[i]), "%s", value ? value : "");
            return;
        }
    }
    if (t->count >= 2048) return;
    t->node[t->count] = node;
    t->prop[t->count] = pid;
    snprintf(t->value[t->count], sizeof(t->value[t->count]), "%s", value ? value : "");
    t->count++;
}

void tst_stylef(CbStyleTable *t, uint32_t node, const char *prop, const char *fmt, ...) {
    char buf[128];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    tst_style(t, node, prop, buf);
}

static const char *tst_find(const CbStyleTable *table, uint32_t node, uint32_t prop) {
    uint32_t i;
    const char *pname;
    if (!table || !table->intern || prop == 0) return "";
    pname = cb_intern_str(table->intern, prop);
    for (i = 0; i < table->count; i++) {
        if (table->node[i] == node) {
            const char *pn = cb_intern_str(table->intern, table->prop[i]);
            if (strcmp(pn, pname) == 0) return table->value[i];
        }
    }
    return "";
}

const char *cb_style_raw(const CbStyleTable *table, uint32_t node, uint32_t prop) {
    return tst_find(table, node, prop);
}

int cb_style_has(const CbStyleTable *table, uint32_t node, uint32_t prop) {
    return tst_find(table, node, prop)[0] != '\0';
}

int cb_style_keyword_is(const CbStyleTable *table, uint32_t node, uint32_t prop,
                        const char *keyword) {
    char a[128], b[128];
    tst_lower(a, tst_find(table, node, prop), sizeof(a));
    tst_lower(b, keyword, sizeof(b));
    return strcmp(a, b) == 0;
}

float cb_style_len(const CbStyleTable *table, uint32_t node, uint32_t prop, float pct_base,
                   float fallback) {
    char buf[128];
    const char *raw = tst_find(table, node, prop);
    char *endp = buf;
    double v;
    if (!raw || raw[0] == '\0') return fallback;
    snprintf(buf, sizeof(buf), "%s", raw);
    v = strtod(buf, &endp);
    if (endp == buf) return fallback;
    if (endp && *endp == '%') return pct_base * (float)v / 100.0f;
    if (endp && (strncmp(endp, "px", 2) == 0 || *endp == '\0')) return (float)v;
    return fallback;
}

int cb_style_number(const CbStyleTable *table, uint32_t node, uint32_t prop, float fallback_num,
                    float *out) {
    char buf[128];
    const char *raw = tst_find(table, node, prop);
    char *endp = buf;
    double v;
    if (!raw || raw[0] == '\0') {
        if (out) *out = fallback_num;
        return 0;
    }
    snprintf(buf, sizeof(buf), "%s", raw);
    v = strtod(buf, &endp);
    if (endp == buf) {
        if (out) *out = fallback_num;
        return 0;
    }
    if (out) *out = (float)v;
    return 1;
}

int cb_style_color(const CbStyleTable *table, uint32_t node, uint32_t prop, CbColor *out) {
    (void)table;
    (void)node;
    (void)prop;
    if (out) *out = cb_color_transparent();
    return 0;
}

int cb_style_display_none(const CbStyleTable *table, uint32_t node) {
    return cb_style_keyword_is(table, node, cb_intern_get(table->intern, "display"), "none");
}

int cb_style_visible(const CbStyleTable *table, uint32_t node) {
    (void)table;
    (void)node;
    return 1;
}

/* ---------------- Fonts (deterministic metrics) ---------------- */

CbFontId cb_font_match(CbFontDb *db, const CbFontDesc *desc, const char **out_family) {
    (void)db;
    (void)desc;
    if (out_family) *out_family = "Stub Sans";
    return 1;
}

int cb_font_metrics(const CbFontDb *db, CbFontId id, float size_px, CbFontMetrics *out) {
    (void)db;
    (void)id;
    if (!out) return -1;
    out->ascent = 0.8f * size_px;
    out->descent = 0.2f * size_px;
    out->line_gap = 0.0f;
    out->x_height = 0.5f * size_px;
    out->cap_height = 0.7f * size_px;
    out->underline_position = -0.1f * size_px;
    out->underline_thickness = size_px * 0.06f;
    out->strikeout_position = 0.3f * size_px;
    out->strikeout_thickness = size_px * 0.06f;
    return 0;
}

float cb_font_text_width(CbFontDb *db, CbFontId id, const char *utf8, size_t len, float size_px) {
    (void)db;
    (void)id;
    (void)utf8;
    return 0.5f * size_px * (float)len;
}

void cb_image_free(CbImage *image) {
    if (!image) return;
    if (image->pixels && image->owns) free(image->pixels);
    image->width = 0;
    image->height = 0;
    image->owns = 0;
}
"""

DRIVER_CP = r"""/* Test driver: exercises cb_layout_compute against fixed-dimension fixtures
 * and checks every box coordinate with deterministic 8px/char metrics. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <math.h>
#include <stdint.h>
#include "stub_api.hp"
#include "{INC}/cb_layout.hp"

static int g_fail = 0;

static void check_f(const char *name, float got, float want) {
    if (fabsf(got - want) > 0.06f) {
        printf("FAIL %s got=%.3f want=%.3f\n", name, got, want);
        g_fail++;
    } else {
        printf("ok %s\n", name);
    }
}

static void check_i(const char *name, int got, int want) {
    if (got != want) {
        printf("FAIL %s got=%d want=%d\n", name, got, want);
        g_fail++;
    } else {
        printf("ok %s\n", name);
    }
}

typedef struct Fixture {
    CbDom dom;
    CbStyleTable styles;
} Fixture;

static void fx_init(Fixture *f) {
    cb_dom_init(&f->dom);
    tst_styles_init(&f->styles, &f->dom);
}

static void fx_done(Fixture *f) {
    cb_dom_drop(&f->dom);
}

static uint32_t el(Fixture *f, const char *tag, uint32_t parent) {
    uint32_t id = cb_dom_new_element(&f->dom, tag);
    if (parent != CB_NODE_NONE) cb_dom_append_child(&f->dom, parent, id);
    return id;
}

static uint32_t tx(Fixture *f, uint32_t parent, const char *s) {
    uint32_t id = cb_dom_new_text(&f->dom, s, strlen(s));
    cb_dom_append_child(&f->dom, parent, id);
    return id;
}

static void sty(Fixture *f, uint32_t node, const char *prop, const char *value) {
    tst_style(&f->styles, node, prop, value);
}

static void box_all(Fixture *f, uint32_t node, const char *val) {
    sty(f, node, "border-top-width", val);
    sty(f, node, "border-right-width", val);
    sty(f, node, "border-bottom-width", val);
    sty(f, node, "border-left-width", val);
}

static void pad_all(Fixture *f, uint32_t node, const char *val) {
    sty(f, node, "padding-top", val);
    sty(f, node, "padding-right", val);
    sty(f, node, "padding-bottom", val);
    sty(f, node, "padding-left", val);
}

static void mg_all(Fixture *f, uint32_t node, const char *val) {
    sty(f, node, "margin-top", val);
    sty(f, node, "margin-right", val);
    sty(f, node, "margin-bottom", val);
    sty(f, node, "margin-left", val);
}

static uint32_t page(Fixture *f, uint32_t *out_html, uint32_t *out_body) {
    uint32_t html = el(f, "html", f->dom.root);
    uint32_t body = el(f, "body", html);
    sty(f, html, "margin-top", "0px"); sty(f, html, "margin-right", "0px");
    sty(f, html, "margin-bottom", "0px"); sty(f, html, "margin-left", "0px");
    mg_all(f, body, "0px");
    *out_html = html;
    *out_body = body;
    return body;
}

static int run_layout(CbLayout *layout, Fixture *f, float w, float h) {
    CbViewport vp;
    cb_viewport_init(&vp, w, h, 1.0f);
    return cb_layout_compute(layout, &f->dom, &f->styles, &vp, NULL, NULL, NULL);
}

static const CbBox *bx(CbLayout *layout, uint32_t node) {
    return cb_layout_box_for_node(layout, node);
}



/* ------------------------------------------------------------------ */

static void test_block_basic(void) {
    Fixture f;
    CbLayout layout;
    uint32_t html = 0, body = 0, a, b;
    const CbBox *ba, *bb;
    fx_init(&f);
    page(&f, &html, &body);
    a = el(&f, "div", body);
    sty(&f, a, "display", "block");
    sty(&f, a, "width", "100px");
    sty(&f, a, "height", "50px");
    sty(&f, a, "margin-top", "10px");
    sty(&f, a, "margin-left", "20px");
    sty(&f, a, "margin-right", "0px");
    sty(&f, a, "margin-bottom", "0px");
    pad_all(&f, a, "5px");
    box_all(&f, a, "2px");
    b = el(&f, "div", body);
    sty(&f, b, "display", "block");
    sty(&f, b, "width", "100px");
    sty(&f, b, "height", "10px");
    sty(&f, b, "margin-left", "auto");
    sty(&f, b, "margin-right", "auto");
    sty(&f, b, "margin-top", "0px");
    sty(&f, b, "margin-bottom", "0px");

    cb_layout_init(&layout);
    check_i("block_basic.compute", run_layout(&layout, &f, 400, 300), 0);
    ba = bx(&layout, a);
    bb = bx(&layout, b);
    check_i("block_basic.a_found", ba != NULL, 1);
    if (ba) {
        check_i("block_basic.a_type", (int)ba->type, CB_BOX_BLOCK);
        check_f("block_basic.a_x", ba->rect.x, 20);
        check_f("block_basic.a_y", ba->rect.y, 10);
        check_f("block_basic.a_w", ba->rect.w, 114);
        check_f("block_basic.a_h", ba->rect.h, 64);
        check_f("block_basic.a_cx", ba->content.x, 27);
        check_f("block_basic.a_cy", ba->content.y, 17);
        check_f("block_basic.a_cw", ba->content.w, 100);
        check_f("block_basic.a_ch", ba->content.h, 50);
    }
    if (bb) {
        check_f("block_basic.b_x", bb->rect.x, 150);
        check_f("block_basic.b_y", bb->rect.y, 74);
        check_f("block_basic.b_w", bb->rect.w, 100);
        check_f("block_basic.b_h", bb->rect.h, 10);
    }
    check_f("block_basic.full_height", cb_layout_full_height(&layout), 300);
    check_f("block_basic.page_w", layout.page_width, 400);
    cb_layout_drop(&layout);
    fx_done(&f);
}

static void test_margin_collapse(void) {
    Fixture f;
    CbLayout layout;
    uint32_t html = 0, body = 0, p1, p2, wrap, p4;
    const CbBox *b1, *b2, *bw, *b4;
    fx_init(&f);
    page(&f, &html, &body);
    p1 = el(&f, "p", body);
    sty(&f, p1, "display", "block"); sty(&f, p1, "height", "20px");
    sty(&f, p1, "margin-top", "10px"); sty(&f, p1, "margin-bottom", "30px");
    p2 = el(&f, "p", body);
    sty(&f, p2, "display", "block"); sty(&f, p2, "height", "20px");
    sty(&f, p2, "margin-top", "20px"); sty(&f, p2, "margin-bottom", "0px");
    wrap = el(&f, "div", body);
    sty(&f, wrap, "display", "block");
    sty(&f, wrap, "margin-top", "25px"); sty(&f, wrap, "margin-bottom", "0px");
    p4 = el(&f, "p", wrap);
    sty(&f, p4, "display", "block"); sty(&f, p4, "height", "10px");
    sty(&f, p4, "margin-top", "40px"); sty(&f, p4, "margin-bottom", "0px");
    cb_layout_init(&layout);
    run_layout(&layout, &f, 400, 300);
    b1 = bx(&layout, p1);
    b2 = bx(&layout, p2);
    bw = bx(&layout, wrap);
    b4 = bx(&layout, p4);
    if (b1) check_f("collapse.p1_y", b1->rect.y, 10);
    if (b2) check_f("collapse.p2_y", b2->rect.y, 60);
    if (bw) check_f("collapse.wrap_y", bw->rect.y, 120);
    if (bw) check_f("collapse.wrap_h", bw->rect.h, 10);
    if (b4) check_f("collapse.p4_y", b4->rect.y, 120);
    cb_layout_drop(&layout);
    fx_done(&f);
}

static void test_inline_text(void) {
    Fixture f;
    CbLayout layout;
    uint32_t html = 0, body = 0, d, t, d2, t2;
    const CbBox *bd, *bd2, *bt;
    const CbTextRun *r;
    fx_init(&f);
    page(&f, &html, &body);
    d = el(&f, "div", body);
    sty(&f, d, "display", "block"); sty(&f, d, "width", "400px");
    t = tx(&f, d, "hello world");
    d2 = el(&f, "div", body);
    sty(&f, d2, "display", "block"); sty(&f, d2, "width", "200px"); sty(&f, d2, "text-align", "center");
    t2 = tx(&f, d2, "hello");
    cb_layout_init(&layout);
    run_layout(&layout, &f, 400, 300);
    bd = bx(&layout, d);
    bt = bx(&layout, t);
    bd2 = bx(&layout, d2);
    if (bd) check_f("inline_text.div_h", bd->rect.h, 19.2f);
    if (bt) {
        check_f("inline_text.text_x", bt->rect.x, 0);
        check_f("inline_text.text_y", bt->rect.y, 1.6f);
        check_f("inline_text.text_w", bt->rect.w, 88);
        check_f("inline_text.text_h", bt->rect.h, 16);
        check_i("inline_text.run_count", (int)bt->text_run_count, 1);
    }
    r = cb_layout_run(&layout, bt ? bt->text_run_offset : 0);
    if (r) {
        check_f("inline_text.run_x", r->x, 0);
        check_f("inline_text.run_y", r->y, 14.4f);
        check_f("inline_text.run_w", r->width, 88);
        check_f("inline_text.run_h", r->height, 16);
        check_f("inline_text.run_baseline", r->baseline, 12.8f);
        check_f("inline_text.run_size", r->size_px, 16);
        check_i("inline_text.run_node", (int)r->node, (int)t);
    }
    if (bd2) check_f("inline_text.center_div_y", bd2->rect.y, 19.2f);
    if (bd2 && bt) {
        const CbBox *bt2 = bx(&layout, t2);
        if (bt2) check_f("inline_text.center_text_x", bt2->rect.x, 80);
    }
    if (bd2) {
        const CbTextRun *r2 = cb_layout_run(&layout, bd2 ? 1 : 0);
        /* second div has no text box node lookup conflict; find run for t2 via box */
        const CbBox *bt2 = bx(&layout, t2);
        if (bt2) r2 = cb_layout_run(&layout, bt2->text_run_offset);
        if (r2) check_f("inline_text.center_run_x", r2->x, 80);
    }
    cb_layout_drop(&layout);
    fx_done(&f);
}

static void test_inline_wrap(void) {
    Fixture f;
    CbLayout layout;
    uint32_t html = 0, body = 0, d, t;
    const CbBox *bd, *bt;
    const CbTextRun *r0, *r1;
    fx_init(&f);
    page(&f, &html, &body);
    d = el(&f, "div", body);
    sty(&f, d, "display", "block"); sty(&f, d, "width", "100px");
    t = tx(&f, d, "hello world foo");
    cb_layout_init(&layout);
    run_layout(&layout, &f, 400, 300);
    bd = bx(&layout, d);
    bt = bx(&layout, t);
    check_i("wrap.found", bt != NULL, 1);
    if (bd) check_f("wrap.div_h", bd->rect.h, 38.4f);
    if (bt) {
        check_i("wrap.run_count", (int)bt->text_run_count, 2);
        check_i("wrap.flag_wrapped", (bt->flags & CB_BOX_F_TEXT_WRAPPED) != 0, 1);
        check_f("wrap.box_h", bt->rect.h, 35.2f);
        r0 = cb_layout_run(&layout, bt->text_run_offset);
        r1 = cb_layout_run(&layout, bt->text_run_offset + 1);
        if (r0) {
            check_f("wrap.r0_x", r0->x, 0);
            check_f("wrap.r0_y", r0->y, 14.4f);
            check_f("wrap.r0_w", r0->width, 88);
        }
        if (r1) {
            check_f("wrap.r1_x", r1->x, 0);
            check_f("wrap.r1_y", r1->y, 33.6f);
            check_f("wrap.r1_w", r1->width, 24);
        }
    }
    cb_layout_drop(&layout);
    fx_done(&f);
}

static void test_white_space(void) {
    Fixture f;
    CbLayout layout;
    uint32_t html = 0, body = 0, pre, tpre, norm, tnorm;
    const CbBox *bt;
    const CbTextRun *r;
    uint32_t base;
    fx_init(&f);
    page(&f, &html, &body);
    pre = el(&f, "div", body);
    sty(&f, pre, "display", "block"); sty(&f, pre, "width", "200px");
    sty(&f, pre, "white-space", "pre");
    tpre = tx(&f, pre, "a  b\nc");
    norm = el(&f, "div", body);
    sty(&f, norm, "display", "block"); sty(&f, norm, "width", "200px");
    tnorm = tx(&f, norm, "a  \n b");
    cb_layout_init(&layout);
    run_layout(&layout, &f, 400, 300);
    bt = bx(&layout, tpre);
    check_i("ws.pre_found", bt != NULL, 1);
    if (bt) {
        check_i("ws.pre_runs", (int)bt->text_run_count, 2);
        r = cb_layout_run(&layout, bt->text_run_offset);
        if (r) {
            check_f("ws.pre_r0_x", r->x, 0);
            check_f("ws.pre_r0_y", r->y, 14.4f);
            check_f("ws.pre_r0_w", r->width, 32);
        }
        r = cb_layout_run(&layout, bt->text_run_offset + 1);
        if (r) {
            check_f("ws.pre_r1_x", r->x, 0);
            check_f("ws.pre_r1_y", r->y, 33.6f);
            check_f("ws.pre_r1_w", r->width, 8);
        }
    }
    bt = bx(&layout, tnorm);
    if (bt) {
        check_i("ws.norm_runs", (int)bt->text_run_count, 1);
        base = bt->text_run_offset;
        r = cb_layout_run(&layout, base);
        if (r) check_f("ws.norm_w", r->width, 24);
    }
    cb_layout_drop(&layout);
    fx_done(&f);
}

static void test_inline_block(void) {
    Fixture f;
    CbLayout layout;
    uint32_t html = 0, body = 0, row, s1, s2, shrink;
    const CbBox *brow, *b1, *b2, *bs;
    fx_init(&f);
    page(&f, &html, &body);
    row = el(&f, "div", body);
    sty(&f, row, "display", "block"); sty(&f, row, "width", "300px");
    s1 = el(&f, "span", row);
    sty(&f, s1, "display", "inline-block"); sty(&f, s1, "width", "50px"); sty(&f, s1, "height", "20px");
    s2 = el(&f, "span", row);
    sty(&f, s2, "display", "inline-block"); sty(&f, s2, "width", "60px"); sty(&f, s2, "height", "30px");
    shrink = el(&f, "div", body);
    sty(&f, shrink, "display", "inline-block");
    tx(&f, shrink, "hi");
    cb_layout_init(&layout);
    run_layout(&layout, &f, 400, 300);
    brow = bx(&layout, row);
    b1 = bx(&layout, s1);
    b2 = bx(&layout, s2);
    bs = bx(&layout, shrink);
    if (brow) check_f("iblock.row_h", brow->rect.h, 30);
    if (b1) {
        check_f("iblock.s1_x", b1->rect.x, 0);
        check_f("iblock.s1_y", b1->rect.y, 10);
        check_f("iblock.s1_w", b1->rect.w, 50);
        check_f("iblock.s1_h", b1->rect.h, 20);
    }
    if (b2) {
        check_f("iblock.s2_x", b2->rect.x, 50);
        check_f("iblock.s2_y", b2->rect.y, 0);
        check_f("iblock.s2_w", b2->rect.w, 60);
        check_f("iblock.s2_h", b2->rect.h, 30);
    }
    if (bs) {
        check_f("iblock.shrink_w", bs->rect.w, 16);
        check_f("iblock.shrink_h", bs->rect.h, 19.2f);
    }
    cb_layout_drop(&layout);
    fx_done(&f);
}

static void test_flex_row(void) {
    Fixture f;
    CbLayout layout;
    uint32_t html = 0, body = 0, cont, a, b, cont2, c, d, cont3, e, g;
    const CbBox *ba, *bb, *bc, *bd2, *be, *bg, *bcont;
    fx_init(&f);
    page(&f, &html, &body);
    cont = el(&f, "div", body);
    sty(&f, cont, "display", "flex"); sty(&f, cont, "width", "300px");
    sty(&f, cont, "height", "60px"); sty(&f, cont, "gap", "10px");
    a = el(&f, "div", cont);
    sty(&f, a, "width", "50px"); sty(&f, a, "flex-grow", "1");
    b = el(&f, "div", cont);
    sty(&f, b, "width", "50px"); sty(&f, b, "flex-grow", "1");

    cont2 = el(&f, "div", body);
    sty(&f, cont2, "display", "flex"); sty(&f, cont2, "width", "300px");
    sty(&f, cont2, "height", "20px"); sty(&f, cont2, "justify-content", "center");
    sty(&f, cont2, "align-items", "flex-start");
    c = el(&f, "div", cont2); sty(&f, c, "width", "50px"); sty(&f, c, "height", "20px");
    d = el(&f, "div", cont2); sty(&f, d, "width", "50px"); sty(&f, d, "height", "20px");

    cont3 = el(&f, "div", body);
    sty(&f, cont3, "display", "flex"); sty(&f, cont3, "width", "100px");
    sty(&f, cont3, "height", "20px"); sty(&f, cont3, "align-items", "flex-start");
    e = el(&f, "div", cont3); sty(&f, e, "width", "100px"); sty(&f, e, "height", "20px");
    g = el(&f, "div", cont3); sty(&f, g, "width", "100px"); sty(&f, g, "height", "20px");

    cb_layout_init(&layout);
    run_layout(&layout, &f, 400, 300);
    bcont = bx(&layout, cont);
    ba = bx(&layout, a);
    bb = bx(&layout, b);
    if (bcont) check_f("flex_row.cont_h", bcont->rect.h, 60);
    if (ba) {
        check_f("flex_row.a_x", ba->rect.x, 0);
        check_f("flex_row.a_y", ba->rect.y, 0);
        check_f("flex_row.a_w", ba->rect.w, 145);
        check_f("flex_row.a_h", ba->rect.h, 60);
    }
    if (bb) {
        check_f("flex_row.b_x", bb->rect.x, 155);
        check_f("flex_row.b_w", bb->rect.w, 145);
    }
    bc = bx(&layout, c);
    bd2 = bx(&layout, d);
    if (bc) check_f("flex_row.center_c_x", bc->rect.x, 100);
    if (bd2) check_f("flex_row.center_d_x", bd2->rect.x, 150);
    be = bx(&layout, e);
    bg = bx(&layout, g);
    if (be) check_f("flex_row.shrink_e_w", be->rect.w, 50);
    if (bg) {
        check_f("flex_row.shrink_g_x", bg->rect.x, 50);
        check_f("flex_row.shrink_g_w", bg->rect.w, 50);
    }
    cb_layout_drop(&layout);
    fx_done(&f);
}

static void test_flex_column(void) {
    Fixture f;
    CbLayout layout;
    uint32_t html = 0, body = 0, cont, a, b, cont2, c, d;
    const CbBox *ba, *bb, *bc, *bd;
    fx_init(&f);
    page(&f, &html, &body);
    cont = el(&f, "div", body);
    sty(&f, cont, "display", "flex"); sty(&f, cont, "flex-direction", "column");
    sty(&f, cont, "width", "200px"); sty(&f, cont, "height", "200px");
    a = el(&f, "div", cont); sty(&f, a, "height", "40px");
    b = el(&f, "div", cont); sty(&f, b, "height", "60px"); sty(&f, b, "flex-grow", "1");

    cont2 = el(&f, "div", body);
    sty(&f, cont2, "display", "flex"); sty(&f, cont2, "flex-direction", "column");
    sty(&f, cont2, "width", "50px"); sty(&f, cont2, "height", "100px");
    sty(&f, cont2, "justify-content", "flex-end");
    c = el(&f, "div", cont2); sty(&f, c, "height", "20px");
    d = el(&f, "div", cont2); sty(&f, d, "height", "20px");

    cb_layout_init(&layout);
    run_layout(&layout, &f, 400, 300);
    ba = bx(&layout, a);
    bb = bx(&layout, b);
    if (ba) {
        check_f("flex_col.a_y", ba->rect.y, 0);
        check_f("flex_col.a_h", ba->rect.h, 40);
        check_f("flex_col.a_w", ba->rect.w, 200);
    }
    if (bb) {
        check_f("flex_col.b_y", bb->rect.y, 40);
        check_f("flex_col.b_h", bb->rect.h, 160);
        check_f("flex_col.b_w", bb->rect.w, 200);
    }
    bc = bx(&layout, c);
    bd = bx(&layout, d);
    if (bc) check_f("flex_col.end_c_y", bc->rect.y, 260);
    if (bd) check_f("flex_col.end_d_y", bd->rect.y, 280);
    cb_layout_drop(&layout);
    fx_done(&f);
}

static void test_position_relative(void) {
    Fixture f;
    CbLayout layout;
    uint32_t html = 0, body = 0, a, b;
    const CbBox *ba, *bb;
    fx_init(&f);
    page(&f, &html, &body);
    a = el(&f, "div", body);
    sty(&f, a, "display", "block"); sty(&f, a, "position", "relative");
    sty(&f, a, "left", "10px"); sty(&f, a, "top", "5px");
    sty(&f, a, "width", "50px"); sty(&f, a, "height", "20px");
    b = el(&f, "div", body);
    sty(&f, b, "display", "block"); sty(&f, b, "width", "50px"); sty(&f, b, "height", "20px");
    cb_layout_init(&layout);
    run_layout(&layout, &f, 400, 300);
    ba = bx(&layout, a);
    bb = bx(&layout, b);
    if (ba) {
        check_f("rel.a_x", ba->rect.x, 10);
        check_f("rel.a_y", ba->rect.y, 5);
    }
    if (bb) {
        check_f("rel.b_x", bb->rect.x, 0);
        check_f("rel.b_y", bb->rect.y, 20);
    }
    cb_layout_drop(&layout);
    fx_done(&f);
}

static void test_position_absolute_fixed(void) {
    Fixture f;
    CbLayout layout;
    uint32_t html = 0, body = 0, par, ch, ch2, ch3, fixedp, fchild;
    const CbBox *bch, *bch2, *bch3, *bf;
    fx_init(&f);
    page(&f, &html, &body);
    par = el(&f, "div", body);
    sty(&f, par, "display", "block"); sty(&f, par, "position", "relative");
    sty(&f, par, "margin-left", "50px"); sty(&f, par, "margin-top", "30px");
    sty(&f, par, "width", "200px"); sty(&f, par, "height", "100px");
    ch = el(&f, "div", par);
    sty(&f, ch, "position", "absolute"); sty(&f, ch, "top", "10px");
    sty(&f, ch, "right", "20px"); sty(&f, ch, "width", "50px"); sty(&f, ch, "height", "40px");
    ch2 = el(&f, "div", par);
    sty(&f, ch2, "position", "absolute"); sty(&f, ch2, "left", "10px");
    sty(&f, ch2, "right", "10px"); sty(&f, ch2, "height", "20px");
    ch3 = el(&f, "div", par);
    sty(&f, ch3, "position", "absolute"); sty(&f, ch3, "width", "40px"); sty(&f, ch3, "height", "20px");
    fixedp = el(&f, "div", body);
    sty(&f, fixedp, "display", "block"); sty(&f, fixedp, "width", "100px"); sty(&f, fixedp, "height", "1000px");
    fchild = el(&f, "div", fixedp);
    sty(&f, fchild, "position", "fixed"); sty(&f, fchild, "left", "5px"); sty(&f, fchild, "top", "7px");
    sty(&f, fchild, "width", "30px"); sty(&f, fchild, "height", "10px");
    cb_layout_init(&layout);
    run_layout(&layout, &f, 400, 300);
    bch = bx(&layout, ch);
    bch2 = bx(&layout, ch2);
    bch3 = bx(&layout, ch3);
    bf = bx(&layout, fchild);
    if (bch) {
        check_f("abs.ch_x", bch->rect.x, 180);
        check_f("abs.ch_y", bch->rect.y, 40);
        check_f("abs.ch_w", bch->rect.w, 50);
        check_f("abs.ch_h", bch->rect.h, 40);
    }
    if (bch2) {
        check_f("abs.ch2_x", bch2->rect.x, 60);
        check_f("abs.ch2_w", bch2->rect.w, 180);
        check_f("abs.ch2_h", bch2->rect.h, 20);
    }
    if (bch3) {
        check_f("abs.ch3_x", bch3->rect.x, 50);
        check_f("abs.ch3_y", bch3->rect.y, 30);
        check_f("abs.ch3_w", bch3->rect.w, 40);
    }
    if (bf) {
        check_f("fixed.x", bf->rect.x, 5);
        check_f("fixed.y", bf->rect.y, 7);
        check_f("fixed.w", bf->rect.w, 30);
        check_f("fixed.h", bf->rect.h, 10);
    }
    check_f("fixed.full_height", cb_layout_full_height(&layout), 1130);
    cb_layout_drop(&layout);
    fx_done(&f);
}

static int fake_load_image(void *ctx, const char *url, const CbImage *out_image, uint32_t *w,
                           uint32_t *h) {
    (void)ctx;
    (void)out_image;
    if (url && strcmp(url, "a.png") == 0) {
        *w = 200;
        *h = 100;
        return 0;
    }
    return -1;
}

static void test_image_replaced(void) {
    Fixture f;
    CbLayout layout;
    uint32_t html = 0, body = 0, d1, img1, d2, img2, d3, img3;
    const CbBox *b1, *b2, *b3, *bd;
    CbViewport vp;
    fx_init(&f);
    page(&f, &html, &body);
    d1 = el(&f, "div", body);
    sty(&f, d1, "display", "block"); sty(&f, d1, "width", "400px");
    img1 = el(&f, "img", d1);
    cb_dom_set_attr(&f.dom, img1, "src", "a.png");
    sty(&f, img1, "width", "100px");
    d2 = el(&f, "div", body);
    sty(&f, d2, "display", "block"); sty(&f, d2, "width", "400px");
    img2 = el(&f, "img", d2);
    cb_dom_set_attr(&f.dom, img2, "src", "bad.png");
    cb_dom_set_attr(&f.dom, img2, "width", "80");
    cb_dom_set_attr(&f.dom, img2, "height", "40");
    d3 = el(&f, "div", body);
    sty(&f, d3, "display", "block"); sty(&f, d3, "width", "400px");
    img3 = el(&f, "img", d3);
    cb_dom_set_attr(&f.dom, img3, "src", "bad.png");
    cb_layout_init(&layout);
    cb_viewport_init(&vp, 400, 300, 1.0f);
    cb_layout_compute(&layout, &f.dom, &f.styles, &vp, NULL, fake_load_image, NULL);
    b1 = bx(&layout, img1);
    b2 = bx(&layout, img2);
    b3 = bx(&layout, img3);
    bd = bx(&layout, d1);
    if (b1) {
        check_i("img1.type", (int)b1->type, CB_BOX_IMAGE);
        check_f("img1.w", b1->rect.w, 100);
        check_f("img1.h", b1->rect.h, 50);
        check_f("img1.x", b1->rect.x, 0);
        check_f("img1.y", b1->rect.y, 0);
    }
    if (bd) check_f("img1.container_h", bd->rect.h, 50);
    if (b2) {
        check_f("img2.w", b2->rect.w, 80);
        check_f("img2.h", b2->rect.h, 40);
    }
    if (b3) {
        check_f("img3.w", b3->rect.w, 300);
        check_f("img3.h", b3->rect.h, 150);
    }
    cb_layout_drop(&layout);
    fx_done(&f);
}

static void test_overflow_full_height(void) {
    Fixture f;
    CbLayout layout;
    uint32_t html = 0, body = 0, tall, clip, deep;
    const CbBox *btall, *bclip;
    fx_init(&f);
    page(&f, &html, &body);
    tall = el(&f, "div", body);
    sty(&f, tall, "display", "block"); sty(&f, tall, "height", "500px"); sty(&f, tall, "width", "50px");
    clip = el(&f, "div", body);
    sty(&f, clip, "display", "block"); sty(&f, clip, "height", "50px"); sty(&f, clip, "width", "80px");
    sty(&f, clip, "overflow", "hidden");
    deep = el(&f, "div", clip);
    sty(&f, deep, "display", "block"); sty(&f, deep, "height", "200px");
    cb_layout_init(&layout);
    run_layout(&layout, &f, 400, 300);
    btall = bx(&layout, tall);
    bclip = bx(&layout, clip);
    if (btall) check_f("overflow.tall_h", btall->rect.h, 500);
    if (bclip) {
        check_f("overflow.clip_h", bclip->rect.h, 50);
        check_f("overflow.clip_scroll", bclip->scroll_height, 200);
    }
    check_f("overflow.full_height", cb_layout_full_height(&layout), 550);
    cb_layout_drop(&layout);
    fx_done(&f);
}

static void test_hit_test_and_display_none(void) {
    Fixture f;
    CbLayout layout;
    uint32_t html = 0, body = 0, outer, inner, none, hidden_child, sib;
    const CbBox *bo, *bi, *bs;
    fx_init(&f);
    page(&f, &html, &body);
    outer = el(&f, "div", body);
    sty(&f, outer, "display", "block"); sty(&f, outer, "width", "200px"); sty(&f, outer, "height", "100px");
    sty(&f, outer, "padding-left", "1px"); sty(&f, outer, "padding-top", "1px");
    inner = el(&f, "div", outer);
    sty(&f, inner, "display", "block"); sty(&f, inner, "width", "50px"); sty(&f, inner, "height", "50px");
    sty(&f, inner, "margin-left", "20px"); sty(&f, inner, "margin-top", "20px");
    none = el(&f, "div", body);
    sty(&f, none, "display", "none"); sty(&f, none, "width", "10px"); sty(&f, none, "height", "10px");
    hidden_child = el(&f, "div", none);
    sty(&f, hidden_child, "display", "block");
    sib = el(&f, "div", body);
    sty(&f, sib, "display", "block"); sty(&f, sib, "width", "10px"); sty(&f, sib, "height", "10px");
    cb_layout_init(&layout);
    run_layout(&layout, &f, 400, 300);
    bo = bx(&layout, outer);
    bi = bx(&layout, inner);
    bs = bx(&layout, sib);
    check_i("none.node_box", (int)cb_layout_box_index_for_node(&layout, none), CB_INDEX_NONE);
    check_i("none.child_box", (int)cb_layout_box_index_for_node(&layout, hidden_child), CB_INDEX_NONE);
    if (bs) check_f("none.sib_y", bs->rect.y, 101);
    if (bo && bi) {
        uint32_t inner_idx = cb_layout_box_index_for_node(&layout, inner);
        uint32_t outer_idx = cb_layout_box_index_for_node(&layout, outer);
        check_i("hit.inner", (int)cb_layout_hit_test(&layout, 30, 30), (int)inner_idx);
        check_i("hit.outer", (int)cb_layout_hit_test(&layout, 10, 10), (int)outer_idx);
        check_i("hit.outer2", (int)cb_layout_hit_test(&layout, 30, 80), (int)outer_idx);
    }
    cb_layout_drop(&layout);
    fx_done(&f);
}

static void test_list_item_and_viewport(void) {
    Fixture f;
    CbLayout layout;
    uint32_t html = 0, body = 0, li;
    const CbBox *bli;
    CbViewport vp;
    fx_init(&f);
    page(&f, &html, &body);
    li = el(&f, "li", body);
    sty(&f, li, "display", "list-item"); sty(&f, li, "width", "100px"); sty(&f, li, "height", "20px");
    cb_layout_init(&layout);
    run_layout(&layout, &f, 400, 300);
    bli = bx(&layout, li);
    if (bli) {
        check_i("list.type", (int)bli->type, CB_BOX_BLOCK);
        check_f("list.w", bli->rect.w, 100);
        check_f("list.h", bli->rect.h, 20);
    }
    cb_layout_drop(&layout);
    fx_done(&f);

    cb_viewport_init(&vp, 800, 600, 2.0f);
    check_f("vp.w", vp.width, 800);
    check_f("vp.h", vp.height, 600);
    check_f("vp.dpr", vp.dpr, 2);
    cb_viewport_init(&vp, -5, -1, 0);
    check_f("vp.neg_w", vp.width, 0);
    check_f("vp.neg_h", vp.height, 0);
    check_f("vp.dpr_default", vp.dpr, 1);
}


static void test_percent_box_sizing(void) {
    Fixture f;
    CbLayout layout;
    uint32_t html = 0, body = 0, d, pct, bb, auto_m;
    const CbBox *bp, *bbb, *bam;
    fx_init(&f);
    page(&f, &html, &body);
    d = el(&f, "div", body);
    sty(&f, d, "display", "block"); sty(&f, d, "width", "400px");
    pct = el(&f, "div", d);
    sty(&f, pct, "display", "block"); sty(&f, pct, "width", "50%"); sty(&f, pct, "height", "10px");
    bb = el(&f, "div", d);
    sty(&f, bb, "display", "block"); sty(&f, bb, "box-sizing", "border-box");
    sty(&f, bb, "width", "100px"); sty(&f, bb, "height", "20px");
    pad_all(&f, bb, "10px"); box_all(&f, bb, "2px");
    sty(&f, bb, "margin-left", "10px");
    auto_m = el(&f, "div", d);
    sty(&f, auto_m, "display", "block"); sty(&f, auto_m, "width", "100px");
    sty(&f, auto_m, "height", "10px"); sty(&f, auto_m, "margin-left", "auto");
    cb_layout_init(&layout);
    run_layout(&layout, &f, 400, 300);
    bp = bx(&layout, pct);
    bbb = bx(&layout, bb);
    bam = bx(&layout, auto_m);
    if (bp) check_f("pct.w", bp->rect.w, 200);
    if (bbb) {
        check_f("bb.w", bbb->rect.w, 100);
        check_f("bb.cw", bbb->content.w, 76);
        check_f("bb.ch", bbb->content.h, 0);
        check_f("bb.h", bbb->rect.h, 24);
        check_f("bb.x", bbb->rect.x, 10);
    }
    if (bam) check_f("auto_margin.x", bam->rect.x, 300);
    cb_layout_drop(&layout);
    fx_done(&f);
}

static void test_text_align_right_and_inline_span(void) {
    Fixture f;
    CbLayout layout;
    uint32_t html = 0, body = 0, d, t, row, sa, ta, tb;
    const CbBox *bt, *bta, *btb;
    const CbTextRun *r;
    fx_init(&f);
    page(&f, &html, &body);
    d = el(&f, "div", body);
    sty(&f, d, "display", "block"); sty(&f, d, "width", "200px"); sty(&f, d, "text-align", "right");
    t = tx(&f, d, "hello");
    row = el(&f, "div", body);
    sty(&f, row, "display", "block"); sty(&f, row, "width", "200px");
    sa = el(&f, "span", row);
    sty(&f, sa, "display", "inline");
    ta = tx(&f, sa, "ab");
    tb = tx(&f, row, "c");
    cb_layout_init(&layout);
    run_layout(&layout, &f, 400, 300);
    bt = bx(&layout, t);
    if (bt) {
        r = cb_layout_run(&layout, bt->text_run_offset);
        if (r) check_f("right.run_x", r->x, 160);
    }
    bta = bx(&layout, ta);
    btb = bx(&layout, tb);
    if (bta) check_f("span.text_x", bta->rect.x, 0);
    if (btb) check_f("span.after_x", btb->rect.x, 16);
    cb_layout_drop(&layout);
    fx_done(&f);
}

int main(void) {
    test_block_basic();
    test_margin_collapse();
    test_inline_text();
    test_inline_wrap();
    test_white_space();
    test_inline_block();
    test_flex_row();
    test_flex_column();
    test_position_relative();
    test_position_absolute_fixed();
    test_image_replaced();
    test_overflow_full_height();
    test_hit_test_and_display_none();
    test_list_item_and_viewport();
    test_percent_box_sizing();
    test_text_align_right_and_inline_span();
    printf("tests done: %d failures\n", g_fail);
    return g_fail == 0 ? 0 : 1;
}
"""


def _find_cplus() -> Path:
    candidates = []
    env = os.environ.get("CPLUS")
    if env:
        candidates.append(Path(env))
    candidates.append(Path.home() / ".capy" / "work" / "cplus-sdk-0.4.0" / "bin" / "c+")
    candidates.append(Path.home() / ".capy" / "work" / "cplus-sdk" / "bin" / "c+")
    found = shutil.which("c+")
    if found:
        candidates.append(Path(found))
    for cand in candidates:
        if cand.is_file() and os.access(cand, os.X_OK):
            return cand
    pytest.fail("C+ compiler not found (set CPLUS or install c+ 0.4.0-alpha)")


def _find_linker() -> str:
    for name in ("clang", "cc"):
        found = shutil.which(name)
        if found:
            return found
    return pytest.fail("no C compiler available to link the layout harness")


@pytest.fixture(scope="session")
def harness() -> Path:
    for name in LAYOUT_FILES:
        path = LAYOUT / name
        assert path.is_file(), f"missing layout source: {path}"
    cplus = _find_cplus()
    sdk_lib = cplus.resolve().parent.parent / "lib"
    runtime = sdk_lib / "libcplus_runtime.a"
    safecrt = sdk_lib / "libcplus_safecrt.a"
    assert runtime.is_file(), f"missing C+ runtime archive: {runtime}"

    build = Path(tempfile.mkdtemp(prefix="cb-layout-test-"))
    try:
        inc_placeholder = "{INC}"
        (build / "stub_api.hp").write_text(STUB_API_HP.replace(inc_placeholder, str(INC)))
        (build / "stub.cp").write_text(STUB_CP)
        (build / "driver.cp").write_text(DRIVER_CP.replace(inc_placeholder, str(INC)))
        obj = build / "obj"
        obj.mkdir()

        sources = [LAYOUT / name for name in LAYOUT_FILES]
        sources += [BASE, build / "stub.cp", build / "driver.cp"]
        flags = ["--default", "--no-werror", "--sanitize=none",
                 "-I", str(INC), "-I", str(SRC), "-I", str(build)]

        def compile_one(src: Path) -> tuple[str, subprocess.CompletedProcess]:
            out = obj / (src.stem + ".o")
            proc = subprocess.run(
                [str(cplus), "-c", str(src), *flags, "-o", str(out)],
                capture_output=True, text=True, timeout=180,
            )
            return src.name, proc

        with ThreadPoolExecutor(max_workers=4) as pool:
            results = list(pool.map(compile_one, sources))
        for name, proc in results:
            assert proc.returncode == 0, f"{name} failed to compile:\n{proc.stdout}\n{proc.stderr}"

        binary = build / "layout_harness"
        objects = [str(obj / (src.stem + ".o")) for src in sources]
        link_cmd = [_find_linker(), *objects, str(runtime)]
        if safecrt.is_file():
            link_cmd.append(str(safecrt))
        link_cmd += ["-lm", "-o", str(binary)]
        link = subprocess.run(link_cmd, capture_output=True, text=True, timeout=120)
        assert link.returncode == 0, f"link failed:\n{link.stdout}\n{link.stderr}"
        assert binary.is_file()
        yield binary
    finally:
        shutil.rmtree(build, ignore_errors=True)


def test_layout_harness_passes(harness: Path) -> None:
    proc = subprocess.run([str(harness)], capture_output=True, text=True, timeout=60)
    assert proc.returncode == 0, proc.stdout + proc.stderr
    lines = proc.stdout.splitlines()
    ok = [line for line in lines if line.startswith("ok ")]
    failures = [line for line in lines if line.startswith("FAIL ")]
    assert not failures, "\n".join(failures)
    assert len(ok) >= 148, f"expected at least 148 coordinate checks, got {len(ok)}"
    assert "tests done: 0 failures" in proc.stdout
    for section in (
        "block_basic.",
        "collapse.",
        "inline_text.",
        "wrap.",
        "ws.",
        "iblock.",
        "flex_row.",
        "flex_col.",
        "rel.",
        "abs.",
        "fixed.",
        "img1.",
        "img2.",
        "img3.",
        "overflow.",
        "hit.",
        "none.",
        "list.",
        "vp.",
        "pct.",
        "bb.",
        "right.",
        "span.",
    ):
        assert any(name.startswith("ok " + section) for name in ok), f"missing {section} assertions"


def test_frozen_layout_header_untouched() -> None:
    header = INC / "cb_layout.hp"
    text = header.read_text()
    for symbol in (
        "cb_layout_compute",
        "cb_layout_init",
        "cb_layout_drop",
        "cb_layout_hit_test",
        "cb_layout_full_height",
        "CbTextRun",
        "CbBox",
    ):
        assert symbol in text
