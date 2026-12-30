"""End-to-end tests for the cplus-browser style cascade (W1-4, fc_style.hp).

The Wave 1 dom/css streams run in parallel with the style stream, so this
suite compiles the real style sources against small contract-faithful test
implementations of fc_dom.hp / fc_css.hp and drives fc_style_compute() from a
C+ harness.  When W1-2/W1-3 land, the same style sources link unchanged
against the real modules.

Run: python3 -m pytest tests/cplus-browser/test_style.py -q
"""

from __future__ import annotations

import subprocess
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
APP = ROOT / "apps" / "cplus-browser"
INCLUDE = APP / "src" / "include"


def _find_cplus() -> str:
    for cand in (
        Path.home() / ".capy" / "work" / "cplus-sdk-0.4.0" / "bin" / "c+",
        Path.home() / ".capy" / "work" / "cplus-sdk" / "bin" / "c+",
    ):
        if cand.exists():
            return str(cand)
    return "c+"


MOCK_DOM = r'''
#include "<INC>/fc_base.hp"
#include "<INC>/fc_dom.hp"
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

static fc_node *md_node(fc_document *doc, fc_node_id id) {
    fc_node *nodes = (fc_node *)fc_arena_ptr(&doc->nodes, 0);
    uint32_t cap = doc->nodes.len / (uint32_t)sizeof(fc_node);
    if (nodes == (fc_node *)0 || id >= cap)
        return (fc_node *)0;
    return &nodes[id];
}

int fc_dom_init(fc_document *doc, fc_intern *intern) {
    if (doc == (fc_document *)0 || intern == (fc_intern *)0)
        return -1;
    memset(doc, 0, sizeof(*doc));
    if (fc_arena_init(&doc->nodes, 256u) != 0)
        return -1;
    if (fc_arena_init(&doc->attrs, 256u) != 0)
        return -1;
    if (fc_arena_init(&doc->text, 256u) != 0)
        return -1;
    doc->intern = intern;
    doc->root = FC_NONE_ID;
    return 0;
}

void fc_dom_drop(fc_document *doc) {
    if (doc == (fc_document *)0)
        return;
    fc_arena_drop(&doc->nodes);
    fc_arena_drop(&doc->attrs);
    fc_arena_drop(&doc->text);
    memset(doc, 0, sizeof(*doc));
}

fc_node_id fc_dom_create(fc_document *doc, uint32_t kind, uint32_t tag_id) {
    fc_node n;
    uint32_t off;
    if (doc == (fc_document *)0)
        return FC_NONE_ID;
    memset(&n, 0, sizeof(n));
    n.kind = kind;
    n.tag_id = tag_id;
    n.parent = FC_NONE_ID;
    n.first_child = FC_NONE_ID;
    n.last_child = FC_NONE_ID;
    n.prev_sibling = FC_NONE_ID;
    n.next_sibling = FC_NONE_ID;
    off = fc_arena_alloc(&doc->nodes, (uint32_t)sizeof(fc_node));
    if (off == FC_NONE_ID)
        return FC_NONE_ID;
    {
        fc_node *dst = (fc_node *)fc_arena_ptr(&doc->nodes, off);
        *dst = n;
    }
    return off / (uint32_t)sizeof(fc_node);
}

static uint32_t md_lower_tag(fc_intern *t, const char *tag) {
    char buf[64];
    uint32_t i = 0;
    if (tag == (const char *)0)
        return 0u;
    while (tag[i] != '\0' && i + 1 < sizeof(buf)) {
        char c = tag[i];
        if (c >= 'A' && c <= 'Z')
            c = (char)(c - 'A' + 'a');
        buf[i] = c;
        i++;
    }
    buf[i] = '\0';
    return fc_intern_cstr(t, buf);
}

fc_node_id fc_dom_create_element(fc_document *doc, const char *tag) {
    if (doc == (fc_document *)0)
        return FC_NONE_ID;
    return fc_dom_create(doc, FC_NODE_ELEMENT, md_lower_tag(doc->intern, tag));
}

fc_node_id fc_dom_create_text(fc_document *doc, const char *text, uint32_t len) {
    fc_node_id id = fc_dom_create(doc, FC_NODE_TEXT, 0u);
    uint32_t off;
    char *dst;
    if (id == FC_NONE_ID)
        return id;
    off = fc_arena_alloc(&doc->text, len + 1u);
    if (off == FC_NONE_ID)
        return id;
    dst = (char *)fc_arena_ptr(&doc->text, off);
    if (text != (const char *)0 && len > 0)
        memcpy(dst, text, len);
    dst[len] = '\0';
    {
        fc_node *n = md_node(doc, id);
        n->text_off = off;
        n->text_len = len;
    }
    return id;
}

int fc_dom_append(fc_document *doc, fc_node_id parent, fc_node_id child) {
    fc_node *p = md_node(doc, parent);
    fc_node *c = md_node(doc, child);
    if (p == (fc_node *)0 || c == (fc_node *)0)
        return -1;
    c->parent = parent;
    c->next_sibling = FC_NONE_ID;
    if (p->last_child != FC_NONE_ID) {
        fc_node *last = md_node(doc, p->last_child);
        c->prev_sibling = p->last_child;
        if (last != (fc_node *)0)
            last->next_sibling = child;
    } else {
        c->prev_sibling = FC_NONE_ID;
        p->first_child = child;
    }
    p->last_child = child;
    return 0;
}

int fc_dom_remove(fc_document *doc, fc_node_id node) {
    fc_node *n = md_node(doc, node);
    fc_node *p;
    if (n == (fc_node *)0 || n->parent == FC_NONE_ID)
        return -1;
    p = md_node(doc, n->parent);
    if (n->prev_sibling != FC_NONE_ID) {
        fc_node *prev = md_node(doc, n->prev_sibling);
        if (prev != (fc_node *)0)
            prev->next_sibling = n->next_sibling;
    } else if (p != (fc_node *)0) {
        p->first_child = n->next_sibling;
    }
    if (n->next_sibling != FC_NONE_ID) {
        fc_node *next = md_node(doc, n->next_sibling);
        if (next != (fc_node *)0)
            next->prev_sibling = n->prev_sibling;
    } else if (p != (fc_node *)0) {
        p->last_child = n->prev_sibling;
    }
    n->parent = FC_NONE_ID;
    n->prev_sibling = FC_NONE_ID;
    n->next_sibling = FC_NONE_ID;
    return 0;
}

int fc_dom_set_attr(fc_document *doc, fc_node_id node, const char *name, const char *value) {
    fc_node *n = md_node(doc, node);
    uint32_t name_id;
    uint32_t vlen;
    uint32_t voff;
    char *dst;
    uint32_t i;
    uint32_t count;
    uint32_t old_off;
    if (n == (fc_node *)0 || name == (const char *)0 || value == (const char *)0)
        return -1;
    name_id = fc_intern_cstr(doc->intern, name);
    vlen = (uint32_t)strlen(value);
    voff = fc_arena_alloc(&doc->text, vlen + 1u);
    if (voff == FC_NONE_ID)
        return -1;
    dst = (char *)fc_arena_ptr(&doc->text, voff);
    memcpy(dst, value, vlen);
    dst[vlen] = '\0';
    count = n->attr_count;
    old_off = n->attrs_off;
    for (i = 0; i < count; i++) {
        fc_attr *a = (fc_attr *)fc_arena_ptr(&doc->attrs, old_off + i * (uint32_t)sizeof(fc_attr));
        if (a != (fc_attr *)0 && a->name_id == name_id) {
            a->value_off = voff;
            a->value_len = vlen;
            return 0;
        }
    }
    {
        uint32_t newoff = fc_arena_alloc(&doc->attrs, (count + 1u) * (uint32_t)sizeof(fc_attr));
        fc_attr *arr;
        if (newoff == FC_NONE_ID)
            return -1;
        arr = (fc_attr *)fc_arena_ptr(&doc->attrs, newoff);
        for (i = 0; i < count; i++) {
            fc_attr *src =
                (fc_attr *)fc_arena_ptr(&doc->attrs, old_off + i * (uint32_t)sizeof(fc_attr));
            if (src != (fc_attr *)0)
                arr[i] = *src;
        }
        arr[count].name_id = name_id;
        arr[count].value_off = voff;
        arr[count].value_len = vlen;
        n = md_node(doc, node);
        n->attrs_off = newoff;
        n->attr_count = count + 1u;
    }
    return 0;
}

const char *fc_dom_get_attr(const fc_document *doc, fc_node_id node, const char *name) {
    fc_node *n = md_node((fc_document *)doc, node);
    uint32_t name_id;
    uint32_t i;
    if (n == (fc_node *)0 || name == (const char *)0)
        return "";
    name_id = fc_intern_id(doc->intern, name, (uint32_t)strlen(name));
    if (name_id == FC_NONE_ID)
        return "";
    for (i = 0; i < n->attr_count; i++) {
        fc_attr *a = (fc_attr *)fc_arena_ptr(&doc->attrs, n->attrs_off + i * (uint32_t)sizeof(fc_attr));
        if (a != (fc_attr *)0 && a->name_id == name_id)
            return (const char *)fc_arena_ptr(&doc->text, a->value_off);
    }
    return "";
}

int fc_dom_remove_attr(fc_document *doc, fc_node_id node, const char *name) {
    fc_node *n = md_node(doc, node);
    uint32_t name_id;
    uint32_t i;
    if (n == (fc_node *)0 || name == (const char *)0)
        return -1;
    name_id = fc_intern_id(doc->intern, name, (uint32_t)strlen(name));
    for (i = 0; i < n->attr_count; i++) {
        fc_attr *a = (fc_attr *)fc_arena_ptr(&doc->attrs, n->attrs_off + i * (uint32_t)sizeof(fc_attr));
        if (a != (fc_attr *)0 && a->name_id == name_id) {
            a->name_id = 0u;
            return 0;
        }
    }
    return -1;
}

const fc_node *fc_dom_node(const fc_document *doc, fc_node_id id) {
    return md_node((fc_document *)doc, id);
}

const char *fc_dom_tag(const fc_document *doc, fc_node_id id) {
    fc_node *n = md_node((fc_document *)doc, id);
    if (n == (fc_node *)0)
        return "";
    return fc_intern_str(doc->intern, n->tag_id);
}

const char *fc_dom_text(const fc_document *doc, fc_node_id id, uint32_t *len) {
    fc_node *n = md_node((fc_document *)doc, id);
    const char *ptr;
    if (n == (fc_node *)0)
        return "";
    if (len != (uint32_t *)0)
        *len = n->text_len;
    ptr = (const char *)fc_arena_ptr(&doc->text, n->text_off);
    if (ptr == (const char *)0)
        return "";
    return ptr;
}

fc_node_id fc_dom_find_by_id(const fc_document *doc, const char *id) {
    uint32_t i;
    uint32_t cap = doc->nodes.len / (uint32_t)sizeof(fc_node);
    for (i = 0; i < cap; i++) {
        const char *v = fc_dom_get_attr(doc, (fc_node_id)i, "id");
        if (v[0] != '\0' && strcmp(v, id) == 0)
            return (fc_node_id)i;
    }
    return FC_NONE_ID;
}

uint32_t fc_dom_count(const fc_document *doc) {
    return doc->nodes.len / (uint32_t)sizeof(fc_node);
}
'''

MOCK_CSS = r'''
#include "<INC>/fc_base.hp"
#include "<INC>/fc_dom.hp"
#include "<INC>/fc_css.hp"
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#define MK_PARTS 8
#define MK_IDENT 40

typedef struct mk_compound {
    char tag[MK_IDENT];
    char cls[MK_IDENT];
    char id[MK_IDENT];
    uint32_t has_tag;
    uint32_t has_cls;
    uint32_t has_id;
} mk_compound;

typedef struct mk_selector {
    mk_compound parts[MK_PARTS];
    uint32_t comb[MK_PARTS]; /* comb[i] links parts[i] and parts[i+1]: 0 descendant, 1 child */
    uint32_t count;
} mk_selector;

typedef struct mk_parser {
    fc_stylesheet *sheet;
    const char *src;
    uint32_t len;
    uint32_t pos;
    uint32_t order;
    uint32_t media_off;
    uint32_t media_len;
} mk_parser;

static int mk_is_ident(char c) {
    return isalnum((unsigned char)c) || c == '-' || c == '_';
}

static void mk_skip_ws(mk_parser *p) {
    for (;;) {
        while (p->pos < p->len && isspace((unsigned char)p->src[p->pos]))
            p->pos++;
        if (p->pos + 1u < p->len && p->src[p->pos] == '/' && p->src[p->pos + 1u] == '*') {
            p->pos += 2u;
            while (p->pos + 1u < p->len &&
                   !(p->src[p->pos] == '*' && p->src[p->pos + 1u] == '/'))
                p->pos++;
            if (p->pos + 1u < p->len)
                p->pos += 2u;
            continue;
        }
        break;
    }
}

static uint32_t mk_intern_norm(fc_intern *t, const char *s, uint32_t len) {
    char buf[256];
    uint32_t a = 0;
    uint32_t b = len;
    uint32_t i;
    if (s == (const char *)0 || t == (fc_intern *)0)
        return 0u;
    while (a < b && isspace((unsigned char)s[a]))
        a++;
    while (b > a && isspace((unsigned char)s[b - 1u]))
        b--;
    if (b - a >= sizeof(buf))
        b = a + sizeof(buf) - 1u;
    for (i = a; i < b; i++)
        buf[i - a] = (char)tolower((unsigned char)s[i]);
    buf[b - a] = '\0';
    return fc_intern_put(t, buf, b - a);
}

static uint32_t mk_intern_val(fc_intern *t, const char *s, uint32_t len) {
    uint32_t a = 0;
    uint32_t b = len;
    if (s == (const char *)0 || t == (fc_intern *)0)
        return 0u;
    while (a < b && isspace((unsigned char)s[a]))
        a++;
    while (b > a && isspace((unsigned char)s[b - 1u]))
        b--;
    return fc_intern_put(t, s + a, b - a);
}

static uint32_t mk_add_selector(fc_stylesheet *sheet, const mk_selector *sel) {
    uint32_t off = fc_arena_alloc(&sheet->selectors, (uint32_t)sizeof(mk_selector));
    mk_selector *dst;
    if (off == FC_NONE_ID)
        return FC_NONE_ID;
    dst = (mk_selector *)fc_arena_ptr(&sheet->selectors, off);
    *dst = *sel;
    return off;
}

static uint32_t mk_add_decl(fc_stylesheet *sheet, uint32_t prop_id, uint32_t val_id,
                            uint32_t important) {
    uint32_t off = fc_arena_alloc(&sheet->decls, (uint32_t)sizeof(fc_decl));
    fc_decl *d;
    if (off == FC_NONE_ID)
        return FC_NONE_ID;
    d = (fc_decl *)fc_arena_ptr(&sheet->decls, off);
    d->prop_id = prop_id;
    d->value_id = val_id;
    d->important = important;
    d->origin = FC_ORIGIN_AUTHOR;
    return off;
}

static uint32_t mk_add_rule(fc_stylesheet *sheet, const fc_rule *rule) {
    uint32_t off = fc_arena_alloc(&sheet->rules, (uint32_t)sizeof(fc_rule));
    fc_rule *dst;
    if (off == FC_NONE_ID)
        return FC_NONE_ID;
    dst = (fc_rule *)fc_arena_ptr(&sheet->rules, off);
    *dst = *rule;
    return off / (uint32_t)sizeof(fc_rule);
}

static uint32_t mk_text_offset(fc_stylesheet *sheet, const char *s, uint32_t len) {
    uint32_t off = fc_arena_alloc(&sheet->text, len);
    char *dst;
    if (off == FC_NONE_ID)
        return FC_NONE_ID;
    dst = (char *)fc_arena_ptr(&sheet->text, off);
    if (len > 0)
        memcpy(dst, s, len);
    return off;
}

static void mk_parse_selector(const char *s, uint32_t len, mk_selector *sel) {
    uint32_t i = 0;
    uint32_t pending = 0;
    memset(sel, 0, sizeof(*sel));
    while (i < len) {
        while (i < len && isspace((unsigned char)s[i]))
            i++;
        if (i >= len)
            break;
        if (s[i] == '>') {
            pending = 1u;
            i++;
            continue;
        }
        {
            mk_compound comp;
            memset(&comp, 0, sizeof(comp));
            while (i < len && !isspace((unsigned char)s[i]) && s[i] != '>') {
                char c = s[i];
                if (c == '.' || c == '#') {
                    char buf[MK_IDENT];
                    uint32_t n = 0;
                    i++;
                    while (i < len && mk_is_ident(s[i]) && n + 1u < sizeof(buf))
                        buf[n++] = s[i++];
                    buf[n] = '\0';
                    if (c == '.') {
                        memcpy(comp.cls, buf, n + 1u);
                        comp.has_cls = 1u;
                    } else {
                        memcpy(comp.id, buf, n + 1u);
                        comp.has_id = 1u;
                    }
                } else if (c == '*') {
                    i++;
                } else if (mk_is_ident(c)) {
                    char buf[MK_IDENT];
                    uint32_t n = 0;
                    while (i < len && mk_is_ident(s[i]) && n + 1u < sizeof(buf))
                        buf[n++] = (char)tolower((unsigned char)s[i++]);
                    buf[n] = '\0';
                    memcpy(comp.tag, buf, n + 1u);
                    comp.has_tag = 1u;
                } else {
                    i++;
                }
            }
            if (sel->count > 0u && sel->count < MK_PARTS)
                sel->comb[sel->count - 1u] = (pending == 1u) ? 1u : 0u;
            if (sel->count < MK_PARTS) {
                sel->parts[sel->count] = comp;
                sel->count++;
            }
            pending = 0u;
        }
    }
}

static int mk_ci_eq(const char *a, const char *b) {
    while (*a != '\0' && *b != '\0') {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b))
            return 0;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static int mk_has_class(const char *classes, const char *want) {
    uint32_t i = 0;
    uint32_t len = (uint32_t)strlen(classes);
    while (i < len) {
        uint32_t start;
        while (i < len && isspace((unsigned char)classes[i]))
            i++;
        start = i;
        while (i < len && !isspace((unsigned char)classes[i]))
            i++;
        if (i > start) {
            char tok[128];
            uint32_t n = i - start;
            if (n >= sizeof(tok))
                n = sizeof(tok) - 1u;
            memcpy(tok, classes + start, n);
            tok[n] = '\0';
            if (strcmp(tok, want) == 0)
                return 1;
        }
    }
    return 0;
}

static int mk_match_compound(const fc_document *doc, fc_node_id node, const mk_compound *c) {
    const fc_node *n = fc_dom_node(doc, node);
    if (n == (const fc_node *)0 || n->kind != FC_NODE_ELEMENT)
        return 0;
    if (c->has_tag != 0u) {
        const char *tag = fc_dom_tag(doc, node);
        if (!mk_ci_eq(tag, c->tag))
            return 0;
    }
    if (c->has_id != 0u) {
        const char *id = fc_dom_get_attr(doc, node, "id");
        if (id[0] == '\0' || strcmp(id, c->id) != 0)
            return 0;
    }
    if (c->has_cls != 0u) {
        const char *cls = fc_dom_get_attr(doc, node, "class");
        if (cls[0] == '\0' || !mk_has_class(cls, c->cls))
            return 0;
    }
    return 1;
}

static int mk_match_at(const mk_selector *sel, uint32_t idx, const fc_document *doc,
                       fc_node_id node) {
    const fc_node *n;
    uint32_t comb;
    fc_node_id parent;
    if (!mk_match_compound(doc, node, &sel->parts[idx]))
        return 0;
    if (idx == 0u)
        return 1;
    n = fc_dom_node(doc, node);
    if (n == (const fc_node *)0)
        return 0;
    parent = n->parent;
    if (parent == FC_NONE_ID)
        return 0;
    comb = sel->comb[idx - 1u];
    if (comb == 1u)
        return mk_match_at(sel, idx - 1u, doc, parent);
    while (parent != FC_NONE_ID) {
        const fc_node *pn = fc_dom_node(doc, parent);
        if (mk_match_at(sel, idx - 1u, doc, parent))
            return 1;
        if (pn == (const fc_node *)0)
            break;
        parent = pn->parent;
    }
    return 0;
}

static void mk_spec_selector(const mk_selector *sel, fc_specificity *sp) {
    uint32_t i;
    sp->a = 0u;
    sp->b = 0u;
    sp->c = 0u;
    for (i = 0; i < sel->count; i++) {
        if (sel->parts[i].has_id != 0u)
            sp->a++;
        if (sel->parts[i].has_cls != 0u)
            sp->b++;
        if (sel->parts[i].has_tag != 0u)
            sp->c++;
    }
}

int fc_css_selector_match(const fc_stylesheet *sheet, uint32_t selector_off,
                          const fc_document *doc, fc_node_id node, fc_specificity *out_spec) {
    const mk_selector *selectors;
    const mk_selector *sel;
    if (sheet == (const fc_stylesheet *)0 || doc == (const fc_document *)0)
        return 0;
    selectors = (const mk_selector *)fc_arena_ptr(&sheet->selectors, 0);
    if (selectors == (const mk_selector *)0 ||
        selector_off + (uint32_t)sizeof(mk_selector) > sheet->selectors.len)
        return 0;
    sel = (const mk_selector *)fc_arena_ptr(&sheet->selectors, selector_off);
    if (sel == (const mk_selector *)0)
        return 0;
    if (sel->count == 0u)
        return 0;
    if (out_spec != (fc_specificity *)0)
        mk_spec_selector(sel, out_spec);
    if (!mk_match_at(sel, sel->count - 1u, doc, node))
        return 0;
    return 1;
}

uint32_t fc_css_selector_stride(void) {
    return (uint32_t)sizeof(mk_selector);
}

int fc_css_selector_fast_key(const fc_stylesheet *sheet, uint32_t selector_off,
                             uint32_t *out_kind, const char **out_name, uint32_t *out_len) {
    const mk_selector *sel;
    const mk_compound *part;
    if (out_kind != (uint32_t *)0)
        *out_kind = 0u;
    if (out_name != (const char **)0)
        *out_name = (const char *)0;
    if (out_len != (uint32_t *)0)
        *out_len = 0u;
    if (sheet == (const fc_stylesheet *)0 ||
        selector_off + (uint32_t)sizeof(mk_selector) > sheet->selectors.len)
        return 0;
    sel = (const mk_selector *)fc_arena_ptr(&sheet->selectors, selector_off);
    if (sel == (const mk_selector *)0 || sel->count == 0u)
        return 0;
    part = &sel->parts[sel->count - 1u];
    if (part->has_id) {
        *out_kind = 2u;
        *out_name = part->id;
        *out_len = (uint32_t)strlen(part->id);
        return 1;
    }
    if (part->has_cls) {
        *out_kind = 3u;
        *out_name = part->cls;
        *out_len = (uint32_t)strlen(part->cls);
        return 1;
    }
    if (part->has_tag) {
        *out_kind = 1u;
        *out_name = part->tag;
        *out_len = (uint32_t)strlen(part->tag);
        return 1;
    }
    return 0;
}

int fc_css_selector_match_list(const fc_stylesheet *sheet, uint32_t selector_off,
                               uint32_t selector_count, const fc_document *doc, fc_node_id node,
                               fc_specificity *out_spec) {
    uint32_t i;
    int matched = 0;
    fc_specificity best;
    best.a = 0u;
    best.b = 0u;
    best.c = 0u;
    if (sheet == (const fc_stylesheet *)0 || doc == (const fc_document *)0)
        return 0;
    for (i = 0u; i < selector_count; i++) {
        fc_specificity sp;
        sp.a = 0u;
        sp.b = 0u;
        sp.c = 0u;
        if (fc_css_selector_match(sheet, selector_off + i * (uint32_t)sizeof(mk_selector), doc,
                                  node, &sp)) {
            if (!matched || sp.a > best.a ||
                (sp.a == best.a && (sp.b > best.b || (sp.b == best.b && sp.c > best.c))))
                best = sp;
            matched = 1;
        }
    }
    if (out_spec != (fc_specificity *)0)
        *out_spec = best;
    return matched;
}

static void mk_parse_declarations(mk_parser *p, fc_rule *rule) {
    uint32_t first_decl = FC_NONE_ID;
    uint32_t count = 0u;
    for (;;) {
        uint32_t prop_start;
        uint32_t prop_len;
        uint32_t val_start;
        uint32_t val_len;
        uint32_t prop_id;
        uint32_t val_id;
        uint32_t important = 0u;
        uint32_t depth = 0u;
        int quote = 0;
        mk_skip_ws(p);
        if (p->pos >= p->len)
            break;
        if (p->src[p->pos] == '}') {
            p->pos++;
            break;
        }
        if (p->src[p->pos] == ';') {
            p->pos++;
            continue;
        }
        prop_start = p->pos;
        while (p->pos < p->len && p->src[p->pos] != ':' && p->src[p->pos] != '}')
            p->pos++;
        if (p->pos >= p->len || p->src[p->pos] != ':')
            break;
        prop_len = p->pos - prop_start;
        p->pos++;
        val_start = p->pos;
        while (p->pos < p->len) {
            char c = p->src[p->pos];
            if (quote != 0) {
                if (c == (char)quote)
                    quote = 0;
            } else if (c == '"' || c == '\'') {
                quote = (int)c;
            } else if (c == '(') {
                depth++;
            } else if (c == ')' && depth > 0u) {
                depth--;
            } else if (depth == 0u && (c == ';' || c == '}')) {
                break;
            }
            p->pos++;
        }
        val_len = p->pos - val_start;
        if (p->pos < p->len && p->src[p->pos] == ';')
            p->pos++;
        if (val_len >= 10u) {
            uint32_t tail = p->pos - 10u;
            const char *end = p->src + val_start + val_len;
            const char *imp = end - 10;
            if (imp >= p->src + val_start &&
                (imp[0] == '!' &&
                 tolower((unsigned char)imp[1]) == 'i' &&
                 tolower((unsigned char)imp[2]) == 'm' &&
                 tolower((unsigned char)imp[3]) == 'p' &&
                 tolower((unsigned char)imp[4]) == 'o' &&
                 tolower((unsigned char)imp[5]) == 'r' &&
                 tolower((unsigned char)imp[6]) == 't' &&
                 tolower((unsigned char)imp[7]) == 'a' &&
                 tolower((unsigned char)imp[8]) == 'n' &&
                 tolower((unsigned char)imp[9]) == 't')) {
                important = 1u;
                val_len -= 10u;
            }
            (void)tail;
        }
        prop_id = mk_intern_norm(p->sheet->intern, p->src + prop_start, prop_len);
        val_id = mk_intern_val(p->sheet->intern, p->src + val_start, val_len);
        {
            uint32_t di = mk_add_decl(p->sheet, prop_id, val_id, important);
            if (di != FC_NONE_ID) {
                if (first_decl == FC_NONE_ID)
                    first_decl = di;
                count++;
            }
        }
    }
    rule->decl_off = first_decl == FC_NONE_ID ? 0u : first_decl;
    rule->decl_count = count;
}

static void mk_parse_rules(mk_parser *p) {
    while (p->pos < p->len) {
        uint32_t block_start;
        uint32_t sel_start;
        uint32_t sel_len;
        fc_rule rule;
        mk_skip_ws(p);
        if (p->pos >= p->len)
            break;
        if (p->src[p->pos] == '}') {
            p->pos++;
            break;
        }
        if (p->pos + 6u <= p->len && strncmp(p->src + p->pos, "@media", 6) == 0) {
            uint32_t pre_start;
            uint32_t pre_len;
            uint32_t save_off;
            uint32_t save_len;
            p->pos += 6u;
            mk_skip_ws(p);
            pre_start = p->pos;
            while (p->pos < p->len && p->src[p->pos] != '{')
                p->pos++;
            pre_len = p->pos - pre_start;
            if (p->pos < p->len)
                p->pos++;
            save_off = p->media_off;
            save_len = p->media_len;
            p->media_off = mk_text_offset(p->sheet, p->src + pre_start, pre_len);
            p->media_len = pre_len;
            mk_parse_rules(p);
            p->media_off = save_off;
            p->media_len = save_len;
            continue;
        }
        sel_start = p->pos;
        while (p->pos < p->len && p->src[p->pos] != '{')
            p->pos++;
        sel_len = p->pos - sel_start;
        if (p->pos >= p->len)
            break;
        p->pos++; /* '{' */
        memset(&rule, 0, sizeof(rule));
        {
            uint32_t first_sel = FC_NONE_ID;
            uint32_t sel_count = 0u;
            uint32_t chunk_start = 0u;
            uint32_t i;
            for (i = 0; i <= sel_len; i++) {
                if (i == sel_len || p->src[sel_start + i] == ',') {
                    mk_selector sel;
                    if (i > chunk_start) {
                        mk_parse_selector(p->src + sel_start + chunk_start, i - chunk_start, &sel);
                        if (sel.count > 0u) {
                            uint32_t si = mk_add_selector(p->sheet, &sel);
                            if (si != FC_NONE_ID) {
                                if (first_sel == FC_NONE_ID)
                                    first_sel = si;
                                sel_count++;
                            }
                        }
                    }
                    chunk_start = i + 1u;
                }
            }
            rule.selector_off = first_sel == FC_NONE_ID ? 0u : first_sel;
            rule.selector_count = sel_count;
        }
        mk_parse_declarations(p, &rule);
        rule.media_off = p->media_off;
        rule.media_len = p->media_len;
        rule.order = p->order++;
        mk_add_rule(p->sheet, &rule);
        (void)block_start;
    }
}

int fc_css_parse(fc_stylesheet *sheet, fc_intern *intern, const char *css, uint32_t len,
                 uint32_t viewport_w, uint32_t viewport_h) {
    mk_parser p;
    if (sheet == (fc_stylesheet *)0 || intern == (fc_intern *)0)
        return -1;
    memset(sheet, 0, sizeof(*sheet));
    sheet->intern = intern;
    sheet->viewport_w = viewport_w;
    sheet->viewport_h = viewport_h;
    if (fc_arena_init(&sheet->rules, 128u) != 0)
        return -1;
    if (fc_arena_init(&sheet->selectors, 128u) != 0)
        return -1;
    if (fc_arena_init(&sheet->decls, 128u) != 0)
        return -1;
    if (fc_arena_init(&sheet->text, 64u) != 0)
        return -1;
    memset(&p, 0, sizeof(p));
    p.sheet = sheet;
    p.src = css;
    p.len = len;
    p.pos = 0;
    p.order = 0;
    mk_parse_rules(&p);
    sheet->rule_count = sheet->rules.len / (uint32_t)sizeof(fc_rule);
    return 0;
}

void fc_css_drop(fc_stylesheet *sheet) {
    if (sheet == (fc_stylesheet *)0)
        return;
    fc_arena_drop(&sheet->rules);
    fc_arena_drop(&sheet->selectors);
    fc_arena_drop(&sheet->decls);
    fc_arena_drop(&sheet->text);
    memset(sheet, 0, sizeof(*sheet));
}

int fc_css_compile_selector(fc_stylesheet *sheet, const char *selector_text, uint32_t *out_off,
                            uint32_t *out_count) {
    mk_selector sel;
    uint32_t si;
    (void)sheet;
    (void)selector_text;
    if (out_off != (uint32_t *)0)
        *out_off = 0u;
    if (out_count != (uint32_t *)0)
        *out_count = 0u;
    (void)sel;
    (void)si;
    return -1;
}

static int mk_num(const char *s, float *out, uint32_t *used) {
    uint32_t i = 0;
    int sign = 1;
    while (s[i] == ' ' || s[i] == '\t')
        i++;
    int digits = 0;
    double val = 0.0;
    double frac = 0.1;
    if (s[0] == '-') {
        sign = -1;
        i = 1;
    } else if (s[0] == '+') {
        i = 1;
    }
    while (s[i] >= '0' && s[i] <= '9') {
        val = val * 10.0 + (double)(s[i] - '0');
        digits++;
        i++;
    }
    if (s[i] == '.') {
        i++;
        while (s[i] >= '0' && s[i] <= '9') {
            val += (double)(s[i] - '0') * frac;
            frac *= 0.1;
            digits++;
            i++;
        }
    }
    if (digits == 0)
        return -1;
    *out = (float)(sign > 0 ? val : -val);
    if (used != (uint32_t *)0)
        *used = i;
    return 0;
}

int fc_css_media_matches(const char *prelude, uint32_t len, uint32_t vw, uint32_t vh) {
    char buf[256];
    uint32_t n = len < sizeof(buf) - 1u ? len : sizeof(buf) - 1u;
    uint32_t i;
    (void)vh;
    memcpy(buf, prelude, n);
    buf[n] = '\0';
    for (i = 0; i < n; i++)
        buf[i] = (char)tolower((unsigned char)buf[i]);
    {
        const char *p = strstr(buf, "min-width");
        if (p != (char *)0) {
            const char *c = strchr(p, ':');
            if (c != (char *)0) {
                float v = 0.0f;
                if (mk_num(c + 1, &v, (uint32_t *)0) == 0 && (float)vw < v)
                    return 0;
            }
        }
        p = strstr(buf, "max-width");
        if (p != (char *)0) {
            const char *c = strchr(p, ':');
            if (c != (char *)0) {
                float v = 0.0f;
                if (mk_num(c + 1, &v, (uint32_t *)0) == 0 && (float)vw > v)
                    return 0;
            }
        }
    }
    return 1;
}

int fc_css_parse_length(const char *value, float font_size, float root_size, float viewport_w,
                        float viewport_h, float *out_px) {
    char buf[128];
    uint32_t n;
    uint32_t i = 0;
    uint32_t used = 0;
    float num = 0.0f;
    const char *suf;
    float mult = 1.0f;
    if (value == (const char *)0 || out_px == (float *)0)
        return -1;
    n = (uint32_t)strlen(value);
    if (n == 0u || n >= sizeof(buf))
        return -1;
    memcpy(buf, value, n);
    buf[n] = '\0';
    while (i < n && (buf[i] == ' ' || buf[i] == '\t'))
        i++;
    if (mk_num(buf + i, &num, &used) != 0)
        return -1;
    suf = buf + i + used;
    while (*suf == ' ')
        suf++;
    if (*suf == '\0')
        mult = 1.0f;
    else if (mk_ci_eq(suf, "px"))
        mult = 1.0f;
    else if (mk_ci_eq(suf, "em"))
        mult = font_size;
    else if (mk_ci_eq(suf, "rem"))
        mult = root_size;
    else if (mk_ci_eq(suf, "pt"))
        mult = 1.3333333f;
    else if (mk_ci_eq(suf, "%"))
        mult = viewport_w / 100.0f;
    else if (mk_ci_eq(suf, "vw"))
        mult = viewport_w / 100.0f;
    else if (mk_ci_eq(suf, "vh"))
        mult = viewport_h / 100.0f;
    else
        return -1;
    *out_px = num * mult;
    return 0;
}

int fc_css_has_gradient(const char *value) {
    char buf[256];
    uint32_t i;
    if (value == (const char *)0)
        return 0;
    for (i = 0; value[i] != '\0' && i + 1u < sizeof(buf); i++)
        buf[i] = (char)tolower((unsigned char)value[i]);
    buf[i] = '\0';
    return strstr(buf, "gradient(") != (char *)0;
}

int fc_css_is_keyword(const char *value, const char *keyword) {
    if (value == (const char *)0 || keyword == (const char *)0)
        return 0;
    return mk_ci_eq(value, keyword);
}

uint32_t fc_css_normalize_prop(fc_intern *t, const char *prop, uint32_t len) {
    return mk_intern_norm(t, prop, len);
}
'''

DRIVER_HEAD = r'''
#include "<INC>/fc_base.hp"
#include "<INC>/fc_dom.hp"
#include "<INC>/fc_css.hp"
#include "<INC>/fc_style.hp"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

extern int fc_style_selftest(void);

static int g_fails = 0;
static int g_checks = 0;

static void ck_int(const char *name, long got, long want) {
    g_checks++;
    if (got != want) {
        printf("FAIL %s: got %ld want %ld\n", name, got, want);
        g_fails++;
    }
}

static void ck_float(const char *name, double got, double want) {
    double d = got - want;
    if (d < 0.0)
        d = -d;
    g_checks++;
    if (d > 0.01) {
        printf("FAIL %s: got %.3f want %.3f\n", name, got, want);
        g_fails++;
    }
}

static void ck_str(const char *name, const char *got, const char *want) {
    g_checks++;
    if (got == (const char *)0 || strcmp(got, want) != 0) {
        printf("FAIL %s: got '%s' want '%s'\n", name, got ? got : "(null)", want);
        g_fails++;
    }
}

typedef struct harness {
    fc_intern t;
    fc_document doc;
    fc_node_id root;
    fc_node_id body;
} harness;

static void hinit(harness *h) {
    memset(h, 0, sizeof(*h));
    fc_intern_init(&h->t);
    fc_dom_init(&h->doc, &h->t);
    h->root = fc_dom_create_element(&h->doc, "html");
    h->body = fc_dom_create_element(&h->doc, "body");
    fc_dom_append(&h->doc, h->root, h->body);
    h->doc.root = h->root;
}

static fc_node_id el(harness *h, const char *tag, fc_node_id parent) {
    fc_node_id id = fc_dom_create_element(&h->doc, tag);
    fc_dom_append(&h->doc, parent, id);
    return id;
}

static void hdrop(harness *h) {
    fc_dom_drop(&h->doc);
    fc_intern_drop(&h->t);
}

static int compute(harness *h, fc_style_set *set, const char *css, const char *inline_css,
                   uint32_t vw, uint32_t vh) {
    fc_stylesheet sheet;
    int rc;
    memset(&sheet, 0, sizeof(sheet));
    if (css != (const char *)0 && css[0] != '\0') {
        if (fc_css_parse(&sheet, &h->t, css, (uint32_t)strlen(css), vw, vh) != 0)
            return -1;
    }
    rc = fc_style_compute(set, &h->doc, css != (const char *)0 ? &sheet : (fc_stylesheet *)0,
                          inline_css != (const char *)0 ? inline_css : "", vw, vh);
    if (css != (const char *)0 && css[0] != '\0')
        fc_css_drop(&sheet);
    return rc;
}
'''

DRIVER_TESTS = r'''
static void t_ua_defaults(void) {
    harness h;
    fc_style_set set;
    fc_node_id h1, p, img, span, head, pre;
    const fc_computed *cs;
    hinit(&h);
    head = el(&h, "head", h.root);
    h1 = el(&h, "h1", h.body);
    p = el(&h, "p", h.body);
    img = el(&h, "img", h.body);
    span = el(&h, "span", h.body);
    pre = el(&h, "pre", h.body);
    ck_int("ua compute", compute(&h, &set, "", "", 800u, 600u), 0);
    cs = fc_style_for(&set, head);
    ck_int("ua head display none", (long)cs->display, (long)FC_DISPLAY_NONE);
    cs = fc_style_for(&set, p);
    ck_int("ua p display block", (long)cs->display, (long)FC_DISPLAY_BLOCK);
    ck_float("ua p margin-top", cs->margin[0], 16.0);
    ck_float("ua p margin-bottom", cs->margin[2], 16.0);
    ck_float("ua p font-size", cs->font_size, 16.0);
    ck_int("ua p font-weight", (long)cs->font_weight, 400);
    ck_float("ua p line-height", cs->line_height, 1.5);
    cs = fc_style_for(&set, h1);
    ck_float("ua h1 font-size", cs->font_size, 32.0);
    ck_int("ua h1 weight", (long)cs->font_weight, 700);
    ck_float("ua h1 margin-top", cs->margin[0], 21.4);
    cs = fc_style_for(&set, img);
    ck_int("ua img display inline-block", (long)cs->display, (long)FC_DISPLAY_INLINE_BLOCK);
    ck_float("ua img width", cs->width, 300.0);
    ck_float("ua img height", cs->height, 200.0);
    cs = fc_style_for(&set, span);
    ck_int("ua span display inline", (long)cs->display, (long)FC_DISPLAY_INLINE);
    ck_float("ua span width auto", cs->width, -1.0);
    cs = fc_style_for(&set, pre);
    ck_float("ua pre font-size", cs->font_size, 13.0);
    cs = fc_style_for(&set, h.body);
    ck_int("ua body display block", (long)cs->display, (long)FC_DISPLAY_BLOCK);
    fc_style_drop(&set);
    hdrop(&h);
}

static void t_cascade(void) {
    harness h;
    fc_style_set set;
    fc_node_id p1, p2, p3;
    const fc_computed *cs;
    const char *css =
        "p { color: red; }\n"
        ".a { color: #008000; }\n"
        "#x { color: #0000ff; }\n"
        "p { color: #ffff00; }\n"
        "span { color: #112233; }\n";
    hinit(&h);
    p1 = el(&h, "p", h.body);
    fc_dom_set_attr(&h.doc, p1, "class", "a");
    fc_dom_set_attr(&h.doc, p1, "id", "x");
    p2 = el(&h, "p", h.body);
    fc_dom_set_attr(&h.doc, p2, "class", "a");
    p3 = el(&h, "p", h.body);
    ck_int("cascade compute", compute(&h, &set, css, "", 800u, 600u), 0);
    cs = fc_style_for(&set, p1);
    ck_float("id beats class r", cs->color.r, 0.0);
    ck_float("id beats class b", cs->color.b, 1.0);
    cs = fc_style_for(&set, p2);
    ck_float("class beats later tag g", cs->color.g, 0.502);
    ck_float("class beats later tag r", cs->color.r, 0.0);
    cs = fc_style_for(&set, p3);
    ck_float("later same specificity r", cs->color.r, 1.0);
    ck_float("later same specificity g", cs->color.g, 1.0);
    /* inline style beats author normal */
    fc_dom_set_attr(&h.doc, p3, "style", "color: #123456;");
    ck_int("cascade inline recompute", compute(&h, &set, css, "", 800u, 600u), 0);
    cs = fc_style_for(&set, p3);
    ck_float("inline style color r", cs->color.r, 0x12 / 255.0);
    ck_float("inline style color g", cs->color.g, 0x34 / 255.0);
    ck_float("inline style color b", cs->color.b, 0x56 / 255.0);
    fc_style_drop(&set);
    /* !important beats inline normal; author important beats author normal */
    hdrop(&h);
    hinit(&h);
    p1 = el(&h, "p", h.body);
    fc_dom_set_attr(&h.doc, p1, "style", "color: #00ff00;");
    {
        const char *imp = "p { color: #ff0000 !important; }\n";
        ck_int("important compute", compute(&h, &set, imp, "", 800u, 600u), 0);
        cs = fc_style_for(&set, p1);
        ck_float("important beats inline normal r", cs->color.r, 1.0);
        ck_float("important beats inline normal g", cs->color.g, 0.0);
        fc_style_drop(&set);
    }
    hdrop(&h);
}

static void t_inheritance(void) {
    harness h;
    fc_style_set set;
    fc_node_id outer, child, grand, p;
    const fc_computed *cs;
    const char *css =
        ".outer { color: #336699; font-size: 20px; text-align: center; visibility: hidden; "
        "white-space: nowrap; font-weight: 700; line-height: 2; margin: 7px; }\n"
        ".child { color: #ff0000; }\n";
    hinit(&h);
    outer = el(&h, "div", h.body);
    fc_dom_set_attr(&h.doc, outer, "class", "outer");
    child = el(&h, "span", outer);
    fc_dom_set_attr(&h.doc, child, "class", "child");
    grand = el(&h, "em", child);
    p = el(&h, "p", h.body);
    ck_int("inherit compute", compute(&h, &set, css, "", 800u, 600u), 0);
    cs = fc_style_for(&set, child);
    ck_float("inherit font-size", cs->font_size, 20.0);
    ck_int("inherit text-align", (long)cs->text_align, 2);
    ck_int("inherit visibility", (long)cs->visibility, 1);
    ck_int("inherit white-space", (long)cs->white_space, 3);
    ck_int("inherit font-weight", (long)cs->font_weight, 700);
    ck_float("inherit line-height", cs->line_height, 2.0);
    ck_float("own color r", cs->color.r, 1.0);
    ck_float("own color g", cs->color.g, 0.0);
    ck_float("margin not inherited", cs->margin[0], 0.0);
    cs = fc_style_for(&set, grand);
    ck_float("grandchild inherits child color", cs->color.r, 1.0);
    ck_float("grandchild font-size", cs->font_size, 20.0);
    ck_int("grandchild text-align", (long)cs->text_align, 2);
    cs = fc_style_for(&set, p);
    ck_float("sibling p color default black", cs->color.r, 0.0);
    fc_style_drop(&set);
    hdrop(&h);
}

static void t_shorthands(void) {
    harness h;
    fc_style_set set;
    fc_node_id a, b;
    const fc_computed *cs;
    const char *css =
        ".a { margin: 1px 2px 3px 4px; padding: 5px 10px; border: 2px dashed #ff0000; "
        "border-radius: 4px; }\n"
        ".b { margin: 10px; margin-left: 4px; border-width: 1px 2px 3px 4px; "
        "border-style: solid; border-color: #00ff00; }\n";
    hinit(&h);
    a = el(&h, "div", h.body);
    fc_dom_set_attr(&h.doc, a, "class", "a");
    b = el(&h, "div", h.body);
    fc_dom_set_attr(&h.doc, b, "class", "b");
    ck_int("shorthand compute", compute(&h, &set, css, "", 800u, 600u), 0);
    cs = fc_style_for(&set, a);
    ck_float("margin top", cs->margin[0], 1.0);
    ck_float("margin right", cs->margin[1], 2.0);
    ck_float("margin bottom", cs->margin[2], 3.0);
    ck_float("margin left", cs->margin[3], 4.0);
    ck_float("padding top", cs->padding[0], 5.0);
    ck_float("padding right", cs->padding[1], 10.0);
    ck_float("padding bottom", cs->padding[2], 5.0);
    ck_float("padding left", cs->padding[3], 10.0);
    ck_float("border top width", cs->border_width[0], 2.0);
    ck_int("border top style dashed", (long)cs->border_style[0], 2);
    ck_float("border top color r", cs->border_color[0].r, 1.0);
    ck_float("border radius", cs->border_radius, 4.0);
    cs = fc_style_for(&set, b);
    ck_float("longhand after shorthand top", cs->margin[0], 10.0);
    ck_float("longhand after shorthand left", cs->margin[3], 4.0);
    ck_float("border-width top", cs->border_width[0], 1.0);
    ck_float("border-width right", cs->border_width[1], 2.0);
    ck_float("border-width bottom", cs->border_width[2], 3.0);
    ck_float("border-width left", cs->border_width[3], 4.0);
    ck_int("border-style solid", (long)cs->border_style[0], 1);
    ck_float("border-color g", cs->border_color[0].g, 1.0);
    ck_float("border-color r", cs->border_color[0].r, 0.0);
    fc_style_drop(&set);
    /* shorthand after longhand resets */
    ck_int("shorthand overlap compute", compute(&h, &set,
        ".c { margin-left: 4px; margin: 10px; }", "", 800u, 600u), 0);
    hdrop(&h);
    hinit(&h);
    a = el(&h, "div", h.body);
    fc_dom_set_attr(&h.doc, a, "class", "c");
    ck_int("shorthand overlap compute2", compute(&h, &set,
        ".c { margin-left: 4px; margin: 10px; }", "", 800u, 600u), 0);
    cs = fc_style_for(&set, a);
    ck_float("shorthand resets left", cs->margin[3], 10.0);
    fc_style_drop(&set);
    hdrop(&h);
}

static void t_fonts_text(void) {
    harness h;
    fc_style_set set;
    fc_node_id parent, kid, textn;
    const fc_computed *cs;
    const char *css =
        ".parent { font-size: 20px; font-weight: 700; line-height: 1.8; color: #112233; }\n"
        ".kid { font-size: 1.5em; font-weight: bolder; font-style: italic; "
        "text-align: right; white-space: pre; text-decoration: underline; "
        "line-height: 30px; }\n"
        ".tx { font-size: 150%; line-height: 2; font-weight: 300; }\n";
    hinit(&h);
    parent = el(&h, "div", h.body);
    fc_dom_set_attr(&h.doc, parent, "class", "parent");
    kid = el(&h, "span", parent);
    fc_dom_set_attr(&h.doc, kid, "class", "kid");
    textn = el(&h, "span", h.body);
    fc_dom_set_attr(&h.doc, textn, "class", "tx");
    fc_dom_set_attr(&h.doc, parent, "style", "color: #112233");
    ck_int("font compute", compute(&h, &set, css, "", 800u, 600u), 0);
    cs = fc_style_for(&set, kid);
    ck_float("em font-size", cs->font_size, 30.0);
    ck_int("bolder weight", (long)cs->font_weight, 800);
    ck_int("italic font-style", (long)cs->font_style, 1);
    ck_int("text-align right", (long)cs->text_align, 1);
    ck_int("white-space pre", (long)cs->white_space, 1);
    ck_int("text-decoration underline", (long)cs->text_decoration, 1);
    ck_float("line-height px to multiplier", cs->line_height, 1.0);
    ck_str("inherited color_id set", fc_intern_str(&h.t, cs->color_id), "#112233");
    cs = fc_style_for(&set, textn);
    ck_float("percent font-size", cs->font_size, 24.0);
    ck_float("line-height multiplier", cs->line_height, 2.0);
    ck_int("numeric weight", (long)cs->font_weight, 300);
    ck_str("sibling color_id black", fc_intern_str(&h.t, cs->color_id), "#000000");
    fc_style_drop(&set);
    hdrop(&h);
}

static void t_box_model(void) {
    harness h;
    fc_style_set set;
    fc_node_id a, b, c;
    const fc_computed *cs;
    const char *css =
        ".a { width: 120px; height: 50%; min-width: 40px; max-width: 300px; }\n"
        ".b { width: 120px; height: 80px; padding: 10px; border: 2px solid #000; "
        "box-sizing: border-box; }\n"
        ".c { width: auto; height: auto; min-height: 10px; }\n";
    hinit(&h);
    a = el(&h, "div", h.body);
    fc_dom_set_attr(&h.doc, a, "class", "a");
    b = el(&h, "div", h.body);
    fc_dom_set_attr(&h.doc, b, "class", "b");
    c = el(&h, "div", h.body);
    fc_dom_set_attr(&h.doc, c, "class", "c");
    ck_int("box compute", compute(&h, &set, css, "", 800u, 600u), 0);
    cs = fc_style_for(&set, a);
    ck_float("width px", cs->width, 120.0);
    ck_float("height percent viewport", cs->height, 300.0);
    ck_float("min-width", cs->min_width, 40.0);
    ck_float("max-width", cs->max_width, 300.0);
    ck_float("max-height default none", cs->max_height, -1.0);
    cs = fc_style_for(&set, b);
    ck_int("box-sizing border-box", (long)cs->box_sizing, 1);
    ck_float("border-box content width", cs->width, 96.0);
    ck_float("border-box content height", cs->height, 56.0);
    ck_float("border width", cs->border_width[0], 2.0);
    ck_float("padding", cs->padding[0], 10.0);
    cs = fc_style_for(&set, c);
    ck_float("auto width -1", cs->width, -1.0);
    ck_float("auto height -1", cs->height, -1.0);
    ck_float("min-height", cs->min_height, 10.0);
    fc_style_drop(&set);
    hdrop(&h);
}

static void t_position_float(void) {
    harness h;
    fc_style_set set;
    fc_node_id a;
    const fc_computed *cs;
    const char *css =
        ".a { position: absolute; top: 10px; right: 20px; bottom: auto; left: 0px; "
        "float: left; clear: both; z-index: 5; opacity: 0.5; overflow: hidden; "
        "visibility: hidden; }\n"
        ".b { position: fixed; float: right; clear: left; z-index: auto; opacity: 2; "
        "overflow: scroll; }\n";
    hinit(&h);
    a = el(&h, "div", h.body);
    fc_dom_set_attr(&h.doc, a, "class", "a");
    ck_int("pos compute", compute(&h, &set, css, "", 800u, 600u), 0);
    cs = fc_style_for(&set, a);
    ck_int("position absolute", (long)cs->position, (long)FC_POS_ABSOLUTE);
    ck_float("top", cs->top, 10.0);
    ck_float("right", cs->right, 20.0);
    ck_float("bottom auto", cs->bottom, -1.0);
    ck_float("left", cs->left, 0.0);
    ck_int("float left", (long)cs->float_mode, 1);
    ck_int("clear both", (long)cs->clear, 3);
    ck_int("z-index", (long)cs->z_index, 5);
    ck_float("opacity", cs->opacity, 0.5);
    ck_int("overflow hidden", (long)cs->overflow, 1);
    ck_int("visibility hidden", (long)cs->visibility, 1);
    /* second element in a separate document */
    hdrop(&h);
    hinit(&h);
    a = el(&h, "div", h.body);
    fc_dom_set_attr(&h.doc, a, "class", "b");
    ck_int("pos2 compute", compute(&h, &set, css, "", 800u, 600u), 0);
    cs = fc_style_for(&set, a);
    ck_int("position fixed", (long)cs->position, (long)FC_POS_FIXED);
    ck_int("float right", (long)cs->float_mode, 2);
    ck_int("clear left", (long)cs->clear, 1);
    ck_int("z-index auto", (long)cs->z_index, 0);
    ck_float("opacity clamp", cs->opacity, 1.0);
    ck_int("overflow scroll", (long)cs->overflow, 3);
    fc_style_drop(&set);
    hdrop(&h);
}

static void t_flex_grid(void) {
    harness h;
    fc_style_set set;
    fc_node_id a;
    const fc_computed *cs;
    const char *css =
        ".a { display: flex; flex-direction: column; justify-content: space-between; "
        "align-items: center; flex-wrap: wrap; gap: 12px; flex-grow: 2; flex-basis: 100px; "
        "grid-template-columns: 1fr 2fr; grid-template-rows: auto 1fr; }\n"
        ".b { display: inline-flex; flex: 2 1 50px; flex-flow: row wrap; align-items: stretch; "
        "justify-content: center; }\n";
    hinit(&h);
    a = el(&h, "div", h.body);
    fc_dom_set_attr(&h.doc, a, "class", "a");
    ck_int("flex compute", compute(&h, &set, css, "", 800u, 600u), 0);
    cs = fc_style_for(&set, a);
    ck_int("display flex", (long)cs->display, (long)FC_DISPLAY_FLEX);
    ck_int("flex-direction column", (long)cs->flex_direction, 2);
    ck_int("justify space-between", (long)cs->justify_content, 3);
    ck_int("align-items center", (long)cs->align_items, 2);
    ck_int("flex-wrap wrap", (long)cs->flex_wrap, 1);
    ck_float("gap", cs->gap, 12.0);
    ck_int("flex-grow", (long)cs->flex_grow, 2);
    ck_float("flex-basis", cs->flex_basis, 100.0);
    ck_str("grid-template-columns", fc_intern_str(&h.t, cs->grid_columns_id), "1fr 2fr");
    ck_str("grid-template-rows", fc_intern_str(&h.t, cs->grid_rows_id), "auto 1fr");
    hdrop(&h);
    hinit(&h);
    a = el(&h, "div", h.body);
    fc_dom_set_attr(&h.doc, a, "class", "b");
    ck_int("flex2 compute", compute(&h, &set, css, "", 800u, 600u), 0);
    cs = fc_style_for(&set, a);
    ck_int("display inline-flex", (long)cs->display, (long)FC_DISPLAY_FLEX);
    ck_int("flex grow shorthand", (long)cs->flex_grow, 2);
    ck_float("flex basis shorthand", cs->flex_basis, 50.0);
    ck_int("flex-flow direction", (long)cs->flex_direction, 0);
    ck_int("flex-flow wrap", (long)cs->flex_wrap, 1);
    ck_int("align stretch", (long)cs->align_items, 0);
    ck_int("justify center", (long)cs->justify_content, 2);
    fc_style_drop(&set);
    hdrop(&h);
}

static void t_colors_background(void) {
    harness h;
    fc_style_set set;
    fc_node_id a, b;
    const fc_computed *cs;
    const char *css =
        ".a { color: #abc; background-color: rgba(10, 20, 30, 0.5); }\n"
        ".b { color: red; background: #00ff00; background-image: linear-gradient(90deg, #ff0000, "
        "#0000ff); }\n"
        ".c { background: linear-gradient(to right, #111111, #222222); color: transparent; }\n";
    hinit(&h);
    a = el(&h, "div", h.body);
    fc_dom_set_attr(&h.doc, a, "class", "a");
    b = el(&h, "div", h.body);
    fc_dom_set_attr(&h.doc, b, "class", "b");
    ck_int("color compute", compute(&h, &set, css, "", 800u, 600u), 0);
    cs = fc_style_for(&set, a);
    ck_float("hex3 r", cs->color.r, 0xaa / 255.0);
    ck_float("hex3 g", cs->color.g, 0xbb / 255.0);
    ck_float("hex3 b", cs->color.b, 0xcc / 255.0);
    ck_str("color_id hex", fc_intern_str(&h.t, cs->color_id), "#aabbcc");
    ck_float("rgba r", cs->background_color.r, 10.0 / 255.0);
    ck_float("rgba g", cs->background_color.g, 20.0 / 255.0);
    ck_float("rgba b", cs->background_color.b, 30.0 / 255.0);
    ck_float("rgba a", cs->background_color.a, 0.5);
    cs = fc_style_for(&set, b);
    ck_float("named red", cs->color.r, 1.0);
    ck_float("bg shorthand green", cs->background_color.g, 1.0);
    ck_float("bg shorthand red 0", cs->background_color.r, 0.0);
    ck_str("gradient interned", fc_intern_str(&h.t, cs->background_image),
           "linear-gradient(90deg, #ff0000, #0000ff)");
    hdrop(&h);
    hinit(&h);
    a = el(&h, "div", h.body);
    fc_dom_set_attr(&h.doc, a, "class", "c");
    ck_int("color3 compute", compute(&h, &set, css, "", 800u, 600u), 0);
    cs = fc_style_for(&set, a);
    ck_str("bg gradient shorthand", fc_intern_str(&h.t, cs->background_image),
           "linear-gradient(to right, #111111, #222222)");
    ck_float("transparent alpha", cs->color.a, 0.0);
    fc_style_drop(&set);
    hdrop(&h);
}

static void t_media_inline_css(void) {
    harness h;
    fc_style_set set;
    fc_node_id p;
    const fc_computed *cs;
    const char *media =
        "p { color: #0000ff; }\n"
        "@media (min-width: 700px) { p { color: #00ff00; } }\n";
    hinit(&h);
    p = el(&h, "p", h.body);
    ck_int("media wide compute", compute(&h, &set, media, "", 800u, 600u), 0);
    cs = fc_style_for(&set, p);
    ck_float("media wide green", cs->color.g, 1.0);
    ck_float("media wide blue 0", cs->color.b, 0.0);
    fc_style_drop(&set);
    ck_int("media narrow compute", compute(&h, &set, media, "", 500u, 600u), 0);
    cs = fc_style_for(&set, p);
    ck_float("media narrow blue", cs->color.b, 1.0);
    ck_float("media narrow green 0", cs->color.g, 0.0);
    fc_style_drop(&set);
    /* inline_css lower precedence than author sheet */
    {
        const char *author = "p { color: #ff0000; }";
        const char *extra = "p { color: #00ff00; }";
        ck_int("inline css compute", compute(&h, &set, author, extra, 800u, 600u), 0);
        cs = fc_style_for(&set, p);
        ck_float("author beats --css r", cs->color.r, 1.0);
        ck_float("author beats --css g", cs->color.g, 0.0);
        fc_style_drop(&set);
    }
    hdrop(&h);
    hinit(&h);
    p = el(&h, "p", h.body);
    {
        const char *extra = "p { color: #00ff00; margin: 3px 4px; }";
        ck_int("inline css only compute", compute(&h, &set, "", extra, 800u, 600u), 0);
        cs = fc_style_for(&set, p);
        ck_float("--css applies green", cs->color.g, 1.0);
        ck_float("--css margin", cs->margin[0], 3.0);
        ck_float("--css margin right", cs->margin[1], 4.0);
        fc_style_drop(&set);
    }
    hdrop(&h);
}

static void t_selectors_specificity(void) {
    harness h;
    fc_style_set set;
    fc_node_id d, p, s;
    const fc_computed *cs;
    const char *css =
        "div p { color: #ff0000; }\n"
        "p { color: #00ff00; }\n"
        ".box p { color: #0000ff; }\n"
        "div > p { font-size: 22px; }\n"
        ".box { font-size: 18px; }\n";
    hinit(&h);
    d = el(&h, "div", h.body);
    fc_dom_set_attr(&h.doc, d, "class", "box");
    p = el(&h, "p", d);
    s = el(&h, "p", h.body);
    ck_int("selectors compute", compute(&h, &set, css, "", 800u, 600u), 0);
    cs = fc_style_for(&set, p);
    ck_float("descendant class wins blue", cs->color.b, 1.0);
    ck_float("child selector font-size", cs->font_size, 22.0);
    cs = fc_style_for(&set, s);
    ck_float("non-descendant p green", cs->color.g, 1.0);
    ck_float("non-child font 16", cs->font_size, 16.0);
    fc_style_drop(&set);
    hdrop(&h);
}

static void t_shadow_and_misc(void) {
    harness h;
    fc_style_set set;
    fc_node_id a;
    const fc_computed *cs;
    const char *css =
        ".a { box-shadow: 2px 3px 5px #112233; font: 14px/1.6 sans-serif; }\n"
        ".b { box-shadow: none; }\n";
    hinit(&h);
    a = el(&h, "div", h.body);
    fc_dom_set_attr(&h.doc, a, "class", "a");
    ck_int("shadow compute", compute(&h, &set, css, "", 800u, 600u), 0);
    cs = fc_style_for(&set, a);
    ck_int("has shadow", (long)cs->has_shadow, 1);
    ck_float("shadow x", cs->shadow_x, 2.0);
    ck_float("shadow y", cs->shadow_y, 3.0);
    ck_float("shadow blur", cs->shadow_blur, 5.0);
    ck_float("shadow color r", cs->shadow_color.r, 0x11 / 255.0);
    ck_float("font shorthand size", cs->font_size, 14.0);
    ck_float("font shorthand line-height", cs->line_height, 1.6);
    ck_int("lookup out of range", fc_style_for(&set, 9999u) == (const fc_computed *)0 ? 1 : 0, 1);
    fc_style_drop(&set);
    ck_int("drop node_count", (long)set.node_count, 0);
    hdrop(&h);
}

static void t_multi_selector_decl(void) {
    harness h;
    fc_style_set set;
    fc_node_id a, b;
    const fc_computed *cs;
    const char *css =
        "div, span, p { color: #ff0000; font-size: 20px; margin-left: 3px; }\n"
        ".first, .second, .third, .fourth { padding-top: 4px; padding-left: 8px; opacity: 0.25; }\n"
        ".hit, #target, article { color: #00ff00; margin-left: 9px; font-weight: 700; }\n";
    hinit(&h);
    a = el(&h, "p", h.body);
    fc_dom_set_attr(&h.doc, a, "class", "third");
    fc_dom_set_attr(&h.doc, a, "id", "target");
    b = el(&h, "div", h.body);
    fc_dom_set_attr(&h.doc, b, "class", "first");
    ck_int("multi compute", compute(&h, &set, css, "", 800u, 600u), 0);
    cs = fc_style_for(&set, a);
    ck_float("multi rule3 selector2 color r", cs->color.r, 0.0);
    ck_float("multi rule3 selector2 color g", cs->color.g, 1.0);
    ck_float("multi rule1 selector3 font-size", cs->font_size, 20.0);
    ck_float("multi rule3 decl2 margin-left", cs->margin[3], 9.0);
    ck_float("multi rule2 decl1 padding-top", cs->padding[0], 4.0);
    ck_float("multi rule2 decl2 padding-left", cs->padding[3], 8.0);
    ck_float("multi rule2 decl3 opacity", cs->opacity, 0.25);
    ck_int("multi rule3 decl3 font-weight", (long)cs->font_weight, 700);
    cs = fc_style_for(&set, b);
    ck_float("multi div selector1 color r", cs->color.r, 1.0);
    ck_float("multi div margin-left", cs->margin[3], 3.0);
    ck_float("multi div padding-left", cs->padding[3], 8.0);
    fc_style_drop(&set);
    hdrop(&h);
}

static void t_selftest(void) {
    g_checks++;
    if (fc_style_selftest() != 0) {
        printf("FAIL selftest\n");
        g_fails++;
    }
}
'''

DRIVER_MAIN = r'''
int main(int argc, char **argv) {
    const char *which = argc > 1 ? argv[1] : "all";
    (void)argv;
    if (strcmp(which, "all") == 0 || strcmp(which, "ua_defaults") == 0)
        t_ua_defaults();
    if (strcmp(which, "all") == 0 || strcmp(which, "cascade") == 0)
        t_cascade();
    if (strcmp(which, "all") == 0 || strcmp(which, "inheritance") == 0)
        t_inheritance();
    if (strcmp(which, "all") == 0 || strcmp(which, "shorthands") == 0)
        t_shorthands();
    if (strcmp(which, "all") == 0 || strcmp(which, "fonts_text") == 0)
        t_fonts_text();
    if (strcmp(which, "all") == 0 || strcmp(which, "box_model") == 0)
        t_box_model();
    if (strcmp(which, "all") == 0 || strcmp(which, "position_float") == 0)
        t_position_float();
    if (strcmp(which, "all") == 0 || strcmp(which, "flex_grid") == 0)
        t_flex_grid();
    if (strcmp(which, "all") == 0 || strcmp(which, "colors_background") == 0)
        t_colors_background();
    if (strcmp(which, "all") == 0 || strcmp(which, "media_inline_css") == 0)
        t_media_inline_css();
    if (strcmp(which, "all") == 0 || strcmp(which, "selectors_specificity") == 0)
        t_selectors_specificity();
    if (strcmp(which, "all") == 0 || strcmp(which, "shadow_and_misc") == 0)
        t_shadow_and_misc();
    if (strcmp(which, "all") == 0 || strcmp(which, "multi_selector_decl") == 0)
        t_multi_selector_decl();
    if (strcmp(which, "all") == 0 || strcmp(which, "selftest") == 0)
        t_selftest();
    printf("%s (%d checks, %d failed)\n", g_fails == 0 ? "OK" : "FAILED", g_checks, g_fails);
    return g_fails == 0 ? 0 : 1;
}
'''

TESTS = [
    "selftest",
    "ua_defaults",
    "cascade",
    "inheritance",
    "shorthands",
    "fonts_text",
    "box_model",
    "position_float",
    "flex_grid",
    "colors_background",
    "media_inline_css",
    "selectors_specificity",
    "shadow_and_misc",
    "multi_selector_decl",
]


@pytest.fixture(scope="session")
def style_binary(tmp_path_factory):
    build = tmp_path_factory.mktemp("style_build")
    inc = str(INCLUDE)
    (build / "mock_dom.cp").write_text(MOCK_DOM.replace("<INC>", inc))
    (build / "mock_css.cp").write_text(MOCK_CSS.replace("<INC>", inc))
    driver = DRIVER_HEAD.replace("<INC>", inc) + DRIVER_TESTS + DRIVER_MAIN
    (build / "driver.cp").write_text(driver)
    sources = [
        str(APP / "src" / "base" / "fc_base.cp"),
        *sorted(str(p) for p in (APP / "src" / "style").glob("*.cp")),
        str(build / "mock_dom.cp"),
        str(build / "mock_css.cp"),
        str(build / "driver.cp"),
    ]
    out = build / "style_tests"
    cmd = [
        _find_cplus(),
        "--default",
        "--no-werror",
        "--sanitize=none",
        "-I",
        inc,
        *sources,
        "-lm",
        "-o",
        str(out),
    ]
    proc = subprocess.run(cmd, capture_output=True, text=True, timeout=240)
    assert proc.returncode == 0, f"compile failed:\n{proc.stdout}\n{proc.stderr}"
    return out


@pytest.mark.parametrize("name", TESTS)
def test_style(style_binary, name):
    proc = subprocess.run([str(style_binary), name], capture_output=True, text=True, timeout=60)
    assert proc.returncode == 0, f"{name} failed:\n{proc.stdout}\n{proc.stderr}"
    assert "OK" in proc.stdout, proc.stdout


def test_style_sources_present():
    style_dir = APP / "src" / "style"
    names = sorted(p.name for p in style_dir.glob("*.cp"))
    assert "fc_style.cp" in names
    assert "fc_style_ua.cp" in names
