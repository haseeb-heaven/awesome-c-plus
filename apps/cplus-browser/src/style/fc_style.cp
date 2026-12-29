/* fc_style.cp — cascade, inheritance and computed style table (fc_style.hp).
 *
 * Walks the DOM in document order, matches the UA / --css / author sheets
 * and inline style attributes against each element, resolves the cascade
 * (origin, specificity, source order, !important), inherits the inherited
 * properties from the parent and writes one fc_computed per node slot.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "fc_style_internal.hp"

typedef struct fc_style_ctx {
    fc_intern *intern;
    const fc_document *doc;
    const fc_stylesheet *ua;
    const fc_stylesheet *extra;
    const fc_stylesheet *author;
    uint32_t vw;
    uint32_t vh;
    uint32_t order;
    fc_computed *slots;
    uint32_t node_cap;
    int standards;
    fc_style_sheet_index ua_idx;
    fc_style_sheet_index extra_idx;
    fc_style_sheet_index author_idx;
} fc_style_ctx;

typedef struct fc_style_winners {
    uint32_t *prop_ids;
    uint32_t *value_ids;
    uint32_t len;
    uint32_t cap;
    uint32_t *index; /* prop_id -> slot+1, chained via next */
} fc_style_winners;

static fc_intern *fc_style_intern_alias(fc_intern *p) {
    uintptr_t addr = (uintptr_t)p;
    return (fc_intern *)addr;
}

static fc_computed *fc_style_slot(fc_style_set *set, uint32_t id) {
    if (set == (fc_style_set *)0 || id >= set->node_count)
        return (fc_computed *)0;
    return (fc_computed *)fc_arena_ptr(&set->computed, id * (uint32_t)sizeof(fc_computed));
}

static fc_computed *fc_style_slot_ctx(fc_style_ctx *ctx, uint32_t id) {
    if (ctx == (fc_style_ctx *)0 || ctx->slots == (fc_computed *)0 || id >= ctx->node_cap)
        return (fc_computed *)0;
    return &ctx->slots[id];
}

static void fc_style_winners_free(fc_style_winners *w) {
    if (w->prop_ids != (uint32_t *)0)
        free(w->prop_ids);
    if (w->value_ids != (uint32_t *)0)
        free(w->value_ids);
    if (w->index != (uint32_t *)0)
        free(w->index);
    w->prop_ids = (uint32_t *)0;
    w->value_ids = (uint32_t *)0;
    w->index = (uint32_t *)0;
    w->len = 0;
    w->cap = 0;
}

static int fc_style_winner_set(fc_style_winners *w, uint32_t prop_id, uint32_t value_id,
                               uint32_t hint) {
    uint32_t i;
    (void)hint;
    if (w == (fc_style_winners *)0)
        return -1;
    for (i = 0; i < w->len; i++) {
        if (w->prop_ids[i] == prop_id) {
            w->value_ids[i] = value_id;
            return 0;
        }
    }
    if (w->len >= w->cap) {
        uint32_t ncap = w->cap == 0 ? 24u : w->cap * 2u;
        uint32_t *np = (uint32_t *)realloc(w->prop_ids, (size_t)ncap * sizeof(uint32_t));
        uint32_t *nv = (uint32_t *)realloc(w->value_ids, (size_t)ncap * sizeof(uint32_t));
        if (np == (uint32_t *)0 || nv == (uint32_t *)0) {
            if (np != (uint32_t *)0)
                w->prop_ids = np;
            if (nv != (uint32_t *)0)
                w->value_ids = nv;
            return -1;
        }
        w->prop_ids = np;
        w->value_ids = nv;
        w->cap = ncap;
    }
    w->prop_ids[w->len] = prop_id;
    w->value_ids[w->len] = value_id;
    w->len++;
    return 0;
}

static uint32_t fc_style_winner_get(const fc_style_winners *w, uint32_t prop_id) {
    uint32_t i;
    if (w == (const fc_style_winners *)0)
        return FC_NONE_ID;
    for (i = 0; i < w->len; i++) {
        if (w->prop_ids[i] == prop_id)
            return w->value_ids[i];
    }
    return FC_NONE_ID;
}

static const char *fc_style_get_attr(const fc_document *doc, fc_node_id id, const char *name) {
    return fc_dom_get_attr(doc, id, name);
}

static void fc_style_finalize(fc_style_ctx *ctx, fc_computed *s) {
    uint32_t i;
    if (s->box_sizing == 1u) {
        if (s->width >= 0.0f) {
            float content = s->width - s->padding[1] - s->padding[3] - s->border_width[1] -
                            s->border_width[3];
            s->width = content > 0.0f ? content : 0.0f;
        }
        if (s->height >= 0.0f) {
            float content = s->height - s->padding[0] - s->padding[2] - s->border_width[0] -
                            s->border_width[2];
            s->height = content > 0.0f ? content : 0.0f;
        }
    }
    s->color_id = fc_style_color_id(ctx->intern, &s->color);
}

static void fc_style_apply_sorted(fc_style_ctx *ctx, fc_computed *s,
                                  const fc_computed *parent, const fc_style_cand_list *cands) {
    uint32_t i;
    uint32_t border_color_mask = 0u;
    for (i = 0; i < cands->len; i++) {
        const char *pname = fc_intern_str(ctx->intern, cands->items[i].prop_id);
        const char *val = fc_intern_str(ctx->intern, cands->items[i].value_id);
        if (pname == (const char *)0 || val == (const char *)0)
            continue;
        if (strcmp(pname, "border-top-color") == 0)
            border_color_mask |= 1u;
        else if (strcmp(pname, "border-right-color") == 0)
            border_color_mask |= 2u;
        else if (strcmp(pname, "border-bottom-color") == 0)
            border_color_mask |= 4u;
        else if (strcmp(pname, "border-left-color") == 0)
            border_color_mask |= 8u;
        else if (strcmp(pname, "border-color") == 0)
            border_color_mask |= 15u;
        fc_style_apply_value(ctx->intern, s, parent, pname, val, ctx->vw, ctx->vh, 16.0f);
    }
    for (i = 0; i < 4u; i++) {
        if ((border_color_mask & (1u << i)) == 0u)
            s->border_color[i] = s->color;
    }
    fc_style_finalize(ctx, s);
}

static int fc_style_attr_length(const char *v, float *out) {
    char *end = (char *)v;
    double d;
    if (v == (const char *)0 || *v == '\0')
        return 0;
    d = strtod(v, &end);
    if (end == v)
        return 0;
    while (*end == ' ' || *end == '\t')
        end++;
    if (*end != '\0' && !(end[0] == 'p' && end[1] == 'x' && end[2] == '\0'))
        return 0;
    *out = (float)d;
    return 1;
}

static void fc_style_apply_svg_size(fc_style_ctx *ctx, fc_node_id id, fc_computed *s) {
    const char *tag = fc_dom_tag(ctx->doc, id);
    const char *w;
    const char *h;
    const char *vb;
    float wv = 0.0f;
    float hv = 0.0f;
    int have_w;
    int have_h;
    if (tag == (const char *)0 || strcmp(tag, "svg") != 0)
        return;
    w = fc_style_get_attr(ctx->doc, id, "width");
    h = fc_style_get_attr(ctx->doc, id, "height");
    have_w = fc_style_attr_length(w, &wv) && wv > 0.0f;
    have_h = fc_style_attr_length(h, &hv) && hv > 0.0f;
    if (have_w)
        s->width = wv;
    if (have_h)
        s->height = hv;
    if (have_w && have_h)
        return;
    vb = fc_style_get_attr(ctx->doc, id, "viewBox");
    if (vb == (const char *)0 || *vb == '\0')
        vb = fc_style_get_attr(ctx->doc, id, "viewbox");
    if (vb != (const char *)0 && *vb != '\0') {
        float nums[4];
        const char *q = vb;
        int nn = 0;
        while (nn < 4) {
            char *end = (char *)q;
            double d = strtod(q, &end);
            if (end == q)
                break;
            nums[nn++] = (float)d;
            q = end;
        }
        if (nn == 4) {
            if (!have_w && nums[2] > 0.0f)
                s->width = nums[2];
            if (!have_h && nums[3] > 0.0f)
                s->height = nums[3];
        }
    }
}

static void fc_style_apply_presentational(fc_style_ctx *ctx, fc_node_id id, fc_computed *s) {
    const char *tag = fc_dom_tag(ctx->doc, id);
    const char *v;
    fc_color c;
    if (tag == (const char *)0 || s == (fc_computed *)0)
        return;
    v = fc_style_get_attr(ctx->doc, id, "bgcolor");
    if (v != (const char *)0 && *v != '\0') {
        if (fc_style_color_value(v, &c) && s->background_color.a <= 0.0f)
            s->background_color = c;
    }
    v = fc_style_get_attr(ctx->doc, id, "align");
    if (v != (const char *)0 && *v != '\0') {
        if (strcmp(tag, "table") == 0) {
            if (fc_style_keyword_eq(v, "center")) {
                s->margin[1] = FC_MARGIN_AUTO;
                s->margin[3] = FC_MARGIN_AUTO;
            }
        } else if (fc_style_keyword_eq(v, "right")) {
            s->text_align = 1u;
        } else if (fc_style_keyword_eq(v, "center")) {
            s->text_align = 2u;
        } else if (fc_style_keyword_eq(v, "left")) {
            s->text_align = 0u;
        }
    }
    if (strcmp(tag, "table") == 0) {
        const fc_node *n = fc_dom_node(ctx->doc, id);
        if (n != (const fc_node *)0 && n->parent != FC_NONE_ID) {
            const char *ptag = fc_dom_tag(ctx->doc, n->parent);
            if (ptag != (const char *)0 && strcmp(ptag, "center") == 0 &&
                s->margin[1] > -1.0e8f) {
                s->margin[1] = FC_MARGIN_AUTO;
                s->margin[3] = FC_MARGIN_AUTO;
            }
        }
    }
}

static void fc_style_compute_element(fc_style_ctx *ctx, fc_node_id id, const fc_node *n,
                                     const fc_computed *parent, fc_computed *s) {
    fc_style_cand_list cands;
    fc_style_winners win;
    const char *inline_style;
    uint32_t i;
    fc_style_default(s, ctx->intern);
    if (parent != (const fc_computed *)0)
        fc_style_inherit(s, parent);
    memset(&cands, 0, sizeof(cands));
    ctx->order = 0u;
    if (ctx->ua != (const fc_stylesheet *)0)
        fc_style_collect_sheet_indexed(&cands, ctx->intern, &ctx->ua_idx, ctx->doc, id,
                                       FC_ORIGIN_UA, &ctx->order);
    if (ctx->extra != (const fc_stylesheet *)0)
        fc_style_collect_sheet_indexed(&cands, ctx->intern, &ctx->extra_idx, ctx->doc, id,
                                       FC_ORIGIN_AUTHOR, &ctx->order);
    if (ctx->author != (const fc_stylesheet *)0)
        fc_style_collect_sheet_indexed(&cands, ctx->intern, &ctx->author_idx, ctx->doc, id,
                                       FC_ORIGIN_AUTHOR, &ctx->order);
    inline_style = fc_style_get_attr(ctx->doc, id, "style");
    if (inline_style != (const char *)0)
        fc_style_collect_inline(&cands, ctx->intern, inline_style, ctx->vw, ctx->vh, &ctx->order);
    fc_style_sort_candidates(&cands);
    fc_style_apply_sorted(ctx, s, parent, &cands);
    fc_style_apply_svg_size(ctx, id, s);
    if (ctx->standards != 0)
        fc_style_apply_presentational(ctx, id, s);
    fc_style_cand_free(&cands);
    (void)i;
    (void)win;
    (void)n;
}

static void fc_style_visit(fc_style_ctx *ctx, fc_node_id id, const fc_computed *parent,
                           uint32_t depth) {
    const fc_node *n;
    fc_computed s;
    fc_computed *slot;
    fc_node_id child;
    if (depth > 2048u)
        return;
    if (ctx == (fc_style_ctx *)0 || id == FC_NONE_ID || id >= ctx->node_cap)
        return;
    n = fc_dom_node(ctx->doc, id);
    if (n == (const fc_node *)0)
        return;
    if (n->kind == FC_NODE_ELEMENT) {
        fc_style_compute_element(ctx, id, n, parent, &s);
    } else if (n->kind == FC_NODE_DOCUMENT || n->kind == FC_NODE_FRAGMENT) {
        fc_style_default(&s, ctx->intern);
        s.display = FC_DISPLAY_BLOCK;
        if (parent != (const fc_computed *)0) {
            s.color = parent->color;
            s.font_size = parent->font_size;
            s.font_weight = parent->font_weight;
            s.font_style = parent->font_style;
            s.line_height = parent->line_height;
            s.text_align = parent->text_align;
            s.white_space = parent->white_space;
            s.color_id = parent->color_id;
            s.visibility = parent->visibility;
        }
    } else {
        if (parent != (const fc_computed *)0)
            s = *parent;
        else
            fc_style_default(&s, ctx->intern);
    }
    slot = fc_style_slot_ctx(ctx, id);
    if (slot != (fc_computed *)0)
        *slot = s;
    child = n->first_child;
    while (child != FC_NONE_ID && child < ctx->node_cap) {
        const fc_node *cn = fc_dom_node(ctx->doc, child);
        fc_node_id next;
        fc_style_visit(ctx, child, slot != (fc_computed *)0 ? slot : &s, depth + 1u);
        if (cn == (const fc_node *)0)
            break;
        next = cn->next_sibling;
        if (next == child)
            break;
        child = next;
    }
}

int fc_style_compute(fc_style_set *out, fc_document *doc, fc_stylesheet *author,
                     const char *inline_css, uint32_t viewport_w, uint32_t viewport_h) {
    fc_stylesheet ua;
    fc_stylesheet extra;
    int has_extra = 0;
    fc_style_ctx ctx;
    uint32_t count;
    uint32_t i;
    fc_computed *slots;
    const fc_node *nodes;
    if (out == (fc_style_set *)0 || doc == (fc_document *)0 || doc->intern == (fc_intern *)0)
        return -1;
    memset(out, 0, sizeof(*out));
    if (fc_arena_init(&out->computed, 256u) != 0)
        return -1;
    count = fc_dom_count(doc);
    slots = (fc_computed *)fc_arena_ptr(&doc->nodes, 0);
    {
        uint32_t arena_count = doc->nodes.len / (uint32_t)sizeof(fc_node);
        if (count == 0u || count > arena_count)
            count = arena_count;
    }
    if (count > 0u) {
        uint32_t off = fc_arena_alloc(&out->computed, count * (uint32_t)sizeof(fc_computed));
        if (off == FC_NONE_ID) {
            fc_arena_drop(&out->computed);
            return -1;
        }
    }
    out->node_count = count;
    memset(&ua, 0, sizeof(ua));
    memset(&extra, 0, sizeof(extra));
    if (fc_style_ua_attach(doc->intern, &ua, viewport_w, viewport_h) != 0) {
        fc_arena_drop(&out->computed);
        out->node_count = 0u;
        return -1;
    }
    if (inline_css != (const char *)0 && inline_css[0] != '\0') {
        if (fc_css_parse(&extra, fc_style_intern_alias(doc->intern), inline_css,
                         (uint32_t)strlen(inline_css), viewport_w, viewport_h) == 0)
            has_extra = 1;
    }
    memset(&ctx, 0, sizeof(ctx));
    ctx.intern = doc->intern;
    ctx.doc = doc;
    ctx.ua = &ua;
    ctx.extra = has_extra != 0 ? &extra : (const fc_stylesheet *)0;
    ctx.author = author;
    ctx.vw = viewport_w;
    ctx.vh = viewport_h;
    ctx.node_cap = count;
    ctx.slots = (fc_computed *)fc_arena_ptr(&out->computed, 0);
    ctx.standards = fc_style_standards();
    fc_style_sheet_index_build(&ctx.ua_idx, &ua, viewport_w, viewport_h);
    if (has_extra != 0)
        fc_style_sheet_index_build(&ctx.extra_idx, &extra, viewport_w, viewport_h);
    if (author != (fc_stylesheet *)0)
        fc_style_sheet_index_build(&ctx.author_idx, author, viewport_w, viewport_h);
    for (i = 0; i < count; i++) {
        fc_style_default(&ctx.slots[i], doc->intern);
    }
    nodes = (const fc_node *)fc_arena_ptr(&doc->nodes, 0);
    if (nodes != (const fc_node *)0) {
        fc_computed root_parent;
        fc_style_default(&root_parent, doc->intern);
        root_parent.display = FC_DISPLAY_BLOCK;
        for (i = 0; i < count; i++) {
            if (nodes[i].parent == FC_NONE_ID) {
                fc_style_visit(&ctx, (fc_node_id)i, &root_parent, 0u);
            }
        }
        (void)slots;
    }
    fc_style_sheet_index_free(&ctx.ua_idx);
    fc_style_sheet_index_free(&ctx.extra_idx);
    fc_style_sheet_index_free(&ctx.author_idx);
    if (has_extra != 0)
        fc_css_drop(&extra);
    fc_css_drop(&ua);
    return 0;
}

void fc_style_drop(fc_style_set *out) {
    if (out == (fc_style_set *)0)
        return;
    fc_arena_drop(&out->computed);
    out->node_count = 0u;
}

const fc_computed *fc_style_for(const fc_style_set *set, fc_node_id node) {
    if (set == (const fc_style_set *)0 || node >= set->node_count)
        return (const fc_computed *)0;
    return (const fc_computed *)fc_arena_ptr(&set->computed,
                                             node * (uint32_t)sizeof(fc_computed));
}

/* ------------------------------------------------------------------ */
/* module selftest                                                    */
/* ------------------------------------------------------------------ */

int fc_style_selftest(void) {
    static const char css[] =
        ".box { display: block; color: #ff0000; margin: 1px 2px 3px 4px; }\n"
        "p { color: #0000ff; }\n"
        "div p { font-size: 20px; }\n";
    int fails = 0;
    fc_intern t;
    fc_document doc;
    fc_stylesheet sheet;
    fc_style_set set;
    fc_node_id root;
    fc_node_id body;
    fc_node_id divn;
    fc_node_id pn;
    const fc_computed *cs;
    if (fc_intern_init(&t) != 0)
        return 1;
    if (fc_dom_init(&doc, &t) != 0) {
        fc_intern_drop(&t);
        return 1;
    }
    root = fc_dom_create_element(&doc, "html");
    body = fc_dom_create_element(&doc, "body");
    divn = fc_dom_create_element(&doc, "div");
    pn = fc_dom_create_element(&doc, "p");
    fc_dom_append(&doc, root, body);
    fc_dom_append(&doc, body, divn);
    fc_dom_append(&doc, divn, pn);
    fc_dom_set_attr(&doc, divn, "class", "box");
    fc_dom_set_attr(&doc, pn, "style", "margin-left: 7px");
    doc.root = root;
    memset(&sheet, 0, sizeof(sheet));
    if (fc_css_parse(&sheet, &t, css, (uint32_t)strlen(css), 800u, 600u) != 0) {
        fc_dom_drop(&doc);
        fc_intern_drop(&t);
        return 1;
    }
    if (fc_style_compute(&set, &doc, &sheet, "", 800u, 600u) != 0) {
        fc_css_drop(&sheet);
        fc_dom_drop(&doc);
        fc_intern_drop(&t);
        return 1;
    }
    cs = fc_style_for(&set, divn);
    if (cs == (const fc_computed *)0 || cs->display != FC_DISPLAY_BLOCK) {
        fprintf(stderr, "fc_style selftest: display cascade failed\n");
        fails++;
    } else {
        if (cs->margin[0] != 1.0f || cs->margin[1] != 2.0f || cs->margin[2] != 3.0f ||
            cs->margin[3] != 4.0f) {
            fprintf(stderr, "fc_style selftest: margin shorthand failed\n");
            fails++;
        }
        if (cs->color.r < 0.99f || cs->color.g > 0.01f) {
            fprintf(stderr, "fc_style selftest: colour cascade failed\n");
            fails++;
        }
    }
    cs = fc_style_for(&set, pn);
    if (cs == (const fc_computed *)0) {
        fails++;
    } else {
        if (cs->font_size != 20.0f) {
            fprintf(stderr, "fc_style selftest: descendant selector failed\n");
            fails++;
        }
        if (cs->margin[3] != 7.0f) {
            fprintf(stderr, "fc_style selftest: inline style failed\n");
            fails++;
        }
        if (cs->color.b < 0.99f) {
            fprintf(stderr, "fc_style selftest: specificity failed\n");
            fails++;
        }
    }
    cs = fc_style_for(&set, body);
    if (cs == (const fc_computed *)0 || cs->display != FC_DISPLAY_BLOCK) {
        fprintf(stderr, "fc_style selftest: UA body display failed\n");
        fails++;
    }
    fc_style_drop(&set);
    fc_css_drop(&sheet);
    fc_dom_drop(&doc);
    fc_intern_drop(&t);
    fprintf(stderr, "fc_style selftest: %d check(s) failed\n", fails);
    return fails;
}
