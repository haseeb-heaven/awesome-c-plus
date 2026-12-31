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

int cb_style_table_init(CbStyleTable *table, const CbDom *dom) {
    CbStyleTable *t = table;
    if (!t) {
        if (!g_default_table) {
            g_default_table = (CbStyleTable *)calloc(1, sizeof(CbStyleTable));
            if (!g_default_table) return -1;
        }
        t = g_default_table;
    }
    return t->init(dom);
}

void cb_style_table_drop(CbStyleTable *table) {
    CbStyleTable *t = table ? table : g_default_table;
    if (!t) return;
    t->clear_nodes();
    if (t == g_default_table) {
        free(g_default_table);
        g_default_table = NULL;
    } else {
        memset(t, 0, sizeof(CbStyleTable));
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
    table->clear_nodes();
    free(table);
}

/* ------------------------------------------------------------------ */
/* Cascade helpers                                                     */
/* ------------------------------------------------------------------ */

CPLUS_NULLABLE const char *cb_css__dom_attr_local(const CbDom *dom, uint32_t node,
                                                  const char *name, size_t *out_len) {
    const CbNode *n;
    uint32_t i;
    if (out_len) *out_len = 0;
    if (!dom || node == 0 || node >= dom->node_count) return NULL;
    n = &dom->nodes[node];
    if (n->type != CB_NT_ELEMENT) return NULL;
    for (i = 0; i < n->attr_count; i++) {
        const CbAttr *a = &dom->attrs[n->attr_offset + i];
        const char *an = dom->intern_str(a->name);
        uint32_t al = dom->intern_len(a->name);
        if (an && cb_css__ieqn(an, al, name, strlen(name))) {
            const char *v = dom->intern_str(a->value);
            if (out_len) *out_len = dom->intern_len(a->value);
            return v ? v : "";
        }
    }
    return NULL;
}

int cb_css__is_wide_keyword(const char *s, size_t len, const char *kw) {
    return cb_css__ieq(s, len, kw);
}

uint32_t cb_css__keyword_of_raw(CbIntern *intern, const char *s, size_t len) {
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

int cb_css__is_root_el(const CbDom *dom, uint32_t node) {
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

void cb_css__make_initial(CbCascadeCtx *ctx, uint32_t prop, const CbPropDef *def, float font_px,
                          CbColor current_color, CbCssValue *out) {
    out->clear();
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
        t->clear_nodes();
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
    if (compiled[0].build(&ua, &t->env) != 0) {
        failed = 1;
    }
    for (i = 0; i < sheet_count && !failed; i++) {
        if (!sheets[i]) continue;
        if (compiled[i + 1].build(sheets[i], &t->env) != 0) failed = 1;
    }
    if (failed) {
        for (i = 0; i < total_sheets; i++) {
            CbSheetCompiled *cs = &compiled[i];
            cs->clear();
        }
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
        for (i = 0; i < total_sheets; i++) {
            CbSheetCompiled *cs = &compiled[i];
            cs->clear();
        }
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
            if (ctx.compute_node(x, parent) != 0) failed = 1;
            state[x] = 2;
        }
    }

    free(state);
    free(stack);
    cb_free_mem(ctx.wins);
    {
        CbLonghandVec *lhs = &ctx.lhs;
        lhs->drop();
    }
    for (i = 0; i < total_sheets; i++) {
        CbSheetCompiled *cs = &compiled[i];
        cs->clear();
    }
    free(compiled);
    cb_css_stylesheet_drop(&ua);
    return failed ? -1 : 0;
}
