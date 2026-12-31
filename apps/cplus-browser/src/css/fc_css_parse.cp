/* fc_css_parse.cp — stylesheet parser + module self-test.
 *
 * Token-driven CSS parser: qualified rules, declaration blocks, @media /
 * @layer / @supports (evaluated against the viewport), and every other
 * at-rule (@keyframes, @font-face, @container, @import, ...) skipped
 * cleanly.  Rules are stored in fc_stylesheet's arenas as fc_rule arrays;
 * selectors are compiled by fc_css_selector.cp and values are interned in
 * the shared FCIntern table.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "fc_css_internal.hp"

static void *fc_css_mem_alloc(size_t n) { return malloc(n); }
static void *fc_css_mem_calloc(size_t n, size_t size) { return calloc(n, size); }
static void *fc_css_mem_realloc(void *p, size_t n) { return realloc(p, n); }
static void fc_css_mem_free(void *p) { free(p); }

/* ------------------------------------------------------------------ */
/* growable byte buffer                                               */
/* ------------------------------------------------------------------ */

class CssBuf {
    char *data;
    uint32_t len;
    uint32_t cap;

    CssBuf(void) {
        this->data = (char *)0;
        this->len = 0u;
        this->cap = 0u;
    }

    void init(void) {
        this->data = (char *)0;
        this->len = 0u;
        this->cap = 0u;
    }

    void drop(void) {
        if (this->data != (char *)0)
            fc_css_mem_free(this->data);
        this->data = (char *)0;
        this->len = 0u;
        this->cap = 0u;
    }

    int append(const char *s, uint32_t n) {
        if (n == 0u)
            return 1;
        if (this->len + n + 1u > this->cap) {
            uint32_t ncap = this->cap == 0u ? 64u : this->cap;
            char *grown;
            while (ncap < this->len + n + 1u) {
                if (ncap > 0x3FFFFFFFu)
                    return 0;
                ncap *= 2u;
            }
            grown = (char *)fc_css_mem_realloc(this->data, ncap);
            if (grown == (char *)0)
                return 0;
            this->data = grown;
            this->cap = ncap;
        }
        memcpy(this->data + this->len, s, n);
        this->len += n;
        this->data[this->len] = '\0';
        return 1;
    }
};

static int css_is_ws(int c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

/* Strip comments, collapse whitespace outside strings and trim. */
static int css_clean_span(const char *src, uint32_t start, uint32_t end, CssBuf *out) {
    uint32_t i = start;
    int pending_ws = 0;
    while (i < end) {
        int c = (int)(unsigned char)src[i];
        if (c == '/' && i + 1u < end && src[i + 1u] == '*') {
            uint32_t q = i + 2u;
            while (q + 1u < end && !(src[q] == '*' && src[q + 1u] == '/'))
                q++;
            i = (q + 1u < end) ? q + 2u : end;
            pending_ws = 1;
            continue;
        }
        if (c == '"' || c == '\'') {
            uint32_t st = i;
            int quote = c;
            if (pending_ws && out->len > 0u)
                out->append( " ", 1u);
            pending_ws = 0;
            i++;
            while (i < end) {
                int cc = (int)(unsigned char)src[i];
                if (cc == '\\' && i + 1u < end) {
                    i += 2u;
                    continue;
                }
                if (cc == quote) {
                    i++;
                    break;
                }
                i++;
            }
            out->append( src + st, i - st);
            continue;
        }
        if (css_is_ws(c)) {
            pending_ws = 1;
            i++;
            continue;
        }
        if (pending_ws && out->len > 0u)
            out->append( " ", 1u);
        pending_ws = 0;
        out->append( src + i, 1u);
        i++;
    }
    return 1;
}

static int css_strip_important(CssBuf *b) {
    uint32_t n = b->len;
    uint32_t k;
    if (n < 9u || b->data == (char *)0)
        return 0;
    if (!fc_css_ieq_n(b->data + n - 9u, "important", 9u))
        return 0;
    k = n - 9u;
    while (k > 0u && css_is_ws((int)(unsigned char)b->data[k - 1u]))
        k--;
    if (k == 0u || b->data[k - 1u] != '!')
        return 0;
    k--;
    while (k > 0u && css_is_ws((int)(unsigned char)b->data[k - 1u]))
        k--;
    b->len = k;
    b->data[k] = '\0';
    return 1;
}

/* ------------------------------------------------------------------ */
/* parser state                                                       */
/* ------------------------------------------------------------------ */

typedef struct css_parser {
    fc_stylesheet *sheet;
    FCIntern *intern;
    const char *src;
    uint32_t len;
    uint32_t vw;
    uint32_t vh;
    fc_css_lexer lx;
    fc_css_tok cur;
} css_parser;

static void p_advance(css_parser *p) {
    fc_css_tok t;
    memset(&t, 0, sizeof(t));
    if (fc_css_lexer_next(&p->lx, &t)) {
        p->cur = t;
    } else {
        t.kind = FC_TOK_EOF;
        t.off = p->len;
        p->cur = t;
    }
}

static void p_skip_ws(css_parser *p) {
    while (p->cur.kind == FC_TOK_WS)
        p_advance(p);
}

static void p_skip_block(css_parser *p) {
    int depth = 1;
    while (p->cur.kind != FC_TOK_EOF) {
        if (p->cur.kind == FC_TOK_LBRACE) {
            depth++;
        } else if (p->cur.kind == FC_TOK_RBRACE) {
            depth--;
            if (depth == 0) {
                p_advance(p);
                return;
            }
        }
        p_advance(p);
    }
}

static void p_skip_recovery(css_parser *p) {
    int depth = 0;
    for (;;) {
        uint32_t k = p->cur.kind;
        if (k == FC_TOK_EOF)
            return;
        if (depth == 0 && k == FC_TOK_SEMICOLON) {
            p_advance(p);
            return;
        }
        if (depth == 0 && k == FC_TOK_RBRACE)
            return;
        if (k == FC_TOK_FUNCTION || k == FC_TOK_LPAREN || k == FC_TOK_LBRACK)
            depth++;
        else if (k == FC_TOK_LBRACE)
            depth++;
        else if ((k == FC_TOK_RPAREN || k == FC_TOK_RBRACK || k == FC_TOK_RBRACE) && depth > 0)
            depth--;
        p_advance(p);
    }
}

static void p_skip_nested_at(css_parser *p) {
    p_advance(p);
    while (p->cur.kind != FC_TOK_EOF) {
        if (p->cur.kind == FC_TOK_SEMICOLON) {
            p_advance(p);
            return;
        }
        if (p->cur.kind == FC_TOK_LBRACE) {
            p_advance(p);
            p_skip_block(p);
            return;
        }
        if (p->cur.kind == FC_TOK_RBRACE)
            return;
        p_advance(p);
    }
}

static uint32_t p_scan_value_end(css_parser *p) {
    int depth = 0;
    for (;;) {
        uint32_t k = p->cur.kind;
        if (k == FC_TOK_EOF)
            return p->cur.off;
        if (depth == 0 && (k == FC_TOK_SEMICOLON || k == FC_TOK_RBRACE))
            return p->cur.off;
        if (k == FC_TOK_FUNCTION || k == FC_TOK_LPAREN || k == FC_TOK_LBRACK || k == FC_TOK_LBRACE) {
            depth++;
        } else if (k == FC_TOK_RPAREN || k == FC_TOK_RBRACK) {
            if (depth > 0)
                depth--;
        } else if (k == FC_TOK_RBRACE) {
            depth--;
        }
        p_advance(p);
    }
}

/* ------------------------------------------------------------------ */
/* declarations                                                       */
/* ------------------------------------------------------------------ */

static void p_parse_decls(css_parser *p, uint32_t origin, uint32_t *out_off, uint32_t *out_count) {
    FCIntern *fc_ref_0 = p->intern;
    FCArena *fc_ref_1 = &p->sheet->decls;
    uint32_t first_off = FC_NONE_ID;
    uint32_t count = 0u;
    for (;;) {
        uint32_t prop_start;
        uint32_t prop_end;
        uint32_t val_start;
        uint32_t val_end;
        CssBuf vb;
        int important;
        p_skip_ws(p);
        if (p->cur.kind == FC_TOK_EOF || p->cur.kind == FC_TOK_RBRACE)
            break;
        if (p->cur.kind == FC_TOK_SEMICOLON) {
            p_advance(p);
            continue;
        }
        if (p->cur.kind == FC_TOK_AT_KEYWORD) {
            p_skip_nested_at(p);
            continue;
        }
        if (p->cur.kind != FC_TOK_IDENT) {
            p_skip_recovery(p);
            continue;
        }
        prop_start = p->cur.off;
        prop_end = prop_start + p->cur.len;
        p_advance(p);
        p_skip_ws(p);
        if (p->cur.kind != FC_TOK_COLON) {
            p_skip_recovery(p);
            continue;
        }
        val_start = p->cur.off + p->cur.len;
        p_advance(p);
        val_end = p_scan_value_end(p);
        if (p->cur.kind == FC_TOK_SEMICOLON)
            p_advance(p);
        vb.init();
        css_clean_span(p->src, val_start, val_end, &vb);
        important = css_strip_important(&vb);
        if (vb.len > 0u && vb.data != (char *)0) {
            uint32_t prop_id = fc_css_normalize_prop(p->intern, p->src + prop_start,
                                                     prop_end - prop_start);
            uint32_t value_id = fc_ref_0->put( vb.data, vb.len);
            if (prop_id != FC_NONE_ID && value_id != FC_NONE_ID) {
                uint32_t doff = fc_ref_1->alloc( (uint32_t)sizeof(fc_decl));
                if (doff != FC_NONE_ID) {
                    fc_decl *d = (fc_decl *)fc_ref_1->ptr( doff);
                    if (d != (fc_decl *)0) {
                        d->prop_id = prop_id;
                        d->value_id = value_id;
                        d->important = important ? 1u : 0u;
                        d->origin = origin;
                        if (first_off == FC_NONE_ID)
                            first_off = doff;
                        count++;
                    }
                }
            }
        }
        vb.drop();
    }
    if (out_off != (uint32_t *)0)
        *out_off = first_off;
    if (out_count != (uint32_t *)0)
        *out_count = count;
}

/* ------------------------------------------------------------------ */
/* rules                                                              */
/* ------------------------------------------------------------------ */

static void p_parse_rules(css_parser *p, uint32_t media_off, uint32_t media_len,
                          int stop_at_brace);

static void p_append_rule(css_parser *p, uint32_t sel_off, uint32_t sel_count,
                          uint32_t decl_off, uint32_t decl_count, uint32_t media_off,
                          uint32_t media_len) {
    FCArena *fc_ref_0 = &p->sheet->rules;
    uint32_t roff = fc_ref_0->alloc( (uint32_t)sizeof(fc_rule));
    fc_rule *r;
    if (roff == FC_NONE_ID)
        return;
    r = (fc_rule *)fc_ref_0->ptr( roff);
    if (r == (fc_rule *)0)
        return;
    r->selector_off = sel_off;
    r->selector_count = sel_count;
    r->decl_off = decl_off;
    r->decl_count = decl_count;
    r->media_off = media_off;
    r->media_len = media_len;
    r->order = p->sheet->rule_count;
    p->sheet->rule_count++;
}

static void p_parse_qualified_rule(css_parser *p, uint32_t media_off, uint32_t media_len) {
    uint32_t sel_start = p->cur.off;
    uint32_t sel_end = sel_start;
    uint32_t sel_off = FC_NONE_ID;
    uint32_t sel_count = 0u;
    uint32_t decl_off = FC_NONE_ID;
    uint32_t decl_count = 0u;
    for (;;) {
        uint32_t k = p->cur.kind;
        if (k == FC_TOK_LBRACE) {
            sel_end = p->cur.off;
            p_advance(p);
            break;
        }
        if (k == FC_TOK_EOF) {
            return;
        }
        if (k == FC_TOK_SEMICOLON || k == FC_TOK_RBRACE) {
            if (k == FC_TOK_SEMICOLON)
                p_advance(p);
            return;
        }
        p_advance(p);
    }
    if (sel_end > sel_start) {
        fc_css_compile_selector_list(p->sheet, p->src + sel_start, sel_end - sel_start,
                                     &sel_off, &sel_count, 0);
    }
    p_parse_decls(p, FC_ORIGIN_AUTHOR, &decl_off, &decl_count);
    if (p->cur.kind == FC_TOK_RBRACE)
        p_advance(p);
    if (sel_count > 0u && decl_count > 0u) {
        p_append_rule(p, sel_off, sel_count, decl_off, decl_count, media_off, media_len);
    }
}

static void p_parse_at_rule(css_parser *p, uint32_t media_off, uint32_t media_len) {
    char name[32];
    uint32_t at_start = p->cur.off;
    uint32_t at_len = p->cur.len;
    uint32_t nlen = 0u;
    uint32_t prelude_start;
    uint32_t prelude_end;
    uint32_t i;
    CssBuf prelude;
    for (i = 1u; i < at_len && nlen + 1u < (uint32_t)sizeof(name); i++) {
        int c = (int)(unsigned char)p->src[at_start + i];
        if (c >= 'A' && c <= 'Z')
            c += 32;
        ((unsigned char *)name)[nlen++] = (unsigned char)c;
    }
    name[nlen] = '\0';
    p_advance(p);
    prelude_start = at_start + at_len;
    for (;;) {
        uint32_t k = p->cur.kind;
        if (k == FC_TOK_LBRACE || k == FC_TOK_SEMICOLON || k == FC_TOK_EOF || k == FC_TOK_RBRACE)
            break;
        p_advance(p);
    }
    prelude_end = p->cur.off;
    prelude.init();
    css_clean_span(p->src, prelude_start, prelude_end, &prelude);
    if (p->cur.kind == FC_TOK_SEMICOLON) {
        p_advance(p);
        prelude.drop();
        return;
    }
    if (p->cur.kind != FC_TOK_LBRACE) {
        prelude.drop();
        return;
    }
    p_advance(p);
    if (strcmp(name, "media") == 0) {
        if (fc_css_media_matches(prelude.data, prelude.len, p->vw, p->vh)) {
            uint32_t moff = FC_NONE_ID;
            uint32_t mlen = 0u;
            if (prelude.len > 0u) {
                moff = fc_css_text_store(&p->sheet->text, prelude.data, prelude.len);
                mlen = prelude.len;
            }
            p_parse_rules(p, moff, mlen, 1);
        } else {
            p_skip_block(p);
        }
    } else if (strcmp(name, "layer") == 0) {
        p_parse_rules(p, media_off, media_len, 1);
    } else if (strcmp(name, "supports") == 0) {
        if (fc_css_parse_supports(prelude.data, prelude.len)) {
            p_parse_rules(p, media_off, media_len, 1);
        } else {
            p_skip_block(p);
        }
    } else {
        /* @keyframes, @font-face, @container, @import, @page, @scope, ... */
        p_skip_block(p);
    }
    prelude.drop();
}

static void p_parse_rules(css_parser *p, uint32_t media_off, uint32_t media_len,
                          int stop_at_brace) {
    for (;;) {
        p_skip_ws(p);
        if (p->cur.kind == FC_TOK_EOF)
            break;
        if (p->cur.kind == FC_TOK_RBRACE) {
            p_advance(p);
            if (stop_at_brace)
                break;
            continue;
        }
        if (p->cur.kind == FC_TOK_CDO || p->cur.kind == FC_TOK_CDC) {
            p_advance(p);
            continue;
        }
        if (p->cur.kind == FC_TOK_AT_KEYWORD) {
            p_parse_at_rule(p, media_off, media_len);
            continue;
        }
        if (p->cur.kind == FC_TOK_SEMICOLON) {
            p_advance(p);
            continue;
        }
        p_parse_qualified_rule(p, media_off, media_len);
    }
}

/* ------------------------------------------------------------------ */
/* public surface                                                     */
/* ------------------------------------------------------------------ */

int fc_css_parse(fc_stylesheet *sheet, FCIntern *intern, const char *css, uint32_t len,
                 uint32_t viewport_w, uint32_t viewport_h) {
    FCArena *fc_ref_0 = &sheet->rules;
    FCArena *fc_ref_1 = &sheet->selectors;
    FCArena *fc_ref_2 = &sheet->decls;
    FCArena *fc_ref_3 = &sheet->text;
    css_parser p;
    if (sheet == (fc_stylesheet *)0)
        return -1;
    memset(sheet, 0, sizeof(*sheet));
    sheet->intern = intern;
    sheet->viewport_w = viewport_w;
    sheet->viewport_h = viewport_h;
    if (fc_ref_0->init( 64u) != 0 || fc_ref_1->init( 256u) != 0 ||
        fc_ref_2->init( 256u) != 0 || fc_ref_3->init( 256u) != 0) {
        fc_css_drop(sheet);
        return -1;
    }
    if (intern == (FCIntern *)0)
        return -1;
    if (css == (const char *)0 || len == 0u)
        return 0;
    memset(&p, 0, sizeof(css_parser));
    p.sheet = sheet;
    p.intern = intern;
    p.src = css;
    p.len = len;
    p.vw = viewport_w;
    p.vh = viewport_h;
    fc_css_lexer_init(&p.lx, css, len);
    p_advance(&p);
    p_parse_rules(&p, FC_NONE_ID, 0u, 0);
    return 0;
}

void fc_css_drop(fc_stylesheet *sheet) {
    FCArena *fc_ref_0 = &sheet->rules;
    FCArena *fc_ref_1 = &sheet->selectors;
    FCArena *fc_ref_2 = &sheet->decls;
    FCArena *fc_ref_3 = &sheet->text;
    if (sheet == (fc_stylesheet *)0)
        return;
    fc_ref_0->drop();
    fc_ref_1->drop();
    fc_ref_2->drop();
    fc_ref_3->drop();
    sheet->rule_count = 0u;
    sheet->intern = (FCIntern *)0;
}

void fc_css_set_origin(fc_stylesheet *sheet, uint32_t origin) {
    FCArena *fc_ref_0 = &sheet->decls;
    uint32_t n;
    uint32_t i;
    if (sheet == (fc_stylesheet *)0)
        return;
    n = sheet->decls.len / (uint32_t)sizeof(fc_decl);
    for (i = 0u; i < n; i++) {
        fc_decl *d = (fc_decl *)fc_ref_0->ptr( i * (uint32_t)sizeof(fc_decl));
        if (d != (fc_decl *)0)
            d->origin = origin;
    }
}

int fc_css_parse_decl_list(fc_stylesheet *sheet, FCIntern *intern, const char *src, uint32_t len,
                           uint32_t origin, uint32_t *out_off, uint32_t *out_count) {
    css_parser p;
    if (out_off != (uint32_t *)0)
        *out_off = FC_NONE_ID;
    if (out_count != (uint32_t *)0)
        *out_count = 0u;
    if (sheet == (fc_stylesheet *)0 || intern == (FCIntern *)0)
        return -1;
    if (src == (const char *)0 || len == 0u)
        return 0;
    memset(&p, 0, sizeof(css_parser));
    p.sheet = sheet;
    p.intern = intern;
    p.src = src;
    p.len = len;
    p.vw = sheet->viewport_w;
    p.vh = sheet->viewport_h;
    fc_css_lexer_init(&p.lx, src, len);
    p_advance(&p);
    p_parse_decls(&p, origin, out_off, out_count);
    return 0;
}

/* ------------------------------------------------------------------ */
/* self-test                                                          */
/* ------------------------------------------------------------------ */

static int st_fail = 0;

static void st_check(const char *name, int ok) {
    fprintf(stderr, "fc_css: %-38s %s\n", name, ok ? "ok" : "FAIL");
    if (!ok)
        st_fail++;
}

typedef struct st_dom {
    fc_document doc;
    FCIntern intern;
} st_dom;

static fc_node_id st_node(st_dom *d, fc_node_id parent, const char *tag,
                          const char *a1, const char *v1, const char *a2, const char *v2) {
    FCArena *fc_ref_0 = &d->doc.nodes;
    FCIntern *fc_ref_1 = &d->intern;
    FCArena *fc_ref_2 = &d->doc.attrs;
    FCArena *fc_ref_3 = &d->doc.text;
    uint32_t noff = fc_ref_0->alloc( (uint32_t)sizeof(fc_node));
    fc_node *n;
    fc_node_id id;
    uint32_t attrs[2];
    uint32_t acount = 0u;
    uint32_t i;
    const char *an[2];
    const char *av[2];
    if (noff == FC_NONE_ID)
        return FC_NONE_ID;
    id = noff / (uint32_t)sizeof(fc_node);
    n = (fc_node *)fc_ref_0->ptr( noff);
    if (n == (fc_node *)0)
        return FC_NONE_ID;
    memset(n, 0, sizeof(*n));
    n->kind = FC_NODE_ELEMENT;
    n->tag_id = fc_ref_1->cstr( tag);
    n->parent = parent;
    n->first_child = FC_NONE_ID;
    n->last_child = FC_NONE_ID;
    n->prev_sibling = FC_NONE_ID;
    n->next_sibling = FC_NONE_ID;
    n->attrs_off = 0u;
    n->attr_count = 0u;
    n->text_off = 0u;
    n->text_len = 0u;
    an[0] = a1;
    av[0] = v1;
    an[1] = a2;
    av[1] = v2;
    for (i = 0u; i < 2u; i++) {
        if (an[i] != (const char *)0) {
            attrs[acount] = i;
            acount++;
        }
    }
    if (acount > 0u) {
        uint32_t aoff = fc_ref_2->alloc( acount * (uint32_t)sizeof(fc_attr));
        if (aoff != FC_NONE_ID) {
            n->attrs_off = aoff;
            n->attr_count = acount;
            for (i = 0u; i < acount; i++) {
                const char *name = an[attrs[i]];
                const char *val = av[attrs[i]];
                uint32_t vlen = (uint32_t)strlen(val);
                uint32_t voff = fc_ref_3->copy( val, vlen);
                fc_attr *a = (fc_attr *)fc_ref_2->ptr( aoff + i * (uint32_t)sizeof(fc_attr));
                if (a != (fc_attr *)0) {
                    a->name_id = fc_ref_1->cstr( name);
                    a->value_off = voff;
                    a->value_len = vlen;
                }
            }
        }
    }
    if (parent != FC_NONE_ID) {
        fc_node *pn = (fc_node *)fc_ref_0->ptr( parent * (uint32_t)sizeof(fc_node));
        if (pn != (fc_node *)0) {
            if (pn->last_child != FC_NONE_ID) {
                fc_node *ln = (fc_node *)fc_ref_0->ptr(
                                                      pn->last_child * (uint32_t)sizeof(fc_node));
                if (ln != (fc_node *)0)
                    ln->next_sibling = id;
                n->prev_sibling = pn->last_child;
            } else {
                pn->first_child = id;
            }
            pn->last_child = id;
        }
    }
    return id;
}

static int st_spec_is(const fc_stylesheet *sheet, const char *sel, uint32_t a, uint32_t b,
                      uint32_t c) {
    uint32_t off = FC_NONE_ID;
    uint32_t count = 0u;
    fc_specificity sp;
    if (fc_css_compile_selector_list((fc_stylesheet *)sheet, sel, (uint32_t)strlen(sel), &off,
                                     &count, 0) != 0 || count == 0u)
        return 0;
    if (fc_css_selector_specificity(sheet, off, &sp) != 0)
        return 0;
    return sp.a == a && sp.b == b && sp.c == c;
}

static int st_matches(const fc_stylesheet *sheet, const char *sel, st_dom *d, fc_node_id node) {
    uint32_t off = FC_NONE_ID;
    uint32_t count = 0u;
    uint32_t i;
    if (fc_css_compile_selector_list((fc_stylesheet *)sheet, sel, (uint32_t)strlen(sel), &off,
                                     &count, 0) != 0 || count == 0u)
        return 0;
    for (i = 0u; i < count; i++) {
        if (fc_css_selector_match(sheet, off + i * (uint32_t)sizeof(fc_sel), &d->doc, node,
                                  (fc_specificity *)0))
            return 1;
    }
    return 0;
}

int fc_css_selftest(void) {
    FCIntern t;
    fc_stylesheet sheet;
    fc_stylesheet sel_sheet;
    st_dom d;
    FCArena *fc_ref_0 = &sheet.rules;
    FCArena *fc_ref_1 = &sheet.decls;
    FCIntern *fc_ref_2 = &d.intern;
    fc_node_id html;
    fc_node_id body;
    fc_node_id box;
    fc_node_id p1;
    fc_node_id p2;
    fc_node_id span;
    fc_node_id p3;
    const char *css1;
    uint32_t off;
    uint32_t count;
    float px;
    fc_color col;
    int rcount;
    st_fail = 0;

    st_check("tokenizer counts tokens",
             fc_css_token_count("div > .a { color: red; }", (uint32_t)strlen("div > .a { color: red; }")) > 8);
    st_check("tokenizer handles strings",
             fc_css_token_count("a[href=\"https://x\"] { content: 'hi'; }", (uint32_t)strlen("a[href=\"https://x\"] { content: 'hi'; }")) > 5);
    st_check("tokenizer handles comments",
             fc_css_token_count("/* c */ a{}", (uint32_t)strlen("/* c */ a{}")) == 4);

    if (t.init() != 0) {
        fprintf(stderr, "fc_css: FAIL (intern init)\n");
        return 1;
    }

    /* --- parse --- */
    css1 = "h1, h2 { color: red; margin: 4px 8px !important }\n"
           "div > p.note { font-weight: bold }\n";
    memset(&sheet, 0, sizeof(sheet));
    st_check("parse returns 0", fc_css_parse(&sheet, &t, css1, (uint32_t)strlen(css1), 800u, 600u) == 0);
    st_check("parse rule count", sheet.rule_count == 2u);
    if (sheet.rule_count == 2u) {
        const fc_rule *r = (const fc_rule *)fc_ref_0->ptr( 0u);
        st_check("rule 0 selector list count", r != (const fc_rule *)0 && r->selector_count == 2u);
        st_check("rule 0 declaration count", r != (const fc_rule *)0 && r->decl_count == 2u);
        if (r != (const fc_rule *)0 && r->decl_count == 2u) {
            const fc_decl *d0 = (const fc_decl *)fc_ref_1->ptr( r->decl_off);
            const fc_decl *d1 = (const fc_decl *)fc_ref_1->ptr(
                                                              r->decl_off + (uint32_t)sizeof(fc_decl));
            st_check("decl color: red",
                     d0 != (const fc_decl *)0 &&
                     strcmp(t.str( d0->prop_id), "color") == 0 &&
                     strcmp(t.str( d0->value_id), "red") == 0 && d0->important == 0u);
            st_check("decl margin !important",
                     d1 != (const fc_decl *)0 &&
                     strcmp(t.str( d1->prop_id), "margin") == 0 &&
                     strcmp(t.str( d1->value_id), "4px 8px") == 0 && d1->important == 1u);
        }
    }
    st_check("rule order increments",
             sheet.rule_count == 2u &&
             ((const fc_rule *)fc_ref_0->ptr( (uint32_t)sizeof(fc_rule)))->order == 1u);

    if (fc_css_parse(&sel_sheet, &t, "", 0u, 800u, 600u) != 0) {
        fprintf(stderr, "fc_css: FAIL (parse empty)\n");
        st_fail++;
    }

    /* --- colours / lengths --- */
    st_check("length px", fc_css_parse_length("12px", 16.0f, 16.0f, 800.0f, 600.0f, &px) == 0 && px == 12.0f);
    st_check("length em", fc_css_parse_length("2em", 16.0f, 16.0f, 800.0f, 600.0f, &px) == 0 && px == 32.0f);
    st_check("length rem", fc_css_parse_length("1.5rem", 16.0f, 20.0f, 800.0f, 600.0f, &px) == 0 && px == 30.0f);
    st_check("length vw", fc_css_parse_length("10vw", 16.0f, 16.0f, 800.0f, 600.0f, &px) == 0 && px == 80.0f);
    st_check("length vh", fc_css_parse_length("50vh", 16.0f, 16.0f, 800.0f, 600.0f, &px) == 0 && px == 300.0f);
    st_check("length pt", fc_css_parse_length("12pt", 16.0f, 16.0f, 800.0f, 600.0f, &px) == 0 && px > 15.99f && px < 16.01f);
    st_check("length in", fc_css_parse_length("1in", 16.0f, 16.0f, 800.0f, 600.0f, &px) == 0 && px == 96.0f);
    st_check("length calc", fc_css_parse_length("calc(100% - 20px)", 16.0f, 16.0f, 800.0f, 600.0f, &px) == 0 && px == 780.0f);
    st_check("length calc mul", fc_css_parse_length("calc(2 * 5px + 0.5em)", 10.0f, 16.0f, 800.0f, 600.0f, &px) == 0 && px == 15.0f);
    st_check("length bad", fc_css_parse_length("nope", 16.0f, 16.0f, 800.0f, 600.0f, &px) != 0);
    st_check("gradient detected", fc_css_has_gradient("linear-gradient(to right, red, blue)") == 1);
    st_check("gradient absent", fc_css_has_gradient("url(img.png)") == 0);
    st_check("keyword match", fc_css_is_keyword("  Bold ", "bold") == 1);
    st_check("keyword mismatch", fc_css_is_keyword("block", "none") == 0);
    st_check("normalize prop", strcmp(t.str( fc_css_normalize_prop(&t, " Background-Color ", 17u)), "background-color") == 0);
    st_check("color named rebeccapurple", fc_css_color_value("rebeccapurple", &col) == 0 && (int)(col.r * 255.0f + 0.5f) == 102 && (int)(col.b * 255.0f + 0.5f) == 153);
    st_check("color hsl", fc_css_color_value("hsl(120, 100%, 50%)", &col) == 0 && col.r < 0.01f && col.g > 0.99f && col.b < 0.01f);
    st_check("color rgb space alpha", fc_css_color_value("rgb(255 0 0 / 50%)", &col) == 0 && col.r > 0.99f && col.a > 0.49f && col.a < 0.51f);
    st_check("color hex", fc_css_color_value("#00ff00", &col) == 0 && col.g > 0.99f && col.r < 0.01f);

    /* --- media --- */
    st_check("media min-width match", fc_css_media_matches("(min-width: 600px)", (uint32_t)strlen("(min-width: 600px)"), 800u, 600u) == 1);
    st_check("media min-width fail", fc_css_media_matches("(min-width: 900px)", (uint32_t)strlen("(min-width: 900px)"), 800u, 600u) == 0);
    st_check("media max-width match", fc_css_media_matches("(max-width: 800px)", (uint32_t)strlen("(max-width: 800px)"), 800u, 600u) == 1);
    st_check("media screen", fc_css_media_matches("screen", (uint32_t)strlen("screen"), 800u, 600u) == 1);
    st_check("media print fail", fc_css_media_matches("print", (uint32_t)strlen("print"), 800u, 600u) == 0);
    st_check("media and chain", fc_css_media_matches("screen and (min-width: 600px) and (orientation: landscape)", (uint32_t)strlen("screen and (min-width: 600px) and (orientation: landscape)"), 800u, 600u) == 1);
    st_check("media not", fc_css_media_matches("not print", (uint32_t)strlen("not print"), 800u, 600u) == 1);
    st_check("media comma or", fc_css_media_matches("print, (min-width: 700px)", (uint32_t)strlen("print, (min-width: 700px)"), 800u, 600u) == 1);
    st_check("media range syntax", fc_css_media_matches("(width >= 600px)", (uint32_t)strlen("(width >= 600px)"), 800u, 600u) == 1);
    st_check("media unknown fails", fc_css_media_matches("(prefers-color-scheme: dark)", (uint32_t)strlen("(prefers-color-scheme: dark)"), 800u, 600u) == 0);

    /* --- media rule inclusion --- */
    memset(&sheet, 0, sizeof(sheet));
    css1 = "@media (min-width: 700px) { .wide { color: green } } "
           "@media (max-width: 500px) { .narrow { color: red } } "
           ".always { color: blue }";
    fc_css_parse(&sheet, &t, css1, (uint32_t)strlen(css1), 800u, 600u);
    st_check("media block included/skipped", sheet.rule_count == 2u);
    if (sheet.rule_count == 2u) {
        const fc_rule *r1 = (const fc_rule *)fc_ref_0->ptr( 0u);
        st_check("rule media prelude stored", r1 != (const fc_rule *)0 && r1->media_len > 0u);
    }
    fc_css_drop(&sheet);

    memset(&sheet, 0, sizeof(sheet));
    css1 = "@keyframes spin { from { opacity: 0 } to { opacity: 1 } } "
           "@font-face { font-family: X; src: url(x.woff) } "
           "p { color: red }";
    fc_css_parse(&sheet, &t, css1, (uint32_t)strlen(css1), 800u, 600u);
    st_check("keyframes/font-face skipped", sheet.rule_count == 1u);
    fc_css_drop(&sheet);

    memset(&sheet, 0, sizeof(sheet));
    css1 = "@layer base { p { color: teal } } @supports (display: grid) { div { display: grid } }";
    fc_css_parse(&sheet, &t, css1, (uint32_t)strlen(css1), 800u, 600u);
    st_check("layer/supports parsed", sheet.rule_count == 2u);
    fc_css_drop(&sheet);

    memset(&sheet, 0, sizeof(sheet));
    css1 = "/* lead */ p { color: red; ; bad } q { color: blue }";
    fc_css_parse(&sheet, &t, css1, (uint32_t)strlen(css1), 800u, 600u);
    st_check("parser error recovery", sheet.rule_count == 2u);
    fc_css_drop(&sheet);

    /* --- selector matching over a synthetic DOM --- */
    memset(&d, 0, sizeof(d));
    if (fc_ref_2->init() != 0 || fc_dom_init(&d.doc, &d.intern) != 0) {
        fprintf(stderr, "fc_css: FAIL (dom init)\n");
        return 1;
    }
    html = st_node(&d, FC_NONE_ID, "html", (const char *)0, (const char *)0, (const char *)0, (const char *)0);
    d.doc.root = html;
    body = st_node(&d, html, "body", "id", "main", "class", "page");
    box = st_node(&d, body, "div", "id", "box", "class", "card wide");
    p1 = st_node(&d, box, "p", "class", "note", "data-x", "one");
    p2 = st_node(&d, box, "p", "class", "other", "lang", "en-US");
    p3 = st_node(&d, box, "p", "class", "note last", (const char *)0, (const char *)0);
    span = st_node(&d, box, "span", "class", "chip", "data-x", "ONE");

    st_check("match tag", st_matches(&sel_sheet, "p", &d, p1) == 1);
    st_check("match reject tag", st_matches(&sel_sheet, "div", &d, p1) == 0);
    st_check("match class", st_matches(&sel_sheet, ".note", &d, p1) == 1);
    st_check("match class list member", st_matches(&sel_sheet, ".wide", &d, box) == 1);
    st_check("match reject class", st_matches(&sel_sheet, ".note", &d, p2) == 0);
    st_check("match id", st_matches(&sel_sheet, "#box", &d, box) == 1);
    st_check("match reject id", st_matches(&sel_sheet, "#main", &d, box) == 0);
    st_check("match descendant", st_matches(&sel_sheet, "body p", &d, p1) == 1);
    st_check("match descendant deep", st_matches(&sel_sheet, "html .chip", &d, span) == 1);
    st_check("match child", st_matches(&sel_sheet, "div > p", &d, p2) == 1);
    st_check("match child fail", st_matches(&sel_sheet, "body > p", &d, p2) == 0);
    st_check("match adjacent", st_matches(&sel_sheet, "p + p", &d, p2) == 1);
    st_check("match adjacent fail", st_matches(&sel_sheet, "span + p", &d, p3) == 0);
    st_check("match general sibling", st_matches(&sel_sheet, "p ~ span", &d, span) == 1);
    st_check("match general sibling fail", st_matches(&sel_sheet, "span ~ p", &d, p3) == 0);
    st_check("match first-child", st_matches(&sel_sheet, "p:first-child", &d, p1) == 1 &&
             st_matches(&sel_sheet, "p:first-child", &d, p2) == 0);
    st_check("match last-child", st_matches(&sel_sheet, "span:last-child", &d, span) == 1 &&
             st_matches(&sel_sheet, "span:first-child", &d, span) == 0 &&
             st_matches(&sel_sheet, "span:first-of-type", &d, span) == 1);
    st_check("match nth-child(2)", st_matches(&sel_sheet, "p:nth-child(2)", &d, p2) == 1 &&
             st_matches(&sel_sheet, "p:nth-child(2)", &d, p1) == 0);
    st_check("match nth-child(odd)", st_matches(&sel_sheet, "p:nth-child(odd)", &d, p1) == 1 &&
             st_matches(&sel_sheet, "p:nth-child(odd)", &d, p2) == 0);
    st_check("match nth-child(2n+1)", st_matches(&sel_sheet, "p:nth-child(2n+1)", &d, p3) == 1);
    st_check("match nth-last-child(1)", st_matches(&sel_sheet, "span:nth-last-child(1)", &d, span) == 1);
    st_check("match nth-of-type(2)", st_matches(&sel_sheet, "p:nth-of-type(2)", &d, p2) == 1);
    st_check("match nth-child of S", st_matches(&sel_sheet, "p:nth-child(2 of .note)", &d, p3) == 1);
    st_check("match attr equals", st_matches(&sel_sheet, "[data-x=\"one\"]", &d, p1) == 1);
    st_check("match attr ci", st_matches(&sel_sheet, "[data-x=\"one\" i]", &d, span) == 1);
    st_check("match attr prefix", st_matches(&sel_sheet, "[data-x^=\"o\"]", &d, p1) == 1 &&
             st_matches(&sel_sheet, "[data-x^=\"o\"]", &d, span) == 0);
    st_check("match attr suffix", st_matches(&sel_sheet, "[data-x$=\"ne\"]", &d, p1) == 1);
    st_check("match attr substring", st_matches(&sel_sheet, "[data-x*=\"n\"]", &d, p1) == 1);
    st_check("match attr dashmatch", st_matches(&sel_sheet, "[lang|=\"en\"]", &d, p2) == 1);
    st_check("match attr includes", st_matches(&sel_sheet, "[class~=\"last\"]", &d, p3) == 1 &&
             st_matches(&sel_sheet, "[class~=\"las\"]", &d, p3) == 0);
    st_check("match attr present", st_matches(&sel_sheet, "[data-x]", &d, p1) == 1 &&
             st_matches(&sel_sheet, "[data-x]", &d, p2) == 0);
    st_check("match :is", st_matches(&sel_sheet, ":is(span, .note)", &d, p1) == 1 &&
             st_matches(&sel_sheet, ":is(span, .note)", &d, p2) == 0);
    st_check("match :where", st_matches(&sel_sheet, ":where(.chip)", &d, span) == 1);
    st_check("match :not", st_matches(&sel_sheet, "p:not(.note)", &d, p2) == 1 &&
             st_matches(&sel_sheet, "p:not(.note)", &d, p1) == 0);
    st_check("match :has descendant", st_matches(&sel_sheet, "div:has(span)", &d, box) == 1 &&
             st_matches(&sel_sheet, "p:has(span)", &d, box) == 0);
    st_check("match :has child", st_matches(&sel_sheet, "div:has(> span.chip)", &d, box) == 1);
    st_check("match :has sibling", st_matches(&sel_sheet, "p:has(+ p.other)", &d, p1) == 1 &&
             st_matches(&sel_sheet, "p:has(+ p.other)", &d, p2) == 0);
    st_check("match :root", st_matches(&sel_sheet, ":root", &d, html) == 1 &&
             st_matches(&sel_sheet, ":root", &d, body) == 0);
    st_check("match :lang", st_matches(&sel_sheet, "p:lang(en)", &d, p2) == 1 &&
             st_matches(&sel_sheet, "p:lang(fr)", &d, p2) == 0);
    st_check("match :empty", st_matches(&sel_sheet, "p:empty", &d, p1) == 1 &&
             st_matches(&sel_sheet, "div:empty", &d, box) == 0);
    st_check("match :hover never", st_matches(&sel_sheet, "p:hover", &d, p1) == 0);
    st_check("match pseudo-element never", st_matches(&sel_sheet, "p::before", &d, p1) == 0);
    st_check("match universal", st_matches(&sel_sheet, "*", &d, span) == 1);
    st_check("match selector list", st_matches(&sel_sheet, "span, .note", &d, p3) == 1);

    /* --- specificity --- */
    st_check("spec id", st_spec_is(&sel_sheet, "#box", 1u, 0u, 0u));
    st_check("spec class", st_spec_is(&sel_sheet, ".a.b", 0u, 2u, 0u));
    st_check("spec tag chain", st_spec_is(&sel_sheet, "div p", 0u, 0u, 2u));
    st_check("spec universal zero", st_spec_is(&sel_sheet, "*", 0u, 0u, 0u));
    st_check("spec attr", st_spec_is(&sel_sheet, "[data-x]", 0u, 1u, 0u));
    st_check("spec pseudo-class", st_spec_is(&sel_sheet, "p:first-child", 0u, 1u, 1u));
    st_check("spec pseudo-element", st_spec_is(&sel_sheet, "p::before", 0u, 0u, 2u));
    st_check("spec :where zero", st_spec_is(&sel_sheet, ":where(#x, .y)", 0u, 0u, 0u));
    st_check("spec :is max arg", st_spec_is(&sel_sheet, ":is(#x, .y)", 1u, 0u, 0u));
    st_check("spec :not arg", st_spec_is(&sel_sheet, "p:not(.a)", 0u, 1u, 1u));
    st_check("spec :has arg", st_spec_is(&sel_sheet, "div:has(> span.x)", 0u, 1u, 2u));

    fc_css_drop(&sel_sheet);
    fc_dom_drop(&d.doc);
    fc_ref_2->drop();
    t.drop();

    fprintf(stderr, "fc_css: %s (%d failure%s)\n", st_fail == 0 ? "PASS" : "FAIL", st_fail,
            st_fail == 1 ? "" : "s");
    return st_fail == 0 ? 0 : 1;
}
