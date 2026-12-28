/* fc_paint.cp — paint tree -> canvas: order walk, backgrounds, borders,
 * shadows, opacity, clipping and the box-tree fallback walk. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "../include/fc_paint.hp"
#include "fc_paint_internal.hp"

typedef struct fc_paint_child {
    uint32_t id;
    int phase;
    int32_t z;
    uint32_t index;
} fc_paint_child;

/* ------------------------------------------------------------------ */
/* helpers                                                            */
/* ------------------------------------------------------------------ */

static const fc_computed *fc_paint_style_of(const fc_paint_ctx *ctx, const fc_box *b) {
    if (ctx == (const fc_paint_ctx *)0 || ctx->styles == (const fc_style_set *)0 ||
        b == (const fc_box *)0 || b->node == FC_NONE_ID)
        return (const fc_computed *)0;
    return fc_style_for(ctx->styles, b->node);
}

static const char * CPLUS_NULLABLE fc_paint_tag_of(const fc_paint_ctx *ctx, const fc_box *b) {
    const char *tag;
    if (ctx == (const fc_paint_ctx *)0 || ctx->doc == (const fc_document *)0 ||
        b == (const fc_box *)0 || b->node == FC_NONE_ID)
        return (const char *)0;
    tag = fc_dom_tag(ctx->doc, b->node);
    if (tag == (const char *)0)
        return "";
    return tag;
}

/* Text boxes often carry the parent element's node id, or a text node whose
 * computed style slot may be empty; fall back to the parent box's style. */
static const fc_computed *fc_paint_text_style(const fc_paint_ctx *ctx, const fc_box *b) {
    const fc_computed *st = fc_paint_style_of(ctx, b);
    const fc_box *parent;
    if (st != (const fc_computed *)0)
        return st;
    if (ctx == (const fc_paint_ctx *)0 || ctx->layout == (const fc_layout *)0 ||
        b == (const fc_box *)0 || b->parent == FC_NONE_ID)
        return (const fc_computed *)0;
    parent = fc_layout_box(ctx->layout, b->parent);
    if (parent == (const fc_box *)0)
        return (const fc_computed *)0;
    return fc_paint_style_of(ctx, parent);
}

/* ------------------------------------------------------------------ */
/* canvas snapshot clipping (overflow: hidden/scroll/auto)            */
/* ------------------------------------------------------------------ */

static unsigned char * CPLUS_NULLABLE fc_paint_snapshot(const fc_canvas *c, uint32_t *out_size) {
    unsigned char *snap;
    uint32_t size;
    if (c == (const fc_canvas *)0 || c->pixels == (unsigned char *)0)
        return (unsigned char *)0;
    size = c->stride * c->height;
    snap = (unsigned char *)malloc(size);
    if (snap == (unsigned char *)0)
        return (unsigned char *)0;
    memcpy(snap, c->pixels, size);
    if (out_size != (uint32_t *)0)
        *out_size = size;
    return snap;
}

static void fc_paint_restore_outside(fc_canvas *c, const unsigned char *snap, const fc_rect *clip) {
    uint32_t x0, x1, y0, y1;
    uint32_t y;
    uint32_t w;
    uint32_t h;
    if (c == (fc_canvas *)0 || snap == (unsigned char *)0 || clip == (const fc_rect *)0)
        return;
    w = c->width;
    h = c->height;
    if (clip->x >= (float)w || clip->y >= (float)h || clip->w <= 0.0f || clip->h <= 0.0f) {
        memcpy(c->pixels, snap, c->stride * c->height);
        return;
    }
    x0 = (uint32_t)floorf(clip->x);
    y0 = (uint32_t)floorf(clip->y);
    x1 = (uint32_t)ceilf(clip->x + clip->w);
    y1 = (uint32_t)ceilf(clip->y + clip->h);
    if (x1 > w)
        x1 = w;
    if (y1 > h)
        y1 = h;
    if (x1 < x0)
        x1 = x0;
    if (y1 < y0)
        y1 = y0;
    for (y = 0u; y < h; y++) {
        unsigned char *row = c->pixels + (size_t)y * c->stride;
        const unsigned char *src = snap + (size_t)y * c->stride;
        if (y < y0 || y >= y1) {
            memcpy(row, src, (size_t)w * 4u);
            continue;
        }
        if (x0 > 0u)
            memcpy(row, src, (size_t)x0 * 4u);
        if (x1 < w)
            memcpy(row + (size_t)x1 * 4u, src + (size_t)x1 * 4u, (size_t)(w - x1) * 4u);
    }
}

/* ------------------------------------------------------------------ */
/* background / border / shadow                                       */
/* ------------------------------------------------------------------ */

void fc_paint_background(fc_paint_ctx *ctx, const fc_box *box, const fc_computed *st) {
    fc_rect r;
    fc_color bg;
    const char *bgimg;
    float opacity;

    if (ctx == (fc_paint_ctx *)0 || ctx->canvas == (fc_canvas *)0)
        return;
    if (box == (const fc_box *)0 || st == (const fc_computed *)0)
        return;
    opacity = st->opacity;
    if (opacity <= 0.0f)
        return;
    r.x = box->x;
    r.y = box->y;
    r.w = box->w;
    r.h = box->h;
    if (r.w <= 0.0f || r.h <= 0.0f)
        return;
    bg = fc_paint_scale_alpha(st->background_color, opacity);
    if (bg.a > 0.0f) {
        if (st->border_radius > 0.0f) {
            float rad = st->border_radius;
            float maxrad = (r.w < r.h ? r.w : r.h) * 0.5f;
            if (rad > maxrad)
                rad = maxrad;
            fc_canvas_fill_round_rect(ctx->canvas, &r, rad, bg);
        } else {
            fc_canvas_fill_rect(ctx->canvas, &r, bg);
        }
    }
    bgimg = fc_paint_intern_str(ctx, st->background_image);
    if (bgimg == (const char *)0 || *bgimg == '\0' || strcmp(bgimg, "none") == 0)
        return;
    {
        fc_paint_gradient g;
        uint32_t i;
        if (fc_paint_parse_gradient(bgimg, &g) == 0) {
            for (i = 0u; i < g.count; i++)
                g.stops[i].color = fc_paint_scale_alpha(g.stops[i].color, opacity);
            if (g.kind == FC_PAINT_GRADIENT_LINEAR)
                fc_canvas_fill_linear_gradient(ctx->canvas, &r, g.stops, g.count, g.angle);
            else if (g.kind == FC_PAINT_GRADIENT_RADIAL)
                fc_canvas_fill_radial_gradient(ctx->canvas, &r, g.stops, g.count);
            return;
        }
    }
    if ((bgimg[0] == 'u' || bgimg[0] == 'U') &&
        (bgimg[1] == 'r' || bgimg[1] == 'R') &&
        (bgimg[2] == 'l' || bgimg[2] == 'L') && bgimg[3] == '(') {
        const char *p = bgimg + 4;
        const char *end = strrchr(p, ')');
        char url[1024];
        size_t len;
        if (end == (const char *)0)
            end = p + strlen(p);
        while (*p == ' ' || *p == '\'' || *p == '"')
            p++;
        while (end > p && (end[-1] == ' ' || end[-1] == '\'' || end[-1] == '"'))
            end--;
        len = (size_t)(end - p);
        if (len > 0u && len < sizeof(url)) {
            memcpy(url, p, len);
            url[len] = '\0';
            fc_paint_draw_background_image(ctx, url, &r, opacity);
        }
    }
}

static void fc_paint_dashed_line(fc_canvas *c, const fc_rect *r, fc_color col, int horizontal) {
    float bw = horizontal ? r->h : r->w;
    float dash = bw * 3.0f;
    float gap;
    float pos;
    float end;
    if (dash < 3.0f)
        dash = 3.0f;
    gap = dash;
    end = horizontal ? r->x + r->w : r->y + r->h;
    pos = horizontal ? r->x : r->y;
    while (pos < end) {
        float seg = dash;
        fc_rect s;
        if (pos + seg > end)
            seg = end - pos;
        if (seg <= 0.0f)
            break;
        if (horizontal) {
            s = fc_rect_make(pos, r->y, seg, r->h);
        } else {
            s = fc_rect_make(r->x, pos, r->w, seg);
        }
        fc_canvas_fill_rect(c, &s, col);
        pos += dash + gap;
    }
}

static void fc_paint_dotted_line(fc_canvas *c, const fc_rect *r, fc_color col, int horizontal) {
    float bw = horizontal ? r->h : r->w;
    float step = bw * 2.0f;
    float pos;
    float end;
    if (step < 2.0f)
        step = 2.0f;
    end = horizontal ? r->x + r->w : r->y + r->h;
    pos = horizontal ? r->x : r->y;
    while (pos < end) {
        float seg = bw;
        fc_rect s;
        if (pos + seg > end)
            seg = end - pos;
        if (seg <= 0.0f)
            break;
        if (horizontal) {
            s = fc_rect_make(pos, r->y, seg, r->h);
        } else {
            s = fc_rect_make(r->x, pos, r->w, seg);
        }
        fc_canvas_fill_rect(c, &s, col);
        pos += step;
    }
}

static void fc_paint_draw_side(fc_canvas *c, const fc_rect *r, fc_color col, uint32_t style,
                               int horizontal) {
    if (r->w <= 0.0f || r->h <= 0.0f || col.a <= 0.0f)
        return;
    if (style == 2u)
        fc_paint_dashed_line(c, r, col, horizontal);
    else if (style == 3u)
        fc_paint_dotted_line(c, r, col, horizontal);
    else
        fc_canvas_fill_rect(c, r, col);
}

void fc_paint_borders(fc_paint_ctx *ctx, const fc_box *box, const fc_computed *st) {
    float bw[4];
    fc_color bc[4];
    uint32_t bstyle[4];
    uint32_t i;
    float opacity;
    int all_zero = 1;
    int uniform;
    fc_rect r;
    fc_rect side;

    if (ctx == (fc_paint_ctx *)0 || ctx->canvas == (fc_canvas *)0)
        return;
    if (box == (const fc_box *)0 || st == (const fc_computed *)0)
        return;
    opacity = st->opacity;
    if (opacity <= 0.0f)
        return;
    for (i = 0u; i < 4u; i++) {
        bw[i] = st->border_width[i];
        if (bw[i] > 0.0f)
            all_zero = 0;
        bc[i] = st->border_color[i];
        bstyle[i] = st->border_style[i];
    }
    if (all_zero) {
        for (i = 0u; i < 4u; i++) {
            bw[i] = box->border[i];
            if (bw[i] > 0.0f)
                all_zero = 0;
            if (bstyle[i] == 0u && bw[i] > 0.0f)
                bstyle[i] = 1u;
        }
    }
    if (all_zero)
        return;
    r = fc_rect_make(box->x, box->y, box->w, box->h);
    if (r.w <= 0.0f || r.h <= 0.0f)
        return;

    uniform = bw[0] > 0.0f && bw[0] == bw[1] && bw[0] == bw[2] && bw[0] == bw[3];
    for (i = 0u; i < 4u; i++) {
        bc[i] = fc_paint_scale_alpha(bc[i], opacity);
        if (bstyle[i] == 0u)
            uniform = 0;
        if (!fc_color_eq(&bc[i], &bc[0]))
            uniform = 0;
    }
    if (uniform && st->border_radius > 0.0f) {
        float rad = st->border_radius;
        float maxrad = (r.w < r.h ? r.w : r.h) * 0.5f;
        if (rad > maxrad)
            rad = maxrad;
        if (bstyle[0] == 1u && rad > 0.0f) {
            fc_canvas_stroke_rect(ctx->canvas, &r, bw[0], bc[0]);
        }
        return;
    }

    /* top */
    if (bw[0] > 0.0f && bstyle[0] != 0u) {
        side = fc_rect_make(r.x, r.y, r.w, bw[0]);
        fc_paint_draw_side(ctx->canvas, &side, bc[0], bstyle[0], 1);
    }
    /* bottom */
    if (bw[2] > 0.0f && bstyle[2] != 0u) {
        side = fc_rect_make(r.x, r.y + r.h - bw[2], r.w, bw[2]);
        fc_paint_draw_side(ctx->canvas, &side, bc[2], bstyle[2], 1);
    }
    /* left */
    if (bw[3] > 0.0f && bstyle[3] != 0u) {
        side = fc_rect_make(r.x, r.y, bw[3], r.h);
        fc_paint_draw_side(ctx->canvas, &side, bc[3], bstyle[3], 0);
    }
    /* right */
    if (bw[1] > 0.0f && bstyle[1] != 0u) {
        side = fc_rect_make(r.x + r.w - bw[1], r.y, bw[1], r.h);
        fc_paint_draw_side(ctx->canvas, &side, bc[1], bstyle[1], 0);
    }
}

void fc_paint_shadow(fc_paint_ctx *ctx, const fc_box *box, const fc_computed *st) {
    fc_rect r;
    fc_color col;
    if (ctx == (fc_paint_ctx *)0 || ctx->canvas == (fc_canvas *)0)
        return;
    if (box == (const fc_box *)0 || st == (const fc_computed *)0)
        return;
    if (st->has_shadow == 0u)
        return;
    col = fc_paint_scale_alpha(st->shadow_color, st->opacity);
    if (col.a <= 0.0f)
        return;
    if (box->w <= 0.0f || box->h <= 0.0f)
        return;
    r = fc_rect_make(box->x, box->y, box->w, box->h);
    fc_canvas_fill_shadow(ctx->canvas, &r, st->shadow_x, st->shadow_y, st->shadow_blur, col);
}

/* ------------------------------------------------------------------ */
/* per-box painting                                                   */
/* ------------------------------------------------------------------ */

static void fc_paint_box_own(fc_paint_ctx *ctx, const fc_box *b, const fc_computed *st,
                             const char *tag) {
    fc_rect r;
    if (st != (const fc_computed *)0 && st->opacity <= 0.0f)
        return;
    if (st != (const fc_computed *)0 && st->visibility == 1u)
        return;
    if (b->kind == FC_BOX_TEXT) {
        const fc_computed *tst = st != (const fc_computed *)0 ? st : fc_paint_text_style(ctx, b);
        if (tst != (const fc_computed *)0)
            fc_paint_text(ctx, b, tst);
        return;
    }
    if (tag != (const char *)0 && strcmp(tag, "img") == 0) {
        if (st != (const fc_computed *)0)
            fc_paint_image(ctx, b, st);
        return;
    }
    if (tag != (const char *)0 && strcmp(tag, "svg") == 0) {
        r = fc_rect_make(b->x + b->border[3], b->y + b->border[0],
                         b->w - b->border[3] - b->border[1],
                         b->h - b->border[0] - b->border[2]);
        fc_paint_inline_svg(ctx, b->node, &r);
        return;
    }
    if (b->kind == FC_BOX_REPLACED) {
        if (st != (const fc_computed *)0)
            fc_paint_image(ctx, b, st);
        return;
    }
    if (st == (const fc_computed *)0)
        return;
    if (fc_paint_form_control(ctx, b, st))
        return;
    fc_paint_shadow(ctx, b, st);
    fc_paint_background(ctx, b, st);
    fc_paint_borders(ctx, b, st);
}

static int fc_paint_child_cmp(const fc_paint_child *a, const fc_paint_child *b) {
    if (a->phase != b->phase)
        return a->phase < b->phase ? -1 : 1;
    if (a->phase != 1 && a->z != b->z)
        return a->z < b->z ? -1 : 1;
    if (a->index != b->index)
        return a->index < b->index ? -1 : 1;
    return 0;
}

static void fc_paint_box_tree(fc_paint_ctx *ctx, uint32_t id);

static void fc_paint_children(fc_paint_ctx *ctx, uint32_t parent_id) {
    const fc_box *parent = fc_layout_box(ctx->layout, parent_id);
    fc_paint_child *kids;
    uint32_t count = 0u;
    uint32_t child;
    uint32_t i;
    uint32_t j;

    if (parent == (const fc_box *)0)
        return;
    child = parent->first_child;
    while (child != FC_NONE_ID) {
        const fc_box *cb = fc_layout_box(ctx->layout, child);
        if (cb == (const fc_box *)0)
            break;
        count++;
        child = cb->next_sibling;
    }
    if (count == 0u)
        return;
    kids = (fc_paint_child *)malloc((size_t)count * sizeof(fc_paint_child));
    if (kids == (fc_paint_child *)0)
        return;
    child = parent->first_child;
    i = 0u;
    while (child != FC_NONE_ID && i < count) {
        const fc_box *cb = fc_layout_box(ctx->layout, child);
        const fc_computed *cst;
        fc_paint_child *slot;
        if (cb == (fc_box *)0)
            break;
        cst = fc_paint_style_of(ctx, cb);
        slot = kids + i;
        slot->id = child;
        slot->index = i;
        slot->z = cst != (const fc_computed *)0 ? cst->z_index : 0;
        if (slot->z < 0)
            slot->phase = 0;
        else if (cst != (const fc_computed *)0 && cst->position != 0u)
            slot->phase = 2;
        else
            slot->phase = 1;
        i++;
        child = cb->next_sibling;
    }
    count = i;
    /* stable insertion sort by (phase, z, document order) */
    for (i = 1u; i < count; i++) {
        fc_paint_child key = kids[i];
        j = i;
        while (j > 0u && fc_paint_child_cmp(&key, &kids[j - 1u]) < 0) {
            kids[j] = kids[j - 1u];
            j--;
        }
        kids[j] = key;
    }
    for (i = 0u; i < count; i++)
        fc_paint_box_tree(ctx, kids[i].id);
    free(kids);
}

static void fc_paint_box_tree(fc_paint_ctx *ctx, uint32_t id) {
    const fc_box *b = fc_layout_box(ctx->layout, id);
    const fc_computed *st;
    const char *tag;
    int is_line;

    if (b == (const fc_box *)0)
        return;
    is_line = b->kind == FC_BOX_LINE;
    st = is_line ? (const fc_computed *)0 : fc_paint_style_of(ctx, b);
    if (st != (const fc_computed *)0 && st->opacity <= 0.0f)
        return;
    tag = fc_paint_tag_of(ctx, b);

    if (!is_line)
        fc_paint_box_own(ctx, b, st, tag);

    if (tag != (const char *)0 && strcmp(tag, "svg") == 0)
        return;
    if (tag != (const char *)0 && strcmp(tag, "input") == 0)
        return;
    if (b->first_child == FC_NONE_ID)
        return;

    if (st != (const fc_computed *)0 && st->overflow != 0u && !is_line &&
        b->kind != FC_BOX_TEXT) {
        float left_border = st->border_width[3] > 0.0f ? st->border_width[3] : b->border[3];
        float top_border = st->border_width[0] > 0.0f ? st->border_width[0] : b->border[0];
        float right_border = st->border_width[1] > 0.0f ? st->border_width[1] : b->border[1];
        float bottom_border = st->border_width[2] > 0.0f ? st->border_width[2] : b->border[2];
        fc_rect clip = fc_rect_make(b->x + left_border, b->y + top_border,
                                    b->w - left_border - right_border,
                                    b->h - top_border - bottom_border);
        uint32_t snap_size = 0u;
        unsigned char *snap = fc_paint_snapshot(ctx->canvas, &snap_size);
        fc_paint_children(ctx, id);
        if (snap != (unsigned char *)0) {
            fc_paint_restore_outside(ctx->canvas, snap, &clip);
            free(snap);
        }
    } else {
        fc_paint_children(ctx, id);
    }
}

int fc_paint_render(fc_paint_ctx *ctx) {
    uint32_t root;
    uint32_t order_count;
    uint32_t i;

    if (ctx == (fc_paint_ctx *)0)
        return -1;
    if (ctx->layout == (const fc_layout *)0 || ctx->canvas == (fc_canvas *)0 ||
        ctx->styles == (const fc_style_set *)0)
        return -1;
    root = ctx->layout->root;
    if (root == FC_NONE_ID)
        return 0;

    if (ctx->layout->order.len >= 4u) {
        const unsigned char *raw = ctx->layout->order.data;
        order_count = ctx->layout->order.len / 4u;
        for (i = 0u; i < order_count; i++) {
            uint32_t bid = FC_NONE_ID;
            memcpy(&bid, raw + (size_t)i * 4u, 4u);
            if (bid == FC_NONE_ID)
                continue;
            {
                const fc_box *b = fc_layout_box(ctx->layout, bid);
                const fc_computed *st;
                const char *tag;
                if (b == (const fc_box *)0)
                    continue;
                if (b->kind == FC_BOX_LINE)
                    continue;
                st = fc_paint_style_of(ctx, b);
                tag = fc_paint_tag_of(ctx, b);
                fc_paint_box_own(ctx, b, st, tag);
            }
        }
        return 0;
    }
    fc_paint_box_tree(ctx, root);
    return 0;
}
