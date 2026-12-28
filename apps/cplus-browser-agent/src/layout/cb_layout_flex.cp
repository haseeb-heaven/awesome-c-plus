/* cb_layout_flex.cp — single-line flex layout: row/column direction,
 * grow/shrink/basis, justify-content, align-fitems/align-self, gap.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "../include/cb_layout.hp"
#include "cb_layout_internal.hp"

typedef struct CbFlexItem {
    uint32_t box;
    float m0; /* top */
    float m1; /* right */
    float m2; /* bottom */
    float m3; /* left */
    uint8_t has_align;
    float pad_main;  /* padding + border on main axis (both sides) */
    float pad_cross;
    float pad_l, pad_r, pad_t, pad_b; /* border + padding per side */
    float base_main;
    float main_size;
    float content_cross;
    int has_cross;
    float outer_main;
    float outer_cross;
    uint8_t align;
    uint8_t stretch;
} CbFlexItem;


static CbFlexItem *cb_fi(CbFlexItem *base, uint32_t i) {
    return base + i;
}

static float cb_flex_clamp_len(float v, float lo, float hi) {
    if (v < lo) v = lo;
    if (v > hi) v = hi;
    return v;
}

static float cb_flex_main_len(CbLayoutCtx *ctx, uint32_t box, CbBoxStyle *st, int row, float base) {
    float hb = st->border[1] + st->border[3] + st->padding[1] + st->padding[3];
    float vb = st->border[0] + st->border[2] + st->padding[0] + st->padding[2];
    float spec = CB_LEN_AUTO;
    if (row) {
        if (st->width_pct > 0.0f) spec = base * st->width_pct;
        else if (st->width != CB_LEN_AUTO) spec = st->width;
        if (spec == CB_LEN_AUTO && st->flex_basis != CB_LEN_AUTO) spec = st->flex_basis;
        if (spec != CB_LEN_AUTO) return spec - (st->box_sizing == 1 ? hb : 0.0f);
        return cb_lay_intrinsic_width(ctx, box, base);
    }
    if (st->height != CB_LEN_AUTO && st->height_pct <= 0.0f) {
        spec = st->height;
    } else if (st->flex_basis != CB_LEN_AUTO) {
        spec = st->flex_basis;
    }
    if (spec != CB_LEN_AUTO) return spec - (st->box_sizing == 1 ? vb : 0.0f);
    return -1.0f; /* needs content measurement */
}

static void cb_flex_justify(CbBoxStyle *st, uint32_t n, float leftover, float *out_off,
                            float *out_gap) {
    float off = 0.0f, gap = 0.0f;
    if (n == 0) {
        *out_off = 0.0f;
        *out_gap = 0.0f;
        return;
    }
    if (leftover < 0.0f && st->justify != CB_JUSTIFY_END && st->justify != CB_JUSTIFY_CENTER) {
        leftover = 0.0f;
    }
    switch (st->justify) {
        case CB_JUSTIFY_END:
            off = leftover;
            break;
        case CB_JUSTIFY_CENTER:
            off = leftover * 0.5f;
            break;
        case CB_JUSTIFY_SPACE_BETWEEN:
            if (leftover > 0.0f && n > 1) gap = leftover / (float)(n - 1);
            break;
        case CB_JUSTIFY_SPACE_AROUND:
            if (leftover > 0.0f) {
                gap = leftover / (float)n;
                off = gap * 0.5f;
            }
            break;
        case CB_JUSTIFY_SPACE_EVENLY:
            if (leftover > 0.0f) {
                gap = leftover / (float)(n + 1);
                off = gap;
            }
            break;
        default:
            off = 0.0f;
            break;
    }
    *out_off = off;
    *out_gap = gap;
}

static uint8_t cb_flex_item_align(CbLayoutCtx *ctx, CbFlexItem *it, CbBoxStyle *container_st) {
    CbBoxStyle *is = cb_lay_bstyle(ctx, it->box);
    if (is && is->align_self != 255) return is->align_self;
    return container_st->align_items;
}

static void cb_flex_resolve_margins(CbBoxStyle *st, CbFlexItem *it) {
    int i;
    float m;
    for (i = 0; i < 4; i++) {
        m = (st->margin_auto[i] && st->position < CB_POS_ABSOLUTE) ? 0.0f : st->margin[i];
        if (i == 0) it->m0 = m;
        else if (i == 1) it->m1 = m;
        else if (i == 2) it->m2 = m;
        else it->m3 = m;
    }
}

void cb_lay_flex_container(CbLayoutCtx *ctx, uint32_t box) {
    CbBox *b = cb_lay_box(ctx, box);
    CbBoxStyle *st = cb_lay_bstyle(ctx, box);
    uint32_t n = 0;
    uint32_t cap = 0;
    uint32_t c;
    uint32_t i;
    int row;
    int reverse;
    int h_def;
    float cont_w, cont_h;
    float gap_main;
    float total_outer;
    float free_space;
    float grow_sum = 0.0f, shrink_sum = 0.0f;
    if (!b || !st) return;
    cap = b->child_count + 1;
    CbFlexItem *fitems = (CbFlexItem *)malloc((size_t)cap * sizeof(CbFlexItem));
    if (!fitems) return;

    row = (st->flex_direction == CB_FLEX_ROW || st->flex_direction == CB_FLEX_ROW_REVERSE);
    reverse = (st->flex_direction == CB_FLEX_ROW_REVERSE || st->flex_direction == CB_FLEX_COLUMN_REVERSE);
    cont_w = b->content.w;
    cont_h = b->content.h;
    h_def = ((st->height != CB_LEN_AUTO && st->height_pct <= 0.0f) || cont_h > 0.0f) ? 1 : 0;
    gap_main = row ? st->column_gap : st->row_gap;

    c = b->first_child;
    while (c != CB_INDEX_NONE) {
        CbBox *cb = cb_lay_box(ctx, c);
        CbBoxStyle *cs = cb_lay_bstyle(ctx, c);
        uint32_t next_c;
        if (!cb || !cs) break;
        next_c = cb->next_sibling;
        if (cb->flags & CB_BOX_F_OUT_OF_FLOW) {
            cs->static_x = b->content.x;
            cs->static_y = b->content.y;
            cb_lay_record_abspos(ctx, c);
        } else {
            if (n >= cap) {
                c = next_c;
                continue;
            }
            memset(&(*cb_fi(fitems, n)), 0, sizeof(CbFlexItem));
            (*cb_fi(fitems, n)).box = c;
            cb_flex_resolve_margins(cs, &(*cb_fi(fitems, n)));
            (*cb_fi(fitems, n)).pad_l = cs->border[3] + cs->padding[3];
            (*cb_fi(fitems, n)).pad_r = cs->border[1] + cs->padding[1];
            (*cb_fi(fitems, n)).pad_t = cs->border[0] + cs->padding[0];
            (*cb_fi(fitems, n)).pad_b = cs->border[2] + cs->padding[2];
            (*cb_fi(fitems, n)).pad_main = row ? (*cb_fi(fitems, n)).pad_l + (*cb_fi(fitems, n)).pad_r : (*cb_fi(fitems, n)).pad_t + (*cb_fi(fitems, n)).pad_b;
            (*cb_fi(fitems, n)).pad_cross = row ? (*cb_fi(fitems, n)).pad_t + (*cb_fi(fitems, n)).pad_b : (*cb_fi(fitems, n)).pad_l + (*cb_fi(fitems, n)).pad_r;
            (*cb_fi(fitems, n)).align = cb_flex_item_align(ctx, &(*cb_fi(fitems, n)), st);
            n++;
        }
        c = next_c;
    }

    if (row) {
        /* 1) base main sizes (content width). */
        for (i = 0; i < n; i++) {
            CbBoxStyle *cs = cb_lay_bstyle(ctx, (*cb_fi(fitems, i)).box);
            float base = cb_flex_main_len(ctx, (*cb_fi(fitems, i)).box, cs, 1, cont_w);
            float hb = (*cb_fi(fitems, i)).pad_main;
            if (base < 0.0f) base = 0.0f;
            if (cs->box_sizing == 1 && (cs->width != CB_LEN_AUTO || cs->width_pct > 0.0f)) {
                /* already subtracted in cb_flex_main_len */
            }
            (void)hb;
            (*cb_fi(fitems, i)).base_main = base;
            (*cb_fi(fitems, i)).main_size = base;
            (*cb_fi(fitems, i)).outer_main = base + hb + (*cb_fi(fitems, i)).m1 + (*cb_fi(fitems, i)).m3;
            grow_sum += cs->flex_grow;
            shrink_sum += cs->flex_shrink * base;
        }
        total_outer = 0.0f;
        for (i = 0; i < n; i++) total_outer += (*cb_fi(fitems, i)).outer_main;
        if (n > 1) total_outer += gap_main * (float)(n - 1);
        free_space = cont_w - total_outer;
        if (free_space > 0.0f && grow_sum > 0.0f) {
            for (i = 0; i < n; i++) {
                CbBoxStyle *cs = cb_lay_bstyle(ctx, (*cb_fi(fitems, i)).box);
                (*cb_fi(fitems, i)).main_size += free_space * (cs->flex_grow / grow_sum);
            }
        } else if (free_space < 0.0f && shrink_sum > 0.0f) {
            for (i = 0; i < n; i++) {
                CbBoxStyle *cs = cb_lay_bstyle(ctx, (*cb_fi(fitems, i)).box);
                float scaled = cs->flex_shrink * (*cb_fi(fitems, i)).base_main;
                (*cb_fi(fitems, i)).main_size += free_space * (scaled / shrink_sum);
                if ((*cb_fi(fitems, i)).main_size < 0.0f) (*cb_fi(fitems, i)).main_size = 0.0f;
            }
        }
        for (i = 0; i < n; i++) {
            (*cb_fi(fitems, i)).outer_main = (*cb_fi(fitems, i)).main_size + (*cb_fi(fitems, i)).pad_main + (*cb_fi(fitems, i)).m1 +
                                  (*cb_fi(fitems, i)).m3;
        }
        total_outer = 0.0f;
        for (i = 0; i < n; i++) total_outer += (*cb_fi(fitems, i)).outer_main;
        if (n > 1) total_outer += gap_main * (float)(n - 1);
        free_space = cont_w - total_outer;
        {
            float off = 0.0f, extra_gap = 0.0f;
            float cursor;
            float max_cross = 0.0f;
            cb_flex_justify(st, n, free_space, &off, &extra_gap);
            cursor = off;
            for (i = 0; i < n; i++) {
                CbBoxStyle *cs = cb_lay_bstyle(ctx, (*cb_fi(fitems, i)).box);
                CbBox *cb = cb_lay_box(ctx, (*cb_fi(fitems, i)).box);
                float content_cross = 0.0f;
                int has_cross = 0;
                float border_x, border_y, outer_cross, dy;
                if (h_def && (*cb_fi(fitems, i)).align == CB_ALIGN_STRETCH) {
                    content_cross = cont_h - (*cb_fi(fitems, i)).pad_cross - (*cb_fi(fitems, i)).m0 - (*cb_fi(fitems, i)).m2;
                    if (content_cross < 0.0f) content_cross = 0.0f;
                    has_cross = 1;
                } else if (cs->height_pct > 0.0f && h_def) {
                    content_cross = cont_h * cs->height_pct -
                                    (cs->box_sizing == 1 ? (*cb_fi(fitems, i)).pad_cross : 0.0f);
                    if (content_cross < 0.0f) content_cross = 0.0f;
                    has_cross = 1;
                } else if (cs->height != CB_LEN_AUTO && cs->height_pct <= 0.0f) {
                    content_cross = cs->height - (cs->box_sizing == 1 ? (*cb_fi(fitems, i)).pad_cross : 0.0f);
                    if (content_cross < 0.0f) content_cross = 0.0f;
                    has_cross = 1;
                }
                if (reverse) {
                    border_x = b->content.x + cont_w - (cursor + (*cb_fi(fitems, i)).outer_main) +
                               (*cb_fi(fitems, i)).m3;
                } else {
                    border_x = b->content.x + cursor + (*cb_fi(fitems, i)).m3;
                }
                border_y = b->content.y + (*cb_fi(fitems, i)).m0;
                cb_lay_layout_forced(ctx, (*cb_fi(fitems, i)).box, border_x, border_y, (*cb_fi(fitems, i)).main_size,
                                     has_cross, content_cross);
                cb = cb_lay_box(ctx, (*cb_fi(fitems, i)).box);
                if (!cb) {
                    cursor += (*cb_fi(fitems, i)).outer_main + gap_main + extra_gap;
                    continue;
                }
                outer_cross = (*cb_fi(fitems, i)).m0 + cb->rect.h + (*cb_fi(fitems, i)).m2;
                dy = 0.0f;
                if (!has_cross && h_def) {
                    if ((*cb_fi(fitems, i)).align == CB_ALIGN_END) {
                        dy = (cont_h - outer_cross) - (*cb_fi(fitems, i)).m0;
                    } else if ((*cb_fi(fitems, i)).align == CB_ALIGN_CENTER) {
                        dy = (cont_h - outer_cross) * 0.5f;
                    }
                } else if (!h_def && (*cb_fi(fitems, i)).align == CB_ALIGN_CENTER) {
                    /* cross container size not known yet; align to start */
                    dy = 0.0f;
                }
                if (dy != 0.0f) cb_lay_shift_subtree(ctx, (*cb_fi(fitems, i)).box, 0.0f, dy);
                if (outer_cross > max_cross) max_cross = outer_cross;
                cursor += (*cb_fi(fitems, i)).outer_main + gap_main + extra_gap;
            }
            if (!h_def) {
                b->content.h = max_cross;
                b->rect.h = max_cross + b->border.top + b->border.bottom + b->padding.top +
                            b->padding.bottom;
            }
        }
    } else {
        /* Column direction. */
        for (i = 0; i < n; i++) {
            CbBoxStyle *cs = cb_lay_bstyle(ctx, (*cb_fi(fitems, i)).box);
            float cross_spec = CB_LEN_AUTO;
            float content_w;
            float main_len;
            if ((*cb_fi(fitems, i)).align == CB_ALIGN_STRETCH && cs->width == CB_LEN_AUTO && cs->width_pct <= 0.0f) {
                content_w = cont_w - (*cb_fi(fitems, i)).pad_l - (*cb_fi(fitems, i)).pad_r - (*cb_fi(fitems, i)).m1 -
                            (*cb_fi(fitems, i)).m3;
                if (content_w < 0.0f) content_w = 0.0f;
            } else if (cs->width_pct > 0.0f) {
                content_w = cont_w * cs->width_pct -
                            (cs->box_sizing == 1 ? (*cb_fi(fitems, i)).pad_l + (*cb_fi(fitems, i)).pad_r : 0.0f);
            } else if (cs->width != CB_LEN_AUTO) {
                cross_spec = cs->width;
                content_w = cross_spec -
                            (cs->box_sizing == 1 ? (*cb_fi(fitems, i)).pad_l + (*cb_fi(fitems, i)).pad_r : 0.0f);
            } else {
                content_w = cb_lay_intrinsic_width(ctx, (*cb_fi(fitems, i)).box, cont_w);
                {
                    float lim = cont_w - (*cb_fi(fitems, i)).pad_l - (*cb_fi(fitems, i)).pad_r - (*cb_fi(fitems, i)).m1 -
                                (*cb_fi(fitems, i)).m3;
                    if (lim < 0.0f) lim = 0.0f;
                    if (content_w > lim) content_w = lim;
                }
            }
            if (content_w < 0.0f) content_w = 0.0f;
            (*cb_fi(fitems, i)).content_cross = content_w;
            (*cb_fi(fitems, i)).outer_cross = content_w + (*cb_fi(fitems, i)).pad_l + (*cb_fi(fitems, i)).pad_r +
                                   (*cb_fi(fitems, i)).m1 + (*cb_fi(fitems, i)).m3;
            main_len = cb_flex_main_len(ctx, (*cb_fi(fitems, i)).box, cs, 0, cont_w);
            if (main_len < 0.0f) {
                float cbx = b->content.x + (*cb_fi(fitems, i)).m3;
                int saved_measure = ctx->in_measure;
                ctx->in_measure = 1;
                cb_lay_layout_forced(ctx, (*cb_fi(fitems, i)).box, cbx, b->content.y, content_w, 0, 0.0f);
                ctx->in_measure = saved_measure;
                {
                    CbBox *cb = cb_lay_box(ctx, (*cb_fi(fitems, i)).box);
                    main_len = cb ? (cb->rect.h - (*cb_fi(fitems, i)).pad_t - (*cb_fi(fitems, i)).pad_b) : 0.0f;
                }
                if (main_len < 0.0f) main_len = 0.0f;
            }
            (*cb_fi(fitems, i)).base_main = main_len;
            (*cb_fi(fitems, i)).main_size = main_len;
            (*cb_fi(fitems, i)).outer_main = main_len + (*cb_fi(fitems, i)).pad_main + (*cb_fi(fitems, i)).m0 + (*cb_fi(fitems, i)).m2;
            grow_sum += cs->flex_grow;
            shrink_sum += cs->flex_shrink * main_len;
        }
        total_outer = 0.0f;
        for (i = 0; i < n; i++) total_outer += (*cb_fi(fitems, i)).outer_main;
        if (n > 1) total_outer += gap_main * (float)(n - 1);
        free_space = (h_def ? cont_h : total_outer) - total_outer;
        if (free_space > 0.0f && grow_sum > 0.0f) {
            for (i = 0; i < n; i++) {
                CbBoxStyle *cs = cb_lay_bstyle(ctx, (*cb_fi(fitems, i)).box);
                (*cb_fi(fitems, i)).main_size += free_space * (cs->flex_grow / grow_sum);
            }
        } else if (free_space < 0.0f && shrink_sum > 0.0f) {
            for (i = 0; i < n; i++) {
                CbBoxStyle *cs = cb_lay_bstyle(ctx, (*cb_fi(fitems, i)).box);
                float scaled = cs->flex_shrink * (*cb_fi(fitems, i)).base_main;
                (*cb_fi(fitems, i)).main_size += free_space * (scaled / shrink_sum);
                if ((*cb_fi(fitems, i)).main_size < 0.0f) (*cb_fi(fitems, i)).main_size = 0.0f;
            }
        }
        for (i = 0; i < n; i++) {
            (*cb_fi(fitems, i)).outer_main = (*cb_fi(fitems, i)).main_size + (*cb_fi(fitems, i)).pad_main + (*cb_fi(fitems, i)).m0 +
                                  (*cb_fi(fitems, i)).m2;
        }
        total_outer = 0.0f;
        for (i = 0; i < n; i++) total_outer += (*cb_fi(fitems, i)).outer_main;
        if (n > 1) total_outer += gap_main * (float)(n - 1);
        free_space = (h_def ? cont_h : total_outer) - total_outer;
        {
            float off = 0.0f, extra_gap = 0.0f;
            float cursor;
            float max_cross = 0.0f;
            cb_flex_justify(st, n, free_space, &off, &extra_gap);
            cursor = off;
            for (i = 0; i < n; i++) {
                float border_x, border_y;
                if (reverse) {
                    border_y = b->content.y + (h_def ? cont_h : total_outer) -
                               (cursor + (*cb_fi(fitems, i)).outer_main) + (*cb_fi(fitems, i)).m0;
                } else {
                    border_y = b->content.y + cursor + (*cb_fi(fitems, i)).m0;
                }
                if ((*cb_fi(fitems, i)).align == CB_ALIGN_END) {
                    border_x = b->content.x + cont_w - (*cb_fi(fitems, i)).m1 -
                               ((*cb_fi(fitems, i)).content_cross + (*cb_fi(fitems, i)).pad_l + (*cb_fi(fitems, i)).pad_r);
                } else if ((*cb_fi(fitems, i)).align == CB_ALIGN_CENTER) {
                    border_x = b->content.x +
                               (cont_w - (*cb_fi(fitems, i)).outer_cross) * 0.5f + (*cb_fi(fitems, i)).m3;
                } else {
                    border_x = b->content.x + (*cb_fi(fitems, i)).m3;
                }
                cb_lay_layout_forced(ctx, (*cb_fi(fitems, i)).box, border_x, border_y, (*cb_fi(fitems, i)).content_cross,
                                     1, (*cb_fi(fitems, i)).main_size);
                if ((*cb_fi(fitems, i)).outer_cross > max_cross) max_cross = (*cb_fi(fitems, i)).outer_cross;
                cursor += (*cb_fi(fitems, i)).outer_main + gap_main + extra_gap;
            }
            if (!h_def) {
                b->content.h = total_outer;
                b->rect.h = total_outer + b->border.top + b->border.bottom + b->padding.top +
                            b->padding.bottom;
            }
        }
    }

    free(fitems);
}
