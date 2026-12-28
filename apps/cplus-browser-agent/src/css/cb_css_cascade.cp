/* cb_css_cascade.cp — style table, cascade, specificity/source order,
 * inheritance and computed values.
 *
 * Cascade order for each longhand property (low to high):
 *   normal UA < normal user < normal author < normal inline
 *   < important UA < important user < important author < important inline
 * (important declarations use the same origin order, placed above all
 * normal declarations; inline !important is the strongest tier)
 *   then specificity, then rule source order, then declaration order.
 * Shorthands are expanded before the winner is chosen. The built-in UA sheet
 * is always applied; callers pass user/author sheets parsed with the same
 * CbIntern as the document (cb_dom_intern(dom)).
 *
 * CbStyleTable is opaque in the public header and cb_style_table_init takes
 * a CbStyleTable* of an incomplete type, so callers cannot allocate one
 * themselves. Passing NULL to cb_style_table_init / cb_cascade_compute /
 * cb_style_table_drop operates on a process-wide table; cb_style_table_create
 * and cb_style_table_destroy are also exported for explicit ownership.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include "cb_css_internal.hp"

static CbStyleTable *g_default_table = NULL;

CbStyleTable *cb_css__resolve_table(const CbStyleTable *table) {
    return (CbStyleTable *)(table ? table : g_default_table);
}

static void table_clear_nodes(CbStyleTable *t) {
    uint32_t i;
    if (!t) return;
    if (t->nodes) {
        for (i = 0; i < t->node_count; i++) {
            free(t->nodes[i].entries);
        }
        free(t->nodes);
    }
    t->nodes = NULL;
    t->node_count = 0;
}

int cb_style_table_init(CbStyleTable *table, const CbDom *dom) {
    CbStyleTable *t = table;
    if (!t) {
        if (!g_default_table) {
            g_default_table = (CbStyleTable *)calloc(1, sizeof(CbStyleTable));
            if (!g_default_table) return -1;
        }
        t = g_default_table;
    }
    table_clear_nodes(t);
    memset(t, 0, sizeof(*t));
    if (dom) {
        t->dom = dom;
        t->intern = (CbIntern *)&dom->intern;
    }
    cb_css_media_env_default(&t->env);
    t->viewport_w = t->env.width;
    t->viewport_h = t->env.height;
    t->root_font_px = 16.0f;
    return 0;
}

void cb_style_table_drop(CbStyleTable *table) {
    CbStyleTable *t = table ? table : g_default_table;
    if (!t) return;
    table_clear_nodes(t);
    if (t == g_default_table) {
        free(g_default_table);
        g_default_table = NULL;
    } else {
        memset(t, 0, sizeof(*t));
    }
}

CbStyleTable *cb_style_table_create(const CbDom *dom) {
    CbStyleTable *t = (CbStyleTable *)calloc(1, sizeof(CbStyleTable));
    if (!t) return NULL;
    if (cb_style_table_init(t, dom) != 0) {
        free(t);
        return NULL;
    }
    return t;
}

void cb_style_table_destroy(CbStyleTable *table) {
    if (!table) return;
    table_clear_nodes(table);
    free(table);
}

/* ------------------------------------------------------------------ */
/* Compiled sheets                                                     */
/* ------------------------------------------------------------------ */

typedef struct CbSelCompiled {
    CbSelAst *ast;
    uint32_t spec;
    uint8_t skip;
} CbSelCompiled;

typedef struct CbSheetCompiled {
    const CbStylesheet *sheet;
    CbSelCompiled *sels;
    uint32_t sel_count;
    uint8_t *rule_active;
    uint32_t rule_count;
} CbSheetCompiled;

static void compiled_sheet_clear(CbSheetCompiled *cs) {
    uint32_t i;
    if (!cs) return;
    if (cs->sels) {
        for (i = 0; i < cs->sel_count; i++) cb_css__sel_free(cs->sels[i].ast);
        free(cs->sels);
    }
    free(cs->rule_active);
    memset(cs, 0, sizeof(*cs));
}

static int compiled_sheet_build(CbSheetCompiled *cs, const CbStylesheet *sheet,
                                const CbMediaEnv *env) {
    uint32_t i;
    CbIntern *intern;
    memset(cs, 0, sizeof(*cs));
    if (!sheet) return 0;
    cs->sheet = sheet;
    intern = sheet->intern;
    cs->sel_count = sheet->selector_count;
    if (cs->sel_count > 0) {
        cs->sels = (CbSelCompiled *)calloc(cs->sel_count, sizeof(CbSelCompiled));
        if (!cs->sels) return -1;
    }
    for (i = 0; i < cs->sel_count; i++) {
        const CbSelector *sel = &sheet->selectors[i];
        const char *text;
        CbSelAst *ast;
        uint32_t spec = sel->specificity;
        uint32_t flags = 0;
        uint8_t skip = 0;
        ast = NULL;
        if (sel->flags & CB_SEL_INVALID) {
            skip = 1;
        } else if (!sheet->arena.data) {
            skip = 1;
        } else {
            text = (const char *)sheet->arena.data + sel->offset;
            ast = cb_css__sel_compile_one(text, sel->length, &spec, &flags);
            if (!ast) {
                skip = 1;
            } else if (flags & (CB_SEL_PSEUDO_ELEMENT | CB_SEL_INVALID)) {
                skip = 1;
                cb_css__sel_clear(ast);
                free(ast);
                ast = NULL;
            }
        }
        cs->sels[i].ast = ast;
        cs->sels[i].spec = sel->specificity;
        cs->sels[i].skip = skip;
    }
    cs->rule_count = sheet->rule_count;
    if (cs->rule_count > 0) {
        cs->rule_active = (uint8_t *)calloc(cs->rule_count, 1);
        if (!cs->rule_active) {
            compiled_sheet_clear(cs);
            return -1;
        }
    }
    for (i = 0; i < cs->rule_count; i++) {
        const CbCssRule *rule = &sheet->rules[i];
        uint8_t active = 1;
        if (rule->origin == CB_ORIGIN_INLINE) active = 0;
        if (active && rule->media != 0) {
            const char *mq = intern ? cb_intern_str(intern, rule->media) : NULL;
            uint32_t ml = intern ? cb_intern_len(intern, rule->media) : 0;
            if (!mq || !cb_css_media_matches(mq, ml, env)) active = 0;
        }
        cs->rule_active[i] = active;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Cascade candidate gathering                                         */
/* ------------------------------------------------------------------ */

typedef struct CbWin {
    uint32_t prop;
    uint32_t raw;
    uint32_t tier;
    uint32_t spec;
    uint32_t order;
    uint32_t index;
} CbWin;

typedef struct CbCascadeCtx {
    CbStyleTable *table;
    const CbDom *dom;
    CbIntern *intern;
    const CbSheetCompiled *sheets;
    uint32_t sheet_count;
    float vw;
    float vh;
    CbWin *wins;
    uint32_t win_count;
    uint32_t win_cap;
    CbLonghandVec lhs;
} CbCascadeCtx;

static int win_key_gt(uint32_t tier, uint32_t spec, uint32_t order, uint32_t index, const CbWin *w) {
    if (tier != w->tier) return tier > w->tier;
    if (spec != w->spec) return spec > w->spec;
    if (order != w->order) return order > w->order;
    return index > w->index;
}

static int win_consider(CbCascadeCtx *ctx, uint32_t prop, uint32_t raw, uint32_t tier, uint32_t spec,
                        uint32_t order, uint32_t index) {
    uint32_t i;
    for (i = 0; i < ctx->win_count; i++) {
        if (ctx->wins[i].prop == prop) {
            if (win_key_gt(tier, spec, order, index, &ctx->wins[i])) {
                ctx->wins[i].raw = raw;
                ctx->wins[i].tier = tier;
                ctx->wins[i].spec = spec;
                ctx->wins[i].order = order;
                ctx->wins[i].index = index;
            }
            return 0;
        }
    }
    if (ctx->win_count == ctx->win_cap) {
        uint32_t cap = ctx->win_cap ? ctx->win_cap * 2 : 32;
        CbWin *g = (CbWin *)realloc(ctx->wins, (size_t)cap * sizeof(CbWin));
        if (!g) return -1;
        ctx->wins = g;
        ctx->win_cap = cap;
    }
    ctx->wins[ctx->win_count].prop = prop;
    ctx->wins[ctx->win_count].raw = raw;
    ctx->wins[ctx->win_count].tier = tier;
    ctx->wins[ctx->win_count].spec = spec;
    ctx->wins[ctx->win_count].order = order;
    ctx->wins[ctx->win_count].index = index;
    ctx->win_count++;
    return 0;
}

static CPLUS_NULLABLE const CbWin *win_find(const CbCascadeCtx *ctx, uint32_t prop) {
    uint32_t i;
    for (i = 0; i < ctx->win_count; i++) {
        if (ctx->wins[i].prop == prop) return &ctx->wins[i];
    }
    return NULL;
}

static CPLUS_NULLABLE const char *dom_attr_local(const CbDom *dom, uint32_t node, const char *name,
                                  size_t *out_len) {
    const CbNode *n;
    uint32_t i;
    if (out_len) *out_len = 0;
    if (!dom || node == 0 || node >= dom->node_count) return NULL;
    n = &dom->nodes[node];
    if (n->type != CB_NT_ELEMENT) return NULL;
    for (i = 0; i < n->attr_count; i++) {
        const CbAttr *a = &dom->attrs[n->attr_offset + i];
        const char *an = cb_intern_str(&dom->intern, a->name);
        uint32_t al = cb_intern_len(&dom->intern, a->name);
        if (an && cb_css__ieqn(an, al, name, strlen(name))) {
            const char *v = cb_intern_str(&dom->intern, a->value);
            if (out_len) *out_len = cb_intern_len(&dom->intern, a->value);
            return v ? v : "";
        }
    }
    return NULL;
}

static int gather_candidates(CbCascadeCtx *ctx, uint32_t node) {
    uint32_t s;
    uint32_t r;
    ctx->win_count = 0;
    for (s = 0; s < ctx->sheet_count; s++) {
        const CbSheetCompiled *cs = &ctx->sheets[s];
        const CbStylesheet *sheet = cs->sheet;
        if (!sheet) continue;
        for (r = 0; r < cs->rule_count; r++) {
            const CbCssRule *rule;
            uint32_t k;
            uint32_t best_spec = 0;
            int matched = 0;
            uint32_t d;
            if (!cs->rule_active[r]) continue;
            rule = &sheet->rules[r];
            for (k = 0; k < rule->selector_count; k++) {
                uint32_t si = rule->selector_offset + k;
                const CbSelCompiled *sc;
                if (si >= cs->sel_count) continue;
                sc = &cs->sels[si];
                if (sc->skip || !sc->ast) continue;
                if (cb_css__sel_match_ast(ctx->dom, node, sc->ast)) {
                    matched = 1;
                    if (sc->spec > best_spec) best_spec = sc->spec;
                }
            }
            if (!matched) continue;
            for (d = 0; d < rule->decl_count; d++) {
                const CbCssDecl *decl = &sheet->decls[rule->decl_offset + d];
                const char *val;
                size_t vlen;
                uint32_t tier;
                uint32_t i;
                if (decl->flags & CB_DECL_INVALID) continue;
                tier = (decl->flags & CB_DECL_IMPORTANT) ? (7u + rule->origin) : rule->origin;
                val = cb_intern_str(sheet->intern, decl->value);
                vlen = cb_intern_len(sheet->intern, decl->value);
                if (!val) continue;
                ctx->lhs.count = 0;
                if (cb_css__expand_decl(ctx->intern, decl->prop, val, vlen, &ctx->lhs) != 0)
                    continue;
                for (i = 0; i < ctx->lhs.count; i++) {
                    win_consider(ctx, ctx->lhs.items[i].prop, ctx->lhs.items[i].value, tier, best_spec,
                                 rule->order, d);
                }
            }
        }
    }
    {
        size_t sl_len = 0;
        const char *st = dom_attr_local(ctx->dom, node, "style", &sl_len);
        if (st && sl_len > 0) {
            CbDeclList decls;
            uint32_t d;
            decls.items = NULL;
            decls.count = 0;
            if (cb_css__parse_inline_decls(st, sl_len, ctx->intern, &decls) == 0) {
                for (d = 0; d < decls.count; d++) {
                    const char *val = cb_intern_str(ctx->intern, decls.items[d].value);
                    size_t vlen = cb_intern_len(ctx->intern, decls.items[d].value);
                    uint32_t tier = (decls.items[d].flags & CB_DECL_IMPORTANT) ? 10u : 3u;
                    uint32_t i;
                    if (!val) continue;
                    ctx->lhs.count = 0;
                    if (cb_css__expand_decl(ctx->intern, decls.items[d].prop, val, vlen, &ctx->lhs) != 0)
                        continue;
                    for (i = 0; i < ctx->lhs.count; i++) {
                        win_consider(ctx, ctx->lhs.items[i].prop, ctx->lhs.items[i].value, tier, 0xFFFFFu,
                                     0xFFFFFFFu, d);
                    }
                }
                cb_css__free_decls(decls.items);
            }
        }
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Computed value helpers                                              */
/* ------------------------------------------------------------------ */

static void value_empty(CbCssValue *v) { memset(v, 0, sizeof(*v)); }

static void value_copy(CbCssValue *dst, const CbCssValue *src, uint32_t prop) {
    if (!src) {
        value_empty(dst);
        dst->prop = prop;
        return;
    }
    *dst = *src;
    dst->prop = prop;
}

static int raw_eq(const char *s, size_t len, const char *lit) {
    return cb_css__ieq(s, len, lit);
}

static int is_wide_keyword(const char *s, size_t len, const char *kw) {
    return cb_css__ieq(s, len, kw);
}

static void set_color_value(CbCssValue *v, uint32_t prop, CbColor color, uint32_t raw,
                            uint32_t keyword) {
    value_empty(v);
    v->prop = prop;
    v->raw = raw;
    v->color = color;
    v->flags = CB_VAL__HAS_COLOR;
    if (keyword != 0) {
        v->keyword = keyword;
        v->flags |= CB_VAL__HAS_KEYWORD;
    }
}

static uint32_t keyword_of_raw(CbIntern *intern, const char *s, size_t len) {
    size_t i;
    if (len == 0) return 0;
    for (i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '-' || c == '_' || c >= 0x80))
            return 0;
    }
    return cb_css__intern_lower_slice(intern, s, len);
}

static uint32_t prop_id_of(CbCascadeCtx *ctx, const char *name) {
    return cb_intern_get(ctx->intern, name);
}

static const CbCssValue *parent_prop(CbCascadeCtx *ctx, uint32_t parent, uint32_t prop) {
    if (parent == 0 || parent >= ctx->table->node_count) return NULL;
    return cb_css__node_value(ctx->table, parent, prop);
}

static int is_root_el(const CbDom *dom, uint32_t node) {
    uint32_t p;
    if (node == 0 || node >= dom->node_count) return 0;
    if (dom->nodes[node].type != CB_NT_ELEMENT) return 0;
    p = dom->nodes[node].parent;
    while (p != 0 && p < dom->node_count) {
        if (dom->nodes[p].type == CB_NT_ELEMENT) return 0;
        p = dom->nodes[p].parent;
    }
    return 1;
}

static void compute_font_size(CbCascadeCtx *ctx, uint32_t node, uint32_t parent, float parent_fs) {
    uint32_t prop = prop_id_of(ctx, "font-size");
    const CbWin *w = win_find(ctx, prop);
    const CbCssValue *pv = parent_prop(ctx, parent, prop);
    CbCssValue out;
    float px = 16.0f;
    int have = 0;

    if (!w) {
        if (pv) {
            value_copy(&out, pv, prop);
            cb_css__node_set(ctx->table, node, prop, &out);
            return;
        }
        value_empty(&out);
        out.prop = prop;
        out.px = 16.0f;
        out.number = 16.0f;
        out.flags = CB_VAL__HAS_LEN | CB_VAL__HAS_NUM;
        cb_css__node_set(ctx->table, node, prop, &out);
        return;
    }
    {
        const char *s = cb_intern_str(ctx->intern, w->raw);
        size_t l = cb_intern_len(ctx->intern, w->raw);
        if (!s) s = "";
        if (is_wide_keyword(s, l, "initial")) {
            px = 16.0f;
            have = 1;
        } else if (is_wide_keyword(s, l, "inherit") || is_wide_keyword(s, l, "unset") ||
                   is_wide_keyword(s, l, "revert")) {
            if (pv) {
                value_copy(&out, pv, prop);
                cb_css__node_set(ctx->table, node, prop, &out);
                return;
            }
            px = 16.0f;
            have = 1;
        } else if (is_wide_keyword(s, l, "xx-small")) { px = 9.0f; have = 1; }
        else if (is_wide_keyword(s, l, "x-small")) { px = 10.0f; have = 1; }
        else if (is_wide_keyword(s, l, "small")) { px = 13.0f; have = 1; }
        else if (is_wide_keyword(s, l, "medium")) { px = 16.0f; have = 1; }
        else if (is_wide_keyword(s, l, "large")) { px = 18.0f; have = 1; }
        else if (is_wide_keyword(s, l, "x-large")) { px = 24.0f; have = 1; }
        else if (is_wide_keyword(s, l, "xx-large")) { px = 32.0f; have = 1; }
        else if (is_wide_keyword(s, l, "xxx-large")) { px = 48.0f; have = 1; }
        else if (is_wide_keyword(s, l, "smaller")) { px = parent_fs / 1.2f; have = 1; }
        else if (is_wide_keyword(s, l, "larger")) { px = parent_fs * 1.2f; have = 1; }
        else {
            float len_px = 0.0f;
            float pct = 0.0f;
            float num = 0.0f;
            if (cb_css__parse_len(s, l, parent_fs, ctx->table->root_font_px, ctx->vw, ctx->vh, &len_px,
                                  &pct, &num)) {
                if (pct != 0.0f) {
                    px = parent_fs * pct / 100.0f + len_px;
                } else {
                    px = len_px;
                }
                have = 1;
            } else if (pct != 0.0f) {
                px = parent_fs * pct / 100.0f;
                have = 1;
            }
        }
        if (!have) {
            if (pv) {
                value_copy(&out, pv, prop);
                cb_css__node_set(ctx->table, node, prop, &out);
                return;
            }
            px = 16.0f;
        }
    }
    value_empty(&out);
    out.prop = prop;
    out.raw = w->raw;
    out.px = px;
    out.number = px;
    out.flags = CB_VAL__HAS_LEN | CB_VAL__HAS_NUM;
    {
        uint32_t k = keyword_of_raw(ctx->intern, cb_intern_str(ctx->intern, w->raw),
                                    cb_intern_len(ctx->intern, w->raw));
        if (k) {
            out.keyword = k;
            out.flags |= CB_VAL__HAS_KEYWORD;
        }
    }
    cb_css__node_set(ctx->table, node, prop, &out);
}

static float value_number_of(const CbCssValue *v, float fallback) {
    if (v && (v->flags & CB_VAL__HAS_NUM)) return v->number;
    return fallback;
}

static void compute_font_weight(CbCascadeCtx *ctx, uint32_t node, uint32_t parent) {
    uint32_t prop = prop_id_of(ctx, "font-weight");
    const CbWin *w = win_find(ctx, prop);
    const CbCssValue *pv = parent_prop(ctx, parent, prop);
    CbCssValue out;
    float parent_w = value_number_of(pv, 400.0f);
    float weight = parent_w;
    uint32_t keyword = 0;

    if (!w) {
        if (pv) {
            value_copy(&out, pv, prop);
            cb_css__node_set(ctx->table, node, prop, &out);
            return;
        }
        weight = 400.0f;
    } else {
        const char *s = cb_intern_str(ctx->intern, w->raw);
        size_t l = cb_intern_len(ctx->intern, w->raw);
        if (!s) s = "";
        if (is_wide_keyword(s, l, "initial")) {
            weight = 400.0f;
        } else if (is_wide_keyword(s, l, "inherit") || is_wide_keyword(s, l, "unset") ||
                   is_wide_keyword(s, l, "revert")) {
            if (pv) {
                value_copy(&out, pv, prop);
                cb_css__node_set(ctx->table, node, prop, &out);
                return;
            }
            weight = 400.0f;
        } else if (is_wide_keyword(s, l, "normal")) {
            weight = 400.0f;
            keyword = cb_css__intern_lower_slice(ctx->intern, s, l);
        } else if (is_wide_keyword(s, l, "bold")) {
            weight = 700.0f;
            keyword = cb_css__intern_lower_slice(ctx->intern, s, l);
        } else if (is_wide_keyword(s, l, "bolder")) {
            weight = parent_w < 350.0f ? 400.0f : (parent_w < 550.0f ? 700.0f : 900.0f);
            keyword = cb_css__intern_lower_slice(ctx->intern, s, l);
        } else if (is_wide_keyword(s, l, "lighter")) {
            weight = parent_w > 750.0f ? 700.0f : (parent_w > 550.0f ? 400.0f : 100.0f);
            keyword = cb_css__intern_lower_slice(ctx->intern, s, l);
        } else {
            size_t used = 0;
            float n = 0.0f;
            if (cb_css__scan_number(s, l, &n, &used) && used == l) {
                weight = n < 1.0f ? 1.0f : (n > 1000.0f ? 1000.0f : n);
            }
        }
    }
    value_empty(&out);
    out.prop = prop;
    out.raw = w ? w->raw : 0;
    out.number = weight;
    out.flags = CB_VAL__HAS_NUM;
    if (keyword) {
        out.keyword = keyword;
        out.flags |= CB_VAL__HAS_KEYWORD;
    }
    cb_css__node_set(ctx->table, node, prop, &out);
}

static void compute_color(CbCascadeCtx *ctx, uint32_t node, uint32_t parent) {
    uint32_t prop = prop_id_of(ctx, "color");
    const CbWin *w = win_find(ctx, prop);
    const CbCssValue *pv = parent_prop(ctx, parent, prop);
    CbCssValue out;
    CbColor color = cb_color_rgba8(0, 0, 0, 255);
    uint32_t keyword = 0;
    uint32_t raw = 0;

    if (pv && (pv->flags & CB_VAL__HAS_COLOR)) color = pv->color;
    if (!w) {
        if (pv) {
            value_copy(&out, pv, prop);
            cb_css__node_set(ctx->table, node, prop, &out);
            return;
        }
        set_color_value(&out, prop, color, 0, 0);
        cb_css__node_set(ctx->table, node, prop, &out);
        return;
    }
    raw = w->raw;
    {
        const char *s = cb_intern_str(ctx->intern, w->raw);
        size_t l = cb_intern_len(ctx->intern, w->raw);
        CbColor parsed;
        if (!s) s = "";
        if (is_wide_keyword(s, l, "inherit") || is_wide_keyword(s, l, "unset") ||
            is_wide_keyword(s, l, "revert") || is_wide_keyword(s, l, "currentcolor")) {
            if (pv) {
                value_copy(&out, pv, prop);
                out.raw = raw;
                cb_css__node_set(ctx->table, node, prop, &out);
                return;
            }
        } else if (is_wide_keyword(s, l, "initial")) {
            color = cb_color_rgba8(0, 0, 0, 255);
        } else if (cb_css__parse_color(s, l, &parsed)) {
            color = parsed;
            keyword = keyword_of_raw(ctx->intern, s, l);
        }
    }
    set_color_value(&out, prop, color, raw, keyword);
    cb_css__node_set(ctx->table, node, prop, &out);
}

static void compute_line_height(CbCascadeCtx *ctx, uint32_t node, uint32_t parent, float font_px) {
    uint32_t prop = prop_id_of(ctx, "line-height");
    const CbWin *w = win_find(ctx, prop);
    const CbCssValue *pv = parent_prop(ctx, parent, prop);
    CbCssValue out;

    if (!w) {
        if (pv) {
            value_copy(&out, pv, prop);
            if (out.flags & CB_VAL__UNITLESS) {
                out.px = out.number * font_px;
                out.flags |= CB_VAL__HAS_LEN;
            }
            cb_css__node_set(ctx->table, node, prop, &out);
            return;
        }
        value_empty(&out);
        out.prop = prop;
        out.number = 1.2f;
        out.px = 1.2f * font_px;
        out.flags = CB_VAL__HAS_LEN | CB_VAL__HAS_NUM;
        out.keyword = cb_intern_get(ctx->intern, "normal");
        out.flags |= CB_VAL__HAS_KEYWORD;
        cb_css__node_set(ctx->table, node, prop, &out);
        return;
    }
    {
        const char *s = cb_intern_str(ctx->intern, w->raw);
        size_t l = cb_intern_len(ctx->intern, w->raw);
        if (!s) s = "";
        if (is_wide_keyword(s, l, "inherit") || is_wide_keyword(s, l, "unset") ||
            is_wide_keyword(s, l, "revert")) {
            if (pv) {
                value_copy(&out, pv, prop);
                out.raw = w->raw;
                if (out.flags & CB_VAL__UNITLESS) {
                    out.px = out.number * font_px;
                    out.flags |= CB_VAL__HAS_LEN;
                }
                cb_css__node_set(ctx->table, node, prop, &out);
                return;
            }
        } else if (is_wide_keyword(s, l, "initial") || is_wide_keyword(s, l, "normal")) {
            value_empty(&out);
            out.prop = prop;
            out.raw = w->raw;
            out.number = 1.2f;
            out.px = 1.2f * font_px;
            out.flags = CB_VAL__HAS_LEN | CB_VAL__HAS_NUM | CB_VAL__HAS_KEYWORD;
            out.keyword = cb_intern_get(ctx->intern, "normal");
            cb_css__node_set(ctx->table, node, prop, &out);
            return;
        } else {
            float px = 0.0f;
            float pct = 0.0f;
            float num = 0.0f;
            if (cb_css__parse_len(s, l, font_px, ctx->table->root_font_px, ctx->vw, ctx->vh, &px, &pct,
                                  &num)) {
                value_empty(&out);
                out.prop = prop;
                out.raw = w->raw;
                if (pct != 0.0f) {
                    px = font_px * pct / 100.0f + px;
                }
                out.px = px;
                out.number = px;
                out.flags = CB_VAL__HAS_LEN | CB_VAL__HAS_NUM;
                cb_css__node_set(ctx->table, node, prop, &out);
                return;
            }
            {
                size_t used = 0;
                float numeric = 0.0f;
                if (cb_css__scan_number(s, l, &numeric, &used) && used == l) {
                    if (numeric < 0.0f) numeric = 0.0f;
                    value_empty(&out);
                    out.prop = prop;
                    out.raw = w->raw;
                    out.number = numeric;
                    out.px = numeric * font_px;
                    out.flags = CB_VAL__HAS_NUM | CB_VAL__HAS_LEN | CB_VAL__UNITLESS;
                    cb_css__node_set(ctx->table, node, prop, &out);
                    return;
                }
            }
        }
    }
    if (pv) {
        value_copy(&out, pv, prop);
        cb_css__node_set(ctx->table, node, prop, &out);
    } else {
        value_empty(&out);
        out.prop = prop;
        out.raw = w->raw;
        out.number = 1.2f;
        out.px = 1.2f * font_px;
        out.flags = CB_VAL__HAS_LEN | CB_VAL__HAS_NUM;
        cb_css__node_set(ctx->table, node, prop, &out);
    }
}

static void make_initial(CbCascadeCtx *ctx, uint32_t prop, const CbPropDef *def, float font_px,
                         CbColor current_color, CbCssValue *out) {
    value_empty(out);
    out->prop = prop;
    if (def && def->initial) {
        size_t ilen = strlen(def->initial);
        if (cb_css__ieq(def->initial, ilen, "currentcolor")) {
            out->color = current_color;
            out->flags = CB_VAL__HAS_COLOR;
            out->raw = 0;
            return;
        }
        cb_css__parse_value(ctx->intern, def->initial, ilen, font_px, ctx->table->root_font_px,
                            ctx->vw, ctx->vh, out);
        out->prop = prop;
        out->raw = 0;
    }
}

static void compute_generic(CbCascadeCtx *ctx, uint32_t node, uint32_t parent, uint32_t prop,
                            const CbPropDef *def, float font_px, CbColor current_color) {
    const CbWin *w = win_find(ctx, prop);
    const CbCssValue *pv = parent_prop(ctx, parent, prop);
    CbCssValue out;
    int inherited = def ? def->inherited : 0;

    if (!w) {
        if (inherited && pv) {
            value_copy(&out, pv, prop);
            cb_css__node_set(ctx->table, node, prop, &out);
            return;
        }
        make_initial(ctx, prop, def, font_px, current_color, &out);
        cb_css__node_set(ctx->table, node, prop, &out);
        return;
    }
    {
        const char *s = cb_intern_str(ctx->intern, w->raw);
        size_t l = cb_intern_len(ctx->intern, w->raw);
        if (!s) s = "";
        if (is_wide_keyword(s, l, "inherit")) {
            if (pv) {
                value_copy(&out, pv, prop);
                out.raw = w->raw;
                cb_css__node_set(ctx->table, node, prop, &out);
                return;
            }
            make_initial(ctx, prop, def, font_px, current_color, &out);
            cb_css__node_set(ctx->table, node, prop, &out);
            return;
        }
        if (is_wide_keyword(s, l, "initial")) {
            make_initial(ctx, prop, def, font_px, current_color, &out);
            out.raw = w->raw;
            cb_css__node_set(ctx->table, node, prop, &out);
            return;
        }
        if (is_wide_keyword(s, l, "unset") || is_wide_keyword(s, l, "revert")) {
            if (inherited && pv) {
                value_copy(&out, pv, prop);
                out.raw = w->raw;
            } else {
                make_initial(ctx, prop, def, font_px, current_color, &out);
                out.raw = w->raw;
            }
            cb_css__node_set(ctx->table, node, prop, &out);
            return;
        }
        if (is_wide_keyword(s, l, "currentcolor")) {
            set_color_value(&out, prop, current_color, w->raw, 0);
            cb_css__node_set(ctx->table, node, prop, &out);
            return;
        }
        cb_css__parse_value(ctx->intern, s, l, font_px, ctx->table->root_font_px, ctx->vw, ctx->vh,
                            &out);
        out.prop = prop;
        out.raw = w->raw;
        cb_css__node_set(ctx->table, node, prop, &out);
    }
}

static int compute_node(CbCascadeCtx *ctx, uint32_t node, uint32_t parent) {
    const CbPropDef *defs;
    int def_count = 0;
    int i;
    float parent_fs = 16.0f;
    float elem_font = 16.0f;
    CbColor color = cb_color_rgba8(0, 0, 0, 255);
    uint32_t color_prop;
    uint32_t fs_prop;
    const CbCssValue *pv;

    if (parent != 0 && parent < ctx->table->node_count) {
        pv = cb_css__node_value(ctx->table, parent, prop_id_of(ctx, "font-size"));
        if (pv && (pv->flags & CB_VAL__HAS_LEN)) parent_fs = pv->px;
    }
    gather_candidates(ctx, node);

    compute_font_size(ctx, node, parent, parent_fs);
    fs_prop = prop_id_of(ctx, "font-size");
    pv = cb_css__node_value(ctx->table, node, fs_prop);
    if (pv && (pv->flags & CB_VAL__HAS_LEN)) elem_font = pv->px;

    compute_font_weight(ctx, node, parent);
    compute_color(ctx, node, parent);
    color_prop = prop_id_of(ctx, "color");
    pv = cb_css__node_value(ctx->table, node, color_prop);
    if (pv && (pv->flags & CB_VAL__HAS_COLOR)) color = pv->color;

    compute_line_height(ctx, node, parent, elem_font);

    defs = cb_css__prop_defs(&def_count);
    for (i = 0; i < def_count; i++) {
        const char *name = defs[i].name;
        if (strcmp(name, "font-size") == 0 || strcmp(name, "font-weight") == 0 ||
            strcmp(name, "color") == 0 || strcmp(name, "line-height") == 0)
            continue;
        compute_generic(ctx, node, parent, cb_intern_get(ctx->intern, name), &defs[i], elem_font,
                        color);
    }
    /* Declared properties outside the known table (custom properties, future
     * or vendor properties): keep their parsed/raw values accessible. */
    for (i = 0; i < (int)ctx->win_count; i++) {
        uint32_t prop = ctx->wins[i].prop;
        const char *name = cb_intern_str(ctx->intern, prop);
        const char *s;
        size_t l;
        CbCssValue out;
        if (!name) continue;
        if (cb_css__find_prop_def(name)) continue;
        s = cb_intern_str(ctx->intern, ctx->wins[i].raw);
        l = cb_intern_len(ctx->intern, ctx->wins[i].raw);
        if (!s) continue;
        if (is_wide_keyword(s, l, "inherit") || is_wide_keyword(s, l, "unset")) {
            const CbCssValue *pp = parent_prop(ctx, parent, prop);
            if (pp) {
                value_copy(&out, pp, prop);
                out.raw = ctx->wins[i].raw;
                cb_css__node_set(ctx->table, node, prop, &out);
                continue;
            }
        }
        if (is_wide_keyword(s, l, "initial")) {
            value_empty(&out);
            out.prop = prop;
            out.raw = ctx->wins[i].raw;
            cb_css__node_set(ctx->table, node, prop, &out);
            continue;
        }
        cb_css__parse_value(ctx->intern, s, l, elem_font, ctx->table->root_font_px, ctx->vw,
                            ctx->vh, &out);
        out.prop = prop;
        out.raw = ctx->wins[i].raw;
        cb_css__node_set(ctx->table, node, prop, &out);
    }
    if (is_root_el(ctx->dom, node)) ctx->table->root_font_px = elem_font;
    return 0;
}

/* ------------------------------------------------------------------ */
/* Public compute entry point                                          */
/* ------------------------------------------------------------------ */

int cb_cascade_compute(CbStyleTable *table, const CbDom *dom, const CbStylesheet *const *sheets,
                       uint32_t sheet_count, const CbMediaEnv *env) {
    CbStyleTable *t = cb_css__resolve_table(table);
    CbStylesheet ua;
    CbSheetCompiled *compiled;
    uint32_t total_sheets;
    uint32_t i;
    uint8_t *state = NULL;
    uint32_t *stack = NULL;
    uint32_t stack_cap = 64;
    CbCascadeCtx ctx;
    CbMediaEnv default_env;
    int failed = 0;

    if (!t) return -1;
    if (!dom) return -1;
    if (t->dom != dom || t->node_count != dom->node_count || !t->nodes) {
        table_clear_nodes(t);
        t->dom = dom;
        t->intern = (CbIntern *)&dom->intern;
        t->node_count = dom->node_count;
        if (t->node_count > 0) {
            t->nodes = (CbCssNodeStyle *)calloc(t->node_count, sizeof(CbCssNodeStyle));
            if (!t->nodes) {
                t->node_count = 0;
                return -1;
            }
        }
    } else {
        /* Recompute: clear previous per-node values. */
        for (i = 0; i < t->node_count; i++) {
            t->nodes[i].count = 0;
        }
    }
    if (env) {
        t->env = *env;
    } else {
        cb_css_media_env_default(&default_env);
        t->env = default_env;
    }
    if (t->env.width <= 0.0f) t->env.width = 1280.0f;
    if (t->env.height <= 0.0f) t->env.height = 720.0f;
    t->viewport_w = t->env.width;
    t->viewport_h = t->env.height;
    t->root_font_px = 16.0f;

    if (cb_css_stylesheet_init(&ua, t->intern, CB_ORIGIN_UA) != 0) return -1;
    if (cb_css_parse(&ua, cb_css_ua_stylesheet(), strlen(cb_css_ua_stylesheet())) != 0) {
        cb_css_stylesheet_drop(&ua);
        return -1;
    }

    total_sheets = sheet_count + 1;
    compiled = (CbSheetCompiled *)calloc(total_sheets, sizeof(CbSheetCompiled));
    if (!compiled) {
        cb_css_stylesheet_drop(&ua);
        return -1;
    }
    if (compiled_sheet_build(&compiled[0], &ua, &t->env) != 0) {
        failed = 1;
    }
    for (i = 0; i < sheet_count && !failed; i++) {
        if (!sheets[i]) continue;
        if (compiled_sheet_build(&compiled[i + 1], sheets[i], &t->env) != 0) failed = 1;
    }
    if (failed) {
        for (i = 0; i < total_sheets; i++) compiled_sheet_clear(&compiled[i]);
        free(compiled);
        cb_css_stylesheet_drop(&ua);
        return -1;
    }

    memset(&ctx, 0, sizeof(ctx));
    ctx.table = t;
    ctx.dom = dom;
    ctx.intern = t->intern;
    ctx.sheets = compiled;
    ctx.sheet_count = total_sheets;
    ctx.vw = t->viewport_w;
    ctx.vh = t->viewport_h;

    state = (uint8_t *)calloc(t->node_count ? t->node_count : 1, 1);
    stack = (uint32_t *)malloc(stack_cap * sizeof(uint32_t));
    if (!state || !stack) {
        free(state);
        free(stack);
        for (i = 0; i < total_sheets; i++) compiled_sheet_clear(&compiled[i]);
        free(compiled);
        cb_css_stylesheet_drop(&ua);
        return -1;
    }

    for (i = 1; i < t->node_count && !failed; i++) {
        uint32_t sp = 0;
        uint32_t cur;
        if (state[i] == 2) continue;
        cur = i;
        while (cur != 0 && cur < t->node_count && state[cur] != 2) {
            if (sp == stack_cap) {
                uint32_t ncap = stack_cap * 2;
                uint32_t *gs = (uint32_t *)realloc(stack, ncap * sizeof(uint32_t));
                if (!gs) {
                    failed = 1;
                    break;
                }
                stack = gs;
                stack_cap = ncap;
            }
            stack[sp++] = cur;
            cur = dom->nodes[cur].parent;
            if (cur >= t->node_count) cur = 0;
        }
        while (sp > 0 && !failed) {
            uint32_t x = stack[--sp];
            uint32_t parent;
            if (state[x] == 2) continue;
            parent = dom->nodes[x].parent;
            if (parent >= t->node_count) parent = 0;
            if (compute_node(&ctx, x, parent) != 0) failed = 1;
            state[x] = 2;
        }
    }

    free(state);
    free(stack);
    free(ctx.wins);
    free(ctx.lhs.items);
    for (i = 0; i < total_sheets; i++) compiled_sheet_clear(&compiled[i]);
    free(compiled);
    cb_css_stylesheet_drop(&ua);
    return failed ? -1 : 0;
}
