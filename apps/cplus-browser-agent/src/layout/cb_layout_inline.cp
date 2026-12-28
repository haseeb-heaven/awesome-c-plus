/* cb_layout_inline.cp — inline formatting contexts: line boxes, word
 * wrapping at spaces, white-space handling, text-align and text runs.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "../include/cb_layout.hp"
#include "cb_layout_internal.hp"

enum {
    CB_ITEM_WORD = 0,
    CB_ITEM_SPACE = 1, /* collapsible */
    CB_ITEM_PSPACE = 2, /* preserved */
    CB_ITEM_ATOMIC = 3,
    CB_ITEM_BREAK = 4,
    CB_ITEM_PAD = 5
};

typedef struct CbInlineItem {
    uint8_t kind;
    uint8_t no_wrap;
    uint32_t box;
    const char *text;
    uint32_t len;
    float width;
    float ascent; /* effective ascent contribution (with half-leading) */
    float descent;
    float font_ascent;
    float font_descent;
    float outer_h;
    float margin_l;
    float margin_t;
    float border_w;
    float border_h;
    CbFontId font;
    float size_px;
    float x;
} CbInlineItem;

typedef struct CbItemList {
    CbInlineItem *items;
    uint32_t count;
    uint32_t cap;
} CbItemList;


static CbInlineItem *cb_line_item(CbInlineItem *items, uint32_t *line_idx, uint32_t k) {
    return items + line_idx[k];
}

static CPLUS_NULLABLE CbInlineItem *cb_items_push(CbItemList *list) {
    uint32_t cap;
    CbInlineItem *ni;
    if (list->count >= list->cap) {
        cap = list->cap ? list->cap * 2 : 64;
        ni = (CbInlineItem *)realloc(list->items, (size_t)cap * sizeof(CbInlineItem));
        if (!ni) return NULL;
        list->items = ni;
        list->cap = cap;
    }
    memset(&list->items[list->count], 0, sizeof(CbInlineItem));
    return &list->items[list->count++];
}

static int cb_is_collapsible_ws(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

/* ------------------------------------------------------------------ */
/* Max-content text measurement                                        */
/* ------------------------------------------------------------------ */

static float cb_lay_text_measure(CbLayoutCtx *ctx, uint32_t box) {
    CbBoxStyle *st = cb_lay_bstyle(ctx, box);
    CbBox *b = cb_lay_box(ctx, box);
    const char *raw;
    size_t len;
    if (!st || !b) return 0.0f;
    raw = cb_dom_text(ctx->dom, b->node);
    if (!raw || raw[0] == '\0') return 0.0f;
    len = strlen(raw);
    if (st->white_space == CB_WS_PRE || st->white_space == CB_WS_PRE_WRAP) {
        float best = 0.0f;
        size_t i, start = 0;
        for (i = 0; i <= len; i++) {
            if (i == len || raw[i] == '\n') {
                float w = cb_lay_measure_text(ctx, st->font, st->font_size, raw + start,
                                              (int)(i - start));
                if (w > best) best = w;
                start = i + 1;
            }
        }
        return best;
    }
    {
        char *tmp = (char *)malloc(len + 1);
        size_t o = 0, i = 0;
        float w;
        if (!tmp) return 0.0f;
        while (i < len) {
            if (cb_is_collapsible_ws(raw[i])) {
                while (i < len && cb_is_collapsible_ws(raw[i])) i++;
                if (o > 0 && i < len) tmp[o++] = ' ';
            } else {
                tmp[o++] = raw[i++];
            }
        }
        w = cb_lay_measure_text(ctx, st->font, st->font_size, tmp, (int)o);
        free(tmp);
        return w;
    }
}

float cb_lay_inline_max_content(CbLayoutCtx *ctx, uint32_t box) {
    CbBox *b = cb_lay_box(ctx, box);
    if (!b) return 0.0f;
    if (b->type == CB_BOX_TEXT) return cb_lay_text_measure(ctx, box);
    return cb_lay_intrinsic_width(ctx, box, CB_LEN_HUGE);
}

/* ------------------------------------------------------------------ */
/* Tokenisation                                                        */
/* ------------------------------------------------------------------ */

static void cb_lay_push_text_item(CbLayoutCtx *ctx, CbItemList *list, uint32_t box,
                                  CbBoxStyle *st, uint8_t kind, const char *s, uint32_t len) {
    CbInlineItem *it = cb_items_push(list);
    float asc, desc, half;
    if (!it) return;
    it->kind = kind;
    it->box = box;
    it->text = s;
    it->len = len;
    it->width = cb_lay_measure_text(ctx, st->font, st->font_size, s, (int)len);
    asc = st->fm.ascent;
    desc = st->fm.descent;
    half = (st->line_height - (asc + desc)) * 0.5f;
    it->ascent = asc + half;
    it->descent = desc + half;
    if (it->ascent < 0.0f) it->ascent = 0.0f;
    if (it->descent < 0.0f) it->descent = 0.0f;
    it->font_ascent = asc;
    it->font_descent = desc;
    it->font = st->font;
    it->size_px = st->font_size;
    it->no_wrap = (st->white_space == CB_WS_NOWRAP || st->white_space == CB_WS_PRE) ? 1 : 0;
}

static void cb_lay_tokenize_text(CbLayoutCtx *ctx, CbItemList *list, uint32_t box, CbBoxStyle *st,
                                 const char *raw) {
    size_t len;
    size_t i = 0;
    if (!raw) return;
    len = strlen(raw);
    if (st->white_space == CB_WS_PRE || st->white_space == CB_WS_PRE_WRAP) {
        size_t start = 0;
        while (i < len) {
            if (raw[i] == '\n') {
                CbInlineItem *br;
                if (i > start) cb_lay_push_text_item(ctx, list, box, st, CB_ITEM_PSPACE, raw + start,
                                                     (uint32_t)(i - start));
                br = cb_items_push(list);
                if (br) br->kind = CB_ITEM_BREAK;
                start = i + 1;
            }
            i++;
        }
        if (len > start) {
            cb_lay_push_text_item(ctx, list, box, st, CB_ITEM_PSPACE, raw + start,
                                  (uint32_t)(len - start));
        }
        return;
    }
    /* Collapsible whitespace; PRE_LINE also breaks on newlines. */
    while (i < len) {
        if (cb_is_collapsible_ws(raw[i])) {
            size_t j = i;
            int has_nl = 0;
            while (j < len && cb_is_collapsible_ws(raw[j])) {
                if (raw[j] == '\n') has_nl = 1;
                j++;
            }
            if (st->white_space == CB_WS_PRE_LINE && has_nl) {
                CbInlineItem *br = cb_items_push(list);
                if (br) br->kind = CB_ITEM_BREAK;
                /* whitespace around the newline collapses away */
                if (j < len && raw[j] != '\n') {
                    CbInlineItem *sp = cb_items_push(list);
                    if (sp) {
                        sp->kind = CB_ITEM_SPACE;
                        sp->box = box;
                    }
                }
            }
            {
                CbInlineItem *prev = list->count > 0 ? &list->items[list->count - 1] : NULL;
                if (!(st->white_space == CB_WS_PRE_LINE && has_nl)) {
                    if (!prev || prev->kind != CB_ITEM_SPACE) {
                        CbInlineItem *sp = cb_items_push(list);
                        if (sp) {
                            sp->kind = CB_ITEM_SPACE;
                            sp->box = box;
                            {
                                CbBoxStyle *tst = cb_lay_bstyle(ctx, box);
                                sp->width = cb_lay_measure_text(ctx, tst->font, tst->font_size, " ", 1);
                                sp->font = tst->font;
                                sp->size_px = tst->font_size;
                                sp->ascent = tst->fm.ascent;
                                sp->descent = tst->fm.descent;
                            }
                        }
                    }
                }
            }
            i = j;
        } else {
            size_t start = i;
            while (i < len && !cb_is_collapsible_ws(raw[i])) i++;
            cb_lay_push_text_item(ctx, list, box, st, CB_ITEM_WORD, raw + start,
                                  (uint32_t)(i - start));
        }
    }
}

/* ------------------------------------------------------------------ */
/* Item collection                                                     */
/* ------------------------------------------------------------------ */

static void cb_lay_collect_inline(CbLayoutCtx *ctx, uint32_t container, uint32_t box,
                                  CbItemList *list, float avail) {
    CbBox *b = cb_lay_box(ctx, box);
    CbBoxStyle *st = cb_lay_bstyle(ctx, box);
    uint32_t c;
    if (!b || !st) return;

    if (b->type == CB_BOX_TEXT || st->disp == CB_DISP_TEXT) {
        cb_lay_tokenize_text(ctx, list, box, st, cb_dom_text(ctx->dom, b->node));
        return;
    }
    if (st->disp == CB_DISP_INLINE) {
        const char *tag = cb_dom_tag(ctx->dom, b->node);
        if (strcmp(tag, "br") == 0) {
            CbInlineItem *br = cb_items_push(list);
            if (br) br->kind = CB_ITEM_BREAK;
            return;
        }
        if (st->border[3] + st->padding[3] > 0.0f) {
            CbInlineItem *pad = cb_items_push(list);
            if (pad) {
                pad->kind = CB_ITEM_PAD;
                pad->width = st->border[3] + st->padding[3];
            }
        }
        c = b->first_child;
        while (c != CB_INDEX_NONE) {
            CbBox *cb = cb_lay_box(ctx, c);
            cb_lay_collect_inline(ctx, container, c, list, avail);
            c = cb ? cb->next_sibling : CB_INDEX_NONE;
        }
        if (st->border[1] + st->padding[1] > 0.0f) {
            CbInlineItem *pad = cb_items_push(list);
            if (pad) {
                pad->kind = CB_ITEM_PAD;
                pad->width = st->border[1] + st->padding[1];
            }
        }
        return;
    }
    if (b->flags & CB_BOX_F_OUT_OF_FLOW) {
        CbBox *cb0 = cb_lay_box(ctx, container);
        st->static_x = cb0 ? cb0->content.x : 0.0f;
        st->static_y = cb0 ? cb0->content.y : 0.0f;
        cb_lay_record_abspos(ctx, box);
        return;
    }
    if (st->disp == CB_DISP_INLINE_BLOCK || st->disp == CB_DISP_IMAGE || st->disp == CB_DISP_FLEX) {
        CbInlineItem *it;
        CbBox *cb;
        /* Lay the atomic box out once so its size is known for line breaking. */
        cb_lay_layout_box_at(ctx, box, 0.0f, 0.0f, avail > 0.0f ? avail : 0.0f);
        cb = cb_lay_box(ctx, box);
        it = cb_items_push(list);
        if (!it || !cb) return;
        it->kind = CB_ITEM_ATOMIC;
        it->box = box;
        it->margin_l = cb->margin.left;
        it->margin_t = cb->margin.top;
        it->border_w = cb->rect.w;
        it->border_h = cb->rect.h;
        it->width = cb->margin.left + cb->rect.w + cb->margin.right;
        it->outer_h = cb->margin.top + cb->rect.h + cb->margin.bottom;
        it->ascent = it->outer_h;
        it->descent = 0.0f;
        return;
    }
    /* A block-level child inside an inline context: layout as an inline-block
     * atomic to keep the tree intact. */
    {
        CbInlineItem *it;
        CbBox *cb;
        cb_lay_layout_box_at(ctx, box, 0.0f, 0.0f, avail > 0.0f ? avail : 0.0f);
        cb = cb_lay_box(ctx, box);
        it = cb_items_push(list);
        if (!it || !cb) return;
        it->kind = CB_ITEM_ATOMIC;
        it->box = box;
        it->margin_l = cb->margin.left;
        it->margin_t = cb->margin.top;
        it->border_w = cb->rect.w;
        it->border_h = cb->rect.h;
        it->width = cb->margin.left + cb->rect.w + cb->margin.right;
        it->outer_h = cb->margin.top + cb->rect.h + cb->margin.bottom;
        it->ascent = it->outer_h;
        it->descent = 0.0f;
    }
}

/* ------------------------------------------------------------------ */
/* Line emission                                                       */
/* ------------------------------------------------------------------ */

static void cb_lay_textbox_union(CbLayoutCtx *ctx, uint32_t box, float x, float y, float w,
                                 float h) {
    CbBox *b = cb_lay_box(ctx, box);
    float x0, y0, x1, y1;
    if (!b) return;
    if (b->rect.x > CB_LEN_HUGE * 0.5f) {
        b->rect = cb_rect_make(x, y, w, h);
        return;
    }
    x0 = b->rect.x < x ? b->rect.x : x;
    y0 = b->rect.y < y ? b->rect.y : y;
    x1 = (b->rect.x + b->rect.w) > (x + w) ? (b->rect.x + b->rect.w) : (x + w);
    y1 = (b->rect.y + b->rect.h) > (y + h) ? (b->rect.y + b->rect.h) : (y + h);
    b->rect = cb_rect_make(x0, y0, x1 - x0, y1 - y0);
}

static float cb_lay_emit_line(CbLayoutCtx *ctx, uint32_t anon_box, CbInlineItem *items,
                              uint32_t *line_idx, uint32_t n, float line_top, float avail) {
    CbBox *ab = cb_lay_box(ctx, anon_box);
    CbBoxStyle *ast = cb_lay_bstyle(ctx, anon_box);
    float trail_start = n;
    float used_w = 0.0f;
    float line_ascent = 0.0f;
    float line_descent = 0.0f;
    float align_off = 0.0f;
    float baseline_y;
    float cursor;
    uint32_t i;
    if (!ab || !ast || n == 0) return 0.0f;

    /* Drop trailing collapsible spaces from layout. */
    while (trail_start > 0 && (*cb_line_item(items, line_idx, trail_start - 1)).kind == CB_ITEM_SPACE) trail_start--;
    if (trail_start == 0) return 0.0f;

    for (i = 0; i < trail_start; i++) {
        CbInlineItem *it = &(*cb_line_item(items, line_idx, i));
        used_w += it->width;
        if (it->kind == CB_ITEM_ATOMIC) {
            if (it->outer_h > line_ascent) line_ascent = it->outer_h;
        } else if (it->kind == CB_ITEM_WORD || it->kind == CB_ITEM_PSPACE) {
            if (it->ascent > line_ascent) line_ascent = it->ascent;
            if (it->descent > line_descent) line_descent = it->descent;
        }
    }
    {
        float leftover = avail - used_w;
        if (ast->text_align == CB_TA_CENTER) align_off = leftover * 0.5f;
        else if (ast->text_align == CB_TA_RIGHT) align_off = leftover;
        if (align_off < 0.0f) align_off = 0.0f;
    }
    baseline_y = line_top + line_ascent;
    cursor = align_off;

    /* 1) Place text items and atomics. */
    for (i = 0; i < trail_start; i++) {
        CbInlineItem *it = &(*cb_line_item(items, line_idx, i));
        if (it->kind == CB_ITEM_ATOMIC) {
            CbBox *cb = cb_lay_box(ctx, it->box);
            float target_x = ab->content.x + cursor + it->margin_l;
            float target_y = line_top + (line_ascent - it->outer_h) + it->margin_t;
            if (cb) {
                float dx = target_x - cb->rect.x;
                float dy = target_y - cb->rect.y;
                if (dx != 0.0f || dy != 0.0f) cb_lay_shift_subtree(ctx, it->box, dx, dy);
            }
            it->x = ab->content.x + cursor;
        } else {
            it->x = ab->content.x + cursor;
        }
        cursor += it->width;
        (void)baseline_y;
    }

    /* 2) Emit grouped text runs. */
    {
        uint32_t i2 = 0;
        while (i2 < trail_start) {
            CbInlineItem *first = &(*cb_line_item(items, line_idx, i2));
            uint32_t j;
            if (first->kind != CB_ITEM_WORD && first->kind != CB_ITEM_PSPACE) {
                i2++;
                continue;
            }
            j = i2;
            {
                float start_x = first->x;
                float end_x = first->x + first->width;
                uint32_t box = first->box;
                CbTextRun run;
                CbBox *tb;
                while (j + 1 < trail_start) {
                    CbInlineItem *next = &(*cb_line_item(items, line_idx, j + 1));
                    if ((next->kind != CB_ITEM_WORD && next->kind != CB_ITEM_PSPACE &&
                         next->kind != CB_ITEM_SPACE) ||
                        next->box != box)
                        break;
                    end_x = next->x + next->width;
                    j++;
                }
                /* Do not include a trailing collapsible space in the run. */
                while (j > i2 && (*cb_line_item(items, line_idx, j)).kind == CB_ITEM_SPACE) {
                    end_x = (*cb_line_item(items, line_idx, j - 1)).x + (*cb_line_item(items, line_idx, j - 1)).width;
                    j--;
                }
                tb = cb_lay_box(ctx, box);
                memset(&run, 0, sizeof(run));
                run.box = box;
                run.node = tb ? tb->node : CB_NODE_NONE;
                run.text = 0;
                run.x = start_x;
                run.y = baseline_y;
                run.width = end_x - start_x;
                run.height = first->font_ascent + first->font_descent;
                run.baseline = first->font_ascent;
                run.font = first->font;
                run.size_px = first->size_px;
                {
                    const CbNode *tn = tb ? cb_dom_node_const(ctx->dom, tb->node) : NULL;
                    run.color_prop_node = tn ? tn->parent : (tb ? tb->node : CB_NODE_NONE);
                }
                cb_lay_add_run(ctx, &run);
                cb_lay_textbox_union(ctx, box, start_x, baseline_y - first->font_ascent,
                                     end_x - start_x, first->font_ascent + first->font_descent);
                i2 = j + 1;
            }
        }
    }
    return line_ascent + line_descent;
}

/* ------------------------------------------------------------------ */
/* Final bounds for inline boxes                                       */
/* ------------------------------------------------------------------ */

static void cb_lay_inline_bounds(CbLayoutCtx *ctx, uint32_t box) {
    CbBox *b = cb_lay_box(ctx, box);
    CbBoxStyle *st = cb_lay_bstyle(ctx, box);
    uint32_t c;
    if (!b || !st) return;
    if (b->type == CB_BOX_TEXT) {
        if (b->rect.x > CB_LEN_HUGE * 0.5f) {
            /* zero-size text box: position at the container content origin */
            CbBox *pb = cb_lay_box(ctx, b->parent);
            b->rect = cb_rect_make(pb ? pb->content.x : 0.0f, pb ? pb->content.y : 0.0f, 0.0f, 0.0f);
        }
        b->content = b->rect;
        return;
    }
    if (st->disp == CB_DISP_INLINE) {
        float x0 = 0.0f, y0 = 0.0f, x1 = 0.0f, y1 = 0.0f;
        int have = 0;
        c = b->first_child;
        while (c != CB_INDEX_NONE) {
            CbBox *cb;
            cb_lay_inline_bounds(ctx, c);
            cb = cb_lay_box(ctx, c);
            if (cb) {
                if (!have) {
                    x0 = cb->rect.x;
                    y0 = cb->rect.y;
                    x1 = cb->rect.x + cb->rect.w;
                    y1 = cb->rect.y + cb->rect.h;
                    have = 1;
                } else {
                    if (cb->rect.x < x0) x0 = cb->rect.x;
                    if (cb->rect.y < y0) y0 = cb->rect.y;
                    if (cb->rect.x + cb->rect.w > x1) x1 = cb->rect.x + cb->rect.w;
                    if (cb->rect.y + cb->rect.h > y1) y1 = cb->rect.y + cb->rect.h;
                }
            }
            c = cb ? cb->next_sibling : CB_INDEX_NONE;
        }
        if (!have) {
            x0 = 0.0f;
            y0 = 0.0f;
            x1 = 0.0f;
            y1 = 0.0f;
        }
        b->rect = cb_rect_make(x0, y0, x1 - x0, y1 - y0);
        b->content = cb_rect_make(x0 + b->border.left + b->padding.left,
                                  y0 + b->border.top + b->padding.top,
                                  b->rect.w - b->border.left - b->border.right - b->padding.left -
                                      b->padding.right,
                                  b->rect.h - b->border.top - b->border.bottom - b->padding.top -
                                      b->padding.bottom);
        if (b->content.w < 0.0f) b->content.w = 0.0f;
        if (b->content.h < 0.0f) b->content.h = 0.0f;
    }
}

void cb_lay_finalize_inline_boxes(CbLayoutCtx *ctx, uint32_t box) {
    CbBox *b = cb_lay_box(ctx, box);
    uint32_t c;
    if (!b) return;
    c = b->first_child;
    while (c != CB_INDEX_NONE) {
        CbBox *cb = cb_lay_box(ctx, c);
        cb_lay_inline_bounds(ctx, c);
        c = cb ? cb->next_sibling : CB_INDEX_NONE;
    }
}

/* ------------------------------------------------------------------ */
/* Inline formatting context                                           */
/* ------------------------------------------------------------------ */

static void cb_lay_mark_text_pending(CbLayoutCtx *ctx, uint32_t box) {
    CbBox *b = cb_lay_box(ctx, box);
    uint32_t c;
    if (!b) return;
    if (b->type == CB_BOX_TEXT) {
        b->rect = cb_rect_make(CB_LEN_HUGE, CB_LEN_HUGE, 0.0f, 0.0f);
        return;
    }
    c = b->first_child;
    while (c != CB_INDEX_NONE) {
        CbBox *cb = cb_lay_box(ctx, c);
        cb_lay_mark_text_pending(ctx, c);
        c = cb ? cb->next_sibling : CB_INDEX_NONE;
    }
}

void cb_lay_inline_context(CbLayoutCtx *ctx, uint32_t box) {
    CbBox *b = cb_lay_box(ctx, box);
    CbBoxStyle *st = cb_lay_bstyle(ctx, box);
    CbItemList list;
    uint32_t *line_idx;
    uint32_t line_cap;
    uint32_t line_n = 0;
    float line_top;
    float avail;
    uint32_t c;
    uint32_t i;
    int no_wrap;
    if (!b || !st) return;
    memset(&list, 0, sizeof(list));
    line_idx = (uint32_t *)malloc(32 * sizeof(uint32_t));
    if (!line_idx) return;
    line_cap = 32;
    avail = b->content.w;
    cb_lay_mark_text_pending(ctx, box);

    c = b->first_child;
    while (c != CB_INDEX_NONE) {
        CbBox *cb = cb_lay_box(ctx, c);
        cb_lay_collect_inline(ctx, box, c, &list, avail);
        c = cb ? cb->next_sibling : CB_INDEX_NONE;
    }

    no_wrap = (st->white_space == CB_WS_NOWRAP || st->white_space == CB_WS_PRE);

    line_top = b->content.y;
    if (list.count > 0) {
        for (i = 0; i < list.count; i++) {
            CbInlineItem *it = &list.items[i];
            int can_wrap;
            if (it->kind == CB_ITEM_BREAK) {
                if (line_n > 0) {
                    float lh = cb_lay_emit_line(ctx, box, list.items, line_idx, line_n, line_top, avail);
                    line_top += lh;
                    line_n = 0;
                }
                continue;
            }
            if (it->kind == CB_ITEM_SPACE) {
                if (line_n == 0) continue;
                if ((*cb_line_item(list.items, line_idx, line_n - 1)).kind == CB_ITEM_SPACE) continue;
                if (line_n >= line_cap) {
                    uint32_t ncap = line_cap ? line_cap * 2 : 32;
                    uint32_t *nl = (uint32_t *)realloc(line_idx, (size_t)ncap * sizeof(uint32_t));
                    if (!nl) break;
                    line_idx = nl;
                    line_cap = ncap;
                }
                line_idx[line_n++] = i;
                continue;
            }
            can_wrap = !no_wrap && !it->no_wrap;
            {
                float line_w = 0.0f;
                uint32_t k;
                for (k = 0; k < line_n; k++) line_w += (*cb_line_item(list.items, line_idx, k)).width;
                if (can_wrap && line_n > 0 && line_w + it->width > avail + 0.01f) {
                    /* Drop trailing spaces before breaking. */
                    while (line_n > 0 && (*cb_line_item(list.items, line_idx, line_n - 1)).kind == CB_ITEM_SPACE) line_n--;
                    if (line_n > 0) {
                        float lh = cb_lay_emit_line(ctx, box, list.items, line_idx, line_n, line_top, avail);
                        line_top += lh;
                        line_n = 0;
                    }
                    /* Also drop leading collapsible space. */
                    if (it->kind == CB_ITEM_SPACE) continue;
                }
            }
            if (line_n >= line_cap) {
                uint32_t ncap = line_cap ? line_cap * 2 : 32;
                uint32_t *nl = (uint32_t *)realloc(line_idx, (size_t)ncap * sizeof(uint32_t));
                if (!nl) break;
                line_idx = nl;
                line_cap = ncap;
            }
            line_idx[line_n++] = i;
        }
        if (line_n > 0) {
            float lh = cb_lay_emit_line(ctx, box, list.items, line_idx, line_n, line_top, avail);
            line_top += lh;
            line_n = 0;
        }
    }

    /* Finalize text box rects and content heights. */
    cb_lay_finalize_inline_boxes(ctx, box);
    {
        float content_h = line_top - b->content.y;
        if (content_h < 0.0f) content_h = 0.0f;
        b->content.h = content_h;
        b->rect.h = content_h + b->border.top + b->border.bottom + b->padding.top + b->padding.bottom;
    }
    free(line_idx);
    free(list.items);
}

/* ------------------------------------------------------------------ */
/* Zero-size text box placement (fallback)                             */
/* ------------------------------------------------------------------ */

void cb_lay_inline_fix_empty_text(CbLayoutCtx *ctx, uint32_t box) {
    CbBox *b = cb_lay_box(ctx, box);
    uint32_t c;
    if (!b) return;
    if (b->type == CB_BOX_TEXT) {
        if (b->rect.x < 1.0f && b->rect.w == 0.0f && b->rect.h == 0.0f) {
            b->rect.x = 0.0f;
            b->rect.y = 0.0f;
        }
        return;
    }
    c = b->first_child;
    while (c != CB_INDEX_NONE) {
        CbBox *cb = cb_lay_box(ctx, c);
        cb_lay_inline_fix_empty_text(ctx, c);
        c = cb ? cb->next_sibling : CB_INDEX_NONE;
    }
}
