#!/usr/bin/env python3
"""Tests for the cplus-browser CSS module (fc_css.hp): tokenizer, stylesheet
parser, selectors (type/class/id/attr/combinators/:is/:where/:not/:has/:nth-*),
specificity, media queries, value helpers and the UA stylesheet.

Builds a small C+ 0.4.0-alpha test driver against src/css/*.cp + src/base/
fc_base.cp (with stub fc_dom accessors over the frozen fc_document layout),
then drives it over stdin.  Zero external network; scratch lives in /tmp.

Run: python3 -m pytest tests/cplus-browser/test_css.py -q
"""
from __future__ import annotations

import hashlib
import os
import subprocess
import tempfile
from pathlib import Path

import pytest

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
APP = ROOT / "apps" / "cplus-browser"
SRC = APP / "src"
CSS_DIR = SRC / "css"
INCLUDE = SRC / "include"
BASE = SRC / "base" / "fc_base.cp"

TAB = chr(9)
NL = chr(10)

CSS_SOURCES = [
    CSS_DIR / "fc_css_token.cp",
    CSS_DIR / "fc_css_selector.cp",
    CSS_DIR / "fc_css_values.cp",
    CSS_DIR / "fc_css_media.cp",
    CSS_DIR / "fc_css_parse.cp",
    CSS_DIR / "fc_css_ua.cp",
]


def _find_cplus() -> str:
    env = os.environ.get("CPLUS")
    if env and os.path.isfile(env):
        return env
    candidates = [
        Path.home() / ".capy" / "work" / "cplus-sdk-0.4.0" / "bin" / "c+",
        Path.home() / ".capy" / "work" / "cplus-sdk" / "bin" / "c+",
    ]
    for c in candidates:
        if c.is_file() and os.access(c, os.X_OK):
            return str(c)
    return "c+"


DRIVER_SOURCE = r'''
/* fc_css test driver — built by tests/cplus-browser/test_css.py */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "__INTERNAL_HEADER__"

static void nl(void) { putchar(10); }

/* ---- minimal fc_dom implementation over the frozen fc_document layout ---- */
int fc_dom_init(fc_document *doc, fc_intern *intern) {
    memset(doc, 0, sizeof(*doc));
    doc->intern = intern;
    if (fc_arena_init(&doc->nodes, 256u) != 0) return -1;
    if (fc_arena_init(&doc->attrs, 256u) != 0) return -1;
    if (fc_arena_init(&doc->text, 256u) != 0) return -1;
    doc->root = FC_NONE_ID;
    return 0;
}
void fc_dom_drop(fc_document *doc) {
    fc_arena_drop(&doc->nodes);
    fc_arena_drop(&doc->attrs);
    fc_arena_drop(&doc->text);
}
const fc_node *fc_dom_node(const fc_document *doc, fc_node_id id) {
    if (doc == (const fc_document *)0 || id == FC_NONE_ID) return (const fc_node *)0;
    if ((id + 1u) * (uint32_t)sizeof(fc_node) > doc->nodes.len) return (const fc_node *)0;
    return (const fc_node *)fc_arena_ptr(&doc->nodes, id * (uint32_t)sizeof(fc_node));
}
const char *fc_dom_tag(const fc_document *doc, fc_node_id id) {
    const fc_node *n = fc_dom_node(doc, id);
    if (n == (const fc_node *)0 || doc->intern == (fc_intern *)0) return "";
    return fc_intern_str(doc->intern, n->tag_id);
}
const char *fc_dom_get_attr(const fc_document *doc, fc_node_id id, const char *name) {
    const fc_node *n = fc_dom_node(doc, id);
    uint32_t i;
    if (n == (const fc_node *)0 || doc->intern == (fc_intern *)0) return "";
    for (i = 0u; i < n->attr_count; i++) {
        const fc_attr *a = (const fc_attr *)fc_arena_ptr(&doc->attrs,
            n->attrs_off + i * (uint32_t)sizeof(fc_attr));
        if (a == (const fc_attr *)0) continue;
        if (strcmp(fc_intern_str(doc->intern, a->name_id), name) == 0) {
            const char *v = (const char *)fc_arena_ptr(&doc->text, a->value_off);
            return (v == (const char *)0) ? "" : v;
        }
    }
    return "";
}

/* ---- fixture DOM ---- */
typedef struct fx {
    fc_document doc;
    fc_intern intern;
} fx;

static fc_node_id mk(fx *f, fc_node_id parent, const char *tag) {
    uint32_t noff = fc_arena_alloc(&f->doc.nodes, (uint32_t)sizeof(fc_node));
    fc_node *n;
    fc_node_id id;
    if (noff == FC_NONE_ID) return FC_NONE_ID;
    id = noff / (uint32_t)sizeof(fc_node);
    n = (fc_node *)fc_arena_ptr(&f->doc.nodes, noff);
    if (n == (fc_node *)0) return FC_NONE_ID;
    memset(n, 0, sizeof(*n));
    n->kind = FC_NODE_ELEMENT;
    n->tag_id = fc_intern_cstr(&f->intern, tag);
    n->parent = parent;
    n->first_child = FC_NONE_ID;
    n->last_child = FC_NONE_ID;
    n->prev_sibling = FC_NONE_ID;
    n->next_sibling = FC_NONE_ID;
    n->attrs_off = 0u;
    n->attr_count = 0u;
    if (parent != FC_NONE_ID) {
        fc_node *pn = (fc_node *)fc_arena_ptr(&f->doc.nodes,
            parent * (uint32_t)sizeof(fc_node));
        if (pn != (fc_node *)0) {
            if (pn->last_child != FC_NONE_ID) {
                fc_node *ln = (fc_node *)fc_arena_ptr(&f->doc.nodes,
                    pn->last_child * (uint32_t)sizeof(fc_node));
                if (ln != (fc_node *)0) ln->next_sibling = id;
                n->prev_sibling = pn->last_child;
            } else {
                pn->first_child = id;
            }
            pn->last_child = id;
        }
    }
    return id;
}

static void setattr(fx *f, fc_node_id id, const char *name, const char *val) {
    fc_node *n = (fc_node *)fc_arena_ptr(&f->doc.nodes, id * (uint32_t)sizeof(fc_node));
    uint32_t oldc;
    uint32_t oldoff;
    uint32_t newoff;
    uint32_t vlen;
    uint32_t voff;
    fc_attr *dst;
    uint32_t i;
    if (n == (fc_node *)0) return;
    oldc = n->attr_count;
    oldoff = n->attrs_off;
    newoff = fc_arena_alloc(&f->doc.attrs, (oldc + 1u) * (uint32_t)sizeof(fc_attr));
    if (newoff == FC_NONE_ID) return;
    dst = (fc_attr *)fc_arena_ptr(&f->doc.attrs, newoff);
    if (dst == (fc_attr *)0) return;
    for (i = 0u; i < oldc; i++) {
        const fc_attr *src = (const fc_attr *)fc_arena_ptr(&f->doc.attrs,
            oldoff + i * (uint32_t)sizeof(fc_attr));
        if (src != (const fc_attr *)0) dst[i] = *src;
    }
    vlen = (uint32_t)strlen(val);
    voff = fc_arena_copy(&f->doc.text, val, vlen);
    dst[oldc].name_id = fc_intern_cstr(&f->intern, name);
    dst[oldc].value_off = voff;
    dst[oldc].value_len = vlen;
    n->attrs_off = newoff;
    n->attr_count = oldc + 1u;
}

static fc_node_id N_HTML, N_HEAD, N_TITLE, N_BODY, N_BOX, N_P1, N_P2, N_P3, N_SPAN;
static fc_node_id N_LIST, N_LI1, N_LI2, N_LI3, N_LINK, N_INP1, N_INP2, N_EMPTY;
static fc_node_id N_SEC, N_P4;

static void build_fixture(fx *f) {
    memset(f, 0, sizeof(*f));
    fc_intern_init(&f->intern);
    fc_dom_init(&f->doc, &f->intern);
    N_HTML = mk(f, FC_NONE_ID, "html");
    f->doc.root = N_HTML;
    N_HEAD = mk(f, N_HTML, "head");
    N_TITLE = mk(f, N_HEAD, "title");
    N_BODY = mk(f, N_HTML, "body");
    setattr(f, N_BODY, "id", "main");
    setattr(f, N_BODY, "class", "page");
    N_BOX = mk(f, N_BODY, "div");
    setattr(f, N_BOX, "id", "box");
    setattr(f, N_BOX, "class", "card wide");
    setattr(f, N_BOX, "data-role", "panel");
    setattr(f, N_BOX, "lang", "en-US");
    N_P1 = mk(f, N_BOX, "p");
    setattr(f, N_P1, "id", "p1");
    setattr(f, N_P1, "class", "note first");
    setattr(f, N_P1, "data-x", "one");
    setattr(f, N_P1, "data-flag", "");
    N_P2 = mk(f, N_BOX, "p");
    setattr(f, N_P2, "id", "p2");
    setattr(f, N_P2, "class", "other");
    setattr(f, N_P2, "lang", "en");
    N_P3 = mk(f, N_BOX, "p");
    setattr(f, N_P3, "id", "p3");
    setattr(f, N_P3, "class", "note last");
    N_SPAN = mk(f, N_BOX, "span");
    setattr(f, N_SPAN, "id", "span1");
    setattr(f, N_SPAN, "class", "chip");
    setattr(f, N_SPAN, "data-x", "ONE");
    N_LIST = mk(f, N_BOX, "ul");
    setattr(f, N_LIST, "id", "list");
    N_LI1 = mk(f, N_LIST, "li");
    setattr(f, N_LI1, "id", "li1");
    setattr(f, N_LI1, "class", "item");
    N_LI2 = mk(f, N_LIST, "li");
    setattr(f, N_LI2, "id", "li2");
    setattr(f, N_LI2, "class", "item active");
    N_LI3 = mk(f, N_LIST, "li");
    setattr(f, N_LI3, "id", "li3");
    setattr(f, N_LI3, "class", "item");
    N_LINK = mk(f, N_BOX, "a");
    setattr(f, N_LINK, "id", "link1");
    setattr(f, N_LINK, "href", "https://example.test/a.png");
    setattr(f, N_LINK, "title", "Example");
    N_INP1 = mk(f, N_BOX, "input");
    setattr(f, N_INP1, "id", "inp1");
    setattr(f, N_INP1, "type", "text");
    setattr(f, N_INP1, "disabled", "");
    N_INP2 = mk(f, N_BOX, "input");
    setattr(f, N_INP2, "id", "inp2");
    setattr(f, N_INP2, "type", "checkbox");
    setattr(f, N_INP2, "checked", "");
    N_EMPTY = mk(f, N_BOX, "div");
    setattr(f, N_EMPTY, "id", "empty");
    N_SEC = mk(f, N_BODY, "section");
    setattr(f, N_SEC, "id", "sec1");
    N_P4 = mk(f, N_SEC, "p");
    setattr(f, N_P4, "id", "p4");
    setattr(f, N_P4, "class", "intro");
}

static fc_node_id lookup(const char *name) {
    if (strcmp(name, "html") == 0) return N_HTML;
    if (strcmp(name, "head") == 0) return N_HEAD;
    if (strcmp(name, "title") == 0) return N_TITLE;
    if (strcmp(name, "body") == 0) return N_BODY;
    if (strcmp(name, "box") == 0) return N_BOX;
    if (strcmp(name, "p1") == 0) return N_P1;
    if (strcmp(name, "p2") == 0) return N_P2;
    if (strcmp(name, "p3") == 0) return N_P3;
    if (strcmp(name, "span") == 0) return N_SPAN;
    if (strcmp(name, "list") == 0) return N_LIST;
    if (strcmp(name, "li1") == 0) return N_LI1;
    if (strcmp(name, "li2") == 0) return N_LI2;
    if (strcmp(name, "li3") == 0) return N_LI3;
    if (strcmp(name, "link") == 0) return N_LINK;
    if (strcmp(name, "inp1") == 0) return N_INP1;
    if (strcmp(name, "inp2") == 0) return N_INP2;
    if (strcmp(name, "empty") == 0) return N_EMPTY;
    if (strcmp(name, "sec") == 0) return N_SEC;
    if (strcmp(name, "p4") == 0) return N_P4;
    return FC_NONE_ID;
}

/* ---- helpers ---- */
static int hexval(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int decode_hex(const char *hex, char *out, uint32_t cap) {
    uint32_t n = 0u;
    uint32_t i = 0u;
    while (hex[i] != 0 && hex[i + 1u] != 0) {
        int hi = hexval((int)(unsigned char)hex[i]);
        int lo = hexval((int)(unsigned char)hex[i + 1u]);
        if (hi < 0 || lo < 0) break;
        if (n + 1u >= cap) break;
        out[n++] = (char)((hi << 4) | lo);
        i += 2u;
    }
    out[n] = 0;
    return (int)n;
}

static void print_text(const char *s, uint32_t len) {
    uint32_t i;
    for (i = 0u; i < len; i++) putchar(s[i]);
}

static void print_decl(const fc_intern *t, const fc_decl *d) {
    printf("decl");
    putchar(9);
    fputs(fc_intern_str(t, d->prop_id), stdout);
    putchar(9);
    fputs(fc_intern_str(t, d->value_id), stdout);
    putchar(9);
    printf("%u", d->important);
    putchar(9);
    printf("%u", d->origin);
    nl();
}

static void cmd_parse(const char *css, uint32_t vw, uint32_t vh) {
    fc_stylesheet sheet;
    fc_intern t;
    uint32_t i;
    fc_intern_init(&t);
    if (fc_css_parse(&sheet, &t, css, (uint32_t)strlen(css), vw, vh) != 0) {
        puts("error=1");
        fc_intern_drop(&t);
        return;
    }
    printf("rules=%u", sheet.rule_count);
    nl();
    for (i = 0u; i < sheet.rule_count; i++) {
        const fc_rule *r = (const fc_rule *)fc_arena_ptr(&sheet.rules, i * (uint32_t)sizeof(fc_rule));
        uint32_t j;
        if (r == (const fc_rule *)0) continue;
        printf("rule=%u sel=%u decl=%u order=%u media=", i, r->selector_count, r->decl_count, r->order);
        if (r->media_len > 0u) {
            const char *mt = (const char *)fc_arena_ptr(&sheet.text, r->media_off);
            if (mt != (const char *)0) print_text(mt, r->media_len);
        } else {
            putchar('-');
        }
        nl();
        for (j = 0u; j < r->decl_count; j++) {
            const fc_decl *d = (const fc_decl *)fc_arena_ptr(&sheet.decls,
                r->decl_off + j * (uint32_t)sizeof(fc_decl));
            if (d == (const fc_decl *)0) continue;
            print_decl(&t, d);
        }
    }
    fc_css_drop(&sheet);
    fc_intern_drop(&t);
}

static void cmd_decls(const char *css, uint32_t origin) {
    fc_stylesheet sheet;
    fc_intern t;
    uint32_t off = FC_NONE_ID;
    uint32_t count = 0u;
    uint32_t j;
    fc_intern_init(&t);
    fc_css_parse(&sheet, &t, "", 0u, 800u, 600u);
    fc_css_parse_decl_list(&sheet, &t, css, (uint32_t)strlen(css), origin, &off, &count);
    printf("decls=%u", count);
    nl();
    for (j = 0u; j < count; j++) {
        const fc_decl *d = (const fc_decl *)fc_arena_ptr(&sheet.decls,
            off + j * (uint32_t)sizeof(fc_decl));
        if (d == (const fc_decl *)0) continue;
        print_decl(&t, d);
    }
    fc_css_drop(&sheet);
    fc_intern_drop(&t);
}

static void cmd_match(fx *f, const char *node_name, const char *selector) {
    fc_stylesheet sheet;
    fc_intern t;
    uint32_t off = FC_NONE_ID;
    uint32_t count = 0u;
    fc_specificity sp;
    fc_node_id node;
    int matched;
    fc_intern_init(&t);
    fc_css_parse(&sheet, &t, "", 0u, 800u, 600u);
    node = lookup(node_name);
    if (node == FC_NONE_ID) {
        puts("node=missing");
        fc_css_drop(&sheet);
        fc_intern_drop(&t);
        return;
    }
    if (fc_css_compile_selector_list(&sheet, selector, (uint32_t)strlen(selector), &off,
                                     &count, 0) != 0) {
        puts("compiled=0");
        fc_css_drop(&sheet);
        fc_intern_drop(&t);
        return;
    }
    matched = fc_css_selector_match_list(&sheet, off, count, &f->doc, node, &sp);
    printf("compiled=%u", count);
    nl();
    printf("match=%d", matched);
    nl();
    printf("spec=%u,%u,%u", sp.a, sp.b, sp.c);
    nl();
    fc_css_drop(&sheet);
    fc_intern_drop(&t);
}

static void cmd_spec(const char *selector) {
    fc_stylesheet sheet;
    fc_intern t;
    uint32_t off = FC_NONE_ID;
    uint32_t count = 0u;
    uint32_t i;
    fc_intern_init(&t);
    fc_css_parse(&sheet, &t, "", 0u, 800u, 600u);
    if (fc_css_compile_selector_list(&sheet, selector, (uint32_t)strlen(selector), &off,
                                     &count, 0) != 0) {
        puts("compiled=0");
        fc_css_drop(&sheet);
        fc_intern_drop(&t);
        return;
    }
    printf("compiled=%u", count);
    nl();
    for (i = 0u; i < count; i++) {
        fc_specificity sp;
        sp.a = 0u; sp.b = 0u; sp.c = 0u;
        fc_css_selector_specificity(&sheet, off + i * (uint32_t)sizeof(fc_sel), &sp);
        printf("spec=%u,%u,%u", sp.a, sp.b, sp.c);
        nl();
    }
    fc_css_drop(&sheet);
    fc_intern_drop(&t);
}

static void cmd_tokens(const char *src) {
    fc_css_lexer lx;
    fc_css_tok tok;
    int first = 1;
    int count = 0;
    fc_css_lexer_init(&lx, src, (uint32_t)strlen(src));
    printf("kinds=");
    while (fc_css_lexer_next(&lx, &tok)) {
        if (!first) putchar(',');
        printf("%u", tok.kind);
        first = 0;
        count++;
    }
    nl();
    printf("count=%d", count);
    nl();
}

static void cmd_color(const char *value) {
    fc_color c;
    c.r = 0.0f; c.g = 0.0f; c.b = 0.0f; c.a = 0.0f;
    if (fc_css_color_value(value, &c) != 0) {
        puts("ok=0");
        return;
    }
    puts("ok=1");
    printf("r=%d", (int)(c.r * 255.0f + 0.5f));
    nl();
    printf("g=%d", (int)(c.g * 255.0f + 0.5f));
    nl();
    printf("b=%d", (int)(c.b * 255.0f + 0.5f));
    nl();
    printf("a=%d", (int)(c.a * 255.0f + 0.5f));
    nl();
}

static void cmd_ua(void) {
    fc_stylesheet sheet;
    fc_intern t;
    uint32_t i;
    uint32_t j;
    uint32_t total = 0u;
    uint32_t bad_origin = 0u;
    fc_intern_init(&t);
    if (fc_css_ua_attach(&t, &sheet, 800u, 600u) != 0) {
        puts("error=1");
        fc_intern_drop(&t);
        return;
    }
    printf("rules=%u", sheet.rule_count);
    nl();
    for (i = 0u; i < sheet.rule_count; i++) {
        const fc_rule *r = (const fc_rule *)fc_arena_ptr(&sheet.rules, i * (uint32_t)sizeof(fc_rule));
        if (r == (const fc_rule *)0) continue;
        for (j = 0u; j < r->decl_count; j++) {
            const fc_decl *d = (const fc_decl *)fc_arena_ptr(&sheet.decls,
                r->decl_off + j * (uint32_t)sizeof(fc_decl));
            if (d == (const fc_decl *)0) continue;
            total++;
            if (d->origin != FC_ORIGIN_UA) bad_origin++;
        }
    }
    printf("decls=%u", total);
    nl();
    printf("bad_origin=%u", bad_origin);
    nl();
    fc_css_drop(&sheet);
    fc_intern_drop(&t);
}

int main(void) {
    fx f;
    char line[65536];
    char decoded[32768];
    build_fixture(&f);
    while (fgets(line, (int)sizeof(line), stdin) != (char *)0) {
        size_t n = strlen(line);
        while (n > 0u && (line[n - 1u] == 10 || line[n - 1u] == 13)) line[--n] = 0;
        if (n == 0u) continue;
        if (strcmp(line, "selftest") == 0) {
            int rc = fc_css_selftest();
            printf("selftest_rc=%d", rc);
            nl();
        } else if (strcmp(line, "ua") == 0) {
            cmd_ua();
        } else if (strncmp(line, "parse ", 6) == 0) {
            decode_hex(line + 6, decoded, (uint32_t)sizeof(decoded));
            cmd_parse(decoded, 800u, 600u);
        } else if (strncmp(line, "parsevp ", 8) == 0) {
            char *p = line + 8;
            char *sp1 = strchr(p, ' ');
            if (sp1 != (char *)0) {
                unsigned long vw, vh;
                char *sp2;
                *sp1 = 0;
                vw = strtoul(p, (char **)0, 10);
                sp2 = strchr(sp1 + 1, ' ');
                if (sp2 != (char *)0) {
                    *sp2 = 0;
                    vh = strtoul(sp1 + 1, (char **)0, 10);
                    decode_hex(sp2 + 1, decoded, (uint32_t)sizeof(decoded));
                    cmd_parse(decoded, (uint32_t)vw, (uint32_t)vh);
                }
            }
        } else if (strncmp(line, "decls ", 6) == 0) {
            decode_hex(line + 6, decoded, (uint32_t)sizeof(decoded));
            cmd_decls(decoded, FC_ORIGIN_INLINE);
        } else if (strncmp(line, "match ", 6) == 0) {
            char *p = line + 6;
            char *sp = strchr(p, ' ');
            if (sp != (char *)0) {
                *sp = 0;
                cmd_match(&f, p, sp + 1);
            } else {
                puts("compiled=0");
            }
        } else if (strncmp(line, "spec ", 5) == 0) {
            cmd_spec(line + 5);
        } else if (strncmp(line, "media ", 6) == 0) {
            char *p = line + 6;
            char *sp = strchr(p, ' ');
            if (sp != (char *)0) {
                unsigned long vw, vh;
                char *sp2;
                *sp = 0;
                vw = strtoul(p, (char **)0, 10);
                sp2 = strchr(sp + 1, ' ');
                if (sp2 != (char *)0) {
                    *sp2 = 0;
                    vh = strtoul(sp + 1, (char **)0, 10);
                    decode_hex(sp2 + 1, decoded, (uint32_t)sizeof(decoded));
                    printf("match=%d", fc_css_media_matches(decoded, (uint32_t)strlen(decoded),
                                                             (uint32_t)vw, (uint32_t)vh));
                    nl();
                }
            }
        } else if (strncmp(line, "length ", 7) == 0) {
            char *p = line + 7;
            char *s1 = strchr(p, ' ');
            char *s2 = s1 ? strchr(s1 + 1, ' ') : (char *)0;
            char *s3 = s2 ? strchr(s2 + 1, ' ') : (char *)0;
            char *s4 = s3 ? strchr(s3 + 1, ' ') : (char *)0;
            if (s4 != (char *)0) {
                float fs, rs, vw, vh, px = 0.0f;
                *s1 = 0; *s2 = 0; *s3 = 0; *s4 = 0;
                fs = (float)atof(p);
                rs = (float)atof(s1 + 1);
                vw = (float)atof(s2 + 1);
                vh = (float)atof(s3 + 1);
                if (fc_css_parse_length(s4 + 1, fs, rs, vw, vh, &px) == 0) {
                    puts("ok=1");
                    printf("px=%.4f", px);
                    nl();
                } else {
                    puts("ok=0");
                }
            }
        } else if (strncmp(line, "gradient ", 9) == 0) {
            printf("has=%d", fc_css_has_gradient(line + 9));
            nl();
        } else if (strncmp(line, "kw ", 3) == 0) {
            char *p = line + 3;
            char *sp = strchr(p, ' ');
            if (sp != (char *)0) {
                *sp = 0;
                printf("match=%d", fc_css_is_keyword(sp + 1, p));
                nl();
            }
        } else if (strncmp(line, "normalize ", 10) == 0) {
            fc_intern t;
            uint32_t id;
            fc_intern_init(&t);
            id = fc_css_normalize_prop(&t, line + 10, (uint32_t)strlen(line + 10));
            printf("prop=%s", fc_intern_str(&t, id));
            nl();
            fc_intern_drop(&t);
        } else if (strncmp(line, "tokens ", 7) == 0) {
            decode_hex(line + 7, decoded, (uint32_t)sizeof(decoded));
            cmd_tokens(decoded);
        } else if (strncmp(line, "color ", 6) == 0) {
            cmd_color(line + 6);
        }
    }
    fc_dom_drop(&f.doc);
    fc_intern_drop(&f.intern);
    return 0;
}
'''


def _hex(text: str) -> str:
    return text.encode("utf-8").hex()


def _compile_driver() -> str:
    internal = str((CSS_DIR / "fc_css_internal.hp").resolve())
    source = DRIVER_SOURCE.replace("__INTERNAL_HEADER__", internal)
    parts = [source.encode()]
    for p in [BASE, *CSS_SOURCES]:
        parts.append(p.read_bytes())
    digest = hashlib.sha256(b"".join(parts)).hexdigest()[:16]
    out_dir = Path(tempfile.gettempdir()) / "fc_css_test"
    out_dir.mkdir(parents=True, exist_ok=True)
    binary = out_dir / f"css_driver_{digest}"
    if binary.is_file() and os.access(binary, os.X_OK):
        return str(binary)
    driver_path = out_dir / f"css_driver_{digest}.cp"
    driver_path.write_text(source)
    cmd = [
        _find_cplus(), "--default", "--no-werror", "--sanitize=none",
        "-I", str(INCLUDE), str(BASE),
        *[str(p) for p in CSS_SOURCES],
        str(driver_path), "-lm", "-o", str(binary),
    ]
    proc = subprocess.run(cmd, capture_output=True, text=True)
    if proc.returncode != 0:
        pytest.fail(
            "C+ compile failed:" + NL
            + NL.join(l for l in proc.stderr.splitlines() if "error" in l)[:4000]
        )
    return str(binary)


@pytest.fixture(scope="module")
def driver():
    return _compile_driver()


def _run(driver: str, *lines: str) -> str:
    proc = subprocess.run(
        [driver], input=NL.join(lines) + NL, capture_output=True, text=True
    )
    assert proc.returncode == 0, proc.stderr
    return proc.stdout


def _kv(stdout: str) -> dict:
    out = {}
    for line in stdout.splitlines():
        if "=" in line and TAB not in line:
            k, v = line.split("=", 1)
            out[k] = v
    return out


def _decls(stdout: str):
    rows = []
    for line in stdout.splitlines():
        if line.startswith("decl" + TAB):
            _, prop, value, imp, origin = line.split(TAB)
            rows.append((prop, value, int(imp), int(origin)))
    return rows


def _parse(driver: str, css: str, vw: int = 800, vh: int = 600) -> dict:
    if vw == 800 and vh == 600:
        out = _run(driver, f"parse {_hex(css)}")
    else:
        out = _run(driver, f"parsevp {vw} {vh} {_hex(css)}")
    kv = _kv(out)
    rules = []
    current = None
    for line in out.splitlines():
        if line.startswith("rule="):
            fields = dict(part.split("=", 1) for part in line.split(" ") if "=" in part)
            current = {
                "index": int(fields["rule"]),
                "sel": int(fields["sel"]),
                "decl": int(fields["decl"]),
                "order": int(fields["order"]),
                "media": line.split("media=", 1)[1],
                "decls": [],
            }
            rules.append(current)
    for line in out.splitlines():
        if line.startswith("decl" + TAB) and rules:
            rule_index = None
            # declarations follow their rule line; track the most recent rule
            pass
    idx = 0
    for line in out.splitlines():
        if line.startswith("rule="):
            idx = int(line.split("rule=", 1)[1].split(" ", 1)[0])
            continue
        if line.startswith("decl" + TAB) and idx < len(rules):
            _, prop, value, imp, origin = line.split(TAB)
            rules[idx]["decls"].append((prop, value, int(imp), int(origin)))
    kv["rule_list"] = rules
    return kv


def _match(driver: str, node: str, selector: str) -> dict:
    return _kv(_run(driver, f"match {node} {selector}"))


def _spec(driver: str, selector: str) -> list:
    out = _run(driver, f"spec {selector}")
    specs = []
    for line in out.splitlines():
        if line.startswith("spec="):
            specs.append(tuple(int(x) for x in line.split("=", 1)[1].split(",")))
    return specs


def _media(driver: str, prelude: str, vw: int = 800, vh: int = 600) -> bool:
    out = _run(driver, f"media {vw} {vh} {_hex(prelude)}")
    return _kv(out).get("match") == "1"


def _length(driver: str, value: str, fs=16, rs=16, vw=800, vh=600):
    out = _run(driver, f"length {fs} {rs} {vw} {vh} {value}")
    kv = _kv(out)
    return float(kv["px"]) if kv.get("ok") == "1" else None


# ------------------------------------------------------------------ tests ----


def test_selftest_passes(driver):
    proc = subprocess.run([driver], input="selftest" + NL, capture_output=True, text=True)
    assert proc.returncode == 0
    assert "selftest_rc=0" in proc.stdout
    assert "fc_css: PASS (0 failures)" in proc.stderr


def test_tokenizer_kinds(driver):
    out = _run(driver, f"tokens {_hex('div.a#b[href] > p { color: #fff; width: 12px; opacity: 50%; }')}")
    kv = _kv(out)
    kinds = [int(x) for x in kv["kinds"].split(",")]
    assert 2 in kinds   # IDENT
    assert 5 in kinds   # HASH
    assert 9 in kinds   # DIMENSION
    assert 10 in kinds  # PERCENTAGE
    assert int(kv["count"]) == len(kinds)


def test_tokenizer_strings_and_comments(driver):
    css = 'a[href="https://x"] { content: "hi"; /* c */ }'
    out = _run(driver, f"tokens {_hex(css)}")
    kv = _kv(out)
    kinds = [int(x) for x in kv["kinds"].split(",")]
    assert 6 in kinds   # STRING
    assert int(kv["count"]) > 8


def test_tokenizer_url_and_function(driver):
    kv = _kv(_run(driver, f"tokens {_hex('background: url(a.png); width: calc(100% - 4px);')}"))
    kinds = [int(x) for x in kv["kinds"].split(",")]
    assert 7 in kinds   # URL
    assert 3 in kinds   # FUNCTION (calc)


def test_tokenizer_escapes_and_bad_string(driver):
    kv = _kv(_run(driver, f"tokens {_hex('a\\:b \"unterminated')}"))
    kinds = [int(x) for x in kv["kinds"].split(",")]
    assert 2 in kinds            # IDENT
    assert 6 in kinds            # STRING (EOF-terminated)


def test_parse_basic_rule(driver):
    res = _parse(driver, "p { color: red; font-weight: bold; }")
    assert res["rules"] == "1"
    rule = res["rule_list"][0]
    assert rule["sel"] == 1 and rule["decl"] == 2
    assert rule["decls"] == [
        ("color", "red", 0, 2),
        ("font-weight", "bold", 0, 2),
    ]


def test_parse_multiple_selectors(driver):
    res = _parse(driver, "h1, h2, h3 { margin: 0 }")
    assert res["rule_list"][0]["sel"] == 3
    assert res["rule_list"][0]["decls"][0][:2] == ("margin", "0")


def test_parse_important_flag(driver):
    res = _parse(driver, "p { color: red !important; margin: 0 ! IMPORTANT }")
    decls = res["rule_list"][0]["decls"]
    assert decls[0] == ("color", "red", 1, 2)
    assert decls[1] == ("margin", "0", 1, 2)


def test_parse_value_whitespace_and_comments(driver):
    res = _parse(driver, "p { font:  bold   14px/1.5   sans-serif /* mid */ ; }")
    decl = res["rule_list"][0]["decls"][0]
    assert decl[0] == "font"
    assert decl[1] == "bold 14px/1.5 sans-serif"


def test_parse_custom_property(driver):
    res = _parse(driver, ":root { --accent: #0969da; }")
    decl = res["rule_list"][0]["decls"][0]
    assert decl[0] == "--accent" and decl[1] == "#0969da"


def test_parse_and_inline_origin(driver):
    out = _run(driver, f"decls {_hex('color: blue; padding: 4px 8px !important')}")
    assert "decls=2" in out
    decls = _decls(out)
    assert decls[0] == ("color", "blue", 0, 3)  # FC_ORIGIN_INLINE
    assert decls[1] == ("padding", "4px 8px", 1, 3)


def test_parse_rule_order(driver):
    res = _parse(driver, "a{color:red} b{color:blue} c{color:green}")
    assert [r["index"] for r in res["rule_list"]] == [0, 1, 2]
    assert [r["order"] for r in res["rule_list"]] == [0, 1, 2]


def test_media_rule_included_and_excluded(driver):
    css = (
        "@media (min-width: 700px) { .wide { color: green } } "
        "@media (max-width: 500px) { .narrow { color: red } } "
        ".always { color: blue }"
    )
    res = _parse(driver, css, 800, 600)
    assert res["rules"] == "2"
    assert "min-width: 700px" in res["rule_list"][0]["media"]
    assert res["rule_list"][1]["media"] == "-"


def test_media_rule_uses_viewport(driver):
    css = "@media (min-width: 700px) { .wide { color: green } }"
    assert _parse(driver, css, 800, 600)["rules"] == "1"
    assert _parse(driver, css, 500, 600)["rules"] == "0"


def test_nested_media_and_layer(driver):
    css = "@media screen { @media (min-width: 600px) { p { color: red } } }"
    res = _parse(driver, css, 800, 600)
    assert res["rules"] == "1"
    assert _parse(driver, css, 400, 600)["rules"] == "0"


def test_keyframes_and_font_face_are_skipped(driver):
    css = (
        "@keyframes spin { from { opacity: 0 } 50% { opacity: 0.5 } to { opacity: 1 } } "
        "@font-face { font-family: X; src: url(x.woff2) format('woff2'); } "
        "p { color: red }"
    )
    res = _parse(driver, css)
    assert res["rules"] == "1"
    assert res["rule_list"][0]["decls"][0][:2] == ("color", "red")


def test_supports_condition(driver):
    css_true = "@supports (display: grid) { div { display: grid } }"
    css_false = "@supports not (display: grid) { div { display: grid } }"
    assert _parse(driver, css_true)["rules"] == "1"
    assert _parse(driver, css_false)["rules"] == "0"


def test_parser_recovers_from_invalid_input(driver):
    css = (
        "/* lead */ p { color: red; ; broken } q { color: blue } } "
        "r { color: green }"
    )
    res = _parse(driver, css)
    assert res["rules"] == "3"
    assert [r["decls"][0][1] for r in res["rule_list"]] == ["red", "blue", "green"]


def test_parser_skips_unterminated_rule(driver):
    res = _parse(driver, "p { color: red")
    assert res["rules"] == "1"
    assert res["rule_list"][0]["decls"][0][:2] == ("color", "red")


def test_parser_empty_and_comment_only(driver):
    assert _parse(driver, "")["rules"] == "0"
    assert _parse(driver, "/* nothing here */")["rules"] == "0"


def test_parser_charset_and_import_skipped(driver):
    css = "@charset \"utf-8\"; @import url('x.css'); p { color: teal }"
    res = _parse(driver, css)
    assert res["rules"] == "1"
    assert res["rule_list"][0]["decls"][0][:2] == ("color", "teal")


def test_media_queries(driver):
    assert _media(driver, "(min-width: 600px)", 800, 600)
    assert not _media(driver, "(min-width: 900px)", 800, 600)
    assert _media(driver, "(max-width: 800px)", 800, 600)
    assert not _media(driver, "(max-width: 799px)", 800, 600)
    assert _media(driver, "(min-height: 600px)", 800, 600)
    assert not _media(driver, "(max-height: 599px)", 800, 600)
    assert _media(driver, "(width: 800px)", 800, 600)
    assert _media(driver, "(orientation: landscape)", 800, 600)
    assert not _media(driver, "(orientation: landscape)", 600, 800)
    assert _media(driver, "(orientation: portrait)", 600, 800)
    assert _media(driver, "screen")
    assert _media(driver, "all")
    assert _media(driver, "only screen")
    assert not _media(driver, "print")
    assert _media(driver, "not print")
    assert _media(driver, "print, screen")
    assert not _media(driver, "print, (min-width: 1000px)")
    assert _media(driver, "screen and (min-width: 600px) and (max-width: 1000px)")
    assert not _media(driver, "screen and (min-width: 900px)")
    assert _media(driver, "(width >= 600px)")
    assert not _media(driver, "(width > 900px)")
    assert _media(driver, "(400px <= width < 900px)")
    assert not _media(driver, "(prefers-color-scheme: dark)")
    assert _media(driver, "(prefers-color-scheme: light)")
    assert not _media(driver, "(unknown-feature: 3)")
    assert _media(driver, "")


def test_media_em_units(driver):
    assert _media(driver, "(min-width: 50em)", 800, 600)  # 50em = 800px at 16px
    assert not _media(driver, "(min-width: 51em)", 800, 600)


def test_specificity_table(driver):
    assert _spec(driver, "*") == [(0, 0, 0)]
    assert _spec(driver, "p") == [(0, 0, 1)]
    assert _spec(driver, ".a") == [(0, 1, 0)]
    assert _spec(driver, "#id") == [(1, 0, 0)]
    assert _spec(driver, "div.card#main") == [(1, 1, 1)]
    assert _spec(driver, "ul li.item") == [(0, 1, 2)]
    assert _spec(driver, "[data-x]") == [(0, 1, 0)]
    assert _spec(driver, '[data-x="a"]:hover') == [(0, 2, 0)]
    assert _spec(driver, "p::before") == [(0, 0, 2)]
    assert _spec(driver, ":is(#a, .b, p)") == [(1, 0, 0)]
    assert _spec(driver, ":where(#a, .b)") == [(0, 0, 0)]
    assert _spec(driver, "p:not(.a, #b)") == [(1, 0, 1)]
    assert _spec(driver, "p:has(> img.x)") == [(0, 1, 2)]
    assert _spec(driver, "p:nth-child(2n+1)") == [(0, 1, 1)]
    assert _spec(driver, "p:nth-child(2 of .a#b)") == [(1, 2, 1)]
    assert _spec(driver, "span, .note") == [(0, 0, 1), (0, 1, 0)]


def test_match_type_class_id(driver):
    assert _match(driver, "p1", "p")["match"] == "1"
    assert _match(driver, "p1", "div")["match"] == "0"
    assert _match(driver, "p1", ".note")["match"] == "1"
    assert _match(driver, "p1", ".first")["match"] == "1"
    assert _match(driver, "p1", ".last")["match"] == "0"
    assert _match(driver, "p1", "#p1")["match"] == "1"
    assert _match(driver, "p1", "#p2")["match"] == "0"
    assert _match(driver, "box", "*")["match"] == "1"
    assert _match(driver, "p1", "p.note#p1")["match"] == "1"


def test_match_case_insensitivity_of_tags(driver):
    assert _match(driver, "box", "DIV")["match"] == "1"
    assert _match(driver, "p1", "P.note")["match"] == "1"
    assert _match(driver, "p1", "DIV p")["match"] == "1"


def test_match_combinators(driver):
    assert _match(driver, "p1", "body p")["match"] == "1"
    assert _match(driver, "span", "html .chip")["match"] == "1"
    assert _match(driver, "p1", "div > p")["match"] == "1"
    assert _match(driver, "p1", "body > p")["match"] == "0"
    assert _match(driver, "p2", "p + p")["match"] == "1"
    assert _match(driver, "p1", "p + p")["match"] == "0"
    assert _match(driver, "span", "p ~ span")["match"] == "1"
    assert _match(driver, "p3", "span ~ p")["match"] == "0"
    assert _match(driver, "li3", "#li1 ~ li")["match"] == "1"
    assert _match(driver, "li1", "#li2 ~ li")["match"] == "0"


def test_match_attribute_operators(driver):
    assert _match(driver, "p1", "[data-x]")["match"] == "1"
    assert _match(driver, "p2", "[data-x]")["match"] == "0"
    assert _match(driver, "p1", '[data-x="one"]')["match"] == "1"
    assert _match(driver, "p1", '[data-x="two"]')["match"] == "0"
    assert _match(driver, "span", '[data-x="one"]')["match"] == "0"
    assert _match(driver, "span", '[data-x="one" i]')["match"] == "1"
    assert _match(driver, "p1", '[data-x^="o"]')["match"] == "1"
    assert _match(driver, "p1", '[data-x$="ne"]')["match"] == "1"
    assert _match(driver, "p1", '[data-x*="n"]')["match"] == "1"
    assert _match(driver, "p1", '[data-x*="zz"]')["match"] == "0"
    assert _match(driver, "p2", '[lang|="en"]')["match"] == "1"
    assert _match(driver, "box", '[lang|="en"]')["match"] == "1"
    assert _match(driver, "p2", '[lang|="fr"]')["match"] == "0"
    assert _match(driver, "li2", '[class~="active"]')["match"] == "1"
    assert _match(driver, "li2", '[class~="act"]')["match"] == "0"
    assert _match(driver, "p1", "[data-flag]")["match"] == "1"
    assert _match(driver, "p1", '[data-flag=""]')["match"] == "1"
    assert _match(driver, "link", '[href^="https"]')["match"] == "1"


def test_match_structural_pseudos(driver):
    assert _match(driver, "p1", "p:first-child")["match"] == "1"
    assert _match(driver, "p2", "p:first-child")["match"] == "0"
    assert _match(driver, "li3", "li:last-child")["match"] == "1"
    assert _match(driver, "li1", "li:first-child")["match"] == "1"
    assert _match(driver, "p4", ":only-child")["match"] == "1"
    assert _match(driver, "empty", ":only-child")["match"] == "0"
    assert _match(driver, "p1", "p:first-of-type")["match"] == "1"
    assert _match(driver, "p2", "p:first-of-type")["match"] == "0"
    assert _match(driver, "p3", "p:last-of-type")["match"] == "1"
    assert _match(driver, "html", ":root")["match"] == "1"
    assert _match(driver, "body", ":root")["match"] == "0"
    assert _match(driver, "empty", ":empty")["match"] == "1"
    assert _match(driver, "box", ":empty")["match"] == "0"
    assert _match(driver, "p1", ":empty")["match"] == "1"


def test_match_nth_formulas(driver):
    assert _match(driver, "li1", "li:nth-child(1)")["match"] == "1"
    assert _match(driver, "li2", "li:nth-child(2)")["match"] == "1"
    assert _match(driver, "li2", "li:nth-child(odd)")["match"] == "0"
    assert _match(driver, "li1", "li:nth-child(odd)")["match"] == "1"
    assert _match(driver, "li3", "li:nth-child(odd)")["match"] == "1"
    assert _match(driver, "li2", "li:nth-child(even)")["match"] == "1"
    assert _match(driver, "li3", "li:nth-child(2n+1)")["match"] == "1"
    assert _match(driver, "li3", "li:nth-child(-n+2)")["match"] == "0"
    assert _match(driver, "li2", "li:nth-child(-n+2)")["match"] == "1"
    assert _match(driver, "li3", "li:nth-last-child(1)")["match"] == "1"
    assert _match(driver, "li1", "li:nth-last-child(1)")["match"] == "0"
    assert _match(driver, "li2", "li:nth-of-type(2)")["match"] == "1"
    assert _match(driver, "li2", "li:nth-last-of-type(2)")["match"] == "1"
    assert _match(driver, "p2", "p:nth-of-type(2)")["match"] == "1"
    assert _match(driver, "p4", "p:nth-of-type(2)")["match"] == "0"


def test_match_nth_child_of_selector(driver):
    assert _match(driver, "p3", "p:nth-child(2 of .note)")["match"] == "1"
    assert _match(driver, "p2", "p:nth-child(2 of .note)")["match"] == "0"
    assert _match(driver, "p1", "p:nth-child(1 of .note)")["match"] == "1"


def test_match_is_where_not_has(driver):
    assert _match(driver, "p1", ":is(span, .note)")["match"] == "1"
    assert _match(driver, "p2", ":is(span, .note)")["match"] == "0"
    assert _match(driver, "span", ":where(.chip)")["match"] == "1"
    assert _match(driver, "p2", "p:not(.note)")["match"] == "1"
    assert _match(driver, "p1", "p:not(.note)")["match"] == "0"
    assert _match(driver, "box", "div:has(span)")["match"] == "1"
    assert _match(driver, "p1", "p:has(span)")["match"] == "0"
    assert _match(driver, "box", "div:has(> span.chip)")["match"] == "1"
    assert _match(driver, "body", "body:has(> div > p.note)")["match"] == "1"
    assert _match(driver, "p1", "p:has(+ p.other)")["match"] == "1"
    assert _match(driver, "p2", "p:has(+ p.other)")["match"] == "0"
    assert _match(driver, "p1", "p:has(~ span.chip)")["match"] == "1"
    assert _match(driver, "li1", "li:has(~ li.active)")["match"] == "1"
    assert _match(driver, "box", "div:not(:has(em))")["match"] == "1"


def test_match_state_and_form_pseudos(driver):
    assert _match(driver, "p1", ":hover")["match"] == "0"
    assert _match(driver, "p1", ":focus")["match"] == "0"
    assert _match(driver, "p1", ":active")["match"] == "0"
    assert _match(driver, "inp2", ":checked")["match"] == "1"
    assert _match(driver, "inp1", ":checked")["match"] == "0"
    assert _match(driver, "inp1", ":disabled")["match"] == "1"
    assert _match(driver, "inp1", ":enabled")["match"] == "0"
    assert _match(driver, "inp2", ":enabled")["match"] == "1"
    assert _match(driver, "inp1", ":required")["match"] == "0"
    assert _match(driver, "inp1", ":optional")["match"] == "1"
    assert _match(driver, "link", ":link")["match"] == "1"
    assert _match(driver, "link", ":any-link")["match"] == "1"
    assert _match(driver, "span", ":link")["match"] == "0"


def test_match_lang_and_child_language(driver):
    assert _match(driver, "p2", "p:lang(en)")["match"] == "1"
    assert _match(driver, "p2", "p:lang(fr)")["match"] == "0"
    assert _match(driver, "p1", "p:lang(en)")["match"] == "1"


def test_match_pseudo_elements_never_match(driver):
    assert _match(driver, "p1", "p::before")["match"] == "0"
    assert _match(driver, "p1", "p::after")["match"] == "0"
    assert _match(driver, "p1", "p:first-line")["match"] == "0"


def test_match_unknown_pseudo_never_matches(driver):
    assert _match(driver, "p1", "p:made-up-pseudo")["match"] == "0"


def test_match_selector_list_and_compile_count(driver):
    res = _match(driver, "p3", "span, .note")
    assert res["compiled"] == "2" and res["match"] == "1"
    res2 = _match(driver, "p2", "span, .note")
    assert res2["compiled"] == "2" and res2["match"] == "0"


def test_match_specificity_reported(driver):
    res = _match(driver, "box", "#box.card")
    assert res["match"] == "1"
    assert res["spec"] == "1,1,0"


def test_match_selector_with_comments(driver):
    assert _match(driver, "p1", "div /* c */ > p.note")["match"] == "1"


def test_invalid_selector_fails_compile(driver):
    res = _match(driver, "p1", "p > > span")
    assert res["compiled"] == "0"
    res2 = _match(driver, "p1", "[data-x=]")
    assert res2["compiled"] == "0"


def test_match_escaped_ident(driver):
    assert _match(driver, "box", "\\64 iv")["match"] == "1"


def test_lengths(driver):
    assert _length(driver, "12px") == 12.0
    assert _length(driver, "2em", fs=16) == 32.0
    assert _length(driver, "2em", fs=10) == 20.0
    assert _length(driver, "1.5rem", rs=20) == 30.0
    assert _length(driver, "50%", vw=800) == 400.0
    assert _length(driver, "10vw", vw=800) == 80.0
    assert _length(driver, "50vh", vh=600) == 300.0
    assert _length(driver, "10vmin", vw=800, vh=600) == 60.0
    assert _length(driver, "10vmax", vw=800, vh=600) == 80.0
    assert abs(_length(driver, "12pt") - 16.0) < 0.01
    assert abs(_length(driver, "1in") - 96.0) < 0.01
    assert abs(_length(driver, "2.54cm") - 96.0) < 0.01
    assert abs(_length(driver, "25.4mm") - 96.0) < 0.01
    assert _length(driver, "0") == 0.0
    assert _length(driver, "calc(100% - 20px)", vw=800) == 780.0
    assert _length(driver, "calc(2 * 5px + 1em)", fs=10) == 20.0
    assert _length(driver, "calc((10px + 5px) * 2)") == 30.0
    assert _length(driver, "auto") is None
    assert _length(driver, "10furlongs") is None
    assert _length(driver, "calc(10px + )") is None


def test_gradient_keyword_normalize(driver):
    assert _kv(_run(driver, "gradient linear-gradient(to right, red, blue)"))["has"] == "1"
    assert _kv(_run(driver, "gradient radial-gradient(circle, red, blue)"))["has"] == "1"
    assert _kv(_run(driver, "gradient repeating-linear-gradient(red, blue)"))["has"] == "1"
    assert _kv(_run(driver, "gradient url(img.png)"))["has"] == "0"
    assert _kv(_run(driver, "kw bold   Bold "))["match"] == "1"
    assert _kv(_run(driver, "kw none block"))["match"] == "0"
    assert _kv(_run(driver, "normalize  Background-Color "))["prop"] == "background-color"
    assert _kv(_run(driver, "normalize  --Custom-Prop "))["prop"] == "--custom-prop"


def test_colors(driver):
    def color(v):
        out = _run(driver, f"color {v}")
        kv = _kv(out)
        assert kv["ok"] == "1", v
        return (int(kv["r"]), int(kv["g"]), int(kv["b"]), int(kv["a"]))

    assert color("red") == (255, 0, 0, 255)
    assert color("rebeccapurple") == (102, 51, 153, 255)
    assert color("transparent") == (0, 0, 0, 0)
    assert color("#0969da") == (9, 105, 218, 255)
    assert color("#11223380") == (17, 34, 51, 128)
    assert color("rgb(255, 0, 0)") == (255, 0, 0, 255)
    assert color("rgba(0, 0, 0, 0.5)") == (0, 0, 0, 128)
    assert color("rgb(255 0 0 / 50%)") == (255, 0, 0, 128)
    assert color("hsl(120, 100%, 50%)") == (0, 255, 0, 255)
    assert color("hsl(0, 100%, 50%)") == (255, 0, 0, 255)
    assert color("hsla(240, 100%, 50%, 0.25)") == (0, 0, 255, 64)
    kv = _kv(_run(driver, "color notacolour"))
    assert kv["ok"] == "0"


def test_ua_stylesheet_parses(driver):
    kv = _kv(_run(driver, "ua"))
    assert int(kv["rules"]) >= 15
    assert int(kv["decls"]) >= 30
    assert kv["bad_origin"] == "0"
