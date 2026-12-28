/* fc_style_values.cp — computed-value resolution for the fc_style cascade.
 *
 * Parses CSS value text (keywords, lengths, colours, shorthands already
 * expanded by the cascade) into the typed fc_computed table.  Length and
 * colour syntax is delegated to fc_css_parse_length / fc_color_parse where
 * available; small keywords and numeric values are handled here.
 */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "fc_style_internal.hp"

static int fc_style_parse_decimal(const char *s, float *out, uint32_t *used);

/* ------------------------------------------------------------------ */
/* string helpers                                                     */
/* ------------------------------------------------------------------ */

static uint32_t fc_style_trim_bounds(const char *s, uint32_t len, uint32_t *start) {
    uint32_t a = 0;
    uint32_t b = len;
    if (s == (const char *)0) {
        *start = 0;
        return 0;
    }
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\n' || s[a] == '\r'))
        a++;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\n' || s[b - 1] == '\r' ||
                     s[b - 1] == ';'))
        b--;
    *start = a;
    return b - a;
}

void fc_style_lower_copy(const char *src, char *dst, uint32_t cap) {
    uint32_t i = 0;
    if (dst == (char *)0 || cap == 0)
        return;
    if (src == (const char *)0) {
        dst[0] = '\0';
        return;
    }
    while (src[i] != '\0' && i + 1u < cap) {
        dst[i] = (char)tolower((unsigned char)src[i]);
        i++;
    }
    dst[i] = '\0';
}

static int fc_style_ci_equal(const char *a, uint32_t len, const char *lit) {
    uint32_t i = 0;
    if (a == (const char *)0 || lit == (const char *)0)
        return 0;
    while (i < len && lit[i] != '\0') {
        if (tolower((unsigned char)a[i]) != tolower((unsigned char)lit[i]))
            return 0;
        i++;
    }
    return i == len && lit[i] == '\0';
}

int fc_style_keyword_eq(const char *value, const char *keyword) {
    uint32_t start = 0;
    uint32_t len;
    if (value == (const char *)0 || keyword == (const char *)0)
        return 0;
    len = fc_style_trim_bounds(value, (uint32_t)strlen(value), &start);
    return fc_style_ci_equal(value + start, len, keyword);
}

static int fc_style_val_has_token(const char *value, const char *needle) {
    char lower[FC_STYLE_TOKEN_BUF];
    char nlower[64];
    fc_style_lower_copy(value, lower, sizeof(lower));
    fc_style_lower_copy(needle, nlower, sizeof(nlower));
    return strstr(lower, nlower) != (char *)0;
}

int fc_style_split_tokens(const char *value, fc_style_tokens *out) {
    uint32_t len;
    uint32_t i;
    uint32_t width = 0;
    uint32_t start = 0;
    uint32_t depth = 0;
    uint32_t n = 0;
    int quote = 0;
    if (out == (fc_style_tokens *)0) {
        return -1;
    }
    out->count = 0;
    if (value == (const char *)0) {
        return 0;
    }
    len = (uint32_t)strlen(value);
    if (len >= FC_STYLE_TOKEN_BUF)
        len = FC_STYLE_TOKEN_BUF - 1u;
    for (i = 0; i < len; i++) {
        out->buf[width] = value[i];
        width++;
    }
    out->buf[width] = '\0';
    depth = 0;
    quote = 0;
    start = 0;
    for (i = 0; i <= width; i++) {
        char c = out->buf[i];
        int split = 0;
        if (i == width) {
            split = 1;
        } else if (quote != 0) {
            if (c == (char)quote)
                quote = 0;
        } else if (c == '"' || c == '\'') {
            quote = (int)c;
        } else if (c == '(') {
            depth++;
        } else if (c == ')' && depth > 0) {
            depth--;
        } else if (depth == 0 && (c == ' ' || c == '\t' || c == '\n' || c == '\r')) {
            split = 1;
        }
        if (split == 1) {
            if (i > start && n < FC_STYLE_MAX_TOKENS) {
                out->off[n] = start;
                out->len[n] = i - start;
                n++;
            }
            start = i + 1;
        }
    }
    out->count = n;
    return 0;
}

static int fc_style_percent_value(const char *value, float *out) {
    uint32_t start = 0;
    uint32_t len;
    char buf[64];
    if (value == (const char *)0 || out == (float *)0)
        return -1;
    len = fc_style_trim_bounds(value, (uint32_t)strlen(value), &start);
    if (len < 2u || len >= sizeof(buf) || value[start + len - 1u] != '%')
        return -1;
    memcpy(buf, value + start, len - 1u);
    buf[len - 1u] = '\0';
    return fc_style_number_value(buf, out);
}

static int fc_style_length_px_axis(const char *value, float font_size, float root_size,
                                    float vw, float vh, int is_height, float *out_px) {
    uint32_t start = 0;
    uint32_t len;
    float pct = 0.0f;
    if (value == (const char *)0 || out_px == (float *)0)
        return -1;
    len = (uint32_t)strlen(value);
    if (len > 0u && value[len - 1u] == '%') {
        uint32_t a = 0;
        uint32_t b = len;
        char buf[64];
        while (a < b && (value[a] == ' ' || value[a] == '\t'))
            a++;
        if (b - a >= 2u && b - a < sizeof(buf)) {
            memcpy(buf, value + a, b - a - 1u);
            buf[b - a - 1u] = '\0';
            if (fc_style_parse_decimal(buf, &pct, (uint32_t *)0) == 0) {
                *out_px = pct * (is_height != 0 ? vh : vw) / 100.0f;
                return 0;
            }
        }
    }
    return fc_style_length_px(value, font_size, root_size, vw, vh, out_px);
    (void)start;
}

static const char *fc_style_tok(const fc_style_tokens *toks, uint32_t i, uint32_t *out_len) {
    if (toks == (const fc_style_tokens *)0 || i >= toks->count) {
        if (out_len != (uint32_t *)0)
            *out_len = 0;
        return "";
    }
    if (out_len != (uint32_t *)0)
        *out_len = toks->len[i];
    return toks->buf + toks->off[i];
}

static int fc_style_tok_eq(const char *tok, uint32_t len, const char *lit) {
    return fc_style_ci_equal(tok, len, lit);
}

/* ------------------------------------------------------------------ */
/* numeric / length / colour parsing                                  */
/* ------------------------------------------------------------------ */

static int fc_style_parse_decimal(const char *s, float *out, uint32_t *used) {
    uint32_t i = 0;
    int sign = 1;
    int digits = 0;
    double val = 0.0;
    double frac_scale = 0.1;
    if (s == (const char *)0 || out == (float *)0)
        return -1;
    if (s[0] == '-') {
        sign = -1;
        i = 1;
    } else if (s[0] == '+') {
        i = 1;
    }
    while (s[i] >= '0' && s[i] <= '9') {
        val = val * 10.0 + (double)(s[i] - '0');
        digits++;
        i++;
    }
    if (s[i] == '.') {
        i++;
        while (s[i] >= '0' && s[i] <= '9') {
            val += (double)(s[i] - '0') * frac_scale;
            frac_scale *= 0.1;
            digits++;
            i++;
        }
    }
    if (digits == 0)
        return -1;
    *out = (float)(sign > 0 ? val : -val);
    if (used != (uint32_t *)0)
        *used = i;
    return 0;
}

int fc_style_number_value(const char *value, float *out) {
    uint32_t start = 0;
    uint32_t len;
    uint32_t used = 0;
    char buf[64];
    float n = 0.0f;
    if (value == (const char *)0 || out == (float *)0)
        return -1;
    len = fc_style_trim_bounds(value, (uint32_t)strlen(value), &start);
    if (len == 0 || len >= sizeof(buf))
        return -1;
    memcpy(buf, value + start, len);
    buf[len] = '\0';
    if (fc_style_parse_decimal(buf, &n, &used) != 0)
        return -1;
    while (used < len && (buf[used] == ' ' || buf[used] == '\t'))
        used++;
    if (buf[used] == '%')
        return -1;
    if (buf[used] != '\0')
        return -1;
    *out = n;
    return 0;
}

int fc_style_length_px(const char *value, float font_size, float root_size,
                       float vw, float vh, float *out_px) {
    uint32_t start = 0;
    uint32_t len;
    char buf[128];
    float px = 0.0f;
    if (value == (const char *)0 || out_px == (float *)0)
        return -1;
    len = fc_style_trim_bounds(value, (uint32_t)strlen(value), &start);
    if (len == 0)
        return -1;
    if (len >= sizeof(buf))
        len = sizeof(buf) - 1u;
    memcpy(buf, value + start, len);
    buf[len] = '\0';
    if (fc_style_ci_equal(buf, len, "auto") || fc_style_ci_equal(buf, len, "none") ||
        fc_style_ci_equal(buf, len, "initial") || fc_style_ci_equal(buf, len, "unset"))
        return 1;
    if (fc_css_parse_length(buf, font_size, root_size, vw, vh, &px) == 0) {
        *out_px = px;
        return 0;
    }
    /* Fallback: plain number with px/em/rem/%/pt/vw/vh suffix. */
    {
        float num = 0.0f;
        uint32_t i = 0;
        float mult = 1.0f;
        if (fc_style_parse_decimal(buf, &num, &i) != 0)
            return -1;
        if (i == len)
            mult = 1.0f;
        else if (fc_style_tok_eq(buf + i, len - i, "px"))
            mult = 1.0f;
        else if (fc_style_tok_eq(buf + i, len - i, "em"))
            mult = font_size;
        else if (fc_style_tok_eq(buf + i, len - i, "rem"))
            mult = root_size;
        else if (fc_style_tok_eq(buf + i, len - i, "pt"))
            mult = 1.3333333f;
        else if (fc_style_tok_eq(buf + i, len - i, "%"))
            mult = vw > 0 ? ((float)vw / 100.0f) : 0.0f;
        else if (fc_style_tok_eq(buf + i, len - i, "vw"))
            mult = (float)vw / 100.0f;
        else if (fc_style_tok_eq(buf + i, len - i, "vh"))
            mult = (float)vh / 100.0f;
        else
            return -1;
        *out_px = num * mult;
        return 0;
    }
}

typedef struct fc_style_named_rgb {
    const char *name;
    unsigned rgb;
} fc_style_named_rgb;

static const fc_style_named_rgb fc_style_extra_colors[] = {
    {"darkgray", 0xA9A9A9u}, {"darkgrey", 0xA9A9A9u}, {"lightgray", 0xD3D3D3u},
    {"lightgrey", 0xD3D3D3u}, {"dimgray", 0x696969u}, {"dimgrey", 0x696969u},
    {"whitesmoke", 0xF5F5F5u}, {"aliceblue", 0xF0F8FFu}, {"hotpink", 0xFF69B4u},
    {"pink", 0xFFC0CBu}, {"gold", 0xFFD700u}, {"indigo", 0x4B0082u},
    {"violet", 0xEE82EEu}, {"brown", 0xA52A2Au}, {"tan", 0xD2B48Cu},
    {"beige", 0xF5F5DCu}, {"ivory", 0xFFFFF0u}, {"khaki", 0xF0E68Cu},
    {"salmon", 0xFA8072u}, {"crimson", 0xDC143Cu}, {"tomato", 0xFF6347u},
    {"coral", 0xFF7F50u}, {"darkblue", 0x00008Bu}, {"darkgreen", 0x006400u},
    {"darkred", 0x8B0000u}, {"lightblue", 0xADD8E6u}, {"lightgreen", 0x90EE90u},
    {"steelblue", 0x4682B4u}, {"slategray", 0x708090u}, {"slategrey", 0x708090u},
    {(const char *)0, 0u}};

int fc_style_color_value(const char *value, fc_color *out) {
    uint32_t start = 0;
    uint32_t len;
    char buf[128];
    uint32_t i;
    if (value == (const char *)0 || out == (fc_color *)0)
        return 0;
    len = fc_style_trim_bounds(value, (uint32_t)strlen(value), &start);
    if (len == 0)
        return 0;
    if (fc_style_ci_equal(value + start, len, "transparent")) {
        out->r = 0.0f;
        out->g = 0.0f;
        out->b = 0.0f;
        out->a = 0.0f;
        return 1;
    }
    if (fc_style_ci_equal(value + start, len, "currentcolor"))
        return 0;
    if (len >= sizeof(buf))
        len = sizeof(buf) - 1u;
    memcpy(buf, value + start, len);
    buf[len] = '\0';
    if (fc_color_parse(buf, out) == 0)
        return 1;
    for (i = 0; fc_style_extra_colors[i].name != (const char *)0; i++) {
        if (fc_style_ci_equal(buf, len, fc_style_extra_colors[i].name)) {
            unsigned rgb = fc_style_extra_colors[i].rgb;
            out->r = (float)((rgb >> 16) & 0xFFu) / 255.0f;
            out->g = (float)((rgb >> 8) & 0xFFu) / 255.0f;
            out->b = (float)(rgb & 0xFFu) / 255.0f;
            out->a = 1.0f;
            return 1;
        }
    }
    return 0;
}

static int fc_style_clamp_byte(float v) {
    int iv;
    if (v <= 0.0f)
        return 0;
    if (v >= 1.0f)
        return 255;
    iv = (int)(v * 255.0f + 0.5f);
    if (iv < 0)
        iv = 0;
    if (iv > 255)
        iv = 255;
    return iv;
}

uint32_t fc_style_color_id(fc_intern *t, const fc_color *c) {
    char buf[16];
    int r;
    int g;
    int b;
    int a;
    if (t == (fc_intern *)0 || c == (fc_color *)0)
        return 0u;
    r = fc_style_clamp_byte(c->r);
    g = fc_style_clamp_byte(c->g);
    b = fc_style_clamp_byte(c->b);
    a = fc_style_clamp_byte(c->a);
    if (a == 255)
        snprintf(buf, sizeof(buf), "#%02x%02x%02x", r, g, b);
    else
        snprintf(buf, sizeof(buf), "#%02x%02x%02x%02x", r, g, b, a);
    return fc_intern_cstr(t, buf);
}

/* ------------------------------------------------------------------ */
/* default style + inheritance                                        */
/* ------------------------------------------------------------------ */

void fc_style_default(fc_computed *s, fc_intern *t) {
    uint32_t none_id = t != (fc_intern *)0 ? fc_intern_cstr(t, "none") : 0u;
    if (s == (fc_computed *)0)
        return;
    memset(s, 0, sizeof(*s));
    s->display = FC_DISPLAY_INLINE;
    s->position = FC_POS_STATIC;
    s->color.r = 0.0f;
    s->color.g = 0.0f;
    s->color.b = 0.0f;
    s->color.a = 1.0f;
    s->background_color.r = 0.0f;
    s->background_color.g = 0.0f;
    s->background_color.b = 0.0f;
    s->background_color.a = 0.0f;
    s->background_image = none_id;
    s->width = -1.0f;
    s->height = -1.0f;
    s->min_width = 0.0f;
    s->max_width = -1.0f;
    s->min_height = 0.0f;
    s->max_height = -1.0f;
    s->border_radius = 0.0f;
    s->font_size = 16.0f;
    s->line_height = 1.5f;
    s->font_weight = 400u;
    s->font_style = 0u;
    s->text_align = 0u;
    s->white_space = 0u;
    s->text_decoration = 0u;
    s->overflow = 0u;
    s->visibility = 0u;
    s->box_sizing = 0u;
    s->opacity = 1.0f;
    s->z_index = 0;
    s->flex_direction = 0u;
    s->justify_content = 0u;
    s->align_items = 0u;
    s->flex_wrap = 0u;
    s->gap = 0.0f;
    s->flex_grow = 0u;
    s->flex_basis = -1.0f;
    s->grid_columns_id = none_id;
    s->grid_rows_id = none_id;
    s->float_mode = 0u;
    s->clear = 0u;
    s->top = -1.0f;
    s->right = -1.0f;
    s->bottom = -1.0f;
    s->left = -1.0f;
    s->shadow_x = 0.0f;
    s->shadow_y = 0.0f;
    s->shadow_blur = 0.0f;
    s->shadow_color.r = 0.0f;
    s->shadow_color.g = 0.0f;
    s->shadow_color.b = 0.0f;
    s->shadow_color.a = 1.0f;
    s->has_shadow = 0u;
    s->color_id = t != (fc_intern *)0 ? fc_style_color_id(t, &s->color) : 0u;
}

void fc_style_inherit(fc_computed *s, const fc_computed *parent) {
    uint32_t i;
    if (s == (fc_computed *)0 || parent == (const fc_computed *)0)
        return;
    s->color = parent->color;
    s->color_id = parent->color_id;
    s->font_size = parent->font_size;
    s->font_weight = parent->font_weight;
    s->font_style = parent->font_style;
    s->line_height = parent->line_height;
    s->text_align = parent->text_align;
    s->white_space = parent->white_space;
    s->visibility = parent->visibility;
    for (i = 0; i < 4u; i++) {
        s->border_color[i] = parent->border_color[i];
        s->border_style[i] = parent->border_style[i];
        s->border_width[i] = 0.0f;
    }
}

/* ------------------------------------------------------------------ */
/* property value application                                         */
/* ------------------------------------------------------------------ */

static uint32_t fc_style_map_display(const char *v) {
    if (fc_style_keyword_eq(v, "inline"))
        return FC_DISPLAY_INLINE;
    if (fc_style_keyword_eq(v, "block") || fc_style_keyword_eq(v, "flow-root"))
        return FC_DISPLAY_BLOCK;
    if (fc_style_keyword_eq(v, "inline-block"))
        return FC_DISPLAY_INLINE_BLOCK;
    if (fc_style_keyword_eq(v, "flex") || fc_style_keyword_eq(v, "inline-flex"))
        return FC_DISPLAY_FLEX;
    if (fc_style_keyword_eq(v, "grid") || fc_style_keyword_eq(v, "inline-grid"))
        return FC_DISPLAY_GRID;
    if (fc_style_keyword_eq(v, "table") || fc_style_keyword_eq(v, "table-header-group") ||
        fc_style_keyword_eq(v, "table-footer-group") || fc_style_keyword_eq(v, "table-row-group") ||
        fc_style_keyword_eq(v, "table-column-group") || fc_style_keyword_eq(v, "table-column") ||
        fc_style_keyword_eq(v, "table-caption"))
        return FC_DISPLAY_TABLE;
    if (fc_style_keyword_eq(v, "table-row"))
        return FC_DISPLAY_TABLE_ROW;
    if (fc_style_keyword_eq(v, "table-cell"))
        return FC_DISPLAY_TABLE_CELL;
    if (fc_style_keyword_eq(v, "none"))
        return FC_DISPLAY_NONE;
    if (fc_style_keyword_eq(v, "list-item"))
        return FC_DISPLAY_LIST_ITEM;
    return 0xFFFFFFFFu;
}

static uint32_t fc_style_border_width_value(const char *v, float font_size, float root_size,
                                            uint32_t vw, uint32_t vh) {
    float px = 0.0f;
    int r;
    if (fc_style_keyword_eq(v, "thin"))
        return 1u;
    if (fc_style_keyword_eq(v, "medium"))
        return 3u;
    if (fc_style_keyword_eq(v, "thick"))
        return 5u;
    r = fc_style_length_px(v, font_size, root_size, (float)vw, (float)vh, &px);
    if (r != 0)
        return 0u;
    if (px < 0.0f)
        px = 0.0f;
    if (px > 16384.0f)
        px = 16384.0f;
    return (uint32_t)(px + 0.5f);
}

static uint32_t fc_style_border_style_value(const char *v) {
    if (fc_style_keyword_eq(v, "solid") || fc_style_keyword_eq(v, "double") ||
        fc_style_keyword_eq(v, "groove") || fc_style_keyword_eq(v, "ridge") ||
        fc_style_keyword_eq(v, "inset") || fc_style_keyword_eq(v, "outset"))
        return 1u;
    if (fc_style_keyword_eq(v, "dashed"))
        return 2u;
    if (fc_style_keyword_eq(v, "dotted"))
        return 3u;
    return 0u;
}

static int fc_style_side_index(const char *prop, const char *prefix) {
    size_t plen = strlen(prefix);
    if (strncmp(prop, prefix, plen) != 0)
        return -1;
    if (strcmp(prop + plen, "-top") == 0)
        return 0;
    if (strcmp(prop + plen, "-right") == 0)
        return 1;
    if (strcmp(prop + plen, "-bottom") == 0)
        return 2;
    if (strcmp(prop + plen, "-left") == 0)
        return 3;
    return -1;
}

static void fc_style_apply_box_shadow(fc_intern *t, fc_computed *s, const char *value,
                                       uint32_t vw, uint32_t vh) {
    fc_style_tokens toks;
    uint32_t i;
    uint32_t num_count = 0;
    float nums[4];
    fc_color color = s->color;
    int got_color = 0;
    (void)t;
    if (fc_style_keyword_eq(value, "none")) {
        s->has_shadow = 0u;
        return;
    }
    fc_style_split_tokens(value, &toks);
    nums[0] = 0.0f;
    nums[1] = 0.0f;
    nums[2] = 0.0f;
    nums[3] = 0.0f;
    for (i = 0; i < toks.count; i++) {
        uint32_t tl = 0;
        const char *tok = fc_style_tok(&toks, i, &tl);
        fc_color c;
        if (fc_style_tok_eq(tok, tl, "inset"))
            continue;
        if (fc_style_color_value(tok, &c)) {
            color = c;
            got_color = 1;
            continue;
        }
        if (num_count < 4u) {
            float px = 0.0f;
            char nbuf[128];
            if (tl < sizeof(nbuf)) {
                memcpy(nbuf, tok, tl);
                nbuf[tl] = '\0';
                if (fc_style_length_px(nbuf, s->font_size, 16.0f, (float)vw, (float)vh, &px) == 0) {
                    nums[num_count] = px;
                    num_count++;
                }
            }
        }
    }
    if (num_count == 0u && got_color == 0) {
        s->has_shadow = 0u;
        return;
    }
    s->shadow_x = nums[0];
    s->shadow_y = nums[1];
    s->shadow_blur = nums[2];
    s->shadow_color = color;
    s->has_shadow = 1u;
}

static void fc_style_apply_font_shorthand(fc_intern *t, fc_computed *s,
                                          const fc_computed *parent, const char *value,
                                          uint32_t vw, uint32_t vh, float root_size) {
    fc_style_tokens toks;
    uint32_t i;
    (void)t;
    (void)parent;
    fc_style_split_tokens(value, &toks);
    for (i = 0; i < toks.count; i++) {
        uint32_t tl = 0;
        const char *tok = fc_style_tok(&toks, i, &tl);
        char buf[128];
        char *slash;
        if (tl >= sizeof(buf))
            continue;
        memcpy(buf, tok, tl);
        buf[tl] = '\0';
        slash = strchr(buf, '/');
        if (slash != (char *)0) {
            *slash = '\0';
            fc_style_apply_value(t, s, parent, "font-size", buf, vw, vh, root_size);
            fc_style_apply_value(t, s, parent, "line-height", slash + 1, vw, vh, root_size);
            return;
        }
        if (strchr(buf, 'x') != (char *)0 || strchr(buf, 'X') != (char *)0 ||
            strchr(buf, '%') != (char *)0 || fc_style_ci_equal(buf, tl, "large") ||
            fc_style_ci_equal(buf, tl, "small") || fc_style_ci_equal(buf, tl, "medium")) {
            if (fc_style_keyword_eq(buf, "bold")) {
                fc_style_apply_value(t, s, parent, "font-weight", buf, vw, vh, root_size);
                continue;
            }
            fc_style_apply_value(t, s, parent, "font-size", buf, vw, vh, root_size);
            return;
        }
        if (fc_style_keyword_eq(buf, "bold") || fc_style_keyword_eq(buf, "italic")) {
            fc_style_apply_value(t, s, parent,
                                 fc_style_keyword_eq(buf, "bold") ? "font-weight" : "font-style",
                                 buf, vw, vh, root_size);
        }
    }
}

void fc_style_apply_value(fc_intern *t, fc_computed *s, const fc_computed *parent,
                          const char *prop, const char *value, uint32_t vw, uint32_t vh,
                          float root_size) {
    int inherit = fc_style_keyword_eq(value, "inherit");
    int initial = fc_style_keyword_eq(value, "initial") || fc_style_keyword_eq(value, "unset");
    if (s == (fc_computed *)0 || prop == (const char *)0 || value == (const char *)0)
        return;
    if (strcmp(prop, "display") == 0) {
        uint32_t d;
        if (inherit) {
            s->display = parent != (const fc_computed *)0 ? parent->display : FC_DISPLAY_INLINE;
            return;
        }
        if (initial) {
            s->display = FC_DISPLAY_INLINE;
            return;
        }
        d = fc_style_map_display(value);
        if (d != 0xFFFFFFFFu)
            s->display = d;
        return;
    }
    if (strcmp(prop, "position") == 0) {
        if (inherit) {
            s->position = parent->position;
            return;
        }
        if (initial) {
            s->position = FC_POS_STATIC;
            return;
        }
        if (fc_style_keyword_eq(value, "relative") || fc_style_keyword_eq(value, "sticky"))
            s->position = FC_POS_RELATIVE;
        else if (fc_style_keyword_eq(value, "absolute"))
            s->position = FC_POS_ABSOLUTE;
        else if (fc_style_keyword_eq(value, "fixed"))
            s->position = FC_POS_FIXED;
        else if (fc_style_keyword_eq(value, "static"))
            s->position = FC_POS_STATIC;
        return;
    }
    if (strcmp(prop, "color") == 0) {
        fc_color c;
        if (inherit) {
            s->color = parent->color;
            return;
        }
        if (initial) {
            s->color.r = 0.0f;
            s->color.g = 0.0f;
            s->color.b = 0.0f;
            s->color.a = 1.0f;
            return;
        }
        if (fc_style_keyword_eq(value, "currentcolor"))
            return;
        if (fc_style_color_value(value, &c))
            s->color = c;
        return;
    }
    if (strcmp(prop, "background-color") == 0) {
        fc_color c;
        if (inherit) {
            s->background_color = parent->background_color;
            return;
        }
        if (initial) {
            s->background_color.r = 0.0f;
            s->background_color.g = 0.0f;
            s->background_color.b = 0.0f;
            s->background_color.a = 0.0f;
            return;
        }
        if (fc_style_color_value(value, &c))
            s->background_color = c;
        return;
    }
    if (strcmp(prop, "background-image") == 0) {
        uint32_t start = 0;
        uint32_t len;
        char buf[FC_STYLE_TOKEN_BUF];
        if (inherit) {
            if (parent != (const fc_computed *)0)
                s->background_image = parent->background_image;
            return;
        }
        if (initial || fc_style_keyword_eq(value, "none")) {
            s->background_image = fc_intern_cstr(t, "none");
            return;
        }
        len = (uint32_t)strlen(value);
        if (len >= sizeof(buf))
            len = sizeof(buf) - 1u;
        memcpy(buf, value, len);
        buf[len] = '\0';
        (void)start;
        if (fc_css_has_gradient(buf) || strstr(buf, "gradient(") != (char *)0) {
            fc_style_lower_copy(buf, buf, sizeof(buf));
            s->background_image = fc_intern_cstr(t, buf);
        } else if (strstr(buf, "url(") != (char *)0 || strstr(buf, "URL(") != (char *)0) {
            s->background_image = fc_intern_cstr(t, buf);
        }
        return;
    }
    if (strcmp(prop, "font-size") == 0) {
        float px = 0.0f;
        float p;
        if (inherit) {
            s->font_size = parent->font_size;
            return;
        }
        if (initial) {
            s->font_size = 16.0f;
            return;
        }
        if (fc_style_keyword_eq(value, "xx-small"))
            s->font_size = 9.0f;
        else if (fc_style_keyword_eq(value, "x-small"))
            s->font_size = 10.0f;
        else if (fc_style_keyword_eq(value, "small"))
            s->font_size = 13.0f;
        else if (fc_style_keyword_eq(value, "medium"))
            s->font_size = 16.0f;
        else if (fc_style_keyword_eq(value, "large"))
            s->font_size = 18.0f;
        else if (fc_style_keyword_eq(value, "x-large"))
            s->font_size = 24.0f;
        else if (fc_style_keyword_eq(value, "xx-large"))
            s->font_size = 32.0f;
        else if (fc_style_keyword_eq(value, "smaller"))
            s->font_size = parent->font_size * 0.83f;
        else if (fc_style_keyword_eq(value, "larger"))
            s->font_size = parent->font_size * 1.2f;
        else if (fc_style_percent_value(value, &p) == 0 && p > 0.0f)
            s->font_size = parent->font_size * p / 100.0f;
        else if (fc_style_length_px(value, parent->font_size, root_size, (float)vw, (float)vh,
                                    &px) == 0 && px > 0.0f)
            s->font_size = px;
        return;
    }
    if (strcmp(prop, "font-weight") == 0) {
        float n = 0.0f;
        if (inherit) {
            s->font_weight = parent->font_weight;
            return;
        }
        if (initial) {
            s->font_weight = 400u;
            return;
        }
        if (fc_style_keyword_eq(value, "normal"))
            s->font_weight = 400u;
        else if (fc_style_keyword_eq(value, "bold"))
            s->font_weight = 700u;
        else if (fc_style_keyword_eq(value, "bolder")) {
            uint32_t w = parent->font_weight + 100u;
            s->font_weight = w > 900u ? 900u : w;
        } else if (fc_style_keyword_eq(value, "lighter")) {
            uint32_t w = parent->font_weight;
            s->font_weight = w > 200u ? w - 100u : 100u;
        } else if (fc_style_number_value(value, &n) == 0 && n >= 1.0f) {
            if (n > 1000.0f)
                n = 1000.0f;
            s->font_weight = (uint32_t)(n + 0.5f);
        }
        return;
    }
    if (strcmp(prop, "font-style") == 0) {
        if (inherit) {
            s->font_style = parent->font_style;
            return;
        }
        if (initial || fc_style_keyword_eq(value, "normal"))
            s->font_style = 0u;
        else if (fc_style_keyword_eq(value, "italic"))
            s->font_style = 1u;
        else if (fc_style_keyword_eq(value, "oblique"))
            s->font_style = 2u;
        return;
    }
    if (strcmp(prop, "line-height") == 0) {
        float n = 0.0f;
        float px = 0.0f;
        if (inherit) {
            s->line_height = parent->line_height;
            return;
        }
        if (initial) {
            s->line_height = 1.5f;
            return;
        }
        if (fc_style_keyword_eq(value, "normal")) {
            s->line_height = 1.2f;
            return;
        }
        if (strchr(value, '%') != (char *)0) {
            if (fc_style_percent_value(value, &n) == 0 && n > 0.0f)
                s->line_height = n / 100.0f;
            return;
        }
        if (fc_style_number_value(value, &n) == 0 && n > 0.0f) {
            /* A bare number is a multiplier. */
            if (strchr(value, 'x') == (char *)0 && strchr(value, 'X') == (char *)0) {
                const char *p = value;
                int has_unit = 0;
                while (*p != '\0') {
                    if (isalpha((unsigned char)*p))
                        has_unit = 1;
                    p++;
                }
                if (has_unit == 0) {
                    s->line_height = n;
                    return;
                }
            }
        }
        if (fc_style_length_px(value, s->font_size, root_size, (float)vw, (float)vh, &px) == 0 &&
            s->font_size > 0.0f)
            s->line_height = px / s->font_size;
        return;
    }
    if (strcmp(prop, "text-align") == 0) {
        if (inherit) {
            s->text_align = parent->text_align;
            return;
        }
        if (initial || fc_style_keyword_eq(value, "left") || fc_style_keyword_eq(value, "start"))
            s->text_align = 0u;
        else if (fc_style_keyword_eq(value, "right") || fc_style_keyword_eq(value, "end"))
            s->text_align = 1u;
        else if (fc_style_keyword_eq(value, "center"))
            s->text_align = 2u;
        else if (fc_style_keyword_eq(value, "justify"))
            s->text_align = 3u;
        return;
    }
    if (strcmp(prop, "white-space") == 0) {
        if (inherit) {
            s->white_space = parent->white_space;
            return;
        }
        if (initial || fc_style_keyword_eq(value, "normal"))
            s->white_space = 0u;
        else if (fc_style_keyword_eq(value, "pre"))
            s->white_space = 1u;
        else if (fc_style_keyword_eq(value, "pre-wrap") || fc_style_keyword_eq(value, "pre-line"))
            s->white_space = 2u;
        else if (fc_style_keyword_eq(value, "nowrap"))
            s->white_space = 3u;
        return;
    }
    if (strcmp(prop, "text-decoration") == 0) {
        if (inherit) {
            s->text_decoration = parent->text_decoration;
            return;
        }
        if (initial || fc_style_keyword_eq(value, "none"))
            s->text_decoration = 0u;
        else if (fc_style_val_has_token(value, "underline"))
            s->text_decoration = 1u;
        else if (fc_style_val_has_token(value, "line-through"))
            s->text_decoration = 2u;
        else if (fc_style_val_has_token(value, "overline"))
            s->text_decoration = 3u;
        return;
    }
    if (strcmp(prop, "overflow") == 0 || strcmp(prop, "overflow-x") == 0 ||
        strcmp(prop, "overflow-y") == 0) {
        if (inherit) {
            s->overflow = parent->overflow;
            return;
        }
        if (initial || fc_style_keyword_eq(value, "visible"))
            s->overflow = 0u;
        else if (fc_style_keyword_eq(value, "hidden") || fc_style_keyword_eq(value, "clip"))
            s->overflow = 1u;
        else if (fc_style_keyword_eq(value, "auto"))
            s->overflow = 2u;
        else if (fc_style_keyword_eq(value, "scroll"))
            s->overflow = 3u;
        return;
    }
    if (strcmp(prop, "visibility") == 0) {
        if (inherit) {
            s->visibility = parent->visibility;
            return;
        }
        if (initial || fc_style_keyword_eq(value, "visible"))
            s->visibility = 0u;
        else if (fc_style_keyword_eq(value, "hidden"))
            s->visibility = 1u;
        else if (fc_style_keyword_eq(value, "collapse"))
            s->visibility = 2u;
        return;
    }
    if (strcmp(prop, "box-sizing") == 0) {
        if (initial || fc_style_keyword_eq(value, "content-box"))
            s->box_sizing = 0u;
        else if (fc_style_keyword_eq(value, "border-box"))
            s->box_sizing = 1u;
        return;
    }
    if (strcmp(prop, "opacity") == 0) {
        float n = 0.0f;
        if (inherit) {
            s->opacity = parent->opacity;
            return;
        }
        if (initial) {
            s->opacity = 1.0f;
            return;
        }
        if (fc_style_number_value(value, &n) == 0) {
            if (n < 0.0f)
                n = 0.0f;
            if (n > 1.0f)
                n = 1.0f;
            s->opacity = n;
        }
        return;
    }
    if (strcmp(prop, "z-index") == 0) {
        float n = 0.0f;
        if (inherit) {
            s->z_index = parent->z_index;
            return;
        }
        if (initial || fc_style_keyword_eq(value, "auto")) {
            s->z_index = 0;
            return;
        }
        if (fc_style_number_value(value, &n) == 0 && n == n) {
            if (n > 2147483520.0f)
                n = 2147483520.0f;
            else if (n < -2147483648.0f)
                n = -2147483648.0f;
            s->z_index = (int32_t)n;
        }
        return;
    }
    {
        int side = fc_style_side_index(prop, "margin");
        if (side >= 0) {
            float px = 0.0f;
            if (inherit) {
                s->margin[side] = parent->margin[side];
                return;
            }
            if (initial) {
                s->margin[side] = 0.0f;
                return;
            }
            if (fc_style_keyword_eq(value, "auto")) {
                s->margin[side] = FC_MARGIN_AUTO;
                return;
            }
            if (fc_style_length_px(value, s->font_size, root_size, (float)vw, (float)vh, &px) == 0)
                s->margin[side] = px;
            return;
        }
        side = fc_style_side_index(prop, "padding");
        if (side >= 0) {
            float px = 0.0f;
            if (inherit) {
                s->padding[side] = parent->padding[side];
                return;
            }
            if (initial) {
                s->padding[side] = 0.0f;
                return;
            }
            if (fc_style_length_px(value, s->font_size, root_size, (float)vw, (float)vh, &px) == 0 &&
                px >= 0.0f)
                s->padding[side] = px;
            return;
        }
        if (strncmp(prop, "border-", 7) == 0) {
            const char *rest = prop + 7;
            int bside = -1;
            const char *kind = rest;
            if (strncmp(rest, "top-", 4) == 0) {
                bside = 0;
                kind = rest + 4;
            } else if (strncmp(rest, "right-", 6) == 0) {
                bside = 1;
                kind = rest + 6;
            } else if (strncmp(rest, "bottom-", 7) == 0) {
                bside = 2;
                kind = rest + 7;
            } else if (strncmp(rest, "left-", 5) == 0) {
                bside = 3;
                kind = rest + 5;
            }
            if (bside >= 0 && kind != (const char *)0) {
                if (strcmp(kind, "width") == 0) {
                    uint32_t bw;
                    if (inherit) {
                        s->border_width[bside] = parent->border_width[bside];
                        return;
                    }
                    if (initial) {
                        s->border_width[bside] = 0.0f;
                        return;
                    }
                    bw = fc_style_border_width_value(value, s->font_size, root_size, vw, vh);
                    s->border_width[bside] = (float)bw;
                    if (bw > 0u && s->border_style[bside] == 0u)
                        s->border_style[bside] = 1u;
                    return;
                }
                if (strcmp(kind, "style") == 0) {
                    if (inherit) {
                        s->border_style[bside] = parent->border_style[bside];
                        return;
                    }
                    if (initial) {
                        s->border_style[bside] = 0u;
                        return;
                    }
                    s->border_style[bside] = fc_style_border_style_value(value);
                    return;
                }
                if (strcmp(kind, "color") == 0) {
                    fc_color c;
                    if (inherit) {
                        s->border_color[bside] = parent->border_color[bside];
                        return;
                    }
                    if (initial) {
                        s->border_color[bside] = s->color;
                        return;
                    }
                    if (fc_style_keyword_eq(value, "currentcolor")) {
                        s->border_color[bside] = s->color;
                        return;
                    }
                    if (fc_style_color_value(value, &c))
                        s->border_color[bside] = c;
                    return;
                }
            }
            if (bside >= 0)
                return;
        }
    }
    if (strcmp(prop, "border-radius") == 0) {
        float px = 0.0f;
        if (inherit) {
            s->border_radius = parent->border_radius;
            return;
        }
        if (initial) {
            s->border_radius = 0.0f;
            return;
        }
        if (fc_style_length_px(value, s->font_size, root_size, (float)vw, (float)vh, &px) == 0 &&
            px >= 0.0f)
            s->border_radius = px;
        return;
    }
    if (strcmp(prop, "width") == 0 || strcmp(prop, "height") == 0 ||
        strcmp(prop, "min-width") == 0 || strcmp(prop, "max-width") == 0 ||
        strcmp(prop, "min-height") == 0 || strcmp(prop, "max-height") == 0) {
        float px = 0.0f;
        int r;
        float *dst = &s->width;
        int is_max = 0;
        if (strcmp(prop, "width") == 0)
            dst = &s->width;
        else if (strcmp(prop, "height") == 0)
            dst = &s->height;
        else if (strcmp(prop, "min-width") == 0)
            dst = &s->min_width;
        else if (strcmp(prop, "max-width") == 0) {
            dst = &s->max_width;
            is_max = 1;
        } else if (strcmp(prop, "min-height") == 0)
            dst = &s->min_height;
        else {
            dst = &s->max_height;
            is_max = 1;
        }
        if (inherit) {
            if (parent != (const fc_computed *)0)
                *dst = *(float *)((const char *)parent + ((const char *)dst - (const char *)s));
            return;
        }
        if (initial) {
            if (strcmp(prop, "width") == 0 || strcmp(prop, "height") == 0 || is_max != 0)
                *dst = -1.0f;
            else
                *dst = 0.0f;
            return;
        }
        if (fc_style_keyword_eq(value, "auto") || fc_style_keyword_eq(value, "none")) {
            int is_min = strcmp(prop, "min-width") == 0 || strcmp(prop, "min-height") == 0;
            *dst = is_min != 0 ? 0.0f : -1.0f;
            return;
        }
        {
            int h_axis = strcmp(prop, "height") == 0 || strcmp(prop, "min-height") == 0 ||
                         strcmp(prop, "max-height") == 0;
            r = fc_style_length_px_axis(value, s->font_size, root_size, (float)vw, (float)vh,
                                        h_axis, &px);
        }
        if (r == 0)
            *dst = px;
        else if (r == 1)
            *dst = -1.0f;
        return;
    }
    if (strcmp(prop, "flex-direction") == 0) {
        if (inherit) {
            s->flex_direction = parent->flex_direction;
            return;
        }
        if (initial || fc_style_keyword_eq(value, "row"))
            s->flex_direction = 0u;
        else if (fc_style_keyword_eq(value, "row-reverse"))
            s->flex_direction = 1u;
        else if (fc_style_keyword_eq(value, "column"))
            s->flex_direction = 2u;
        else if (fc_style_keyword_eq(value, "column-reverse"))
            s->flex_direction = 3u;
        return;
    }
    if (strcmp(prop, "justify-content") == 0) {
        if (inherit) {
            s->justify_content = parent->justify_content;
            return;
        }
        if (initial || fc_style_keyword_eq(value, "flex-start") ||
            fc_style_keyword_eq(value, "start") || fc_style_keyword_eq(value, "left"))
            s->justify_content = 0u;
        else if (fc_style_keyword_eq(value, "flex-end") || fc_style_keyword_eq(value, "end") ||
                 fc_style_keyword_eq(value, "right"))
            s->justify_content = 1u;
        else if (fc_style_keyword_eq(value, "center"))
            s->justify_content = 2u;
        else if (fc_style_keyword_eq(value, "space-between"))
            s->justify_content = 3u;
        else if (fc_style_keyword_eq(value, "space-around"))
            s->justify_content = 4u;
        else if (fc_style_keyword_eq(value, "space-evenly"))
            s->justify_content = 5u;
        return;
    }
    if (strcmp(prop, "align-items") == 0) {
        if (inherit) {
            s->align_items = parent->align_items;
            return;
        }
        if (initial || fc_style_keyword_eq(value, "stretch"))
            s->align_items = 0u;
        else if (fc_style_keyword_eq(value, "flex-start") || fc_style_keyword_eq(value, "start"))
            s->align_items = 1u;
        else if (fc_style_keyword_eq(value, "center"))
            s->align_items = 2u;
        else if (fc_style_keyword_eq(value, "flex-end") || fc_style_keyword_eq(value, "end"))
            s->align_items = 3u;
        else if (fc_style_keyword_eq(value, "baseline"))
            s->align_items = 4u;
        return;
    }
    if (strcmp(prop, "flex-wrap") == 0) {
        if (inherit) {
            s->flex_wrap = parent->flex_wrap;
            return;
        }
        if (initial || fc_style_keyword_eq(value, "nowrap"))
            s->flex_wrap = 0u;
        else if (fc_style_keyword_eq(value, "wrap"))
            s->flex_wrap = 1u;
        else if (fc_style_keyword_eq(value, "wrap-reverse"))
            s->flex_wrap = 2u;
        return;
    }
    if (strcmp(prop, "gap") == 0 || strcmp(prop, "grid-gap") == 0) {
        float px = 0.0f;
        if (inherit) {
            s->gap = parent->gap;
            return;
        }
        if (initial) {
            s->gap = 0.0f;
            return;
        }
        if (fc_style_length_px(value, s->font_size, root_size, (float)vw, (float)vh, &px) == 0 &&
            px >= 0.0f)
            s->gap = px;
        return;
    }
    if (strcmp(prop, "flex-grow") == 0) {
        float n = 0.0f;
        if (inherit) {
            s->flex_grow = parent->flex_grow;
            return;
        }
        if (initial) {
            s->flex_grow = 0u;
            return;
        }
        if (fc_style_number_value(value, &n) == 0 && n >= 0.0f) {
            if (n > 4294967040.0f)
                n = 4294967040.0f;
            s->flex_grow = (uint32_t)(n + 0.5f);
        }
        return;
    }
    if (strcmp(prop, "flex-shrink") == 0)
        return;
    if (strcmp(prop, "flex-basis") == 0) {
        float px = 0.0f;
        if (inherit) {
            s->flex_basis = parent->flex_basis;
            return;
        }
        if (initial || fc_style_keyword_eq(value, "auto") || fc_style_keyword_eq(value, "content")) {
            s->flex_basis = -1.0f;
            return;
        }
        if (fc_style_length_px(value, s->font_size, root_size, (float)vw, (float)vh, &px) == 0)
            s->flex_basis = px;
        return;
    }
    if (strcmp(prop, "grid-template-columns") == 0 || strcmp(prop, "grid-template-rows") == 0) {
        uint32_t start = 0;
        uint32_t len;
        char buf[FC_STYLE_TOKEN_BUF];
        uint32_t id;
        if (inherit) {
            if (strcmp(prop, "grid-template-columns") == 0)
                s->grid_columns_id = parent->grid_columns_id;
            else
                s->grid_rows_id = parent->grid_rows_id;
            return;
        }
        if (initial) {
            id = fc_intern_cstr(t, "none");
            if (strcmp(prop, "grid-template-columns") == 0)
                s->grid_columns_id = id;
            else
                s->grid_rows_id = id;
            return;
        }
        len = fc_style_trim_bounds(value, (uint32_t)strlen(value), &start);
        if (len >= sizeof(buf))
            len = sizeof(buf) - 1u;
        memcpy(buf, value + start, len);
        buf[len] = '\0';
        fc_style_lower_copy(buf, buf, sizeof(buf));
        id = fc_intern_cstr(t, buf);
        if (strcmp(prop, "grid-template-columns") == 0)
            s->grid_columns_id = id;
        else
            s->grid_rows_id = id;
        return;
    }
    if (strcmp(prop, "float") == 0) {
        if (inherit) {
            s->float_mode = parent->float_mode;
            return;
        }
        if (initial || fc_style_keyword_eq(value, "none"))
            s->float_mode = 0u;
        else if (fc_style_keyword_eq(value, "left") || fc_style_keyword_eq(value, "inline-start"))
            s->float_mode = 1u;
        else if (fc_style_keyword_eq(value, "right") || fc_style_keyword_eq(value, "inline-end"))
            s->float_mode = 2u;
        return;
    }
    if (strcmp(prop, "clear") == 0) {
        if (inherit) {
            s->clear = parent->clear;
            return;
        }
        if (initial || fc_style_keyword_eq(value, "none"))
            s->clear = 0u;
        else if (fc_style_keyword_eq(value, "left"))
            s->clear = 1u;
        else if (fc_style_keyword_eq(value, "right"))
            s->clear = 2u;
        else if (fc_style_keyword_eq(value, "both"))
            s->clear = 3u;
        else if (fc_style_keyword_eq(value, "inline-start"))
            s->clear = 4u;
        else if (fc_style_keyword_eq(value, "inline-end"))
            s->clear = 5u;
        return;
    }
    if (strcmp(prop, "top") == 0 || strcmp(prop, "right") == 0 ||
        strcmp(prop, "bottom") == 0 || strcmp(prop, "left") == 0) {
        float px = 0.0f;
        float *dst = &s->top;
        int r;
        if (strcmp(prop, "top") == 0)
            dst = &s->top;
        else if (strcmp(prop, "right") == 0)
            dst = &s->right;
        else if (strcmp(prop, "bottom") == 0)
            dst = &s->bottom;
        else
            dst = &s->left;
        if (inherit) {
            if (parent != (const fc_computed *)0)
                *dst = *(float *)((const char *)parent + ((const char *)dst - (const char *)s));
            return;
        }
        if (initial || fc_style_keyword_eq(value, "auto")) {
            *dst = -1.0f;
            return;
        }
        {
            int h_axis = strcmp(prop, "top") == 0 || strcmp(prop, "bottom") == 0;
            r = fc_style_length_px_axis(value, s->font_size, root_size, (float)vw, (float)vh,
                                        h_axis, &px);
        }
        if (r == 0)
            *dst = px;
        else if (r == 1)
            *dst = -1.0f;
        return;
    }
    if (strcmp(prop, "box-shadow") == 0) {
        if (inherit) {
            if (parent != (const fc_computed *)0) {
                s->shadow_x = parent->shadow_x;
                s->shadow_y = parent->shadow_y;
                s->shadow_blur = parent->shadow_blur;
                s->shadow_color = parent->shadow_color;
                s->has_shadow = parent->has_shadow;
            }
            return;
        }
        if (initial) {
            s->has_shadow = 0u;
            return;
        }
        fc_style_apply_box_shadow(t, s, value, vw, vh);
        return;
    }
    if (strcmp(prop, "font") == 0) {
        fc_style_apply_font_shorthand(t, s, parent, value, vw, vh, root_size);
        return;
    }
    /* Unrecognised properties are accepted and ignored by the Wave 1 table. */
}

const char *fc_style_prop_order(uint32_t index) {
    static const char *order[] = {
        "display", "position", "float", "clear", "visibility", "overflow", "box-sizing",
        "z-index", "opacity",
        "font-size", "font-weight", "font-style", "line-height",
        "color", "background-color", "background-image", "text-align", "white-space",
        "text-decoration",
        "grid-template-columns", "grid-template-rows",
        "margin-top", "margin-right", "margin-bottom", "margin-left",
        "padding-top", "padding-right", "padding-bottom", "padding-left",
        "border-top-width", "border-right-width", "border-bottom-width", "border-left-width",
        "border-top-style", "border-right-style", "border-bottom-style", "border-left-style",
        "border-top-color", "border-right-color", "border-bottom-color", "border-left-color",
        "border-radius",
        "width", "height", "min-width", "max-width", "min-height", "max-height",
        "flex-direction", "justify-content", "align-items", "flex-wrap", "gap",
        "flex-grow", "flex-shrink", "flex-basis",
        "top", "right", "bottom", "left",
        "box-shadow", "font", ""};
    uint32_t i = 0;
    while (order[i][0] != '\0') {
        if (i == index)
            return order[i];
        i++;
    }
    return "";
}
