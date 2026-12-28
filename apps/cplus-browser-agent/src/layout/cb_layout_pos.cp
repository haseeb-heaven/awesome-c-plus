/* cb_layout_pos.cp — relative offsets and absolute/fixed positioned boxes.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "../include/cb_layout.hp"
#include "cb_layout_internal.hp"

static void cb_pos_containing_block(CbLayoutCtx *ctx, uint32_t box, CbRect *out) {
    CbBoxStyle *st = cb_lay_bstyle(ctx, box);
    CbBox *b = cb_lay_box(ctx, box);
    uint32_t p;
    if (!st || !b) {
        *out = cb_rect_make(0.0f, 0.0f, ctx->viewport.width, ctx->viewport.height);
        return;
    }
    if (st->position == CB_POS_FIXED) {
        *out = cb_rect_make(0.0f, 0.0f, ctx->viewport.width, ctx->viewport.height);
        return;
    }
    p = b->parent;
    while (p != CB_INDEX_NONE) {
        CbBox *pb = cb_lay_box(ctx, p);
        CbBoxStyle *ps = cb_lay_bstyle(ctx, p);
        if (!pb || !ps) break;
        if (ps->position != CB_POS_STATIC) {
            *out = cb_rect_make(pb->rect.x + pb->border.left, pb->rect.y + pb->border.top,
                                pb->rect.w - pb->border.left - pb->border.right,
                                pb->rect.h - pb->border.top - pb->border.bottom);
            return;
        }
        p = pb->parent;
    }
    *out = cb_rect_make(0.0f, 0.0f, ctx->viewport.width, ctx->viewport.height);
}

static float cb_pos_inset(CbLayoutCtx *ctx, uint32_t node, float px, float pct_factor, float base) {
    (void)ctx;
    (void)node;
    if (pct_factor > 0.0f) return base * pct_factor;
    return px;
}

void cb_lay_apply_relative(CbLayoutCtx *ctx, uint32_t box) {
    CbBox *b = cb_lay_box(ctx, box);
    CbBoxStyle *st = cb_lay_bstyle(ctx, box);
    CbRect cb;
    float dx = 0.0f, dy = 0.0f;
    if (!b || !st) return;
    if (ctx->in_measure) return;
    cb_pos_containing_block(ctx, box, &cb);
    if (st->left_pct > 0.0f) dx = cb.w * st->left_pct;
    else if (st->left != CB_LEN_AUTO) dx = st->left;
    else if (st->right_pct > 0.0f) dx = -cb.w * st->right_pct;
    else if (st->right != CB_LEN_AUTO) dx = -st->right;
    if (st->top_pct > 0.0f) dy = cb.h * st->top_pct;
    else if (st->top != CB_LEN_AUTO) dy = st->top;
    else if (st->bottom_pct > 0.0f) dy = -cb.h * st->bottom_pct;
    else if (st->bottom != CB_LEN_AUTO) dy = -st->bottom;
    if (dx != 0.0f || dy != 0.0f) cb_lay_shift_subtree(ctx, box, dx, dy);
}

static void cb_pos_mark_laid(CbLayoutCtx *ctx, uint32_t box) {
    if (box >= ctx->laid_out_capacity) {
        uint32_t ncap = ctx->laid_out_capacity ? ctx->laid_out_capacity * 2 : 32;
        uint8_t *nl;
        while (ncap <= box) ncap *= 2;
        nl = (uint8_t *)realloc(ctx->laid_out, (size_t)ncap * sizeof(uint8_t));
        if (!nl) return;
        memset(nl + ctx->laid_out_capacity, 0, (size_t)(ncap - ctx->laid_out_capacity));
        ctx->laid_out = nl;
        ctx->laid_out_capacity = ncap;
    }
    ctx->laid_out[box] = 1;
}

static int cb_pos_is_laid(CbLayoutCtx *ctx, uint32_t box) {
    if (box >= ctx->laid_out_capacity) return 0;
    return ctx->laid_out[box] != 0;
}

static void cb_lay_abspos_box(CbLayoutCtx *ctx, uint32_t box) {
    CbBox *b = cb_lay_box(ctx, box);
    CbBoxStyle *st = cb_lay_bstyle(ctx, box);
    CbRect cb;
    float left, right, top, bottom;
    int has_left, has_right, has_top, has_bottom;
    float ml, mr, mt, mb, hb, vb;
    float content_w = 0.0f, content_h = 0.0f;
    int has_h = 0;
    float total_w;
    float border_x, border_y;
    if (!b || !st) return;
    cb_pos_containing_block(ctx, box, &cb);
    has_left = (st->left_pct > 0.0f || st->left != CB_LEN_AUTO);
    has_right = (st->right_pct > 0.0f || st->right != CB_LEN_AUTO);
    has_top = (st->top_pct > 0.0f || st->top != CB_LEN_AUTO);
    has_bottom = (st->bottom_pct > 0.0f || st->bottom != CB_LEN_AUTO);
    left = cb_pos_inset(ctx, b->node, st->left, st->left_pct, cb.w);
    right = cb_pos_inset(ctx, b->node, st->right, st->right_pct, cb.w);
    top = cb_pos_inset(ctx, b->node, st->top, st->top_pct, cb.h);
    bottom = cb_pos_inset(ctx, b->node, st->bottom, st->bottom_pct, cb.h);
    ml = st->margin_auto[3] ? 0.0f : st->margin[3];
    mr = st->margin_auto[1] ? 0.0f : st->margin[1];
    mt = st->margin_auto[0] ? 0.0f : st->margin[0];
    mb = st->margin_auto[2] ? 0.0f : st->margin[2];
    hb = st->border[1] + st->border[3] + st->padding[1] + st->padding[3];
    vb = st->border[0] + st->border[2] + st->padding[0] + st->padding[2];

    if (st->disp == CB_DISP_IMAGE) {
        cb_lay_resolve_replaced(ctx, box, cb.w, &content_w, &content_h);
        has_h = 1;
    } else {
        if (st->width_pct > 0.0f) {
            content_w = cb.w * st->width_pct;
            if (st->box_sizing == 1) content_w -= hb;
        } else if (st->width != CB_LEN_AUTO) {
            content_w = st->width;
            if (st->box_sizing == 1) content_w -= hb;
        } else if (has_left && has_right) {
            content_w = cb.w - left - right - ml - mr - hb;
        } else {
            float avail = cb.w - ml - mr - hb;
            float intr;
            if (has_left) avail -= left;
            if (has_right) avail -= right;
            if (avail < 0.0f) avail = 0.0f;
            intr = cb_lay_intrinsic_width(ctx, box, avail);
            content_w = intr > avail ? avail : intr;
        }
        {
            float min_w = st->min_w, max_w = st->max_w;
            if (st->box_sizing == 1) {
                min_w -= hb;
                if (max_w < CB_LEN_HUGE * 0.5f) max_w -= hb;
            }
            if (min_w < 0.0f) min_w = 0.0f;
            if (max_w < 0.0f) max_w = 0.0f;
            if (content_w < min_w) content_w = min_w;
            if (content_w > max_w) content_w = max_w;
        }
        if (content_w < 0.0f) content_w = 0.0f;
        if (st->height_pct > 0.0f && cb.h > 0.0f) {
            content_h = cb.h * st->height_pct;
            if (st->box_sizing == 1) content_h -= vb;
            has_h = 1;
        } else if (st->height != CB_LEN_AUTO && st->height_pct <= 0.0f) {
            content_h = st->height;
            if (st->box_sizing == 1) content_h -= vb;
            has_h = 1;
        } else if (has_top && has_bottom) {
            content_h = cb.h - top - bottom - mt - mb - vb;
            has_h = 1;
        }
        if (content_h < 0.0f) content_h = 0.0f;
    }

    total_w = content_w + hb;
    if (has_left) {
        border_x = cb.x + left + ml;
    } else if (has_right) {
        border_x = cb.x + cb.w - right - mr - total_w;
    } else {
        border_x = st->static_x + ml;
    }
    if (has_top) {
        border_y = cb.y + top + mt;
    } else if (has_bottom) {
        if (has_h) {
            border_y = cb.y + cb.h - bottom - mb - (content_h + vb);
        } else {
            border_y = st->static_y + mt;
        }
    } else {
        border_y = st->static_y + mt;
    }

    cb_lay_set_skeleton(ctx, box, border_x, border_y, content_w, has_h ? content_h : 0.0f);
    b = cb_lay_box(ctx, box);
    if (b) {
        b->margin.left = ml;
        b->margin.right = mr;
        b->margin.top = mt;
        b->margin.bottom = mb;
    }
    cb_lay_layout_contents(ctx, box, has_h, content_h);
    cb_pos_mark_laid(ctx, box);

    if (!has_top && !has_bottom && !has_h) {
        /* Height was computed from content; if `bottom` was set we already
         * aligned using has_h; nothing else to do. */
    }
    
    /* Layout any positioned descendants recorded while laying this box out. */
}

void cb_lay_abspos_pass(CbLayoutCtx *ctx) {
    uint32_t i = 0;
    if (!ctx) return;
    while (i < ctx->abspos_count) {
        uint32_t box = ctx->abspos[i];
        i++;
        if (cb_pos_is_laid(ctx, box)) continue;
        cb_lay_abspos_box(ctx, box);
    }
}
