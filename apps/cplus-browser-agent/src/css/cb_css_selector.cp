/* cb_css_selector.cp — Selectors Level 4 subset: parser and matcher.
 *
 * Supported: type/universal/class/id/attribute selectors, descendant, child
 * and sibling combinators, :is/:where/:not/:has, :nth-child/:nth-of-type
 * families (including `of S`), :first/:last/:only-child/of-type, :root,
 * :empty, :link/:any-link, structural states (:checked, :disabled, ...).
 * Dynamic states (:hover, :active, :focus, :visited, :target) parse as valid
 * selectors and never match in the static engine, so their rules are skipped.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "cb_css_internal.hp"

/* ------------------------------------------------------------------ */
/* AST                                                                 */
/* ------------------------------------------------------------------ */

enum {
    CB_PS_IS = 1,
    CB_PS_WHERE,
    CB_PS_NOT,
    CB_PS_HAS,
    CB_PS_NTH_CHILD,
    CB_PS_NTH_LAST_CHILD,
    CB_PS_NTH_OF_TYPE,
    CB_PS_NTH_LAST_OF_TYPE,
    CB_PS_FIRST_CHILD,
    CB_PS_LAST_CHILD,
    CB_PS_ONLY_CHILD,
    CB_PS_FIRST_OF_TYPE,
    CB_PS_LAST_OF_TYPE,
    CB_PS_ONLY_OF_TYPE,
    CB_PS_ROOT,
    CB_PS_SCOPE,
    CB_PS_EMPTY,
    CB_PS_LINK,
    CB_PS_ANY_LINK,
    CB_PS_VISITED,
    CB_PS_HOVER,
    CB_PS_ACTIVE,
    CB_PS_FOCUS,
    CB_PS_FOCUS_WITHIN,
    CB_PS_FOCUS_VISIBLE,
    CB_PS_CHECKED,
    CB_PS_DISABLED,
    CB_PS_ENABLED,
    CB_PS_REQUIRED,
    CB_PS_OPTIONAL,
    CB_PS_READ_ONLY,
    CB_PS_READ_WRITE,
    CB_PS_PLACEHOLDER_SHOWN,
    CB_PS_TARGET,
    CB_PS_DEFINED,
    CB_PS_LANG,
    CB_PS_DIR,
    CB_PS_PSEUDO_ELEMENT,
    CB_PS_UNKNOWN,
    CB_PS_NEVER
};

typedef struct CbSelAttrAst {
    uint32_t name_off;
    uint32_t name_len;
    uint32_t val_off;
    uint32_t val_len;
    uint8_t op;   /* 0 exists, '=' '~' '|' '^' '$' '*' */
    uint8_t fold; /* 1 == case-insensitive i flag */
    uint8_t val_is_string;
} CbSelAttrAst;

typedef struct CbSelPseudoAst {
    uint32_t kind;
    int32_t a;
    int32_t b;
    uint32_t arg_off;
    uint32_t arg_len;
    struct CbSelComplex **subs;
    uint32_t sub_count;
    struct CbSelComplex **of_list;
    uint32_t of_count;
} CbSelPseudoAst;

typedef struct CbSelCompound {
    uint32_t tag_off;
    uint32_t tag_len;
    uint8_t has_tag;
    uint8_t universal;
    CbCssSlice *ids;
    uint32_t id_count;
    uint32_t id_cap;
    CbCssSlice *classes;
    uint32_t class_count;
    uint32_t class_cap;
    CbSelAttrAst *attrs;
    uint32_t attr_count;
    uint32_t attr_cap;
    CbSelPseudoAst *pseudos;
    uint32_t pseudo_count;
    uint32_t pseudo_cap;
} CbSelCompound;

typedef struct CbSelComplex {
    CbSelCompound *compounds;
    uint32_t count;
    uint32_t cap;
    uint8_t *combs; /* combs[i] = combinator between compound i-1 and i */
    uint8_t anchored;
    uint8_t leading_comb;
    uint32_t spec;
    uint32_t flags;
} CbSelComplex;

struct CbSelAst {
    CbSelComplex cx;
    uint32_t spec;
    uint32_t flags;
    uint32_t text_id;
};

/* ------------------------------------------------------------------ */
/* Selector text interning (for CbSelector flags -> text)              */
/* ------------------------------------------------------------------ */

typedef struct CbSelTextEntry {
    uint32_t off;
    uint32_t len;
} CbSelTextEntry;

static CbBuf g_sel_text;
static int g_sel_text_init = 0;
static CPLUS_NULLABLE CbSelTextEntry *g_sel_entries = NULL;
static uint32_t g_sel_entry_count = 0;
static uint32_t g_sel_entry_cap = 0;

uint32_t cb_css__sel_intern_text(const char *text, size_t len) {
    CbSelTextEntry *grown;
    size_t off;
    if (!g_sel_text_init) {
        cb_buf_init(&g_sel_text);
        g_sel_text_init = 1;
    }
    if (g_sel_entry_count == g_sel_entry_cap) {
        uint32_t cap = g_sel_entry_cap ? g_sel_entry_cap * 2 : 32;
        grown = (CbSelTextEntry *)realloc(g_sel_entries, (size_t)cap * sizeof(CbSelTextEntry));
        if (!grown) return 0;
        g_sel_entries = grown;
        g_sel_entry_cap = cap;
    }
    off = g_sel_text.len;
    if (cb_buf_append(&g_sel_text, text, len) != 0) return 0;
    g_sel_entries[g_sel_entry_count].off = (uint32_t)off;
    g_sel_entries[g_sel_entry_count].len = (uint32_t)len;
    g_sel_entry_count++;
    return g_sel_entry_count; /* ids start at 1 */
}

const char *cb_css__sel_text(uint32_t id, size_t *len) {
    if (id == 0 || id > g_sel_entry_count) {
        if (len) *len = 0;
        return "";
    }
    if (len) *len = g_sel_entries[id - 1].len;
    return cb_buf_data(&g_sel_text) + g_sel_entries[id - 1].off;
}

/* ------------------------------------------------------------------ */
/* Parser                                                              */
/* ------------------------------------------------------------------ */

typedef struct SelP {
    const char *text;
    uint32_t text_len;
    CbCssTokVec *tv;
    uint32_t pos;
    uint32_t spec_a;
    uint32_t spec_b;
    uint32_t spec_c;
    uint32_t flags;
    int depth;
} SelP;

static uint32_t enc_spec(uint32_t a, uint32_t b, uint32_t c) {
    if (a > 1023) a = 1023;
    if (b > 1023) b = 1023;
    if (c > 1023) c = 1023;
    return (a << 20) | (b << 10) | c;
}

static CbCssToken *tok_at(SelP *p, uint32_t i) { return &p->tv->items[i]; }

static void skip_ws_toks(SelP *p, uint32_t end) {
    while (p->pos < end && p->tv->items[p->pos].kind == CB_TOK_WS) p->pos++;
}

static int tok_is_delim(CbCssToken *t, char ch) {
    return t->kind == CB_TOK_DELIM && t->ch == (unsigned char)ch;
}

static void complex_clear(CbSelComplex *cx);
static void pseudo_clear(CbSelPseudoAst *ps);
static CbSelComplex *complex_new(void);
static void complex_free(CbSelComplex *cx);
static void ast_free(CbSelAst *ast);

static int compound_push_id(CbSelCompound *c, uint32_t off, uint32_t len) {
    if (c->id_count == c->id_cap) {
        uint32_t cap = c->id_cap ? c->id_cap * 2 : 2;
        CbCssSlice *g = (CbCssSlice *)realloc(c->ids, (size_t)cap * sizeof(CbCssSlice));
        if (!g) return -1;
        c->ids = g;
        c->id_cap = cap;
    }
    c->ids[c->id_count].start = off;
    c->ids[c->id_count].len = len;
    c->id_count++;
    return 0;
}

static int compound_push_class(CbSelCompound *c, uint32_t off, uint32_t len) {
    if (c->class_count == c->class_cap) {
        uint32_t cap = c->class_cap ? c->class_cap * 2 : 4;
        CbCssSlice *g = (CbCssSlice *)realloc(c->classes, (size_t)cap * sizeof(CbCssSlice));
        if (!g) return -1;
        c->classes = g;
        c->class_cap = cap;
    }
    c->classes[c->class_count].start = off;
    c->classes[c->class_count].len = len;
    c->class_count++;
    return 0;
}

static int compound_push_attr(CbSelCompound *c, const CbSelAttrAst *a) {
    if (c->attr_count == c->attr_cap) {
        uint32_t cap = c->attr_cap ? c->attr_cap * 2 : 4;
        CbSelAttrAst *g = (CbSelAttrAst *)realloc(c->attrs, (size_t)cap * sizeof(CbSelAttrAst));
        if (!g) return -1;
        c->attrs = g;
        c->attr_cap = cap;
    }
    c->attrs[c->attr_count++] = *a;
    return 0;
}

static int compound_push_pseudo(CbSelCompound *c, const CbSelPseudoAst *ps) {
    if (c->pseudo_count == c->pseudo_cap) {
        uint32_t cap = c->pseudo_cap ? c->pseudo_cap * 2 : 4;
        CbSelPseudoAst *g =
            (CbSelPseudoAst *)realloc(c->pseudos, (size_t)cap * sizeof(CbSelPseudoAst));
        if (!g) return -1;
        c->pseudos = g;
        c->pseudo_cap = cap;
    }
    c->pseudos[c->pseudo_count++] = *ps;
    return 0;
}

static void compound_clear(CbSelCompound *c) {
    uint32_t i;
    for (i = 0; i < c->pseudo_count; i++) pseudo_clear(&c->pseudos[i]);
    free(c->ids);
    free(c->classes);
    free(c->attrs);
    free(c->pseudos);
    memset(c, 0, sizeof(*c));
}

static void pseudo_clear(CbSelPseudoAst *ps) {
    uint32_t i;
    if (ps->subs) {
        for (i = 0; i < ps->sub_count; i++) complex_free(ps->subs[i]);
        free(ps->subs);
    }
    if (ps->of_list) {
        for (i = 0; i < ps->of_count; i++) complex_free(ps->of_list[i]);
        free(ps->of_list);
    }
    memset(ps, 0, sizeof(*ps));
}

static CbSelComplex *complex_new(void) {
    CbSelComplex *cx = (CbSelComplex *)calloc(1, sizeof(CbSelComplex));
    return cx;
}

static void complex_clear(CbSelComplex *cx) {
    uint32_t i;
    if (cx->compounds) {
        for (i = 0; i < cx->count; i++) compound_clear(&cx->compounds[i]);
        free(cx->compounds);
    }
    free(cx->combs);
    memset(cx, 0, sizeof(*cx));
}

static void complex_free(CbSelComplex *cx) {
    if (!cx) return;
    complex_clear(cx);
    free(cx);
}

static void ast_free(CbSelAst *ast) {
    if (!ast) return;
    complex_clear(&ast->cx);
    free(ast);
}

static void list_clear(CbSelList *list) {
    uint32_t i;
    if (list->items) {
        for (i = 0; i < list->count; i++) ast_free(list->items[i]);
        free(list->items);
    }
    memset(list, 0, sizeof(*list));
}

static int complex_append_compound(CbSelComplex *cx, CbSelCompound *c, uint8_t comb) {
    if (cx->count == cx->cap) {
        uint32_t cap = cx->cap ? cx->cap * 2 : 4;
        CbSelCompound *gc = (CbSelCompound *)realloc(cx->compounds, (size_t)cap * sizeof(CbSelCompound));
        uint8_t *gcomb;
        if (!gc) return -1;
        cx->compounds = gc;
        gcomb = (uint8_t *)realloc(cx->combs, (size_t)cap * sizeof(uint8_t));
        if (!gcomb) return -1;
        cx->combs = gcomb;
        cx->cap = cap;
    }
    cx->compounds[cx->count] = *c;
    cx->combs[cx->count] = comb;
    cx->count++;
    memset(c, 0, sizeof(*c));
    return 0;
}

static int parse_complex(SelP *p, uint32_t end, int relative, CbSelComplex *cx);

/* Finds the index of the ')' matching an already-consumed FUNCTION token
 * whose inner token range starts at `pos`. Returns token index or 0 when
 * missing (token index 0 is never a closing paren in our use). */
static uint32_t find_close_paren(SelP *p, uint32_t pos, uint32_t end) {
    int depth = 1;
    uint32_t i = pos;
    while (i < end) {
        uint32_t k = p->tv->items[i].kind;
        if (k == CB_TOK_LPAREN || k == CB_TOK_FUNCTION) depth++;
        else if (k == CB_TOK_RPAREN) {
            depth--;
            if (depth == 0) return i;
        }
        i++;
    }
    return 0;
}

static int parse_selector_list_tokens(SelP *p, uint32_t tstart, uint32_t tend, int forgiving,
                                      int relative, CbSelList *out) {
    uint32_t i = tstart;
    uint32_t seg_start = tstart;
    uint32_t saved_pos = p->pos;
    int depth = 0;
    int first_seg = 1;
    while (i <= tend) {
        int split = 0;
        if (i == tend) {
            split = 1;
        } else {
            uint32_t k = p->tv->items[i].kind;
            if (k == CB_TOK_LPAREN || k == CB_TOK_FUNCTION || k == CB_TOK_LBRACKET) depth++;
            else if (k == CB_TOK_RPAREN || k == CB_TOK_RBRACKET) {
                if (depth > 0) depth--;
            } else if (k == CB_TOK_COMMA && depth == 0) {
                split = 1;
            }
        }
        if (split) {
            uint32_t seg_end = i;
            uint32_t a = seg_start;
            uint32_t saved_a = p->spec_a;
            uint32_t saved_b = p->spec_b;
            uint32_t saved_c = p->spec_c;
            uint32_t saved_flags = p->flags;
            CbSelAst *ast;
            int ok = 0;
            while (a < seg_end && p->tv->items[a].kind == CB_TOK_WS) a++;
            while (seg_end > a && p->tv->items[seg_end - 1].kind == CB_TOK_WS) seg_end--;
            if (a >= seg_end) {
                ok = 0;
            } else {
                p->pos = a;
                p->spec_a = 0;
                p->spec_b = 0;
                p->spec_c = 0;
                p->flags = 0;
                ast = (CbSelAst *)calloc(1, sizeof(CbSelAst));
                if (ast) {
                    ast->text_id = cb_css__sel_intern_text(p->text, p->text_len);
                    if (parse_complex(p, seg_end, relative, &ast->cx)) {
                        skip_ws_toks(p, seg_end);
                        if (p->pos == seg_end) {
                            ast->spec = enc_spec(p->spec_a, p->spec_b, p->spec_c);
                            ast->flags = p->flags;
                            if (out->count == out->capacity) {
                                uint32_t cap = out->capacity ? out->capacity * 2 : 4;
                                CbSelAst **gi =
                                    (CbSelAst **)realloc(out->items, (size_t)cap * sizeof(CbSelAst *));
                                if (gi) {
                                    out->items = gi;
                                    out->capacity = cap;
                                }
                            }
                            if (out->count < out->capacity) {
                                out->items[out->count++] = ast;
                                if (ast->spec > out->spec) out->spec = ast->spec;
                                out->flags |= ast->flags;
                                ok = 1;
                                ast = NULL;
                            }
                        }
                    }
                    if (ast) ast_free(ast);
                }
            }
            p->spec_a = saved_a;
            p->spec_b = saved_b;
            p->spec_c = saved_c;
            p->flags = saved_flags;
            if (!ok) {
                if (!forgiving) {
                    p->pos = saved_pos;
                    return 0;
                }
            }
            first_seg = 0;
            (void)first_seg;
            if (i == tend) break;
            seg_start = i + 1;
        }
        i++;
    }
    p->pos = saved_pos;
    return 1;
}

static int parse_attr(SelP *p, uint32_t end, CbSelCompound *c) {
    CbSelAttrAst a;
    uint32_t close = 0;
    int depth = 1;
    uint32_t i;
    CbCssToken *t;
    memset(&a, 0, sizeof(a));
    p->pos++; /* '[' */
    for (i = p->pos; i < end; i++) {
        uint32_t k = p->tv->items[i].kind;
        if (k == CB_TOK_LBRACKET) depth++;
        else if (k == CB_TOK_RBRACKET) {
            depth--;
            if (depth == 0) {
                close = i;
                break;
            }
        }
    }
    if (close == 0) return 0;
    /* Optional namespace prefix: ident| or *| */
    skip_ws_toks(p, close);
    if (p->pos + 1 < close && (tok_at(p, p->pos)->kind == CB_TOK_IDENT ||
                               tok_is_delim(tok_at(p, p->pos), '*') ||
                               tok_is_delim(tok_at(p, p->pos), '|')) &&
        tok_is_delim(tok_at(p, p->pos + 1), '|')) {
        p->pos += 2;
        skip_ws_toks(p, close);
    }
    if (p->pos >= close || tok_at(p, p->pos)->kind != CB_TOK_IDENT) return 0;
    t = tok_at(p, p->pos);
    a.name_off = t->start;
    a.name_len = t->len;
    p->pos++;
    skip_ws_toks(p, close);
    if (p->pos >= close) {
        if (compound_push_attr(c, &a) != 0) return 0;
        p->pos = close + 1;
        return 1;
    }
    t = tok_at(p, p->pos);
    if (tok_is_delim(t, '=')) {
        a.op = '=';
        p->pos++;
    } else if (t->kind == CB_TOK_DELIM &&
               (t->ch == '~' || t->ch == '|' || t->ch == '^' || t->ch == '$' || t->ch == '*') &&
               p->pos + 1 < close && tok_is_delim(tok_at(p, p->pos + 1), '=')) {
        a.op = t->ch;
        p->pos += 2;
    } else {
        return 0;
    }
    skip_ws_toks(p, close);
    if (p->pos >= close) return 0;
    t = tok_at(p, p->pos);
    if (t->kind == CB_TOK_IDENT) {
        a.val_off = t->start;
        a.val_len = t->len;
    } else if (t->kind == CB_TOK_STRING) {
        uint32_t sl = t->len;
        uint32_t so = t->start;
        if (sl >= 2 && p->text[so] == p->text[so + sl - 1]) {
            so++;
            sl -= 2;
        }
        a.val_off = so;
        a.val_len = sl;
        a.val_is_string = 1;
    } else {
        return 0;
    }
    p->pos++;
    skip_ws_toks(p, close);
    if (p->pos < close && tok_at(p, p->pos)->kind == CB_TOK_IDENT) {
        CbCssToken *fl = tok_at(p, p->pos);
        if ((fl->len == 1 && (p->text[fl->start] == 'i' || p->text[fl->start] == 'I'))) {
            a.fold = 1;
            p->pos++;
            skip_ws_toks(p, close);
        } else if ((fl->len == 1 && (p->text[fl->start] == 's' || p->text[fl->start] == 'S'))) {
            p->pos++;
            skip_ws_toks(p, close);
        }
    }
    if (p->pos != close) return 0;
    if (compound_push_attr(c, &a) != 0) return 0;
    p->pos = close + 1;
    return 1;
}

static int parse_an_plus_b(const char *s, size_t len, int32_t *out_a, int32_t *out_b) {
    char buf[64];
    size_t i;
    size_t n = 0;
    long a = 0;
    long b = 0;
    const char *p;
    const char *np;
    if (len + 1 > sizeof(buf)) return 0;
    for (i = 0; i < len && n < sizeof(buf) - 1; i++) {
        unsigned char c = (unsigned char)s[i];
        if (cb_css__is_ws(c)) continue;
        if (c >= 'A' && c <= 'Z') c = (unsigned char)(c - 'A' + 'a');
        buf[n++] = (char)c;
    }
    buf[n] = 0;
    if (n == 0) return 0;
    if (strcmp(buf, "odd") == 0) {
        *out_a = 2;
        *out_b = 1;
        return 1;
    }
    if (strcmp(buf, "even") == 0) {
        *out_a = 2;
        *out_b = 0;
        return 1;
    }
    np = strchr(buf, 'n');
    if (!np) {
        CPLUS_NULLABLE char *endp = NULL;
        long v = strtol(buf, &endp, 10);
        if (!endp || *endp) return 0;
        *out_a = 0;
        *out_b = (int32_t)v;
        return 1;
    }
    /* coefficient before n */
    if (np == buf || (np == buf + 1 && buf[0] == '+')) {
        a = 1;
    } else if (np == buf + 1 && buf[0] == '-') {
        a = -1;
    } else {
        char tmp[32];
        size_t plen = (size_t)(np - buf);
        CPLUS_NULLABLE char *endp = NULL;
        if (plen >= sizeof(tmp)) return 0;
        memcpy(tmp, buf, plen);
        tmp[plen] = 0;
        a = strtol(tmp, &endp, 10);
        if (!endp || *endp) return 0;
    }
    p = np + 1;
    if (*p == 0) {
        b = 0;
    } else if (*p == '+' || *p == '-') {
        CPLUS_NULLABLE char *endp = NULL;
        if (p[1] == 0) return 0;
        b = strtol(p, &endp, 10);
        if (!endp || *endp) return 0;
    } else {
        return 0;
    }
    *out_a = (int32_t)a;
    *out_b = (int32_t)b;
    return 1;
}

static int parse_nth(SelP *p, uint32_t inner_start, uint32_t inner_end, CbSelPseudoAst *ps) {
    uint32_t i;
    uint32_t of_at = 0;
    int found_of = 0;
    char buf[256];
    size_t n = 0;
    int depth = 0;
    for (i = inner_start; i < inner_end; i++) {
        CbCssToken *t = tok_at(p, i);
        if (t->kind == CB_TOK_LPAREN || t->kind == CB_TOK_FUNCTION) depth++;
        else if (t->kind == CB_TOK_RPAREN) {
            if (depth > 0) depth--;
        } else if (depth == 0 && t->kind == CB_TOK_IDENT && cb_css__slice_ieq(p->text, t->start, t->len, "of")) {
            of_at = i;
            found_of = 1;
            break;
        }
    }
    {
        uint32_t limit = found_of ? of_at : inner_end;
        for (i = inner_start; i < limit; i++) {
            CbCssToken *t = tok_at(p, i);
            if (t->kind == CB_TOK_WS) continue;
            if (n + t->len + 1 >= sizeof(buf)) return 0;
            memcpy(buf + n, p->text + t->start, t->len);
            n += t->len;
        }
    }
    if (!parse_an_plus_b(buf, n, &ps->a, &ps->b)) return 0;
    if (found_of) {
        CbSelList subs;
        memset(&subs, 0, sizeof(CbSelList));
        if (!parse_selector_list_tokens(p, of_at + 1, inner_end, 0, 0, &subs)) {
            list_clear(&subs);
            return 0;
        }
        if (subs.count == 0) {
            list_clear(&subs);
            return 0;
        }
        ps->of_list = (CbSelComplex **)malloc((size_t)subs.count * sizeof(CbSelComplex *));
        if (!ps->of_list) {
            list_clear(&subs);
            return 0;
        }
        for (i = 0; i < subs.count; i++) {
            ps->of_list[i] = (CbSelComplex *)calloc(1, sizeof(CbSelComplex));
            if (!ps->of_list[i]) {
                list_clear(&subs);
                return 0;
            }
            *ps->of_list[i] = subs.items[i]->cx;
            memset(&subs.items[i]->cx, 0, sizeof(CbSelComplex));
        }
        ps->of_count = subs.count;
        p->spec_a += (subs.spec >> 20) & 1023;
        p->spec_b += (subs.spec >> 10) & 1023;
        p->spec_c += subs.spec & 1023;
        list_clear(&subs);
    }
    return 1;
}

static int parse_pseudo(SelP *p, uint32_t end, CbSelCompound *c) {
    int double_colon = 0;
    CbCssToken *t;
    uint32_t name_off;
    uint32_t name_len;
    int is_func;
    CbSelPseudoAst ps;

    memset(&ps, 0, sizeof(ps));
    p->pos++; /* ':' */
    if (p->pos < end && tok_at(p, p->pos)->kind == CB_TOK_COLON) {
        double_colon = 1;
        p->pos++;
    }
    if (p->pos >= end) return 0;
    t = tok_at(p, p->pos);
    if (t->kind != CB_TOK_IDENT && t->kind != CB_TOK_FUNCTION) return 0;
    name_off = t->start;
    name_len = t->len;
    is_func = t->kind == CB_TOK_FUNCTION;
    p->pos++;
    {
        const char *nm = p->text + name_off;
        size_t nl = name_len;
        int is_pseudo_elem = double_colon;
        static const char *elem_names[] = {"before", "after", "first-line", "first-letter",
                                           "marker", "placeholder", "selection", "backdrop",
                                           "file-selector-button", "details-content", NULL};
        int i;
        if (!is_pseudo_elem) {
            for (i = 0; elem_names[i]; i++) {
                if (cb_css__ieqn(nm, nl, elem_names[i], strlen(elem_names[i]))) {
                    is_pseudo_elem = 1;
                    break;
                }
            }
        }
        if (is_pseudo_elem) {
            if (is_func) {
                uint32_t close = find_close_paren(p, p->pos, end);
                if (close == 0) return 0;
                p->pos = close + 1;
            }
            ps.kind = CB_PS_PSEUDO_ELEMENT;
            p->flags |= CB_SEL_PSEUDO_ELEMENT;
            p->spec_c++;
            if (compound_push_pseudo(c, &ps) != 0) return 0;
            return 1;
        }
        if (is_func) {
            uint32_t inner_start = p->pos;
            uint32_t close = find_close_paren(p, p->pos, end);
            if (close == 0) return 0;
            p->pos = close + 1;
            if (cb_css__ieq(nm, nl, "is") || cb_css__ieq(nm, nl, "matches") ||
                cb_css__ieq(nm, nl, "-webkit-any")) {
                CbSelList subs;
                uint32_t k;
                memset(&subs, 0, sizeof(CbSelList));
                if (!parse_selector_list_tokens(p, inner_start, close, 1, 0, &subs)) {
                    list_clear(&subs);
                    return 0;
                }
                if (subs.count == 0) {
                    ps.kind = CB_PS_NEVER;
                    p->spec_b++;
                } else {
                    ps.kind = CB_PS_IS;
                    ps.subs = (CbSelComplex **)malloc((size_t)subs.count * sizeof(CbSelComplex *));
                    if (!ps.subs) {
                        list_clear(&subs);
                        return 0;
                    }
                    for (k = 0; k < subs.count; k++) {
                        ps.subs[k] = (CbSelComplex *)calloc(1, sizeof(CbSelComplex));
                        if (!ps.subs[k]) {
                            list_clear(&subs);
                            return 0;
                        }
                        *ps.subs[k] = subs.items[k]->cx;
                        memset(&subs.items[k]->cx, 0, sizeof(CbSelComplex));
                    }
                    ps.sub_count = subs.count;
                    p->spec_a += (subs.spec >> 20) & 1023;
                    p->spec_b += (subs.spec >> 10) & 1023;
                    p->spec_c += subs.spec & 1023;
                }
                list_clear(&subs);
                if (compound_push_pseudo(c, &ps) != 0) return 0;
                return 1;
            }
            if (cb_css__ieq(nm, nl, "where")) {
                CbSelList subs;
                uint32_t k;
                memset(&subs, 0, sizeof(CbSelList));
                if (!parse_selector_list_tokens(p, inner_start, close, 1, 0, &subs)) {
                    list_clear(&subs);
                    return 0;
                }
                if (subs.count == 0) {
                    ps.kind = CB_PS_NEVER;
                } else {
                    ps.kind = CB_PS_WHERE;
                    ps.subs = (CbSelComplex **)malloc((size_t)subs.count * sizeof(CbSelComplex *));
                    if (!ps.subs) {
                        list_clear(&subs);
                        return 0;
                    }
                    for (k = 0; k < subs.count; k++) {
                        ps.subs[k] = (CbSelComplex *)calloc(1, sizeof(CbSelComplex));
                        if (!ps.subs[k]) {
                            list_clear(&subs);
                            return 0;
                        }
                        *ps.subs[k] = subs.items[k]->cx;
                        memset(&subs.items[k]->cx, 0, sizeof(CbSelComplex));
                    }
                    ps.sub_count = subs.count;
                }
                list_clear(&subs);
                if (compound_push_pseudo(c, &ps) != 0) return 0;
                return 1;
            }
            if (cb_css__ieq(nm, nl, "not")) {
                CbSelList subs;
                uint32_t k;
                memset(&subs, 0, sizeof(CbSelList));
                if (!parse_selector_list_tokens(p, inner_start, close, 0, 0, &subs)) {
                    list_clear(&subs);
                    return 0;
                }
                if (subs.count == 0) {
                    list_clear(&subs);
                    return 0;
                }
                ps.kind = CB_PS_NOT;
                ps.subs = (CbSelComplex **)malloc((size_t)subs.count * sizeof(CbSelComplex *));
                if (!ps.subs) {
                    list_clear(&subs);
                    return 0;
                }
                for (k = 0; k < subs.count; k++) {
                    ps.subs[k] = (CbSelComplex *)calloc(1, sizeof(CbSelComplex));
                    if (!ps.subs[k]) {
                        list_clear(&subs);
                        return 0;
                    }
                    *ps.subs[k] = subs.items[k]->cx;
                    memset(&subs.items[k]->cx, 0, sizeof(CbSelComplex));
                }
                ps.sub_count = subs.count;
                p->spec_a += (subs.spec >> 20) & 1023;
                p->spec_b += (subs.spec >> 10) & 1023;
                p->spec_c += subs.spec & 1023;
                list_clear(&subs);
                if (compound_push_pseudo(c, &ps) != 0) return 0;
                return 1;
            }
            if (cb_css__ieq(nm, nl, "has")) {
                CbSelList subs;
                uint32_t k;
                memset(&subs, 0, sizeof(CbSelList));
                if (!parse_selector_list_tokens(p, inner_start, close, 0, 1, &subs)) {
                    list_clear(&subs);
                    return 0;
                }
                if (subs.count == 0) {
                    list_clear(&subs);
                    return 0;
                }
                ps.kind = CB_PS_HAS;
                ps.subs = (CbSelComplex **)malloc((size_t)subs.count * sizeof(CbSelComplex *));
                if (!ps.subs) {
                    list_clear(&subs);
                    return 0;
                }
                for (k = 0; k < subs.count; k++) {
                    ps.subs[k] = (CbSelComplex *)calloc(1, sizeof(CbSelComplex));
                    if (!ps.subs[k]) {
                        list_clear(&subs);
                        return 0;
                    }
                    *ps.subs[k] = subs.items[k]->cx;
                    memset(&subs.items[k]->cx, 0, sizeof(CbSelComplex));
                }
                ps.sub_count = subs.count;
                p->spec_a += (subs.spec >> 20) & 1023;
                p->spec_b += (subs.spec >> 10) & 1023;
                p->spec_c += subs.spec & 1023;
                list_clear(&subs);
                if (compound_push_pseudo(c, &ps) != 0) return 0;
                return 1;
            }
            if (cb_css__ieq(nm, nl, "nth-child") || cb_css__ieq(nm, nl, "nth-last-child") ||
                cb_css__ieq(nm, nl, "nth-of-type") || cb_css__ieq(nm, nl, "nth-last-of-type")) {
                if (cb_css__ieq(nm, nl, "nth-child")) ps.kind = CB_PS_NTH_CHILD;
                else if (cb_css__ieq(nm, nl, "nth-last-child")) ps.kind = CB_PS_NTH_LAST_CHILD;
                else if (cb_css__ieq(nm, nl, "nth-of-type")) ps.kind = CB_PS_NTH_OF_TYPE;
                else ps.kind = CB_PS_NTH_LAST_OF_TYPE;
                if (!parse_nth(p, inner_start, close, &ps)) return 0;
                p->spec_b++;
                if (compound_push_pseudo(c, &ps) != 0) return 0;
                return 1;
            }
            if (cb_css__ieq(nm, nl, "lang") || cb_css__ieq(nm, nl, "dir")) {
                uint32_t off = 0;
                uint32_t l = 0;
                if (inner_start < close) {
                    off = tok_at(p, inner_start)->start;
                    l = tok_at(p, close - 1)->start + tok_at(p, close - 1)->len - off;
                }
                ps.kind = cb_css__ieq(nm, nl, "lang") ? CB_PS_LANG : CB_PS_DIR;
                ps.arg_off = off;
                ps.arg_len = l;
                p->spec_b++;
                if (compound_push_pseudo(c, &ps) != 0) return 0;
                return 1;
            }
            return 0;
        }
        /* simple pseudo classes */
        ps.kind = CB_PS_UNKNOWN;
        if (cb_css__ieq(nm, nl, "root")) ps.kind = CB_PS_ROOT;
        else if (cb_css__ieq(nm, nl, "scope")) ps.kind = CB_PS_SCOPE;
        else if (cb_css__ieq(nm, nl, "empty")) ps.kind = CB_PS_EMPTY;
        else if (cb_css__ieq(nm, nl, "first-child")) ps.kind = CB_PS_FIRST_CHILD;
        else if (cb_css__ieq(nm, nl, "last-child")) ps.kind = CB_PS_LAST_CHILD;
        else if (cb_css__ieq(nm, nl, "only-child")) ps.kind = CB_PS_ONLY_CHILD;
        else if (cb_css__ieq(nm, nl, "first-of-type")) ps.kind = CB_PS_FIRST_OF_TYPE;
        else if (cb_css__ieq(nm, nl, "last-of-type")) ps.kind = CB_PS_LAST_OF_TYPE;
        else if (cb_css__ieq(nm, nl, "only-of-type")) ps.kind = CB_PS_ONLY_OF_TYPE;
        else if (cb_css__ieq(nm, nl, "link") || cb_css__ieq(nm, nl, "-webkit-any-link") ||
                 cb_css__ieq(nm, nl, "any-link"))
            ps.kind = CB_PS_LINK;
        else if (cb_css__ieq(nm, nl, "visited")) ps.kind = CB_PS_VISITED;
        else if (cb_css__ieq(nm, nl, "hover")) ps.kind = CB_PS_HOVER;
        else if (cb_css__ieq(nm, nl, "active")) ps.kind = CB_PS_ACTIVE;
        else if (cb_css__ieq(nm, nl, "focus")) ps.kind = CB_PS_FOCUS;
        else if (cb_css__ieq(nm, nl, "focus-within")) ps.kind = CB_PS_FOCUS_WITHIN;
        else if (cb_css__ieq(nm, nl, "focus-visible")) ps.kind = CB_PS_FOCUS_VISIBLE;
        else if (cb_css__ieq(nm, nl, "checked")) ps.kind = CB_PS_CHECKED;
        else if (cb_css__ieq(nm, nl, "disabled")) ps.kind = CB_PS_DISABLED;
        else if (cb_css__ieq(nm, nl, "enabled")) ps.kind = CB_PS_ENABLED;
        else if (cb_css__ieq(nm, nl, "required")) ps.kind = CB_PS_REQUIRED;
        else if (cb_css__ieq(nm, nl, "optional")) ps.kind = CB_PS_OPTIONAL;
        else if (cb_css__ieq(nm, nl, "read-only")) ps.kind = CB_PS_READ_ONLY;
        else if (cb_css__ieq(nm, nl, "read-write")) ps.kind = CB_PS_READ_WRITE;
        else if (cb_css__ieq(nm, nl, "placeholder-shown")) ps.kind = CB_PS_PLACEHOLDER_SHOWN;
        else if (cb_css__ieq(nm, nl, "target")) ps.kind = CB_PS_TARGET;
        else if (cb_css__ieq(nm, nl, "defined")) ps.kind = CB_PS_DEFINED;
        else return 0;
        p->spec_b++;
        if (compound_push_pseudo(c, &ps) != 0) return 0;
        return 1;
    }
}

static int parse_compound(SelP *p, uint32_t end, CbSelCompound *c) {
    int any = 0;
    memset(c, 0, sizeof(*c));
    if (p->pos < end) {
        CbCssToken *t = tok_at(p, p->pos);
        int is_type = 0;
        int is_star = 0;
        if (t->kind == CB_TOK_IDENT) is_type = 1;
        else if (tok_is_delim(t, '*')) is_star = 1;
        /* namespace prefix forms: ident|type, *|type, |type */
        if ((is_type || is_star) && p->pos + 2 < end && tok_is_delim(tok_at(p, p->pos + 1), '|') &&
            (tok_at(p, p->pos + 2)->kind == CB_TOK_IDENT || tok_is_delim(tok_at(p, p->pos + 2), '*'))) {
            p->pos += 2;
            t = tok_at(p, p->pos);
            is_type = t->kind == CB_TOK_IDENT;
            is_star = tok_is_delim(t, '*');
        } else if (tok_is_delim(t, '|') && p->pos + 1 < end &&
                   (tok_at(p, p->pos + 1)->kind == CB_TOK_IDENT || tok_is_delim(tok_at(p, p->pos + 1), '*'))) {
            p->pos += 1;
            t = tok_at(p, p->pos);
            is_type = t->kind == CB_TOK_IDENT;
            is_star = tok_is_delim(t, '*');
        }
        if (is_type) {
            c->tag_off = t->start;
            c->tag_len = t->len;
            c->has_tag = 1;
            p->spec_c++;
            any = 1;
            p->pos++;
        } else if (is_star) {
            c->universal = 1;
            any = 1;
            p->pos++;
        }
    }
    while (p->pos < end) {
        CbCssToken *t = tok_at(p, p->pos);
        if (t->kind == CB_TOK_HASH) {
            if (compound_push_id(c, t->start, t->len) != 0) return 0;
            p->spec_a++;
            p->pos++;
            any = 1;
        } else if (tok_is_delim(t, '.')) {
            p->pos++;
            if (p->pos >= end || tok_at(p, p->pos)->kind != CB_TOK_IDENT) return 0;
            t = tok_at(p, p->pos);
            if (compound_push_class(c, t->start, t->len) != 0) return 0;
            p->spec_b++;
            p->pos++;
            any = 1;
        } else if (t->kind == CB_TOK_COLON) {
            if (!parse_pseudo(p, end, c)) return 0;
            any = 1;
        } else if (t->kind == CB_TOK_LBRACKET) {
            if (!parse_attr(p, end, c)) return 0;
            p->spec_b++;
            any = 1;
        } else {
            break;
        }
    }
    return any;
}

static int parse_complex(SelP *p, uint32_t end, int relative, CbSelComplex *cx) {
    uint8_t pending_comb = ' ';
    int have_compound = 0;
    int have_pending = 0;
    p->depth++;
    if (p->depth > 32) {
        p->depth--;
        return 0;
    }
    skip_ws_toks(p, end);
    if (p->pos >= end) {
        p->depth--;
        return 0;
    }
    if (relative) {
        CbSelCompound scope;
        CbSelPseudoAst ps;
        memset(&scope, 0, sizeof(scope));
        memset(&ps, 0, sizeof(ps));
        ps.kind = CB_PS_SCOPE;
        if (compound_push_pseudo(&scope, &ps) != 0) {
            compound_clear(&scope);
            p->depth--;
            return 0;
        }
        if (complex_append_compound(cx, &scope, ' ') != 0) {
            compound_clear(&scope);
            p->depth--;
            return 0;
        }
        cx->anchored = 1;
        pending_comb = ' ';
        if (p->pos < end) {
            CbCssToken *lt = tok_at(p, p->pos);
            if (lt->kind == CB_TOK_DELIM && (lt->ch == '>' || lt->ch == '+' || lt->ch == '~')) {
                pending_comb = lt->ch;
                p->pos++;
                skip_ws_toks(p, end);
            }
        }
        cx->leading_comb = pending_comb;
        have_compound = 1; /* scope pseudo compound counts */
    }
    for (;;) {
        CbSelCompound c;
        int had_ws;
        if (!parse_compound(p, end, &c)) {
            compound_clear(&c);
            p->depth--;
            return 0;
        }
        if (complex_append_compound(cx, &c, have_compound ? pending_comb : ' ') != 0) {
            compound_clear(&c);
            p->depth--;
            return 0;
        }
        have_compound = 1;
        have_pending = 0;
        had_ws = 0;
        while (p->pos < end && tok_at(p, p->pos)->kind == CB_TOK_WS) {
            p->pos++;
            had_ws = 1;
        }
        if (p->pos >= end) break;
        {
            CbCssToken *t = tok_at(p, p->pos);
            if (t->kind == CB_TOK_COMMA) break;
            if (t->kind == CB_TOK_DELIM && (t->ch == '>' || t->ch == '+' || t->ch == '~')) {
                pending_comb = t->ch;
                p->pos++;
                skip_ws_toks(p, end);
                have_pending = 1;
            } else if (had_ws) {
                pending_comb = ' ';
                have_pending = 1;
            } else {
                p->depth--;
                return 0;
            }
        }
        if (p->pos >= end) {
            p->depth--;
            return 0; /* dangling combinator */
        }
        (void)have_pending;
    }
    p->depth--;
    return have_compound ? 1 : 0;
}

/* ------------------------------------------------------------------ */
/* Compilation API                                                     */
/* ------------------------------------------------------------------ */

int cb_css__sel_has_top_comma(const char *text, size_t len) {
    CbCssTokVec tv;
    uint32_t i;
    int depth = 0;
    int found = 0;
    if (cb_css__tokenize(text, len, &tv) != 0) return 0;
    for (i = 0; i < tv.count; i++) {
        uint32_t k = tv.items[i].kind;
        if (k == CB_TOK_LPAREN || k == CB_TOK_FUNCTION || k == CB_TOK_LBRACKET) depth++;
        else if (k == CB_TOK_RPAREN || k == CB_TOK_RBRACKET) {
            if (depth > 0) depth--;
        } else if (k == CB_TOK_COMMA && depth == 0) {
            found = 1;
            break;
        }
    }
    cb_css__tokvec_drop(&tv);
    return found;
}

CPLUS_NULLABLE CbSelAst *cb_css__sel_compile_one(const char *text, size_t len, uint32_t *out_spec,
                                                 uint32_t *out_flags) {
    CbCssTokVec tv;
    SelP p;
    CbSelAst *ast;
    uint32_t ts = 0;
    uint32_t te;
    char *copy;
    if (out_spec) *out_spec = 0;
    if (out_flags) *out_flags = 0;
    if (!text) return NULL;
    /* Parsing text that lives inside the intern store would dangle when
     * interning the AST text reallocates that store; parse a stable copy. */
    copy = (char *)malloc(len + 1);
    if (!copy) return NULL;
    memcpy(copy, text, len);
    copy[len] = '\0';
    text = copy;
    if (cb_css__tokenize(text, len, &tv) != 0) {
        free(copy);
        return NULL;
    }
    te = tv.count;
    while (ts < te && tv.items[ts].kind == CB_TOK_WS) ts++;
    while (te > ts && tv.items[te - 1].kind == CB_TOK_WS) te--;
    if (ts >= te) {
        cb_css__tokvec_drop(&tv);
        free(copy);
        return NULL;
    }
    memset(&p, 0, sizeof(p));
    p.text = text;
    p.text_len = (uint32_t)len;
    p.tv = &tv;
    p.pos = ts;
    ast = (CbSelAst *)calloc(1, sizeof(CbSelAst));
    if (!ast) {
        cb_css__tokvec_drop(&tv);
        free(copy);
        return NULL;
    }
    if (!parse_complex(&p, te, 0, &ast->cx)) {
        ast_free(ast);
        cb_css__tokvec_drop(&tv);
        free(copy);
        return NULL;
    }
    skip_ws_toks(&p, te);
    if (p.pos != te) {
        ast_free(ast);
        cb_css__tokvec_drop(&tv);
        free(copy);
        return NULL;
    }
    ast->spec = enc_spec(p.spec_a, p.spec_b, p.spec_c);
    ast->flags = p.flags;
    ast->text_id = cb_css__sel_intern_text(text, len);
    if (out_spec) *out_spec = ast->spec;
    if (out_flags) *out_flags = ast->flags;
    cb_css__tokvec_drop(&tv);
    free(copy);
    return ast;
}

int cb_css__sel_validate(const char *text, size_t len, uint32_t *out_spec, uint32_t *out_flags) {
    CbSelAst *ast = cb_css__sel_compile_one(text, len, out_spec, out_flags);
    if (!ast) return -1;
    cb_css__sel_free(ast);
    return 0;
}

int cb_css__sel_compile_list(const char *text, size_t len, CbSelList *out) {
    CbCssTokVec tv;
    SelP p;
    CbSelList list;
    uint32_t ts = 0;
    uint32_t te;
    int ok = 0;
    char *copy;
    if (!out) return -1;
    memset(out, 0, sizeof(*out));
    if (!text) return -1;
    copy = (char *)malloc(len + 1);
    if (!copy) return -1;
    memcpy(copy, text, len);
    copy[len] = '\0';
    text = copy;
    if (cb_css__tokenize(text, len, &tv) != 0) {
        free(copy);
        return -1;
    }
    te = tv.count;
    while (ts < te && tv.items[ts].kind == CB_TOK_WS) ts++;
    while (te > ts && tv.items[te - 1].kind == CB_TOK_WS) te--;
    memset(&p, 0, sizeof(p));
    p.text = text;
    p.text_len = (uint32_t)len;
    p.tv = &tv;
    memset(&list, 0, sizeof(list));
    if (ts < te && parse_selector_list_tokens(&p, ts, te, 0, 0, &list) && list.count > 0) {
        ok = 1;
        out->items = list.items;
        out->count = list.count;
        out->capacity = list.capacity;
        out->spec = list.spec;
        out->flags = list.flags;
        list.items = NULL;
        list.count = 0;
    }
    list_clear(&list);
    cb_css__tokvec_drop(&tv);
    free(copy);
    return ok ? 0 : -1;
}

void cb_css__sel_list_clear(CbSelList *list) {
    uint32_t i;
    if (!list) return;
    if (list->items) {
        for (i = 0; i < list->count; i++) ast_free(list->items[i]);
        free(list->items);
    }
    memset(list, 0, sizeof(*list));
}

void cb_css__sel_free(CbSelAst *ast) { ast_free(ast); }

void cb_css__sel_clear(CbSelAst *ast) {
    if (ast) complex_clear(&ast->cx);
}

uint32_t cb_css__sel_ast_spec(const CbSelAst *ast) { return ast ? ast->spec : 0; }
uint32_t cb_css__sel_ast_flags(const CbSelAst *ast) { return ast ? ast->flags : 0; }

uint32_t cb_css__sel_flags_public(uint32_t flags) { return flags & CB_SEL__FLAGS_MASK; }

/* ------------------------------------------------------------------ */
/* DOM helpers for matching                                            */
/* ------------------------------------------------------------------ */

static const CbNode *node_at(const CbDom *dom, uint32_t id) {
    if (!dom || id == 0 || id >= dom->node_count) return NULL;
    return &dom->nodes[id];
}

static int node_is_element(const CbDom *dom, uint32_t id) {
    const CbNode *n = node_at(dom, id);
    return n && n->type == CB_NT_ELEMENT;
}

static uint32_t parent_element(const CbDom *dom, uint32_t id) {
    const CbNode *n = node_at(dom, id);
    if (!n) return 0;
    id = n->parent;
    while (id != 0) {
        n = node_at(dom, id);
        if (!n) return 0;
        if (n->type == CB_NT_ELEMENT) return id;
        id = n->parent;
    }
    return 0;
}

static uint32_t next_element(const CbDom *dom, uint32_t id) {
    const CbNode *n = node_at(dom, id);
    if (!n) return 0;
    id = n->next;
    while (id != 0) {
        n = node_at(dom, id);
        if (!n) return 0;
        if (n->type == CB_NT_ELEMENT) return id;
        id = n->next;
    }
    return 0;
}

static uint32_t prev_element(const CbDom *dom, uint32_t id) {
    const CbNode *n = node_at(dom, id);
    if (!n) return 0;
    id = n->prev;
    while (id != 0) {
        n = node_at(dom, id);
        if (!n) return 0;
        if (n->type == CB_NT_ELEMENT) return id;
        id = n->prev;
    }
    return 0;
}

static uint32_t first_element_child(const CbDom *dom, uint32_t id) {
    const CbNode *n = node_at(dom, id);
    if (!n) return 0;
    id = n->first_child;
    while (id != 0) {
        n = node_at(dom, id);
        if (!n) return 0;
        if (n->type == CB_NT_ELEMENT) return id;
        id = n->next;
    }
    return 0;
}

static const char *node_tag(const CbDom *dom, const CbNode *n, size_t *len) {
    const char *s = cb_intern_str(&dom->intern, n->tag);
    if (len) *len = cb_intern_len(&dom->intern, n->tag);
    return s ? s : "";
}

static CPLUS_NULLABLE const char *attr_value(const CbDom *dom, uint32_t node, const char *name,
                                             CPLUS_NULLABLE size_t *out_len) {
    const CbNode *n = node_at(dom, node);
    uint32_t i;
    if (out_len) *out_len = 0;
    if (!n || n->type != CB_NT_ELEMENT) return NULL;
    for (i = 0; i < n->attr_count; i++) {
        const CbAttr *a = &dom->attrs[n->attr_offset + i];
        const char *an = cb_intern_str(&dom->intern, a->name);
        size_t al = cb_intern_len(&dom->intern, a->name);
        if (an && cb_css__ieqn(an, al, name, strlen(name))) {
            const char *v = cb_intern_str(&dom->intern, a->value);
            if (out_len) *out_len = cb_intern_len(&dom->intern, a->value);
            return v ? v : "";
        }
    }
    return NULL;
}

static int has_attr(const CbDom *dom, uint32_t node, const char *name) {
    return attr_value(dom, node, name, NULL) != NULL;
}

static int class_list_has(const char *list, size_t llen, const char *cls, size_t clen) {
    size_t i = 0;
    while (i < llen) {
        size_t a;
        while (i < llen && cb_css__is_ws((unsigned char)list[i])) i++;
        a = i;
        while (i < llen && !cb_css__is_ws((unsigned char)list[i])) i++;
        if (i > a && i - a == clen && memcmp(list + a, cls, clen) == 0) return 1;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Matcher                                                             */
/* ------------------------------------------------------------------ */

static int match_complex_at(const CbDom *dom, const char *text, uint32_t node, const CbSelComplex *cx,
                            uint32_t idx, uint32_t anchor);

static int slice_eq(const char *a, size_t alen, const char *b, size_t blen, int fold) {
    if (fold) return cb_css__ieqn(a, alen, b, blen);
    return alen == blen && (alen == 0 || memcmp(a, b, alen) == 0);
}

static int match_attr(const CbDom *dom, const char *text, uint32_t node, const CbSelAttrAst *a) {
    char name[128];
    size_t nl = a->name_len;
    const char *val;
    size_t vl = 0;
    const char *want = text + a->val_off;
    size_t wl = a->val_len;
    if (nl >= sizeof(name)) nl = sizeof(name) - 1;
    memcpy(name, text + a->name_off, nl);
    name[nl] = 0;
    val = attr_value(dom, node, name, &vl);
    if (!val) return 0;
    if (a->op == 0) return 1;
    if (wl == 0) return 0;
    switch (a->op) {
        case '=':
            return slice_eq(val, vl, want, wl, a->fold);
        case '~': {
            size_t i = 0;
            while (i < vl) {
                size_t b;
                while (i < vl && cb_css__is_ws((unsigned char)val[i])) i++;
                b = i;
                while (i < vl && !cb_css__is_ws((unsigned char)val[i])) i++;
                if (i > b && slice_eq(val + b, i - b, want, wl, a->fold)) return 1;
            }
            return 0;
        }
        case '|':
            if (slice_eq(val, vl, want, wl, a->fold)) return 1;
            return vl > wl && slice_eq(val, wl, want, wl, a->fold) && val[wl] == '-';
        case '^':
            return vl >= wl && slice_eq(val, wl, want, wl, a->fold);
        case '$':
            return vl >= wl && slice_eq(val + (vl - wl), wl, want, wl, a->fold);
        case '*': {
            size_t i;
            if (wl > vl) return 0;
            for (i = 0; i + wl <= vl; i++) {
                if (slice_eq(val + i, wl, want, wl, a->fold)) return 1;
            }
            return 0;
        }
        default:
            return 0;
    }
}

static int is_root_element(const CbDom *dom, uint32_t node) {
    const CbNode *n = node_at(dom, node);
    uint32_t p;
    if (!n || n->type != CB_NT_ELEMENT) return 0;
    p = n->parent;
    while (p != 0) {
        if (node_is_element(dom, p)) return 0;
        p = node_at(dom, p) ? node_at(dom, p)->parent : 0;
    }
    return 1;
}

static int match_nth(const CbDom *dom, const char *text, uint32_t node, const CbSelPseudoAst *ps) {
    int of_type = ps->kind == CB_PS_NTH_OF_TYPE || ps->kind == CB_PS_NTH_LAST_OF_TYPE;
    int from_end = ps->kind == CB_PS_NTH_LAST_CHILD || ps->kind == CB_PS_NTH_LAST_OF_TYPE;
    const CbNode *target = node_at(dom, node);
    uint32_t first;
    uint32_t cur;
    long index = 0;
    long total = 0;
    long my_index = 0;

    if (!target) return 0;
    first = node;
    while (prev_element(dom, first) != 0) first = prev_element(dom, first);
    cur = first;
    while (cur != 0) {
        int included = 1;
        const CbNode *cn = node_at(dom, cur);
        if (of_type) {
            if (!cn || cn->tag != target->tag) included = 0;
        }
        if (included && ps->of_count > 0) {
            uint32_t k;
            int matched = 0;
            for (k = 0; k < ps->of_count; k++) {
                if (match_complex_at(dom, text, cur, ps->of_list[k], ps->of_list[k]->count - 1, 0)) {
                    matched = 1;
                    break;
                }
            }
            if (!matched) included = 0;
        }
        if (included) {
            index++;
            if (cur == node) my_index = index;
            total = index;
        }
        cur = next_element(dom, cur);
    }
    if (my_index == 0) return 0;
    if (from_end) my_index = total - my_index + 1;
    if (ps->a == 0) return my_index == ps->b;
    {
        long diff = my_index - ps->b;
        if (diff % ps->a != 0) return 0;
        return diff / ps->a >= 0;
    }
}

static int match_lang(const CbDom *dom, uint32_t node, const char *arg, size_t arglen) {
    uint32_t cur = node;
    CPLUS_NULLABLE const char *lang = NULL;
    size_t ll = 0;
    char want[64];
    size_t wl = 0;
    size_t i = 0;
    while (i < arglen && wl + 1 < sizeof(want)) {
        unsigned char c = (unsigned char)arg[i];
        if (cb_css__is_ws(c) || c == ',') break;
        if (c == '"' || c == '\'') {
            i++;
            continue;
        }
        want[wl++] = (char)c;
        i++;
    }
    want[wl] = 0;
    while (cur != 0) {
        if (node_is_element(dom, cur)) {
            lang = attr_value(dom, cur, "lang", &ll);
            if (lang) break;
        }
        cur = node_at(dom, cur) ? node_at(dom, cur)->parent : 0;
    }
    if (!lang) return 0;
    if (cb_css__ieqn(lang, ll, want, wl)) return 1;
    return ll > wl && cb_css__ieqn(lang, wl, want, wl) && lang[wl] == '-';
}

static int match_dir(const CbDom *dom, uint32_t node, const char *arg, size_t arglen) {
    char want[16];
    size_t wl = 0;
    size_t i = 0;
    uint32_t cur = node;
    CPLUS_NULLABLE const char *dir = NULL;
    size_t dl = 0;
    while (i < arglen && cb_css__is_ws((unsigned char)arg[i])) i++;
    while (i < arglen && !cb_css__is_ws((unsigned char)arg[i]) && wl + 1 < sizeof(want)) {
        want[wl++] = arg[i++];
    }
    want[wl] = 0;
    while (cur != 0) {
        if (node_is_element(dom, cur)) {
            dir = attr_value(dom, cur, "dir", &dl);
            if (dir) break;
        }
        cur = node_at(dom, cur) ? node_at(dom, cur)->parent : 0;
    }
    if (!dir) return cb_css__ieqn(want, wl, "ltr", 3);
    return cb_css__ieqn(dir, dl, want, wl);
}

static int tag_is_one_of(const CbDom *dom, uint32_t node, const char **names) {
    const CbNode *n = node_at(dom, node);
    size_t tl = 0;
    const char *tag;
    int i;
    if (!n || n->type != CB_NT_ELEMENT) return 0;
    tag = node_tag(dom, n, &tl);
    for (i = 0; names[i]; i++) {
        if (cb_css__ieqn(tag, tl, names[i], strlen(names[i]))) return 1;
    }
    return 0;
}

static int has_in_subtree(const CbDom *dom, const char *text, uint32_t root, const CbSelComplex *cx,
                          uint32_t anchor) {
    uint32_t child = first_element_child(dom, root);
    while (child != 0) {
        if (match_complex_at(dom, text, child, cx, cx->count - 1, anchor)) return 1;
        if (has_in_subtree(dom, text, child, cx, anchor)) return 1;
        child = next_element(dom, child);
    }
    return 0;
}

static int match_complex(const CbDom *dom, const char *text, uint32_t node, const CbSelComplex *cx,
                         uint32_t anchor) {
    if (!cx || cx->count == 0) return 0;
    return match_complex_at(dom, text, node, cx, cx->count - 1, anchor);
}

static int match_pseudo(const CbDom *dom, const char *text, uint32_t node, const CbSelPseudoAst *ps,
                        uint32_t anchor) {
    uint32_t i;
    switch (ps->kind) {
        case CB_PS_IS:
        case CB_PS_WHERE:
            for (i = 0; i < ps->sub_count; i++) {
                if (match_complex(dom, text, node, ps->subs[i], anchor)) return 1;
            }
            return 0;
        case CB_PS_NOT:
            for (i = 0; i < ps->sub_count; i++) {
                if (match_complex(dom, text, node, ps->subs[i], anchor)) return 0;
            }
            return 1;
        case CB_PS_HAS: {
            for (i = 0; i < ps->sub_count; i++) {
                const CbSelComplex *sub = ps->subs[i];
                uint8_t lead = sub->leading_comb;
                if (lead == '+' || lead == '~') {
                    uint32_t sib = next_element(dom, node);
                    while (sib != 0) {
                        if (match_complex_at(dom, text, sib, sub, sub->count - 1, node)) return 1;
                        if (has_in_subtree(dom, text, sib, sub, node)) return 1;
                        if (lead == '+') break;
                        sib = next_element(dom, sib);
                    }
                } else {
                    if (has_in_subtree(dom, text, node, sub, node)) return 1;
                }
            }
            return 0;
        }
        case CB_PS_NTH_CHILD:
        case CB_PS_NTH_LAST_CHILD:
        case CB_PS_NTH_OF_TYPE:
        case CB_PS_NTH_LAST_OF_TYPE:
            return match_nth(dom, text, node, ps);
        case CB_PS_FIRST_CHILD:
            return prev_element(dom, node) == 0;
        case CB_PS_LAST_CHILD:
            return next_element(dom, node) == 0;
        case CB_PS_ONLY_CHILD:
            return prev_element(dom, node) == 0 && next_element(dom, node) == 0;
        case CB_PS_FIRST_OF_TYPE:
        case CB_PS_LAST_OF_TYPE:
        case CB_PS_ONLY_OF_TYPE: {
            const CbNode *n = node_at(dom, node);
            uint32_t sib;
            int any_prev = 0;
            int any_next = 0;
            if (!n) return 0;
            for (sib = prev_element(dom, node); sib != 0; sib = prev_element(dom, sib)) {
                const CbNode *sn = node_at(dom, sib);
                if (sn && sn->tag == n->tag) {
                    any_prev = 1;
                    break;
                }
            }
            for (sib = next_element(dom, node); sib != 0; sib = next_element(dom, sib)) {
                const CbNode *sn = node_at(dom, sib);
                if (sn && sn->tag == n->tag) {
                    any_next = 1;
                    break;
                }
            }
            if (ps->kind == CB_PS_FIRST_OF_TYPE) return !any_prev;
            if (ps->kind == CB_PS_LAST_OF_TYPE) return !any_next;
            return !any_prev && !any_next;
        }
        case CB_PS_ROOT:
            return is_root_element(dom, node);
        case CB_PS_SCOPE:
            if (anchor != 0) return node == anchor;
            return is_root_element(dom, node);
        case CB_PS_EMPTY: {
            const CbNode *n = node_at(dom, node);
            uint32_t ch;
            if (!n) return 0;
            ch = n->first_child;
            while (ch != 0) {
                const CbNode *cn = node_at(dom, ch);
                if (!cn) break;
                if (cn->type == CB_NT_ELEMENT) return 0;
                if (cn->type == CB_NT_TEXT && cb_intern_len(&dom->intern, cn->text) > 0) return 0;
                ch = cn->next;
            }
            return 1;
        }
        case CB_PS_LINK: {
            static const char *links[] = {"a", "area", "link", NULL};
            return tag_is_one_of(dom, node, links) && has_attr(dom, node, "href");
        }
        case CB_PS_CHECKED: {
            static const char *inputs[] = {"input", NULL};
            static const char *options[] = {"option", NULL};
            if (tag_is_one_of(dom, node, inputs) && has_attr(dom, node, "checked")) return 1;
            if (tag_is_one_of(dom, node, options) && has_attr(dom, node, "selected")) return 1;
            return 0;
        }
        case CB_PS_DISABLED:
        case CB_PS_ENABLED: {
            static const char *forms[] = {"input", "button", "select", "textarea", "option",
                                          "optgroup", "fieldset", NULL};
            int is_form;
            int disabled;
            if (!tag_is_one_of(dom, node, forms)) return 0;
            is_form = 1;
            disabled = has_attr(dom, node, "disabled");
            if (!is_form) return 0;
            if (ps->kind == CB_PS_DISABLED) return disabled;
            return !disabled;
        }
        case CB_PS_REQUIRED:
        case CB_PS_OPTIONAL: {
            static const char *forms[] = {"input", "select", "textarea", NULL};
            int req;
            if (!tag_is_one_of(dom, node, forms)) return 0;
            req = has_attr(dom, node, "required");
            if (ps->kind == CB_PS_REQUIRED) return req;
            return !req;
        }
        case CB_PS_READ_WRITE:
            return tag_is_one_of(dom, node, (const char *[]){"input", "textarea", NULL}) &&
                   !has_attr(dom, node, "readonly");
        case CB_PS_READ_ONLY:
            return 1;
        case CB_PS_DEFINED:
            return 1;
        case CB_PS_LANG:
            return match_lang(dom, node, text + ps->arg_off, ps->arg_len);
        case CB_PS_DIR:
            return match_dir(dom, node, text + ps->arg_off, ps->arg_len);
        case CB_PS_VISITED:
        case CB_PS_HOVER:
        case CB_PS_ACTIVE:
        case CB_PS_FOCUS:
        case CB_PS_FOCUS_WITHIN:
        case CB_PS_FOCUS_VISIBLE:
        case CB_PS_PLACEHOLDER_SHOWN:
        case CB_PS_TARGET:
        case CB_PS_PSEUDO_ELEMENT:
        case CB_PS_NEVER:
        case CB_PS_UNKNOWN:
        default:
            return 0;
    }
}

static int match_compound(const CbDom *dom, const char *text, uint32_t node, const CbSelCompound *c,
                          uint32_t anchor) {
    const CbNode *n = node_at(dom, node);
    uint32_t i;
    if (!n || n->type != CB_NT_ELEMENT) return 0;
    if (c->has_tag) {
        size_t tl = 0;
        const char *tag = node_tag(dom, n, &tl);
        if (!cb_css__ieqn(tag, tl, text + c->tag_off, c->tag_len)) return 0;
    }
    for (i = 0; i < c->id_count; i++) {
        const CbCssSlice *s = &c->ids[i];
        size_t vl = 0;
        const char *v = attr_value(dom, node, "id", &vl);
        if (!v) return 0;
        if (!slice_eq(v, vl, text + s->start, s->len, 0)) return 0;
    }
    if (c->class_count > 0) {
        size_t cll = 0;
        const char *cl = attr_value(dom, node, "class", &cll);
        if (!cl) return 0;
        for (i = 0; i < c->class_count; i++) {
            const CbCssSlice *s = &c->classes[i];
            if (!class_list_has(cl, cll, text + s->start, s->len)) return 0;
        }
    }
    for (i = 0; i < c->attr_count; i++) {
        if (!match_attr(dom, text, node, &c->attrs[i])) return 0;
    }
    for (i = 0; i < c->pseudo_count; i++) {
        if (!match_pseudo(dom, text, node, &c->pseudos[i], anchor)) return 0;
    }
    return 1;
}

static int match_complex_at(const CbDom *dom, const char *text, uint32_t node, const CbSelComplex *cx,
                            uint32_t idx, uint32_t anchor) {
    if (!match_compound(dom, text, node, &cx->compounds[idx], anchor)) return 0;
    if (idx == 0) return 1;
    switch (cx->combs[idx]) {
        case '>': {
            uint32_t p = parent_element(dom, node);
            if (p == 0) return 0;
            return match_complex_at(dom, text, p, cx, idx - 1, anchor);
        }
        case '+': {
            uint32_t s = prev_element(dom, node);
            if (s == 0) return 0;
            return match_complex_at(dom, text, s, cx, idx - 1, anchor);
        }
        case '~': {
            uint32_t s = prev_element(dom, node);
            while (s != 0) {
                if (match_complex_at(dom, text, s, cx, idx - 1, anchor)) return 1;
                s = prev_element(dom, s);
            }
            return 0;
        }
        default: {
            uint32_t p = parent_element(dom, node);
            while (p != 0) {
                if (match_complex_at(dom, text, p, cx, idx - 1, anchor)) return 1;
                p = parent_element(dom, p);
            }
            return 0;
        }
    }
}

int cb_css__sel_match_ast(const CbDom *dom, uint32_t node, const CbSelAst *ast) {
    const char *text;
    size_t tlen = 0;
    if (!dom || !ast) return 0;
    text = cb_css__sel_text(ast->text_id, &tlen);
    (void)tlen;
    return match_complex_at(dom, text, node, &ast->cx, ast->cx.count - 1, 0);
}

/* ------------------------------------------------------------------ */
/* Public selector API                                                 */
/* ------------------------------------------------------------------ */

int cb_css_selector_parse(CbSelector *out, const char *text, size_t len) {
    uint32_t start = 0;
    uint32_t tlen = 0;
    CbSelAst *ast;
    uint32_t spec = 0;
    uint32_t flags = 0;
    uint32_t tid;
    if (!out) return -1;
    memset(out, 0, sizeof(*out));
    if (!text) {
        out->flags = CB_SEL_INVALID;
        return -1;
    }
    cb_css__trim_range(text, len, &start, &tlen);
    out->offset = start;
    out->length = tlen;
    if (tlen == 0 || cb_css__sel_has_top_comma(text + start, tlen)) {
        out->flags = CB_SEL_INVALID;
        return -1;
    }
    tid = cb_css__sel_intern_text(text + start, tlen);
    ast = cb_css__sel_compile_one(text + start, tlen, &spec, &flags);
    if (!ast) {
        out->flags = CB_SEL_INVALID;
        return -1;
    }
    out->specificity = spec;
    out->flags = (flags & CB_SEL__FLAGS_MASK) | (tid << CB_SEL__ID_SHIFT);
    ast_free(ast);
    return 0;
}

int cb_css__sel_match_cb(const CbDom *dom, uint32_t node, const CbSelector *sel) {
    CbSelAst *ast;
    uint32_t spec = 0;
    uint32_t flags = 0;
    uint32_t tid;
    const char *text;
    size_t tlen = 0;
    int result;
    if (!dom || !sel) return 0;
    if (sel->flags & CB_SEL_INVALID) return 0;
    if (sel->flags & CB_SEL_PSEUDO_ELEMENT) return 0;
    tid = sel->flags >> CB_SEL__ID_SHIFT;
    if (tid == 0) return 0;
    text = cb_css__sel_text(tid, &tlen);
    if (tlen == 0) return 0;
    ast = cb_css__sel_compile_one(text, tlen, &spec, &flags);
    if (!ast) return 0;
    if (flags & (CB_SEL_PSEUDO_ELEMENT | CB_SEL_INVALID)) {
        ast_free(ast);
        return 0;
    }
    /* compile_one interns the selector text, which can reallocate the text
     * store; re-fetch the stable pointer before matching. */
    text = cb_css__sel_text(tid, &tlen);
    result = match_complex_at(dom, text, node, &ast->cx, ast->cx.count - 1, 0);
    ast_free(ast);
    return result;
}

int cb_css_selector_matches(const CbDom *dom, uint32_t node, const CbSelector *selector,
                            uint32_t *out_specificity) {
    if (out_specificity && selector) *out_specificity = selector->specificity;
    return cb_css__sel_match_cb(dom, node, selector);
}

static int subtree_collect(const CbDom *dom, uint32_t root, const CbSelList *list,
                           CPLUS_NULLABLE CbNodeList *out, int first_only,
                           CPLUS_NULLABLE uint32_t *first_out) {
    uint32_t *stack = NULL;
    uint32_t sp = 0;
    uint32_t cap = 64;
    int found = 0;
    uint32_t total = 0;
    if (root == 0 || root >= dom->node_count) return 0;
    stack = (uint32_t *)malloc(cap * sizeof(uint32_t));
    if (!stack) return 0;
    stack[sp++] = root;
    while (sp > 0) {
        uint32_t id = stack[--sp];
        const CbNode *n = &dom->nodes[id];
        if (n->type == CB_NT_ELEMENT) {
            uint32_t k;
            int matched = 0;
            for (k = 0; k < list->count; k++) {
                if (list->items[k]->flags & CB_SEL_PSEUDO_ELEMENT) continue;
                if (cb_css__sel_match_ast(dom, id, list->items[k])) {
                    matched = 1;
                    break;
                }
            }
            if (matched) {
                found = 1;
                total++;
                if (first_only) {
                    if (first_out) *first_out = id;
                    free(stack);
                    return (int)total;
                }
                if (out) {
                    if (out->count == out->capacity) {
                        uint32_t ncap = out->capacity ? out->capacity * 2 : 8;
                        uint32_t *gi = (uint32_t *)realloc(out->items, (size_t)ncap * sizeof(uint32_t));
                        if (gi) {
                            out->items = gi;
                            out->capacity = ncap;
                        }
                    }
                    if (out->count < out->capacity) out->items[out->count++] = id;
                }
            }
        }
        {
            uint32_t ch = n->last_child;
            while (ch != 0) {
                if (sp == cap) {
                    uint32_t ncap = cap * 2;
                    uint32_t *gs = (uint32_t *)realloc(stack, ncap * sizeof(uint32_t));
                    if (!gs) {
                        free(stack);
                        return (int)total;
                    }
                    stack = gs;
                    cap = ncap;
                }
                stack[sp++] = ch;
                ch = dom->nodes[ch].prev;
            }
        }
    }
    free(stack);
    (void)found;
    return (int)total;
}

int cb_css_select_all(const CbDom *dom, uint32_t root, const char *selector_text, CbNodeList *out) {
    CbSelList list;
    int count;
    uint32_t root_id;
    size_t slen;
    if (!dom || !selector_text) return -1;
    slen = strlen(selector_text);
    if (cb_css__sel_compile_list(selector_text, slen, &list) != 0) return -1;
    root_id = root == CB_NODE_NONE ? dom->root : root;
    count = subtree_collect(dom, root_id, &list, out, 0, NULL);
    cb_css__sel_list_clear(&list);
    return count;
}

uint32_t cb_css_select_first(const CbDom *dom, uint32_t root, const char *selector_text) {
    CbSelList list;
    uint32_t root_id;
    uint32_t first = CB_NODE_NONE;
    size_t slen;
    if (!dom || !selector_text) return CB_NODE_NONE;
    slen = strlen(selector_text);
    if (cb_css__sel_compile_list(selector_text, slen, &list) != 0) return CB_NODE_NONE;
    root_id = root == CB_NODE_NONE ? dom->root : root;
    subtree_collect(dom, root_id, &list, NULL, 1, &first);
    cb_css__sel_list_clear(&list);
    return first;
}
