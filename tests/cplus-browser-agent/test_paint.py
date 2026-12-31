"""Pixel-level tests for the cplus-browser-agent paint module (Wave 1, W1-7).

Builds a standalone C+ harness from the real `src/paint/cb_paint.cp` plus the
frozen `cb_*` contract headers, linking small reference stubs for dom, CSS
style getters, fonts and the raster canvas. Each scenario builds a small
fixture page, renders it through `cb_paint_render_page` (or the split
`cb_paint_build` + `cb_paint_render` pair) and asserts concrete pixel colours
at coordinates. Zero external network; the C+ compiler is resolved from
`$CPLUS`, the SDK under `~/.capy/work`, or `c+` on PATH.
"""
from __future__ import annotations

import os
import shutil
import struct
import subprocess
from pathlib import Path

import pytest

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
APP = ROOT / "apps" / "cplus-browser-agent"
SRC = APP / "src"
PAINT_SRC = SRC / "paint" / "cb_paint.cp"
BASE_SRC = SRC / "base" / "cb_base.cp"

HARNESS_SOURCE_BODY = r"""
/* Standalone harness for tests/cplus-browser-agent/test_paint.py.
 * Links the real cb_paint.cp with minimal reference stubs for dom/css/fonts/raster.
 * Each scenario builds a small page, renders it and dumps raw RGBA. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdint.h>
#include <stddef.h>

#include "@@CB_PAINT_HP@@"

/* ------------------------------------------------------------------ */
/* Test dom                                                            */
/* ------------------------------------------------------------------ */

typedef struct TAttr {
    uint32_t node;
    char name[32];
    char value[128];
} TAttr;

#define T_MAX_ATTRS 64
static TAttr g_attrs[T_MAX_ATTRS];
static int g_attr_count = 0;

static CbDom *g_dom_p = 0;

static void t_dom_init(CbDom *d) {
    CbIntern *in = &d->intern;
    in->init(1024);
    g_dom_p = d;
    d->node_capacity = 64;
    d->nodes = (CbNode *)calloc(64, sizeof(CbNode));
    d->node_count = 1;
    d->attrs = 0;
    d->attr_capacity = 0;
    d->attr_count = 0;
    d->root = 0;
    d->source_url = "";
    d->parsing = 0;
}

CbIntern *cb_dom_intern(CbDom *dom) { return &dom->intern; }

uint32_t t_dom_element(CbDom *d, uint32_t parent, const char *tag) {
    CbIntern *in = &d->intern;
    uint32_t id = d->node_count++;
    CbNode *n = &d->nodes[id];
    n->type = CB_NT_ELEMENT;
    n->flags = 0;
    n->parent = parent;
    n->first_child = 0;
    n->last_child = 0;
    n->next = 0;
    n->prev = 0;
    n->tag = in->get(tag);
    n->ns = 0;
    n->attr_offset = 0;
    n->attr_count = 0;
    n->text = 0;
    n->child_count = 0;
    if (parent != 0) {
        if (d->nodes[parent].last_child == 0) d->nodes[parent].first_child = id;
        else d->nodes[d->nodes[parent].last_child].next = id;
        d->nodes[parent].last_child = id;
        d->nodes[parent].child_count++;
    }
    return id;
}

uint32_t t_dom_text(CbDom *d, uint32_t parent, const char *text) {
    CbIntern *in = &d->intern;
    uint32_t id = d->node_count++;
    CbNode *n = &d->nodes[id];
    n->type = CB_NT_TEXT;
    n->parent = parent;
    n->tag = 0;
    n->text = in->get(text);
    if (parent != 0) {
        if (d->nodes[parent].last_child == 0) d->nodes[parent].first_child = id;
        else d->nodes[d->nodes[parent].last_child].next = id;
        d->nodes[parent].last_child = id;
        d->nodes[parent].child_count++;
    }
    return id;
}

void t_dom_attr(uint32_t node, const char *name, const char *value) {
    TAttr *ta = &g_attrs[g_attr_count++];
    CbAttr *a;
    if (!g_dom_p) return;
    if (!g_dom_p->attrs) {
        g_dom_p->attrs = (CbAttr *)calloc(T_MAX_ATTRS, sizeof(CbAttr));
        g_dom_p->attr_capacity = T_MAX_ATTRS;
        g_dom_p->attr_count = 0;
    }
    if (g_dom_p->attr_count >= T_MAX_ATTRS) return;
    ta->node = node;
    strncpy(ta->name, name, 31);
    ta->name[31] = 0;
    strncpy(ta->value, value, 127);
    ta->value[127] = 0;
    a = &g_dom_p->attrs[g_dom_p->attr_count];
    a->name = g_dom_p->intern.get(name);
    a->value = g_dom_p->intern.get(value);
    a->ns = 0;
    if (g_dom_p->nodes[node].attr_count == 0)
        g_dom_p->nodes[node].attr_offset = g_dom_p->attr_count;
    g_dom_p->nodes[node].attr_count++;
    g_dom_p->attr_count++;
}

const char *cb_dom_text(const CbDom *dom, uint32_t node) {
    CbIntern *in = &dom->intern;
    if (!dom || node >= dom->node_count) return "";
    return in->str(dom->nodes[node].text);
}

const char *cb_dom_tag(const CbDom *dom, uint32_t node) {
    CbIntern *in = &dom->intern;
    if (!dom || node >= dom->node_count) return "";
    return in->str(dom->nodes[node].tag);
}

const char *cb_dom_attr(const CbDom *dom, uint32_t node, const char *name) {
    int i;
    (void)dom;
    for (i = 0; i < g_attr_count; i++) {
        if (g_attrs[i].node == node && strcmp(g_attrs[i].name, name) == 0) return g_attrs[i].value;
    }
    return "";
}

/* ------------------------------------------------------------------ */
/* Style table stub                                                    */
/* ------------------------------------------------------------------ */

typedef struct TStyleEntry {
    uint32_t node;
    char prop[40];
    char val[160];
} TStyleEntry;

struct CbStyleTable {
    TStyleEntry e[512];
    int n;
    CbIntern *intern;
};

int cb_style_table_init(CbStyleTable *table, const CbDom *dom) {
    table->n = 0;
    table->intern = (CbIntern *)&dom->intern;
    return 0;
}

void cb_style_table_drop(CbStyleTable *table) { (void)table; }

void t_set(CbStyleTable *t, uint32_t node, const char *prop, const char *val) {
    int i;
    for (i = 0; i < t->n; i++) {
        if (t->e[i].node == node && strcmp(t->e[i].prop, prop) == 0) {
            strncpy(t->e[i].val, val, 159);
            t->e[i].val[159] = 0;
            return;
        }
    }
    t->e[t->n].node = node;
    strncpy(t->e[t->n].prop, prop, 39);
    t->e[t->n].prop[39] = 0;
    strncpy(t->e[t->n].val, val, 159);
    t->e[t->n].val[159] = 0;
    t->n++;
}

static const char *t_find(CbStyleTable *t, uint32_t node, const char *prop) {
    int i;
    for (i = 0; i < t->n; i++) {
        if (t->e[i].node == node && strcmp(t->e[i].prop, prop) == 0) return t->e[i].val;
    }
    return "";
}

static float t_parse_len_raw(const char *v) {
    const char *p = v;
    double val = 0.0;
    int neg = 0;
    int digits = 0;
    double scale = 1.0;
    while (*p == ' ' || *p == '\t') p++;
    if (*p == '-') { neg = 1; p++; }
    while (*p >= '0' && *p <= '9') { val = val * 10.0 + (*p - '0'); p++; digits++; }
    if (*p == '.') {
        p++;
        while (*p >= '0' && *p <= '9') { val = val * 10.0 + (*p - '0'); scale *= 10.0; p++; digits++; }
    }
    if (digits == 0) return 0.0f;
    val /= scale;
    if (neg) val = -val;
    return (float)val;
}

static int t_hex(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static CbColor t_parse_color(const char *v) {
    CbColor c;
    const char *p = v;
    while (*p == ' ' || *p == '\t') p++;
    c.r = 0; c.g = 0; c.b = 0; c.a = 1;
    if (*p == '#') {
        int n = (int)strlen(p + 1);
        if (n >= 6) {
            c.r = (float)(t_hex(p[1]) * 16 + t_hex(p[2])) / 255.0f;
            c.g = (float)(t_hex(p[3]) * 16 + t_hex(p[4])) / 255.0f;
            c.b = (float)(t_hex(p[5]) * 16 + t_hex(p[6])) / 255.0f;
            if (n >= 8) c.a = (float)(t_hex(p[7]) * 16 + t_hex(p[8])) / 255.0f;
        } else if (n == 3) {
            c.r = (float)(t_hex(p[1]) * 17) / 255.0f;
            c.g = (float)(t_hex(p[2]) * 17) / 255.0f;
            c.b = (float)(t_hex(p[3]) * 17) / 255.0f;
        }
        return c;
    }
    if (strncmp(p, "rgb", 3) == 0) {
        const char *q = strchr(p, '(');
        int vals[4] = {0, 0, 0, 255};
        int i = 0;
        if (q) {
            q++;
            while (*q && i < 4) {
                const char *start = q;
                double fv = 0.0;
                int digits = 0;
                int dot = 0;
                double scale = 1.0;
                while (*q == ' ' || *q == ',') q++;
                start = q;
                while ((*q >= '0' && *q <= '9') || *q == '.') {
                    if (*q == '.') { dot = 1; q++; continue; }
                    fv = fv * 10.0 + (*q - '0');
                    if (dot) scale *= 10.0;
                    q++;
                    digits++;
                }
                if (digits == 0) break;
                fv /= scale;
                if (i == 3) vals[3] = (int)(fv * 255.0 + 0.5);
                else vals[i] = (int)(fv + 0.5);
                i++;
                if (*q == ')') break;
                if (*q == ',') q++;
            }
        }
        c.r = (float)vals[0] / 255.0f;
        c.g = (float)vals[1] / 255.0f;
        c.b = (float)vals[2] / 255.0f;
        c.a = (float)vals[3] / 255.0f;
        return c;
    }
    if (strcmp(p, "red") == 0) { c.r = 1; return c; }
    if (strcmp(p, "green") == 0) { c.g = 0.502f; return c; }
    if (strcmp(p, "blue") == 0) { c.b = 1; return c; }
    if (strcmp(p, "black") == 0) { return c; }
    if (strcmp(p, "white") == 0) { c.r = 1; c.g = 1; c.b = 1; return c; }
    if (strcmp(p, "yellow") == 0) { c.r = 1; c.g = 1; return c; }
    if (strcmp(p, "transparent") == 0) { c.a = 0; return c; }
    return c;
}

int cb_style_has(const CbStyleTable *table, uint32_t node, uint32_t prop) {
    CbIntern *inp = table->intern;
    TStyleEntry *t = (TStyleEntry *)table->e;
    const char *name = inp->str(prop);
    int i;
    for (i = 0; i < table->n; i++) {
        if (t[i].node == node && strcmp(t[i].prop, name) == 0) return 1;
    }
    return 0;
}

uint32_t cb_style_keyword(const CbStyleTable *table, uint32_t node, uint32_t prop) {
    CbIntern *inp = table->intern;
    TStyleEntry *t = (TStyleEntry *)table->e;
    const char *name = inp->str(prop);
    char word[48];
    int i, w = 0;
    for (i = 0; i < table->n; i++) {
        if (t[i].node == node && strcmp(t[i].prop, name) == 0) {
            const char *p = t[i].val;
            while (*p == ' ' || *p == '\t') p++;
            while (*p && *p != ' ' && *p != '\t' && w < 47) word[w++] = *p++;
            word[w] = 0;
            if (w > 0) return inp->get(word);
            return 0;
        }
    }
    return 0;
}

int cb_style_keyword_is(const CbStyleTable *table, uint32_t node, uint32_t prop,
                        const char *keyword) {
    CbIntern *inp = table->intern;
    uint32_t id = cb_style_keyword(table, node, prop);
    if (!id) return 0;
    return strcmp(inp->str(id), keyword) == 0;
}

float cb_style_len(const CbStyleTable *table, uint32_t node, uint32_t prop, float pct_base,
                   float fallback) {
    CbIntern *inp = table->intern;
    const char *v = t_find((CbStyleTable *)table, node,
                           inp->str(prop));
    if (!v || !v[0]) return fallback;
    (void)pct_base;
    return t_parse_len_raw(v);
}

int cb_style_number(const CbStyleTable *table, uint32_t node, uint32_t prop, float fallback_num,
                    float *out) {
    CbIntern *inp = table->intern;
    const char *v = t_find((CbStyleTable *)table, node,
                           inp->str(prop));
    if (!v || !v[0]) return 0;
    *out = t_parse_len_raw(v);
    (void)fallback_num;
    return 1;
}

int cb_style_color(const CbStyleTable *table, uint32_t node, uint32_t prop, CbColor *out) {
    CbIntern *inp = table->intern;
    const char *v = t_find((CbStyleTable *)table, node,
                           inp->str(prop));
    if (!v || !v[0]) return 0;
    *out = t_parse_color(v);
    return 1;
}

const char *cb_style_raw(const CbStyleTable *table, uint32_t node, uint32_t prop) {
    CbIntern *inp = table->intern;
    const char *name = inp->str(prop);
    int i;
    for (i = 0; i < table->n; i++) {
        if (table->e[i].node == node && strcmp(table->e[i].prop, name) == 0)
            return table->e[i].val;
    }
    return "";
}

int cb_style_display_none(const CbStyleTable *table, uint32_t node) {
    CbIntern *inp = table->intern;
    const char *v = t_find((CbStyleTable *)table, node,
                           inp->str(inp->get("display")));
    return strcmp(v, "none") == 0;
}

int cb_style_visible(const CbStyleTable *table, uint32_t node) {
    (void)table;
    (void)node;
    return 1;
}

/* ------------------------------------------------------------------ */
/* Layout helpers                                                      */
/* ------------------------------------------------------------------ */

const CbBox *cb_layout_box(const CbLayout *layout, uint32_t box_index) {
    if (!layout || box_index >= layout->box_count) return &layout->boxes[0];
    return &layout->boxes[box_index];
}

float cb_layout_full_height(const CbLayout *layout) {
    if (!layout) return 0.0f;
    return layout->full_height;
}

void t_box(CbLayout *l, uint32_t idx, uint32_t type, uint32_t node, uint32_t parent,
           float x, float y, float w, float h) {
    uint32_t ai = idx + 1;
    uint32_t ap = parent + 1;
    CbBox *b = &l->boxes[ai];
    b->type = type;
    b->flags = 0;
    b->node = node;
    b->parent = ap;
    b->first_child = 0;
    b->last_child = 0;
    b->next_sibling = 0;
    b->prev_sibling = 0;
    b->child_count = 0;
    b->rect = cb_rect_make(x, y, w, h);
    b->content = b->rect;
    b->margin.top = 0; b->margin.right = 0; b->margin.bottom = 0; b->margin.left = 0;
    b->border.top = 0; b->border.right = 0; b->border.bottom = 0; b->border.left = 0;
    b->padding.top = 0; b->padding.right = 0; b->padding.bottom = 0; b->padding.left = 0;
    b->scroll_height = h;
    b->text_run_offset = 0;
    b->text_run_count = 0;
    if (idx + 2 > l->box_count) l->box_count = idx + 2;
    if (idx > 0) {
        CbBox *pb = &l->boxes[ap];
        if (pb->last_child == 0) pb->first_child = ai;
        else l->boxes[pb->last_child].next_sibling = ai;
        l->boxes[ai].prev_sibling = pb->last_child;
        pb->last_child = ai;
        pb->child_count++;
    }
}

void t_layout_init(CbLayout *l) {
    l->boxes = (CbBox *)calloc(32, sizeof(CbBox));
    l->box_count = 0;
    l->box_capacity = 32;
    l->root = 1;
    l->runs = (CbTextRun *)calloc(16, sizeof(CbTextRun));
    l->run_count = 0;
    l->run_capacity = 16;
    l->node_box = (uint32_t *)calloc(64, sizeof(uint32_t));
    l->node_box_count = 64;
    l->page_width = 200.0f;
    l->page_height = 200.0f;
    l->full_height = 200.0f;
    l->viewport.width = 100.0f;
    l->viewport.height = 100.0f;
    l->viewport.dpr = 1.0f;
}

/* ------------------------------------------------------------------ */
/* Raster stubs                                                        */
/* ------------------------------------------------------------------ */

int cb_canvas_init(CbCanvas *canvas, uint32_t width, uint32_t height) {
    canvas->pixels = (uint8_t *)calloc((size_t)width * (size_t)height, 4);
    if (!canvas->pixels) return -1;
    canvas->width = width;
    canvas->height = height;
    canvas->stride = width * 4;
    canvas->owns = 1;
    return 0;
}

void cb_canvas_drop(CbCanvas *canvas) {
    if (canvas->pixels && canvas->owns) free(canvas->pixels);
    canvas->pixels = (uint8_t *)calloc(1, 1);
    canvas->width = 0;
    canvas->height = 0;
    canvas->stride = 0;
    canvas->owns = 0;
}

void cb_canvas_clear(CbCanvas *canvas, CbColor color) {
    uint32_t x, y;
    for (y = 0; y < canvas->height; y++) {
        for (x = 0; x < canvas->width; x++) cb_canvas_set(canvas, (int)x, (int)y, color);
    }
}

CbColor cb_canvas_get(const CbCanvas *canvas, int x, int y) {
    CbColor c;
    const uint8_t *p;
    c.r = 0; c.g = 0; c.b = 0; c.a = 0;
    if (!canvas || x < 0 || y < 0 || (uint32_t)x >= canvas->width || (uint32_t)y >= canvas->height)
        return c;
    p = canvas->pixels + (size_t)y * canvas->stride + (size_t)x * 4;
    c.r = (float)p[0] / 255.0f;
    c.g = (float)p[1] / 255.0f;
    c.b = (float)p[2] / 255.0f;
    c.a = (float)p[3] / 255.0f;
    return c;
}

void cb_canvas_set(CbCanvas *canvas, int x, int y, CbColor color) {
    uint8_t *p;
    if (!canvas || x < 0 || y < 0 || (uint32_t)x >= canvas->width || (uint32_t)y >= canvas->height)
        return;
    p = canvas->pixels + (size_t)y * canvas->stride + (size_t)x * 4;
    p[0] = (uint8_t)(color.r * 255.0f + 0.5f);
    p[1] = (uint8_t)(color.g * 255.0f + 0.5f);
    p[2] = (uint8_t)(color.b * 255.0f + 0.5f);
    p[3] = (uint8_t)(color.a * 255.0f + 0.5f);
}

static void t_blend(CbCanvas *canvas, int x, int y, CbColor src) {
    CbColor dst = cb_canvas_get(canvas, x, y);
    CbColor out;
    float sa = src.a;
    float da = dst.a;
    float oa;
    if (sa <= 0.0f) return;
    oa = sa + da * (1.0f - sa);
    if (oa <= 0.00001f) {
        out.r = 0; out.g = 0; out.b = 0; out.a = 0;
    } else {
        out.r = (src.r * sa + dst.r * da * (1.0f - sa)) / oa;
        out.g = (src.g * sa + dst.g * da * (1.0f - sa)) / oa;
        out.b = (src.b * sa + dst.b * da * (1.0f - sa)) / oa;
        out.a = oa;
    }
    cb_canvas_set(canvas, x, y, out);
}

void cb_canvas_fill_rect(CbCanvas *canvas, const CbRect *rect, CbColor color, CbBlendMode mode) {
    int x0, y0, x1, y1, x, y;
    (void)mode;
    if (!canvas || !rect) return;
    x0 = (int)floorf(rect->x);
    y0 = (int)floorf(rect->y);
    x1 = (int)ceilf(rect->x + rect->w);
    y1 = (int)ceilf(rect->y + rect->h);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > (int)canvas->width) x1 = (int)canvas->width;
    if (y1 > (int)canvas->height) y1 = (int)canvas->height;
    for (y = y0; y < y1; y++) {
        float cy = (float)y + 0.5f;
        if (cy < rect->y || cy >= rect->y + rect->h) continue;
        for (x = x0; x < x1; x++) {
            float cx = (float)x + 0.5f;
            if (cx < rect->x || cx >= rect->x + rect->w) continue;
            t_blend(canvas, x, y, color);
        }
    }
}

void cb_canvas_fill_round_rect(CbCanvas *canvas, const CbRect *rect, const float radius[4],
                               CbColor color, CbBlendMode mode) {
    (void)radius;
    cb_canvas_fill_rect(canvas, rect, color, mode);
}

static int t_path_push_verb(CbPath *path, uint8_t verb) {
    if (path->verb_count >= path->verb_capacity) {
        uint32_t ncap = path->verb_capacity ? path->verb_capacity * 2 : 32;
        uint8_t *grown = (uint8_t *)realloc(path->verbs, ncap);
        if (!grown) return -1;
        path->verbs = grown;
        path->verb_capacity = ncap;
    }
    path->verbs[path->verb_count++] = verb;
    return 0;
}

static int t_path_push_point(CbPath *path, float x, float y) {
    if (path->point_count >= path->point_capacity) {
        uint32_t ncap = path->point_capacity ? path->point_capacity * 2 : 64;
        CbPoint *grown = (CbPoint *)realloc(path->points, (size_t)ncap * sizeof(CbPoint));
        if (!grown) return -1;
        path->points = grown;
        path->point_capacity = ncap;
    }
    path->points[path->point_count].x = x;
    path->points[path->point_count].y = y;
    path->point_count++;
    return 0;
}

void cb_path_init(CbPath *path) {
    path->verbs = (uint8_t *)calloc(8, 1);
    path->verb_count = 0;
    path->verb_capacity = 8;
    path->points = (CbPoint *)calloc(16, sizeof(CbPoint));
    path->point_count = 0;
    path->point_capacity = 16;
}

void cb_path_drop(CbPath *path) {
    if (path->verbs) free(path->verbs);
    if (path->points) free(path->points);
    path->verbs = (uint8_t *)calloc(1, 1);
    path->points = (CbPoint *)calloc(1, sizeof(CbPoint));
    path->verb_count = 0;
    path->point_count = 0;
}

void cb_path_clear(CbPath *path) {
    path->verb_count = 0;
    path->point_count = 0;
}

int cb_path_move_to(CbPath *path, float x, float y) {
    t_path_push_verb(path, CB_PATH_MOVE);
    return t_path_push_point(path, x, y);
}

int cb_path_line_to(CbPath *path, float x, float y) {
    t_path_push_verb(path, CB_PATH_LINE);
    return t_path_push_point(path, x, y);
}

int cb_path_quad_to(CbPath *path, float cx, float cy, float x, float y) {
    t_path_push_verb(path, CB_PATH_QUAD);
    t_path_push_point(path, cx, cy);
    return t_path_push_point(path, x, y);
}

int cb_path_cubic_to(CbPath *path, float c1x, float c1y, float c2x, float c2y, float x,
                     float y) {
    t_path_push_verb(path, CB_PATH_CUBIC);
    t_path_push_point(path, c1x, c1y);
    t_path_push_point(path, c2x, c2y);
    return t_path_push_point(path, x, y);
}

int cb_path_close(CbPath *path) {
    t_path_push_verb(path, CB_PATH_CLOSE);
    return 0;
}

int cb_path_rect(CbPath *path, const CbRect *rect) {
    cb_path_move_to(path, rect->x, rect->y);
    cb_path_line_to(path, rect->x + rect->w, rect->y);
    cb_path_line_to(path, rect->x + rect->w, rect->y + rect->h);
    cb_path_line_to(path, rect->x, rect->y + rect->h);
    return cb_path_close(path);
}

int cb_path_round_rect(CbPath *path, const CbRect *rect, float radius) {
    (void)radius;
    return cb_path_rect(path, rect);
}

typedef struct TEdge {
    float x0, y0, x1, y1;
} TEdge;

static void t_add_edge(TEdge *edges, int *count, float x0, float y0, float x1, float y1) {
    if (*count >= 8192) return;
    edges[*count].x0 = x0;
    edges[*count].y0 = y0;
    edges[*count].x1 = x1;
    edges[*count].y1 = y1;
    (*count)++;
}

void cb_canvas_fill_path(CbCanvas *canvas, const CbPath *path, CbColor color, const CbRect *clip,
                         CbBlendMode mode) {
    TEdge edges[8192];
    int edge_count = 0;
    uint32_t vi = 0;
    uint32_t pi = 0;
    float cx = 0.0f, cy = 0.0f;
    float sx = 0.0f, sy = 0.0f;
    float minx = 1e9f, miny = 1e9f, maxx = -1e9f, maxy = -1e9f;
    int y, x;
    float xs[512];
    (void)mode;
    if (!canvas || !path) return;
    while (vi < path->verb_count) {
        uint8_t verb = path->verbs[vi++];
        if (verb == CB_PATH_MOVE) {
            cx = path->points[pi].x; cy = path->points[pi].y; pi++;
            sx = cx; sy = cy;
        } else if (verb == CB_PATH_LINE) {
            float nx = path->points[pi].x, ny = path->points[pi].y; pi++;
            t_add_edge(edges, &edge_count, cx, cy, nx, ny);
            cx = nx; cy = ny;
        } else if (verb == CB_PATH_QUAD) {
            float qx = path->points[pi].x, qy = path->points[pi].y;
            float nx = path->points[pi + 1].x, ny = path->points[pi + 1].y;
            float px = cx, py = cy;
            int s;
            pi += 2;
            for (s = 1; s <= 8; s++) {
                float t = (float)s / 8.0f;
                float u = 1.0f - t;
                float bx = u * u * cx + 2.0f * u * t * qx + t * t * nx;
                float by = u * u * cy + 2.0f * u * t * qy + t * t * ny;
                t_add_edge(edges, &edge_count, px, py, bx, by);
                px = bx; py = by;
            }
            cx = nx; cy = ny;
        } else if (verb == CB_PATH_CUBIC) {
            float c1x = path->points[pi].x, c1y = path->points[pi].y;
            float c2x = path->points[pi + 1].x, c2y = path->points[pi + 1].y;
            float nx = path->points[pi + 2].x, ny = path->points[pi + 2].y;
            float px = cx, py = cy;
            int s;
            pi += 3;
            for (s = 1; s <= 12; s++) {
                float t = (float)s / 12.0f;
                float u = 1.0f - t;
                float bx = u * u * u * cx + 3.0f * u * u * t * c1x + 3.0f * u * t * t * c2x +
                           t * t * t * nx;
                float by = u * u * u * cy + 3.0f * u * u * t * c1y + 3.0f * u * t * t * c2y +
                           t * t * t * ny;
                t_add_edge(edges, &edge_count, px, py, bx, by);
                px = bx; py = by;
            }
            cx = nx; cy = ny;
        } else if (verb == CB_PATH_CLOSE) {
            t_add_edge(edges, &edge_count, cx, cy, sx, sy);
            cx = sx; cy = sy;
        }
    }
    {
        int i;
        for (i = 0; i < edge_count; i++) {
            if (edges[i].x0 < minx) minx = edges[i].x0;
            if (edges[i].x1 < minx) minx = edges[i].x1;
            if (edges[i].y0 < miny) miny = edges[i].y0;
            if (edges[i].y1 < miny) miny = edges[i].y1;
            if (edges[i].x0 > maxx) maxx = edges[i].x0;
            if (edges[i].x1 > maxx) maxx = edges[i].x1;
            if (edges[i].y0 > maxy) maxy = edges[i].y0;
            if (edges[i].y1 > maxy) maxy = edges[i].y1;
        }
    }
    if (clip) {
        if (minx < clip->x) minx = clip->x;
        if (miny < clip->y) miny = clip->y;
        if (maxx > clip->x + clip->w) maxx = clip->x + clip->w;
        if (maxy > clip->y + clip->h) maxy = clip->y + clip->h;
    }
    if (minx < 0) minx = 0;
    if (miny < 0) miny = 0;
    if (maxx > (float)canvas->width) maxx = (float)canvas->width;
    if (maxy > (float)canvas->height) maxy = (float)canvas->height;
    for (y = (int)floorf(miny); y < (int)ceilf(maxy); y++) {
        float yc = (float)y + 0.5f;
        int n = 0;
        int i;
        for (i = 0; i < edge_count; i++) {
            float y0 = edges[i].y0, y1 = edges[i].y1;
            float t;
            if ((y0 <= yc && y1 > yc) || (y1 <= yc && y0 > yc)) {
                t = (yc - y0) / (y1 - y0);
                if (n < 512) xs[n++] = edges[i].x0 + t * (edges[i].x1 - edges[i].x0);
            }
        }
        /* insertion sort intersections */
        for (i = 1; i < n; i++) {
            float v = xs[i];
            int j = i - 1;
            while (j >= 0 && xs[j] > v) {
                xs[j + 1] = xs[j];
                j--;
            }
            xs[j + 1] = v;
        }
        for (i = 0; i + 1 < n; i += 2) {
            int xa = (int)floorf(xs[i] - 0.5f) + 1;
            int xb = (int)ceilf(xs[i + 1] - 0.5f);
            if (xa < (int)floorf(minx)) xa = (int)floorf(minx);
            if (xb > (int)ceilf(maxx)) xb = (int)ceilf(maxx);
            for (x = xa; x < xb; x++) {
                if (clip) {
                    float px = (float)x + 0.5f;
                    float py = yc;
                    if (px < clip->x || px >= clip->x + clip->w || py < clip->y ||
                        py >= clip->y + clip->h)
                        continue;
                }
                t_blend(canvas, x, y, color);
            }
        }
    }
}

void cb_canvas_stroke_path(CbCanvas *canvas, const CbPath *path, const CbStrokeStyle *style,
                           const CbRect *clip, CbBlendMode mode) {
    (void)canvas; (void)path; (void)style; (void)clip; (void)mode;
}

void cb_canvas_draw_line(CbCanvas *canvas, float x0, float y0, float x1, float y1,
                         const CbStrokeStyle *style, CbBlendMode mode) {
    (void)canvas; (void)x0; (void)y0; (void)x1; (void)y1; (void)style; (void)mode;
}

void cb_canvas_blur(CbCanvas *canvas, const CbRect *rect, float sigma) {
    int rad = (int)ceilf(sigma);
    int x0 = 0, y0 = 0, x1 = (int)canvas->width, y1 = (int)canvas->height;
    uint8_t *tmp;
    int x, y, dx, dy;
    if (rad <= 0) return;
    if (rad > 8) rad = 8;
    if (rect) {
        x0 = (int)floorf(rect->x);
        y0 = (int)floorf(rect->y);
        x1 = (int)ceilf(rect->x + rect->w);
        y1 = (int)ceilf(rect->y + rect->h);
    }
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > (int)canvas->width) x1 = (int)canvas->width;
    if (y1 > (int)canvas->height) y1 = (int)canvas->height;
    tmp = (uint8_t *)calloc((size_t)canvas->width * canvas->height, 4);
    for (y = y0; y < y1; y++) {
        for (x = x0; x < x1; x++) {
            int sum[4] = {0, 0, 0, 0};
            int cnt = 0;
            for (dy = -rad; dy <= rad; dy++) {
                for (dx = -rad; dx <= rad; dx++) {
                    int sx = x + dx;
                    int sy = y + dy;
                    if (sx < 0 || sy < 0 || sx >= (int)canvas->width || sy >= (int)canvas->height)
                        continue;
                    {
                        const uint8_t *p = canvas->pixels + (size_t)sy * canvas->stride + sx * 4;
                        sum[0] += p[0]; sum[1] += p[1]; sum[2] += p[2]; sum[3] += p[3];
                        cnt++;
                    }
                }
            }
            if (cnt > 0) {
                uint8_t *q = tmp + (size_t)y * canvas->stride + x * 4;
                q[0] = (uint8_t)(sum[0] / cnt);
                q[1] = (uint8_t)(sum[1] / cnt);
                q[2] = (uint8_t)(sum[2] / cnt);
                q[3] = (uint8_t)(sum[3] / cnt);
            }
        }
    }
    for (y = y0; y < y1; y++) {
        for (x = x0; x < x1; x++) {
            memcpy(canvas->pixels + (size_t)y * canvas->stride + x * 4,
                   tmp + (size_t)y * canvas->stride + x * 4, 4);
        }
    }
    free(tmp);
}

void cb_canvas_apply_alpha(CbCanvas *canvas, const CbRect *rect, float factor) {
    (void)canvas; (void)rect; (void)factor;
}

int cb_canvas_draw_image(CbCanvas *dst, const CbImage *src, int dx, int dy, float opacity,
                         CbBlendMode mode) {
    (void)dst; (void)src; (void)dx; (void)dy; (void)opacity; (void)mode;
    return 0;
}

int cb_image_decode(const unsigned char *data, size_t len, CbImage *out, const char **err) {
    (void)data; (void)len; (void)out; (void)err;
    return -1;
}

void cb_image_free(CbImage *image) {
    if (!image) return;
    if (image->pixels && image->owns) free(image->pixels);
    image->pixels = (uint8_t *)calloc(1, 1);
    image->owns = 0;
    image->width = 0;
    image->height = 0;
}

int cb_image_resize(const CbImage *src, uint32_t width, uint32_t height, CbImage *dst) {
    (void)src; (void)width; (void)height; (void)dst;
    return -1;
}

int cb_image_encode_png(const CbCanvas *canvas, CbBuf *out) {
    (void)canvas; (void)out;
    return -1;
}

int cb_image_encode_jpeg(const CbCanvas *canvas, int quality, CbBuf *out) {
    (void)canvas; (void)quality; (void)out;
    return -1;
}

/* ------------------------------------------------------------------ */
/* Font stubs (rectangle glyphs per printable character)               */
/* ------------------------------------------------------------------ */

int cb_font_db_init(CbFontDb *db) {
    (void)db;
    return 0;
}

void cb_font_db_drop(CbFontDb *db) { (void)db; }

void cb_glyph_run_init(CbGlyphRun *run) {
    run->glyphs = (CbGlyph *)calloc(4, sizeof(CbGlyph));
    run->count = 0;
    run->capacity = 4;
    run->width = 0.0f;
    run->font = 0;
    run->size_px = 0.0f;
}

void cb_glyph_run_drop(CbGlyphRun *run) {
    if (run->glyphs) free(run->glyphs);
    run->glyphs = (CbGlyph *)calloc(1, sizeof(CbGlyph));
    run->count = 0;
    run->capacity = 0;
    run->width = 0.0f;
}

int cb_font_shape(CbFontDb *db, CbFontId id, const char *utf8, size_t len, float size_px,
                  CbGlyphRun *run) {
    size_t i;
    float adv = size_px * 0.6f;
    (void)db;
    if (len > run->capacity) {
        CbGlyph *grown = (CbGlyph *)realloc(run->glyphs, len * sizeof(CbGlyph));
        if (!grown) return -1;
        run->glyphs = grown;
        run->capacity = (uint32_t)len;
    }
    for (i = 0; i < len; i++) {
        CbGlyph *g = &run->glyphs[i];
        unsigned char ch = (unsigned char)utf8[i];
        g->glyph_id = ch == ' ' ? 0u : (uint32_t)ch;
        g->x = (float)i * adv;
        g->y = 0.0f;
        g->advance = adv;
        g->cluster = (uint32_t)i;
    }
    run->count = (uint32_t)len;
    run->width = (float)len * adv;
    run->font = id;
    run->size_px = size_px;
    return 0;
}

int cb_font_metrics(const CbFontDb *db, CbFontId id, float size_px, CbFontMetrics *out) {
    (void)db; (void)id;
    out->ascent = size_px * 0.8f;
    out->descent = size_px * 0.2f;
    out->line_gap = 0.0f;
    out->x_height = size_px * 0.5f;
    out->cap_height = size_px * 0.7f;
    out->underline_position = size_px * 0.1f;
    out->underline_thickness = size_px * 0.05f;
    out->strikeout_position = size_px * 0.3f;
    out->strikeout_thickness = size_px * 0.05f;
    return 0;
}

uint32_t cb_font_glyph_for(const CbFontDb *db, CbFontId id, uint32_t codepoint) {
    (void)db; (void)id;
    return codepoint == ' ' ? 0u : codepoint;
}

int cb_font_glyph_path(const CbFontDb *db, CbFontId id, uint32_t glyph_id, float size_px,
                       CbPath *out) {
    float x0, x1, top, bot;
    (void)db; (void)id;
    if (glyph_id == 0) return -1;
    x0 = size_px * 0.05f;
    x1 = size_px * 0.5f;
    top = -size_px * 0.7f;
    bot = 0.0f;
    cb_path_move_to(out, x0, top);
    cb_path_line_to(out, x1, top);
    cb_path_line_to(out, x1, bot);
    cb_path_line_to(out, x0, bot);
    cb_path_close(out);
    return 0;
}

int cb_font_glyph_metrics(const CbFontDb *db, CbFontId id, uint32_t glyph_id, float size_px,
                          CbGlyphMetrics *out) {
    (void)db; (void)id;
    out->glyph_id = glyph_id;
    out->advance = size_px * 0.6f;
    out->lsb = size_px * 0.05f;
    out->x0 = size_px * 0.05f;
    out->y0 = -size_px * 0.7f;
    out->x1 = size_px * 0.5f;
    out->y1 = 0.0f;
    return 0;
}

float cb_font_glyph_advance(const CbFontDb *db, CbFontId id, uint32_t glyph_id, float size_px) {
    (void)db; (void)id; (void)glyph_id;
    return size_px * 0.6f;
}

float cb_font_text_width(CbFontDb *db, CbFontId id, const char *utf8, size_t len, float size_px) {
    (void)db; (void)id; (void)utf8;
    return (float)len * size_px * 0.6f;
}

/* ------------------------------------------------------------------ */
/* Image loader fixture                                                */
/* ------------------------------------------------------------------ */

static CbImage t_make_image(void) {
    CbImage img;
    img.width = 2;
    img.height = 2;
    img.owns = 1;
    img.pixels = (uint8_t *)calloc(16, 1);
    /* TL red, TR green, BL blue, BR white */
    img.pixels[0] = 255; img.pixels[3] = 255;
    img.pixels[4] = 0; img.pixels[5] = 255; img.pixels[7] = 255;
    img.pixels[8] = 0; img.pixels[9] = 0; img.pixels[10] = 255; img.pixels[11] = 255;
    img.pixels[12] = 255; img.pixels[13] = 255; img.pixels[14] = 255; img.pixels[15] = 255;
    return img;
}

static int t_loader(void *ctx, const char *url, CbImage *out) {
    (void)ctx;
    if (strstr(url, "fake") != NULL) {
        *out = t_make_image();
        return 0;
    }
    return -1;
}

static void t_dump(const char *path, CbCanvas *c) {
    FILE *f = fopen(path, "wb");
    uint32_t hdr[2];
    if (!f) return;
    hdr[0] = c->width;
    hdr[1] = c->height;
    {
        size_t got = fwrite(hdr, sizeof(uint32_t), 2, f);
        size_t bytes = (size_t)c->stride * c->height;
        if (got == 2) {
            if (fwrite(c->pixels, 1, bytes, f) != bytes) got = 0;
        }
        (void)got;
    }
    fclose(f);
}

static void t_page_start(CbDom *dom, CbStyleTable *styles, uint32_t *root, uint32_t *html) {
    g_attr_count = 0;
    t_dom_init(dom);
    *root = t_dom_element(dom, 0, "#document");
    dom->root = *root;
    *html = t_dom_element(dom, *root, "html");
    cb_style_table_init(styles, dom);
}

int main(int argc, char **argv) {
    const char *scenario = argc > 1 ? argv[1] : "bg";
    const char *outpath = argc > 2 ? argv[2] : "/tmp/paint_out.bin";
    CbDom dom;
    CbStyleTable styles;
    CbLayout layout;
    CbFontDb fonts;
    CbFontDb *fonts_ptr = &fonts;
    CbCanvas canvas;
    CbPaintOpts opts;
    uint32_t root = 0, html = 0;
    uint32_t out_h = 0;

    memset(&canvas, 0, sizeof(canvas));
    memset(&fonts, 0, sizeof(fonts));
    t_layout_init(&layout);
    cb_paint_opts_default(&opts);
    opts.viewport = cb_rect_make(0.0f, 0.0f, 100.0f, 100.0f);

    if (strcmp(scenario, "bg") == 0) {
        uint32_t body, box;
        t_page_start(&dom, &styles, &root, &html);
        body = t_dom_element(&dom, html, "body");
        box = t_dom_element(&dom, body, "div");
        t_box(&layout, 0, CB_BOX_BLOCK, html, 0, 0, 0, 100, 80);
        t_box(&layout, 1, CB_BOX_BLOCK, body, 0, 0, 0, 100, 80);
        t_box(&layout, 2, CB_BOX_BLOCK, box, 1, 10, 10, 40, 30);
        t_set(&styles, 2, "background-color", "white");
        t_set(&styles, 3, "background-color", "white");
        t_set(&styles, 4, "background-color", "#ff0000");
        cb_paint_render_page(&canvas, &layout, &dom, &styles, fonts_ptr, &opts, 0, &out_h);
        t_dump(outpath, &canvas);
    } else if (strcmp(scenario, "border") == 0) {
        uint32_t body, box;
        t_page_start(&dom, &styles, &root, &html);
        body = t_dom_element(&dom, html, "body");
        box = t_dom_element(&dom, body, "div");
        t_box(&layout, 0, CB_BOX_BLOCK, html, 0, 0, 0, 100, 100);
        t_box(&layout, 1, CB_BOX_BLOCK, body, 0, 0, 0, 100, 100);
        t_box(&layout, 2, CB_BOX_BLOCK, box, 1, 10, 10, 60, 40);
        layout.boxes[3].border.top = 4; layout.boxes[3].border.right = 4;
        layout.boxes[3].border.bottom = 4; layout.boxes[3].border.left = 4;
        t_set(&styles, 2, "background-color", "white");
        t_set(&styles, 3, "background-color", "white");
        t_set(&styles, 4, "background-color", "#00ff00");
        t_set(&styles, 4, "border-top-style", "solid");
        t_set(&styles, 4, "border-right-style", "solid");
        t_set(&styles, 4, "border-bottom-style", "solid");
        t_set(&styles, 4, "border-left-style", "solid");
        t_set(&styles, 4, "border-top-color", "#0000ff");
        t_set(&styles, 4, "border-right-color", "#0000ff");
        t_set(&styles, 4, "border-bottom-color", "#0000ff");
        t_set(&styles, 4, "border-left-color", "#0000ff");
        cb_paint_render_page(&canvas, &layout, &dom, &styles, fonts_ptr, &opts, 0, &out_h);
        t_dump(outpath, &canvas);
    } else if (strcmp(scenario, "border_sides") == 0) {
        uint32_t box;
        t_page_start(&dom, &styles, &root, &html);
        box = t_dom_element(&dom, html, "div");
        t_box(&layout, 0, CB_BOX_BLOCK, html, 0, 0, 0, 100, 100);
        t_box(&layout, 1, CB_BOX_BLOCK, box, 0, 10, 10, 60, 40);
        layout.boxes[2].border.top = 5; layout.boxes[2].border.right = 5;
        layout.boxes[2].border.bottom = 5; layout.boxes[2].border.left = 5;
        t_set(&styles, 2, "background-color", "white");
        t_set(&styles, 3, "background-color", "white");
        t_set(&styles, 3, "border-top-style", "solid");
        t_set(&styles, 3, "border-right-style", "solid");
        t_set(&styles, 3, "border-bottom-style", "solid");
        t_set(&styles, 3, "border-left-style", "solid");
        t_set(&styles, 3, "border-top-color", "#ff0000");
        t_set(&styles, 3, "border-right-color", "#00ff00");
        t_set(&styles, 3, "border-bottom-color", "#0000ff");
        t_set(&styles, 3, "border-left-color", "#ffff00");
        cb_paint_render_page(&canvas, &layout, &dom, &styles, fonts_ptr, &opts, 0, &out_h);
        t_dump(outpath, &canvas);
    } else if (strcmp(scenario, "radius") == 0) {
        uint32_t box;
        t_page_start(&dom, &styles, &root, &html);
        box = t_dom_element(&dom, html, "div");
        t_box(&layout, 0, CB_BOX_BLOCK, html, 0, 0, 0, 100, 100);
        t_box(&layout, 1, CB_BOX_BLOCK, box, 0, 10, 10, 40, 40);
        t_set(&styles, 2, "background-color", "white");
        t_set(&styles, 3, "background-color", "#ff0000");
        t_set(&styles, 3, "border-radius", "15px");
        cb_paint_render_page(&canvas, &layout, &dom, &styles, fonts_ptr, &opts, 0, &out_h);
        t_dump(outpath, &canvas);
    } else if (strcmp(scenario, "text") == 0) {
        uint32_t box, tnode;
        uint32_t tr;
        t_page_start(&dom, &styles, &root, &html);
        box = t_dom_element(&dom, html, "p");
        tnode = t_dom_text(&dom, box, "AB");
        t_box(&layout, 0, CB_BOX_BLOCK, html, 0, 0, 0, 120, 60);
        t_box(&layout, 1, CB_BOX_BLOCK, box, 0, 0, 0, 120, 60);
        t_box(&layout, 2, CB_BOX_TEXT, tnode, 1, 10, 16, 40, 20);
        layout.boxes[3].text_run_offset = 0;
        layout.boxes[3].text_run_count = 1;
        tr = 0;
        layout.runs[tr].box = 3;
        layout.runs[tr].node = tnode;
        layout.runs[tr].text = 0;
        layout.runs[tr].x = 10.0f;
        layout.runs[tr].y = 30.0f;
        layout.runs[tr].width = 24.0f;
        layout.runs[tr].height = 20.0f;
        layout.runs[tr].baseline = 14.0f;
        layout.runs[tr].font = 1;
        layout.runs[tr].size_px = 20.0f;
        layout.runs[tr].color_prop_node = box;
        layout.run_count = 1;
        t_set(&styles, 2, "background-color", "white");
        t_set(&styles, 3, "color", "#000000");
        cb_paint_render_page(&canvas, &layout, &dom, &styles, fonts_ptr, &opts, 0, &out_h);
        t_dump(outpath, &canvas);
    } else if (strcmp(scenario, "opacity") == 0) {
        uint32_t box;
        t_page_start(&dom, &styles, &root, &html);
        box = t_dom_element(&dom, html, "div");
        t_box(&layout, 0, CB_BOX_BLOCK, html, 0, 0, 0, 100, 100);
        t_box(&layout, 1, CB_BOX_BLOCK, box, 0, 10, 10, 40, 40);
        t_set(&styles, 2, "background-color", "white");
        t_set(&styles, 3, "background-color", "#ff0000");
        t_set(&styles, 3, "opacity", "0.5");
        cb_paint_render_page(&canvas, &layout, &dom, &styles, fonts_ptr, &opts, 0, &out_h);
        t_dump(outpath, &canvas);
    } else if (strcmp(scenario, "clip") == 0) {
        uint32_t parent, child;
        t_page_start(&dom, &styles, &root, &html);
        parent = t_dom_element(&dom, html, "div");
        child = t_dom_element(&dom, parent, "div");
        t_box(&layout, 0, CB_BOX_BLOCK, html, 0, 0, 0, 100, 100);
        t_box(&layout, 1, CB_BOX_BLOCK, parent, 0, 10, 10, 40, 40);
        t_box(&layout, 2, CB_BOX_BLOCK, child, 1, 10, 10, 100, 100);
        t_set(&styles, 2, "background-color", "white");
        t_set(&styles, 3, "overflow", "hidden");
        t_set(&styles, 3, "background-color", "#00ff00");
        t_set(&styles, 4, "background-color", "#ff0000");
        cb_paint_render_page(&canvas, &layout, &dom, &styles, fonts_ptr, &opts, 0, &out_h);
        t_dump(outpath, &canvas);
    } else if (strcmp(scenario, "stack") == 0) {
        uint32_t a, b, c;
        t_page_start(&dom, &styles, &root, &html);
        a = t_dom_element(&dom, html, "div");
        b = t_dom_element(&dom, html, "div");
        c = t_dom_element(&dom, html, "div");
        t_box(&layout, 0, CB_BOX_BLOCK, html, 0, 0, 0, 100, 100);
        t_box(&layout, 1, CB_BOX_BLOCK, a, 0, 10, 10, 60, 60);
        t_box(&layout, 2, CB_BOX_BLOCK, c, 0, 20, 20, 60, 60);
        t_box(&layout, 3, CB_BOX_BLOCK, b, 0, 30, 30, 60, 60);
        t_set(&styles, 2, "background-color", "white");
        t_set(&styles, a, "background-color", "#0000ff");
        t_set(&styles, c, "background-color", "#00ff00");
        t_set(&styles, c, "position", "absolute");
        t_set(&styles, c, "z-index", "1");
        t_set(&styles, b, "background-color", "#ff0000");
        t_set(&styles, b, "position", "absolute");
        t_set(&styles, b, "z-index", "2");
        cb_paint_render_page(&canvas, &layout, &dom, &styles, fonts_ptr, &opts, 0, &out_h);
        t_dump(outpath, &canvas);
    } else if (strcmp(scenario, "zneg") == 0) {
        uint32_t flow, neg;
        t_page_start(&dom, &styles, &root, &html);
        flow = t_dom_element(&dom, html, "div");
        neg = t_dom_element(&dom, html, "div");
        t_box(&layout, 0, CB_BOX_BLOCK, html, 0, 0, 0, 100, 100);
        t_box(&layout, 1, CB_BOX_BLOCK, flow, 0, 10, 10, 60, 60);
        t_box(&layout, 2, CB_BOX_BLOCK, neg, 0, 10, 10, 60, 60);
        t_set(&styles, 2, "background-color", "white");
        t_set(&styles, 3, "background-color", "#0000ff");
        t_set(&styles, 4, "background-color", "#ff0000");
        t_set(&styles, 4, "position", "absolute");
        t_set(&styles, 4, "z-index", "-1");
        cb_paint_render_page(&canvas, &layout, &dom, &styles, fonts_ptr, &opts, 0, &out_h);
        t_dump(outpath, &canvas);
    } else if (strcmp(scenario, "shadow") == 0) {
        uint32_t box;
        t_page_start(&dom, &styles, &root, &html);
        box = t_dom_element(&dom, html, "div");
        t_box(&layout, 0, CB_BOX_BLOCK, html, 0, 0, 0, 100, 100);
        t_box(&layout, 1, CB_BOX_BLOCK, box, 0, 30, 30, 40, 40);
        t_set(&styles, 2, "background-color", "white");
        t_set(&styles, 3, "background-color", "#ffffff");
        t_set(&styles, 3, "box-shadow", "10px 10px 0px #000000");
        cb_paint_render_page(&canvas, &layout, &dom, &styles, fonts_ptr, &opts, 0, &out_h);
        t_dump(outpath, &canvas);
    } else if (strcmp(scenario, "image") == 0) {
        uint32_t img;
        t_page_start(&dom, &styles, &root, &html);
        img = t_dom_element(&dom, html, "img");
        t_dom_attr(img, "src", "fake://pic");
        t_box(&layout, 0, CB_BOX_BLOCK, html, 0, 0, 0, 100, 100);
        t_box(&layout, 1, CB_BOX_IMAGE, img, 0, 10, 10, 40, 40);
        t_set(&styles, 2, "background-color", "white");
        {
            CbDisplayList dl;
            CbPaintOpts o = opts;
            CbFontDb *fp_img = &fonts;
            cb_display_list_init(&dl);
            cb_canvas_init(&canvas, 100, 100);
            cb_paint_build(&dl, &layout, &dom, &styles, fp_img, &o, t_loader, NULL);
            cb_paint_render(&canvas, &dl, &o);
            cb_display_list_drop(&dl);
        }
        t_dump(outpath, &canvas);
    } else if (strcmp(scenario, "bgimage") == 0) {
        uint32_t box;
        t_page_start(&dom, &styles, &root, &html);
        box = t_dom_element(&dom, html, "div");
        t_box(&layout, 0, CB_BOX_BLOCK, html, 0, 0, 0, 100, 100);
        t_box(&layout, 1, CB_BOX_BLOCK, box, 0, 10, 10, 40, 40);
        t_set(&styles, 2, "background-color", "white");
        t_set(&styles, 3, "background-color", "white");
        t_set(&styles, 3, "background-image", "url(fake://bg)");
        {
            CbDisplayList dl;
            CbPaintOpts o = opts;
            CbFontDb *fp_bg = &fonts;
            cb_display_list_init(&dl);
            cb_canvas_init(&canvas, 100, 100);
            cb_paint_build(&dl, &layout, &dom, &styles, fp_bg, &o, t_loader, NULL);
            cb_paint_render(&canvas, &dl, &o);
            cb_display_list_drop(&dl);
        }
        t_dump(outpath, &canvas);
    } else if (strcmp(scenario, "scale") == 0) {
        uint32_t box;
        t_page_start(&dom, &styles, &root, &html);
        box = t_dom_element(&dom, html, "div");
        t_box(&layout, 0, CB_BOX_BLOCK, html, 0, 0, 0, 50, 50);
        t_box(&layout, 1, CB_BOX_BLOCK, box, 0, 10, 10, 20, 20);
        t_set(&styles, 2, "background-color", "white");
        t_set(&styles, 3, "background-color", "#ff0000");
        opts.viewport = cb_rect_make(0.0f, 0.0f, 50.0f, 50.0f);
        opts.scale = 2.0f;
        cb_paint_render_page(&canvas, &layout, &dom, &styles, fonts_ptr, &opts, 0, &out_h);
        t_dump(outpath, &canvas);
    } else if (strcmp(scenario, "fullpage") == 0) {
        uint32_t box;
        t_page_start(&dom, &styles, &root, &html);
        box = t_dom_element(&dom, html, "div");
        t_box(&layout, 0, CB_BOX_BLOCK, html, 0, 0, 0, 100, 200);
        t_box(&layout, 1, CB_BOX_BLOCK, box, 0, 10, 150, 20, 20);
        layout.full_height = 200.0f;
        t_set(&styles, 2, "background-color", "white");
        t_set(&styles, 3, "background-color", "#ff0000");
        opts.viewport = cb_rect_make(0.0f, 0.0f, 100.0f, 50.0f);
        cb_paint_render_page(&canvas, &layout, &dom, &styles, fonts_ptr, &opts, 1, &out_h);
        t_dump(outpath, &canvas);
    } else if (strcmp(scenario, "display_list") == 0) {
        uint32_t box, tnode;
        CbDisplayList dl;
        CbPaintOpts o = opts;
        int i;
        int rects = 0, borders = 0, texts = 0, clips = 0;
        t_page_start(&dom, &styles, &root, &html);
        box = t_dom_element(&dom, html, "div");
        tnode = t_dom_text(&dom, box, "Hi");
        t_box(&layout, 0, CB_BOX_BLOCK, html, 0, 0, 0, 100, 100);
        t_box(&layout, 1, CB_BOX_BLOCK, box, 0, 10, 10, 60, 40);
        layout.boxes[2].border.top = 2; layout.boxes[2].border.right = 2;
        layout.boxes[2].border.bottom = 2; layout.boxes[2].border.left = 2;
        t_box(&layout, 2, CB_BOX_TEXT, tnode, 1, 12, 12, 30, 16);
        layout.boxes[3].text_run_offset = 0;
        layout.boxes[3].text_run_count = 1;
        layout.runs[0].box = 3;
        layout.runs[0].node = tnode;
        layout.runs[0].x = 12.0f;
        layout.runs[0].y = 28.0f;
        layout.runs[0].width = 20.0f;
        layout.runs[0].height = 16.0f;
        layout.runs[0].baseline = 12.0f;
        layout.runs[0].font = 1;
        layout.runs[0].size_px = 16.0f;
        layout.runs[0].color_prop_node = box;
        layout.run_count = 1;
        t_set(&styles, 2, "background-color", "white");
        t_set(&styles, 3, "background-color", "#ff0000");
        t_set(&styles, 3, "border-top-style", "solid");
        t_set(&styles, 3, "border-right-style", "solid");
        t_set(&styles, 3, "border-bottom-style", "solid");
        t_set(&styles, 3, "border-left-style", "solid");
        t_set(&styles, 3, "border-top-color", "#000000");
        t_set(&styles, 3, "border-right-color", "#000000");
        t_set(&styles, 3, "border-bottom-color", "#000000");
        t_set(&styles, 3, "border-left-color", "#000000");
        t_set(&styles, 3, "overflow", "hidden");
        t_set(&styles, 3, "color", "#0000ff");
        cb_display_list_init(&dl);
        {
            CbFontDb *fp_dl = &fonts;
            cb_paint_build(&dl, &layout, &dom, &styles, fp_dl, &o, t_loader, NULL);
        }
        for (i = 0; i < (int)dl.op_count; i++) {
            if (dl.ops[i].kind == CB_PAINT_OP_RECT) rects++;
            else if (dl.ops[i].kind == CB_PAINT_OP_BORDER) borders++;
            else if (dl.ops[i].kind == CB_PAINT_OP_TEXT) texts++;
            else if (dl.ops[i].kind == CB_PAINT_OP_CLIP_PUSH) clips++;
        }
        printf("ops=%u rects=%d borders=%d texts=%d clips=%d images=%u\n", dl.op_count, rects,
               borders, texts, clips, dl.images.count);
        {
            uint32_t i2;
            for (i2 = 0; i2 < dl.op_count; i2++) {
                if (dl.ops[i2].kind == CB_PAINT_OP_TEXT && dl.ops[i2].image) {
                    printf("text_image=%ux%u rect=%.1f,%.1f,%.1f,%.1f\n",
                           dl.ops[i2].image->width, dl.ops[i2].image->height,
                           dl.ops[i2].rect.x, dl.ops[i2].rect.y, dl.ops[i2].rect.w, dl.ops[i2].rect.h);
                }
            }
        }
        cb_display_list_drop(&dl);
        t_dump(outpath, &canvas);
    } else if (strcmp(scenario, "transparent") == 0) {
        opts.transparent = 1;
        opts.viewport = cb_rect_make(0.0f, 0.0f, 20.0f, 20.0f);
        t_page_start(&dom, &styles, &root, &html);
        t_box(&layout, 0, CB_BOX_BLOCK, html, 0, 0, 0, 20, 20);
        cb_paint_render_page(&canvas, &layout, &dom, &styles, fonts_ptr, &opts, 0, &out_h);
        t_dump(outpath, &canvas);
    } else if (strcmp(scenario, "clip_selector") == 0) {
        uint32_t box;
        t_page_start(&dom, &styles, &root, &html);
        box = t_dom_element(&dom, html, "div");
        t_box(&layout, 0, CB_BOX_BLOCK, html, 0, 0, 0, 100, 100);
        t_box(&layout, 1, CB_BOX_BLOCK, box, 0, 20, 20, 40, 40);
        t_set(&styles, 2, "background-color", "white");
        t_set(&styles, 3, "background-color", "#ff0000");
        opts.clip = cb_rect_make(20.0f, 20.0f, 40.0f, 40.0f);
        cb_paint_render_page(&canvas, &layout, &dom, &styles, fonts_ptr, &opts, 0, &out_h);
        t_dump(outpath, &canvas);
    } else {
        fprintf(stderr, "unknown scenario %s\n", scenario);
        return 2;
    }
    return 0;
}
"""


def _find_cplus() -> str:
    env = os.environ.get("CPLUS")
    if env and Path(env).is_file():
        return env
    for candidate in (
        Path.home() / ".capy" / "work" / "cplus-sdk-0.4.0" / "bin" / "c+",
        Path.home() / ".capy" / "work" / "cplus-sdk" / "bin" / "c+",
    ):
        if candidate.is_file():
            return str(candidate)
    found = shutil.which("c+")
    if found:
        return found
    pytest.skip("C+ compiler not found (set CPLUS=/path/to/c+)")


@pytest.fixture(scope="session")
def paint_harness(tmp_path_factory: pytest.TempPathFactory) -> Path:
    cplus = _find_cplus()
    assert PAINT_SRC.is_file(), f"missing {PAINT_SRC}"
    build_dir = tmp_path_factory.mktemp("cb_paint_harness")
    harness = build_dir / "paint_harness.cp"
    header_path = SRC / "include" / "cb_paint.hp"
    harness.write_text(
        HARNESS_SOURCE_BODY.replace("@@CB_PAINT_HP@@", str(header_path))
    )
    binary = build_dir / "paint_harness"
    proc = subprocess.run(
        [
            cplus,
            "--default",
            "--no-werror",
            "--sanitize=none",
            str(harness),
            str(BASE_SRC),
            str(PAINT_SRC),
            "-l",
            "m",
            "-o",
            str(binary),
        ],
        cwd=str(APP),
        capture_output=True,
        text=True,
        timeout=180,
    )
    assert proc.returncode == 0, (
        "paint harness failed to compile:\n" + proc.stdout[-3000:] + "\n" + proc.stderr[-3000:]
    )
    assert binary.is_file()
    return binary


def _run_scenario(
    harness: Path, name: str, tmp_path: Path
) -> tuple[tuple[int, int], bytes, str]:
    out = tmp_path / f"{name}.bin"
    proc = subprocess.run(
        [str(harness), name, str(out)],
        capture_output=True,
        text=True,
        timeout=60,
    )
    assert proc.returncode == 0, f"{name} crashed: rc={proc.returncode} {proc.stderr}"
    raw = out.read_bytes()
    assert len(raw) >= 8, f"{name}: missing raw header"
    width, height = struct.unpack("<II", raw[:8])
    pixels = raw[8:]
    assert len(pixels) == width * height * 4, f"{name}: pixel buffer size mismatch"
    return (width, height), pixels, proc.stdout


def _px(pixels: bytes, width: int, x: int, y: int) -> tuple[int, int, int, int]:
    off = (y * width + x) * 4
    return tuple(pixels[off : off + 4])  # type: ignore[return-value]


def _near(actual: tuple[int, int, int, int], expected: tuple[int, int, int, int], tol: int = 4) -> bool:
    return all(abs(a - e) <= tol for a, e in zip(actual, expected))


RED = (255, 0, 0, 255)
GREEN = (0, 255, 0, 255)
BLUE = (0, 0, 255, 255)
YELLOW = (255, 255, 0, 255)
WHITE = (255, 255, 255, 255)
BLACK = (0, 0, 0, 255)


@pytest.fixture()
def scene(paint_harness: Path, tmp_path: Path):
    def run(name: str):
        size, pixels, stdout = _run_scenario(paint_harness, name, tmp_path)
        return size, pixels, stdout

    return run


def test_background_color(scene) -> None:
    (w, h), px, _ = scene("bg")
    assert (w, h) == (100, 100)
    assert _px(px, w, 25, 25) == RED
    assert _px(px, w, 5, 5) == WHITE


def test_border_all_sides_same_color(scene) -> None:
    (w, h), px, _ = scene("border")
    assert _px(px, w, 12, 12) == BLUE
    assert _px(px, w, 30, 30) == GREEN
    assert _px(px, w, 5, 5) == WHITE


def test_border_per_side_colors(scene) -> None:
    (w, h), px, _ = scene("border_sides")
    assert _px(px, w, 30, 12) == RED
    assert _px(px, w, 67, 30) == GREEN
    assert _px(px, w, 30, 47) == BLUE
    assert _px(px, w, 12, 30) == YELLOW
    assert _px(px, w, 30, 30) == WHITE


def test_rounded_corners(scene) -> None:
    (w, h), px, _ = scene("radius")
    assert _px(px, w, 11, 11) == WHITE, "corner outside the 15px radius stays background"
    assert _px(px, w, 30, 30) == RED
    assert _px(px, w, 30, 12) == RED


def test_text_run_rendering(scene) -> None:
    (w, h), px, _ = scene("text")
    assert _px(px, w, 15, 25)[:3] == (0, 0, 0), "glyph ink painted at baseline run"
    assert _px(px, w, 90, 50) == WHITE
    dark = 0
    for y in range(16, 31):
        for x in range(10, 34):
            if _px(px, w, x, y)[0] < 64:
                dark += 1
    assert dark > 20, f"expected glyph pixels in the text run, found {dark}"


def test_opacity_layer(scene) -> None:
    (w, h), px, _ = scene("opacity")
    got = _px(px, w, 25, 25)
    assert _near(got, (255, 128, 128, 255), 3), got
    assert _px(px, w, 5, 5) == WHITE


def test_overflow_clipping(scene) -> None:
    (w, h), px, _ = scene("clip")
    assert _px(px, w, 30, 30) == RED
    assert _px(px, w, 80, 80) == WHITE, "overflow:hidden clips the oversized child"


def test_stacking_z_index(scene) -> None:
    (w, h), px, _ = scene("stack")
    assert _px(px, w, 45, 45) == RED, "z-index 2 box paints above z-index 1"
    assert _px(px, w, 25, 25) == GREEN
    assert _px(px, w, 15, 15) == BLUE


def test_negative_z_index_below_flow(scene) -> None:
    (w, h), px, _ = scene("zneg")
    assert _px(px, w, 20, 20) == BLUE, "negative z-index paints below in-flow content"


def test_box_shadow(scene) -> None:
    (w, h), px, _ = scene("shadow")
    assert _px(px, w, 75, 75) == BLACK, "offset shadow outside the box"
    assert _px(px, w, 50, 50) == WHITE
    assert _px(px, w, 20, 20) == WHITE


def test_image_element(scene) -> None:
    (w, h), px, _ = scene("image")
    assert _px(px, w, 20, 20)[:3] == (255, 0, 0)
    assert _px(px, w, 40, 20)[:3] == (0, 255, 0)
    assert _px(px, w, 20, 40)[:3] == (0, 0, 255)
    assert _px(px, w, 40, 40)[:3] == (255, 255, 255)
    assert _px(px, w, 60, 20) == WHITE


def test_background_image(scene) -> None:
    (w, h), px, _ = scene("bgimage")
    assert _px(px, w, 20, 20)[:3] == (255, 0, 0)
    assert _px(px, w, 40, 20)[:3] == (0, 255, 0)
    assert _px(px, w, 20, 40)[:3] == (0, 0, 255)


def test_device_scale(scene) -> None:
    (w, h), px, _ = scene("scale")
    assert (w, h) == (100, 100)
    assert _px(px, w, 40, 40) == RED
    assert _px(px, w, 10, 10) == WHITE


def test_full_page_height(scene) -> None:
    (w, h), px, _ = scene("fullpage")
    assert (w, h) == (100, 200)
    assert _px(px, w, 20, 160) == RED
    assert _px(px, w, 20, 20) == WHITE


def test_transparent_canvas(scene) -> None:
    (w, h), px, _ = scene("transparent")
    assert (w, h) == (20, 20)
    assert _px(px, w, 5, 5) == (0, 0, 0, 0)


def test_selector_clip_canvas(scene) -> None:
    (w, h), px, _ = scene("clip_selector")
    assert (w, h) == (40, 40)
    assert _px(px, w, 20, 20) == RED
    assert _px(px, w, 1, 1) == RED


def test_display_list_ops(scene) -> None:
    (_w, _h), _pxs, stdout = scene("display_list")
    line = stdout.strip().splitlines()[0]
    fields = dict(item.split("=") for item in line.split())
    assert int(fields["ops"]) >= 5
    assert int(fields["rects"]) >= 2
    assert int(fields["borders"]) == 1
    assert int(fields["texts"]) == 1
    assert int(fields["clips"]) == 1
    assert int(fields["images"]) >= 1
    assert "text_image=" in stdout
