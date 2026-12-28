/* cb_layout_block.cp — block formatting context, width resolution, margin
 * collapsing, replaced-box sizing and scroll bounds.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "../include/cb_layout.hp"
#include "cb_layout_internal.hp"

static float cb_collapse_margins(float a, float b) {
    if (a >= 0.0f && b >= 0.0f) return a > b ? a : b;
    if (a <= 0.0f && b <= 0.0f) return a < b ? a : b;
    return a + b;
}

static int cb_lay_box_out_of_flow(CbLayoutCtx *ctx, uint32_t box) {
    CbBoxStyle *st = cb_lay_bstyle(ctx, box);
    if (!st) return 0;
    return st->position >= CB_POS_ABSOLUTE;
}

void cb_lay_record_abspos(CbLayoutCtx *ctx, uint32_t box) {
    uint32_t cap;
    uint32_t *na;
    uint32_t i;
    if (!ctx) return;
    for (i = 0; i < ctx->abspos_count; i++) {
        if (ctx->abspos[i] == box) return;
    }
    if (ctx->abspos_count >= ctx->abspos_capacity) {
        cap = ctx->abspos_capacity ? ctx->abspos_capacity * 2 : 16;
        na = (uint32_t *)realloc(ctx->abspos, (size_t)cap * sizeof(uint32_t));
        if (!na) return;
        ctx->abspos = na;
        ctx->abspos_capacity = cap;
    }
    ctx->abspos[ctx->abspos_count++] = box;
}

/* ------------------------------------------------------------------ */
/* Skeleton geometry                                                   */
/* ------------------------------------------------------------------ */

void cb_lay_set_skeleton(CbLayoutCtx *ctx, uint32_t box, float border_x, float border_y,
                         float content_w, float content_h) {
    CbBox *b = cb_lay_box(ctx, box);
    CbBoxStyle *st = cb_lay_bstyle(ctx, box);
    float pl, pr, pt, pb, bl, br, bt, bb;
    if (!b || !st) return;
    if (content_w < 0.0f) content_w = 0.0f;
    if (content_h < 0.0f) content_h = 0.0f;
    b->margin.top = st->margin[0];
    b->margin.right = st->margin[1];
    b->margin.bottom = st->margin[2];
    b->margin.left = st->margin[3];
    b->border.top = st->border[0];
    b->border.right = st->border[1];
    b->border.bottom = st->border[2];
    b->border.left = st->border[3];
    b->padding.top = st->padding[0];
    b->padding.right = st->padding[1];
    b->padding.bottom = st->padding[2];
    b->padding.left = st->padding[3];
    bl = b->border.left;
    br = b->border.right;
    bt = b->border.top;
    bb = b->border.bottom;
    pl = b->padding.left;
    pr = b->padding.right;
    pt = b->padding.top;
    pb = b->padding.bottom;
    b->rect = cb_rect_make(border_x, border_y, content_w + bl + br + pl + pr,
                           content_h + bt + bb + pt + pb);
    b->content = cb_rect_make(border_x + bl + pl, border_y + bt + pt, content_w, content_h);
}

void cb_lay_shift_subtree(CbLayoutCtx *ctx, uint32_t box, float dx, float dy) {
    CbBox *b;
    uint32_t c;
    uint32_t i;
    if (!ctx || box == CB_INDEX_NONE) return;
    b = cb_lay_box(ctx, box);
    if (!b) return;
    b->rect.x += dx;
    b->rect.y += dy;
    b->content.x += dx;
    b->content.y += dy;
    for (i = 0; i < ctx->run_count; i++) {
        if (ctx->runs[i].box == box) {
            ctx->runs[i].x += dx;
            ctx->runs[i].y += dy;
        }
    }
    c = b->first_child;
    while (c != CB_INDEX_NONE) {
        CbBox *cb = cb_lay_box(ctx, c);
        cb_lay_shift_subtree(ctx, c, dx, dy);
        c = cb ? cb->next_sibling : CB_INDEX_NONE;
    }
}

/* ------------------------------------------------------------------ */
/* Replaced (image) sizing                                             */
/* ------------------------------------------------------------------ */

static void cb_lay_replaced_sizes(CbLayoutCtx *ctx, uint32_t box, float cb_w, float *out_w,
                                  float *out_h, int *out_has_h) {
    CbBoxStyle *st = cb_lay_bstyle(ctx, box);
    float intr_w = 300.0f, intr_h = 150.0f;
    float w_spec = CB_LEN_AUTO, h_spec = CB_LEN_AUTO;
    float cw, ch;
    *out_has_h = 0;
    if (!st) {
        *out_w = 300.0f;
        *out_h = 150.0f;
        *out_has_h = 1;
        return;
    }
    if (st->has_img_intrinsic) {
        intr_w = st->img_w > 0.0f ? st->img_w : 300.0f;
        intr_h = st->img_h > 0.0f ? st->img_h : 150.0f;
    }
    if (st->width_pct > 0.0f) w_spec = cb_w * st->width_pct;
    else if (st->width != CB_LEN_AUTO) w_spec = st->width;
    else if (st->img_attr_w > 0.0f) w_spec = st->img_attr_w;
    if (st->height_pct > 0.0f) h_spec = CB_LEN_AUTO; /* containing height unknown */
    else if (st->height != CB_LEN_AUTO) h_spec = st->height;
    else if (st->img_attr_h > 0.0f) h_spec = st->img_attr_h;
    if (st->box_sizing == 1) {
        float hb = st->border[1] + st->border[3] + st->padding[1] + st->padding[3];
        float vb = st->border[0] + st->border[2] + st->padding[0] + st->padding[2];
        if (w_spec != CB_LEN_AUTO) w_spec = w_spec - hb;
        if (h_spec != CB_LEN_AUTO) h_spec = h_spec - vb;
    }
    if (w_spec == CB_LEN_AUTO && h_spec == CB_LEN_AUTO) {
        cw = intr_w;
        ch = intr_h;
    } else if (w_spec != CB_LEN_AUTO && h_spec == CB_LEN_AUTO) {
        cw = w_spec;
        ch = intr_w > 0.0f ? cw * intr_h / intr_w : intr_h;
    } else if (w_spec == CB_LEN_AUTO && h_spec != CB_LEN_AUTO) {
        ch = h_spec;
        cw = intr_h > 0.0f ? ch * intr_w / intr_h : intr_w;
    } else {
        cw = w_spec;
        ch = h_spec;
    }
    if (cw < 0.0f) cw = 0.0f;
    if (ch < 0.0f) ch = 0.0f;
    *out_w = cw;
    *out_h = ch;
    *out_has_h = 1;
}

void cb_lay_resolve_replaced(CbLayoutCtx *ctx, uint32_t box, float cb_w, float *out_content_w,
                             float *out_content_h) {
    int has_h = 0;
    cb_lay_replaced_sizes(ctx, box, cb_w, out_content_w, out_content_h, &has_h);
}

/* ------------------------------------------------------------------ */
/* Margin collapsing helpers                                           */
/* ------------------------------------------------------------------ */

static int cb_lay_top_collapse_allowed(CbLayoutCtx *ctx, uint32_t box) {
    CbBoxStyle *st = cb_lay_bstyle(ctx, box);
    if (!st) return 0;
    if (st->is_bfc) return 0;
    if (st->border[0] > 0.0f || st->padding[0] > 0.0f) return 0;
    return 1;
}

static int cb_lay_bottom_collapse_allowed(CbLayoutCtx *ctx, uint32_t box) {
    CbBoxStyle *st = cb_lay_bstyle(ctx, box);
    if (!st) return 0;
    if (st->is_bfc) return 0;
    if (st->border[2] > 0.0f || st->padding[2] > 0.0f) return 0;
    if (!(st->height == CB_LEN_AUTO && st->height_pct <= 0.0f)) return 0;
    return 1;
}

static uint32_t cb_lay_first_inflow_child(CbLayoutCtx *ctx, uint32_t box) {
    CbBox *b = cb_lay_box(ctx, box);
    uint32_t c;
    if (!b) return CB_INDEX_NONE;
    c = b->first_child;
    while (c != CB_INDEX_NONE) {
        CbBox *cb = cb_lay_box(ctx, c);
        CbBoxStyle *cs = cb_lay_bstyle(ctx, c);
        if (cb && cs && !(cb->flags & CB_BOX_F_OUT_OF_FLOW) && !cs->inline_level && cs->disp != CB_DISP_TEXT) {
            return c;
        }
        c = cb ? cb->next_sibling : CB_INDEX_NONE;
    }
    return CB_INDEX_NONE;
}

static uint32_t cb_lay_last_inflow_child(CbLayoutCtx *ctx, uint32_t box) {
    CbBox *b = cb_lay_box(ctx, box);
    uint32_t c;
    if (!b) return CB_INDEX_NONE;
    c = b->last_child;
    while (c != CB_INDEX_NONE) {
        CbBox *cb = cb_lay_box(ctx, c);
        CbBoxStyle *cs = cb_lay_bstyle(ctx, c);
        if (cb && cs && !(cb->flags & CB_BOX_F_OUT_OF_FLOW) && !cs->inline_level && cs->disp != CB_DISP_TEXT) {
            return c;
        }
        c = cb ? cb->prev_sibling : CB_INDEX_NONE;
    }
    return CB_INDEX_NONE;
}

float cb_lay_eff_mt(CbLayoutCtx *ctx, uint32_t box) {
    CbBoxStyle *st = cb_lay_bstyle(ctx, box);
    uint32_t first;
    if (!st) return 0.0f;
    if (!cb_lay_top_collapse_allowed(ctx, box)) return st->margin[0];
    first = cb_lay_first_inflow_child(ctx, box);
    if (first == CB_INDEX_NONE) return st->margin[0];
    return cb_collapse_margins(st->margin[0], cb_lay_eff_mt(ctx, first));
}

float cb_lay_eff_mb(CbLayoutCtx *ctx, uint32_t box) {
    CbBoxStyle *st = cb_lay_bstyle(ctx, box);
    uint32_t last;
    if (!st) return 0.0f;
    if (!cb_lay_bottom_collapse_allowed(ctx, box)) return st->margin[2];
    last = cb_lay_last_inflow_child(ctx, box);
    if (last == CB_INDEX_NONE) return st->margin[2];
    return cb_collapse_margins(st->margin[2], cb_lay_eff_mb(ctx, last));
}

/* ------------------------------------------------------------------ */
/* Intrinsic (max-content) width                                       */
/* ------------------------------------------------------------------ */

static float cb_lay_child_outer_intrinsic(CbLayoutCtx *ctx, uint32_t child, float avail) {
    CbBoxStyle *cs = cb_lay_bstyle(ctx, child);
    float w;
    if (!cs) return 0.0f;
    w = cb_lay_intrinsic_width(ctx, child, avail);
    w += cs->border[1] + cs->border[3] + cs->padding[1] + cs->padding[3];
    w += cs->margin[1] + cs->margin[3];
    return w;
}

float cb_lay_intrinsic_width(CbLayoutCtx *ctx, uint32_t box, float avail) {
    CbBox *b = cb_lay_box(ctx, box);
    CbBoxStyle *st = cb_lay_bstyle(ctx, box);
    uint32_t c;
    float best = 0.0f;
    if (!b || !st) return 0.0f;
    if (st->width_pct > 0.0f) return avail * st->width_pct;
    if (st->width != CB_LEN_AUTO) {
        float w = st->width;
        if (st->box_sizing == 1)
            w -= st->border[1] + st->border[3] + st->padding[1] + st->padding[3];
        return w > 0.0f ? w : 0.0f;
    }
    if (st->disp == CB_DISP_IMAGE) {
        if (st->img_attr_w > 0.0f) return st->img_attr_w;
        return st->img_w;
    }
    if (st->disp == CB_DISP_TEXT || b->type == CB_BOX_TEXT) {
        return cb_lay_inline_max_content(ctx, box);
    }
    if (b->type == CB_BOX_ANONYMOUS || st->disp == CB_DISP_INLINE) {
        /* Sum inline children without wrapping. */
        float sum = 0.0f;
        c = b->first_child;
        while (c != CB_INDEX_NONE) {
            CbBox *cb = cb_lay_box(ctx, c);
            CbBoxStyle *cs = cb_lay_bstyle(ctx, c);
            if (cb && cs) {
                if (cs->disp == CB_DISP_TEXT || cb->type == CB_BOX_TEXT) {
                    sum += cb_lay_inline_max_content(ctx, c);
                } else if (cs->disp == CB_DISP_INLINE) {
                    sum += cb_lay_intrinsic_width(ctx, c, avail) + cs->border[1] + cs->border[3] +
                           cs->padding[1] + cs->padding[3];
                } else {
                    sum += cb_lay_child_outer_intrinsic(ctx, c, avail);
                }
            }
            c = cb ? cb->next_sibling : CB_INDEX_NONE;
        }
        return sum;
    }
    if (st->disp == CB_DISP_FLEX) {
        int row = (st->flex_direction == CB_FLEX_ROW || st->flex_direction == CB_FLEX_ROW_REVERSE);
        c = b->first_child;
        while (c != CB_INDEX_NONE) {
            CbBox *cb = cb_lay_box(ctx, c);
            CbBoxStyle *cs = cb_lay_bstyle(ctx, c);
            if (cb && cs && !(cb->flags & CB_BOX_F_OUT_OF_FLOW)) {
                float cw = cb_lay_child_outer_intrinsic(ctx, c, avail);
                if (row) {
                    best += cw + st->column_gap;
                } else if (cw > best) {
                    best = cw;
                }
            }
            c = cb ? cb->next_sibling : CB_INDEX_NONE;
        }
        if (row) {
            /* subtract the trailing gap */
            if (best > 0.0f && st->column_gap > 0.0f && b->child_count > 0) best -= st->column_gap;
            return best;
        }
        return best;
    }
    c = b->first_child;
    while (c != CB_INDEX_NONE) {
        CbBox *cb = cb_lay_box(ctx, c);
        CbBoxStyle *cs = cb_lay_bstyle(ctx, c);
        if (cb && cs && !(cb->flags & CB_BOX_F_OUT_OF_FLOW) && !cs->inline_level) {
            float cw = cb_lay_child_outer_intrinsic(ctx, c, avail);
            if (cw > best) best = cw;
        }
        c = cb ? cb->next_sibling : CB_INDEX_NONE;
    }
    return best;
}

float cb_lay_outer_h(CbLayoutCtx *ctx, uint32_t box) {
    CbBox *b = cb_lay_box(ctx, box);
    CbBoxStyle *st = cb_lay_bstyle(ctx, box);
    if (!b || !st) return 0.0f;
    return b->rect.h + st->margin[0] + st->margin[2];
}

/* ------------------------------------------------------------------ */
/* Normal-flow placement of a block-level box                          */
/* ------------------------------------------------------------------ */

void cb_lay_layout_box_at(CbLayoutCtx *ctx, uint32_t box, float x, float y, float cb_w) {
    CbBox *b = cb_lay_box(ctx, box);
    CbBoxStyle *st = cb_lay_bstyle(ctx, box);
    float ml, mr, bl, br, pl, pr, vb, hb, noncontent;
    float content_w = 0.0f, content_h = 0.0f;
    int has_h = 0;
    int shrink = 0;
    float border_x, border_y;
    if (!b || !st) return;

    ml = st->margin_auto[3] ? 0.0f : st->margin[3];
    mr = st->margin_auto[1] ? 0.0f : st->margin[1];
    bl = st->border[3];
    br = st->border[1];
    pl = st->padding[3];
    pr = st->padding[1];
    vb = st->border[0] + st->border[2] + st->padding[0] + st->padding[2];
    hb = bl + br + pl + pr;
    noncontent = ml + mr + hb;

    if (st->disp == CB_DISP_IMAGE) {
        cb_lay_replaced_sizes(ctx, box, cb_w, &content_w, &content_h, &has_h);
    } else if (st->disp == CB_DISP_INLINE_BLOCK || (st->disp == CB_DISP_FLEX && st->inline_level)) {
        shrink = 1;
    } else if (st->width_pct > 0.0f || st->width != CB_LEN_AUTO) {
        shrink = 0;
    }

    if (st->disp != CB_DISP_IMAGE) {
        float spec = CB_LEN_AUTO;
        if (st->width_pct > 0.0f) spec = cb_w * st->width_pct;
        else if (st->width != CB_LEN_AUTO) spec = st->width;
        if (spec != CB_LEN_AUTO) {
            content_w = spec;
            if (st->box_sizing == 1) content_w -= hb;
            if (content_w < 0.0f) content_w = 0.0f;
        } else if (shrink) {
            float avail = cb_w - noncontent;
            float intr;
            if (avail < 0.0f) avail = 0.0f;
            intr = cb_lay_intrinsic_width(ctx, box, cb_w);
            content_w = intr > avail ? avail : intr;
            if (content_w < 0.0f) content_w = 0.0f;
        } else {
            content_w = cb_w - noncontent;
            if (content_w < 0.0f) content_w = 0.0f;
        }
    }

    /* min/max width (content box). */
    {
        float max_w = st->max_w;
        float min_w = st->min_w;
        if (st->box_sizing == 1) {
            if (max_w < CB_LEN_HUGE * 0.5f) max_w -= hb;
            min_w -= hb;
        }
        if (max_w < 0.0f) max_w = 0.0f;
        if (min_w < 0.0f) min_w = 0.0f;
        if (content_w > max_w) content_w = max_w;
        if (content_w < min_w) content_w = min_w;
    }

    /* Horizontal auto margins: centre / right-align a sized box. */
    {
        int auto_l = st->margin_auto[3];
        int auto_r = st->margin_auto[1];
        float fixed_spec = (st->width_pct > 0.0f || st->width != CB_LEN_AUTO || st->disp == CB_DISP_IMAGE);
        if (auto_l || auto_r) {
            if (fixed_spec || shrink) {
                float leftover = cb_w - (content_w + hb) - (auto_l ? 0.0f : st->margin[3]) -
                                 (auto_r ? 0.0f : st->margin[1]);
                if (leftover < 0.0f) leftover = 0.0f;
                if (auto_l && auto_r) {
                    ml = leftover * 0.5f;
                    mr = leftover - ml;
                } else if (auto_l) {
                    ml = leftover;
                } else {
                    mr = leftover;
                }
            } else {
                ml = auto_l ? 0.0f : st->margin[3];
                mr = auto_r ? 0.0f : st->margin[1];
            }
        }
    }

    border_x = x + ml;
    border_y = y;

    if (st->disp != CB_DISP_IMAGE) {
        if (st->height_pct > 0.0f) {
            has_h = 0;
        } else if (st->height != CB_LEN_AUTO) {
            content_h = st->height;
            if (st->box_sizing == 1) content_h -= vb;
            if (content_h < 0.0f) content_h = 0.0f;
            has_h = 1;
        }
    }

    cb_lay_set_skeleton(ctx, box, border_x, border_y, content_w, has_h ? content_h : 0.0f);
    /* Preserve resolved used margins on the box (auto margins resolved). */
    b->margin.left = ml;
    b->margin.right = mr;
    cb_lay_layout_contents(ctx, box, has_h, content_h);
}

void cb_lay_layout_forced(CbLayoutCtx *ctx, uint32_t box, float border_x, float border_y,
                          float content_w, int force_h, float content_h) {
    CbBox *b = cb_lay_box(ctx, box);
    if (!b) return;
    if (content_w < 0.0f) content_w = 0.0f;
    cb_lay_set_skeleton(ctx, box, border_x, border_y, content_w, force_h ? content_h : 0.0f);
    cb_lay_layout_contents(ctx, box, force_h, content_h);
}

/* ------------------------------------------------------------------ */
/* Content layout dispatch                                             */
/* ------------------------------------------------------------------ */

static void cb_lay_apply_height_limits(CbLayoutCtx *ctx, uint32_t box, float *content_h) {
    CbBoxStyle *st = cb_lay_bstyle(ctx, box);
    float vb = st->border[0] + st->border[2] + st->padding[0] + st->padding[2];
    float min_h = st->min_h;
    float max_h = st->max_h;
    if (st->box_sizing == 1) {
        min_h -= vb;
        if (max_h < CB_LEN_HUGE * 0.5f) max_h -= vb;
    }
    if (min_h < 0.0f) min_h = 0.0f;
    if (max_h < 0.0f) max_h = 0.0f;
    if (*content_h < min_h) *content_h = min_h;
    if (*content_h > max_h) *content_h = max_h;
}

void cb_lay_layout_contents(CbLayoutCtx *ctx, uint32_t box, int force_h, float forced_h) {
    CbBox *b = cb_lay_box(ctx, box);
    CbBoxStyle *st = cb_lay_bstyle(ctx, box);
    float content_h;
    float vb;
    if (!b || !st) return;
    vb = b->border.top + b->border.bottom + b->padding.top + b->padding.bottom;

    if (b->type == CB_BOX_ANONYMOUS) {
        cb_lay_inline_context(ctx, box);
        content_h = b->content.h;
    } else if (st->disp == CB_DISP_IMAGE) {
        if (force_h) {
            content_h = forced_h;
        } else {
            float intr_w = st->img_w > 0.0f ? st->img_w : 300.0f;
            float intr_h = st->img_h > 0.0f ? st->img_h : 150.0f;
            content_h = intr_w > 0.0f ? b->content.w * intr_h / intr_w : intr_h;
        }
    } else if (st->disp == CB_DISP_FLEX) {
        cb_lay_flex_container(ctx, box);
        content_h = b->content.h;
        if (force_h) content_h = forced_h;
    } else {
        cb_lay_block_children(ctx, box, force_h || (st->height != CB_LEN_AUTO && st->height_pct <= 0.0f));
        content_h = b->content.h;
        if (force_h) content_h = forced_h;
    }

    cb_lay_apply_height_limits(ctx, box, &content_h);
    b->content.h = content_h;
    b->rect.h = content_h + vb;

    if (st->position == CB_POS_RELATIVE) cb_lay_apply_relative(ctx, box);
}

/* ------------------------------------------------------------------ */
/* Block container children                                            */
/* ------------------------------------------------------------------ */

void cb_lay_block_children(CbLayoutCtx *ctx, uint32_t box, int height_fixed) {
    CbBox *b = cb_lay_box(ctx, box);
    CbBoxStyle *st = cb_lay_bstyle(ctx, box);
    uint32_t c;
    uint32_t last_inflow = CB_INDEX_NONE;
    int have_prev = 0;
    float prev_bottom = 0.0f;
    float prev_mb = 0.0f;
    float cursor_y;
    float used;
    int first = 1;
    int parent_collapse_top;
    int parent_collapse_bottom;
    if (!b || !st) return;

    parent_collapse_top = !st->is_bfc && st->border[0] == 0.0f && st->padding[0] == 0.0f;
    parent_collapse_bottom = parent_collapse_top && st->border[2] == 0.0f &&
                             st->padding[2] == 0.0f && !height_fixed;

    if (parent_collapse_bottom) last_inflow = cb_lay_last_inflow_child(ctx, box);

    cursor_y = b->content.y;
    c = b->first_child;
    while (c != CB_INDEX_NONE) {
        CbBox *cb = cb_lay_box(ctx, c);
        CbBoxStyle *cs = cb_lay_bstyle(ctx, c);
        uint32_t next_c;
        if (!cb || !cs) break;
        next_c = cb->next_sibling;
        if (cb->flags & CB_BOX_F_OUT_OF_FLOW) {
            cs->static_x = b->content.x;
            cs->static_y = cursor_y;
            cb_lay_record_abspos(ctx, c);
            c = next_c;
            continue;
        }
        if (cs->inline_level) {
            /* Should have been wrapped in an anonymous block; skip defensively. */
            c = next_c;
            continue;
        }
        {
            float mt = cb_lay_eff_mt(ctx, c);
            float mb = cb_lay_eff_mb(ctx, c);
            float y;
            if (first && parent_collapse_top) mt = 0.0f;
            if (!have_prev) {
                y = b->content.y + mt;
            } else {
                y = prev_bottom + cb_collapse_margins(prev_mb, mt);
            }
            if (c == last_inflow && parent_collapse_bottom) mb = 0.0f;
            cb_lay_layout_box_at(ctx, c, b->content.x, y, b->content.w);
            {
                CbBox *laid = cb_lay_box(ctx, c);
                prev_bottom = y + (laid ? laid->rect.h : 0.0f);
            }
            prev_mb = mb;
            have_prev = 1;
            first = 0;
        }
        c = next_c;
    }
    used = have_prev ? (prev_bottom + prev_mb - b->content.y) : 0.0f;
    if (used < 0.0f) used = 0.0f;
    if (!height_fixed) {
        b->content.h = used;
        b->rect.h = used + b->border.top + b->border.bottom + b->padding.top + b->padding.bottom;
    }
}

/* ------------------------------------------------------------------ */
/* Scroll bounds                                                       */
/* ------------------------------------------------------------------ */

float cb_lay_compute_scroll(CbLayoutCtx *ctx, uint32_t box) {
    CbBox *b = cb_lay_box(ctx, box);
    uint32_t c;
    float bottom;
    float scroll;
    if (!b) return 0.0f;
    bottom = b->content.y + b->content.h;
    c = b->first_child;
    while (c != CB_INDEX_NONE) {
        CbBox *cb = cb_lay_box(ctx, c);
        cb_lay_compute_scroll(ctx, c);
        if (cb) {
            float cb_bottom = cb->rect.y + cb->rect.h + cb->margin.bottom;
            if (cb_bottom > bottom) bottom = cb_bottom;
        }
        c = cb ? cb->next_sibling : CB_INDEX_NONE;
    }
    scroll = bottom - b->content.y;
    if (scroll < b->content.h) scroll = b->content.h;
    if (scroll < 0.0f) scroll = 0.0f;
    b->scroll_height = scroll;
    return scroll;
}
