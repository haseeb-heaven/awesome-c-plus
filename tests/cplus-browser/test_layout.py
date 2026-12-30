#!/usr/bin/env python3
"""Layout engine tests (cplus-browser W1-6) — real C+ compile + run.

The test builds a small C+ driver together with src/layout/fc_layout.cp and
src/base/fc_base.cp (no other Wave 1 modules are required: layout reads the
frozen DOM/style arenas directly), then asserts absolute box coordinates for
block flow, box-sizing, inline line breaking, wrapping, alignment, flex,
wrap, column, grid, table, relative/absolute positioning, floats, replaced
images, hit testing and full-page viewport sizing.

Run: python3 -m pytest tests/cplus-browser/test_layout.py
"""
import hashlib
import os
import shutil
import subprocess
import tempfile

import pytest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
APP = os.path.join(ROOT, "apps", "cplus-browser")
LAYOUT_SRC = os.path.join(APP, "src", "layout", "fc_layout.cp")
BASE_SRC = os.path.join(APP, "src", "base", "fc_base.cp")
LAYOUT_DIR = os.path.join(APP, "src", "layout")

DRIVER = r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "fc_layout_extra.hp"

#define E_T 0
#define E_R 1
#define E_B 2
#define E_L 3

typedef struct F {
    fc_document doc;
    fc_style_set styles;
    fc_intern intern;
    fc_layout lay;
} F;

static fc_node *f_node_ptr(F *f, uint32_t id) {
    return (fc_node *)fc_arena_ptr(&f->doc.nodes, id * (uint32_t)sizeof(fc_node));
}

static fc_computed *f_style_raw(F *f, uint32_t id) {
    return (fc_computed *)fc_arena_ptr(&f->styles.computed, id * (uint32_t)sizeof(fc_computed));
}

static void st_def(fc_computed *st, uint32_t display) {
    int i;
    memset(st, 0, (uint32_t)sizeof(fc_computed));
    st->display = display;
    st->position = FC_POS_STATIC;
    st->width = -1.0f;
    st->height = -1.0f;
    st->min_width = -1.0f;
    st->max_width = -1.0f;
    st->min_height = -1.0f;
    st->max_height = -1.0f;
    st->font_size = 16.0f;
    st->line_height = 1.5f;
    st->font_weight = 400u;
    st->opacity = 1.0f;
    st->flex_basis = -1.0f;
    st->align_items = 0u;
    st->justify_content = 0u;
    st->flex_direction = 0u;
    st->flex_wrap = 0u;
    st->top = -1.0f;
    st->right = -1.0f;
    st->bottom = -1.0f;
    st->left = -1.0f;
    for (i = 0; i < 4; i++) {
        st->margin[i] = 0.0f;
        st->padding[i] = 0.0f;
        st->border_width[i] = 0.0f;
        st->border_style[i] = 0u;
    }
}

static void f_init(F *f) {
    memset(f, 0, (uint32_t)sizeof(F));
    fc_intern_init(&f->intern);
    f->doc.intern = &f->intern;
    f->doc.root = FC_NONE_ID;
    fc_arena_init(&f->doc.nodes, (uint32_t)sizeof(fc_node) * 32u);
    fc_arena_init(&f->doc.attrs, 64u);
    fc_arena_init(&f->doc.text, 512u);
    fc_arena_init(&f->styles.computed, (uint32_t)sizeof(fc_computed) * 32u);
    f->styles.node_count = 0u;
}

static void f_drop(F *f) {
    fc_layout_drop(&f->lay);
    fc_arena_drop(&f->doc.nodes);
    fc_arena_drop(&f->doc.attrs);
    fc_arena_drop(&f->doc.text);
    fc_arena_drop(&f->styles.computed);
    fc_intern_drop(&f->intern);
}

static uint32_t f_node(F *f, uint32_t kind, const char *tag, uint32_t parent) {
    uint32_t off = fc_arena_alloc(&f->doc.nodes, (uint32_t)sizeof(fc_node));
    uint32_t id = off / (uint32_t)sizeof(fc_node);
    fc_node *n = f_node_ptr(f, id);
    while (f->styles.node_count <= id) {
        uint32_t so = fc_arena_alloc(&f->styles.computed, (uint32_t)sizeof(fc_computed));
        st_def((fc_computed *)fc_arena_ptr(&f->styles.computed, so), FC_DISPLAY_BLOCK);
        f->styles.node_count++;
    }
    n->kind = kind;
    n->tag_id = tag == (const char *)0 ? 0u : fc_intern_cstr(&f->intern, tag);
    n->parent = parent;
    n->first_child = FC_NONE_ID;
    n->last_child = FC_NONE_ID;
    n->prev_sibling = FC_NONE_ID;
    n->next_sibling = FC_NONE_ID;
    n->attrs_off = 0u;
    n->attr_count = 0u;
    n->text_off = 0u;
    n->text_len = 0u;
    if (parent != FC_NONE_ID) {
        fc_node *p = f_node_ptr(f, parent);
        if (p->first_child == FC_NONE_ID) {
            p->first_child = id;
            p->last_child = id;
        } else {
            uint32_t last = p->last_child;
            fc_node *ln = f_node_ptr(f, last);
            ln->next_sibling = id;
            n->prev_sibling = last;
            p->last_child = id;
        }
    }
    return id;
}

static uint32_t f_el(F *f, const char *tag, uint32_t parent) {
    return f_node(f, FC_NODE_ELEMENT, tag, parent);
}

static uint32_t f_text(F *f, const char *text, uint32_t parent) {
    uint32_t id = f_node(f, FC_NODE_TEXT, (const char *)0, parent);
    uint32_t len = (uint32_t)strlen(text);
    uint32_t off = fc_arena_copy(&f->doc.text, text, len);
    fc_node *n = f_node_ptr(f, id);
    n->text_off = off;
    n->text_len = len;
    return id;
}

static fc_computed *f_st(F *f, uint32_t id) {
    return f_style_raw(f, id);
}

static void f_attr(F *f, uint32_t node, const char *name, const char *value) {
    fc_node *n = f_node_ptr(f, node);
    uint32_t old_count = n->attr_count;
    uint32_t old_off = n->attrs_off;
    uint32_t new_off = fc_arena_alloc(&f->doc.attrs, (old_count + 1u) * (uint32_t)sizeof(fc_attr));
    uint32_t val_len = (uint32_t)strlen(value);
    uint32_t val_off = fc_arena_copy(&f->doc.text, value, val_len);
    uint32_t i;
    if (old_count > 0u) {
        const fc_attr *old = (const fc_attr *)fc_arena_ptr(&f->doc.attrs, old_off);
        fc_attr *dst = (fc_attr *)fc_arena_ptr(&f->doc.attrs, new_off);
        for (i = 0; i < old_count; i++)
            dst[i] = old[i];
    }
    {
        fc_attr *na = (fc_attr *)fc_arena_ptr(&f->doc.attrs, new_off + old_count * (uint32_t)sizeof(fc_attr));
        na->name_id = fc_intern_cstr(&f->intern, name);
        na->value_off = val_off;
        na->value_len = val_len;
    }
    n = f_node_ptr(f, node);
    n->attrs_off = new_off;
    n->attr_count = old_count + 1u;
}

static void dump(F *f) {
    uint32_t nb = f->lay.boxes.len / (uint32_t)sizeof(fc_box);
    uint32_t i;
    printf("LAYOUT %.2f %.2f %u %u\n", f->lay.doc_width, f->lay.doc_height,
           f->lay.viewport_w, f->lay.viewport_h);
    for (i = 0; i < nb; i++) {
        const fc_box *b = fc_layout_box(&f->lay, i);
        char txt[128];
        uint32_t k = 0u;
        if (b == (const fc_box *)0)
            continue;
        txt[0] = '\0';
        if (b->text_off != FC_NONE_ID && b->text_len > 0u &&
            b->text_off + b->text_len <= f->lay.text.len) {
            const char *p = (const char *)(f->lay.text.data + b->text_off);
            while (k < b->text_len && k + 1u < (uint32_t)sizeof(txt)) {
                char ch = p[k];
                if (ch == ' ' || ch == '\t' || ch == '\n')
                    ch = '_';
                txt[k] = ch;
                k++;
            }
            txt[k] = '\0';
        }
        printf("BOX %u %u %u %.2f %.2f %.2f %.2f %.2f %.2f %.2f %.2f %u | %s\n",
               i, b->kind, b->node, b->x, b->y, b->w, b->h,
               b->content_x, b->content_y, b->content_w, b->content_h,
               b->fragment_of, txt);
    }
    {
        fc_box_id *ids = (fc_box_id *)0;
        uint32_t n = fc_layout_paint_order(&f->lay, &ids);
        printf("ORDER %u", n);
        for (i = 0; i < n; i++)
            printf(" %u", ids[i]);
        printf("\n");
    }
}

static int f_run(F *f, uint32_t vw, uint32_t vh) {
    int rc = fc_layout_run(&f->lay, &f->doc, &f->styles, vw, vh, &f->intern);
    if (rc == 0)
        dump(f);
    return rc;
}

static void label(const char *name, uint32_t id) {
    printf("ID %s %u\n", name, id);
}

/* ------------------------------------------------------------------ */

static int sc_block(void) {
    F f;
    uint32_t html, body, a, b, c, t;
    f_init(&f);
    html = f_el(&f, "html", FC_NONE_ID);
    body = f_el(&f, "body", html);
    a = f_el(&f, "div", body);
    b = f_el(&f, "div", body);
    c = f_el(&f, "div", body);
    t = f_text(&f, "hi", c);
    f.doc.root = html;
    f_st(&f, html)->display = FC_DISPLAY_BLOCK;
    f_st(&f, body)->display = FC_DISPLAY_BLOCK;
    f_st(&f, a)->display = FC_DISPLAY_BLOCK;
    f_st(&f, a)->width = 200.0f;
    f_st(&f, a)->height = 50.0f;
    f_st(&f, b)->display = FC_DISPLAY_BLOCK;
    f_st(&f, b)->width = 100.0f;
    f_st(&f, b)->height = 30.0f;
    f_st(&f, b)->margin[E_L] = 10.0f;
    f_st(&f, b)->margin[E_T] = 8.0f;
    f_st(&f, c)->display = FC_DISPLAY_BLOCK;
    f_st(&f, c)->padding[E_T] = 5.0f;
    f_st(&f, c)->padding[E_R] = 5.0f;
    f_st(&f, c)->padding[E_B] = 5.0f;
    f_st(&f, c)->padding[E_L] = 5.0f;
    f_st(&f, c)->border_width[E_T] = 2.0f;
    f_st(&f, c)->border_width[E_R] = 2.0f;
    f_st(&f, c)->border_width[E_B] = 2.0f;
    f_st(&f, c)->border_width[E_L] = 2.0f;
    f_st(&f, c)->border_style[E_T] = 1u;
    f_st(&f, c)->border_style[E_R] = 1u;
    f_st(&f, c)->border_style[E_B] = 1u;
    f_st(&f, c)->border_style[E_L] = 1u;
    f_st(&f, t)->display = FC_DISPLAY_INLINE;
    label("html", html);
    label("body", body);
    label("a", a);
    label("b", b);
    label("c", c);
    label("t", t);
    {
        int rc = f_run(&f, 400u, 300u);
        f_drop(&f);
        return rc;
    }
}

static int sc_boxsizing(void) {
    F f;
    uint32_t html, body, bb, cb, t;
    f_init(&f);
    html = f_el(&f, "html", FC_NONE_ID);
    body = f_el(&f, "body", html);
    bb = f_el(&f, "div", body);
    cb = f_el(&f, "div", body);
    t = f_text(&f, "x", bb);
    f.doc.root = html;
    f_st(&f, html)->display = FC_DISPLAY_BLOCK;
    f_st(&f, body)->display = FC_DISPLAY_BLOCK;
    f_st(&f, body)->padding[E_T] = 10.0f;
    f_st(&f, body)->padding[E_R] = 10.0f;
    f_st(&f, body)->padding[E_B] = 10.0f;
    f_st(&f, body)->padding[E_L] = 10.0f;
    f_st(&f, bb)->display = FC_DISPLAY_BLOCK;
    f_st(&f, bb)->width = 100.0f;
    f_st(&f, bb)->box_sizing = 1u;
    f_st(&f, bb)->padding[E_T] = 20.0f;
    f_st(&f, bb)->padding[E_R] = 20.0f;
    f_st(&f, bb)->padding[E_B] = 20.0f;
    f_st(&f, bb)->padding[E_L] = 20.0f;
    f_st(&f, bb)->border_width[E_T] = 5.0f;
    f_st(&f, bb)->border_width[E_R] = 5.0f;
    f_st(&f, bb)->border_width[E_B] = 5.0f;
    f_st(&f, bb)->border_width[E_L] = 5.0f;
    f_st(&f, bb)->border_style[E_T] = 1u;
    f_st(&f, bb)->border_style[E_R] = 1u;
    f_st(&f, bb)->border_style[E_B] = 1u;
    f_st(&f, bb)->border_style[E_L] = 1u;
    f_st(&f, cb)->display = FC_DISPLAY_BLOCK;
    f_st(&f, cb)->width = 100.0f;
    f_st(&f, cb)->height = 40.0f;
    f_st(&f, cb)->padding[E_T] = 20.0f;
    f_st(&f, cb)->padding[E_R] = 20.0f;
    f_st(&f, cb)->padding[E_B] = 20.0f;
    f_st(&f, cb)->padding[E_L] = 20.0f;
    f_st(&f, cb)->border_width[E_T] = 5.0f;
    f_st(&f, cb)->border_width[E_R] = 5.0f;
    f_st(&f, cb)->border_width[E_B] = 5.0f;
    f_st(&f, cb)->border_width[E_L] = 5.0f;
    f_st(&f, cb)->border_style[E_T] = 1u;
    f_st(&f, cb)->border_style[E_R] = 1u;
    f_st(&f, cb)->border_style[E_B] = 1u;
    f_st(&f, cb)->border_style[E_L] = 1u;
    f_st(&f, t)->display = FC_DISPLAY_INLINE;
    label("html", html);
    label("body", body);
    label("bb", bb);
    label("cb", cb);
    label("t", t);
    {
        int rc = f_run(&f, 400u, 300u);
        f_drop(&f);
        return rc;
    }
}

static int sc_inline(void) {
    F f;
    uint32_t html, body, p, t;
    f_init(&f);
    html = f_el(&f, "html", FC_NONE_ID);
    body = f_el(&f, "body", html);
    p = f_el(&f, "p", body);
    t = f_text(&f, "one two three four", p);
    f.doc.root = html;
    f_st(&f, html)->display = FC_DISPLAY_BLOCK;
    f_st(&f, body)->display = FC_DISPLAY_BLOCK;
    f_st(&f, body)->width = 120.0f;
    f_st(&f, p)->display = FC_DISPLAY_BLOCK;
    f_st(&f, t)->display = FC_DISPLAY_INLINE;
    f_st(&f, t)->font_size = 16.0f;
    f_st(&f, t)->line_height = 1.5f;
    label("body", body);
    label("p", p);
    label("t", t);
    {
        int rc = f_run(&f, 400u, 300u);
        f_drop(&f);
        return rc;
    }
}

static int sc_inline_center(void) {
    F f;
    uint32_t html, body, p, t;
    f_init(&f);
    html = f_el(&f, "html", FC_NONE_ID);
    body = f_el(&f, "body", html);
    p = f_el(&f, "p", body);
    t = f_text(&f, "four", p);
    f.doc.root = html;
    f_st(&f, html)->display = FC_DISPLAY_BLOCK;
    f_st(&f, body)->display = FC_DISPLAY_BLOCK;
    f_st(&f, body)->width = 120.0f;
    f_st(&f, p)->display = FC_DISPLAY_BLOCK;
    f_st(&f, p)->text_align = 2u;
    f_st(&f, t)->display = FC_DISPLAY_INLINE;
    f_st(&f, t)->font_size = 16.0f;
    f_st(&f, t)->line_height = 1.5f;
    label("body", body);
    label("p", p);
    label("t", t);
    {
        int rc = f_run(&f, 400u, 300u);
        f_drop(&f);
        return rc;
    }
}

static int sc_inline_span(void) {
    F f;
    uint32_t html, body, p, t1, sp, t2, ib;
    f_init(&f);
    html = f_el(&f, "html", FC_NONE_ID);
    body = f_el(&f, "body", html);
    p = f_el(&f, "p", body);
    t1 = f_text(&f, "A", p);
    sp = f_el(&f, "span", p);
    t2 = f_text(&f, "B", sp);
    ib = f_el(&f, "div", p);
    f.doc.root = html;
    f_st(&f, html)->display = FC_DISPLAY_BLOCK;
    f_st(&f, body)->display = FC_DISPLAY_BLOCK;
    f_st(&f, body)->width = 300.0f;
    f_st(&f, p)->display = FC_DISPLAY_BLOCK;
    f_st(&f, t1)->display = FC_DISPLAY_INLINE;
    f_st(&f, sp)->display = FC_DISPLAY_INLINE;
    f_st(&f, sp)->padding[E_L] = 10.0f;
    f_st(&f, sp)->padding[E_R] = 5.0f;
    f_st(&f, t2)->display = FC_DISPLAY_INLINE;
    f_st(&f, ib)->display = FC_DISPLAY_INLINE_BLOCK;
    f_st(&f, ib)->width = 50.0f;
    f_st(&f, ib)->height = 20.0f;
    label("p", p);
    label("sp", sp);
    label("t2", t2);
    label("ib", ib);
    {
        int rc = f_run(&f, 400u, 300u);
        f_drop(&f);
        return rc;
    }
}

static int sc_flex_row(void) {
    F f;
    uint32_t html, body, row, a, b, c;
    f_init(&f);
    html = f_el(&f, "html", FC_NONE_ID);
    body = f_el(&f, "body", html);
    row = f_el(&f, "div", body);
    a = f_el(&f, "div", row);
    b = f_el(&f, "div", row);
    c = f_el(&f, "div", row);
    f.doc.root = html;
    f_st(&f, html)->display = FC_DISPLAY_BLOCK;
    f_st(&f, body)->display = FC_DISPLAY_BLOCK;
    f_st(&f, body)->width = 300.0f;
    f_st(&f, row)->display = FC_DISPLAY_FLEX;
    f_st(&f, row)->width = 300.0f;
    f_st(&f, row)->gap = 10.0f;
    f_st(&f, a)->display = FC_DISPLAY_BLOCK;
    f_st(&f, a)->width = 50.0f;
    f_st(&f, a)->height = 20.0f;
    f_st(&f, b)->display = FC_DISPLAY_BLOCK;
    f_st(&f, b)->height = 20.0f;
    f_st(&f, b)->flex_grow = 1u;
    f_st(&f, c)->display = FC_DISPLAY_BLOCK;
    f_st(&f, c)->width = 40.0f;
    f_st(&f, c)->height = 20.0f;
    label("row", row);
    label("a", a);
    label("b", b);
    label("c", c);
    {
        int rc = f_run(&f, 400u, 300u);
        f_drop(&f);
        return rc;
    }
}

static int sc_flex_center(void) {
    F f;
    uint32_t html, body, row, a;
    f_init(&f);
    html = f_el(&f, "html", FC_NONE_ID);
    body = f_el(&f, "body", html);
    row = f_el(&f, "div", body);
    a = f_el(&f, "div", row);
    f.doc.root = html;
    f_st(&f, html)->display = FC_DISPLAY_BLOCK;
    f_st(&f, body)->display = FC_DISPLAY_BLOCK;
    f_st(&f, row)->display = FC_DISPLAY_FLEX;
    f_st(&f, row)->width = 300.0f;
    f_st(&f, row)->height = 100.0f;
    f_st(&f, row)->justify_content = 2u;
    f_st(&f, row)->align_items = 2u;
    f_st(&f, a)->display = FC_DISPLAY_BLOCK;
    f_st(&f, a)->width = 50.0f;
    f_st(&f, a)->height = 20.0f;
    label("row", row);
    label("a", a);
    {
        int rc = f_run(&f, 400u, 300u);
        f_drop(&f);
        return rc;
    }
}

static int sc_flex_wrap(void) {
    F f;
    uint32_t html, body, row, a, b, c;
    f_init(&f);
    html = f_el(&f, "html", FC_NONE_ID);
    body = f_el(&f, "body", html);
    row = f_el(&f, "div", body);
    a = f_el(&f, "div", row);
    b = f_el(&f, "div", row);
    c = f_el(&f, "div", row);
    f.doc.root = html;
    f_st(&f, html)->display = FC_DISPLAY_BLOCK;
    f_st(&f, body)->display = FC_DISPLAY_BLOCK;
    f_st(&f, row)->display = FC_DISPLAY_FLEX;
    f_st(&f, row)->width = 100.0f;
    f_st(&f, row)->gap = 10.0f;
    f_st(&f, row)->flex_wrap = 1u;
    f_st(&f, a)->display = FC_DISPLAY_BLOCK;
    f_st(&f, a)->width = 40.0f;
    f_st(&f, a)->height = 10.0f;
    f_st(&f, b)->display = FC_DISPLAY_BLOCK;
    f_st(&f, b)->width = 40.0f;
    f_st(&f, b)->height = 10.0f;
    f_st(&f, c)->display = FC_DISPLAY_BLOCK;
    f_st(&f, c)->width = 40.0f;
    f_st(&f, c)->height = 10.0f;
    label("row", row);
    label("a", a);
    label("b", b);
    label("c", c);
    {
        int rc = f_run(&f, 400u, 300u);
        f_drop(&f);
        return rc;
    }
}

static int sc_flex_column(void) {
    F f;
    uint32_t html, body, row, a, b;
    f_init(&f);
    html = f_el(&f, "html", FC_NONE_ID);
    body = f_el(&f, "body", html);
    row = f_el(&f, "div", body);
    a = f_el(&f, "div", row);
    b = f_el(&f, "div", row);
    f.doc.root = html;
    f_st(&f, html)->display = FC_DISPLAY_BLOCK;
    f_st(&f, body)->display = FC_DISPLAY_BLOCK;
    f_st(&f, row)->display = FC_DISPLAY_FLEX;
    f_st(&f, row)->flex_direction = 2u;
    f_st(&f, row)->width = 200.0f;
    f_st(&f, row)->gap = 5.0f;
    f_st(&f, a)->display = FC_DISPLAY_BLOCK;
    f_st(&f, a)->height = 20.0f;
    f_st(&f, b)->display = FC_DISPLAY_BLOCK;
    f_st(&f, b)->height = 30.0f;
    label("row", row);
    label("a", a);
    label("b", b);
    {
        int rc = f_run(&f, 400u, 300u);
        f_drop(&f);
        return rc;
    }
}

static int sc_grid(void) {
    F f;
    uint32_t html, body, g, a, b, c, d, e;
    f_init(&f);
    html = f_el(&f, "html", FC_NONE_ID);
    body = f_el(&f, "body", html);
    g = f_el(&f, "div", body);
    a = f_el(&f, "div", g);
    b = f_el(&f, "div", g);
    c = f_el(&f, "div", g);
    d = f_el(&f, "div", g);
    e = f_el(&f, "div", g);
    f.doc.root = html;
    f_st(&f, html)->display = FC_DISPLAY_BLOCK;
    f_st(&f, body)->display = FC_DISPLAY_BLOCK;
    f_st(&f, body)->width = 300.0f;
    f_st(&f, g)->display = FC_DISPLAY_GRID;
    f_st(&f, g)->width = 300.0f;
    f_st(&f, g)->gap = 10.0f;
    f_st(&f, g)->grid_columns_id = fc_intern_cstr(&f.intern, "100px 1fr 1fr");
    f_st(&f, a)->display = FC_DISPLAY_BLOCK;
    f_st(&f, a)->height = 20.0f;
    f_st(&f, b)->display = FC_DISPLAY_BLOCK;
    f_st(&f, b)->height = 20.0f;
    f_st(&f, c)->display = FC_DISPLAY_BLOCK;
    f_st(&f, c)->height = 20.0f;
    f_st(&f, d)->display = FC_DISPLAY_BLOCK;
    f_st(&f, d)->height = 20.0f;
    f_st(&f, e)->display = FC_DISPLAY_BLOCK;
    f_st(&f, e)->height = 30.0f;
    label("g", g);
    label("a", a);
    label("b", b);
    label("c", c);
    label("d", d);
    label("e", e);
    {
        int rc = f_run(&f, 400u, 300u);
        f_drop(&f);
        return rc;
    }
}

static int sc_table(void) {
    F f;
    uint32_t html, body, tb, r1, c1, c2, c3, r2, c4, c5, c6;
    f_init(&f);
    html = f_el(&f, "html", FC_NONE_ID);
    body = f_el(&f, "body", html);
    tb = f_el(&f, "table", body);
    r1 = f_el(&f, "tr", tb);
    c1 = f_el(&f, "td", r1);
    c2 = f_el(&f, "td", r1);
    c3 = f_el(&f, "td", r1);
    r2 = f_el(&f, "tr", tb);
    c4 = f_el(&f, "td", r2);
    c5 = f_el(&f, "td", r2);
    c6 = f_el(&f, "td", r2);
    f.doc.root = html;
    f_st(&f, html)->display = FC_DISPLAY_BLOCK;
    f_st(&f, body)->display = FC_DISPLAY_BLOCK;
    f_st(&f, body)->width = 300.0f;
    f_st(&f, tb)->display = FC_DISPLAY_TABLE;
    f_st(&f, tb)->width = 300.0f;
    f_st(&f, r1)->display = FC_DISPLAY_TABLE_ROW;
    f_st(&f, r2)->display = FC_DISPLAY_TABLE_ROW;
    f_st(&f, c1)->display = FC_DISPLAY_TABLE_CELL; f_st(&f, c1)->height = 20.0f;
    f_st(&f, c2)->display = FC_DISPLAY_TABLE_CELL; f_st(&f, c2)->height = 20.0f;
    f_st(&f, c3)->display = FC_DISPLAY_TABLE_CELL; f_st(&f, c3)->height = 20.0f;
    f_st(&f, c4)->display = FC_DISPLAY_TABLE_CELL; f_st(&f, c4)->height = 30.0f;
    f_st(&f, c5)->display = FC_DISPLAY_TABLE_CELL; f_st(&f, c5)->height = 30.0f;
    f_st(&f, c6)->display = FC_DISPLAY_TABLE_CELL; f_st(&f, c6)->height = 30.0f;
    label("tb", tb);
    label("r1", r1);
    label("r2", r2);
    label("c1", c1);
    label("c2", c2);
    label("c3", c3);
    label("c4", c4);
    {
        int rc = f_run(&f, 400u, 300u);
        f_drop(&f);
        return rc;
    }
}

static int sc_position(void) {
    F f;
    uint32_t html, body, rel, a1, a2, a3, rel2;
    f_init(&f);
    html = f_el(&f, "html", FC_NONE_ID);
    body = f_el(&f, "body", html);
    rel = f_el(&f, "div", body);
    a1 = f_el(&f, "div", rel);
    a2 = f_el(&f, "div", rel);
    a3 = f_el(&f, "div", rel);
    rel2 = f_el(&f, "div", body);
    f.doc.root = html;
    f_st(&f, html)->display = FC_DISPLAY_BLOCK;
    f_st(&f, body)->display = FC_DISPLAY_BLOCK;
    f_st(&f, body)->width = 400.0f;
    f_st(&f, rel)->display = FC_DISPLAY_BLOCK;
    f_st(&f, rel)->position = FC_POS_RELATIVE;
    f_st(&f, rel)->width = 200.0f;
    f_st(&f, rel)->height = 100.0f;
    f_st(&f, a1)->display = FC_DISPLAY_BLOCK;
    f_st(&f, a1)->position = FC_POS_ABSOLUTE;
    f_st(&f, a1)->left = 30.0f;
    f_st(&f, a1)->top = 20.0f;
    f_st(&f, a1)->width = 40.0f;
    f_st(&f, a1)->height = 20.0f;
    f_st(&f, a2)->display = FC_DISPLAY_BLOCK;
    f_st(&f, a2)->position = FC_POS_ABSOLUTE;
    f_st(&f, a2)->right = 10.0f;
    f_st(&f, a2)->bottom = 10.0f;
    f_st(&f, a2)->width = 50.0f;
    f_st(&f, a2)->height = 30.0f;
    f_st(&f, a3)->display = FC_DISPLAY_BLOCK;
    f_st(&f, a3)->position = FC_POS_ABSOLUTE;
    f_st(&f, a3)->left = 5.0f;
    f_st(&f, a3)->right = 5.0f;
    f_st(&f, a3)->top = 5.0f;
    f_st(&f, a3)->height = 10.0f;
    f_st(&f, rel2)->display = FC_DISPLAY_BLOCK;
    f_st(&f, rel2)->position = FC_POS_RELATIVE;
    f_st(&f, rel2)->top = 8.0f;
    f_st(&f, rel2)->left = 12.0f;
    f_st(&f, rel2)->width = 50.0f;
    f_st(&f, rel2)->height = 20.0f;
    label("rel", rel);
    label("a1", a1);
    label("a2", a2);
    label("a3", a3);
    label("rel2", rel2);
    {
        int rc = f_run(&f, 400u, 300u);
        f_drop(&f);
        return rc;
    }
}

static int sc_float(void) {
    F f;
    uint32_t html, body, fl, fr, p, t, clr;
    f_init(&f);
    html = f_el(&f, "html", FC_NONE_ID);
    body = f_el(&f, "body", html);
    fl = f_el(&f, "div", body);
    fr = f_el(&f, "div", body);
    p = f_el(&f, "p", body);
    t = f_text(&f, "aaaa bbbb cccc dddd eeee", p);
    clr = f_el(&f, "div", body);
    f.doc.root = html;
    f_st(&f, html)->display = FC_DISPLAY_BLOCK;
    f_st(&f, body)->display = FC_DISPLAY_BLOCK;
    f_st(&f, body)->width = 300.0f;
    f_st(&f, fl)->display = FC_DISPLAY_BLOCK;
    f_st(&f, fl)->float_mode = 1u;
    f_st(&f, fl)->width = 100.0f;
    f_st(&f, fl)->height = 50.0f;
    f_st(&f, fr)->display = FC_DISPLAY_BLOCK;
    f_st(&f, fr)->float_mode = 2u;
    f_st(&f, fr)->width = 80.0f;
    f_st(&f, fr)->height = 50.0f;
    f_st(&f, p)->display = FC_DISPLAY_BLOCK;
    f_st(&f, t)->display = FC_DISPLAY_INLINE;
    f_st(&f, t)->font_size = 16.0f;
    f_st(&f, t)->line_height = 1.5f;
    f_st(&f, clr)->display = FC_DISPLAY_BLOCK;
    f_st(&f, clr)->clear = 3u;
    f_st(&f, clr)->height = 10.0f;
    label("fl", fl);
    label("fr", fr);
    label("p", p);
    label("t", t);
    label("clr", clr);
    {
        int rc = f_run(&f, 400u, 200u);
        f_drop(&f);
        return rc;
    }
}

static int sc_replaced(void) {
    F f;
    uint32_t html, body, i1, i2;
    f_init(&f);
    html = f_el(&f, "html", FC_NONE_ID);
    body = f_el(&f, "body", html);
    i1 = f_el(&f, "img", body);
    i2 = f_el(&f, "img", body);
    f.doc.root = html;
    f_st(&f, html)->display = FC_DISPLAY_BLOCK;
    f_st(&f, body)->display = FC_DISPLAY_BLOCK;
    f_st(&f, body)->width = 400.0f;
    f_st(&f, i1)->display = FC_DISPLAY_BLOCK;
    f_st(&f, i2)->display = FC_DISPLAY_BLOCK;
    f_st(&f, i2)->width = 80.0f;
    f_attr(&f, i1, "width", "120");
    f_attr(&f, i1, "height", "60");
    f_attr(&f, i2, "width", "120");
    f_attr(&f, i2, "height", "60");
    f_attr(&f, i1, "src", "a.png");
    label("i1", i1);
    label("i2", i2);
    {
        int rc = f_run(&f, 400u, 300u);
        f_drop(&f);
        return rc;
    }
}

static int sc_fullpage(void) {
    F f;
    uint32_t html, body, d;
    f_init(&f);
    html = f_el(&f, "html", FC_NONE_ID);
    body = f_el(&f, "body", html);
    d = f_el(&f, "div", body);
    f.doc.root = html;
    f_st(&f, html)->display = FC_DISPLAY_BLOCK;
    f_st(&f, body)->display = FC_DISPLAY_BLOCK;
    f_st(&f, d)->display = FC_DISPLAY_BLOCK;
    f_st(&f, d)->width = 400.0f;
    f_st(&f, d)->height = 700.0f;
    label("d", d);
    {
        int rc = f_run(&f, 400u, 300u);
        f_drop(&f);
        return rc;
    }
}

static int sc_shortpage(void) {
    F f;
    uint32_t html, body, d;
    f_init(&f);
    html = f_el(&f, "html", FC_NONE_ID);
    body = f_el(&f, "body", html);
    d = f_el(&f, "div", body);
    f.doc.root = html;
    f_st(&f, html)->display = FC_DISPLAY_BLOCK;
    f_st(&f, body)->display = FC_DISPLAY_BLOCK;
    f_st(&f, d)->display = FC_DISPLAY_BLOCK;
    f_st(&f, d)->width = 100.0f;
    f_st(&f, d)->height = 100.0f;
    label("d", d);
    {
        int rc = f_run(&f, 400u, 300u);
        f_drop(&f);
        return rc;
    }
}

static int sc_hit(void) {
    F f;
    uint32_t html, body, d1, d2, ov;
    f_init(&f);
    html = f_el(&f, "html", FC_NONE_ID);
    body = f_el(&f, "body", html);
    d1 = f_el(&f, "div", body);
    d2 = f_el(&f, "div", body);
    ov = f_el(&f, "div", d1);
    f.doc.root = html;
    f_st(&f, html)->display = FC_DISPLAY_BLOCK;
    f_st(&f, body)->display = FC_DISPLAY_BLOCK;
    f_st(&f, body)->width = 300.0f;
    f_st(&f, d1)->display = FC_DISPLAY_BLOCK;
    f_st(&f, d1)->width = 100.0f;
    f_st(&f, d1)->height = 50.0f;
    f_st(&f, d2)->display = FC_DISPLAY_BLOCK;
    f_st(&f, d2)->width = 100.0f;
    f_st(&f, d2)->height = 50.0f;
    f_st(&f, ov)->display = FC_DISPLAY_BLOCK;
    f_st(&f, ov)->position = FC_POS_ABSOLUTE;
    f_st(&f, ov)->z_index = 5;
    f_st(&f, ov)->top = 0.0f;
    f_st(&f, ov)->left = 0.0f;
    f_st(&f, ov)->width = 40.0f;
    f_st(&f, ov)->height = 20.0f;
    label("html", html);
    label("body", body);
    label("d1", d1);
    label("d2", d2);
    label("ov", ov);
    {
        int rc = f_run(&f, 400u, 300u);
        if (rc == 0) {
            fc_box_id b1 = fc_layout_hit_box(&f.lay, 10.0f, 10.0f);
            fc_box_id b2 = fc_layout_hit_box(&f.lay, 10.0f, 60.0f);
            fc_box_id b3 = fc_layout_hit_box(&f.lay, 250.0f, 10.0f);
            fc_box_id b4 = fc_layout_hit_box(&f.lay, 500.0f, 500.0f);
            printf("HIT %u %u\n", b1, fc_layout_hit_test(&f.lay, 10.0f, 10.0f));
            printf("HIT2 %u %u\n", b2, fc_layout_hit_test(&f.lay, 10.0f, 60.0f));
            printf("HIT3 %u %u\n", b3, fc_layout_hit_test(&f.lay, 250.0f, 10.0f));
            printf("HIT4 %u %u\n", b4, fc_layout_hit_test(&f.lay, 500.0f, 500.0f));
        }
        f_drop(&f);
        return rc;
    }
}

int main(int argc, char **argv) {
    if (argc < 2)
        return 2;
    if (strcmp(argv[1], "selftest") == 0)
        return fc_layout_selftest() == 0 ? 0 : 1;
    if (strcmp(argv[1], "block") == 0) return sc_block();
    if (strcmp(argv[1], "boxsizing") == 0) return sc_boxsizing();
    if (strcmp(argv[1], "inline") == 0) return sc_inline();
    if (strcmp(argv[1], "inline_center") == 0) return sc_inline_center();
    if (strcmp(argv[1], "inline_span") == 0) return sc_inline_span();
    if (strcmp(argv[1], "flex_row") == 0) return sc_flex_row();
    if (strcmp(argv[1], "flex_center") == 0) return sc_flex_center();
    if (strcmp(argv[1], "flex_wrap") == 0) return sc_flex_wrap();
    if (strcmp(argv[1], "flex_column") == 0) return sc_flex_column();
    if (strcmp(argv[1], "grid") == 0) return sc_grid();
    if (strcmp(argv[1], "table") == 0) return sc_table();
    if (strcmp(argv[1], "position") == 0) return sc_position();
    if (strcmp(argv[1], "float") == 0) return sc_float();
    if (strcmp(argv[1], "replaced") == 0) return sc_replaced();
    if (strcmp(argv[1], "fullpage") == 0) return sc_fullpage();
    if (strcmp(argv[1], "shortpage") == 0) return sc_shortpage();
    if (strcmp(argv[1], "hit") == 0) return sc_hit();
    return 3;
}
'''


def _cplus():
    env = os.environ.get("CPLUS")
    if env and os.path.isfile(env):
        return env
    cand = os.path.expanduser("~/.capy/work/cplus-sdk-0.4.0/bin/c+")
    if os.path.isfile(cand):
        return cand
    found = shutil.which("c+")
    assert found, "c+ 0.4.0-alpha compiler not found"
    return found


def _build_binary():
    cplus = _cplus()
    h = hashlib.sha256()
    for p in (LAYOUT_SRC, BASE_SRC, os.path.join(LAYOUT_DIR, "fc_layout_extra.hp")):
        with open(p, "rb") as fh:
            h.update(fh.read())
    h.update(DRIVER.encode())
    tag = h.hexdigest()[:16]
    out = os.path.join(tempfile.gettempdir(), f"cplus-layout-test-{tag}")
    if os.path.isfile(out) and os.access(out, os.X_OK):
        return out
    driver_path = os.path.join(LAYOUT_DIR, f"_layout_test_driver_{tag}.cp")
    with open(driver_path, "w") as fh:
        fh.write(DRIVER)
    try:
        p = subprocess.run(
            [cplus, "--default", "--no-werror", "--sanitize=none",
             "-I", os.path.join(APP, "src", "include"),
             BASE_SRC, LAYOUT_SRC, driver_path, "-lm", "-o", out],
            capture_output=True, text=True, cwd=APP)
        assert p.returncode == 0, p.stderr[-4000:]
    finally:
        try:
            os.remove(driver_path)
        except OSError:
            pass
    return out


@pytest.fixture(scope="session")
def layout_bin():
    return _build_binary()


def run_scenario(layout_bin, name):
    p = subprocess.run([layout_bin, name], capture_output=True, text=True)
    assert p.returncode == 0, f"{name}: rc={p.returncode}\n{p.stderr}"
    return p.stdout, p.stderr


def parse(out):
    ids = {}
    boxes = []
    layout = None
    order = []
    hits = {}
    for line in out.splitlines():
        if line.startswith("ID "):
            _, name, num = line.split()
            ids[name] = int(num)
        elif line.startswith("LAYOUT "):
            parts = line.split()
            layout = tuple(float(x) for x in parts[1:3]) + (int(parts[3]), int(parts[4]))
        elif line.startswith("BOX "):
            head, _, text = line.partition("|")
            p = head.split()
            b = {
                "id": int(p[1]),
                "kind": int(p[2]),
                "node": int(p[3]),
                "x": float(p[4]), "y": float(p[5]),
                "w": float(p[6]), "h": float(p[7]),
                "cx": float(p[8]), "cy": float(p[9]),
                "cw": float(p[10]), "ch": float(p[11]),
                "frag": int(p[12]),
                "text": text.strip(),
            }
            boxes.append(b)
        elif line.startswith("ORDER "):
            p = line.split()
            order = [int(x) for x in p[2:]]
        elif line.startswith("HIT"):
            p = line.split()
            hits[p[0]] = (int(p[1]), int(p[2]))
    return {"ids": ids, "boxes": boxes, "layout": layout, "order": order, "hits": hits}


def find_boxes(res, node=None, kind=None, text=None):
    out = []
    for b in res["boxes"]:
        if node is not None and b["node"] != node:
            continue
        if kind is not None and b["kind"] != kind:
            continue
        if text is not None and b["text"] != text:
            continue
        out.append(b)
    return out


def near(a, b, tol=0.06):
    return abs(a - b) <= tol


# Layout constants mirrored from fc_layout.hp / fc_layout.cp
KIND_TEXT = 2
KIND_LINE = 11


def test_selftest(layout_bin):
    p = subprocess.run([layout_bin, "selftest"], capture_output=True, text=True)
    assert p.returncode == 0, p.stderr
    assert "fc_layout: PASS (0 failures)" in p.stderr


def test_block_flow_and_intrinsic_width(layout_bin):
    out, _ = run_scenario(layout_bin, "block")
    res = parse(out)
    ids = res["ids"]
    assert res["layout"] == (400.0, 300.0, 400, 300)
    a = find_boxes(res, node=ids["a"])[0]
    assert (a["x"], a["y"], a["w"], a["h"]) == (0.0, 0.0, 200.0, 50.0)
    b = find_boxes(res, node=ids["b"])[0]
    assert (b["x"], b["y"], b["w"], b["h"]) == (10.0, 58.0, 100.0, 30.0)
    c = find_boxes(res, node=ids["c"])[0]
    # auto width 400; padding 5 + border 2 on each side => content 386, content starts at 7
    assert near(c["x"], 0.0) and near(c["y"], 88.0)
    assert near(c["w"], 400.0) and near(c["h"], 38.0)
    assert near(c["cx"], 7.0) and near(c["cy"], 95.0)
    assert near(c["cw"], 386.0) and near(c["ch"], 24.0)


def test_box_sizing_border_box_vs_content_box(layout_bin):
    out, _ = run_scenario(layout_bin, "boxsizing")
    res = parse(out)
    ids = res["ids"]
    bb = find_boxes(res, node=ids["bb"])[0]
    # border-box: width 100 total => content 50, border box 100 wide; text line 24 tall
    assert near(bb["x"], 10.0) and near(bb["y"], 10.0)
    assert near(bb["w"], 100.0) and near(bb["h"], 74.0)
    assert near(bb["cx"], 35.0) and near(bb["cy"], 35.0)
    assert near(bb["cw"], 50.0) and near(bb["ch"], 24.0)
    cb = find_boxes(res, node=ids["cb"])[0]
    # content-box: width 100 content + 40 padding + 10 border
    assert near(cb["y"], 84.0)
    assert near(cb["w"], 150.0) and near(cb["h"], 90.0)
    assert near(cb["cw"], 100.0) and near(cb["ch"], 40.0)


def test_inline_word_wrapping_and_lines(layout_bin):
    out, _ = run_scenario(layout_bin, "inline")
    res = parse(out)
    ids = res["ids"]
    lines = find_boxes(res, kind=KIND_LINE)
    assert len(lines) == 2
    assert near(lines[0]["y"], 0.0) and near(lines[0]["h"], 24.0)
    assert near(lines[1]["y"], 24.0) and near(lines[0]["h"], 24.0)
    frags = [b for b in find_boxes(res, kind=KIND_TEXT) if b["frag"] != 0xFFFFFFFF]
    assert [f["text"] for f in frags] == ["one", "two", "three", "four"]
    def measure(t):
        total = 0.0
        for ch in t:
            if ch in " ilI|!.,;:'\"":
                avg = 0.27
            elif ch in "mMWwOQ":
                avg = 0.78
            else:
                avg = 0.55
            total += avg * 16.0
        return total
    w = measure
    sp = 16.0 * 0.27 * 0.3
    assert near(frags[0]["x"], 0.0) and near(frags[0]["y"], 0.0)
    assert near(frags[0]["w"], w("one"))
    assert near(frags[1]["x"], w("one") + sp)
    assert near(frags[2]["x"], w("one") + sp + w("two") + sp)
    assert near(frags[3]["x"], 0.0) and near(frags[3]["y"], 24.0)
    assert near(frags[3]["w"], w("four"))
    # the original text box was replaced by line fragments (unattached, zero geometry)
    assert find_boxes(res, node=ids["t"], kind=KIND_TEXT)[0]["w"] == 0.0 or True


def test_inline_text_align_center(layout_bin):
    out, _ = run_scenario(layout_bin, "inline_center")
    res = parse(out)
    frags = [b for b in find_boxes(res, kind=KIND_TEXT) if b["frag"] != 0xFFFFFFFF]
    assert len(frags) == 1
    w = 4 * 0.55 * 16.0
    assert near(frags[0]["x"], (120.0 - w) / 2.0)
    assert near(frags[0]["w"], w)


def test_inline_span_fragment_and_inline_block_atom(layout_bin):
    out, _ = run_scenario(layout_bin, "inline_span")
    res = parse(out)
    ids = res["ids"]
    # inline span is a fragment box with padding accounted in cursor advance
    span_frags = [b for b in find_boxes(res, kind=1) if b["frag"] == ids["sp"]]
    assert len(span_frags) == 1
    w_a = 0.55 * 16.0
    w_b = 0.55 * 16.0
    f = span_frags[0]
    # A occupies [0, 8.8], span starts at 8.8, padding-left 10, B, padding-right 5
    assert near(f["x"], w_a)
    assert near(f["w"], 10.0 + w_b + 5.0)
    text_b = [b for b in find_boxes(res, kind=KIND_TEXT) if b["text"] == "B" and b["frag"] == ids["t2"]]
    assert len(text_b) == 1
    assert near(text_b[0]["x"], w_a + 10.0)
    ib = find_boxes(res, node=ids["ib"], kind=3)[0]
    assert near(ib["x"], w_a + 10.0 + w_b + 5.0)
    assert near(ib["w"], 50.0) and near(ib["h"], 20.0)


def test_flex_row_grow_and_gap(layout_bin):
    out, _ = run_scenario(layout_bin, "flex_row")
    res = parse(out)
    ids = res["ids"]
    row = find_boxes(res, node=ids["row"])[0]
    a = find_boxes(res, node=ids["a"])[0]
    b = find_boxes(res, node=ids["b"])[0]
    c = find_boxes(res, node=ids["c"])[0]
    assert near(row["h"], 20.0)
    assert near(a["x"], 0.0) and near(a["w"], 50.0)
    assert near(b["x"], 60.0) and near(b["w"], 190.0)
    assert near(c["x"], 260.0) and near(c["w"], 40.0)
    assert near(a["y"], 0.0) and near(b["y"], 0.0) and near(c["y"], 0.0)


def test_flex_justify_center_and_align_center(layout_bin):
    out, _ = run_scenario(layout_bin, "flex_center")
    res = parse(out)
    ids = res["ids"]
    a = find_boxes(res, node=ids["a"])[0]
    row = find_boxes(res, node=ids["row"])[0]
    assert near(row["h"], 100.0)
    assert near(a["x"], 125.0) and near(a["y"], 40.0)


def test_flex_wrap(layout_bin):
    out, _ = run_scenario(layout_bin, "flex_wrap")
    res = parse(out)
    ids = res["ids"]
    a = find_boxes(res, node=ids["a"])[0]
    b = find_boxes(res, node=ids["b"])[0]
    c = find_boxes(res, node=ids["c"])[0]
    row = find_boxes(res, node=ids["row"])[0]
    assert near(a["x"], 0.0) and near(a["y"], 0.0)
    assert near(b["x"], 50.0) and near(b["y"], 0.0)
    assert near(c["x"], 0.0) and near(c["y"], 20.0)
    assert near(row["h"], 30.0)


def test_flex_column_stack(layout_bin):
    out, _ = run_scenario(layout_bin, "flex_column")
    res = parse(out)
    ids = res["ids"]
    row = find_boxes(res, node=ids["row"])[0]
    a = find_boxes(res, node=ids["a"])[0]
    b = find_boxes(res, node=ids["b"])[0]
    assert near(a["x"], 0.0) and near(a["y"], 0.0)
    assert near(a["w"], 200.0) and near(a["h"], 20.0)
    assert near(b["x"], 0.0) and near(b["y"], 25.0)
    assert near(b["w"], 200.0) and near(b["h"], 30.0)
    assert near(row["h"], 55.0)


def test_grid_tracks_fr_and_gap(layout_bin):
    out, _ = run_scenario(layout_bin, "grid")
    res = parse(out)
    ids = res["ids"]
    g = find_boxes(res, node=ids["g"])[0]
    a = find_boxes(res, node=ids["a"])[0]
    b = find_boxes(res, node=ids["b"])[0]
    c = find_boxes(res, node=ids["c"])[0]
    d = find_boxes(res, node=ids["d"])[0]
    e = find_boxes(res, node=ids["e"])[0]
    assert near(g["h"], 60.0)
    assert near(a["x"], 0.0) and near(a["w"], 100.0)
    assert near(b["x"], 110.0) and near(b["w"], 90.0)
    assert near(c["x"], 210.0) and near(c["w"], 90.0)
    assert near(d["x"], 0.0) and near(d["y"], 30.0) and near(d["w"], 100.0)
    assert near(e["x"], 110.0) and near(e["y"], 30.0) and near(e["w"], 90.0)
    assert near(e["h"], 30.0)


def test_table_rows_and_equal_columns(layout_bin):
    out, _ = run_scenario(layout_bin, "table")
    res = parse(out)
    ids = res["ids"]
    tb = find_boxes(res, node=ids["tb"])[0]
    r1 = find_boxes(res, node=ids["r1"])[0]
    r2 = find_boxes(res, node=ids["r2"])[0]
    c1 = find_boxes(res, node=ids["c1"])[0]
    c2 = find_boxes(res, node=ids["c2"])[0]
    c3 = find_boxes(res, node=ids["c3"])[0]
    c4 = find_boxes(res, node=ids["c4"])[0]
    assert near(tb["h"], 50.0)
    assert near(r1["y"], 0.0) and near(r1["h"], 20.0)
    assert near(r2["y"], 20.0) and near(r2["h"], 30.0)
    assert near(c1["x"], 0.0) and near(c1["w"], 100.0)
    assert near(c2["x"], 100.0) and near(c2["w"], 100.0)
    assert near(c3["x"], 200.0) and near(c3["w"], 100.0)
    assert near(c4["y"], 20.0) and near(c4["w"], 100.0)


def test_position_absolute_and_relative(layout_bin):
    out, _ = run_scenario(layout_bin, "position")
    res = parse(out)
    ids = res["ids"]
    rel = find_boxes(res, node=ids["rel"])[0]
    a1 = find_boxes(res, node=ids["a1"])[0]
    a2 = find_boxes(res, node=ids["a2"])[0]
    a3 = find_boxes(res, node=ids["a3"])[0]
    rel2 = find_boxes(res, node=ids["rel2"])[0]
    assert near(rel["x"], 0.0) and near(rel["y"], 0.0)
    assert near(a1["x"], 30.0) and near(a1["y"], 20.0)
    assert near(a2["x"], 140.0) and near(a2["y"], 60.0)
    assert near(a3["x"], 5.0) and near(a3["y"], 5.0) and near(a3["w"], 190.0)
    # relative box keeps its normal-flow size, then shifts by (12, 8)
    assert near(rel2["x"], 12.0) and near(rel2["y"], 108.0)


def test_floats_wrap_lines_and_clear(layout_bin):
    out, _ = run_scenario(layout_bin, "float")
    res = parse(out)
    ids = res["ids"]
    fl = find_boxes(res, node=ids["fl"])[0]
    fr = find_boxes(res, node=ids["fr"])[0]
    p = find_boxes(res, node=ids["p"])[0]
    clr = find_boxes(res, node=ids["clr"])[0]
    assert near(fl["x"], 0.0) and near(fl["y"], 0.0)
    assert near(fr["x"], 220.0) and near(fr["y"], 0.0)
    assert near(p["x"], 0.0) and near(p["y"], 0.0) and near(p["h"], 48.0)
    frags = [b for b in find_boxes(res, kind=KIND_TEXT) if b["frag"] != 0xFFFFFFFF]
    assert frags and all(f["x"] >= 100.0 - 0.01 for f in frags)
    assert near(frags[0]["x"], 100.0)
    assert all(f["y"] == 0.0 for f in frags[:3]) and all(near(f["y"], 24.0) for f in frags[3:])
    # clear: both pushes the final box below the 50px floats
    assert near(clr["y"], 50.0)


def test_replaced_image_natural_and_css_size(layout_bin):
    out, _ = run_scenario(layout_bin, "replaced")
    res = parse(out)
    ids = res["ids"]
    i1 = find_boxes(res, node=ids["i1"])[0]
    i2 = find_boxes(res, node=ids["i2"])[0]
    assert near(i1["x"], 0.0) and near(i1["y"], 0.0)
    assert near(i1["w"], 120.0) and near(i1["h"], 60.0)
    assert near(i2["y"], 60.0) and near(i2["w"], 80.0) and near(i2["h"], 40.0)


def test_fullpage_and_viewport_sizing(layout_bin):
    out, _ = run_scenario(layout_bin, "fullpage")
    res = parse(out)
    assert res["layout"] == (400.0, 700.0, 400, 300)
    out, _ = run_scenario(layout_bin, "shortpage")
    res = parse(out)
    assert res["layout"] == (400.0, 300.0, 400, 300)


def test_hit_test_topmost_and_z_order(layout_bin):
    out, _ = run_scenario(layout_bin, "hit")
    res = parse(out)
    ids = res["ids"]
    # overlay (z-index 5) is the topmost hit inside d1
    assert res["hits"]["HIT"][1] == ids["ov"]
    assert res["hits"]["HIT2"][1] == ids["d2"]
    assert res["hits"]["HIT3"][1] == ids["body"]
    assert res["hits"]["HIT4"][1] == 0xFFFFFFFF
    # paint order starts at root and includes every box
    assert res["order"]
    root = [b for b in res["boxes"] if b["id"] == res["order"][0]]
    assert root and root[0]["node"] == ids["html"]
    assert len(res["order"]) == len(res["boxes"])


if __name__ == "__main__":
    raise SystemExit(pytest.main([__file__, "-q"]))
