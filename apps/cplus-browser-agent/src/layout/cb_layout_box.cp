/* cb_layout_box.cp — layout lifecycle, computed-style intake, box tree
 * construction, public lookups and hit testing.
 *
 * Box indexes are 1-based: index 0 is reserved so CB_INDEX_NONE (0) can
 * never name a real box. Every CbBox.rect is in page coordinates.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "../include/cb_layout.hp"
#include "cb_layout_internal.hp"

/* ------------------------------------------------------------------ */
/* Lifecycle                                                           */
/* ------------------------------------------------------------------ */

void cb_layout_init(CbLayout *layout) {
    if (!layout) return;
    memset(layout, 0, sizeof(*layout));
    layout->root = CB_INDEX_NONE;
}

void cb_layout_drop(CbLayout *layout) {
    if (!layout) return;
    free(layout->boxes);
    free(layout->runs);
    free(layout->node_box);
    memset(layout, 0, sizeof(*layout));
    layout->root = CB_INDEX_NONE;
}

void cb_layout_clear(CbLayout *layout) {
    if (!layout) return;
    layout->box_count = 0;
    layout->run_count = 0;
    layout->root = CB_INDEX_NONE;
    layout->node_box_count = 0;
    layout->page_width = 0.0f;
    layout->page_height = 0.0f;
    layout->full_height = 0.0f;
}

void cb_viewport_init(CbViewport *vp, float width, float height, float dpr) {
    if (!vp) return;
    if (width < 0.0f) width = 0.0f;
    if (height < 0.0f) height = 0.0f;
    if (dpr < 0.1f) dpr = 1.0f;
    vp->width = width;
    vp->height = height;
    vp->dpr = dpr;
}

/* ------------------------------------------------------------------ */
/* Small parsing helpers                                               */
/* ------------------------------------------------------------------ */

void cb_lay_trim_copy(const char *raw, char *dst, size_t cap) {
    size_t len;
    size_t start = 0;
    size_t end;
    if (!dst || cap == 0) return;
    dst[0] = '\0';
    if (!raw) return;
    len = strlen(raw);
    while (start < len && (raw[start] == ' ' || raw[start] == '\t' || raw[start] == '\n' ||
                           raw[start] == '\r' || raw[start] == '\f'))
        start++;
    end = len;
    while (end > start && (raw[end - 1] == ' ' || raw[end - 1] == '\t' || raw[end - 1] == '\n' ||
                           raw[end - 1] == '\r' || raw[end - 1] == '\f'))
        end--;
    len = end - start;
    if (len >= cap) len = cap - 1;
    memcpy(dst, raw + start, len);
    dst[len] = '\0';
}

int cb_lay_parse_number(const char *raw, float *out) {
    char buf[64];
    char *endp = buf;
    double v;
    cb_lay_trim_copy(raw, buf, sizeof(buf));
    if (buf[0] == '\0') return 0;
    v = strtod(buf, &endp);
    if (endp == buf) return 0;
    if (out) *out = (float)v;
    return 1;
}

static int cb_lay_num_prefix(const char *buf, float *out, const char **rest) {
    char *endp = buf;
    double v;
    if (!buf || buf[0] == '\0') return 0;
    v = strtod(buf, &endp);
    if (endp == buf) return 0;
    if (out) *out = (float)v;
    if (rest) *rest = endp;
    return 1;
}

float cb_lay_style_len(CbLayoutCtx *ctx, uint32_t node, uint32_t prop, float pct_base,
                       float fallback) {
    char buf[64];
    const char *raw;
    float num = 0.0f;
    const char *rest = buf;
    if (!ctx || !ctx->styles || prop == 0) return fallback;
    raw = cb_style_raw(ctx->styles, node, prop);
    cb_lay_trim_copy(raw, buf, sizeof(buf));
    if (buf[0] == '\0') {
        return cb_style_len(ctx->styles, node, prop, pct_base, fallback);
    }
    if (cb_lay_num_prefix(buf, &num, &rest)) {
        if (rest && *rest == '%') return pct_base * num / 100.0f;
        if (rest && (strncmp(rest, "px", 2) == 0 || *rest == '\0')) return num;
    }
    return cb_style_len(ctx->styles, node, prop, pct_base, fallback);
}

static int cb_lay_is_auto_kw(CbLayoutCtx *ctx, uint32_t node, uint32_t prop) {
    char buf[64];
    const char *raw;
    if (!ctx || !ctx->styles || prop == 0) return 0;
    if (cb_style_keyword_is(ctx->styles, node, prop, "auto")) return 1;
    raw = cb_style_raw(ctx->styles, node, prop);
    cb_lay_trim_copy(raw, buf, sizeof(buf));
    return strcmp(buf, "auto") == 0;
}

static int cb_lay_kw(CbLayoutCtx *ctx, uint32_t node, uint32_t prop, const char *kw) {
    if (!ctx || !ctx->styles || prop == 0) return 0;
    return cb_style_keyword_is(ctx->styles, node, prop, kw);
}

static float cb_lay_pct_factor(CbLayoutCtx *ctx, uint32_t node, uint32_t prop) {
    char buf[64];
    const char *raw;
    float num = 0.0f;
    const char *rest = buf;
    if (!ctx || !ctx->styles || prop == 0) return 0.0f;
    raw = cb_style_raw(ctx->styles, node, prop);
    cb_lay_trim_copy(raw, buf, sizeof(buf));
    if (!cb_lay_num_prefix(buf, &num, &rest)) return 0.0f;
    if (rest && *rest == '%') return num / 100.0f;
    return 0.0f;
}

static uint32_t cb_lay_prop(CbLayoutCtx *ctx, const char *name) {
    CbIntern *in;
    if (!ctx || !ctx->dom) return 0;
    CbDom *dom_mut = (CbDom *)ctx->dom;
    in = dom_mut->intern_table();
    if (!in) return 0;
    return in->get(name);
}

/* ------------------------------------------------------------------ */
/* Computed style intake                                               */
/* ------------------------------------------------------------------ */

static int cb_lay_default_disp(const char *tag) {
    static const char *block_tags[] = {
        "html", "body", "div", "p", "h1", "h2", "h3", "h4", "h5", "h6",
        "ul", "ol", "li", "dl", "dt", "dd", "section", "article", "header",
        "footer", "nav", "main", "aside", "form", "blockquote", "pre", "hr",
        "figure", "figcaption", "table", "thead", "tbody", "tfoot", "tr",
        "caption", "fieldset", "address", "details", "summary", NULL};
    int i;
    if (!tag) return CB_DISP_INLINE;
    if (strcmp(tag, "img") == 0) return CB_DISP_IMAGE;
    for (i = 0; block_tags[i] != NULL; i++) {
        if (strcmp(tag, block_tags[i]) == 0) return CB_DISP_BLOCK;
    }
    return CB_DISP_INLINE;
}

static void cb_lay_metric_fallback(float size, CbFontMetrics *fm) {
    fm->ascent = 0.8f * size;
    fm->descent = 0.2f * size;
    fm->line_gap = 0.0f;
    fm->x_height = 0.5f * size;
    fm->cap_height = 0.7f * size;
    fm->underline_position = -0.1f * size;
    fm->underline_thickness = size * 0.06f;
    fm->strikeout_position = 0.3f * size;
    fm->strikeout_thickness = size * 0.06f;
}

static float cb_lay_line_height_raw(CbLayoutCtx *ctx, uint32_t node, float font_size) {
    char buf[64];
    const char *raw;
    float num = 0.0f;
    const char *rest = buf;
    if (!ctx || !ctx->styles || ctx->props.line_height == 0) return 1.2f * font_size;
    raw = cb_style_raw(ctx->styles, node, ctx->props.line_height);
    cb_lay_trim_copy(raw, buf, sizeof(buf));
    if (buf[0] == '\0' || strcmp(buf, "normal") == 0) return 1.2f * font_size;
    if (cb_lay_num_prefix(buf, &num, &rest)) {
        if (rest && *rest == '%') return font_size * num / 100.0f;
        if (rest && strncmp(rest, "px", 2) == 0) return num;
        if (rest && *rest == '\0') return num * font_size;
    }
    if (num > 0.0f) return cb_lay_style_len(ctx, node, ctx->props.line_height, font_size,
                                           1.2f * font_size);
    return 1.2f * font_size;
}

static int cb_lay_weight_raw(CbLayoutCtx *ctx, uint32_t node) {
    char buf[64];
    const char *raw;
    float num = 0.0f;
    if (!ctx || !ctx->styles || ctx->props.font_weight == 0) return 400;
    raw = cb_style_raw(ctx->styles, node, ctx->props.font_weight);
    cb_lay_trim_copy(raw, buf, sizeof(buf));
    if (strcmp(buf, "bold") == 0) return 700;
    if (strcmp(buf, "normal") == 0) return 400;
    if (cb_lay_parse_number(buf, &num)) return (int)num;
    return 400;
}

static void cb_lay_resolve_font(CbLayoutCtx *ctx, uint32_t node, CbBoxStyle *st) {
    CbFontDesc desc;
    CbFontMetrics fm;
    const char *family = "sans-serif";
    const char *matched = "";
    char buf[128];
    if (!ctx || !ctx->styles) {
        cb_lay_metric_fallback(st->font_size, &st->fm);
        return;
    }
    if (ctx->props.font_family != 0) {
        const char *raw = cb_style_raw(ctx->styles, node, ctx->props.font_family);
        cb_lay_trim_copy(raw, buf, sizeof(buf));
        if (buf[0] != '\0') family = buf;
    }
    desc.family = family;
    desc.size_px = st->font_size;
    desc.weight = st->font_weight;
    desc.style = CB_FONT_STYLE_NORMAL;
    if (cb_lay_kw(ctx, node, ctx->props.font_style, "italic")) desc.style = CB_FONT_STYLE_ITALIC;
    if (cb_lay_kw(ctx, node, ctx->props.font_style, "oblique")) desc.style = CB_FONT_STYLE_OBLIQUE;
    desc.monospace = 0;
    st->font = 0;
    if (ctx->fonts) {
        st->font = cb_font_match(ctx->fonts, &desc, &matched);
    }
    if (ctx->fonts && st->font != 0 && cb_font_metrics(ctx->fonts, st->font, st->font_size, &fm) == 0) {
        st->fm = fm;
    } else {
        cb_lay_metric_fallback(st->font_size, &st->fm);
    }
}

static uint8_t cb_lay_keyword_or_default(CbLayoutCtx *ctx, uint32_t node, uint32_t prop,
                                         const char *const *names, const uint8_t *vals, uint8_t n,
                                         uint8_t dflt) {
    uint8_t i;
    if (!ctx || !ctx->styles || prop == 0) return dflt;
    for (i = 0; i < n; i++) {
        if (cb_lay_kw(ctx, node, prop, names[i])) return vals[i];
    }
    return dflt;
}

void cb_lay_style_inherit_text(CbLayoutCtx *ctx, CbBoxStyle *st, uint32_t parent_box) {
    CbBoxStyle *p;
    if (!ctx || !st) return;
    p = cb_lay_bstyle(ctx, parent_box);
    if (!p) return;
    st->font_size = p->font_size;
    st->font_weight = p->font_weight;
    st->font = p->font;
    st->fm = p->fm;
    st->line_height = p->line_height;
    st->white_space = p->white_space;
    st->text_align = p->text_align;
    st->vertical_align = p->vertical_align;
}

void cb_lay_style_from_node(CbLayoutCtx *ctx, CbBoxStyle *st, uint32_t node) {
    uint32_t i;
    static const char *const ws_names[5] = {"normal", "nowrap", "pre", "pre-wrap", "pre-line"};
    static const uint8_t ws_vals[5] = {CB_WS_NORMAL, CB_WS_NOWRAP, CB_WS_PRE, CB_WS_PRE_WRAP,
                                       CB_WS_PRE_LINE};
    static const char *const ta_names[6] = {"left", "start", "center", "right", "end", "justify"};
    static const uint8_t ta_vals[6] = {CB_TA_LEFT, CB_TA_LEFT, CB_TA_CENTER, CB_TA_RIGHT,
                                       CB_TA_RIGHT, CB_TA_JUSTIFY};
    static const char *const va_names[4] = {"top", "middle", "bottom", "baseline"};
    static const uint8_t va_vals[4] = {CB_VA_TOP, CB_VA_MIDDLE, CB_VA_BOTTOM, CB_VA_BASELINE};
    static const char *const fd_names[4] = {"row", "row-reverse", "column", "column-reverse"};
    static const uint8_t fd_vals[4] = {CB_FLEX_ROW, CB_FLEX_ROW_REVERSE, CB_FLEX_COLUMN,
                                       CB_FLEX_COLUMN_REVERSE};
    static const char *const jc_names[6] = {"flex-start", "flex-end", "center", "space-between",
                                            "space-around", "space-evenly"};
    static const uint8_t jc_vals[6] = {CB_JUSTIFY_START, CB_JUSTIFY_END, CB_JUSTIFY_CENTER,
                                       CB_JUSTIFY_SPACE_BETWEEN, CB_JUSTIFY_SPACE_AROUND,
                                       CB_JUSTIFY_SPACE_EVENLY};
    static const char *const ai_names[5] = {"stretch", "flex-start", "flex-end", "center",
                                            "baseline"};
    static const uint8_t ai_vals[5] = {CB_ALIGN_STRETCH, CB_ALIGN_START, CB_ALIGN_END,
                                       CB_ALIGN_CENTER, CB_ALIGN_BASELINE};
    static const char *const pos_names[4] = {"static", "relative", "absolute", "fixed"};
    static const uint8_t pos_vals[4] = {CB_POS_STATIC, CB_POS_RELATIVE, CB_POS_ABSOLUTE,
                                        CB_POS_FIXED};
    float v = 0.0f;
    if (!ctx || !st) return;
    memset(st, 0, sizeof(*st));
    st->width = CB_LEN_AUTO;
    st->height = CB_LEN_AUTO;
    st->min_w = 0.0f;
    st->max_w = CB_LEN_HUGE;
    st->min_h = 0.0f;
    st->max_h = CB_LEN_HUGE;
    st->top = CB_LEN_AUTO;
    st->right = CB_LEN_AUTO;
    st->bottom = CB_LEN_AUTO;
    st->left = CB_LEN_AUTO;
    st->align_self = 255;
    st->flex_grow = 0.0f;
    st->flex_shrink = 1.0f;
    st->flex_basis = CB_LEN_AUTO;
    st->font_size = 16.0f;
    st->font_weight = 400;
    st->white_space = CB_WS_NORMAL;
    st->text_align = CB_TA_LEFT;
    st->vertical_align = CB_VA_BASELINE;
    st->flex_direction = CB_FLEX_ROW;
    st->justify = CB_JUSTIFY_START;
    st->align_items = CB_ALIGN_STRETCH;
    cb_lay_metric_fallback(st->font_size, &st->fm);
    st->line_height = 1.2f * st->font_size;
    if (!ctx->styles) return;

    /* Display / position. */
    st->position = cb_lay_keyword_or_default(ctx, node, ctx->props.position, pos_names, pos_vals, 4,
                                             CB_POS_STATIC);
    {
        uint8_t disp = CB_DISP_INLINE;
        if (cb_lay_kw(ctx, node, ctx->props.display, "none")) disp = CB_DISP_NONE;
        else if (cb_lay_kw(ctx, node, ctx->props.display, "block")) disp = CB_DISP_BLOCK;
        else if (cb_lay_kw(ctx, node, ctx->props.display, "list-item")) disp = CB_DISP_BLOCK;
        else if (cb_lay_kw(ctx, node, ctx->props.display, "flow-root")) disp = CB_DISP_BLOCK;
        else if (cb_lay_kw(ctx, node, ctx->props.display, "inline-block")) disp = CB_DISP_INLINE_BLOCK;
        else if (cb_lay_kw(ctx, node, ctx->props.display, "inline")) disp = CB_DISP_INLINE;
        else if (cb_lay_kw(ctx, node, ctx->props.display, "flex")) disp = CB_DISP_FLEX;
        else if (cb_lay_kw(ctx, node, ctx->props.display, "inline-flex")) disp = CB_DISP_FLEX;
        else if (cb_lay_kw(ctx, node, ctx->props.display, "table")) disp = CB_DISP_BLOCK;
        else if (cb_lay_kw(ctx, node, ctx->props.display, "table-row")) disp = CB_DISP_BLOCK;
        else if (cb_lay_kw(ctx, node, ctx->props.display, "table-cell")) disp = CB_DISP_BLOCK;
        else if (cb_lay_kw(ctx, node, ctx->props.display, "grid")) disp = CB_DISP_BLOCK;
        st->disp = disp;
    }
    st->inline_level = 0;
    if (st->disp == CB_DISP_INLINE || st->disp == CB_DISP_INLINE_BLOCK ||
        st->disp == CB_DISP_IMAGE || st->disp == CB_DISP_TEXT) {
        st->inline_level = 1;
    } else if (st->disp == CB_DISP_FLEX && cb_lay_kw(ctx, node, ctx->props.display, "inline-flex")) {
        st->inline_level = 1;
    }

    /* Box sizing. */
    st->box_sizing = cb_lay_kw(ctx, node, ctx->props.box_sizing, "border-box") ? 1 : 0;

    /* Margins. */
    {
        uint32_t props[4] = {ctx->props.margin_top, ctx->props.margin_right,
                             ctx->props.margin_bottom, ctx->props.margin_left};
        for (i = 0; i < 4; i++) {
            if (cb_lay_is_auto_kw(ctx, node, props[i])) {
                st->margin[i] = 0.0f;
                st->margin_auto[i] = 1;
            } else {
                st->margin[i] = cb_lay_style_len(ctx, node, props[i], 0.0f, 0.0f);
                if (st->margin[i] < 0.0f && st->margin[i] > -1.0e20f) {
                    /* negative margins are legal */
                }
                if (st->margin[i] <= -1.0e20f) st->margin[i] = 0.0f;
                st->margin_auto[i] = 0;
            }
        }
    }
    /* Padding. */
    {
        uint32_t props[4] = {ctx->props.padding_top, ctx->props.padding_right,
                             ctx->props.padding_bottom, ctx->props.padding_left};
        for (i = 0; i < 4; i++) {
            v = cb_lay_style_len(ctx, node, props[i], 0.0f, 0.0f);
            st->padding[i] = v > 0.0f ? v : 0.0f;
        }
    }
    /* Borders. */
    {
        uint32_t props[4] = {ctx->props.border_top_width, ctx->props.border_right_width,
                             ctx->props.border_bottom_width, ctx->props.border_left_width};
        for (i = 0; i < 4; i++) {
            v = cb_lay_style_len(ctx, node, props[i], 0.0f, 0.0f);
            st->border[i] = v > 0.0f ? v : 0.0f;
        }
    }

    /* Width / height. */
    st->width_pct = cb_lay_pct_factor(ctx, node, ctx->props.width);
    if (st->width_pct > 0.0f) {
        st->width = CB_LEN_AUTO;
    } else if (cb_lay_is_auto_kw(ctx, node, ctx->props.width)) {
        st->width = CB_LEN_AUTO;
    } else {
        st->width = cb_lay_style_len(ctx, node, ctx->props.width, 0.0f, CB_LEN_AUTO);
        if (st->width < -1.0e20f) st->width = CB_LEN_AUTO;
        else if (st->width < 0.0f) st->width = 0.0f;
    }
    st->height_pct = cb_lay_pct_factor(ctx, node, ctx->props.height);
    if (st->height_pct > 0.0f) {
        st->height = CB_LEN_AUTO;
    } else if (cb_lay_is_auto_kw(ctx, node, ctx->props.height)) {
        st->height = CB_LEN_AUTO;
    } else {
        st->height = cb_lay_style_len(ctx, node, ctx->props.height, 0.0f, CB_LEN_AUTO);
        if (st->height < -1.0e20f) st->height = CB_LEN_AUTO;
        else if (st->height < 0.0f) st->height = 0.0f;
    }
    v = cb_lay_style_len(ctx, node, ctx->props.min_width, 0.0f, 0.0f);
    if (v > 0.0f) st->min_w = v;
    v = cb_lay_style_len(ctx, node, ctx->props.max_width, 0.0f, CB_LEN_HUGE);
    if (v > 0.0f && ctx->props.max_width != 0 && !cb_lay_kw(ctx, node, ctx->props.max_width, "none")) {
        st->max_w = v;
    }
    v = cb_lay_style_len(ctx, node, ctx->props.min_height, 0.0f, 0.0f);
    if (v > 0.0f) st->min_h = v;
    v = cb_lay_style_len(ctx, node, ctx->props.max_height, 0.0f, CB_LEN_HUGE);
    if (v > 0.0f && ctx->props.max_height != 0 && !cb_lay_kw(ctx, node, ctx->props.max_height, "none")) {
        st->max_h = v;
    }

    /* Insets. */
    st->top_pct = cb_lay_pct_factor(ctx, node, ctx->props.top);
    st->right_pct = cb_lay_pct_factor(ctx, node, ctx->props.right);
    st->bottom_pct = cb_lay_pct_factor(ctx, node, ctx->props.bottom);
    st->left_pct = cb_lay_pct_factor(ctx, node, ctx->props.left);
    if (st->top_pct <= 0.0f && !cb_lay_is_auto_kw(ctx, node, ctx->props.top))
        st->top = cb_lay_style_len(ctx, node, ctx->props.top, 0.0f, CB_LEN_AUTO);
    if (st->right_pct <= 0.0f && !cb_lay_is_auto_kw(ctx, node, ctx->props.right))
        st->right = cb_lay_style_len(ctx, node, ctx->props.right, 0.0f, CB_LEN_AUTO);
    if (st->bottom_pct <= 0.0f && !cb_lay_is_auto_kw(ctx, node, ctx->props.bottom))
        st->bottom = cb_lay_style_len(ctx, node, ctx->props.bottom, 0.0f, CB_LEN_AUTO);
    if (st->left_pct <= 0.0f && !cb_lay_is_auto_kw(ctx, node, ctx->props.left))
        st->left = cb_lay_style_len(ctx, node, ctx->props.left, 0.0f, CB_LEN_AUTO);

    /* Overflow. */
    {
        uint8_t ovx = 0, ovy = 0;
        if (cb_lay_kw(ctx, node, ctx->props.overflow_x, "hidden")) ovx = 1;
        else if (cb_lay_kw(ctx, node, ctx->props.overflow_x, "scroll") ||
                 cb_lay_kw(ctx, node, ctx->props.overflow_x, "auto")) ovx = 2;
        if (cb_lay_kw(ctx, node, ctx->props.overflow_y, "hidden")) ovy = 1;
        else if (cb_lay_kw(ctx, node, ctx->props.overflow_y, "scroll") ||
                 cb_lay_kw(ctx, node, ctx->props.overflow_y, "auto")) ovy = 2;
        if (ovx == 0 && ovy == 0) {
            if (cb_lay_kw(ctx, node, ctx->props.overflow, "hidden")) { ovx = 1; ovy = 1; }
            else if (cb_lay_kw(ctx, node, ctx->props.overflow, "scroll") ||
                     cb_lay_kw(ctx, node, ctx->props.overflow, "auto")) { ovx = 2; ovy = 2; }
        }
        st->overflow_x = ovx;
        st->overflow_y = ovy;
    }

    /* Text styling. */
    st->font_size = cb_lay_style_len(ctx, node, ctx->props.font_size, 16.0f, 16.0f);
    if (st->font_size <= 0.0f) st->font_size = 16.0f;
    st->font_weight = cb_lay_weight_raw(ctx, node);
    cb_lay_resolve_font(ctx, node, st);
    st->line_height = cb_lay_line_height_raw(ctx, node, st->font_size);
    st->white_space = cb_lay_keyword_or_default(ctx, node, ctx->props.white_space, ws_names,
                                                ws_vals, 5, CB_WS_NORMAL);
    st->text_align = cb_lay_keyword_or_default(ctx, node, ctx->props.text_align, ta_names, ta_vals,
                                               6, CB_TA_LEFT);
    st->vertical_align = cb_lay_keyword_or_default(ctx, node, ctx->props.vertical_align, va_names,
                                                   va_vals, 4, CB_VA_BASELINE);

    /* Flex. */
    st->flex_direction = cb_lay_keyword_or_default(ctx, node, ctx->props.flex_direction, fd_names,
                                                   fd_vals, 4, CB_FLEX_ROW);
    st->justify = cb_lay_keyword_or_default(ctx, node, ctx->props.justify_content, jc_names,
                                            jc_vals, 6, CB_JUSTIFY_START);
    st->align_items = cb_lay_keyword_or_default(ctx, node, ctx->props.align_items, ai_names,
                                                ai_vals, 5, CB_ALIGN_STRETCH);
    if (cb_lay_kw(ctx, node, ctx->props.align_self, "auto")) st->align_self = 255;
    else st->align_self = cb_lay_keyword_or_default(ctx, node, ctx->props.align_self, ai_names,
                                                    ai_vals, 5, 255);
    if (cb_lay_parse_number(cb_style_raw(ctx->styles, node, ctx->props.flex_grow), &v)) {
        st->flex_grow = v < 0.0f ? 0.0f : v;
    }
    if (cb_lay_parse_number(cb_style_raw(ctx->styles, node, ctx->props.flex_shrink), &v)) {
        st->flex_shrink = v < 0.0f ? 0.0f : v;
    }
    if (ctx->props.flex_basis != 0) {
        if (cb_lay_kw(ctx, node, ctx->props.flex_basis, "auto") ||
            cb_lay_kw(ctx, node, ctx->props.flex_basis, "content")) {
            st->flex_basis = CB_LEN_AUTO;
        } else {
            float pb = cb_lay_style_len(ctx, node, ctx->props.flex_basis, 0.0f, CB_LEN_AUTO);
            if (pb > -1.0e20f) st->flex_basis = pb;
            if (cb_lay_kw(ctx, node, ctx->props.flex_basis, "0") ||
                strcmp(cb_style_raw(ctx->styles, node, ctx->props.flex_basis), "0") == 0) {
                st->flex_basis = 0.0f;
            }
        }
    }
    {
        float g = cb_lay_style_len(ctx, node, ctx->props.gap, 0.0f, 0.0f);
        float rg = cb_lay_style_len(ctx, node, ctx->props.row_gap, 0.0f, g);
        float cg = cb_lay_style_len(ctx, node, ctx->props.column_gap, 0.0f, g);
        st->row_gap = rg > 0.0f ? rg : 0.0f;
        st->column_gap = cg > 0.0f ? cg : 0.0f;
    }
    st->is_bfc = (st->disp == CB_DISP_INLINE_BLOCK || st->disp == CB_DISP_FLEX || st->disp == CB_DISP_IMAGE ||
                  st->overflow_x != 0 || st->overflow_y != 0 || st->position >= CB_POS_ABSOLUTE)
                     ? 1
                     : 0;
}

uint8_t cb_lay_style_node_for(CbLayoutCtx *ctx, uint32_t node) {
    const CbDom *dom = ctx->dom;
    const CbNode *n;
    if (!ctx || !ctx->dom || node == CB_NODE_NONE) return 0;
    n = dom->node_const(node);
    if (!n) return 0;
    if (n->type == CB_NT_TEXT && n->parent != CB_NODE_NONE) return (uint8_t)0; /* caller uses parent */
    return (uint8_t)0;
}

/* ------------------------------------------------------------------ */
/* Box arena                                                           */
/* ------------------------------------------------------------------ */

CbBox *cb_lay_box(CbLayoutCtx *ctx, uint32_t idx) {
    if (!ctx || !ctx->layout || idx == 0 || idx >= ctx->layout->box_count) return NULL;
    return &ctx->layout->boxes[idx];
}

CbBoxStyle *cb_lay_bstyle(CbLayoutCtx *ctx, uint32_t idx) {
    if (!ctx || idx == 0 || idx >= ctx->bstyle_capacity) return NULL;
    return &ctx->bstyles[idx];
}

static int cb_lay_reserve_boxes(CbLayoutCtx *ctx, uint32_t need) {
    CbLayout *lay = ctx->layout;
    uint32_t cap;
    CbBox *nb;
    CbBoxStyle *ns;
    if (need < lay->box_capacity && need < ctx->bstyle_capacity) return 0;
    cap = lay->box_capacity ? lay->box_capacity : 16;
    while (cap <= need) cap *= 2;
    nb = (CbBox *)realloc(lay->boxes, (size_t)cap * sizeof(CbBox));
    if (!nb) return -1;
    lay->boxes = nb;
    lay->box_capacity = cap;
    ns = (CbBoxStyle *)realloc(ctx->bstyles, (size_t)cap * sizeof(CbBoxStyle));
    if (!ns) return -1;
    ctx->bstyles = ns;
    memset(ctx->bstyles + ctx->bstyle_capacity, 0,
           (size_t)(cap - ctx->bstyle_capacity) * sizeof(CbBoxStyle));
    ctx->bstyle_capacity = cap;
    return 0;
}

static void cb_lay_clear_children(CbLayoutCtx *ctx, uint32_t parent) {
    CbBox *p = cb_lay_box(ctx, parent);
    uint32_t c;
    if (!p) return;
    c = p->first_child;
    while (c != CB_INDEX_NONE) {
        CbBox *cb = cb_lay_box(ctx, c);
        uint32_t next = cb ? cb->next_sibling : CB_INDEX_NONE;
        if (cb) {
            cb->parent = CB_INDEX_NONE;
            cb->next_sibling = CB_INDEX_NONE;
            cb->prev_sibling = CB_INDEX_NONE;
        }
        c = next;
    }
    p->first_child = CB_INDEX_NONE;
    p->last_child = CB_INDEX_NONE;
    p->child_count = 0;
}

void cb_lay_append_box(CbLayoutCtx *ctx, uint32_t parent, uint32_t child) {
    CbBox *p = cb_lay_box(ctx, parent);
    CbBox *c = cb_lay_box(ctx, child);
    if (!p || !c) return;
    c->parent = parent;
    c->next_sibling = CB_INDEX_NONE;
    if (p->last_child != CB_INDEX_NONE) {
        CbBox *last = cb_lay_box(ctx, p->last_child);
        if (last) {
            last->next_sibling = child;
            c->prev_sibling = p->last_child;
        }
    } else {
        p->first_child = child;
        c->prev_sibling = CB_INDEX_NONE;
    }
    p->last_child = child;
    p->child_count++;
    c->parent = parent;
}

uint32_t cb_lay_new_box(CbLayoutCtx *ctx, uint32_t type, uint32_t node, uint32_t parent) {
    CbLayout *lay;
    uint32_t idx;
    if (!ctx || !ctx->layout) return CB_INDEX_NONE;
    lay = ctx->layout;
    if (lay->box_count == 0) {
        if (cb_lay_reserve_boxes(ctx, 1) != 0) return CB_INDEX_NONE;
        memset(&lay->boxes[0], 0, sizeof(CbBox));
        memset(&ctx->bstyles[0], 0, sizeof(CbBoxStyle));
        lay->box_count = 1;
    }
    idx = lay->box_count;
    if (cb_lay_reserve_boxes(ctx, idx) != 0) return CB_INDEX_NONE;
    memset(&lay->boxes[idx], 0, sizeof(CbBox));
    memset(&ctx->bstyles[idx], 0, sizeof(CbBoxStyle));
    lay->boxes[idx].type = type;
    lay->boxes[idx].node = node;
    lay->boxes[idx].parent = CB_INDEX_NONE;
    lay->boxes[idx].first_child = CB_INDEX_NONE;
    lay->boxes[idx].last_child = CB_INDEX_NONE;
    lay->boxes[idx].next_sibling = CB_INDEX_NONE;
    lay->boxes[idx].prev_sibling = CB_INDEX_NONE;
    lay->boxes[idx].text_run_offset = 0;
    lay->boxes[idx].text_run_count = 0;
    lay->box_count++;
    if (parent != CB_INDEX_NONE) cb_lay_append_box(ctx, parent, idx);
    return idx;
}

/* ------------------------------------------------------------------ */
/* Box tree construction                                               */
/* ------------------------------------------------------------------ */

static int cb_lay_has_non_ws(const char *s) {
    size_t i;
    if (!s) return 0;
    for (i = 0; s[i] != '\0'; i++) {
        char c = s[i];
        if (c != ' ' && c != '\t' && c != '\n' && c != '\r' && c != '\f' && c != '\v') return 1;
    }
    return 0;
}

static uint32_t cb_lay_box_type_for(uint8_t disp, uint8_t position) {
    if (position == CB_POS_ABSOLUTE) return CB_BOX_ABSOLUTE;
    if (position == CB_POS_FIXED) return CB_BOX_FIXED;
    switch (disp) {
        case CB_DISP_BLOCK: return CB_BOX_BLOCK;
        case CB_DISP_INLINE: return CB_BOX_INLINE;
        case CB_DISP_INLINE_BLOCK: return CB_BOX_INLINE_BLOCK;
        case CB_DISP_FLEX: return CB_BOX_FLEX;
        case CB_DISP_IMAGE: return CB_BOX_IMAGE;
        case CB_DISP_TEXT: return CB_BOX_TEXT;
        default: return CB_BOX_INLINE;
    }
}

static void cb_lay_resolve_image_intrinsic(CbLayoutCtx *ctx, uint32_t dnode, CbBoxStyle *st) {
    const CbDom *dom = ctx->dom;
    const char *url;
    const char *aw;
    const char *ah;
    float awf = 0.0f, ahf = 0.0f;
    CbImage img;
    uint32_t w = 0, h = 0;
    int loaded = 0;
    memset(&img, 0, sizeof(img));
    st->has_img_intrinsic = 0;
    st->img_w = 300.0f;
    st->img_h = 150.0f;
    aw = dom->attr(dnode, "width");
    ah = dom->attr(dnode, "height");
    if (aw && cb_lay_parse_number(aw, &awf) && awf > 0.0f) st->img_attr_w = awf;
    if (ah && cb_lay_parse_number(ah, &ahf) && ahf > 0.0f) st->img_attr_h = ahf;
    url = dom->attr(dnode, "src");
    if (ctx->load_image && url && url[0] != '\0') {
        if (ctx->load_image(ctx->loader_ctx, url, &img, &w, &h) == 0 && w > 0 && h > 0) {
            loaded = 1;
            st->img_w = (float)w;
            st->img_h = (float)h;
        }
        if (img.pixels) cb_image_free(&img);
    }
    if (!loaded && st->img_attr_w > 0.0f && st->img_attr_h > 0.0f) {
        st->img_w = st->img_attr_w;
        st->img_h = st->img_attr_h;
    }
    st->has_img_intrinsic = 1;
}

static void cb_lay_copy_inherited_into_new(CbLayoutCtx *ctx, uint32_t parent_box, CbBoxStyle *st) {
    CbBoxStyle *p = cb_lay_bstyle(ctx, parent_box);
    st->width = CB_LEN_AUTO;
    st->height = CB_LEN_AUTO;
    st->min_w = 0.0f;
    st->max_w = CB_LEN_HUGE;
    st->min_h = 0.0f;
    st->max_h = CB_LEN_HUGE;
    st->top = CB_LEN_AUTO;
    st->right = CB_LEN_AUTO;
    st->bottom = CB_LEN_AUTO;
    st->left = CB_LEN_AUTO;
    st->align_self = 255;
    st->flex_grow = 0.0f;
    st->flex_shrink = 1.0f;
    st->flex_basis = CB_LEN_AUTO;
    st->disp = CB_DISP_BLOCK;
    st->position = CB_POS_STATIC;
    if (p) {
        st->font_size = p->font_size;
        st->font_weight = p->font_weight;
        st->font = p->font;
        st->fm = p->fm;
        st->line_height = p->line_height;
        st->white_space = p->white_space;
        st->text_align = p->text_align;
        st->vertical_align = p->vertical_align;
    } else {
        st->font_size = 16.0f;
        cb_lay_metric_fallback(16.0f, &st->fm);
        st->line_height = 19.2f;
    }
}

static uint32_t cb_lay_build_node(CbLayoutCtx *ctx, uint32_t dnode, uint32_t parent_box,
                                  int parent_flex);

static int cb_lay_box_is_inline_level(CbLayoutCtx *ctx, uint32_t idx) {
    CbBoxStyle *st = cb_lay_bstyle(ctx, idx);
    if (!st) return 0;
    return st->inline_level;
}

static void cb_lay_wrap_inline_runs(CbLayoutCtx *ctx, uint32_t parent) {
    CbBox *p = cb_lay_box(ctx, parent);
    uint32_t *ids = NULL;
    uint32_t *run = NULL;
    uint32_t count = 0, i = 0, run_count = 0;
    uint32_t c;
    if (!p) return;
    count = p->child_count;
    if (count == 0) return;
    ids = (uint32_t *)malloc((size_t)count * sizeof(uint32_t));
    run = (uint32_t *)malloc((size_t)count * sizeof(uint32_t));
    if (!ids || !run) {
        free(ids);
        free(run);
        return;
    }
    c = p->first_child;
    while (c != CB_INDEX_NONE && i < count) {
        CbBox *cb = cb_lay_box(ctx, c);
        if (!cb) break;
        ids[i++] = c;
        c = cb->next_sibling;
    }
    count = i;
    /* Check if any inline-level in-flow child exists; otherwise keep as-is. */
    {
        int any_inline = 0;
        for (i = 0; i < count; i++) {
            CbBox *cb = cb_lay_box(ctx, ids[i]);
            if (!cb) continue;
            if (cb->flags & CB_BOX_F_OUT_OF_FLOW) continue;
            if (cb_lay_box_is_inline_level(ctx, ids[i])) { any_inline = 1; break; }
        }
        if (!any_inline) {
            free(ids);
            free(run);
            return;
        }
    }
    cb_lay_clear_children(ctx, parent);
    i = 0;
    while (i < count) {
        uint32_t id = ids[i];
        CbBox *cb = cb_lay_box(ctx, id);
        if (cb && !(cb->flags & CB_BOX_F_OUT_OF_FLOW) && cb_lay_box_is_inline_level(ctx, id)) {
            uint32_t anon;
            uint32_t j;
            run_count = 0;
            while (i < count) {
                CbBox *rc = cb_lay_box(ctx, ids[i]);
                if (!rc) break;
                if ((rc->flags & CB_BOX_F_OUT_OF_FLOW) || !cb_lay_box_is_inline_level(ctx, ids[i]))
                    break;
                run[run_count++] = ids[i];
                i++;
            }
            anon = cb_lay_new_box(ctx, CB_BOX_ANONYMOUS, CB_NODE_NONE, CB_INDEX_NONE);
            if (anon != CB_INDEX_NONE) {
                CbBoxStyle *ast = cb_lay_bstyle(ctx, anon);
                memset(ast, 0, sizeof(*ast));
                cb_lay_copy_inherited_into_new(ctx, parent, ast);
                cb_lay_append_box(ctx, parent, anon);
                for (j = 0; j < run_count; j++) cb_lay_append_box(ctx, anon, run[j]);
            }
        } else {
            if (cb) cb_lay_append_box(ctx, parent, id);
            i++;
        }
    }
    free(ids);
    free(run);
}

static uint32_t cb_lay_build_node(CbLayoutCtx *ctx, uint32_t dnode, uint32_t parent_box,
                                  int parent_flex) {
    const CbDom *dom = ctx->dom;
    const CbNode *n = dom->node_const(dnode);
    uint32_t idx;
    CbBoxStyle st;
    const char *tag;
    uint32_t c;
    if (!n) return CB_INDEX_NONE;

    if (n->type == CB_NT_TEXT) {
        uint32_t text;
        const char *s = dom->text(dnode);
        uint8_t parent_style_node = n->parent;
        if (!s || s[0] == '\0') return CB_INDEX_NONE;
        if (parent_flex) {
            if (!cb_lay_has_non_ws(s)) return CB_INDEX_NONE;
            {
                uint32_t anon = cb_lay_new_box(ctx, CB_BOX_FLEX_ITEM, CB_NODE_NONE, parent_box);
                CbBoxStyle *ast;
                if (anon == CB_INDEX_NONE) return CB_INDEX_NONE;
                ast = cb_lay_bstyle(ctx, anon);
                memset(ast, 0, sizeof(*ast));
                cb_lay_copy_inherited_into_new(ctx, parent_box, ast);
                ast->is_bfc = 1;
                text = cb_lay_new_box(ctx, CB_BOX_TEXT, dnode, anon);
                if (text != CB_INDEX_NONE) {
                    CbBoxStyle *tst = cb_lay_bstyle(ctx, text);
                    memset(tst, 0, sizeof(*tst));
                    cb_lay_style_from_node(ctx, tst, parent_style_node != CB_NODE_NONE ? parent_style_node : dnode);
                    tst->disp = CB_DISP_TEXT;
                    tst->inline_level = 1;
                    tst->is_bfc = 0;
                    if (ctx->layout->node_box && dnode < ctx->layout->node_box_count &&
                        ctx->layout->node_box[dnode] == CB_INDEX_NONE) {
                        ctx->layout->node_box[dnode] = text;
                    }
                }
                if (anon != CB_INDEX_NONE) cb_lay_wrap_inline_runs(ctx, anon);
                return anon;
            }
        }
        if (!cb_lay_has_non_ws(s) && cb_lay_bstyle(ctx, parent_box) &&
            cb_lay_bstyle(ctx, parent_box)->white_space != CB_WS_PRE &&
            cb_lay_bstyle(ctx, parent_box)->white_space != CB_WS_PRE_WRAP &&
            cb_lay_bstyle(ctx, parent_box)->white_space != CB_WS_PRE_LINE) {
            /* whitespace-only text nodes still matter between inline boxes for
             * collapsing; keep them */
        }
        idx = cb_lay_new_box(ctx, CB_BOX_TEXT, dnode, parent_box);
        if (idx == CB_INDEX_NONE) return CB_INDEX_NONE;
        {
            CbBoxStyle *tst = cb_lay_bstyle(ctx, idx);
            memset(tst, 0, sizeof(*tst));
            cb_lay_style_from_node(ctx, tst, parent_style_node != CB_NODE_NONE ? parent_style_node : dnode);
            tst->disp = CB_DISP_TEXT;
            tst->inline_level = 1;
            tst->is_bfc = 0;
        }
        if (ctx->layout->node_box && dnode < ctx->layout->node_box_count &&
            ctx->layout->node_box[dnode] == CB_INDEX_NONE) {
            ctx->layout->node_box[dnode] = idx;
        }
        return idx;
    }

    if (n->type != CB_NT_ELEMENT) return CB_INDEX_NONE;

    if (ctx->styles && cb_style_display_none(ctx->styles, dnode)) return CB_INDEX_NONE;

    memset(&st, 0, sizeof(st));
    cb_lay_style_from_node(ctx, &st, dnode);
    if (st.disp == CB_DISP_NONE) return CB_INDEX_NONE;
    tag = dom->tag(dnode);
    /* When the cascade has no explicit display for an element, infer from tag. */
    if (st.disp == CB_DISP_INLINE && ctx->styles) {
        if (cb_style_raw(ctx->styles, dnode, ctx->props.display) &&
            cb_style_raw(ctx->styles, dnode, ctx->props.display)[0] == '\0') {
            st.disp = (uint8_t)cb_lay_default_disp(tag);
            st.inline_level = (st.disp == CB_DISP_BLOCK) ? 0 : 1;
        }
    }
    if (strcmp(tag, "img") == 0) {
        st.disp = CB_DISP_IMAGE;
        st.inline_level = 1;
    }
    if (strcmp(tag, "br") == 0) {
        st.disp = CB_DISP_INLINE;
        st.inline_level = 1;
    }
    if (st.position >= CB_POS_ABSOLUTE) {
        st.inline_level = 0;
    }
    {
        uint32_t type = cb_lay_box_type_for(st.disp, st.position);
        if (parent_flex && st.position < CB_POS_ABSOLUTE) type = CB_BOX_FLEX_ITEM;
        idx = cb_lay_new_box(ctx, type, dnode, parent_box);
        if (idx == CB_INDEX_NONE) return CB_INDEX_NONE;
        ctx->bstyles[idx] = st;
        if (st.position >= CB_POS_ABSOLUTE) {
            ctx->layout->boxes[idx].flags |= CB_BOX_F_OUT_OF_FLOW;
        }
        if (parent_flex) ctx->bstyles[idx].is_bfc = 1;
        if (st.position >= CB_POS_ABSOLUTE) ctx->bstyles[idx].is_bfc = 1;
    }
    if (ctx->layout->node_box && dnode < ctx->layout->node_box_count &&
        ctx->layout->node_box[dnode] == CB_INDEX_NONE) {
        ctx->layout->node_box[dnode] = idx;
    }
    if (st.disp == CB_DISP_IMAGE) {
        cb_lay_resolve_image_intrinsic(ctx, dnode, &ctx->bstyles[idx]);
        return idx;
    }
    if (strcmp(tag, "br") == 0) return idx;

    if (ctx->bstyles[idx].disp == CB_DISP_FLEX) {
        c = n->first_child;
        while (c != CB_NODE_NONE) {
            const CbNode *cn = dom->node_const(c);
            if (cn && cn->type == CB_NT_ELEMENT) {
                cb_lay_build_node(ctx, c, idx, 1);
            } else if (cn && cn->type == CB_NT_TEXT) {
                cb_lay_build_node(ctx, c, idx, 1);
            }
            c = cn ? cn->next : CB_NODE_NONE;
        }
        return idx;
    }

    c = n->first_child;
    while (c != CB_NODE_NONE) {
        const CbNode *cn = dom->node_const(c);
        cb_lay_build_node(ctx, c, idx, 0);
        c = cn ? cn->next : CB_NODE_NONE;
    }
    if (ctx->bstyles[idx].disp == CB_DISP_BLOCK || ctx->bstyles[idx].disp == CB_DISP_INLINE_BLOCK ||
        ctx->layout->boxes[idx].type == CB_BOX_FLEX_ITEM) {
        cb_lay_wrap_inline_runs(ctx, idx);
    }
    return idx;
}

/* ------------------------------------------------------------------ */
/* Text measurement and run storage                                    */
/* ------------------------------------------------------------------ */

float cb_lay_measure_text(CbLayoutCtx *ctx, CbFontId font, float size, const char *s, int len) {
    if (!s || len <= 0) return 0.0f;
    if (ctx && ctx->fonts && font != 0) {
        return cb_font_text_width(ctx->fonts, font, s, (size_t)len, size);
    }
    return 0.5f * size * (float)len;
}

void cb_lay_add_run(CbLayoutCtx *ctx, const CbTextRun *run) {
    uint32_t cap;
    CbTextRun *nr;
    if (!ctx || !run) return;
    if (ctx->run_count >= ctx->run_capacity) {
        cap = ctx->run_capacity ? ctx->run_capacity * 2 : 32;
        nr = (CbTextRun *)realloc(ctx->runs, (size_t)cap * sizeof(CbTextRun));
        if (!nr) return;
        ctx->runs = nr;
        ctx->run_capacity = cap;
    }
    ctx->runs[ctx->run_count++] = *run;
}

/* ------------------------------------------------------------------ */
/* Compute                                                             */
/* ------------------------------------------------------------------ */

static void cb_lay_init_props(CbLayoutCtx *ctx) {
    CbProps *p = &ctx->props;
    p->display = cb_lay_prop(ctx, "display");
    p->position = cb_lay_prop(ctx, "position");
    p->width = cb_lay_prop(ctx, "width");
    p->height = cb_lay_prop(ctx, "height");
    p->min_width = cb_lay_prop(ctx, "min-width");
    p->max_width = cb_lay_prop(ctx, "max-width");
    p->min_height = cb_lay_prop(ctx, "min-height");
    p->max_height = cb_lay_prop(ctx, "max-height");
    p->margin_top = cb_lay_prop(ctx, "margin-top");
    p->margin_right = cb_lay_prop(ctx, "margin-right");
    p->margin_bottom = cb_lay_prop(ctx, "margin-bottom");
    p->margin_left = cb_lay_prop(ctx, "margin-left");
    p->padding_top = cb_lay_prop(ctx, "padding-top");
    p->padding_right = cb_lay_prop(ctx, "padding-right");
    p->padding_bottom = cb_lay_prop(ctx, "padding-bottom");
    p->padding_left = cb_lay_prop(ctx, "padding-left");
    p->border_top_width = cb_lay_prop(ctx, "border-top-width");
    p->border_right_width = cb_lay_prop(ctx, "border-right-width");
    p->border_bottom_width = cb_lay_prop(ctx, "border-bottom-width");
    p->border_left_width = cb_lay_prop(ctx, "border-left-width");
    p->box_sizing = cb_lay_prop(ctx, "box-sizing");
    p->font_family = cb_lay_prop(ctx, "font-family");
    p->font_size = cb_lay_prop(ctx, "font-size");
    p->font_weight = cb_lay_prop(ctx, "font-weight");
    p->font_style = cb_lay_prop(ctx, "font-style");
    p->line_height = cb_lay_prop(ctx, "line-height");
    p->white_space = cb_lay_prop(ctx, "white-space");
    p->text_align = cb_lay_prop(ctx, "text-align");
    p->vertical_align = cb_lay_prop(ctx, "vertical-align");
    p->flex_direction = cb_lay_prop(ctx, "flex-direction");
    p->flex_wrap = cb_lay_prop(ctx, "flex-wrap");
    p->justify_content = cb_lay_prop(ctx, "justify-content");
    p->align_items = cb_lay_prop(ctx, "align-items");
    p->align_content = cb_lay_prop(ctx, "align-content");
    p->flex_grow = cb_lay_prop(ctx, "flex-grow");
    p->flex_shrink = cb_lay_prop(ctx, "flex-shrink");
    p->flex_basis = cb_lay_prop(ctx, "flex-basis");
    p->align_self = cb_lay_prop(ctx, "align-self");
    p->order = cb_lay_prop(ctx, "order");
    p->gap = cb_lay_prop(ctx, "gap");
    p->row_gap = cb_lay_prop(ctx, "row-gap");
    p->column_gap = cb_lay_prop(ctx, "column-gap");
    p->top = cb_lay_prop(ctx, "top");
    p->right = cb_lay_prop(ctx, "right");
    p->bottom = cb_lay_prop(ctx, "bottom");
    p->left = cb_lay_prop(ctx, "left");
    p->overflow = cb_lay_prop(ctx, "overflow");
    p->overflow_x = cb_lay_prop(ctx, "overflow-x");
    p->overflow_y = cb_lay_prop(ctx, "overflow-y");
}

static void cb_lay_compact_runs(CbLayoutCtx *ctx) {
    CbLayout *lay = ctx->layout;
    uint32_t b;
    lay->run_count = 0;
    for (b = 1; b < lay->box_count; b++) {
        CbBox *box = &lay->boxes[b];
        uint32_t i;
        uint32_t start;
        uint32_t count = 0;
        if (box->type != CB_BOX_TEXT) continue;
        start = lay->run_count;
        for (i = 0; i < ctx->run_count; i++) {
            if (ctx->runs[i].box == b) {
                if (lay->run_count >= lay->run_capacity) {
                    uint32_t cap = lay->run_capacity ? lay->run_capacity * 2 : 64;
                    CbTextRun *nr = (CbTextRun *)realloc(lay->runs, (size_t)cap * sizeof(CbTextRun));
                    if (!nr) return;
                    lay->runs = nr;
                    lay->run_capacity = cap;
                }
                lay->runs[lay->run_count++] = ctx->runs[i];
                count++;
            }
        }
        box->text_run_offset = start;
        box->text_run_count = count;
        if (count > 1) box->flags |= CB_BOX_F_TEXT_WRAPPED;
    }
}

int cb_layout_compute(CbLayout *layout, const CbDom *dom, const CbStyleTable *styles,
                      const CbViewport *viewport, CbFontDb *fonts, CbImageLoader load_image,
                      void *loader_ctx) {
    CbLayoutCtx ctx;
    CbViewport vp;
    uint32_t root;
    const CbNode *doc;
    if (!layout || !dom) return -1;
    cb_viewport_init(&vp, viewport ? viewport->width : 0.0f, viewport ? viewport->height : 0.0f,
                     viewport ? viewport->dpr : 1.0f);
    /* Preserve capacities, reset counters. */
    layout->box_count = 0;
    layout->run_count = 0;
    layout->root = CB_INDEX_NONE;
    layout->page_width = vp.width;
    layout->page_height = vp.height;
    layout->full_height = vp.height;
    layout->viewport = vp;

    memset(&ctx, 0, sizeof(ctx));
    ctx.layout = layout;
    ctx.dom = dom;
    ctx.styles = styles;
    ctx.fonts = fonts;
    ctx.viewport = vp;
    ctx.load_image = load_image;
    ctx.loader_ctx = loader_ctx;

    if (dom->node_count > 0) {
        if (layout->node_box_count < dom->node_count) {
            uint32_t *nb = (uint32_t *)realloc(layout->node_box,
                                               (size_t)dom->node_count * sizeof(uint32_t));
            if (!nb) return -1;
            layout->node_box = nb;
        }
        layout->node_box_count = dom->node_count;
        memset(layout->node_box, 0, (size_t)layout->node_box_count * sizeof(uint32_t));
    } else {
        layout->node_box_count = 0;
    }

    cb_lay_init_props(&ctx);

    doc = dom->node_const(dom->root);
    if (!doc) {
        free(ctx.bstyles);
        free(ctx.runs);
        free(ctx.abspos);
        free(ctx.laid_out);
        return 0;
    }
    root = cb_lay_new_box(&ctx, CB_BOX_BLOCK, dom->root, CB_INDEX_NONE);
    if (root == CB_INDEX_NONE) {
        free(ctx.bstyles);
        free(ctx.runs);
        free(ctx.abspos);
        free(ctx.laid_out);
        return -1;
    }
    memset(&ctx.bstyles[root], 0, sizeof(CbBoxStyle));
    cb_lay_copy_inherited_into_new(&ctx, CB_INDEX_NONE, &ctx.bstyles[root]);
    ctx.bstyles[root].disp = CB_DISP_BLOCK;
    ctx.bstyles[root].is_bfc = 1;
    ctx.bstyles[root].width = CB_LEN_AUTO;
    ctx.bstyles[root].height = CB_LEN_AUTO;
    ctx.bstyles[root].font_size = 16.0f;
    cb_lay_metric_fallback(16.0f, &ctx.bstyles[root].fm);
    ctx.bstyles[root].line_height = 19.2f;
    layout->root = root;
    if (layout->node_box && dom->root < layout->node_box_count) layout->node_box[dom->root] = root;

    {
        uint32_t c = doc->first_child;
        while (c != CB_NODE_NONE) {
            const CbNode *cn = dom->node_const(c);
            cb_lay_build_node(&ctx, c, root, 0);
            c = cn ? cn->next : CB_NODE_NONE;
        }
        cb_lay_wrap_inline_runs(&ctx, root);
    }

    /* Lay out the root content box. */
    {
        CbBox *rb = cb_lay_box(&ctx, root);
        rb->rect = cb_rect_make(0.0f, 0.0f, vp.width, 0.0f);
        rb->content = cb_rect_make(0.0f, 0.0f, vp.width, 0.0f);
        cb_lay_layout_contents(&ctx, root, 0, 0.0f);
    }

    cb_lay_abspos_pass(&ctx);

    {
        CbBox *rb = cb_lay_box(&ctx, root);
        if (rb) {
            float scroll = cb_lay_compute_scroll(&ctx, root);
            rb->scroll_height = scroll;
            layout->full_height = vp.height;
            if (rb->content.y + scroll > layout->full_height)
                layout->full_height = rb->content.y + scroll;
            (void)rb;
        }
    }

    cb_lay_compact_runs(&ctx);

    free(ctx.bstyles);
    free(ctx.runs);
    free(ctx.abspos);
    free(ctx.laid_out);
    return 0;
}

/* ------------------------------------------------------------------ */
/* Public lookups                                                      */
/* ------------------------------------------------------------------ */

const CbBox *cb_layout_box(const CbLayout *layout, uint32_t box_index) {
    if (!layout || box_index == 0 || box_index >= layout->box_count) return NULL;
    return &layout->boxes[box_index];
}

uint32_t cb_layout_box_index_for_node(const CbLayout *layout, uint32_t node) {
    if (!layout || !layout->node_box || node >= layout->node_box_count) return CB_INDEX_NONE;
    return layout->node_box[node];
}

const CbBox *cb_layout_box_for_node(const CbLayout *layout, uint32_t node) {
    uint32_t idx = cb_layout_box_index_for_node(layout, node);
    return cb_layout_box(layout, idx);
}

const CbTextRun *cb_layout_run(const CbLayout *layout, uint32_t index) {
    if (!layout || index >= layout->run_count) return NULL;
    return &layout->runs[index];
}

float cb_layout_full_height(const CbLayout *layout) {
    if (!layout) return 0.0f;
    return layout->full_height;
}

static uint32_t cb_lay_hit_rec(const CbLayout *layout, uint32_t idx, float x, float y) {
    const CbBox *b;
    uint32_t c;
    if (idx == 0 || idx >= layout->box_count) return CB_INDEX_NONE;
    b = &layout->boxes[idx];
    if (b->rect.w <= 0.0f || b->rect.h <= 0.0f) return CB_INDEX_NONE;
    if (!cb_rect_contains(&(b->rect), x, y)) return CB_INDEX_NONE;
    /* Children are painted in order; later siblings sit on top. */
    c = b->last_child;
    while (c != CB_INDEX_NONE) {
        const CbBox *cb = &layout->boxes[c];
        uint32_t hit = cb_lay_hit_rec(layout, c, x, y);
        if (hit != CB_INDEX_NONE) return hit;
        c = cb->prev_sibling;
    }
    if (b->node != CB_NODE_NONE) return idx;
    return CB_INDEX_NONE;
}

uint32_t cb_layout_hit_test(const CbLayout *layout, float x, float y) {
    uint32_t i;
    if (!layout) return CB_INDEX_NONE;
    if (layout->root != CB_INDEX_NONE) {
        uint32_t hit = cb_lay_hit_rec(layout, layout->root, x, y);
        if (hit != CB_INDEX_NONE) return hit;
    }
    /* Fall back to scanning for positioned boxes outside the root's content
     * box (e.g. fixed elements below the fold). */
    for (i = layout->box_count; i > 1; i--) {
        const CbBox *b = &layout->boxes[i - 1];
        if (b->flags & CB_BOX_F_OUT_OF_FLOW) {
            uint32_t hit = cb_lay_hit_rec(layout, i - 1, x, y);
            if (hit != CB_INDEX_NONE) return hit;
        }
    }
    return CB_INDEX_NONE;
}
