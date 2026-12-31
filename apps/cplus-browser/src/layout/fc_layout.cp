/* fc_layout.cp — box tree and layout engine for cplus-browser (Wave 1-6).
 *
 * Implements the frozen fc_layout.hp contract: an arena of boxes with
 * absolute border-box geometry (CSS px), block / inline / flex / grid / table
 * / float / positioned layout, replaced boxes, line breaking with a fixed
 * glyph-width estimate matching upstream Falco's layout metrics, full-page
 * sizing and a paint-order list.  Hit testing and the self-test live in
 * fc_layout_extra.hp.
 *
 * Style enum encodings used by this module (fc_style.hp leaves them unnamed):
 *   flex_direction   0 row, 1 row-reverse, 2 column, 3 column-reverse
 *   justify_content  0 flex-start, 1 flex-end, 2 center, 3 space-between,
 *                    4 space-around, 5 space-evenly
 *   align_items      0 stretch, 1 flex-start, 2 center, 3 flex-end, 4 baseline
 *   flex_wrap        0 nowrap, 1 wrap, 2 wrap-reverse
 *   text_align       0 left, 1 right, 2 center, 3 justify
 *   white_space      0 normal, 1 pre, 2 pre-wrap, 3 nowrap
 *   clear            0 none, 1 left, 2 right, 3 both
 *   width/height     >= 0 px, < 0 auto; top/right/bottom/left < 0 auto;
 *                    flex_basis < 0 auto; min/max applied only when > 0.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include "../include/fc_layout.hp"
#include "../style/fc_style_ext.hp"
#include "fc_layout_extra.hp"

static void *fc_layout_mem_alloc(size_t n) { return malloc(n); }
static void *fc_layout_mem_calloc(size_t n, size_t size) { return calloc(n, size); }
static void *fc_layout_mem_realloc(void *p, size_t n) { return realloc(p, n); }
static void fc_layout_mem_free(void *p) { free(p); }

#define FC_EDGE_T 0
#define FC_EDGE_R 1
#define FC_EDGE_B 2
#define FC_EDGE_L 3

#define FC_FLEX_NOWRAP 0
#define FC_FLEX_WRAP 1

#define FC_ALIGN_STRETCH 0
#define FC_ALIGN_START 1
#define FC_ALIGN_CENTER 2
#define FC_ALIGN_END 3
#define FC_ALIGN_BASELINE 4

#define FC_JUSTIFY_START 0
#define FC_JUSTIFY_END 1
#define FC_JUSTIFY_CENTER 2
#define FC_JUSTIFY_BETWEEN 3
#define FC_JUSTIFY_AROUND 4
#define FC_JUSTIFY_EVENLY 5

/* Off by default so the frozen contract tests exercise spec layout; the CLI
 * render pipeline turns it on to match the upstream Falco reference corpus. */
static int g_fc_falco_compat = 0;
static int g_fc_layout_standards = 0;

void fc_layout_set_debug_fidelity(int on) {
    g_fc_falco_compat = on != 0 ? 1 : 0;
}

int fc_layout_debug_fidelity(void) {
    return g_fc_falco_compat;
}

void fc_layout_set_standards(int on) {
    g_fc_layout_standards = on != 0 ? 1 : 0;
}

int fc_layout_standards(void) {
    return g_fc_layout_standards;
}

/* ------------------------------------------------------------------ */
/* small dynamic vectors                                              */
/* ------------------------------------------------------------------ */

class FCU32Vec {
    uint32_t *v;
    uint32_t n;
    uint32_t cap;

    FCU32Vec(void) {
        this->v = (uint32_t *)0;
        this->n = 0u;
        this->cap = 0u;
    }

    void push(uint32_t x) {
        if (this->n >= this->cap) {
            uint32_t ncap = this->cap == 0 ? 16u : this->cap * 2u;
            uint32_t *nv = (uint32_t *)fc_layout_mem_realloc(this->v, ncap * sizeof(uint32_t));
            if (nv == (uint32_t *)0)
                return;
            this->v = nv;
            this->cap = ncap;
        }
        this->v[this->n++] = x;
    }

    void drop(void) {
        if (this->v != (uint32_t *)0)
            fc_layout_mem_free(this->v);
        this->v = (uint32_t *)0;
        this->n = 0u;
        this->cap = 0u;
    }
};

typedef struct fc_float_rect {
    float x, y, w, h;
    int side; /* 1 left, 2 right */
} fc_float_rect;

class FCFloatVec {
    fc_float_rect *v;
    uint32_t n;
    uint32_t cap;

    FCFloatVec(void) {
        this->v = (fc_float_rect *)0;
        this->n = 0u;
        this->cap = 0u;
    }

    void push(float x, float y, float w, float h, int side) {
        if (this->n >= this->cap) {
            uint32_t ncap = this->cap == 0 ? 8u : this->cap * 2u;
            fc_float_rect *nv = (fc_float_rect *)fc_layout_mem_realloc(this->v, ncap * sizeof(fc_float_rect));
            if (nv == (fc_float_rect *)0)
                return;
            this->v = nv;
            this->cap = ncap;
        }
        this->v[this->n].x = x;
        this->v[this->n].y = y;
        this->v[this->n].w = w;
        this->v[this->n].h = h;
        this->v[this->n].side = side;
        this->n++;
    }

    void drop(void) {
        if (this->v != (fc_float_rect *)0)
            fc_layout_mem_free(this->v);
        this->v = (fc_float_rect *)0;
        this->n = 0u;
        this->cap = 0u;
    }
};

/* ------------------------------------------------------------------ */
/* context and accessors                                              */
/* ------------------------------------------------------------------ */

typedef struct fc_lay_ctx {
    fc_layout *lay;
    const fc_document *doc;
    const fc_style_set *styles;
    uint32_t viewport_w;
    uint32_t viewport_h;
} fc_lay_ctx;

static fc_box *box_mut(fc_lay_ctx *c, fc_box_id id) {
    FCArena *fc_ref_0 = &c->lay->boxes;
    if (id == FC_NONE_ID)
        return (fc_box *)0;
    return (fc_box *)fc_ref_0->ptr( id * (uint32_t)sizeof(fc_box));
}

static const fc_box *box_get(const fc_lay_ctx *c, fc_box_id id) {
    FCArena *fc_ref_0 = &c->lay->boxes;
    if (id == FC_NONE_ID)
        return (const fc_box *)0;
    return (const fc_box *)fc_ref_0->ptr( id * (uint32_t)sizeof(fc_box));
}

static const fc_node *node_get(const fc_lay_ctx *c, fc_node_id id) {
    uint32_t off;
    if (id == FC_NONE_ID || c->doc == (const fc_document *)0)
        return (const fc_node *)0;
    off = id * (uint32_t)sizeof(fc_node);
    if (c->doc->nodes.data == (unsigned char *)0)
        return (const fc_node *)0;
    if (off + (uint32_t)sizeof(fc_node) > c->doc->nodes.len)
        return (const fc_node *)0;
    return (const fc_node *)(c->doc->nodes.data + off);
}

static const fc_computed *style_at(const fc_lay_ctx *c, fc_node_id id) {
    uint32_t off;
    if (id == FC_NONE_ID || c->styles == (const fc_style_set *)0)
        return (const fc_computed *)0;
    if (id >= c->styles->node_count)
        return (const fc_computed *)0;
    if (c->styles->computed.data == (unsigned char *)0)
        return (const fc_computed *)0;
    off = id * (uint32_t)sizeof(fc_computed);
    if (off + (uint32_t)sizeof(fc_computed) > c->styles->computed.len)
        return (const fc_computed *)0;
    return (const fc_computed *)(c->styles->computed.data + off);
}

static const char * CPLUS_NULLABLE node_text_ptr(const fc_lay_ctx *c, const fc_node *n, uint32_t *out_len) {
    if (out_len != (uint32_t *)0)
        *out_len = 0u;
    if (n == (const fc_node *)0 || c->doc == (const fc_document *)0)
        return (const char *)0;
    if (n->text_len == 0u || c->doc->text.data == (unsigned char *)0)
        return (const char *)0;
    if (n->text_off + n->text_len > c->doc->text.len)
        return (const char *)0;
    if (out_len != (uint32_t *)0)
        *out_len = n->text_len;
    return (const char *)(c->doc->text.data + n->text_off);
}

static FCIntern *ctx_intern(const fc_lay_ctx *c) {
    if (c->lay != (fc_layout *)0 && c->lay->intern != (FCIntern *)0)
        return c->lay->intern;
    if (c->doc != (const fc_document *)0)
        return c->doc->intern;
    return (FCIntern *)0;
}

static const char *node_tag_name(const fc_lay_ctx *c, const fc_node *n) {
    FCIntern *t = ctx_intern(c);
    if (n == (const fc_node *)0 || t == (FCIntern *)0)
        return "";
    return t->str( n->tag_id);
}

static int node_tag_is(const fc_lay_ctx *c, const fc_node *n, const char *tag) {
    const char *s = node_tag_name(c, n);
    return s != (const char *)0 && strcmp(s, tag) == 0;
}

static int node_attr(const fc_lay_ctx *c, const fc_node *n, const char *name,
                     const char **out_ptr, uint32_t *out_len) {
    uint32_t i;
    if (n == (const fc_node *)0 || c->doc == (const fc_document *)0)
        return 0;
    if (n->attr_count == 0u || c->doc->attrs.data == (unsigned char *)0)
        return 0;
    if (n->attrs_off + n->attr_count * (uint32_t)sizeof(fc_attr) > c->doc->attrs.len)
        return 0;
    for (i = 0; i < n->attr_count; i++) {
        const fc_attr *a = (const fc_attr *)(c->doc->attrs.data + n->attrs_off + i * (uint32_t)sizeof(fc_attr));
        FCIntern *t = ctx_intern(c);
        const char *an;
        if (t == (FCIntern *)0)
            continue;
        an = t->str( a->name_id);
        if (an != (const char *)0 && strcmp(an, name) == 0) {
            if (a->value_off + a->value_len > c->doc->text.len)
                return 0;
            if (out_ptr != (const char **)0)
                *out_ptr = (const char *)(c->doc->text.data + a->value_off);
            if (out_len != (uint32_t *)0)
                *out_len = a->value_len;
            return 1;
        }
    }
    return 0;
}

static float attr_float(const fc_lay_ctx *c, const fc_node *n, const char *name, float fallback) {
    const char *p = "";
    uint32_t len = 0u;
    char buf[64];
    char *end;
    double v;
    if (!node_attr(c, n, name, &p, &len) || len == 0u)
        return fallback;
    if (len >= sizeof(buf))
        len = (uint32_t)sizeof(buf) - 1u;
    memcpy(buf, p, len);
    buf[len] = '\0';
    end = buf;
    v = strtod(buf, &end);
    if (end == buf)
        return fallback;
    if (strstr(buf, "%") != (char *)0)
        return fallback;
    return (float)v;
}

static float fc_marg(const fc_computed *st, int i) {
    float v;
    if (st == (const fc_computed *)0)
        return 0.0f;
    v = st->margin[i];
    if (v <= -1.0e8f)
        return 0.0f;
    return v;
}

static int fc_marg_is_auto(const fc_computed *st, int i) {
    return st != (const fc_computed *)0 && st->margin[i] <= -1.0e8f;
}

static float st_border_edge(const fc_computed *st, int i) {
    if (st->border_style[i] == 0u)
        return 0.0f;
    if (st->border_width[i] <= 0.0f)
        return 0.0f;
    return st->border_width[i];
}

static float st_font_size(const fc_computed *st) {
    if (st == (const fc_computed *)0 || st->font_size <= 0.0f)
        return 16.0f;
    return st->font_size;
}

static float st_line_height_px(const fc_computed *st) {
    float fs = st_font_size(st);
    float lh;
    if (st == (const fc_computed *)0)
        return 1.5f * fs;
    lh = st->line_height;
    if (lh <= 0.0f)
        lh = 1.5f;
    return lh * fs;
}

/* ------------------------------------------------------------------ */
/* box arena helpers                                                  */
/* ------------------------------------------------------------------ */

static fc_box_id fc_box_new(fc_lay_ctx *c, uint32_t kind, uint32_t node, uint32_t parent) {
    FCArena *fc_ref_0 = &c->lay->boxes;
    uint32_t off;
    uint32_t id;
    fc_box *b;
    off = fc_ref_0->alloc( (uint32_t)sizeof(fc_box));
    if (off == FC_NONE_ID)
        return FC_NONE_ID;
    id = off / (uint32_t)sizeof(fc_box);
    b = (fc_box *)fc_ref_0->ptr( off);
    if (b == (fc_box *)0)
        return FC_NONE_ID;
    b->kind = kind;
    b->node = node;
    b->parent = parent;
    b->first_child = FC_NONE_ID;
    b->next_sibling = FC_NONE_ID;
    b->prev_sibling = FC_NONE_ID;
    b->fragment_of = FC_NONE_ID;
    b->src_url_id = FC_NONE_ID;
    b->text_off = FC_NONE_ID;
    b->text_len = 0u;
    return id;
}

static void box_append(fc_lay_ctx *c, fc_box_id parent, fc_box_id child) {
    fc_box *p = box_mut(c, parent);
    fc_box *ch = box_mut(c, child);
    if (p == (fc_box *)0 || ch == (fc_box *)0)
        return;
    if (p->first_child == FC_NONE_ID) {
        p->first_child = child;
        ch->prev_sibling = FC_NONE_ID;
    } else {
        uint32_t last = p->first_child;
        uint32_t guard = 0u;
        while (guard < 1000000u) {
            fc_box *lb = box_mut(c, last);
            if (lb == (fc_box *)0 || lb->next_sibling == FC_NONE_ID)
                break;
            last = lb->next_sibling;
            guard++;
        }
        {
            fc_box *lb = box_mut(c, last);
            if (lb != (fc_box *)0)
                lb->next_sibling = child;
        }
        ch->prev_sibling = last;
    }
    ch->parent = parent;
    ch->next_sibling = FC_NONE_ID;
}

static void box_reset_children(fc_lay_ctx *c, fc_box_id parent) {
    fc_box *p = box_mut(c, parent);
    if (p != (fc_box *)0)
        p->first_child = FC_NONE_ID;
}

static uint32_t *snapshot_children(fc_lay_ctx *c, fc_box_id parent, uint32_t *out_n) {
    fc_box *p = box_mut(c, parent);
    uint32_t count = 0u;
    uint32_t cur;
    uint32_t *arr;
    uint32_t i = 0u;
    *out_n = 0u;
    if (p == (fc_box *)0)
        return (uint32_t *)0;
    cur = p->first_child;
    while (cur != FC_NONE_ID && count < 1000000u) {
        const fc_box *cb = box_get(c, cur);
        if (cb == (const fc_box *)0)
            break;
        count++;
        cur = cb->next_sibling;
    }
    if (count == 0u)
        return (uint32_t *)0;
    arr = (uint32_t *)malloc(count * sizeof(uint32_t));
    if (arr == (uint32_t *)0)
        return (uint32_t *)0;
    cur = p->first_child;
    while (cur != FC_NONE_ID && i < count) {
        const fc_box *cb = box_get(c, cur);
        if (cb == (const fc_box *)0)
            break;
        arr[i++] = cur;
        cur = cb->next_sibling;
    }
    *out_n = i;
    return arr;
}

static void shift_subtree(fc_lay_ctx *c, fc_box_id id, float dx, float dy) {
    fc_box *b = box_mut(c, id);
    uint32_t child;
    if (b == (fc_box *)0)
        return;
    b->x += dx;
    b->y += dy;
    b->content_x += dx;
    b->content_y += dy;
    child = b->first_child;
    while (child != FC_NONE_ID) {
        fc_box *cb = box_mut(c, child);
        uint32_t next;
        if (cb == (fc_box *)0)
            break;
        next = cb->next_sibling;
        shift_subtree(c, child, dx, dy);
        child = next;
    }
}

static uint32_t fc_box_kind(const fc_lay_ctx *c, fc_box_id id) {
    const fc_box *b = box_get(c, id);
    return b == (const fc_box *)0 ? FC_BOX_BLOCK : b->kind;
}

static void box_copy_edges_from_style(fc_lay_ctx *c, fc_box_id id, const fc_computed *st) {
    fc_box *b = box_mut(c, id);
    int i;
    if (b == (fc_box *)0 || st == (const fc_computed *)0)
        return;
    for (i = 0; i < 4; i++) {
        b->margin[i] = fc_marg(st, i);
        b->padding[i] = st->padding[i];
        b->border[i] = st_border_edge(st, i);
    }
}

/* ------------------------------------------------------------------ */
/* text measurement (upstream Falco fixed-width estimate)             */
/* ------------------------------------------------------------------ */

static float measure_char_ascii(unsigned char ch, float font_size) {
    float avg;
    if (ch == ' ' || ch == 'i' || ch == 'l' || ch == 'I' || ch == '|' || ch == '!' ||
        ch == '.' || ch == ',' || ch == ';' || ch == ':' || ch == '\'' || ch == '"')
        avg = 0.27f;
    else if (ch == 'm' || ch == 'M' || ch == 'W' || ch == 'w' || ch == 'O' || ch == 'Q')
        avg = 0.78f;
    else
        avg = 0.55f;
    return font_size * avg;
}

static float measure_char_helvetica(unsigned char ch, float font_size) {
    static const unsigned short w[95] = {
        278, 278, 355, 556, 556, 889, 667, 191, 333, 333, 389, 584, 278, 333, 278, 278,
        556, 556, 556, 556, 556, 556, 556, 556, 556, 556, 278, 278, 584, 584, 584, 556,
        1015, 667, 667, 722, 722, 667, 611, 778, 722, 278, 500, 667, 556, 833, 722, 778,
        667, 778, 722, 667, 611, 722, 667, 944, 667, 667, 611, 278, 278, 278, 469, 556,
        333, 556, 556, 500, 556, 556, 278, 556, 556, 222, 222, 500, 222, 833, 556, 556,
        556, 556, 333, 500, 278, 556, 500, 722, 500, 500, 500, 334, 260, 334, 584};
    if (ch >= 32u && ch <= 126u)
        return font_size * ((float)w[ch - 32u] / 1000.0f);
    return measure_char_ascii(ch, font_size);
}

static float measure_text_n(const char *s, uint32_t len, float font_size) {
    float total = 0.0f;
    uint32_t i = 0u;
    if (s == (const char *)0)
        return 0.0f;
    while (i < len) {
        unsigned char ch = (unsigned char)s[i];
        if (ch < 0x80u) {
            if (g_fc_layout_standards)
                total += measure_char_helvetica(ch, font_size);
            else
                total += measure_char_ascii(ch, font_size);
            i++;
        } else {
            /* approximate one non-ASCII scalar as a full-width-ish advance */
            if ((ch & 0xE0u) == 0xC0u)
                i += 2u;
            else if ((ch & 0xF0u) == 0xE0u)
                i += 3u;
            else
                i += 4u;
            if (i > len)
                break;
            total += font_size * 0.60f;
        }
    }
    return total;
}

static float space_advance(float font_size) {
    return measure_char_ascii((unsigned char)' ', font_size) * 0.3f;
}

static float inline_space_advance(float font_size) {
    if (g_fc_layout_standards)
        return font_size * 0.28f;
    return space_advance(font_size);
}

static uint32_t falco_text_lines(const char *s, uint32_t len, float fs, float avail) {
    uint32_t lines = 1u;
    uint32_t i = 0u;
    uint32_t idx = 0u;
    float x = 0.0f;
    float sp = space_advance(fs);
    if (s == (const char *)0 || len == 0u)
        return 1u;
    while (i <= len) {
        uint32_t start = i;
        float ww;
        while (i < len && s[i] != ' ')
            i++;
        ww = measure_text_n(s + start, i - start, fs);
        if (idx > 0u) {
            if (x + sp + ww > avail && x > 0.0f) {
                lines++;
                x = 0.0f;
            } else {
                x += sp;
            }
        }
        x += ww;
        idx++;
        if (i >= len)
            break;
        i++;
    }
    return lines;
}

static int is_ws_char(char ch) {
    return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r' || ch == '\f';
}

/* ------------------------------------------------------------------ */
/* intrinsic sizes                                                    */
/* ------------------------------------------------------------------ */

static float natural_width(const fc_lay_ctx *c, const fc_node *n) {
    const char *tag = node_tag_name(c, n);
    if (strcmp(tag, "img") == 0)
        return attr_float(c, n, "width", 300.0f);
    if (strcmp(tag, "svg") == 0 || strcmp(tag, "canvas") == 0)
        return attr_float(c, n, "width", 300.0f);
    if (strcmp(tag, "video") == 0)
        return attr_float(c, n, "width", 480.0f);
    if (strcmp(tag, "audio") == 0)
        return attr_float(c, n, "width", 300.0f);
    if (strcmp(tag, "textarea") == 0)
        return attr_float(c, n, "cols", 20.0f) * 8.0f;
    if (strcmp(tag, "select") == 0)
        return 150.0f;
    if (strcmp(tag, "input") == 0 || strcmp(tag, "button") == 0)
        return 150.0f;
    return 300.0f;
}

static float natural_height(const fc_lay_ctx *c, const fc_node *n) {
    const char *tag = node_tag_name(c, n);
    if (strcmp(tag, "img") == 0)
        return attr_float(c, n, "height", 200.0f);
    if (strcmp(tag, "svg") == 0 || strcmp(tag, "canvas") == 0)
        return attr_float(c, n, "height", 150.0f);
    if (strcmp(tag, "video") == 0)
        return attr_float(c, n, "height", 270.0f);
    if (strcmp(tag, "audio") == 0)
        return attr_float(c, n, "height", 40.0f);
    if (strcmp(tag, "textarea") == 0)
        return attr_float(c, n, "rows", 3.0f) * 18.0f;
    if (strcmp(tag, "input") == 0 || strcmp(tag, "button") == 0 || strcmp(tag, "select") == 0)
        return 24.0f;
    return 150.0f;
}

static float estimate_max_content(const fc_lay_ctx *c, fc_box_id id, int depth) {
    const fc_box *b;
    const fc_computed *st;
    const fc_node *n;
    uint32_t kind;
    uint32_t child;
    float maxw = 0.0f;
    if (depth > 64)
        return 0.0f;
    b = box_get(c, id);
    if (b == (const fc_box *)0)
        return 0.0f;
    kind = b->kind;
    n = node_get(c, b->node);
    st = style_at(c, b->node);
    if (kind == FC_BOX_TEXT) {
        uint32_t len = 0u;
        const char *text = node_text_ptr(c, n, &len);
        return measure_text_n(text, len, st_font_size(st));
    }
    if (kind == FC_BOX_REPLACED) {
        if (st != (const fc_computed *)0 && st->width >= 0.0f)
            return st->width;
        return natural_width(c, n);
    }
    child = b->first_child;
    while (child != FC_NONE_ID) {
        const fc_box *cb = box_get(c, child);
        if (cb == (const fc_box *)0)
            break;
        {
            uint32_t ck = cb->kind;
            if (ck == FC_BOX_TEXT || ck == FC_BOX_INLINE || ck == FC_BOX_INLINE_BLOCK || ck == FC_BOX_REPLACED) {
                float w = estimate_max_content(c, child, depth + 1);
                if (ck == FC_BOX_INLINE || ck == FC_BOX_INLINE_BLOCK) {
                    const fc_computed *cs = style_at(c, cb->node);
                    if (cs != (const fc_computed *)0) {
                        w += cs->padding[FC_EDGE_L] + cs->padding[FC_EDGE_R] +
                             st_border_edge(cs, FC_EDGE_L) + st_border_edge(cs, FC_EDGE_R);
                    }
                }
                maxw += w;
            } else {
                float w = estimate_max_content(c, child, depth + 1);
                if (w > maxw)
                    maxw = w;
            }
        }
        {
            const fc_box *cb2 = box_get(c, child);
            child = cb2 == (const fc_box *)0 ? FC_NONE_ID : cb2->next_sibling;
        }
    }
    return maxw;
}

/* ------------------------------------------------------------------ */
/* box tree construction                                              */
/* ------------------------------------------------------------------ */

static int tag_is_replaced(const char *tag) {
    return strcmp(tag, "img") == 0 || strcmp(tag, "svg") == 0 || strcmp(tag, "canvas") == 0 ||
           strcmp(tag, "input") == 0 || strcmp(tag, "button") == 0 ||
           strcmp(tag, "textarea") == 0 || strcmp(tag, "select") == 0 ||
           strcmp(tag, "video") == 0 || strcmp(tag, "audio") == 0;
}

static uint32_t classify_box(const fc_lay_ctx *c, const fc_computed *st, const fc_node *n) {
    const char *tag = node_tag_name(c, n);
    if (st->float_mode != 0u)
        return FC_BOX_FLOAT;
    if (g_fc_falco_compat) {
        if (!(strcmp(tag, "input") == 0 || strcmp(tag, "button") == 0 ||
              strcmp(tag, "textarea") == 0 || strcmp(tag, "select") == 0)) {
            if (tag_is_replaced(tag))
                return FC_BOX_REPLACED;
        }
    } else if (tag_is_replaced(tag)) {
        return FC_BOX_REPLACED;
    }
    switch (st->display) {
    case FC_DISPLAY_INLINE:
        return FC_BOX_INLINE;
    case FC_DISPLAY_INLINE_BLOCK:
        return FC_BOX_INLINE_BLOCK;
    case FC_DISPLAY_FLEX:
        return FC_BOX_FLEX;
    case FC_DISPLAY_GRID:
        return FC_BOX_GRID;
    case FC_DISPLAY_TABLE:
        return FC_BOX_TABLE;
    case FC_DISPLAY_TABLE_ROW:
        return FC_BOX_TABLE_ROW;
    case FC_DISPLAY_TABLE_CELL:
        return FC_BOX_TABLE_CELL;
    case FC_DISPLAY_NONE:
        return FC_BOX_BLOCK;
    default:
        return FC_BOX_BLOCK;
    }
}

static int node_text_is_blank(const fc_lay_ctx *c, const fc_node *n) {
    uint32_t len = 0u;
    const char *text = node_text_ptr(c, n, &len);
    uint32_t i;
    if (text == (const char *)0)
        return 1;
    for (i = 0; i < len; i++) {
        char ch = text[i];
        if (!(ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r' || ch == '\f'))
            return 0;
    }
    return 1;
}

static fc_box_id build_box(fc_lay_ctx *c, fc_node_id node, uint32_t parent, int depth) {
    FCArena *fc_ref_0 = &c->lay->text;
    const fc_node *n;
    fc_box_id id;
    if (depth > 512 || node == FC_NONE_ID)
        return FC_NONE_ID;
    n = node_get(c, node);
    if (n == (const fc_node *)0)
        return FC_NONE_ID;
    if (n->kind == FC_NODE_TEXT) {
        uint32_t len = 0u;
        const char *text = node_text_ptr(c, n, &len);
        uint32_t off = len > 0u ? fc_ref_0->copy( text, len) : FC_NONE_ID;
        fc_box *b;
        id = fc_box_new(c, FC_BOX_TEXT, node, parent);
        if (id == FC_NONE_ID)
            return FC_NONE_ID;
        b = box_mut(c, id);
        if (b != (fc_box *)0) {
            b->text_off = off;
            b->text_len = len;
        }
        return id;
    }
    if (n->kind != FC_NODE_ELEMENT && n->kind != FC_NODE_DOCUMENT && n->kind != FC_NODE_FRAGMENT)
        return FC_NONE_ID;
    {
        const fc_computed *st = style_at(c, node);
        uint32_t kind;
        uint32_t child;
        if (st == (const fc_computed *)0)
            return FC_NONE_ID;
        if (n->kind == FC_NODE_ELEMENT && st->display == FC_DISPLAY_NONE)
            return FC_NONE_ID;
        kind = classify_box(c, st, n);
        id = fc_box_new(c, kind, node, parent);
        if (id == FC_NONE_ID)
            return FC_NONE_ID;
        box_copy_edges_from_style(c, id, st);
        if (n->kind == FC_NODE_ELEMENT && node_tag_is(c, n, "img")) {
            const char *src = "";
            uint32_t slen = 0u;
            FCIntern *t = ctx_intern(c);
            if (t != (FCIntern *)0 &&
                node_attr(c, n, "src", &src, &slen) && slen > 0u) {
                fc_box *b = box_mut(c, id);
                if (b != (fc_box *)0)
                    b->src_url_id = t->put( src, slen);
            }
        }
        if (kind == FC_BOX_REPLACED) {
            /* replaced elements are leaves for layout; svg paint reads the DOM */
            return id;
        }
        child = n->first_child;
        while (child != FC_NONE_ID) {
            const fc_node *cn = node_get(c, child);
            uint32_t next;
            if (cn == (const fc_node *)0)
                break;
            next = cn->next_sibling;
            if (cn->kind == FC_NODE_ELEMENT || cn->kind == FC_NODE_TEXT || cn->kind == FC_NODE_FRAGMENT) {
                if (cn->kind == FC_NODE_TEXT && node_text_is_blank(c, cn)) {
                    child = next;
                    continue;
                }
                {
                    fc_box_id cid = build_box(c, child, id, depth + 1);
                    if (cid != FC_NONE_ID)
                        box_append(c, id, cid);
                }
            }
            child = next;
        }
        return id;
    }
}

/* ------------------------------------------------------------------ */
/* width / geometry helpers                                           */
/* ------------------------------------------------------------------ */

static int attr_length_or_percent(const fc_lay_ctx *c, const fc_node *n, const char *name,
                                  float base, float *out);

static float resolve_inner_width(const fc_lay_ctx *c, const fc_computed *st, fc_box_id id,
                                 float avail_w, float force_w) {
    float pad_lr = st->padding[FC_EDGE_L] + st->padding[FC_EDGE_R];
    float bor_lr = st_border_edge(st, FC_EDGE_L) + st_border_edge(st, FC_EDGE_R);
    float mar_lr = fc_marg(st, FC_EDGE_L) + fc_marg(st, FC_EDGE_R);
    float w;
    const fc_box *b = box_get(c, id);
    if (force_w >= 0.0f) {
        w = force_w;
    } else if (b != (const fc_box *)0 && b->kind == FC_BOX_REPLACED &&
               st->width < 0.0f) {
        w = natural_width(c, node_get(c, b->node));
    } else if (st->width >= 0.0f) {
        w = st->width;
        if (st->box_sizing == 1u)
            w = w - pad_lr - bor_lr;
    } else {
        w = -1.0f;
        if (b != (const fc_box *)0 && b->node != FC_NONE_ID) {
            const fc_node *n = node_get(c, b->node);
            const char *tag = node_tag_name(c, n);
            float aw = 0.0f;
            if (strcmp(tag, "table") == 0 &&
                attr_length_or_percent(c, n, "width", avail_w, &aw) && aw > 0.0f) {
                w = aw - pad_lr - bor_lr;
                if (w < 0.0f)
                    w = 0.0f;
            }
        }
        if (w < 0.0f)
            w = avail_w - mar_lr - pad_lr - bor_lr;
    }
    if (st->max_width > 0.0f) {
        float mx = st->max_width;
        if (st->box_sizing == 1u)
            mx = mx - pad_lr - bor_lr;
        if (w > mx)
            w = mx;
    }
    if (st->min_width > 0.0f) {
        float mn = st->min_width;
        if (st->box_sizing == 1u)
            mn = mn - pad_lr - bor_lr;
        if (w < mn)
            w = mn;
    }
    if (w < 0.0f)
        w = 0.0f;
    return w;
}

static float resolve_definite_height(const fc_lay_ctx *c, const fc_computed *st, fc_box_id id,
                                     float force_h) {
    const fc_box *b = box_get(c, id);
    if (force_h >= 0.0f)
        return force_h;
    if (b != (const fc_box *)0 && b->kind == FC_BOX_REPLACED && st->height < 0.0f) {
        const fc_node *n = node_get(c, b->node);
        float nat_w = natural_width(c, n);
        float nat_h = natural_height(c, n);
        if (st->width >= 0.0f && nat_w > 0.0f)
            return st->width * nat_h / nat_w;
        return nat_h;
    }
    if (st->height >= 0.0f) {
        float h = st->height;
        if (st->box_sizing == 1u)
            h = h - st->padding[FC_EDGE_T] - st->padding[FC_EDGE_B] -
                st_border_edge(st, FC_EDGE_T) - st_border_edge(st, FC_EDGE_B);
        if (h < 0.0f)
            h = 0.0f;
        if (st->max_height > 0.0f && h > st->max_height)
            h = st->max_height;
        if (st->min_height > 0.0f && h < st->min_height)
            h = st->min_height;
        return h;
    }
    return -1.0f;
}

static int is_abs_position(const fc_computed *st) {
    return st != (const fc_computed *)0 &&
           (st->position == FC_POS_ABSOLUTE || st->position == FC_POS_FIXED);
}

static int is_inline_level(const fc_lay_ctx *c, fc_box_id id) {
    const fc_box *b = box_get(c, id);
    const fc_computed *st;
    if (b == (const fc_box *)0)
        return 0;
    if (b->kind == FC_BOX_TEXT || b->kind == FC_BOX_INLINE || b->kind == FC_BOX_INLINE_BLOCK)
        return 1;
    st = style_at(c, b->node);
    if (b->kind == FC_BOX_REPLACED)
        return st != (const fc_computed *)0 &&
               (st->display == FC_DISPLAY_INLINE || st->display == FC_DISPLAY_INLINE_BLOCK);
    return 0;
}

/* ------------------------------------------------------------------ */
/* float helpers                                                      */
/* ------------------------------------------------------------------ */

static void floats_edges(const FCFloatVec *floats, float base_left, float base_right,
                         float y, float height, float *out_left, float *out_right,
                         float *out_y) {
    float left = base_left;
    float right = base_right;
    float cur_y = y;
    int iter;
    for (iter = 0; iter < 8; iter++) {
        uint32_t i;
        float min_bottom = cur_y;
        int found = 0;
        left = base_left;
        right = base_right;
        if (floats == (const FCFloatVec *)0)
            break;
        for (i = 0; i < floats->n; i++) {
            const fc_float_rect *f = &floats->v[i];
            if (f->y < cur_y + height && f->y + f->h > cur_y) {
                if (f->side == 1) {
                    float e = f->x + f->w;
                    if (e > left)
                        left = e;
                } else {
                    if (f->x < right)
                        right = f->x;
                }
                found = 1;
                if (f->y + f->h > min_bottom)
                    min_bottom = f->y + f->h;
            }
        }
        if (!found || right - left >= 1.0f) {
            cur_y = cur_y;
            break;
        }
        if (min_bottom <= cur_y)
            break;
        cur_y = min_bottom;
    }
    *out_left = left;
    *out_right = right;
    *out_y = cur_y;
}

static float floats_clear_y(const FCFloatVec *floats, uint32_t clear_mode, float y) {
    uint32_t i;
    float out = y;
    if (floats == (const FCFloatVec *)0 || clear_mode == 0u)
        return y;
    for (i = 0; i < floats->n; i++) {
        const fc_float_rect *f = &floats->v[i];
        int match = 0;
        if (clear_mode == 1u && f->side == 1)
            match = 1;
        if (clear_mode == 2u && f->side == 2)
            match = 1;
        if (clear_mode == 3u)
            match = 1;
        if (match && f->y + f->h > out)
            out = f->y + f->h;
    }
    return out;
}

/* ------------------------------------------------------------------ */
/* forward declarations                                               */
/* ------------------------------------------------------------------ */

static void layout_box(fc_lay_ctx *c, fc_box_id id, float origin_x, float origin_y,
                       float avail_w, float force_w, float force_h,
                       const FCFloatVec * CPLUS_NULLABLE inh_floats,
                       float cb_x, float cb_y, float cb_w, float cb_h);

static float layout_flow_children(fc_lay_ctx *c, fc_box_id parent,
                                  float cx, float cy, float cw, float def_h,
                                  const FCFloatVec * CPLUS_NULLABLE inh_floats,
                                  FCU32Vec *abs_list,
                                  float cb_x, float cb_y, float cb_w, float cb_h);

static float layout_flex_children(fc_lay_ctx *c, fc_box_id parent,
                                  float cx, float cy, float cw, float def_h,
                                  FCU32Vec *abs_list,
                                  float cb_x, float cb_y, float cb_w, float cb_h);

static float layout_grid_children(fc_lay_ctx *c, fc_box_id parent,
                                  float cx, float cy, float cw, float def_h,
                                  FCU32Vec *abs_list,
                                  float cb_x, float cb_y, float cb_w, float cb_h);

static float layout_table_children(fc_lay_ctx *c, fc_box_id parent,
                                   float cx, float cy, float cw, float def_h,
                                   FCU32Vec *abs_list,
                                   float cb_x, float cb_y, float cb_w, float cb_h);

/* ------------------------------------------------------------------ */
/* absolute / fixed positioning                                       */
/* ------------------------------------------------------------------ */

static void layout_abs_children(fc_lay_ctx *c, fc_box_id parent, FCU32Vec *abs_list,
                                float own_cb_x, float own_cb_y, float own_cb_w, float own_cb_h) {
    uint32_t i;
    if (abs_list == (FCU32Vec *)0)
        return;
    for (i = 0; i < abs_list->n; i++) {
        fc_box_id child = abs_list->v[i];
        const fc_box *b = box_get(c, child);
        const fc_computed *st;
        float cbx, cby, cbw, cbh;
        float left, right, top, bottom;
        float force_w = -1.0f;
        float force_h = -1.0f;
        float mar_l, mar_r, mar_t, mar_b;
        float pad_lr, pad_lr_t, bor_lr, bor_tb, pad_tb;
        float desired_mbx, desired_mby;
        if (b == (const fc_box *)0)
            continue;
        st = style_at(c, b->node);
        if (st == (const fc_computed *)0)
            continue;
        if (st->position == FC_POS_FIXED) {
            cbx = 0.0f;
            cby = 0.0f;
            cbw = (float)c->viewport_w;
            cbh = (float)c->viewport_h;
        } else {
            cbx = own_cb_x;
            cby = own_cb_y;
            cbw = own_cb_w;
            cbh = own_cb_h;
        }
        left = st->left;
        right = st->right;
        top = st->top;
        bottom = st->bottom;
        mar_l = fc_marg(st, FC_EDGE_L);
        mar_r = fc_marg(st, FC_EDGE_R);
        mar_t = fc_marg(st, FC_EDGE_T);
        mar_b = fc_marg(st, FC_EDGE_B);
        pad_lr = st->padding[FC_EDGE_L] + st->padding[FC_EDGE_R];
        pad_tb = st->padding[FC_EDGE_T] + st->padding[FC_EDGE_B];
        bor_lr = st_border_edge(st, FC_EDGE_L) + st_border_edge(st, FC_EDGE_R);
        bor_tb = st_border_edge(st, FC_EDGE_T) + st_border_edge(st, FC_EDGE_B);
        if (st->width < 0.0f) {
            if (left >= 0.0f && right >= 0.0f) {
                force_w = cbw - left - right - mar_l - mar_r - pad_lr - bor_lr;
                if (force_w < 0.0f)
                    force_w = 0.0f;
            } else if (b != (const fc_box *)0 && b->kind == FC_BOX_REPLACED) {
                force_w = -1.0f;
            } else {
                force_w = estimate_max_content(c, child, 0);
                force_w = resolve_inner_width(c, st, child, cbw, force_w);
            }
        }
        if (st->height < 0.0f) {
            if (top >= 0.0f && bottom >= 0.0f) {
                force_h = cbh - top - bottom - mar_t - mar_b - pad_tb - bor_tb;
                if (force_h < 0.0f)
                    force_h = 0.0f;
            }
        }
        layout_box(c, child, 0.0f, 0.0f, cbw, force_w, force_h, (const FCFloatVec *)0,
                   cbx, cby, cbw, cbh);
        {
            const fc_box *nb = box_get(c, child);
            float outer_w, outer_h;
            if (nb == (const fc_box *)0)
                continue;
            outer_w = nb->w + mar_l + mar_r;
            outer_h = nb->h + mar_t + mar_b;
            if (left >= 0.0f)
                desired_mbx = cbx + left;
            else if (right >= 0.0f)
                desired_mbx = cbx + cbw - right - outer_w;
            else
                desired_mbx = cbx;
            if (top >= 0.0f)
                desired_mby = cby + top;
            else if (bottom >= 0.0f)
                desired_mby = cby + cbh - bottom - outer_h;
            else
                desired_mby = cby;
        }
        shift_subtree(c, child, desired_mbx, desired_mby);
        box_append(c, parent, child);
    }
}

/* ------------------------------------------------------------------ */
/* inline formatting                                                  */
/* ------------------------------------------------------------------ */

#define FC_IT_TEXT 0
#define FC_IT_OPEN 1
#define FC_IT_CLOSE 2
#define FC_IT_ATOM 3
#define FC_IT_BREAK 4

typedef struct fc_iline {
    uint32_t type;
    fc_box_id box;
    const char *text;
    uint32_t len;
} fc_iline;

class FCIlineVec {
    fc_iline *v;
    uint32_t n;
    uint32_t cap;

    FCIlineVec(void) {
        this->v = (fc_iline *)0;
        this->n = 0u;
        this->cap = 0u;
    }

    void push(uint32_t type, fc_box_id box, const char * CPLUS_NULLABLE text, uint32_t len) {
        if (this->n >= this->cap) {
            uint32_t ncap = this->cap == 0 ? 32u : this->cap * 2u;
            fc_iline *nv = (fc_iline *)fc_layout_mem_realloc(this->v, ncap * sizeof(fc_iline));
            if (nv == (fc_iline *)0)
                return;
            this->v = nv;
            this->cap = ncap;
        }
        this->v[this->n].type = type;
        this->v[this->n].box = box;
        this->v[this->n].text = text;
        this->v[this->n].len = len;
        this->n++;
    }

    void drop(void) {
        if (this->v != (fc_iline *)0)
            fc_layout_mem_free(this->v);
        this->v = (fc_iline *)0;
        this->n = 0u;
        this->cap = 0u;
    }
};


static void collect_inline_box(fc_lay_ctx *c, fc_box_id bid, FCIlineVec *out, int depth) {
    const fc_box *b;
    const fc_node *n;
    uint32_t kind;
    uint32_t child;
    if (depth > 64)
        return;
    b = box_get(c, bid);
    if (b == (const fc_box *)0)
        return;
    kind = b->kind;
    n = node_get(c, b->node);
    if (kind == FC_BOX_TEXT) {
        uint32_t len = 0u;
        const char *text = node_text_ptr(c, n, &len);
        out->push( FC_IT_TEXT, bid, text, len);
        return;
    }
    if (kind == FC_BOX_INLINE || kind == FC_BOX_INLINE_BLOCK) {
        if (kind == FC_BOX_INLINE && n != (const fc_node *)0 && node_tag_is(c, n, "br")) {
            out->push( FC_IT_BREAK, bid, (const char *)0, 0u);
            return;
        }
        if (kind == FC_BOX_INLINE_BLOCK) {
            out->push( FC_IT_ATOM, bid, (const char *)0, 0u);
            return;
        }
        out->push( FC_IT_OPEN, bid, (const char *)0, 0u);
        child = b->first_child;
        while (child != FC_NONE_ID) {
            const fc_box *cb = box_get(c, child);
            uint32_t next;
            if (cb == (const fc_box *)0)
                break;
            next = cb->next_sibling;
            collect_inline_box(c, child, out, depth + 1);
            child = next;
        }
        out->push( FC_IT_CLOSE, bid, (const char *)0, 0u);
        return;
    }
    if (kind == FC_BOX_REPLACED) {
        out->push( FC_IT_ATOM, bid, (const char *)0, 0u);
        return;
    }
    /* block-level box nested in inline content behaves as an atomic item */
    out->push( FC_IT_ATOM, bid, (const char *)0, 0u);
}

typedef struct fc_inline_open {
    fc_box_id orig;
    fc_box_id frag;
    float start_x;
    float pad_l, pad_r, bor_l, bor_r, mar_l, mar_r;
} fc_inline_open;

typedef struct fc_inline_state {
    fc_lay_ctx *c;
    fc_box_id parent;
    fc_box_id line;
    float cx, cw;
    float line_y, line_h;
    float cur_x, line_left, line_right;
    float cur_y;
    float min_line_h;
    int has_content;
    int pending_space;
    uint32_t text_align;
    const FCFloatVec *floats;
    FCU32Vec *keep;
    float cb_x, cb_y, cb_w, cb_h;
    int stack_n;
    fc_inline_open stack[64];
} fc_inline_state;

static void inline_make_frag(fc_lay_ctx *c, fc_box_id orig, fc_box_id line, float x, float y,
                             fc_box_id *out) {
    const fc_box *ob = box_get(c, orig);
    fc_box *fb;
    fc_box_id fid;
    uint32_t node;
    float margin[4];
    float padding[4];
    float border[4];
    int i;
    if (ob == (const fc_box *)0) {
        *out = FC_NONE_ID;
        return;
    }
    node = ob->node;
    for (i = 0; i < 4; i++) {
        margin[i] = ob->margin[i];
        padding[i] = ob->padding[i];
        border[i] = ob->border[i];
    }
    fid = fc_box_new(c, FC_BOX_INLINE, node, line);
    if (fid == FC_NONE_ID) {
        *out = FC_NONE_ID;
        return;
    }
    fb = box_mut(c, fid);
    if (fb != (fc_box *)0) {
        fb->fragment_of = orig;
        fb->x = x;
        fb->y = y;
        fb->w = 0.0f;
        fb->h = 0.0f;
        fb->content_x = x;
        fb->content_y = y;
        fb->content_w = 0.0f;
        fb->content_h = 0.0f;
        for (i = 0; i < 4; i++) {
            fb->margin[i] = margin[i];
            fb->padding[i] = padding[i];
            fb->border[i] = border[i];
        }
    }
    box_append(c, line, fid);
    *out = fid;
}

static void inline_ensure_line(fc_inline_state *s) {
    fc_box_id line;
    fc_box *lb;
    float left, right, y;
    int i;
    if (s->line != FC_NONE_ID)
        return;
    floats_edges(s->floats, s->cx, s->cx + s->cw, s->cur_y, s->min_line_h, &left, &right, &y);
    s->line_y = y;
    s->cur_y = y;
    s->line_left = left;
    s->line_right = right;
    s->cur_x = left;
    s->line_h = s->min_line_h;
    s->has_content = 0;
    s->pending_space = 0;
    line = fc_box_new(s->c, FC_BOX_LINE, FC_NONE_ID, FC_NONE_ID);
    s->line = line;
    if (line != FC_NONE_ID) {
        lb = box_mut(s->c, line);
        if (lb != (fc_box *)0) {
            lb->x = s->cx;
            lb->y = s->line_y;
            lb->w = s->cw;
            lb->h = s->line_h;
            lb->content_x = s->cx;
            lb->content_y = s->line_y;
            lb->content_w = s->cw;
            lb->content_h = s->line_h;
        }
    }
    /* reopen inline fragments continuing from previous line */
    for (i = 0; i < s->stack_n; i++) {
        fc_inline_open *e = &s->stack[i];
        fc_box_id frag = FC_NONE_ID;
        inline_make_frag(s->c, e->orig, s->line, s->cur_x, s->line_y, &frag);
        e->frag = frag;
        e->start_x = s->cur_x;
        s->cur_x += e->mar_l + e->bor_l + e->pad_l;
    }
}

static void inline_flush_line(fc_inline_state *s) {
    int i;
    fc_box *lb;
    if (s->line == FC_NONE_ID)
        return;
    for (i = 0; i < s->stack_n; i++) {
        fc_inline_open *e = &s->stack[i];
        if (e->frag != FC_NONE_ID) {
            fc_box *fb = box_mut(s->c, e->frag);
            if (fb != (fc_box *)0) {
                float w = s->cur_x - e->start_x;
                if (w < 0.0f)
                    w = 0.0f;
                fb->w = w;
                fb->h = s->line_h;
                fb->content_w = w;
                fb->content_h = s->line_h;
            }
        }
        e->frag = FC_NONE_ID;
    }
    lb = box_mut(s->c, s->line);
    if (lb != (fc_box *)0) {
        lb->h = s->line_h;
        lb->content_h = s->line_h;
    }
    {
        float dx = 0.0f;
        if (s->text_align == 1u)
            dx = s->line_right - s->cur_x;
        else if (s->text_align == 2u)
            dx = (s->line_right - s->cur_x) * 0.5f;
        if (dx != 0.0f) {
            fc_box *l = box_mut(s->c, s->line);
            uint32_t child = l == (fc_box *)0 ? FC_NONE_ID : l->first_child;
            while (child != FC_NONE_ID) {
                fc_box *cb = box_mut(s->c, child);
                uint32_t next;
                if (cb == (fc_box *)0)
                    break;
                next = cb->next_sibling;
                shift_subtree(s->c, child, dx, 0.0f);
                child = next;
            }
        }
    }
    s->keep->push( s->line);
    s->cur_y = s->line_y + s->line_h;
    s->line = FC_NONE_ID;
    s->pending_space = 0;
}

static void inline_attach_frag(fc_inline_state *s, fc_box_id box,
                               float x, float y, float w, float h) {
    if (s->stack_n > 0 && s->stack[s->stack_n - 1].frag != FC_NONE_ID)
        box_append(s->c, s->stack[s->stack_n - 1].frag, box);
    else
        box_append(s->c, s->line, box);
    (void)x; (void)y; (void)w; (void)h;
}

static void inline_text_run(fc_inline_state *s, fc_box_id orig, const char * CPLUS_NULLABLE text, uint32_t len) {
    FCArena *fc_ref_0 = &s->c->lay->text;
    const fc_box *ob = box_get(s->c, orig);
    const fc_computed *ts;
    float fs;
    float lh_px;
    uint32_t white_space = 0u;
    uint32_t i = 0u;
    uint32_t node;
    if (ob == (const fc_box *)0 || text == (const char *)0 || len == 0u)
        return;
    node = ob->node;
    ts = style_at(s->c, node);
    fs = st_font_size(ts);
    lh_px = st_line_height_px(ts);
    if (ts != (const fc_computed *)0)
        white_space = ts->white_space;
    while (i < len) {
        unsigned char ch = (unsigned char)text[i];
        if (white_space == 1u || white_space == 2u) {
            if (ch == '\n') {
                inline_ensure_line(s);
                inline_flush_line(s);
                i++;
                continue;
            }
        }
        if (is_ws_char((char)ch)) {
            if (ch == '\n' && (white_space == 1u || white_space == 2u)) {
                inline_ensure_line(s);
                inline_flush_line(s);
            } else if (s->has_content) {
                s->pending_space = 1;
            }
            i++;
            continue;
        }
        {
            uint32_t start = i;
            float word_w;
            float sp;
            while (i < len && !is_ws_char(text[i]))
                i++;
            word_w = measure_text_n(text + start, i - start, fs);
            inline_ensure_line(s);
            sp = s->pending_space && s->has_content ? inline_space_advance(fs) : 0.0f;
            if (white_space != 3u && s->has_content &&
                s->cur_x + sp + word_w > s->line_right + 0.001f) {
                inline_flush_line(s);
                s->pending_space = 0;
                inline_ensure_line(s);
                sp = 0.0f;
            }
            if (s->pending_space && s->has_content && sp > 0.0f)
                s->cur_x += sp;
            {
                fc_box *b;
                fc_box_id fid;
                uint32_t off;
                if (lh_px > s->line_h)
                    s->line_h = lh_px;
                off = fc_ref_0->copy( text + start, i - start);
                fid = fc_box_new(s->c, FC_BOX_TEXT, node, FC_NONE_ID);
                if (fid != FC_NONE_ID) {
                    float text_h = fs;
                    if (g_fc_layout_standards && lh_px > text_h)
                        text_h = lh_px;
                    b = box_mut(s->c, fid);
                    if (b != (fc_box *)0) {
                        b->fragment_of = orig;
                        b->text_off = off;
                        b->text_len = i - start;
                        b->x = s->cur_x;
                        b->y = s->line_y;
                        b->w = word_w;
                        b->h = text_h;
                        b->content_x = s->cur_x;
                        b->content_y = s->line_y;
                        b->content_w = word_w;
                        b->content_h = text_h;
                    }
                    inline_attach_frag(s, fid, s->cur_x, s->line_y, word_w, fs);
                }
            }
            s->cur_x += word_w;
            s->has_content = 1;
            s->pending_space = 0;
        }
    }
}

static void inline_atom(fc_inline_state *s, fc_box_id bid) {
    const fc_box *b;
    const fc_computed *st;
    float avail, force_w, outer_w, sp;
    float mar_l, mar_r, mar_t, mar_b;
    float pad_lr, bor_lr;
    b = box_get(s->c, bid);
    if (b == (const fc_box *)0)
        return;
    st = style_at(s->c, b->node);
    if (st == (const fc_computed *)0)
        return;
    mar_l = fc_marg(st, FC_EDGE_L);
    mar_r = fc_marg(st, FC_EDGE_R);
    mar_t = fc_marg(st, FC_EDGE_T);
    mar_b = fc_marg(st, FC_EDGE_B);
    pad_lr = st->padding[FC_EDGE_L] + st->padding[FC_EDGE_R];
    bor_lr = st_border_edge(st, FC_EDGE_L) + st_border_edge(st, FC_EDGE_R);
    {
        uint32_t kind = b->kind;
        uint32_t node = b->node;
        inline_ensure_line(s);
        if (st->width >= 0.0f) {
            float inner = st->width;
            if (st->box_sizing == 1u)
                inner = inner - pad_lr - bor_lr;
            if (inner < 0.0f)
                inner = 0.0f;
            outer_w = inner + pad_lr + bor_lr + mar_l + mar_r;
            force_w = -1.0f;
        } else if (kind == FC_BOX_REPLACED) {
            outer_w = natural_width(s->c, node_get(s->c, node)) + pad_lr + bor_lr + mar_l + mar_r;
            force_w = -1.0f;
        } else {
            float inner = estimate_max_content(s->c, bid, 0);
            if (inner > s->line_right - s->line_left && s->line_right > s->line_left)
                inner = s->line_right - s->line_left;
            if (inner < 0.0f)
                inner = 0.0f;
            outer_w = inner + pad_lr + bor_lr + mar_l + mar_r;
            force_w = inner;
        }
    }
    sp = s->pending_space && s->has_content ? inline_space_advance(st_font_size(st)) : 0.0f;
    if (s->has_content && s->cur_x + sp + outer_w > s->line_right + 0.001f) {
        inline_flush_line(s);
        s->pending_space = 0;
        inline_ensure_line(s);
        sp = 0.0f;
    }
    if (s->pending_space && s->has_content && sp > 0.0f)
        s->cur_x += sp;
    avail = s->line_right - s->cur_x;
    if (avail < 1.0f)
        avail = 1.0f;
    layout_box(s->c, bid, s->cur_x, s->line_y, avail, force_w, -1.0f,
               (const FCFloatVec *)0, s->cb_x, s->cb_y, s->cb_w, s->cb_h);
    {
        const fc_box *nb = box_get(s->c, bid);
        if (nb != (const fc_box *)0) {
            float actual_outer = nb->w + mar_l + mar_r;
            float outer_h = nb->h + mar_t + mar_b;
            inline_attach_frag(s, bid, s->cur_x, s->line_y, actual_outer, outer_h);
            s->cur_x += actual_outer;
            if (outer_h > s->line_h)
                s->line_h = outer_h;
        }
    }
    s->has_content = 1;
    s->pending_space = 0;
}

static float layout_inline_run(fc_lay_ctx *c, fc_box_id parent,
                               uint32_t *run_ids, uint32_t n,
                               float cx, float cy, float cw,
                               const FCFloatVec * CPLUS_NULLABLE floats, FCU32Vec *keep,
                               float cb_x, float cb_y, float cb_w, float cb_h) {
    FCIlineVec items;
    fc_inline_state s;
    const fc_computed *pst;
    uint32_t i;
    memset(&items, 0, sizeof(items));
    memset(&s, 0, (uint32_t)sizeof(fc_inline_state));
    pst = style_at(c, box_get(c, parent)->node);
    for (i = 0; i < n; i++)
        collect_inline_box(c, run_ids[i], &items, 0);
    s.c = c;
    s.parent = parent;
    s.line = FC_NONE_ID;
    s.cx = cx;
    s.cw = cw;
    s.cur_y = cy;
    s.line_y = cy;
    s.line_h = st_line_height_px(pst);
    s.cur_x = cx;
    s.line_left = cx;
    s.line_right = cx + cw;
    s.min_line_h = st_line_height_px(pst);
    s.text_align = pst == (const fc_computed *)0 ? 0u : pst->text_align;
    s.floats = floats;
    s.keep = keep;
    s.cb_x = cb_x;
    s.cb_y = cb_y;
    s.cb_w = cb_w;
    s.cb_h = cb_h;
    s.stack_n = 0;

    for (i = 0; i < items.n; i++) {
        fc_iline *it = &items.v[i];
        if (it->type == FC_IT_TEXT) {
            inline_text_run(&s, it->box, it->text, it->len);
        } else if (it->type == FC_IT_OPEN) {
            const fc_box *ob = box_get(c, it->box);
            fc_inline_open *e;
            fc_box_id frag = FC_NONE_ID;
            float pad_l = 0.0f, pad_r = 0.0f, bor_l = 0.0f, bor_r = 0.0f;
            float mar_l = 0.0f, mar_r = 0.0f;
            if (ob != (const fc_box *)0) {
                pad_l = ob->padding[FC_EDGE_L];
                pad_r = ob->padding[FC_EDGE_R];
                bor_l = ob->border[FC_EDGE_L];
                bor_r = ob->border[FC_EDGE_R];
                mar_l = ob->margin[FC_EDGE_L];
                mar_r = ob->margin[FC_EDGE_R];
            }
            inline_ensure_line(&s);
            if (s.stack_n >= 64)
                continue;
            e = &s.stack[s.stack_n];
            memset(e, 0, sizeof(*e));
            e->orig = it->box;
            e->pad_l = pad_l;
            e->pad_r = pad_r;
            e->bor_l = bor_l;
            e->bor_r = bor_r;
            e->mar_l = mar_l;
            e->mar_r = mar_r;
            inline_make_frag(c, it->box, s.line, s.cur_x, s.line_y, &frag);
            e->frag = frag;
            e->start_x = s.cur_x;
            s.cur_x += e->mar_l + e->bor_l + e->pad_l;
            s.stack_n++;
        } else if (it->type == FC_IT_CLOSE) {
            if (s.stack_n > 0) {
                fc_inline_open *e = &s.stack[s.stack_n - 1];
                s.cur_x += e->bor_r + e->pad_r + e->mar_r;
                if (e->frag != FC_NONE_ID) {
                    fc_box *fb = box_mut(c, e->frag);
                    if (fb != (fc_box *)0) {
                        float w = s.cur_x - e->start_x;
                        if (w < 0.0f)
                            w = 0.0f;
                        fb->w = w;
                        fb->h = s.line_h;
                        fb->content_w = w;
                        fb->content_h = s.line_h;
                    }
                }
                s.stack_n--;
            }
        } else if (it->type == FC_IT_ATOM) {
            inline_atom(&s, it->box);
        } else if (it->type == FC_IT_BREAK) {
            inline_ensure_line(&s);
            inline_flush_line(&s);
        }
    }
    if (s.line != FC_NONE_ID)
        inline_flush_line(&s);
    /* detach the original inline/text boxes that were replaced by fragments */
    for (i = 0; i < n; i++) {
        fc_box *ob = box_mut(c, run_ids[i]);
        if (ob != (fc_box *)0 && ob->parent == parent) {
            ob->parent = FC_NONE_ID;
            ob->prev_sibling = FC_NONE_ID;
            ob->next_sibling = FC_NONE_ID;
        }
    }
    items.drop();
    return s.cur_y;
}

/* ------------------------------------------------------------------ */
/* block flow                                                         */
/* ------------------------------------------------------------------ */

static void layout_float_child(fc_lay_ctx *c, fc_box_id parent, fc_box_id child,
                               float cx, float cw, float cur_y,
                               FCFloatVec *floats, FCU32Vec *keep,
                               float cb_x, float cb_y, float cb_w, float cb_h,
                               float *left_cursor, float *right_cursor) {
    const fc_box *b = box_get(c, child);
    const fc_computed *st;
    float mar_l, mar_r, mar_t, mar_b, pad_lr, bor_lr;
    float inner_w;
    float outer_w;
    float origin_x;
    float origin_y = cur_y;
    int side;
    if (b == (const fc_box *)0)
        return;
    st = style_at(c, b->node);
    if (st == (const fc_computed *)0)
        return;
    side = st->float_mode == 2u ? 2 : 1;
    mar_l = fc_marg(st, FC_EDGE_L);
    mar_r = fc_marg(st, FC_EDGE_R);
    mar_t = fc_marg(st, FC_EDGE_T);
    mar_b = fc_marg(st, FC_EDGE_B);
    pad_lr = st->padding[FC_EDGE_L] + st->padding[FC_EDGE_R];
    bor_lr = st_border_edge(st, FC_EDGE_L) + st_border_edge(st, FC_EDGE_R);
    if (st->width >= 0.0f) {
        inner_w = st->width;
        if (st->box_sizing == 1u)
            inner_w = inner_w - pad_lr - bor_lr;
    } else {
        inner_w = estimate_max_content(c, child, 0);
        if (inner_w > cw)
            inner_w = cw;
    }
    if (inner_w < 0.0f)
        inner_w = 0.0f;
    outer_w = inner_w + pad_lr + bor_lr + mar_l + mar_r;
    if (side == 1) {
        if (*left_cursor + outer_w > cx + cw && *left_cursor > cx)
            *left_cursor = cx;
        origin_x = *left_cursor;
        *left_cursor += outer_w;
    } else {
        if (*right_cursor - outer_w < cx && *right_cursor < cx + cw)
            *right_cursor = cx + cw;
        origin_x = *right_cursor - outer_w;
        *right_cursor -= outer_w;
    }
    layout_box(c, child, origin_x, origin_y, cw, inner_w, -1.0f,
               (const FCFloatVec *)0, cb_x, cb_y, cb_w, cb_h);
    {
        const fc_box *nb = box_get(c, child);
        if (nb != (const fc_box *)0) {
            floats->push( origin_x, origin_y, outer_w, nb->h + mar_t + mar_b, side);
        }
    }
    keep->push( child);
}

static float layout_flow_compat(fc_lay_ctx *c, fc_box_id parent,
                                float cx, float cy, float cw, float def_h,
                                const FCFloatVec * CPLUS_NULLABLE inh_floats,
                                FCU32Vec *abs_list,
                                float cb_x, float cb_y, float cb_w, float cb_h) {
    uint32_t *kids;
    uint32_t nkids = 0u;
    uint32_t i;
    FCU32Vec keep;
    FCFloatVec floats;
    float cur_y = cy;
    float left_cursor = cx;
    float right_cursor = cx + cw;
    (void)def_h;
    memset(&keep, 0, sizeof(keep));
    memset(&floats, 0, sizeof(floats));
    if (inh_floats != (const FCFloatVec *)0) {
        for (i = 0; i < inh_floats->n; i++)
            floats.push( inh_floats->v[i].x, inh_floats->v[i].y,
                          inh_floats->v[i].w, inh_floats->v[i].h, inh_floats->v[i].side);
    }
    kids = snapshot_children(c, parent, &nkids);
    box_reset_children(c, parent);
    for (i = 0; i < nkids; i++) {
        fc_box_id child = kids[i];
        const fc_box *b = box_get(c, child);
        const fc_computed *st;
        if (b == (const fc_box *)0)
            continue;
        st = style_at(c, b->node);
        if (st != (const fc_computed *)0 && is_abs_position(st)) {
            if (abs_list != (FCU32Vec *)0)
                abs_list->push( child);
            continue;
        }
        if (b->kind == FC_BOX_FLOAT || (st != (const fc_computed *)0 && st->float_mode != 0u)) {
            layout_float_child(c, parent, child, cx, cw, cur_y, &floats, &keep,
                               cb_x, cb_y, cb_w, cb_h, &left_cursor, &right_cursor);
            continue;
        }
        layout_box(c, child, cx, cur_y, cw, -1.0f, -1.0f, &floats,
                   cb_x, cb_y, cb_w, cb_h);
        {
            const fc_box *nb = box_get(c, child);
            if (nb != (const fc_box *)0)
                cur_y = nb->y + nb->h + nb->margin[FC_EDGE_B];
        }
        keep.push( child);
    }
    box_reset_children(c, parent);
    for (i = 0; i < keep.n; i++)
        box_append(c, parent, keep.v[i]);
    if (kids != (uint32_t *)0)
        free(kids);
    keep.drop();
    floats.drop();
    return cur_y - cy;
}

static float layout_flow_children(fc_lay_ctx *c, fc_box_id parent,
                                  float cx, float cy, float cw, float def_h,
                                  const FCFloatVec * CPLUS_NULLABLE inh_floats,
                                  FCU32Vec *abs_list,
                                  float cb_x, float cb_y, float cb_w, float cb_h) {
    uint32_t *kids;
    uint32_t nkids = 0u;
    uint32_t i = 0u;
    FCU32Vec keep;
    FCFloatVec floats;
    float cur_y = cy;
    float left_cursor = cx;
    float right_cursor = cx + cw;
    if (g_fc_falco_compat) {
        const fc_box *pbx = box_get(c, parent);
        if (pbx != (const fc_box *)0 && pbx->kind != FC_BOX_INLINE &&
            pbx->kind != FC_BOX_INLINE_BLOCK) {
            return layout_flow_compat(c, parent, cx, cy, cw, def_h, inh_floats, abs_list,
                                      cb_x, cb_y, cb_w, cb_h);
        }
    }
    memset(&keep, 0, sizeof(keep));
    memset(&floats, 0, sizeof(floats));
    if (inh_floats != (const FCFloatVec *)0) {
        uint32_t fi;
        for (fi = 0; fi < inh_floats->n; fi++)
            floats.push( inh_floats->v[fi].x, inh_floats->v[fi].y,
                          inh_floats->v[fi].w, inh_floats->v[fi].h, inh_floats->v[fi].side);
    }
    kids = snapshot_children(c, parent, &nkids);
    box_reset_children(c, parent);
    while (i < nkids) {
        fc_box_id child = kids[i];
        const fc_box *b = box_get(c, child);
        const fc_computed *st;
        if (b == (const fc_box *)0) {
            i++;
            continue;
        }
        st = style_at(c, b->node);
        if (st != (const fc_computed *)0 && is_abs_position(st)) {
            if (abs_list != (FCU32Vec *)0)
                abs_list->push( child);
            i++;
            continue;
        }
        if (b->kind == FC_BOX_FLOAT || (st != (const fc_computed *)0 && st->float_mode != 0u)) {
            layout_float_child(c, parent, child, cx, cw, cur_y, &floats, &keep,
                               cb_x, cb_y, cb_w, cb_h, &left_cursor, &right_cursor);
            i++;
            continue;
        }
        if (is_inline_level(c, child)) {
            uint32_t start = i;
            uint32_t count = 0u;
            uint32_t *run;
            while (i < nkids) {
                const fc_box *rb = box_get(c, kids[i]);
                const fc_computed *rs;
                if (rb == (const fc_box *)0)
                    break;
                rs = style_at(c, rb->node);
                if (rs != (const fc_computed *)0 && is_abs_position(rs))
                    break;
                if (rb->kind == FC_BOX_FLOAT || (rs != (const fc_computed *)0 && rs->float_mode != 0u))
                    break;
                if (!is_inline_level(c, kids[i]))
                    break;
                count++;
                i++;
            }
            if (count > 0u) {
                uint32_t j;
                run = (uint32_t *)malloc(count * sizeof(uint32_t));
                if (run != (uint32_t *)0) {
                    for (j = 0; j < count; j++)
                        run[j] = kids[start + j];
                    cur_y = layout_inline_run(c, parent, run, count, cx, cur_y, cw,
                                              &floats, &keep, cb_x, cb_y, cb_w, cb_h);
                    free(run);
                }
            }
            left_cursor = cx;
            right_cursor = cx + cw;
            continue;
        }
        /* block-level normal flow child */
        if (st != (const fc_computed *)0 && st->clear != 0u)
            cur_y = floats_clear_y(&floats, st->clear, cur_y);
        layout_box(c, child, cx, cur_y, cw, -1.0f, -1.0f, &floats,
                   cb_x, cb_y, cb_w, cb_h);
        {
            const fc_box *nb = box_get(c, child);
            if (nb != (const fc_box *)0)
                cur_y = nb->y + nb->h + nb->margin[FC_EDGE_B];
        }
        keep.push( child);
        left_cursor = cx;
        right_cursor = cx + cw;
        i++;
    }
    /* reattach children in visual/document order */
    box_reset_children(c, parent);
    {
        uint32_t k;
        for (k = 0; k < keep.n; k++)
            box_append(c, parent, keep.v[k]);
    }
    if (kids != (uint32_t *)0)
        free(kids);
    keep.drop();
    floats.drop();
    return cur_y - cy;
}

/* ------------------------------------------------------------------ */
/* flex layout                                                        */
/* ------------------------------------------------------------------ */

typedef struct fc_flex_item {
    fc_box_id id;
    float inner_base;
    float overhead_main;
    float inner_final;
    float outer_final;
    float mar_l, mar_r, mar_t, mar_b;
    float pad_lr, pad_tb, bor_lr, bor_tb;
    uint32_t grow;
    int line;
    float pos;
} fc_flex_item;

typedef struct fc_flex_line {
    uint32_t start;
    uint32_t count;
    float cross;
    float y;
} fc_flex_line;

static float flex_intrinsic_height(const fc_lay_ctx *c, fc_box_id id) {
    const fc_box *b = box_get(c, id);
    const fc_computed *st;
    if (b == (const fc_box *)0)
        return 0.0f;
    st = style_at(c, b->node);
    if (b->kind == FC_BOX_TEXT)
        return st_line_height_px(st);
    return st_line_height_px(st);
}

static float falco_inline_text_width(const fc_lay_ctx *c, fc_box_id id, int depth) {
    const fc_box *b;
    float total = 0.0f;
    uint32_t child;
    if (depth > 32)
        return 0.0f;
    b = box_get(c, id);
    if (b == (const fc_box *)0)
        return 0.0f;
    if (b->kind == FC_BOX_TEXT) {
        const fc_computed *st = style_at(c, b->node);
        uint32_t len = 0u;
        const char *text = node_text_ptr(c, node_get(c, b->node), &len);
        return measure_text_n(text, len, st_font_size(st));
    }
    child = b->first_child;
    while (child != FC_NONE_ID && depth < 32) {
        const fc_box *cb = box_get(c, child);
        if (cb == (const fc_box *)0)
            break;
        total += falco_inline_text_width(c, child, depth + 1);
        child = cb->next_sibling;
    }
    return total;
}

static float falco_flex_basis(const fc_lay_ctx *c, fc_box_id id, int is_row) {
    const fc_box *b = box_get(c, id);
    const fc_computed *st;
    if (b == (const fc_box *)0)
        return 0.0f;
    st = style_at(c, b->node);
    if (st == (const fc_computed *)0)
        return 0.0f;
    if (st->flex_basis >= 0.0f)
        return st->flex_basis;
    if (is_row) {
        if (st->width >= 0.0f)
            return st->width;
        if (b->kind == FC_BOX_TEXT)
            return falco_inline_text_width(c, id, 0);
        if (b->kind == FC_BOX_INLINE || b->kind == FC_BOX_INLINE_BLOCK)
            return falco_inline_text_width(c, id, 0);
        return 0.0f;
    }
    if (st->height >= 0.0f)
        return st->height;
    return 0.0f;
}

static float layout_flex_compat(fc_lay_ctx *c, fc_box_id parent,
                                float cx, float cy, float cw, float def_h,
                                FCU32Vec *abs_list,
                                float cb_x, float cb_y, float cb_w, float cb_h) {
    const fc_box *pb = box_get(c, parent);
    const fc_computed *pst;
    uint32_t *kids;
    uint32_t nkids = 0u;
    FCU32Vec items;
    uint32_t n = 0u;
    uint32_t i;
    float *scratch;
    float *bases;
    float *sizes;
    float *grows;
    float *pos;
    uint32_t dir, justify, align;
    float gap;
    int is_row;
    float total_gap, total_base = 0.0f, free_space, total_grow = 0.0f;
    float container_inner_h;
    float max_bottom;
    (void)cb_x; (void)cb_y; (void)cb_w; (void)cb_h;
    memset(&items, 0, sizeof(items));
    if (pb == (const fc_box *)0)
        return 0.0f;
    pst = style_at(c, pb->node);
    if (pst == (const fc_computed *)0)
        return 0.0f;
    kids = snapshot_children(c, parent, &nkids);
    box_reset_children(c, parent);
    for (i = 0; i < nkids; i++) {
        const fc_box *cb = box_get(c, kids[i]);
        const fc_computed *cst = cb == (const fc_box *)0 ? (const fc_computed *)0 : style_at(c, cb->node);
        if (cst != (const fc_computed *)0 && is_abs_position(cst)) {
            if (abs_list != (FCU32Vec *)0)
                abs_list->push( kids[i]);
            continue;
        }
        items.push( kids[i]);
    }
    n = items.n;
    if (n == 0u) {
        if (kids != (uint32_t *)0) free(kids);
        return 0.0f;
    }
    dir = pst->flex_direction;
    justify = pst->justify_content;
    align = pst->align_items;
    gap = pst->gap > 0.0f ? pst->gap : 0.0f;
    is_row = (dir == 0u || dir == 1u);
    scratch = (float *)malloc(n * 4u * (uint32_t)sizeof(float));
    if (scratch == (float *)0) {
        if (kids != (uint32_t *)0) free(kids);
        items.drop();
        return 0.0f;
    }
    bases = scratch;
    sizes = scratch + n;
    grows = scratch + n * 2u;
    pos = scratch + n * 3u;
    for (i = 0; i < n; i++) {
        const fc_box *cb = box_get(c, items.v[i]);
        const fc_computed *cst = cb == (const fc_box *)0 ? (const fc_computed *)0 : style_at(c, cb->node);
        bases[i] = falco_flex_basis(c, items.v[i], is_row);
        grows[i] = cst == (const fc_computed *)0 ? 0.0f : (float)cst->flex_grow;
        sizes[i] = bases[i];
        pos[i] = 0.0f;
        total_base += bases[i];
        total_grow += grows[i];
    }
    total_gap = gap * (n > 1u ? (float)(n - 1u) : 0.0f);
    free_space = is_row ? cw - total_base - total_gap : 0.0f;
    if (is_row && free_space > 0.0f && total_grow > 0.0f) {
        for (i = 0; i < n; i++)
            sizes[i] += free_space * (grows[i] / total_grow);
    }
    {
        float current = 0.0f;
        if (justify == 1u) { /* flex-end */
            float total = 0.0f;
            for (i = 0; i < n; i++) total += sizes[i];
            total += total_gap;
            current = is_row ? cw - total : 0.0f;
        } else if (justify == 2u) { /* center */
            float total = 0.0f;
            for (i = 0; i < n; i++) total += sizes[i];
            total += total_gap;
            current = is_row ? (cw - total) * 0.5f : 0.0f;
        } else if (justify == 3u && is_row && n > 1u) { /* space-between */
            float total = 0.0f;
            for (i = 0; i < n; i++) total += sizes[i];
            current = 0.0f;
            for (i = 0; i < n; i++) {
                pos[i] = current;
                current += sizes[i] + ((cw - total) / (float)(n - 1u));
            }
        } else if (justify == 4u || justify == 5u) { /* space-around/evenly */
            float total = 0.0f;
            float space;
            for (i = 0; i < n; i++) total += sizes[i];
            space = is_row ? (cw - total) / (float)n : 0.0f;
            current = space * 0.5f;
            for (i = 0; i < n; i++) {
                pos[i] = current;
                current += sizes[i] + space;
            }
        }
        if (!(justify == 3u && is_row && n > 1u) && !(justify == 4u || justify == 5u)) {
            for (i = 0; i < n; i++) {
                pos[i] = current;
                current += sizes[i] + gap;
            }
        }
    }
    container_inner_h = def_h >= 0.0f ? def_h : 0.0f;
    for (i = 0; i < n; i++) {
        fc_box_id cid = items.v[i];
        layout_box(c, cid, cx, cy, is_row ? sizes[i] : cw, -1.0f, -1.0f,
                   (const FCFloatVec *)0, cb_x, cb_y, cb_w, cb_h);
        {
            fc_box *mb = box_mut(c, cid);
            if (mb == (fc_box *)0)
                continue;
            if (is_row) {
                float cross_size;
                float ty;
                mb->w = sizes[i];
                cross_size = container_inner_h > mb->h ? container_inner_h : mb->h;
                if (align == 2u) { /* center */
                    ty = cy + (cross_size - mb->h) * 0.5f;
                } else if (align == 3u) { /* flex-end */
                    ty = cy + cross_size - mb->h;
                } else {
                    ty = cy;
                    if (align == 0u && container_inner_h > 0.0f) {
                        mb->h = container_inner_h;
                        mb->content_h = container_inner_h - mb->padding[FC_EDGE_T] -
                                        mb->padding[FC_EDGE_B] - mb->border[FC_EDGE_T] -
                                        mb->border[FC_EDGE_B];
                        if (mb->content_h < 0.0f) mb->content_h = 0.0f;
                    }
                }
                shift_subtree(c, cid, cx + pos[i] - mb->x, ty - mb->y);
            } else {
                float tx;
                float ty = cy + pos[i];
                if (sizes[i] > 0.0f)
                    mb->h = sizes[i];
                if (align == 2u)
                    tx = cx + (cw - mb->w) * 0.5f;
                else if (align == 3u)
                    tx = cx + cw - mb->w;
                else {
                    tx = cx;
                    if (align == 0u)
                        mb->w = cw;
                }
                shift_subtree(c, cid, tx - mb->x, ty - mb->y);
            }
        }
    }
    max_bottom = cy;
    for (i = 0; i < n; i++) {
        const fc_box *nb = box_get(c, items.v[i]);
        box_append(c, parent, items.v[i]);
        if (nb != (const fc_box *)0) {
            float bot = nb->y + nb->h;
            if (bot > max_bottom)
                max_bottom = bot;
        }
    }
    if (kids != (uint32_t *)0) free(kids);
    free(scratch);
    items.drop();
    return max_bottom - cy;
}

static float layout_flex_children(fc_lay_ctx *c, fc_box_id parent,
                                  float cx, float cy, float cw, float def_h,
                                  FCU32Vec *abs_list,
                                  float cb_x, float cb_y, float cb_w, float cb_h) {
    const fc_box *pb = box_get(c, parent);
    const fc_computed *pst;
    uint32_t *kids;
    uint32_t nkids = 0u;
    fc_flex_item *items;
    uint32_t n = 0u;
    uint32_t i;
    uint32_t dir, justify, align, wrap;
    float gap;
    int is_row;
    fc_flex_line *lines;
    uint32_t nlines = 0u;
    float cur_y;
    if (pb == (const fc_box *)0)
        return 0.0f;
    if (g_fc_falco_compat)
        return layout_flex_compat(c, parent, cx, cy, cw, def_h, abs_list, cb_x, cb_y, cb_w, cb_h);
    pst = style_at(c, pb->node);
    if (pst == (const fc_computed *)0)
        return 0.0f;
    kids = snapshot_children(c, parent, &nkids);
    box_reset_children(c, parent);
    items = (fc_flex_item *)malloc((nkids == 0u ? 1u : nkids) * sizeof(fc_flex_item));
    if (items == (fc_flex_item *)0) {
        if (kids != (uint32_t *)0) free(kids);
        return 0.0f;
    }
    lines = (fc_flex_line *)malloc((nkids + 2u) * sizeof(fc_flex_line));
    if (lines == (fc_flex_line *)0) {
        free(items);
        if (kids != (uint32_t *)0) free(kids);
        return 0.0f;
    }
    for (i = 0; i < nkids; i++) {
        fc_box_id cid = kids[i];
        const fc_box *cb = box_get(c, cid);
        const fc_computed *cst;
        fc_flex_item *it;
        if (cb == (const fc_box *)0)
            continue;
        cst = style_at(c, cb->node);
        if (cst != (const fc_computed *)0 && is_abs_position(cst)) {
            if (abs_list != (FCU32Vec *)0)
                abs_list->push( cid);
            continue;
        }
        it = &items[n];
        memset(it, 0, sizeof(*it));
        it->id = cid;
        it->mar_l = cst == (const fc_computed *)0 ? 0.0f : fc_marg(cst, FC_EDGE_L);
        it->mar_r = cst == (const fc_computed *)0 ? 0.0f : fc_marg(cst, FC_EDGE_R);
        it->mar_t = cst == (const fc_computed *)0 ? 0.0f : fc_marg(cst, FC_EDGE_T);
        it->mar_b = cst == (const fc_computed *)0 ? 0.0f : fc_marg(cst, FC_EDGE_B);
        it->pad_lr = cst == (const fc_computed *)0 ? 0.0f : cst->padding[FC_EDGE_L] + cst->padding[FC_EDGE_R];
        it->pad_tb = cst == (const fc_computed *)0 ? 0.0f : cst->padding[FC_EDGE_T] + cst->padding[FC_EDGE_B];
        it->bor_lr = cst == (const fc_computed *)0 ? 0.0f : st_border_edge(cst, FC_EDGE_L) + st_border_edge(cst, FC_EDGE_R);
        it->bor_tb = cst == (const fc_computed *)0 ? 0.0f : st_border_edge(cst, FC_EDGE_T) + st_border_edge(cst, FC_EDGE_B);
        it->grow = cst == (const fc_computed *)0 ? 0u : cst->flex_grow;
        n++;
    }
    dir = pst->flex_direction;
    justify = pst->justify_content;
    align = pst->align_items;
    wrap = pst->flex_wrap;
    gap = pst->gap > 0.0f ? pst->gap : 0.0f;
    is_row = (dir == 0u || dir == 1u);
    cur_y = cy;

    if (is_row) {
        float avail_main = cw;
        for (i = 0; i < n; i++) {
            fc_flex_item *it = &items[i];
            const fc_box *cb = box_get(c, it->id);
            const fc_computed *cst = style_at(c, cb->node);
            float basis = -1.0f;
            if (cst == (const fc_computed *)0) {
                it->inner_base = 0.0f;
            } else if (cst->flex_basis >= 0.0f) {
                basis = cst->flex_basis;
                if (cst->box_sizing == 1u)
                    basis = basis - it->pad_lr - it->bor_lr;
                it->inner_base = basis < 0.0f ? 0.0f : basis;
            } else if (cst->width >= 0.0f) {
                float w = cst->width;
                if (cst->box_sizing == 1u)
                    w = w - it->pad_lr - it->bor_lr;
                it->inner_base = w < 0.0f ? 0.0f : w;
            } else if (cb->kind == FC_BOX_REPLACED) {
                it->inner_base = natural_width(c, node_get(c, cb->node));
            } else {
                it->inner_base = estimate_max_content(c, it->id, 0);
            }
            it->overhead_main = it->pad_lr + it->bor_lr + it->mar_l + it->mar_r;
            it->outer_final = it->inner_base + it->overhead_main;
        }
        /* split into flex lines */
        {
            float line_used = 0.0f;
            uint32_t line_start = 0u;
            uint32_t line_indices_count = 0u;
            (void)line_indices_count;
            for (i = 0; i < n; i++) {
                float add = items[i].outer_final + (i > line_start ? gap : 0.0f);
                if (wrap != FC_FLEX_NOWRAP && i > line_start && line_used + add > avail_main + 0.001f) {
                    lines[nlines].start = line_start;
                    lines[nlines].count = i - line_start;
                    lines[nlines].cross = 0.0f;
                    lines[nlines].y = 0.0f;
                    nlines++;
                    line_start = i;
                    line_used = 0.0f;
                    add = items[i].outer_final;
                }
                line_used += add;
                items[i].line = (int)nlines;
            }
            if (n > line_start) {
                lines[nlines].start = line_start;
                lines[nlines].count = n - line_start;
                lines[nlines].cross = 0.0f;
                lines[nlines].y = 0.0f;
                nlines++;
            }
            if (n == 0u) {
                nlines = 0u;
            }
        }
        /* distribute main-axis sizes per line */
        for (i = 0; i < nlines; i++) {
            fc_flex_line *ln = &lines[i];
            uint32_t k;
            float used = 0.0f;
            float grow_total = 0.0f;
            float free_space;
            float gap_total = gap * (ln->count > 1u ? (float)(ln->count - 1u) : 0.0f);
            for (k = 0; k < ln->count; k++) {
                fc_flex_item *it = &items[ln->start + k];
                used += it->inner_base + it->overhead_main;
                grow_total += (float)it->grow;
            }
            free_space = avail_main - used - gap_total;
            if (free_space > 0.0f && grow_total > 0.0f) {
                for (k = 0; k < ln->count; k++) {
                    fc_flex_item *it = &items[ln->start + k];
                    it->inner_final = it->inner_base + free_space * ((float)it->grow / grow_total);
                }
            } else if (free_space < 0.0f && used > 0.0f) {
                float shrink_total = 0.0f;
                for (k = 0; k < ln->count; k++) {
                    fc_flex_item *it = &items[ln->start + k];
                    if (it->inner_base > 0.0f)
                        shrink_total += it->inner_base;
                }
                if (shrink_total > 0.0f) {
                    float factor = (used - free_space * -1.0f - gap_total);
                    (void)factor;
                    for (k = 0; k < ln->count; k++) {
                        fc_flex_item *it = &items[ln->start + k];
                        float cut = (-free_space) * (it->inner_base / (shrink_total + 0.0001f));
                        if (cut > it->inner_base)
                            cut = it->inner_base;
                        it->inner_final = it->inner_base - cut;
                    }
                } else {
                    for (k = 0; k < ln->count; k++)
                        items[ln->start + k].inner_final = items[ln->start + k].inner_base;
                }
            } else {
                for (k = 0; k < ln->count; k++)
                    items[ln->start + k].inner_final = items[ln->start + k].inner_base;
            }
            for (k = 0; k < ln->count; k++) {
                fc_flex_item *it = &items[ln->start + k];
                if (it->inner_final < 0.0f)
                    it->inner_final = 0.0f;
                it->outer_final = it->inner_final + it->overhead_main;
            }
        }
        /* place items line by line */
        for (i = 0; i < nlines; i++) {
            fc_flex_line *ln = &lines[i];
            uint32_t k;
            float sum_outer = 0.0f;
            float free_line;
            float start = 0.0f;
            float spacing = gap;
            float cursor;
            float line_top = cur_y;
            float max_cross = 0.0f;
            float gap_total = gap * (ln->count > 1u ? (float)(ln->count - 1u) : 0.0f);
            for (k = 0; k < ln->count; k++)
                sum_outer += items[ln->start + k].outer_final;
            free_line = avail_main - sum_outer - gap_total;
            if (free_line < 0.0f)
                free_line = 0.0f;
            if (justify == FC_JUSTIFY_END) {
                start = free_line;
            } else if (justify == FC_JUSTIFY_CENTER) {
                start = free_line * 0.5f;
            } else if (justify == FC_JUSTIFY_BETWEEN) {
                if (ln->count > 1u)
                    spacing = gap + free_line / (float)(ln->count - 1u);
            } else if (justify == FC_JUSTIFY_AROUND) {
                float slot = free_line / (float)(ln->count > 0u ? ln->count : 1u);
                start = slot * 0.5f;
                spacing = gap + slot;
            } else if (justify == FC_JUSTIFY_EVENLY) {
                float slot = free_line / (float)(ln->count + 1u);
                start = slot;
                spacing = gap + slot;
            }
            cursor = start;
            for (k = 0; k < ln->count; k++) {
                fc_flex_item *it = &items[ln->start + k];
                float pos = cursor;
                if (dir == 1u)
                    pos = avail_main - cursor - it->outer_final;
                it->pos = pos;
                cursor += it->outer_final + spacing;
                layout_box(c, it->id, cx + pos, line_top, it->inner_final + 0.01f,
                           it->inner_final, -1.0f, (const FCFloatVec *)0,
                           cb_x, cb_y, cb_w, cb_h);
                {
                    const fc_box *nb = box_get(c, it->id);
                    if (nb != (const fc_box *)0) {
                        float oh = nb->h + it->mar_t + it->mar_b;
                        if (oh > max_cross)
                            max_cross = oh;
                    }
                }
            }
            if (def_h >= 0.0f && nlines == 1u && def_h > max_cross)
                max_cross = def_h;
            ln->cross = max_cross;
            ln->y = line_top;
            for (k = 0; k < ln->count; k++) {
                fc_flex_item *it = &items[ln->start + k];
                const fc_box *nb = box_get(c, it->id);
                const fc_computed *cst;
                float outer_h, offset;
                if (nb == (const fc_box *)0)
                    continue;
                cst = style_at(c, nb->node);
                outer_h = nb->h + it->mar_t + it->mar_b;
                offset = 0.0f;
                if (align == FC_ALIGN_CENTER)
                    offset = (max_cross - outer_h) * 0.5f;
                else if (align == FC_ALIGN_END)
                    offset = max_cross - outer_h;
                if (align == FC_ALIGN_STRETCH && cst != (const fc_computed *)0 && cst->height < 0.0f) {
                    float new_bh = max_cross - it->mar_t - it->mar_b;
                    if (new_bh > nb->h) {
                        fc_box *mb = box_mut(c, it->id);
                        if (mb != (fc_box *)0) {
                            float inner_h = new_bh - it->pad_tb - it->bor_tb;
                            if (inner_h < 0.0f) inner_h = 0.0f;
                            mb->h = new_bh;
                            mb->content_h = inner_h;
                        }
                    }
                }
                if (offset != 0.0f)
                    shift_subtree(c, it->id, 0.0f, offset);
            }
            cur_y = line_top + max_cross + gap;
        }
        if (nlines > 0u)
            cur_y -= gap;
    } else {
        /* column / column-reverse */
        float avail_main = def_h;
        float total = 0.0f;
        float grow_total = 0.0f;
        float cursor = 0.0f;
        for (i = 0; i < n; i++) {
            fc_flex_item *it = &items[i];
            const fc_box *cb = box_get(c, it->id);
            const fc_computed *cst = style_at(c, cb->node);
            float force_w = -1.0f;
            if (cst != (const fc_computed *)0 && cst->height < 0.0f && cst->flex_basis < 0.0f) {
                /* natural height computed by a zero-width layout pass below */
            }
            if (cst != (const fc_computed *)0 && cst->width < 0.0f &&
                (align == FC_ALIGN_START || align == FC_ALIGN_CENTER || align == FC_ALIGN_END)) {
                force_w = estimate_max_content(c, it->id, 0);
                force_w = resolve_inner_width(c, cst, it->id, cw, force_w);
            }
            layout_box(c, it->id, 0.0f, 0.0f, cw, force_w, -1.0f,
                       (const FCFloatVec *)0, cb_x, cb_y, cb_w, cb_h);
            {
                const fc_box *nb = box_get(c, it->id);
                float outer_h = nb == (const fc_box *)0 ? 0.0f : nb->h + it->mar_t + it->mar_b;
                if (cst != (const fc_computed *)0 && cst->flex_basis >= 0.0f) {
                    float basis = cst->flex_basis;
                    if (cst->box_sizing == 1u)
                        basis = basis - it->pad_tb - it->bor_tb;
                    if (basis > 0.0f)
                        outer_h = basis + it->pad_tb + it->bor_tb + it->mar_t + it->mar_b;
                }
                it->outer_final = outer_h;
                total += outer_h + (i > 0u ? gap : 0.0f);
                grow_total += (float)it->grow;
            }
        }
        if (avail_main >= 0.0f && grow_total > 0.0f && avail_main > total) {
            float free_space = avail_main - total;
            for (i = 0; i < n; i++) {
                fc_flex_item *it = &items[i];
                if (it->grow > 0u && n > 0u) {
                    float add = free_space * ((float)it->grow / grow_total);
                    fc_box *mb = box_mut(c, it->id);
                    if (mb != (fc_box *)0) {
                        mb->h += add;
                        mb->content_h += add;
                    }
                    total += add;
                }
            }
        }
        {
            float free_main = (avail_main >= 0.0f ? avail_main : total) - total;
            float start_offset = 0.0f;
            float spacing = gap;
            if (free_main > 0.0f) {
                if (justify == FC_JUSTIFY_END)
                    start_offset = free_main;
                else if (justify == FC_JUSTIFY_CENTER)
                    start_offset = free_main * 0.5f;
                else if (justify == FC_JUSTIFY_BETWEEN && n > 1u)
                    spacing = gap + free_main / (float)(n - 1u);
                else if (justify == FC_JUSTIFY_AROUND) {
                    float slot = free_main / (float)n;
                    start_offset = slot * 0.5f;
                    spacing = gap + slot;
                } else if (justify == FC_JUSTIFY_EVENLY) {
                    float slot = free_main / (float)(n + 1u);
                    start_offset = slot;
                    spacing = gap + slot;
                }
            }
            cursor = start_offset;
            for (i = 0; i < n; i++) {
                fc_flex_item *it = &items[i];
                const fc_box *nb = box_get(c, it->id);
                const fc_computed *cst = nb == (const fc_box *)0 ? (const fc_computed *)0 : style_at(c, nb->node);
                float outer_w = nb == (const fc_box *)0 ? 0.0f : nb->w + it->mar_l + it->mar_r;
                float x_pos = 0.0f;
                float y_pos = cursor;
                if (dir == 3u)
                    y_pos = (avail_main >= 0.0f ? avail_main : total) - cursor - it->outer_final;
                if (align == FC_ALIGN_CENTER)
                    x_pos = (cw - outer_w) * 0.5f;
                else if (align == FC_ALIGN_END)
                    x_pos = cw - outer_w;
                if (nb != (const fc_box *)0) {
                    /* currently laid out with margin box at (0,0) */
                    shift_subtree(c, it->id, cx + x_pos, cy + y_pos);
                }
                if (cst != (const fc_computed *)0 && align == FC_ALIGN_STRETCH && cst->width < 0.0f) {
                    /* already laid out with auto width filling cw */
                }
                cursor += it->outer_final + spacing;
            }
        }
        cur_y = cy + total;
    }
    /* attach items in original order */
    {
        uint32_t k;
        for (k = 0; k < n; k++)
            box_append(c, parent, items[k].id);
    }
    if (kids != (uint32_t *)0)
        free(kids);
    free(items);
    free(lines);
    return cur_y - cy;
}

/* ------------------------------------------------------------------ */
/* grid layout                                                        */
/* ------------------------------------------------------------------ */

typedef struct fc_track {
    int type; /* 0 fr, 1 px, 2 pct, 3 auto */
    float value;
} fc_track;

class FCTrackVec {
    fc_track *v;
    uint32_t n;
    uint32_t cap;

    FCTrackVec(void) {
        this->v = (fc_track *)0;
        this->n = 0u;
        this->cap = 0u;
    }

    void push(int type, float value) {
        if (this->n >= this->cap) {
            uint32_t ncap = this->cap == 0 ? 8u : this->cap * 2u;
            fc_track *nv = (fc_track *)fc_layout_mem_realloc(this->v, ncap * sizeof(fc_track));
            if (nv == (fc_track *)0)
                return;
            this->v = nv;
            this->cap = ncap;
        }
        this->v[this->n].type = type;
        this->v[this->n].value = value;
        this->n++;
    }

    void drop(void) {
        if (this->v != (fc_track *)0)
            fc_layout_mem_free(this->v);
        this->v = (fc_track *)0;
        this->n = 0u;
        this->cap = 0u;
    }
};


static int parse_single_track(const char *tok, uint32_t len, fc_track *out) {
    char buf[64];
    char *end;
    double v;
    char *p;
    if (len >= sizeof(buf))
        len = (uint32_t)sizeof(buf) - 1u;
    memcpy(buf, tok, len);
    buf[len] = '\0';
    p = buf;
    while (*p == ' ')
        p++;
    if (p[0] == '\0')
        return 0;
    if (strcmp(p, "auto") == 0 || strcmp(p, "min-content") == 0 || strcmp(p, "max-content") == 0) {
        out->type = 3;
        out->value = 0.0f;
        return 1;
    }
    if (strncmp(p, "minmax(", 7) == 0) {
        char *comma = strchr(p, ',');
        if (comma != (char *)0) {
            *comma = '\0';
            return parse_single_track(p + 7, (uint32_t)strlen(p + 7), out);
        }
        out->type = 3;
        out->value = 0.0f;
        return 1;
    }
    end = p;
    v = strtod(p, &end);
    if (end == p) {
        out->type = 3;
        out->value = 0.0f;
        return 1;
    }
    while (*end == ' ')
        end++;
    if (strcmp(end, "fr") == 0) {
        out->type = 0;
        out->value = (float)v;
    } else if (strcmp(end, "%") == 0) {
        out->type = 2;
        out->value = (float)v;
    } else {
        out->type = 1;
        out->value = (float)v;
    }
    return 1;
}

static void parse_tracks_range(const char *s, uint32_t len, uint32_t *pos, FCTrackVec *out, int depth) {
    uint32_t i = *pos;
    if (depth > 8)
        return;
    while (i < len) {
        uint32_t start;
        while (i < len && (s[i] == ' ' || s[i] == '\t' || s[i] == ',' || s[i] == '\n'))
            i++;
        if (i >= len)
            break;
        if (s[i] == ')')
            break;
        if (i + 7u <= len && strncmp(s + i, "repeat(", 7) == 0) {
            uint32_t j = i + 7u;
            int count = 0;
            uint32_t inner_start;
            FCTrackVec inner;
            int rep;
            memset(&inner, 0, sizeof(inner));
            while (j < len && (s[j] == ' ' || s[j] == '\t'))
                j++;
            while (j < len && s[j] >= '0' && s[j] <= '9') {
                count = count * 10 + (s[j] - '0');
                j++;
            }
            while (j < len && (s[j] == ' ' || s[j] == '\t'))
                j++;
            if (j < len && s[j] == ',')
                j++;
            inner_start = j;
            parse_tracks_range(s, len, &inner_start, &inner, depth + 1);
            j = inner_start;
            if (j < len && s[j] == ')')
                j++;
            if (count <= 0)
                count = 1;
            if (count > 64)
                count = 64;
            for (rep = 0; rep < count; rep++) {
                uint32_t k;
                for (k = 0; k < inner.n; k++)
                    out->push( inner.v[k].type, inner.v[k].value);
            }
            inner.drop();
            i = j;
            continue;
        }
        start = i;
        while (i < len && s[i] != ' ' && s[i] != '\t' && s[i] != ',' && s[i] != '\n' && s[i] != ')')
            i++;
        if (i > start) {
            fc_track tr;
            if (parse_single_track(s + start, i - start, &tr))
                out->push( tr.type, tr.value);
        }
    }
    *pos = i;
    if (i < len && s[i] == ')')
        *pos = i + 1u;
}

static void parse_tracks(const char *s, FCTrackVec *out) {
    uint32_t pos = 0u;
    if (s == (const char *)0 || s[0] == '\0')
        return;
    parse_tracks_range(s, (uint32_t)strlen(s), &pos, out, 0);
}

static int falco_parse_tokens(const char *s, FCTrackVec *out) {
    uint32_t len, i = 0u;
    if (s == (const char *)0 || s[0] == '\0')
        return 0;
    if (strstr(s, "repeat(") != (const char *)0)
        return 0;
    len = (uint32_t)strlen(s);
    while (i < len) {
        uint32_t start;
        uint32_t j;
        char buf[64];
        uint32_t blen;
        fc_track tr;
        while (i < len && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r'))
            i++;
        if (i >= len)
            break;
        start = i;
        while (i < len && s[i] != ' ' && s[i] != '\t' && s[i] != '\n' && s[i] != '\r')
            i++;
        blen = i - start;
        if (blen >= sizeof(buf))
            blen = (uint32_t)sizeof(buf) - 1u;
        memcpy(buf, s + start, blen);
        buf[blen] = '\0';
        tr.type = 3;
        tr.value = 0.0f;
        if (blen >= 2u && strcmp(buf + blen - 2u, "fr") == 0) {
            tr.type = 0;
            tr.value = (float)strtod(buf, (char **)0);
        } else if (blen >= 2u && strcmp(buf + blen - 2u, "px") == 0) {
            tr.type = 1;
            tr.value = (float)strtod(buf, (char **)0);
        } else if (blen >= 1u && buf[blen - 1u] == '%') {
            tr.type = 2;
            tr.value = (float)strtod(buf, (char **)0);
        } else if (strcmp(buf, "auto") == 0 || strcmp(buf, "min-content") == 0 ||
                   strcmp(buf, "max-content") == 0) {
            tr.type = 3;
            tr.value = 0.0f;
        } else {
            char * CPLUS_NULLABLE end = (char *)0;
            double v = strtod(buf, &end);
            if (end != (char *)0 && *end == '\0' && end != buf) {
                tr.type = 1;
                tr.value = (float)v;
            }
        }
        (void)j;
        out->push( tr.type, tr.value);
    }
    return out->n > 0u;
}

static float layout_grid_compat(fc_lay_ctx *c, fc_box_id parent,
                                float cx, float cy, float cw, float def_h,
                                FCU32Vec *abs_list,
                                float cb_x, float cb_y, float cb_w, float cb_h) {
    const fc_box *pb = box_get(c, parent);
    const fc_computed *pst;
    uint32_t *kids;
    uint32_t nkids = 0u;
    FCU32Vec items;
    FCTrackVec cols;
    uint32_t n = 0u;
    uint32_t i;
    float gap;
    float *col_w;
    float *row_h;
    uint32_t ncols, nrows;
    float gap_total, avail_cols, total_fr = 0.0f, fr_space, used = 0.0f;
    uint32_t auto_count = 0u;
    float cur_y;
    FCIntern *t;
    const char *raw;
    (void)def_h; (void)cb_x; (void)cb_y; (void)cb_w; (void)cb_h;
    memset(&items, 0, sizeof(items));
    memset(&cols, 0, sizeof(cols));
    if (pb == (const fc_box *)0)
        return 0.0f;
    pst = style_at(c, pb->node);
    if (pst == (const fc_computed *)0)
        return 0.0f;
    gap = pst->gap > 0.0f ? pst->gap : 0.0f;
    kids = snapshot_children(c, parent, &nkids);
    box_reset_children(c, parent);
    for (i = 0; i < nkids; i++) {
        const fc_box *cb = box_get(c, kids[i]);
        const fc_computed *cst = cb == (const fc_box *)0 ? (const fc_computed *)0 : style_at(c, cb->node);
        if (cst != (const fc_computed *)0 && is_abs_position(cst)) {
            if (abs_list != (FCU32Vec *)0)
                abs_list->push( kids[i]);
            continue;
        }
        items.push( kids[i]);
    }
    n = items.n;
    t = ctx_intern(c);
    raw = t == (FCIntern *)0 ? "" : t->str( pst->grid_columns_id);
    if (!falco_parse_tokens(raw, &cols)) {
        /* no template columns: stack all items vertically (Falco path) */
        cur_y = cy;
        for (i = 0; i < n; i++) {
            layout_box(c, items.v[i], cx, cur_y, cw, -1.0f, -1.0f,
                       (const FCFloatVec *)0, cb_x, cb_y, cb_w, cb_h);
            {
                const fc_box *nb = box_get(c, items.v[i]);
                if (nb != (const fc_box *)0)
                    cur_y = nb->y + nb->h + gap;
            }
            box_append(c, parent, items.v[i]);
        }
        if (n > 0u)
            cur_y -= gap;
        if (kids != (uint32_t *)0) free(kids);
        items.drop();
        cols.drop();
        return cur_y - cy;
    }
    ncols = cols.n;
    gap_total = gap * (ncols > 1u ? (float)(ncols - 1u) : 0.0f);
    avail_cols = cw - gap_total;
    if (avail_cols < 0.0f)
        avail_cols = 0.0f;
    col_w = (float *)malloc((ncols == 0u ? 1u : ncols) * sizeof(float));
    if (col_w == (float *)0) {
        if (kids != (uint32_t *)0) free(kids);
        items.drop();
        cols.drop();
        return 0.0f;
    }
    for (i = 0; i < ncols; i++)
        if (cols.v[i].type == 0)
            total_fr += cols.v[i].value;
    fr_space = total_fr > 0.0f ? avail_cols : 0.0f;
    for (i = 0; i < ncols; i++) {
        if (cols.v[i].type == 0)
            col_w[i] = fr_space * (cols.v[i].value / (total_fr > 0.0f ? total_fr : 1.0f));
        else if (cols.v[i].type == 1)
            col_w[i] = cols.v[i].value;
        else if (cols.v[i].type == 2)
            col_w[i] = avail_cols * cols.v[i].value / 100.0f;
        else {
            col_w[i] = 0.0f;
            auto_count++;
        }
        used += col_w[i];
    }
    if (auto_count > 0u) {
        float share = (avail_cols - used) > 0.0f ? (avail_cols - used) / (float)auto_count : 0.0f;
        for (i = 0; i < ncols; i++)
            if (cols.v[i].type == 3)
                col_w[i] = share;
    }
    nrows = (n + ncols - 1u) / ncols;
    if (n == 0u)
        nrows = 0u;
    row_h = (float *)malloc((nrows == 0u ? 1u : nrows) * sizeof(float));
    if (row_h == (float *)0) {
        free(col_w);
        if (kids != (uint32_t *)0) free(kids);
        items.drop();
        cols.drop();
        return 0.0f;
    }
    for (i = 0; i < nrows; i++)
        row_h[i] = 0.0f;
    for (i = 0; i < n; i++) {
        uint32_t col = i % ncols;
        uint32_t row = i / ncols;
        float cell_x = cx;
        uint32_t cc;
        for (cc = 0; cc < col; cc++)
            cell_x += col_w[cc] + gap;
        layout_box(c, items.v[i], cell_x, cy, col_w[col], -1.0f, -1.0f,
                   (const FCFloatVec *)0, cb_x, cb_y, cb_w, cb_h);
        {
            const fc_box *nb = box_get(c, items.v[i]);
            float hh = nb == (const fc_box *)0 ? 0.0f : nb->h;
            if (hh > row_h[row])
                row_h[row] = hh;
        }
    }
    cur_y = cy;
    for (i = 0; i < nrows; i++) {
        uint32_t row_item;
        for (row_item = i * ncols; row_item < n && row_item < (i + 1u) * ncols; row_item++) {
            const fc_box *nb = box_get(c, items.v[row_item]);
            if (nb != (const fc_box *)0 && nb->y != cur_y)
                shift_subtree(c, items.v[row_item], 0.0f, cur_y - nb->y);
        }
        cur_y += row_h[i];
        if (i + 1u < nrows)
            cur_y += gap;
    }
    for (i = 0; i < n; i++)
        box_append(c, parent, items.v[i]);
    if (kids != (uint32_t *)0) free(kids);
    free(col_w);
    free(row_h);
    items.drop();
    cols.drop();
    return cur_y - cy;
}

static float layout_grid_children(fc_lay_ctx *c, fc_box_id parent,
                                  float cx, float cy, float cw, float def_h,
                                  FCU32Vec *abs_list,
                                  float cb_x, float cb_y, float cb_w, float cb_h) {
    const fc_box *pb = box_get(c, parent);
    const fc_computed *pst;
    uint32_t *kids;
    uint32_t nkids = 0u;
    FCU32Vec items;
    FCTrackVec cols;
    FCTrackVec rows;
    uint32_t n = 0u;
    uint32_t i;
    float gap;
    float *col_w;
    float *row_h;
    uint32_t ncols, nrows;
    float gap_total;
    float fixed_sum = 0.0f;
    float fr_total = 0.0f;
    uint32_t auto_count = 0u;
    float avail_cols;
    float remaining;
    float cur_y = cy;
    float delete_gap = 0.0f;
    (void)def_h;
    memset(&items, 0, sizeof(items));
    memset(&cols, 0, sizeof(cols));
    memset(&rows, 0, sizeof(rows));
    if (pb == (const fc_box *)0)
        return 0.0f;
    pst = style_at(c, pb->node);
    if (pst == (const fc_computed *)0)
        return 0.0f;
    if (g_fc_falco_compat)
        return layout_grid_compat(c, parent, cx, cy, cw, def_h, abs_list, cb_x, cb_y, cb_w, cb_h);
    gap = pst->gap > 0.0f ? pst->gap : 0.0f;
    {
        FCIntern *t = ctx_intern(c);
        const char *cs = t == (FCIntern *)0 ? "" : t->str( pst->grid_columns_id);
        const char *rs = t == (FCIntern *)0 ? "" : t->str( pst->grid_rows_id);
        parse_tracks(cs, &cols);
        parse_tracks(rs, &rows);
    }
    kids = snapshot_children(c, parent, &nkids);
    box_reset_children(c, parent);
    for (i = 0; i < nkids; i++) {
        const fc_box *cb = box_get(c, kids[i]);
        const fc_computed *cst = cb == (const fc_box *)0 ? (const fc_computed *)0 : style_at(c, cb->node);
        if (cst != (const fc_computed *)0 && is_abs_position(cst)) {
            if (abs_list != (FCU32Vec *)0)
                abs_list->push( kids[i]);
            continue;
        }
        items.push( kids[i]);
    }
    n = items.n;
    if (cols.n == 0u) {
        /* auto vertical stack */
        cur_y = layout_flow_children(c, parent, cx, cy, cw, def_h, (const FCFloatVec *)0,
                                     abs_list, cb_x, cb_y, cb_w, cb_h);
        if (kids != (uint32_t *)0) free(kids);
        items.drop();
        cols.drop();
        rows.drop();
        return cur_y;
    }
    ncols = cols.n;
    gap_total = gap * (ncols > 1u ? (float)(ncols - 1u) : 0.0f);
    avail_cols = cw - gap_total;
    if (avail_cols < 0.0f)
        avail_cols = 0.0f;
    col_w = (float *)malloc((ncols == 0u ? 1u : ncols) * sizeof(float));
    if (col_w == (float *)0) {
        if (kids != (uint32_t *)0) free(kids);
        items.drop();
        cols.drop();
        rows.drop();
        return 0.0f;
    }
    for (i = 0; i < ncols; i++) {
        col_w[i] = 0.0f;
        if (cols.v[i].type == 0) {
            fr_total += cols.v[i].value;
        } else if (cols.v[i].type == 1) {
            col_w[i] = cols.v[i].value;
            fixed_sum += col_w[i];
        } else if (cols.v[i].type == 2) {
            col_w[i] = avail_cols * cols.v[i].value / 100.0f;
            fixed_sum += col_w[i];
        } else {
            auto_count++;
        }
    }
    remaining = avail_cols - fixed_sum;
    if (remaining < 0.0f)
        remaining = 0.0f;
    if (fr_total > 0.0f) {
        for (i = 0; i < ncols; i++) {
            if (cols.v[i].type == 0)
                col_w[i] = remaining * (cols.v[i].value / fr_total);
        }
    } else if (auto_count > 0u) {
        float share = remaining / (float)auto_count;
        for (i = 0; i < ncols; i++) {
            if (cols.v[i].type == 3)
                col_w[i] = share;
        }
    }
    nrows = (n + ncols - 1u) / ncols;
    if (n == 0u)
        nrows = 0u;
    row_h = (float *)malloc((nrows == 0u ? 1u : nrows) * sizeof(float));
    if (row_h == (float *)0) {
        free(col_w);
        if (kids != (uint32_t *)0) free(kids);
        items.drop();
        cols.drop();
        rows.drop();
        return 0.0f;
    }
    /* lay out row by row */
    for (i = 0; i < nrows; i++) {
        uint32_t start = i * ncols;
        uint32_t end = start + ncols;
        uint32_t k;
        float rh = 0.0f;
        if (i < rows.n && rows.v[i].type == 1)
            rh = rows.v[i].value;
        if (end > n)
            end = n;
        for (k = start; k < end; k++) {
            uint32_t col = k - start;
            float cell_x = cx;
            uint32_t cc;
            for (cc = 0; cc < col && cc < ncols; cc++)
                cell_x += col_w[cc] + gap;
            layout_box(c, items.v[k], cell_x, cur_y, col_w[col], -1.0f, -1.0f,
                       (const FCFloatVec *)0, cb_x, cb_y, cb_w, cb_h);
            {
                const fc_box *nb = box_get(c, items.v[k]);
                const fc_computed *cst = nb == (const fc_box *)0 ? (const fc_computed *)0 : style_at(c, nb->node);
                float outer_h = nb == (const fc_box *)0 ? 0.0f : nb->h;
                if (cst != (const fc_computed *)0)
                    outer_h += fc_marg(cst, FC_EDGE_T) + fc_marg(cst, FC_EDGE_B);
                if (outer_h > rh && !(i < rows.n && rows.v[i].type == 1))
                    rh = outer_h;
            }
        }
        row_h[i] = rh;
        cur_y += rh + (i + 1u < nrows ? gap : 0.0f);
    }
    for (i = 0; i < n; i++)
        box_append(c, parent, items.v[i]);
    if (kids != (uint32_t *)0) free(kids);
    free(col_w);
    free(row_h);
    items.drop();
    cols.drop();
    rows.drop();
    (void)delete_gap;
    return cur_y - cy;
}

/* ------------------------------------------------------------------ */
/* table layout                                                       */
/* ------------------------------------------------------------------ */

#define FC_TABLE_MAX_COLS 64

typedef struct fc_tcell {
    fc_box_id box;
    uint32_t col;
    uint32_t colspan;
    float min_w;
    float max_w;
} fc_tcell;

typedef struct fc_trow {
    fc_box_id box;
    fc_tcell cells[FC_TABLE_MAX_COLS];
    uint32_t ncells;
    uint32_t ncols;
} fc_trow;

static float text_min_content(const char *s, uint32_t len, float fs) {
    float best = 0.0f;
    float cur = 0.0f;
    uint32_t i = 0u;
    if (s == (const char *)0)
        return 0.0f;
    while (i < len) {
        unsigned char ch = (unsigned char)s[i];
        if (is_ws_char((char)ch)) {
            if (cur > best)
                best = cur;
            cur = 0.0f;
            i++;
            continue;
        }
        if (ch < 0x80u) {
            if (g_fc_layout_standards)
                cur += measure_char_helvetica(ch, fs);
            else
                cur += measure_char_ascii(ch, fs);
            i++;
        } else {
            if ((ch & 0xE0u) == 0xC0u)
                i += 2u;
            else if ((ch & 0xF0u) == 0xE0u)
                i += 3u;
            else
                i += 4u;
            if (i > len)
                break;
            cur += fs * 0.60f;
        }
    }
    if (cur > best)
        best = cur;
    return best;
}

static float measure_min_content(const fc_lay_ctx *c, fc_box_id id, int depth) {
    const fc_box *b;
    const fc_computed *st;
    const fc_node *n;
    uint32_t kind;
    uint32_t child;
    float acc = 0.0f;
    float best = 0.0f;
    if (depth > 64)
        return 0.0f;
    b = box_get(c, id);
    if (b == (const fc_box *)0)
        return 0.0f;
    kind = b->kind;
    n = node_get(c, b->node);
    st = style_at(c, b->node);
    if (kind == FC_BOX_TEXT) {
        uint32_t len = 0u;
        const char *text = node_text_ptr(c, n, &len);
        return text_min_content(text, len, st_font_size(st));
    }
    if (kind == FC_BOX_REPLACED) {
        if (st != (const fc_computed *)0 && st->width >= 0.0f)
            return st->width;
        return natural_width(c, n);
    }
    child = b->first_child;
    while (child != FC_NONE_ID) {
        const fc_box *cb = box_get(c, child);
        if (cb == (const fc_box *)0)
            break;
        {
            uint32_t ck = cb->kind;
            if (ck == FC_BOX_TEXT || ck == FC_BOX_INLINE || ck == FC_BOX_INLINE_BLOCK ||
                ck == FC_BOX_REPLACED) {
                float w = measure_min_content(c, child, depth + 1);
                if (ck == FC_BOX_INLINE || ck == FC_BOX_INLINE_BLOCK) {
                    const fc_computed *cs = style_at(c, cb->node);
                    if (cs != (const fc_computed *)0) {
                        w += cs->padding[FC_EDGE_L] + cs->padding[FC_EDGE_R] +
                             st_border_edge(cs, FC_EDGE_L) + st_border_edge(cs, FC_EDGE_R);
                    }
                }
                acc += w;
            } else {
                float w = measure_min_content(c, child, depth + 1);
                if (w > best)
                    best = w;
            }
        }
        {
            const fc_box *cb2 = box_get(c, child);
            child = cb2 == (const fc_box *)0 ? FC_NONE_ID : cb2->next_sibling;
        }
    }
    return acc > best ? acc : best;
}

static int attr_length_or_percent(const fc_lay_ctx *c, const fc_node *n, const char *name,
                                  float base, float *out) {
    const char *p = "";
    uint32_t len = 0u;
    char buf[64];
    char *end;
    double v;
    if (!node_attr(c, n, name, &p, &len) || len == 0u)
        return 0;
    if (len >= sizeof(buf))
        len = (uint32_t)sizeof(buf) - 1u;
    memcpy(buf, p, len);
    buf[len] = '\0';
    end = buf;
    v = strtod(buf, &end);
    if (end == buf)
        return 0;
    while (*end == ' ' || *end == '\t')
        end++;
    if (*end == '%') {
        *out = (float)(v * (double)base / 100.0);
        return 1;
    }
    if (*end == '\0' || (*end == 'p' && end[1] == 'x' && end[2] == '\0')) {
        *out = (float)v;
        return 1;
    }
    return 0;
}

static int cell_tag_is(const fc_lay_ctx *c, fc_box_id id) {
    const fc_box *b = box_get(c, id);
    const fc_computed *st;
    if (b == (const fc_box *)0)
        return 0;
    if (b->kind == FC_BOX_TABLE_CELL)
        return 1;
    st = style_at(c, b->node);
    return st != (const fc_computed *)0 && st->display == FC_DISPLAY_TABLE_CELL;
}

static int row_tag_is(const fc_lay_ctx *c, fc_box_id id) {
    const fc_box *b = box_get(c, id);
    const fc_computed *st;
    if (b == (const fc_box *)0)
        return 0;
    if (b->kind == FC_BOX_TABLE_ROW)
        return 1;
    st = style_at(c, b->node);
    return st != (const fc_computed *)0 && st->display == FC_DISPLAY_TABLE_ROW;
}

static void table_gather_rows(fc_lay_ctx *c, fc_box_id id, FCU32Vec *rows, int depth) {
    uint32_t *kids;
    uint32_t nkids = 0u;
    uint32_t i;
    if (depth > 8)
        return;
    kids = snapshot_children(c, id, &nkids);
    for (i = 0; i < nkids; i++) {
        const fc_box *cb = box_get(c, kids[i]);
        if (cb == (const fc_box *)0)
            continue;
        if (row_tag_is(c, kids[i]))
            rows->push( kids[i]);
        else
            table_gather_rows(c, kids[i], rows, depth + 1);
    }
    if (kids != (uint32_t *)0)
        free(kids);
}

static void table_measure_row(fc_lay_ctx *c, fc_box_id row, fc_trow *tr) {
    uint32_t *kids;
    uint32_t nkids = 0u;
    uint32_t i;
    uint32_t col = 0u;
    tr->box = row;
    tr->ncells = 0u;
    tr->ncols = 0u;
    kids = snapshot_children(c, row, &nkids);
    for (i = 0; i < nkids; i++) {
        const fc_box *cb = box_get(c, kids[i]);
        const fc_computed *cst;
        float cspan;
        float pad_lr, bor_lr, mar_lr;
        fc_tcell *tc;
        if (cb == (const fc_box *)0 || !cell_tag_is(c, kids[i]))
            continue;
        if (tr->ncells >= FC_TABLE_MAX_COLS)
            break;
        cst = style_at(c, cb->node);
        cspan = attr_float(c, node_get(c, cb->node), "colspan", 1.0f);
        if (cspan < 1.0f)
            cspan = 1.0f;
        pad_lr = cst == (const fc_computed *)0 ? 0.0f : cst->padding[FC_EDGE_L] + cst->padding[FC_EDGE_R];
        bor_lr = cst == (const fc_computed *)0 ? 0.0f
                 : st_border_edge(cst, FC_EDGE_L) + st_border_edge(cst, FC_EDGE_R);
        mar_lr = cst == (const fc_computed *)0 ? 0.0f : fc_marg(cst, FC_EDGE_L) + fc_marg(cst, FC_EDGE_R);
        tc = &tr->cells[tr->ncells];
        tc->box = kids[i];
        tc->col = col;
        tc->colspan = (uint32_t)cspan;
        if (col + tc->colspan > FC_TABLE_MAX_COLS)
            tc->colspan = FC_TABLE_MAX_COLS - col;
        tc->min_w = measure_min_content(c, kids[i], 0) + pad_lr + bor_lr + mar_lr;
        tc->max_w = estimate_max_content(c, kids[i], 0) + pad_lr + bor_lr + mar_lr;
        if (cst != (const fc_computed *)0 && cst->width >= 0.0f) {
            float cw_attr = cst->width + pad_lr + bor_lr + mar_lr;
            if (cw_attr > tc->min_w)
                tc->min_w = cw_attr;
            if (cw_attr > tc->max_w)
                tc->max_w = cw_attr;
        }
        tr->ncells++;
        if (col + tc->colspan > tr->ncols)
            tr->ncols = col + tc->colspan;
        col += tc->colspan;
    }
    if (kids != (uint32_t *)0)
        free(kids);
}

static int node_attr_eq_ci(const fc_lay_ctx *c, const fc_node *n, const char *name,
                           const char *want) {
    const char *p = "";
    uint32_t len = 0u;
    uint32_t wl = (uint32_t)strlen(want);
    uint32_t i;
    if (n == (const fc_node *)0 || !node_attr(c, n, name, &p, &len))
        return 0;
    if (len != wl)
        return 0;
    for (i = 0u; i < len; i++) {
        char a = p[i];
        char b = want[i];
        if (a >= 'A' && a <= 'Z')
            a = (char)(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z')
            b = (char)(b - 'A' + 'a');
        if (a != b)
            return 0;
    }
    return 1;
}

static void cell_valign(const fc_lay_ctx *c, fc_box_id cell, fc_box_id row, int *out) {
    const fc_box *cb = box_get(c, cell);
    const fc_node *n = cb == (const fc_box *)0 ? (const fc_node *)0 : node_get(c, cb->node);
    const fc_box *rb = box_get(c, row);
    const fc_node *rn = rb == (const fc_box *)0 ? (const fc_node *)0 : node_get(c, rb->node);
    if (node_attr_eq_ci(c, n, "valign", "top")) {
        *out = 0;
        return;
    }
    if (node_attr_eq_ci(c, n, "valign", "bottom")) {
        *out = 2;
        return;
    }
    if (node_attr_eq_ci(c, n, "valign", "middle")) {
        *out = 1;
        return;
    }
    if (node_attr_eq_ci(c, rn, "valign", "top")) {
        *out = 0;
        return;
    }
    if (node_attr_eq_ci(c, rn, "valign", "bottom")) {
        *out = 2;
        return;
    }
    *out = 1;
}

static float layout_table_row(fc_lay_ctx *c, fc_box_id row, float cx, float cy,
                              float cw, const float *col_x, const float *col_w,
                              uint32_t ncols, fc_trow *tr,
                              float cb_x, float cb_y, float cb_w, float cb_h) {
    uint32_t *kids;
    uint32_t nkids = 0u;
    uint32_t i;
    uint32_t k;
    float row_h = 0.0f;
    float cell_hs[FC_TABLE_MAX_COLS];
    FCU32Vec keep;
    const fc_computed *rst;
    memset(&keep, 0, sizeof(keep));
    kids = snapshot_children(c, row, &nkids);
    box_reset_children(c, row);
    for (k = 0; k < tr->ncells; k++) {
        fc_tcell *tc = &tr->cells[k];
        const fc_computed *cst = style_at(c, box_get(c, tc->box)->node);
        uint32_t c0 = tc->col;
        uint32_t c1 = tc->col + tc->colspan;
        float cell_x, cell_w, mar_l, mar_r, pad_lr, bor_lr, force_w;
        const fc_box *nb;
        if (c1 > ncols)
            c1 = ncols;
        if (c0 >= c1)
            continue;
        cell_x = cx + col_x[c0];
        cell_w = col_x[c1] - col_x[c0];
        mar_l = cst == (const fc_computed *)0 ? 0.0f : fc_marg(cst, FC_EDGE_L);
        mar_r = cst == (const fc_computed *)0 ? 0.0f : fc_marg(cst, FC_EDGE_R);
        pad_lr = cst == (const fc_computed *)0 ? 0.0f : cst->padding[FC_EDGE_L] + cst->padding[FC_EDGE_R];
        bor_lr = cst == (const fc_computed *)0 ? 0.0f
                 : st_border_edge(cst, FC_EDGE_L) + st_border_edge(cst, FC_EDGE_R);
        force_w = cell_w - mar_l - mar_r - pad_lr - bor_lr;
        if (force_w < 0.0f)
            force_w = 0.0f;
        layout_box(c, tc->box, cell_x, cy, cell_w, force_w, -1.0f,
                   (const FCFloatVec *)0, cb_x, cb_y, cb_w, cb_h);
        nb = box_get(c, tc->box);
        cell_hs[k] = nb == (const fc_box *)0 ? 0.0f : nb->h;
        if (cell_hs[k] + (cst == (const fc_computed *)0 ? 0.0f : fc_marg(cst, FC_EDGE_T) +
                          fc_marg(cst, FC_EDGE_B)) > row_h)
            row_h = cell_hs[k] + (cst == (const fc_computed *)0 ? 0.0f : fc_marg(cst, FC_EDGE_T) +
                                  fc_marg(cst, FC_EDGE_B));
        keep.push( tc->box);
    }
    rst = style_at(c, box_get(c, row)->node);
    if (rst != (const fc_computed *)0 && rst->height >= 0.0f && rst->height > row_h)
        row_h = rst->height;
    if (row_h < 0.0f)
        row_h = 0.0f;
    for (k = 0; k < tr->ncells && k < keep.n; k++) {
        fc_tcell *tc = &tr->cells[k];
        fc_box *nb = box_mut(c, tc->box);
        int va = 1;
        float dy = 0.0f;
        const fc_computed *cst = style_at(c, nb == (fc_box *)0 ? FC_NONE_ID : nb->node);
        if (nb == (fc_box *)0)
            continue;
        cell_valign(c, tc->box, row, &va);
        if (va == 1)
            dy = (row_h - cell_hs[k]) * 0.5f;
        else if (va == 2)
            dy = row_h - cell_hs[k];
        if (dy > 0.5f) {
            uint32_t ch = nb->first_child;
            while (ch != FC_NONE_ID) {
                const fc_box *cbx = box_get(c, ch);
                uint32_t next;
                if (cbx == (const fc_box *)0)
                    break;
                next = cbx->next_sibling;
                shift_subtree(c, ch, 0.0f, dy);
                ch = next;
            }
        }
        {
            float pad_tb = cst == (const fc_computed *)0 ? 0.0f : cst->padding[FC_EDGE_T] + cst->padding[FC_EDGE_B];
            float bor_tb = cst == (const fc_computed *)0 ? 0.0f
                           : st_border_edge(cst, FC_EDGE_T) + st_border_edge(cst, FC_EDGE_B);
            nb->h = row_h;
            nb->content_h = row_h - pad_tb - bor_tb;
            if (nb->content_h < 0.0f)
                nb->content_h = 0.0f;
        }
    }
    box_reset_children(c, row);
    for (k = 0; k < keep.n; k++)
        box_append(c, row, keep.v[k]);
    {
        fc_box *rb = box_mut(c, row);
        if (rb != (fc_box *)0) {
            rb->x = cx;
            rb->y = cy;
            rb->w = cw;
            rb->h = row_h;
            rb->content_x = cx;
            rb->content_y = cy;
            rb->content_w = cw;
            rb->content_h = row_h;
        }
    }
    if (kids != (uint32_t *)0)
        free(kids);
    keep.drop();
    return row_h;
}

static float layout_table_children(fc_lay_ctx *c, fc_box_id parent,
                                   float cx, float cy, float cw, float def_h,
                                   FCU32Vec *abs_list,
                                   float cb_x, float cb_y, float cb_w, float cb_h) {
    uint32_t *kids;
    uint32_t nkids = 0u;
    uint32_t i;
    uint32_t k;
    uint32_t r;
    FCU32Vec rows;
    fc_trow trows[256];
    uint32_t ntrows = 0u;
    uint32_t ncols = 0u;
    float col_min[FC_TABLE_MAX_COLS];
    float col_max[FC_TABLE_MAX_COLS];
    float col_w[FC_TABLE_MAX_COLS];
    float col_x[FC_TABLE_MAX_COLS + 1];
    float sum_min = 0.0f;
    float sum_max = 0.0f;
    float cur_y = cy;
    FCU32Vec keep;
    (void)def_h;
    memset(&rows, 0, sizeof(rows));
    memset(&keep, 0, sizeof(keep));
    for (k = 0; k < FC_TABLE_MAX_COLS; k++) {
        col_min[k] = 0.0f;
        col_max[k] = 0.0f;
        col_w[k] = 0.0f;
    }
    kids = snapshot_children(c, parent, &nkids);
    table_gather_rows(c, parent, &rows, 0);
    for (r = 0; r < rows.n && ntrows < 256u; r++) {
        table_measure_row(c, rows.v[r], &trows[ntrows]);
        if (trows[ntrows].ncols > ncols)
            ncols = trows[ntrows].ncols;
        ntrows++;
    }
    if (ncols == 0u) {
        if (kids != (uint32_t *)0)
            free(kids);
        rows.drop();
        return layout_flow_children(c, parent, cx, cy, cw, def_h, (const FCFloatVec *)0,
                                    abs_list, cb_x, cb_y, cb_w, cb_h);
    }
    if (ncols > FC_TABLE_MAX_COLS)
        ncols = FC_TABLE_MAX_COLS;
    for (r = 0; r < ntrows; r++) {
        fc_trow *tr = &trows[r];
        for (k = 0; k < tr->ncells; k++) {
            fc_tcell *tc = &tr->cells[k];
            uint32_t c0 = tc->col;
            uint32_t cspan = tc->colspan;
            uint32_t ci;
            if (cspan == 0u)
                cspan = 1u;
            if (c0 >= ncols)
                continue;
            if (c0 + cspan > ncols)
                cspan = ncols - c0;
            for (ci = c0; ci < c0 + cspan; ci++) {
                float mn = tc->min_w / (float)cspan;
                float mx = tc->max_w / (float)cspan;
                if (mn > col_min[ci])
                    col_min[ci] = mn;
                if (mx > col_max[ci])
                    col_max[ci] = mx;
            }
        }
    }
    for (k = 0; k < ncols; k++) {
        sum_min += col_min[k];
        sum_max += col_max[k];
    }
    if (sum_max <= 0.01f) {
        float eq = cw / (float)ncols;
        for (k = 0; k < ncols; k++)
            col_w[k] = eq;
    } else if (cw <= sum_min) {
        for (k = 0; k < ncols; k++)
            col_w[k] = col_min[k];
    } else if (cw >= sum_max) {
        float extra = cw - sum_max;
        for (k = 0; k < ncols; k++)
            col_w[k] = col_max[k] + extra * (col_max[k] / sum_max);
    } else {
        float ratio = (cw - sum_min) / (sum_max - sum_min);
        for (k = 0; k < ncols; k++)
            col_w[k] = col_min[k] + (col_max[k] - col_min[k]) * ratio;
    }
    col_x[0] = 0.0f;
    for (k = 0; k < ncols; k++)
        col_x[k + 1] = col_x[k] + col_w[k];
    /* snap the last column to the exact table width */
    if (ncols > 0u && sum_max > 0.01f) {
        float diff = cw - col_x[ncols];
        if (diff > -0.01f) {
            col_w[ncols - 1u] += diff;
            col_x[ncols] = cw;
        }
    }
    box_reset_children(c, parent);
    for (i = 0; i < nkids; i++) {
        fc_box_id child = kids[i];
        const fc_box *cb = box_get(c, child);
        const fc_computed *cst = cb == (const fc_box *)0 ? (const fc_computed *)0 : style_at(c, cb->node);
        if (cb == (const fc_box *)0)
            continue;
        if (cst != (const fc_computed *)0 && is_abs_position(cst)) {
            if (abs_list != (FCU32Vec *)0)
                abs_list->push( child);
            continue;
        }
        if (row_tag_is(c, child)) {
            fc_trow * CPLUS_NULLABLE match = (fc_trow *)0;
            for (r = 0; r < ntrows; r++) {
                if (trows[r].box == child) {
                    match = &trows[r];
                    break;
                }
            }
            if (match != (fc_trow *)0)
                cur_y += layout_table_row(c, child, cx, cur_y, cw, col_x, col_w, ncols, match,
                                          cb_x, cb_y, cb_w, cb_h);
            keep.push( child);
        } else {
            uint32_t *gk;
            uint32_t gn = 0u;
            uint32_t gi;
            int has_rows = 0;
            gk = snapshot_children(c, child, &gn);
            for (gi = 0; gi < gn; gi++) {
                if (row_tag_is(c, gk[gi]))
                    has_rows = 1;
            }
            if (has_rows) {
                fc_box *grp;
                float gy = cur_y;
                box_reset_children(c, child);
                for (gi = 0; gi < gn; gi++) {
                    if (row_tag_is(c, gk[gi])) {
                        fc_trow * CPLUS_NULLABLE match = (fc_trow *)0;
                        for (r = 0; r < ntrows; r++) {
                            if (trows[r].box == gk[gi]) {
                                match = &trows[r];
                                break;
                            }
                        }
                        if (match != (fc_trow *)0)
                            cur_y += layout_table_row(c, gk[gi], cx, cur_y, cw, col_x, col_w, ncols,
                                                      match, cb_x, cb_y, cb_w, cb_h);
                        box_append(c, child, gk[gi]);
                    } else {
                        layout_box(c, gk[gi], cx, cur_y, cw, -1.0f, -1.0f,
                                   (const FCFloatVec *)0, cb_x, cb_y, cb_w, cb_h);
                        {
                            const fc_box *nb = box_get(c, gk[gi]);
                            if (nb != (const fc_box *)0)
                                cur_y = nb->y + nb->h + nb->margin[FC_EDGE_B];
                        }
                        box_append(c, child, gk[gi]);
                    }
                }
                grp = box_mut(c, child);
                if (grp != (fc_box *)0) {
                    grp->x = cx;
                    grp->y = gy;
                    grp->w = cw;
                    grp->h = cur_y - gy;
                    grp->content_x = cx;
                    grp->content_y = gy;
                    grp->content_w = cw;
                    grp->content_h = cur_y - gy;
                }
                if (gk != (uint32_t *)0)
                    free(gk);
                keep.push( child);
            } else {
                if (gk != (uint32_t *)0)
                    free(gk);
                layout_box(c, child, cx, cur_y, cw, -1.0f, -1.0f,
                           (const FCFloatVec *)0, cb_x, cb_y, cb_w, cb_h);
                {
                    const fc_box *nb = box_get(c, child);
                    if (nb != (const fc_box *)0)
                        cur_y = nb->y + nb->h + nb->margin[FC_EDGE_B];
                }
                keep.push( child);
            }
        }
    }
    box_reset_children(c, parent);
    for (i = 0; i < keep.n; i++)
        box_append(c, parent, keep.v[i]);
    if (kids != (uint32_t *)0)
        free(kids);
    rows.drop();
    keep.drop();
    return cur_y - cy;
}


/* main layout_box                                                    */
/* ------------------------------------------------------------------ */

static void layout_box(fc_lay_ctx *c, fc_box_id id, float origin_x, float origin_y,
                       float avail_w, float force_w, float force_h,
                       const FCFloatVec * CPLUS_NULLABLE inh_floats,
                       float cb_x, float cb_y, float cb_w, float cb_h) {
    const fc_box *b;
    const fc_computed *st;
    uint32_t kind;
    float margin[4], padding[4], border[4];
    int i;
    float inner_w;
    float def_h;
    float content_h = 0.0f;
    float content_x, content_y, content_w;
    float border_box_x, border_box_y;
    FCU32Vec abs_list;
    float child_cb_x = cb_x, child_cb_y = cb_y, child_cb_w = cb_w, child_cb_h = cb_h;

    b = box_get(c, id);
    if (b == (const fc_box *)0)
        return;
    kind = b->kind;
    st = style_at(c, b->node);
    if (st == (const fc_computed *)0)
        return;
    memset(&abs_list, 0, sizeof(abs_list));
    box_copy_edges_from_style(c, id, st);
    b = box_get(c, id);
    for (i = 0; i < 4; i++) {
        margin[i] = b->margin[i];
        padding[i] = b->padding[i];
        border[i] = b->border[i];
    }
    inner_w = resolve_inner_width(c, st, id, avail_w, force_w);
    def_h = resolve_definite_height(c, st, id, force_h);
    {
        float ml = margin[FC_EDGE_L];
        float mr = margin[FC_EDGE_R];
        int auto_l = fc_marg_is_auto(st, FC_EDGE_L);
        int auto_r = fc_marg_is_auto(st, FC_EDGE_R);
        int block_like = (kind == FC_BOX_BLOCK || kind == FC_BOX_TABLE || kind == FC_BOX_FLEX ||
                          kind == FC_BOX_GRID || kind == FC_BOX_FLOAT) && force_w < 0.0f;
        if (block_like && (auto_l || auto_r)) {
            float used = inner_w + padding[FC_EDGE_L] + padding[FC_EDGE_R] +
                         border[FC_EDGE_L] + border[FC_EDGE_R] + ml + mr;
            if (avail_w > used) {
                float free = avail_w - used;
                if (auto_l && auto_r)
                    ml += free * 0.5f;
                else if (auto_l)
                    ml += free;
            }
        }
        margin[FC_EDGE_L] = ml;
    }
    border_box_x = origin_x + margin[FC_EDGE_L];
    border_box_y = origin_y + margin[FC_EDGE_T];
    content_x = border_box_x + border[FC_EDGE_L] + padding[FC_EDGE_L];
    content_y = border_box_y + border[FC_EDGE_T] + padding[FC_EDGE_T];
    content_w = inner_w;
    {
        fc_box *mb = box_mut(c, id);
        if (mb == (fc_box *)0)
            return;
        mb->x = border_box_x;
        mb->y = border_box_y;
        mb->w = inner_w + padding[FC_EDGE_L] + padding[FC_EDGE_R] + border[FC_EDGE_L] + border[FC_EDGE_R];
        mb->h = 0.0f;
        mb->content_x = content_x;
        mb->content_y = content_y;
        mb->content_w = content_w;
        mb->content_h = 0.0f;
    }
    if (st->position != FC_POS_STATIC) {
        /* padding box is the containing block for absolute descendants */
        child_cb_x = border_box_x + border[FC_EDGE_L];
        child_cb_y = border_box_y + border[FC_EDGE_T];
        child_cb_w = inner_w + padding[FC_EDGE_L] + padding[FC_EDGE_R];
        child_cb_h = 0.0f;
    }
    if (kind == FC_BOX_REPLACED) {
        content_h = def_h >= 0.0f ? def_h : 0.0f;
    } else if (kind == FC_BOX_TEXT) {
        uint32_t len = 0u;
        uint32_t node = b->node;
        const char *text = node_text_ptr(c, node_get(c, node), &len);
        float fs = st_font_size(st);
        if (g_fc_falco_compat) {
            uint32_t lines = 1u;
            if (def_h < 0.0f)
                lines = falco_text_lines(text, len, fs, content_w);
            content_h = def_h >= 0.0f ? def_h : st_line_height_px(st) * (float)lines;
        } else {
            float tw = measure_text_n(text, len, fs);
            if (tw > content_w && content_w > 0.0f)
                tw = content_w;
            content_h = def_h >= 0.0f ? def_h : st_line_height_px(st);
            {
                fc_box *mb = box_mut(c, id);
                if (mb != (fc_box *)0) {
                    mb->w = tw + padding[FC_EDGE_L] + padding[FC_EDGE_R] + border[FC_EDGE_L] + border[FC_EDGE_R];
                    mb->content_w = tw;
                }
                content_w = tw;
            }
        }
    } else if (kind == FC_BOX_FLEX) {
        content_h = layout_flex_children(c, id, content_x, content_y, content_w, def_h,
                                         &abs_list, child_cb_x, child_cb_y, child_cb_w, child_cb_h);
    } else if (kind == FC_BOX_GRID) {
        content_h = layout_grid_children(c, id, content_x, content_y, content_w, def_h,
                                         &abs_list, child_cb_x, child_cb_y, child_cb_w, child_cb_h);
    } else if (kind == FC_BOX_TABLE) {
        content_h = layout_table_children(c, id, content_x, content_y, content_w, def_h,
                                          &abs_list, child_cb_x, child_cb_y, child_cb_w, child_cb_h);
    } else {
        content_h = layout_flow_children(c, id, content_x, content_y, content_w, def_h,
                                         inh_floats, &abs_list,
                                         child_cb_x, child_cb_y, child_cb_w, child_cb_h);
    }
    if (g_fc_falco_compat && (kind == FC_BOX_INLINE || kind == FC_BOX_INLINE_BLOCK) &&
        def_h < 0.0f && content_h <= 0.0f) {
        content_h = st_line_height_px(st);
    }
    if (def_h >= 0.0f)
        content_h = def_h;
    if (content_h < 0.0f)
        content_h = 0.0f;
    {
        fc_box *mb = box_mut(c, id);
        if (mb != (fc_box *)0) {
            mb->h = content_h + padding[FC_EDGE_T] + padding[FC_EDGE_B] + border[FC_EDGE_T] + border[FC_EDGE_B];
            mb->content_h = content_h;
        }
    }
    if (st->position != FC_POS_STATIC) {
        const fc_box *nb = box_get(c, id);
        child_cb_h = nb == (const fc_box *)0 ? 0.0f : nb->h - border[FC_EDGE_T] - border[FC_EDGE_B];
    }
    if (abs_list.n > 0u)
        layout_abs_children(c, id, &abs_list, child_cb_x, child_cb_y, child_cb_w, child_cb_h);
    abs_list.drop();
}

/* ------------------------------------------------------------------ */
/* relative offsets                                                   */
/* ------------------------------------------------------------------ */

static void apply_relative_rec(fc_lay_ctx *c, fc_box_id id) {
    const fc_box *b = box_get(c, id);
    const fc_computed *st;
    uint32_t child;
    if (b == (const fc_box *)0)
        return;
    st = style_at(c, b->node);
    if (st != (const fc_computed *)0 && st->position == FC_POS_RELATIVE &&
        b->kind != FC_BOX_TEXT) {
        float dx = 0.0f, dy = 0.0f;
        if (st->left >= 0.0f)
            dx = st->left;
        else if (st->right >= 0.0f)
            dx = -st->right;
        if (st->top >= 0.0f)
            dy = st->top;
        else if (st->bottom >= 0.0f)
            dy = -st->bottom;
        if (dx != 0.0f || dy != 0.0f)
            shift_subtree(c, id, dx, dy);
    }
    child = box_get(c, id)->first_child;
    while (child != FC_NONE_ID) {
        const fc_box *cb = box_get(c, child);
        uint32_t next = cb == (const fc_box *)0 ? FC_NONE_ID : cb->next_sibling;
        apply_relative_rec(c, child);
        child = next;
    }
}

/* ------------------------------------------------------------------ */
/* paint order                                                        */
/* ------------------------------------------------------------------ */

static void order_push(fc_lay_ctx *c, fc_box_id id) {
    FCArena *fc_ref_0 = &c->lay->order;
    uint32_t off = fc_ref_0->alloc( (uint32_t)sizeof(uint32_t));
    if (off == FC_NONE_ID)
        return;
    if (c->lay->order.data != (unsigned char *)0)
        memcpy(c->lay->order.data + off, &id, sizeof(uint32_t));
}

static int box_z_index(const fc_lay_ctx *c, fc_box_id id) {
    const fc_box *b = box_get(c, id);
    const fc_computed *st;
    if (b == (const fc_box *)0)
        return 0;
    st = style_at(c, b->node);
    return st == (const fc_computed *)0 ? 0 : st->z_index;
}

static void order_collect(fc_lay_ctx *c, fc_box_id id) {
    const fc_box *b = box_get(c, id);
    uint32_t child;
    FCU32Vec pos;
    pos.v = (uint32_t *)0;
    pos.n = 0u;
    pos.cap = 0u;
    if (b == (const fc_box *)0)
        return;
    order_push(c, id);
    child = b->first_child;
    while (child != FC_NONE_ID) {
        const fc_box *cb = box_get(c, child);
        const fc_computed *cst;
        uint32_t next;
        if (cb == (const fc_box *)0)
            break;
        next = cb->next_sibling;
        cst = style_at(c, cb->node);
        if (cst != (const fc_computed *)0 && is_abs_position(cst)) {
            pos.push( child);
        } else {
            order_collect(c, child);
        }
        child = next;
    }
    /* stable sort positioned siblings by z_index */
    if (pos.v != (uint32_t *)0 && pos.n > 1u) {
        uint32_t a, bb;
        for (a = 1; a < pos.n; a++) {
            uint32_t key = pos.v[a];
            int kz = box_z_index(c, key);
            bb = a;
            while (bb > 0u && box_z_index(c, pos.v[bb - 1u]) > kz) {
                pos.v[bb] = pos.v[bb - 1u];
                bb--;
            }
            pos.v[bb] = key;
        }
    }
    if (pos.v != (uint32_t *)0) {
        for (child = 0; child < pos.n; child++)
            order_collect(c, pos.v[child]);
    }
    pos.drop();
}

/* ------------------------------------------------------------------ */
/* public API                                                         */
/* ------------------------------------------------------------------ */

static fc_node_id find_root_node(const fc_lay_ctx *c) {
    const fc_document *doc = c->doc;
    if (doc == (const fc_document *)0)
        return FC_NONE_ID;
    if (doc->root != FC_NONE_ID) {
        const fc_node *n = node_get(c, doc->root);
        if (n != (const fc_node *)0 && style_at(c, doc->root) != (const fc_computed *)0)
            return doc->root;
    }
    {
        uint32_t count = doc->nodes.data == (unsigned char *)0
                             ? 0u
                             : doc->nodes.len / (uint32_t)sizeof(fc_node);
        uint32_t i;
        fc_node_id first_elem = FC_NONE_ID;
        for (i = 0; i < count; i++) {
            const fc_node *n = node_get(c, i);
            if (n == (const fc_node *)0)
                break;
            if (n->kind == FC_NODE_ELEMENT && style_at(c, i) != (const fc_computed *)0) {
                if (first_elem == FC_NONE_ID)
                    first_elem = i;
                if (node_tag_is(c, n, "html") || node_tag_is(c, n, "body"))
                    return i;
            }
        }
        return first_elem;
    }
}

int fc_layout_run(fc_layout *out, const fc_document *doc, const fc_style_set *styles,
                  uint32_t viewport_w, uint32_t viewport_h, FCIntern *intern) {
    FCArena *fc_ref_0 = &out->boxes;
    FCArena *fc_ref_1 = &out->text;
    FCArena *fc_ref_2 = &out->order;
    fc_lay_ctx ctx;
    fc_node_id root_node;
    fc_box_id root_box;
    memset(out, 0, sizeof(*out));
    if (out == (fc_layout *)0 || doc == (const fc_document *)0 || styles == (const fc_style_set *)0)
        return -1;
    if (fc_ref_0->init( (uint32_t)sizeof(fc_box) * 16u) != 0)
        return -1;
    if (fc_ref_1->init( 256u) != 0) {
        fc_ref_0->drop();
        return -1;
    }
    if (fc_ref_2->init( (uint32_t)sizeof(uint32_t) * 16u) != 0) {
        fc_ref_0->drop();
        fc_ref_1->drop();
        return -1;
    }
    out->root = FC_NONE_ID;
    out->viewport_w = viewport_w;
    out->viewport_h = viewport_h;
    out->intern = intern;
    ctx.lay = out;
    ctx.doc = doc;
    ctx.styles = styles;
    ctx.viewport_w = viewport_w;
    ctx.viewport_h = viewport_h;
    if (viewport_w == 0u)
        viewport_w = 1u;
    if (viewport_h == 0u)
        viewport_h = 1u;
    root_node = find_root_node(&ctx);
    if (root_node != FC_NONE_ID) {
        root_box = build_box(&ctx, root_node, FC_NONE_ID, 0);
        if (root_box != FC_NONE_ID) {
            float bottom, right;
            out->root = root_box;
            layout_box(&ctx, root_box, 0.0f, 0.0f, (float)viewport_w, -1.0f, -1.0f,
                       (const FCFloatVec *)0, 0.0f, 0.0f, (float)viewport_w, (float)viewport_h);
            apply_relative_rec(&ctx, root_box);
            {
                const fc_box *rb = box_get(&ctx, root_box);
                bottom = rb == (const fc_box *)0 ? 0.0f : rb->y + rb->h;
                right = rb == (const fc_box *)0 ? 0.0f : rb->x + rb->w;
            }
            out->doc_width = right > (float)viewport_w ? right : (float)viewport_w;
            out->doc_height = ceilf(bottom);
            if (out->doc_height < (float)viewport_h)
                out->doc_height = (float)viewport_h;
            order_collect(&ctx, root_box);
        }
    }
    if (out->doc_height <= 0.0f)
        out->doc_height = (float)viewport_h;
    if (out->doc_width <= 0.0f)
        out->doc_width = (float)viewport_w;
    return 0;
}

void fc_layout_drop(fc_layout *out) {
    FCArena *fc_ref_0 = &out->boxes;
    FCArena *fc_ref_1 = &out->text;
    FCArena *fc_ref_2 = &out->order;
    if (out == (fc_layout *)0)
        return;
    fc_ref_0->drop();
    fc_ref_1->drop();
    fc_ref_2->drop();
    memset(out, 0, sizeof(*out));
}

const fc_box *fc_layout_box(const fc_layout *lay, fc_box_id id) {
    FCArena *fc_ref_0 = &lay->boxes;
    if (lay == (const fc_layout *)0 || id == FC_NONE_ID)
        return (const fc_box *)0;
    return (const fc_box *)fc_ref_0->ptr( id * (uint32_t)sizeof(fc_box));
}

uint32_t fc_layout_paint_order(const fc_layout *lay, fc_box_id **out_ids) {
    uint32_t count;
    if (out_ids != (fc_box_id **)0)
        *out_ids = (fc_box_id *)0;
    if (lay == (const fc_layout *)0 || lay->order.data == (unsigned char *)0)
        return 0u;
    count = lay->order.len / (uint32_t)sizeof(uint32_t);
    if (out_ids != (fc_box_id **)0)
        *out_ids = (fc_box_id *)(void *)lay->order.data;
    return count;
}

float fc_layout_content_height(const fc_layout *lay) {
    if (lay == (const fc_layout *)0)
        return 0.0f;
    return lay->doc_height;
}

/* ------------------------------------------------------------------ */
/* hit testing                                                        */
/* ------------------------------------------------------------------ */

static int rect_hit(const fc_box *b, float x, float y) {
    if (b == (const fc_box *)0)
        return 0;
    if (b->w <= 0.0f || b->h <= 0.0f)
        return 0;
    return x >= b->x && x < b->x + b->w && y >= b->y && y < b->y + b->h;
}

fc_box_id fc_layout_hit_box(const fc_layout *lay, float x, float y) {
    fc_box_id *ids = (fc_box_id *)0;
    uint32_t count;
    uint32_t i;
    if (lay == (const fc_layout *)0)
        return FC_NONE_ID;
    count = fc_layout_paint_order(lay, &ids);
    for (i = count; i > 0u; i--) {
        fc_box_id id = ids[i - 1u];
        const fc_box *b = fc_layout_box(lay, id);
        if (b == (const fc_box *)0)
            continue;
        if (b->node == FC_NONE_ID)
            continue;
        if (b->kind == FC_BOX_LINE)
            continue;
        if (rect_hit(b, x, y))
            return id;
    }
    return FC_NONE_ID;
}

fc_node_id fc_layout_hit_test(const fc_layout *lay, float x, float y) {
    fc_box_id id = fc_layout_hit_box(lay, x, y);
    const fc_box *b;
    if (id == FC_NONE_ID)
        return FC_NONE_ID;
    b = fc_layout_box(lay, id);
    return b == (const fc_box *)0 ? FC_NONE_ID : (fc_node_id)b->node;
}

/* ------------------------------------------------------------------ */
/* self-test                                                          */
/* ------------------------------------------------------------------ */

static void st_init(fc_computed *st, uint32_t display) {
    int i;
    memset(st, 0, sizeof(*st));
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
    st->align_items = FC_ALIGN_STRETCH;
    st->justify_content = FC_JUSTIFY_START;
    st->flex_direction = 0u;
    st->flex_wrap = FC_FLEX_NOWRAP;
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

typedef struct st_fixture {
    fc_document doc;
    fc_style_set styles;
    FCIntern intern;
    uint32_t node_count;
} st_fixture;

static void st_fix_init(st_fixture *f) {
    FCIntern *fc_ref_0 = &f->intern;
    FCArena *fc_ref_1 = &f->doc.nodes;
    FCArena *fc_ref_2 = &f->doc.attrs;
    FCArena *fc_ref_3 = &f->doc.text;
    FCArena *fc_ref_4 = &f->styles.computed;
    memset(f, 0, sizeof(*f));
    fc_ref_0->init();
    memset(&f->doc, 0, (uint32_t)sizeof(fc_document));
    f->doc.intern = &f->intern;
    f->doc.root = FC_NONE_ID;
    fc_ref_1->init( (uint32_t)sizeof(fc_node) * 16u);
    fc_ref_2->init( 64u);
    fc_ref_3->init( 256u);
    fc_ref_4->init( (uint32_t)sizeof(fc_computed) * 16u);
    f->styles.node_count = 0u;
}

static void st_fix_drop(st_fixture *f) {
    FCArena *fc_ref_0 = &f->doc.nodes;
    FCArena *fc_ref_1 = &f->doc.attrs;
    FCArena *fc_ref_2 = &f->doc.text;
    FCArena *fc_ref_3 = &f->styles.computed;
    FCIntern *fc_ref_4 = &f->intern;
    fc_ref_0->drop();
    fc_ref_1->drop();
    fc_ref_2->drop();
    fc_ref_3->drop();
    fc_ref_4->drop();
}

static uint32_t st_add_node(st_fixture *f, uint32_t kind, const char *tag, uint32_t parent) {
    FCArena *fc_ref_0 = &f->doc.nodes;
    FCArena *fc_ref_1 = &f->styles.computed;
    FCIntern *fc_ref_2 = &f->intern;
    uint32_t off = fc_ref_0->alloc( (uint32_t)sizeof(fc_node));
    uint32_t id = off / (uint32_t)sizeof(fc_node);
    fc_node *n = (fc_node *)fc_ref_0->ptr( off);
    uint32_t soff;
    if (n == (fc_node *)0)
        return FC_NONE_ID;
    while (f->styles.node_count <= id) {
        uint32_t cidx = f->styles.node_count;
        uint32_t s_off = fc_ref_1->alloc( (uint32_t)sizeof(fc_computed));
        if (s_off == FC_NONE_ID)
            return FC_NONE_ID;
        st_init((fc_computed *)fc_ref_1->ptr( s_off), FC_DISPLAY_BLOCK);
        f->styles.node_count++;
        (void)cidx;
    }
    n->kind = kind;
    n->tag_id = tag == (const char *)0 ? 0u : fc_ref_2->cstr( tag);
    n->parent = parent;
    n->first_child = FC_NONE_ID;
    n->last_child = FC_NONE_ID;
    n->prev_sibling = FC_NONE_ID;
    n->next_sibling = FC_NONE_ID;
    n->attrs_off = 0u;
    n->attr_count = 0u;
    n->text_off = 0u;
    n->text_len = 0u;
    soff = id;
    if (parent != FC_NONE_ID) {
        fc_node *p = (fc_node *)fc_ref_0->ptr( parent * (uint32_t)sizeof(fc_node));
        if (p != (fc_node *)0) {
            if (p->first_child == FC_NONE_ID) {
                p->first_child = id;
                p->last_child = id;
            } else {
                uint32_t last = p->last_child;
                fc_node *ln = (fc_node *)fc_ref_0->ptr( last * (uint32_t)sizeof(fc_node));
                if (ln != (fc_node *)0) {
                    ln->next_sibling = id;
                    n->prev_sibling = last;
                    p->last_child = id;
                }
            }
        }
    }
    (void)soff;
    return id;
}

static uint32_t st_add_text(st_fixture *f, const char *text, uint32_t parent) {
    FCArena *fc_ref_0 = &f->doc.text;
    FCArena *fc_ref_1 = &f->doc.nodes;
    uint32_t id = st_add_node(f, FC_NODE_TEXT, (const char *)0, parent);
    uint32_t len = (uint32_t)strlen(text);
    uint32_t off = fc_ref_0->copy( text, len);
    fc_node *n = (fc_node *)fc_ref_1->ptr( id * (uint32_t)sizeof(fc_node));
    if (n != (fc_node *)0) {
        n->text_off = off;
        n->text_len = len;
    }
    return id;
}

static fc_computed *st_style(st_fixture *f, uint32_t node) {
    FCArena *fc_ref_0 = &f->styles.computed;
    return (fc_computed *)fc_ref_0->ptr( node * (uint32_t)sizeof(fc_computed));
}


static int nearf(float a, float b) {
    float d = a - b;
    if (d < 0.0f)
        d = -d;
    return d < 0.51f;
}

int fc_layout_selftest(void) {
    int fails = 0;
    st_fixture f;
    fc_layout lay;
    uint32_t html, body, d1, d2, t, img;
    st_fix_init(&f);
    html = st_add_node(&f, FC_NODE_ELEMENT, "html", FC_NONE_ID);
    body = st_add_node(&f, FC_NODE_ELEMENT, "body", html);
    d1 = st_add_node(&f, FC_NODE_ELEMENT, "div", body);
    t = st_add_text(&f, "hello world", d1);
    d2 = st_add_node(&f, FC_NODE_ELEMENT, "div", body);
    img = st_add_node(&f, FC_NODE_ELEMENT, "img", body);
    f.doc.root = html;
    st_style(&f, html)->display = FC_DISPLAY_BLOCK;
    st_style(&f, body)->display = FC_DISPLAY_BLOCK;
    st_style(&f, body)->padding[FC_EDGE_T] = 10.0f;
    st_style(&f, d1)->display = FC_DISPLAY_BLOCK;
    st_style(&f, d1)->width = 200.0f;
    st_style(&f, d1)->height = 50.0f;
    st_style(&f, d2)->display = FC_DISPLAY_BLOCK;
    st_style(&f, d2)->margin[FC_EDGE_T] = 8.0f;
    st_style(&f, d2)->height = 30.0f;
    st_style(&f, t)->display = FC_DISPLAY_INLINE;
    st_style(&f, img)->display = FC_DISPLAY_INLINE;
    st_style(&f, img)->width = 40.0f;
    st_style(&f, img)->height = 20.0f;
    if (fc_layout_run(&lay, &f.doc, &f.styles, 400u, 300u, &f.intern) != 0) {
        fprintf(stderr, "fc_layout selftest: run failed\n");
        st_fix_drop(&f);
        return 1;
    }
    {
        fc_box_id *ids = (fc_box_id *)0;
        uint32_t n = fc_layout_paint_order(&lay, &ids);
        const fc_box *rb = fc_layout_box(&lay, lay.root);
        const fc_box *bb = (const fc_box *)0;
        const fc_box *d1b = (const fc_box *)0;
        const fc_box *d2b = (const fc_box *)0;
        uint32_t i;
        for (i = 0; i < n; i++) {
            const fc_box *b = fc_layout_box(&lay, ids[i]);
            if (b == (const fc_box *)0)
                continue;
            if (b->node == body && b->kind == FC_BOX_BLOCK) bb = b;
            if (b->node == d1) d1b = b;
            if (b->node == d2) d2b = b;
        }
        if (!(rb != (const fc_box *)0 && nearf(rb->w, 400.0f))) {
            fprintf(stderr, "fc_layout selftest: root width\n");
            fails++;
        }
        if (!(bb != (const fc_box *)0 && nearf(bb->y, 0.0f) && nearf(bb->content_x, 0.0f))) {
            fprintf(stderr, "fc_layout selftest: body geometry\n");
            fails++;
        }
        if (!(d1b != (const fc_box *)0 && nearf(d1b->x, 0.0f) && nearf(d1b->y, 10.0f) &&
              nearf(d1b->w, 200.0f) && nearf(d1b->h, 50.0f))) {
            fprintf(stderr, "fc_layout selftest: block geometry\n");
            fails++;
        }
        if (!(d2b != (const fc_box *)0 && nearf(d2b->y, 68.0f) && nearf(d2b->h, 30.0f))) {
            fprintf(stderr, "fc_layout selftest: block flow y\n");
            fails++;
        }
        if (nearf(lay.doc_height, 300.0f) == 0) {
            fprintf(stderr, "fc_layout selftest: viewport height\n");
            fails++;
        }
        if (fc_layout_hit_test(&lay, 150.0f, 15.0f) != (fc_node_id)d1) {
            fprintf(stderr, "fc_layout selftest: hit test\n");
            fails++;
        }
    }
    fc_layout_drop(&lay);
    st_fix_drop(&f);
    fprintf(stderr, "fc_layout: %s (%d failures)\n", fails == 0 ? "PASS" : "FAIL", fails);
    return fails;
}
