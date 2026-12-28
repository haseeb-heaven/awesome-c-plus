/* cb_paint.cp — Wave 1 stream W1-7 (paint): display-list builder and
 * software renderer for cplus-browser-agent.
 *
 * Implements the frozen cb_paint.hp contract:
 *   cb_paint_build()       layout + computed styles -> CbDisplayList
 *   cb_paint_render()      CbDisplayList -> CbCanvas
 *   cb_paint_render_page() both, sized to the viewport or full page
 *
 * Wave 1 scope: backgrounds, four-sided solid borders, rounded background
 * corners, text runs (glyphs via cb_fonts, rasterized through cb_raster),
 * images (via the optional image loader), box shadows, opacity layers,
 * overflow clipping and CSS 2.1-style stacking order (positioned boxes and
 * z-index). Gradients, border-image, transforms, filters and blending
 * beyond the basic modes are Wave 2.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdint.h>
#include <stddef.h>

#include "../include/cb_paint.hp"

/* Internal CbPaintOp.flags bits. */
#define CB_PAINT_F_PLACEHOLDER ((uint32_t)1u)

#define CB_PAINT_MAX_DEPTH 256
#define CB_PAINT_MAX_LAYERS 32

/* ------------------------------------------------------------------ */
/* Defaults                                                            */
/* ------------------------------------------------------------------ */

void cb_paint_opts_default(CbPaintOpts *opts) {
    if (!opts) return;
    opts->background.r = 1.0f;
    opts->background.g = 1.0f;
    opts->background.b = 1.0f;
    opts->background.a = 1.0f;
    opts->transparent = 0;
    opts->scale = 1.0f;
    opts->viewport = cb_rect_empty();
    opts->clip = cb_rect_empty();
    opts->text_aa = 0;
}

/* ------------------------------------------------------------------ */
/* Image store                                                         */
/* ------------------------------------------------------------------ */

int cb_image_store_add(CbImageStore *store, CbImage image) {
    uint32_t idx;
    if (!store) return -1;
    if (store->count >= store->capacity) {
        uint32_t ncap = store->capacity ? store->capacity * 2 : 8;
        CbImage *grown = (CbImage *)realloc(store->images, (size_t)ncap * sizeof(CbImage));
        if (!grown) return -1;
        store->images = grown;
        store->capacity = ncap;
    }
    idx = store->count;
    store->images[idx] = image;
    store->count++;
    return (int)idx;
}

void cb_image_store_drop(CbImageStore *store) {
    uint32_t i;
    if (!store) return;
    if (store->images) {
        for (i = 0; i < store->count; i++) {
            if (store->images[i].pixels) {
                cb_image_free(&store->images[i]);
            }
        }
        free(store->images);
    }
    store->images = NULL;
    store->count = 0;
    store->capacity = 0;
}

const CbImage *cb_image_store_get(const CbImageStore *store, uint32_t index) {
    if (!store || index >= store->count) return NULL;
    return &store->images[index];
}

/* ------------------------------------------------------------------ */
/* Display list                                                        */
/* ------------------------------------------------------------------ */

void cb_display_list_init(CbDisplayList *list) {
    if (!list) return;
    list->ops = NULL;
    list->op_count = 0;
    list->op_capacity = 0;
    list->images.images = NULL;
    list->images.count = 0;
    list->images.capacity = 0;
    list->width = 0.0f;
    list->height = 0.0f;
}

void cb_display_list_clear(CbDisplayList *list) {
    if (!list) return;
    list->op_count = 0;
    cb_image_store_drop(&list->images);
    list->width = 0.0f;
    list->height = 0.0f;
}

void cb_display_list_drop(CbDisplayList *list) {
    if (!list) return;
    if (list->ops) free(list->ops);
    list->ops = NULL;
    list->op_count = 0;
    list->op_capacity = 0;
    cb_image_store_drop(&list->images);
    list->width = 0.0f;
    list->height = 0.0f;
}

static int cb_dl_push_op(CbDisplayList *list, const CbPaintOp *op) {
    if (!list || !op) return -1;
    if (list->op_count >= list->op_capacity) {
        uint32_t ncap = list->op_capacity ? list->op_capacity * 2 : 64;
        CbPaintOp *grown = (CbPaintOp *)realloc(list->ops, (size_t)ncap * sizeof(CbPaintOp));
        if (!grown) return -1;
        list->ops = grown;
        list->op_capacity = ncap;
    }
    list->ops[list->op_count] = *op;
    list->op_count++;
    return 0;
}

/* ------------------------------------------------------------------ */
/* Small parsing helpers                                               */
/* ------------------------------------------------------------------ */

static int cb_p_ascii_lower(int c) {
    if (c >= 'A' && c <= 'Z') return c + ('a' - 'A');
    return c;
}

static int cb_p_strncaseeq(const char *a, const char *b, size_t n) {
    size_t i;
    for (i = 0; i < n; i++) {
        int ca = cb_p_ascii_lower((unsigned char)a[i]);
        int cb = cb_p_ascii_lower((unsigned char)b[i]);
        if (ca != cb) return 0;
        if (ca == 0) return 1;
    }
    return 1;
}

static int cb_p_strcaseeq(const char *a, const char *b) {
    size_t la, lb;
    if (!a || !b) return 0;
    la = strlen(a);
    lb = strlen(b);
    if (la != lb) return 0;
    return cb_p_strncaseeq(a, b, la);
}

static void cb_p_skip_ws(const char **s) {
    while (**s == ' ' || **s == '\t' || **s == '\n' || **s == '\r' || **s == '\f') (*s)++;
}

static int cb_p_hexval(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static float cb_p_clamp01(float v) {
    if (v < 0.0f) return 0.0f;
    if (v > 1.0f) return 1.0f;
    return v;
}

static int cb_p_parse_named_color(const char *name, size_t len, CbColor *out) {
    struct NamedColor {
        const char *name;
        uint8_t r, g, b, a;
    };
    static const struct NamedColor table[] = {
        {"transparent", 0, 0, 0, 0},
        {"black", 0, 0, 0, 255},
        {"white", 255, 255, 255, 255},
        {"red", 255, 0, 0, 255},
        {"green", 0, 128, 0, 255},
        {"blue", 0, 0, 255, 255},
        {"yellow", 255, 255, 0, 255},
        {"cyan", 0, 255, 255, 255},
        {"aqua", 0, 255, 255, 255},
        {"magenta", 255, 0, 255, 255},
        {"fuchsia", 255, 0, 255, 255},
        {"gray", 128, 128, 128, 255},
        {"grey", 128, 128, 128, 255},
        {"silver", 192, 192, 192, 255},
        {"lime", 0, 255, 0, 255},
        {"olive", 128, 128, 0, 255},
        {"maroon", 128, 0, 0, 255},
        {"navy", 0, 0, 128, 255},
        {"purple", 128, 0, 128, 255},
        {"teal", 0, 128, 128, 255},
        {"orange", 255, 165, 0, 255}
    };
    size_t i;
    for (i = 0; i < sizeof(table) / sizeof(table[0]); i++) {
        size_t n = strlen(table[i].name);
        if (n == len && cb_p_strncaseeq(name, table[i].name, n)) {
            *out = cb_color_rgba8(table[i].r, table[i].g, table[i].b, table[i].a);
            return 1;
        }
    }
    return 0;
}

static double cb_p_parse_number(const char *s, const char **out_end) {
    const char *p = s;
    int neg = 0;
    int digits = 0;
    double val = 0.0;
    double scale = 1.0;
    int exp = 0;
    int exp_neg = 0;
    cb_p_skip_ws(&p);
    if (*p == '+' || *p == '-') {
        neg = *p == '-';
        p++;
    }
    while (*p >= '0' && *p <= '9') {
        val = val * 10.0 + (double)(*p - '0');
        p++;
        digits++;
    }
    if (*p == '.') {
        p++;
        while (*p >= '0' && *p <= '9') {
            val = val * 10.0 + (double)(*p - '0');
            scale *= 10.0;
            p++;
            digits++;
        }
    }
    if (digits == 0) {
        if (out_end) *out_end = s;
        return 0.0;
    }
    val /= scale;
    if (*p == 'e' || *p == 'E') {
        const char *ep = p + 1;
        if (*ep == '+' || *ep == '-') {
            exp_neg = *ep == '-';
            ep++;
        }
        if (*ep >= '0' && *ep <= '9') {
            while (*ep >= '0' && *ep <= '9') {
                exp = exp * 10 + (*ep - '0');
                ep++;
            }
            p = ep;
            {
                int i;
                for (i = 0; i < exp && i < 40; i++) {
                    if (exp_neg) val /= 10.0;
                    else val *= 10.0;
                }
            }
        }
    }
    if (neg) val = -val;
    if (out_end) *out_end = p;
    return val;
}

/* Parses one colour at the start of `s`; advances `s` past it. */
static int cb_p_parse_color_token(const char **sp, CbColor *out) {
    const char *s;
    if (!sp || !*sp || !out) return 0;
    s = *sp;
    cb_p_skip_ws(&s);
    if (*s == '#') {
        const char *h = s + 1;
        int v0, v1, v2, v3, v4, v5, v6, v7;
        size_t n = 0;
        while (cb_p_hexval((unsigned char)h[n]) >= 0) n++;
        if (n == 3 || n == 4) {
            v0 = cb_p_hexval((unsigned char)h[0]);
            v1 = cb_p_hexval((unsigned char)h[1]);
            v2 = cb_p_hexval((unsigned char)h[2]);
            v3 = (n == 4) ? cb_p_hexval((unsigned char)h[3]) : 15;
            *out = cb_color_rgba8((uint8_t)(v0 * 17), (uint8_t)(v1 * 17), (uint8_t)(v2 * 17),
                                  (uint8_t)(v3 * 17));
            *sp = h + n;
            return 1;
        }
        if (n == 6 || n == 8) {
            v0 = cb_p_hexval((unsigned char)h[0]);
            v1 = cb_p_hexval((unsigned char)h[1]);
            v2 = cb_p_hexval((unsigned char)h[2]);
            v3 = cb_p_hexval((unsigned char)h[3]);
            v4 = cb_p_hexval((unsigned char)h[4]);
            v5 = cb_p_hexval((unsigned char)h[5]);
            v6 = (n == 8) ? cb_p_hexval((unsigned char)h[6]) / 15 * 17 : 255;
            v7 = (n == 8) ? (cb_p_hexval((unsigned char)h[6]) % 15 * 17 +
                             cb_p_hexval((unsigned char)h[7]) / 15 * 17) /
                               2
                          : 255;
            if (n == 8) {
                int a6 = cb_p_hexval((unsigned char)h[6]);
                int a7 = cb_p_hexval((unsigned char)h[7]);
                v6 = a6 * 16 + a7;
            }
            *out = cb_color_rgba8((uint8_t)(v0 * 16 + v1), (uint8_t)(v2 * 16 + v3),
                                  (uint8_t)(v4 * 16 + v5), (uint8_t)v6);
            (void)v7;
            *sp = h + n;
            return 1;
        }
        return 0;
    }
    if (cb_p_strncaseeq(s, "rgb(", 4) || cb_p_strncaseeq(s, "rgba(", 5)) {
        const char *p = strchr(s, '(') + 1;
        double comp[4];
        int i;
        comp[0] = 0.0;
        comp[1] = 0.0;
        comp[2] = 0.0;
        comp[3] = 1.0;
        for (i = 0; i < 4; i++) {
            const char *end = p;
            double v;
            cb_p_skip_ws(&p);
            v = cb_p_parse_number(p, &end);
            if (end == p) break;
            p = end;
            if (*p == '%') {
                v = v * 255.0 / 100.0;
                p++;
            }
            comp[i] = v;
            cb_p_skip_ws(&p);
            if (*p == ',') p++;
            if (*p == '/') {
                p++;
                cb_p_skip_ws(&p);
                v = cb_p_parse_number(p, &end);
                if (end != p) {
                    comp[3] = v;
                    p = end;
                }
            }
            if (*p == ')') {
                p++;
                break;
            }
        }
        {
            const char *close = strchr(p, ')');
            double r = comp[0] / 255.0;
            double g = comp[1] / 255.0;
            double b = comp[2] / 255.0;
            double a = comp[3];
            if (a > 1.0) a = a / 255.0;
            out->r = (float)(r < 0 ? 0 : (r > 1 ? 1 : r));
            out->g = (float)(g < 0 ? 0 : (g > 1 ? 1 : g));
            out->b = (float)(b < 0 ? 0 : (b > 1 ? 1 : b));
            out->a = (float)(a < 0 ? 0 : (a > 1 ? 1 : a));
            *sp = close ? close + 1 : p;
            return 1;
        }
    }
    {
        const char *start = s;
        size_t n = 0;
        while (s[n] && ((s[n] >= 'a' && s[n] <= 'z') || (s[n] >= 'A' && s[n] <= 'Z'))) n++;
        if (n > 0 && cb_p_parse_named_color(start, n, out)) {
            *sp = start + n;
            return 1;
        }
    }
    return 0;
}

static float cb_p_parse_length(const char *s, float pct, float fallback) {
    const char *end = s;
    double v;
    if (!s) return fallback;
    cb_p_skip_ws(&s);
    v = cb_p_parse_number(s, &end);
    if (end == s) return fallback;
    while (*end == ' ' || *end == '\t') end++;
    if (*end == '%') {
        if (pct > 0.0f) return (float)(v * pct / 100.0);
        return fallback;
    }
    if (*end == 'e' || *end == 'E') {
        const char *after = end + 1;
        if (*after == 'm' || *after == 'M') {
            double base = (double)(pct > 0.0f ? pct : 16.0f);
            return (float)(v * base);
        }
    }
    return (float)v;
}

/* Finds `url(...)` in a background-image value; copies URL into out. */
static int cb_p_extract_url(const char *s, char *out, size_t out_cap) {
    const char *p;
    const char *start;
    size_t n;
    if (!s || !out || out_cap == 0) return 0;
    p = strstr(s, "url(");
    if (!p) return 0;
    p += 4;
    while (*p == ' ' || *p == '\t') p++;
    if (*p == '"' || *p == '\'') {
        char q = *p++;
        start = p;
        while (*p && *p != q) p++;
        n = (size_t)(p - start);
    } else {
        start = p;
        while (*p && *p != ')' && *p != ' ' && *p != '\t') p++;
        n = (size_t)(p - start);
    }
    if (n == 0 || n >= out_cap) return 0;
    memcpy(out, start, n);
    out[n] = '\0';
    return 1;
}

/* Parses the first colour in a declaration value. Returns 1 on success. */
static int cb_p_parse_first_color(const char *raw, CbColor *out) {
    const char *p = raw;
    while (p && *p) {
        if (cb_p_parse_color_token(&p, out)) return 1;
        if (*p == '(') {
            int depth = 1;
            p++;
            while (*p && depth > 0) {
                if (*p == '(') depth++;
                else if (*p == ')') depth--;
                p++;
            }
        } else if (*p) {
            p++;
        }
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Style helpers                                                       */
/* ------------------------------------------------------------------ */

typedef struct CbProps {
    uint32_t background_color;
    uint32_t background_image;
    uint32_t background;
    uint32_t color;
    uint32_t border_top_width;
    uint32_t border_right_width;
    uint32_t border_bottom_width;
    uint32_t border_left_width;
    uint32_t border_top_style;
    uint32_t border_right_style;
    uint32_t border_bottom_style;
    uint32_t border_left_style;
    uint32_t border_top_color;
    uint32_t border_right_color;
    uint32_t border_bottom_color;
    uint32_t border_left_color;
    uint32_t border_color;
    uint32_t border;
    uint32_t border_radius;
    uint32_t border_top_left_radius;
    uint32_t border_top_right_radius;
    uint32_t border_bottom_right_radius;
    uint32_t border_bottom_left_radius;
    uint32_t opacity;
    uint32_t box_shadow;
    uint32_t overflow;
    uint32_t overflow_x;
    uint32_t overflow_y;
    uint32_t position;
    uint32_t z_index;
    uint32_t visibility;
    uint32_t display;
} CbProps;

static void cb_p_props_init(CbIntern *in, CbProps *p) {
    if (!in || !p) return;
    p->background_color = cb_intern_get(in, "background-color");
    p->background_image = cb_intern_get(in, "background-image");
    p->background = cb_intern_get(in, "background");
    p->color = cb_intern_get(in, "color");
    p->border_top_width = cb_intern_get(in, "border-top-width");
    p->border_right_width = cb_intern_get(in, "border-right-width");
    p->border_bottom_width = cb_intern_get(in, "border-bottom-width");
    p->border_left_width = cb_intern_get(in, "border-left-width");
    p->border_top_style = cb_intern_get(in, "border-top-style");
    p->border_right_style = cb_intern_get(in, "border-right-style");
    p->border_bottom_style = cb_intern_get(in, "border-bottom-style");
    p->border_left_style = cb_intern_get(in, "border-left-style");
    p->border_top_color = cb_intern_get(in, "border-top-color");
    p->border_right_color = cb_intern_get(in, "border-right-color");
    p->border_bottom_color = cb_intern_get(in, "border-bottom-color");
    p->border_left_color = cb_intern_get(in, "border-left-color");
    p->border_color = cb_intern_get(in, "border-color");
    p->border = cb_intern_get(in, "border");
    p->border_radius = cb_intern_get(in, "border-radius");
    p->border_top_left_radius = cb_intern_get(in, "border-top-left-radius");
    p->border_top_right_radius = cb_intern_get(in, "border-top-right-radius");
    p->border_bottom_right_radius = cb_intern_get(in, "border-bottom-right-radius");
    p->border_bottom_left_radius = cb_intern_get(in, "border-bottom-left-radius");
    p->opacity = cb_intern_get(in, "opacity");
    p->box_shadow = cb_intern_get(in, "box-shadow");
    p->overflow = cb_intern_get(in, "overflow");
    p->overflow_x = cb_intern_get(in, "overflow-x");
    p->overflow_y = cb_intern_get(in, "overflow-y");
    p->position = cb_intern_get(in, "position");
    p->z_index = cb_intern_get(in, "z-index");
    p->visibility = cb_intern_get(in, "visibility");
    p->display = cb_intern_get(in, "display");
}

/* ------------------------------------------------------------------ */
/* Build context                                                       */
/* ------------------------------------------------------------------ */

typedef struct CbBuild {
    CbDisplayList *list;
    const CbLayout *layout;
    const CbDom *dom;
    const CbStyleTable *styles;
    CbFontDb *fonts;
    CbPaintOpts opts;
    CbPaintImageLoader loader;
    void *loader_ctx;
    CbIntern *intern;
    CbProps props;
    CbColor default_color;
    float scale;
    float tx;
    float ty;
    uint32_t depth;
} CbBuild;

static const char *cb_b_raw(CbBuild *b, uint32_t node, uint32_t prop) {
    if (!b || !b->styles || node == CB_NODE_NONE || prop == 0) return "";
    return cb_style_raw(b->styles, node, prop);
}

static int cb_b_color(CbBuild *b, uint32_t node, uint32_t prop, CbColor *out) {
    if (!b || !b->styles || node == CB_NODE_NONE || prop == 0) return 0;
    return cb_style_color(b->styles, node, prop, out);
}

static uint32_t cb_b_keyword(CbBuild *b, uint32_t node, uint32_t prop) {
    if (!b || !b->styles || node == CB_NODE_NONE || prop == 0) return 0;
    return cb_style_keyword(b->styles, node, prop);
}

static int cb_b_kw_is(CbBuild *b, uint32_t node, uint32_t prop, const char *kw) {
    uint32_t id = cb_b_keyword(b, node, prop);
    if (!id || !b->intern) return 0;
    return cb_p_strcaseeq(cb_intern_str(b->intern, id), kw);
}

static float cb_b_len(CbBuild *b, uint32_t node, uint32_t prop, float fallback) {
    if (!b || !b->styles || node == CB_NODE_NONE || prop == 0) return fallback;
    return cb_style_len(b->styles, node, prop, 0.0f, fallback);
}

static float cb_b_number(CbBuild *b, uint32_t node, uint32_t prop, float fallback) {
    float v = fallback;
    if (!b || !b->styles || node == CB_NODE_NONE || prop == 0) return fallback;
    if (cb_style_number(b->styles, node, prop, fallback, &v)) return v;
    return fallback;
}

static CbRect cb_b_rect(CbBuild *b, CbRect r) {
    return cb_rect_make((r.x + b->tx) * b->scale, (r.y + b->ty) * b->scale, r.w * b->scale,
                        r.h * b->scale);
}

static CbColor cb_b_current_color(CbBuild *b, uint32_t node) {
    CbColor c = b->default_color;
    CbColor tmp;
    if (cb_b_color(b, node, b->props.color, &tmp)) c = tmp;
    return c;
}

/* ------------------------------------------------------------------ */
/* Rasterized text helper                                              */
/* ------------------------------------------------------------------ */

static int cb_b_rasterize_run(CbBuild *b, const CbTextRun *run, CbImage *out,
                              float *out_baseline) {
    CbGlyphRun gr;
    CbFontMetrics fm;
    const char *text;
    const char *intern_text;
    size_t len, gi;
    float size_dev, ascent, descent, base_y, width_css, height_css, w_f, h_f, pen;
    int w, h;
    CbCanvas tmp;
    CbColor color;
    CbPath path;
    uint32_t node;

    if (!b || !run || !out || !b->fonts || run->font == 0) return -1;
    if (run->text != 0 && b->intern) {
        intern_text = cb_intern_str(b->intern, run->text);
        text = intern_text ? intern_text : "";
    } else {
        text = cb_dom_text(b->dom, run->node);
    }
    if (!text || text[0] == '\0') return -1;
    len = strlen(text);
    size_dev = (run->size_px > 0.0f ? run->size_px : 16.0f) * b->scale;
    if (size_dev <= 0.5f) size_dev = 0.5f;

    cb_glyph_run_init(&gr);
    if (cb_font_shape(b->fonts, run->font, text, len, size_dev, &gr) != 0 || gr.count == 0) {
        cb_glyph_run_drop(&gr);
        return -1;
    }
    memset(&fm, 0, sizeof(fm));
    if (cb_font_metrics(b->fonts, run->font, size_dev, &fm) != 0) {
        fm.ascent = size_dev * 0.8f;
        fm.descent = size_dev * 0.2f;
    }
    ascent = fm.ascent > 0.0f ? fm.ascent : size_dev * 0.8f;
    descent = fm.descent > 0.0f ? fm.descent : size_dev * 0.2f;

    width_css = run->width * b->scale;
    if (width_css < gr.width) width_css = gr.width;
    height_css = run->height * b->scale;
    if (height_css <= 0.0f) height_css = ascent + descent;

    w_f = ceilf(width_css) + 3.0f;
    h_f = ceilf(height_css) + 3.0f;
    if (w_f < 1.0f) w_f = 1.0f;
    if (h_f < 1.0f) h_f = 1.0f;
    if (w_f > 8192.0f) w_f = 8192.0f;
    if (h_f > 8192.0f) h_f = 8192.0f;
    w = (int)w_f;
    h = (int)h_f;
    if (cb_canvas_init(&tmp, (uint32_t)w, (uint32_t)h) != 0) {
        cb_glyph_run_drop(&gr);
        return -1;
    }

    node = run->color_prop_node != CB_NODE_NONE ? run->color_prop_node : run->node;
    color = cb_b_current_color(b, node);
    base_y = ceilf(ascent) + 1.0f;

    for (gi = 0; gi < gr.count; gi++) {
        CbGlyph *g = &gr.glyphs[gi];
        uint32_t pi;
        if (g->glyph_id == 0) continue;
        cb_path_init(&path);
        if (cb_font_glyph_path(b->fonts, run->font, g->glyph_id, size_dev, &path) == 0 &&
            path.point_count > 0) {
            pen = 1.0f + g->x;
            for (pi = 0; pi < path.point_count; pi++) {
                path.points[pi].x += pen;
                path.points[pi].y += base_y;
            }
            cb_canvas_fill_path(&tmp, &path, color, NULL, CB_BLEND_NORMAL);
        }
        cb_path_drop(&path);
    }
    cb_glyph_run_drop(&gr);

    out->pixels = tmp.pixels;
    out->width = (uint32_t)w;
    out->height = (uint32_t)h;
    out->owns = 1;
    if (out_baseline) *out_baseline = base_y;
    tmp.pixels = NULL;
    tmp.owns = 0;
    cb_canvas_drop(&tmp);
    return 0;
}

/* ------------------------------------------------------------------ */
/* Op emitters                                                         */
/* ------------------------------------------------------------------ */

static void cb_op_default(CbPaintOp *op) {
    memset(op, 0, sizeof(*op));
    op->box = CB_INDEX_NONE;
    op->node = CB_NODE_NONE;
    op->opacity = 1.0f;
    op->blend = CB_BLEND_NORMAL;
}

static int cb_emit_rect(CbBuild *b, uint32_t box, uint32_t node, CbRect r, CbColor color,
                        uint32_t flags) {
    CbPaintOp op;
    if (color.a <= 0.0f) return 0;
    if (r.w <= 0.0f || r.h <= 0.0f) return 0;
    cb_op_default(&op);
    op.kind = CB_PAINT_OP_RECT;
    op.box = box;
    op.node = node;
    op.rect = cb_b_rect(b, r);
    op.color = color;
    op.flags = flags;
    return cb_dl_push_op(b->list, &op);
}

static int cb_emit_round_rect(CbBuild *b, uint32_t box, uint32_t node, CbRect r, CbColor color,
                              const float radius[4]) {
    CbPaintOp op;
    if (color.a <= 0.0f) return 0;
    if (r.w <= 0.0f || r.h <= 0.0f) return 0;
    cb_op_default(&op);
    op.kind = CB_PAINT_OP_ROUND_RECT;
    op.box = box;
    op.node = node;
    op.rect = cb_b_rect(b, r);
    op.color = color;
    op.radius[0] = radius[0] * b->scale;
    op.radius[1] = radius[1] * b->scale;
    op.radius[2] = radius[2] * b->scale;
    op.radius[3] = radius[3] * b->scale;
    return cb_dl_push_op(b->list, &op);
}

static int cb_emit_border(CbBuild *b, uint32_t box, uint32_t node, CbRect r, CbColor color,
                          const float widths[4]) {
    CbPaintOp op;
    if (color.a <= 0.0f) return 0;
    if (r.w <= 0.0f || r.h <= 0.0f) return 0;
    if (widths[0] <= 0.0f && widths[1] <= 0.0f && widths[2] <= 0.0f && widths[3] <= 0.0f) return 0;
    cb_op_default(&op);
    op.kind = CB_PAINT_OP_BORDER;
    op.box = box;
    op.node = node;
    op.rect = cb_b_rect(b, r);
    op.color = color;
    op.border_width[0] = widths[0] * b->scale;
    op.border_width[1] = widths[1] * b->scale;
    op.border_width[2] = widths[2] * b->scale;
    op.border_width[3] = widths[3] * b->scale;
    return cb_dl_push_op(b->list, &op);
}

static int cb_emit_clip_push(CbBuild *b, CbRect r) {
    CbPaintOp op;
    cb_op_default(&op);
    op.kind = CB_PAINT_OP_CLIP_PUSH;
    op.rect = cb_b_rect(b, r);
    return cb_dl_push_op(b->list, &op);
}

static int cb_emit_clip_pop(CbBuild *b) {
    CbPaintOp op;
    cb_op_default(&op);
    op.kind = CB_PAINT_OP_CLIP_POP;
    return cb_dl_push_op(b->list, &op);
}

static int cb_emit_layer_push(CbBuild *b, uint32_t box, float opacity, uint32_t blend) {
    CbPaintOp op;
    cb_op_default(&op);
    op.kind = CB_PAINT_OP_LAYER_PUSH;
    op.box = box;
    op.opacity = cb_p_clamp01(opacity);
    op.blend = blend;
    return cb_dl_push_op(b->list, &op);
}

static int cb_emit_layer_pop(CbBuild *b) {
    CbPaintOp op;
    cb_op_default(&op);
    op.kind = CB_PAINT_OP_LAYER_POP;
    return cb_dl_push_op(b->list, &op);
}

/* Image pointer is stored as a 1-based image index until build finalizes. */
static int cb_emit_image(CbBuild *b, uint32_t box, uint32_t node, CbRect r, uint32_t image_index,
                         uint32_t kind) {
    CbPaintOp op;
    if (r.w <= 0.0f || r.h <= 0.0f) return 0;
    cb_op_default(&op);
    op.kind = kind;
    op.box = box;
    op.node = node;
    op.rect = cb_b_rect(b, r);
    op.image = (CbImage *)(uintptr_t)(image_index + 1u);
    return cb_dl_push_op(b->list, &op);
}

static int cb_emit_shadow(CbBuild *b, uint32_t box, uint32_t node, CbRect r, CbColor color,
                          float blur) {
    CbPaintOp op;
    if (r.w <= 0.0f || r.h <= 0.0f) return 0;
    if (color.a <= 0.0f) return 0;
    cb_op_default(&op);
    op.kind = CB_PAINT_OP_SHADOW;
    op.box = box;
    op.node = node;
    op.rect = cb_b_rect(b, r);
    op.color = color;
    op.blur = blur * b->scale;
    return cb_dl_push_op(b->list, &op);
}

/* ------------------------------------------------------------------ */
/* Box style queries                                                   */
/* ------------------------------------------------------------------ */

static int cb_b_has_style(const CbBox *box, const CbLayout *layout) {
    if (!box || !layout) return 0;
    (void)layout;
    return box->node != CB_NODE_NONE;
}

static int cb_b_visible(CbBuild *b, const CbBox *box) {
    uint32_t kw;
    if (!box || !b->styles) return 1;
    if (box->node == CB_NODE_NONE) return 1;
    kw = cb_b_keyword(b, box->node, b->props.visibility);
    if (kw && b->intern) {
        const char *s = cb_intern_str(b->intern, kw);
        if (cb_p_strcaseeq(s, "hidden") || cb_p_strcaseeq(s, "collapse")) return 0;
    }
    return 1;
}

static int cb_b_positioned(CbBuild *b, const CbBox *box) {
    uint32_t kw;
    const char *s;
    if (!box || !b->styles || box->node == CB_NODE_NONE) return 0;
    kw = cb_b_keyword(b, box->node, b->props.position);
    if (!kw || !b->intern) return 0;
    s = cb_intern_str(b->intern, kw);
    if (cb_p_strcaseeq(s, "relative") || cb_p_strcaseeq(s, "absolute") ||
        cb_p_strcaseeq(s, "fixed") || cb_p_strcaseeq(s, "sticky"))
        return 1;
    return 0;
}

static int cb_b_z_value(CbBuild *b, const CbBox *box, int *has_z) {
    const char *raw;
    const char *end = "";
    double v;
    *has_z = 0;
    if (!box || !b->styles || box->node == CB_NODE_NONE) return 0;
    raw = cb_b_raw(b, box->node, b->props.z_index);
    if (raw && raw[0] != '\0') {
        if (cb_p_strcaseeq(raw, "auto")) return 0;
        v = cb_p_parse_number(raw, &end);
        if (end != raw) {
            *has_z = 1;
            return (int)v;
        }
    }
    return 0;
}

static float cb_b_opacity(CbBuild *b, const CbBox *box) {
    float v;
    if (!box || !b->styles || box->node == CB_NODE_NONE) return 1.0f;
    v = cb_b_number(b, box->node, b->props.opacity, 1.0f);
    return cb_p_clamp01(v);
}

static int cb_b_creates_context(CbBuild *b, const CbBox *box) {
    int has_z = 0;
    float op;
    if (!box) return 0;
    if (box->parent == CB_INDEX_NONE) return 1;
    if (b->styles && box->node != CB_NODE_NONE) {
        if (cb_b_kw_is(b, box->node, b->props.position, "fixed")) return 1;
        if (cb_b_kw_is(b, box->node, b->props.position, "sticky")) return 1;
        (void)cb_b_z_value(b, box, &has_z);
        if (has_z) return 1;
    }
    op = cb_b_opacity(b, box);
    if (op < 0.9999f) return 1;
    return 0;
}

static int cb_b_is_hoisted(CbBuild *b, const CbBox *box) {
    if (!box) return 0;
    if (box->parent == CB_INDEX_NONE) return 0;
    if (cb_b_positioned(b, box)) return 1;
    if (cb_b_creates_context(b, box)) return 1;
    return 0;
}

static int cb_b_clips_overflow(CbBuild *b, const CbBox *box, CbRect *out) {
    uint32_t kx, ky;
    const char *sx = "";
    const char *sy = "";
    int clip_x = 0;
    int clip_y = 0;
    if (!box || !b->styles || box->node == CB_NODE_NONE) return 0;
    kx = cb_b_keyword(b, box->node, b->props.overflow_x);
    ky = cb_b_keyword(b, box->node, b->props.overflow_y);
    if (!kx) kx = cb_b_keyword(b, box->node, b->props.overflow);
    if (!ky) ky = cb_b_keyword(b, box->node, b->props.overflow);
    if (!b->intern) return 0;
    if (kx) sx = cb_intern_str(b->intern, kx);
    if (ky) sy = cb_intern_str(b->intern, ky);
    if (cb_p_strcaseeq(sx, "hidden") || cb_p_strcaseeq(sx, "scroll") ||
        cb_p_strcaseeq(sx, "auto") || cb_p_strcaseeq(sx, "clip"))
        clip_x = 1;
    if (cb_p_strcaseeq(sy, "hidden") || cb_p_strcaseeq(sy, "scroll") ||
        cb_p_strcaseeq(sy, "auto") || cb_p_strcaseeq(sy, "clip"))
        clip_y = 1;
    if (!clip_x && !clip_y) return 0;
    if (out) {
        CbRect r = box->rect;
        r.x += box->border.left;
        r.y += box->border.top;
        r.w -= box->border.left + box->border.right;
        r.h -= box->border.top + box->border.bottom;
        if (r.w < 0.0f) r.w = 0.0f;
        if (r.h < 0.0f) r.h = 0.0f;
        *out = r;
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* Decoration parsing                                                  */
/* ------------------------------------------------------------------ */

static int cb_b_border_enabled(CbBuild *b, const CbBox *box, int side, float width) {
    uint32_t prop;
    uint32_t kw;
    const char *s;
    if (width <= 0.0f) return 0;
    if (!b->styles || box->node == CB_NODE_NONE) return 1;
    if (side == 0) prop = b->props.border_top_style;
    else if (side == 1) prop = b->props.border_right_style;
    else if (side == 2) prop = b->props.border_bottom_style;
    else prop = b->props.border_left_style;
    kw = cb_b_keyword(b, box->node, prop);
    if (!kw || !b->intern) return 1; /* style omitted: solid by default when width set */
    s = cb_intern_str(b->intern, kw);
    if (cb_p_strcaseeq(s, "none") || cb_p_strcaseeq(s, "hidden")) return 0;
    return 1;
}

static float cb_b_border_width(CbBuild *b, const CbBox *box, int side) {
    float w = 0.0f;
    switch (side) {
        case 0:
            w = box->border.top;
            if (w <= 0.0f) w = cb_b_len(b, box->node, b->props.border_top_width, 0.0f);
            break;
        case 1:
            w = box->border.right;
            if (w <= 0.0f) w = cb_b_len(b, box->node, b->props.border_right_width, 0.0f);
            break;
        case 2:
            w = box->border.bottom;
            if (w <= 0.0f) w = cb_b_len(b, box->node, b->props.border_bottom_width, 0.0f);
            break;
        default:
            w = box->border.left;
            if (w <= 0.0f) w = cb_b_len(b, box->node, b->props.border_left_width, 0.0f);
            break;
    }
    if (w < 0.0f) w = 0.0f;
    return w;
}

static CbColor cb_b_border_color(CbBuild *b, const CbBox *box, int side) {
    CbColor c;
    uint32_t prop;
    uint32_t kw;
    const char *s;
    switch (side) {
        case 0: prop = b->props.border_top_color; break;
        case 1: prop = b->props.border_right_color; break;
        case 2: prop = b->props.border_bottom_color; break;
        default: prop = b->props.border_left_color; break;
    }
    if (cb_b_color(b, box->node, prop, &c)) return c;
    if (cb_b_color(b, box->node, b->props.border_color, &c)) return c;
    if (b->styles && box->node != CB_NODE_NONE) {
        kw = cb_b_keyword(b, box->node, prop);
        if (kw && b->intern) {
            s = cb_intern_str(b->intern, kw);
            if (s && cb_p_parse_first_color(s, &c)) return c;
        }
        s = cb_b_raw(b, box->node, b->props.border);
        if (s && s[0] && cb_p_parse_first_color(s, &c)) return c;
    }
    return cb_b_current_color(b, box->node);
}

static int cb_b_radius(CbBuild *b, const CbBox *box, float radius[4]) {
    int any = 0;
    int i;
    uint32_t props[4];
    float w = box->rect.w > 0.0f ? box->rect.w : 1.0f;
    float h = box->rect.h > 0.0f ? box->rect.h : 1.0f;
    float base = 0.0f;
    const char *raw;
    props[0] = b->props.border_top_left_radius;
    props[1] = b->props.border_top_right_radius;
    props[2] = b->props.border_bottom_right_radius;
    props[3] = b->props.border_bottom_left_radius;
    if (b->styles && box->node != CB_NODE_NONE) {
        raw = cb_b_raw(b, box->node, b->props.border_radius);
        if (raw && raw[0]) base = cb_p_parse_length(raw, 0.0f, 0.0f);
    }
    for (i = 0; i < 4; i++) {
        float v = base;
        if (b->styles && box->node != CB_NODE_NONE) {
            raw = cb_b_raw(b, box->node, props[i]);
            if (raw && raw[0]) v = cb_p_parse_length(raw, 0.0f, base);
            if (v <= 0.0f) {
                float l = cb_b_len(b, box->node, props[i], 0.0f);
                if (l > 0.0f) v = l;
            }
        }
        if (v < 0.0f) v = 0.0f;
        if (v > w * 0.5f) v = w * 0.5f;
        if (v > h * 0.5f) v = h * 0.5f;
        radius[i] = v;
        if (v > 0.0f) any = 1;
    }
    return any;
}

/* Parses one shadow segment: [inset] dx dy [blur [spread]] [color]. */
static int cb_b_parse_shadow_segment(const char *seg, size_t len, float *dx, float *dy,
                                     float *blur, float *spread, CbColor *color, int *inset) {
    char buf[256];
    const char *p;
    size_t n = len < sizeof(buf) - 1 ? len : sizeof(buf) - 1;
    int nums = 0;
    int got_color = 0;
    const char *tokens[8];
    size_t tlens[8];
    int count = 0;
    if (!seg || n == 0) return 0;
    memcpy(buf, seg, n);
    buf[n] = '\0';
    *dx = 0.0f;
    *dy = 0.0f;
    *blur = 0.0f;
    *spread = 0.0f;
    *color = cb_color_rgba8(0, 0, 0, 128);
    *inset = 0;
    p = buf;
    while (*p) {
        const char *start;
        cb_p_skip_ws(&p);
        if (!*p) break;
        start = p;
        if (*p == '(') {
            int depth = 0;
            while (*p) {
                if (*p == '(') depth++;
                else if (*p == ')') {
                    depth--;
                    if (depth == 0) {
                        p++;
                        break;
                    }
                }
                p++;
            }
        } else {
            while (*p && *p != ' ' && *p != '\t' && *p != '(') p++;
        }
        if (count < 8) {
            tokens[count] = start;
            tlens[count] = (size_t)(p - start);
            count++;
        }
    }
    if (count == 0) return 0;
    {
        int i;
        for (i = 0; i < count; i++) {
            char tmp[64];
            size_t tn = tlens[i] < sizeof(tmp) - 1 ? tlens[i] : sizeof(tmp) - 1;
            memcpy(tmp, tokens[i], tn);
            tmp[tn] = '\0';
            if (cb_p_strcaseeq(tmp, "inset")) {
                *inset = 1;
                continue;
            }
            {
                const char *cp = tmp;
                CbColor c;
                if (cb_p_parse_color_token(&cp, &c)) {
                    *color = c;
                    got_color = 1;
                    continue;
                }
            }
            {
                const char *end = tmp;
                double v = cb_p_parse_number(tmp, &end);
                if (end != tmp) {
                    if (nums == 0) *dx = (float)v;
                    else if (nums == 1) *dy = (float)v;
                    else if (nums == 2) *blur = (float)v;
                    else if (nums == 3) *spread = (float)v;
                    nums++;
                }
            }
            (void)got_color;
        }
    }
    return nums >= 1;
}

static int cb_b_emit_shadows(CbBuild *b, uint32_t box_idx, const CbBox *box) {
    const char *raw;
    const char *p;
    const char *start;
    int depth = 0;
    if (!box || !b->styles || box->node == CB_NODE_NONE) return 0;
    raw = cb_b_raw(b, box->node, b->props.box_shadow);
    if (!raw || raw[0] == '\0' || cb_p_strcaseeq(raw, "none")) return 0;
    p = raw;
    start = raw;
    while (1) {
        if (*p == '(') depth++;
        else if (*p == ')') depth--;
        if (*p == ',' && depth == 0) {
            float dx, dy, blur, spread;
            CbColor color;
            int inset = 0;
            if (cb_b_parse_shadow_segment(start, (size_t)(p - start), &dx, &dy, &blur, &spread,
                                          &color, &inset) &&
                !inset) {
                CbRect r = box->rect;
                r.x += dx - spread;
                r.y += dy - spread;
                r.w += spread * 2.0f;
                r.h += spread * 2.0f;
                cb_emit_shadow(b, box_idx, box->node, r, color, blur);
            }
            p++;
            start = p;
            continue;
        }
        if (*p == '\0') break;
        p++;
    }
    {
        float dx, dy, blur, spread;
        CbColor color;
        int inset = 0;
        if (cb_b_parse_shadow_segment(start, (size_t)(p - start), &dx, &dy, &blur, &spread,
                                      &color, &inset) &&
            !inset) {
            CbRect r = box->rect;
            r.x += dx - spread;
            r.y += dy - spread;
            r.w += spread * 2.0f;
            r.h += spread * 2.0f;
            cb_emit_shadow(b, box_idx, box->node, r, color, blur);
        }
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Painting a box's own decorations                                    */
/* ------------------------------------------------------------------ */

static void cb_b_paint_decor(CbBuild *b, uint32_t box_idx, const CbBox *box) {
    uint32_t node;
    CbColor bg;
    int have_bg = 0;
    float radius[4];
    int rounded;
    float border_w[4];
    int border_on[4];
    CbColor border_c[4];
    int i;
    int all_same;
    const char *bg_raw = "";

    if (!box || !cb_b_has_style(box, b->layout)) return;
    node = box->node;
    if (!cb_b_visible(b, box)) return;

    cb_b_emit_shadows(b, box_idx, box);

    /* background-color, then the `background` shorthand fallback. */
    memset(&bg, 0, sizeof(bg));
    if (cb_b_color(b, node, b->props.background_color, &bg)) {
        have_bg = bg.a > 0.0f;
    }
    if (!have_bg) {
        bg_raw = cb_b_raw(b, node, b->props.background);
        if (bg_raw && bg_raw[0] && !cb_p_strcaseeq(bg_raw, "none")) {
            CbColor parsed;
            if (cb_p_parse_first_color(bg_raw, &parsed)) {
                bg = parsed;
                have_bg = parsed.a > 0.0f;
            }
        }
    }
    rounded = cb_b_radius(b, box, radius);
    if (have_bg) {
        if (rounded) cb_emit_round_rect(b, box_idx, node, box->rect, bg, radius);
        else cb_emit_rect(b, box_idx, node, box->rect, bg, 0);
    }

    /* background-image: url(...) */
    {
        const char *img_raw = cb_b_raw(b, node, b->props.background_image);
        if ((!img_raw || !img_raw[0]) && bg_raw) img_raw = bg_raw;
        if (img_raw && img_raw[0]) {
            char url[512];
            if (cb_p_extract_url(img_raw, url, sizeof(url)) && b->loader) {
                CbImage img;
                memset(&img, 0, sizeof(img));
                if (b->loader(b->loader_ctx, url, &img) == 0) {
                    int idx = cb_image_store_add(&b->list->images, img);
                    if (idx >= 0) {
                        CbRect r = box->rect;
                        r.x += box->border.left;
                        r.y += box->border.top;
                        r.w -= box->border.left + box->border.right;
                        r.h -= box->border.top + box->border.bottom;
                        if (r.w > 0.0f && r.h > 0.0f)
                            cb_emit_image(b, box_idx, node, r, (uint32_t)idx, CB_PAINT_OP_IMAGE);
                    }
                }
            }
        }
    }

    /* borders */
    all_same = 1;
    for (i = 0; i < 4; i++) {
        border_w[i] = cb_b_border_width(b, box, i);
        border_on[i] = cb_b_border_enabled(b, box, i, border_w[i]);
        if (border_on[i]) border_c[i] = cb_b_border_color(b, box, i);
        else {
            border_c[i].r = 0;
            border_c[i].g = 0;
            border_c[i].b = 0;
            border_c[i].a = 0;
        }
        if (i > 0 && border_on[i] && border_on[0]) {
            if (fabsf(border_c[i].r - border_c[0].r) > 0.001f ||
                fabsf(border_c[i].g - border_c[0].g) > 0.001f ||
                fabsf(border_c[i].b - border_c[0].b) > 0.001f ||
                fabsf(border_c[i].a - border_c[0].a) > 0.001f)
                all_same = 0;
        }
    }
    {
        int any_on = border_on[0] || border_on[1] || border_on[2] || border_on[3];
        if (any_on && all_same && border_on[0] && border_on[1] && border_on[2] && border_on[3]) {
            float widths[4];
            for (i = 0; i < 4; i++) widths[i] = border_w[i];
            cb_emit_border(b, box_idx, node, box->rect, border_c[0], widths);
        } else if (any_on) {
            CbRect r = box->rect;
            if (border_on[0] && border_w[0] > 0.0f) {
                CbRect t = cb_rect_make(r.x, r.y, r.w, border_w[0]);
                cb_emit_rect(b, box_idx, node, t, border_c[0], 0);
            }
            if (border_on[2] && border_w[2] > 0.0f) {
                CbRect t = cb_rect_make(r.x, r.y + r.h - border_w[2], r.w, border_w[2]);
                cb_emit_rect(b, box_idx, node, t, border_c[2], 0);
            }
            if (border_on[3] && border_w[3] > 0.0f) {
                CbRect t = cb_rect_make(r.x, r.y + border_w[0], border_w[3],
                                        r.h - border_w[0] - border_w[2]);
                cb_emit_rect(b, box_idx, node, t, border_c[3], 0);
            }
            if (border_on[1] && border_w[1] > 0.0f) {
                CbRect t = cb_rect_make(r.x + r.w - border_w[1], r.y + border_w[0], border_w[1],
                                        r.h - border_w[0] - border_w[2]);
                cb_emit_rect(b, box_idx, node, t, border_c[1], 0);
            }
        }
    }
}

/* ------------------------------------------------------------------ */
/* Text and replaced content                                           */
/* ------------------------------------------------------------------ */

static void cb_b_paint_text(CbBuild *b, uint32_t box_idx, const CbBox *box) {
    uint32_t i;
    uint32_t start, count;
    if (!box || !b->layout || !b->fonts) return;
    if (box->text_run_count == 0) return;
    if (!cb_b_visible(b, box)) return;
    start = box->text_run_offset;
    count = box->text_run_count;
    if (start >= b->layout->run_count) return;
    if (start + count > b->layout->run_count) count = b->layout->run_count - start;
    for (i = 0; i < count; i++) {
        const CbTextRun *run = &b->layout->runs[start + i];
        CbImage img;
        CbPaintOp op;
        int idx;
        uint32_t node;
        float x_dev, y_dev, w, h, baseline_px;
        memset(&img, 0, sizeof(img));
        baseline_px = 0.0f;
        if (cb_b_rasterize_run(b, run, &img, &baseline_px) != 0) continue;
        idx = cb_image_store_add(&b->list->images, img);
        if (idx < 0) {
            cb_image_free(&img);
            continue;
        }
        node = run->color_prop_node != CB_NODE_NONE ? run->color_prop_node : run->node;
        x_dev = (run->x + b->tx) * b->scale;
        y_dev = (run->y + b->ty) * b->scale;
        w = (float)img.width;
        h = (float)img.height;
        cb_op_default(&op);
        op.kind = CB_PAINT_OP_TEXT;
        op.box = box_idx;
        op.node = node;
        op.run_index = start + i;
        /* run->x/y are the baseline origin in CSS px; the glyph bitmap has
         * its own baseline at baseline_px and 1 px left padding. */
        op.rect = cb_rect_make(x_dev - 1.0f, y_dev - baseline_px, w, h);
        op.color = cb_b_current_color(b, node);
        op.image = (CbImage *)(uintptr_t)((uint32_t)idx + 1u);
        cb_dl_push_op(b->list, &op);
    }
}

static void cb_b_paint_replaced(CbBuild *b, uint32_t box_idx, const CbBox *box) {
    uint32_t node;
    const char *tag;
    const char *src;
    if (!box || !b->dom || box->node == CB_NODE_NONE) return;
    node = box->node;
    tag = cb_dom_tag(b->dom, node);
    if (!tag) return;

    if (cb_p_strcaseeq(tag, "img")) {
        src = cb_dom_attr(b->dom, node, "src");
        if (src && src[0]) {
            if (b->loader) {
                CbImage img;
                int idx;
                memset(&img, 0, sizeof(img));
                if (b->loader(b->loader_ctx, src, &img) == 0) {
                    idx = cb_image_store_add(&b->list->images, img);
                    if (idx >= 0) {
                        CbRect r = box->content;
                        if (r.w <= 0.0f || r.h <= 0.0f) r = box->rect;
                        if (cb_emit_image(b, box_idx, node, r, (uint32_t)idx, CB_PAINT_OP_IMAGE) !=
                            0) {
                            /* ignore push failure */
                        }
                        return;
                    }
                }
            }
            {
                CbRect r = box->content;
                CbColor placeholder = cb_color_rgba8(220, 220, 220, 255);
                if (r.w <= 0.0f || r.h <= 0.0f) r = box->rect;
                cb_emit_rect(b, box_idx, node, r, placeholder, CB_PAINT_F_PLACEHOLDER);
            }
        }
        return;
    }
}

/* ------------------------------------------------------------------ */
/* Stacking order                                                      */
/* ------------------------------------------------------------------ */

typedef struct CbStackItem {
    uint32_t box;
    int z;
    uint32_t order;
} CbStackItem;

typedef struct CbStackList {
    CbStackItem *items;
    uint32_t count;
    uint32_t capacity;
} CbStackList;

static void cb_stack_list_init(CbStackList *list) {
    list->items = NULL;
    list->count = 0;
    list->capacity = 0;
}

static void cb_stack_list_drop(CbStackList *list) {
    if (list->items) free(list->items);
    list->items = NULL;
    list->count = 0;
    list->capacity = 0;
}

static int cb_stack_list_push(CbStackList *list, uint32_t box, int z, uint32_t order) {
    if (list->count >= list->capacity) {
        uint32_t ncap = list->capacity ? list->capacity * 2 : 16;
        CbStackItem *grown =
            (CbStackItem *)realloc(list->items, (size_t)ncap * sizeof(CbStackItem));
        if (!grown) return -1;
        list->items = grown;
        list->capacity = ncap;
    }
    list->items[list->count].box = box;
    list->items[list->count].z = z;
    list->items[list->count].order = order;
    list->count++;
    return 0;
}

static int cb_stack_item_cmp(const void *pa, const void *pb) {
    const CbStackItem *a = (const CbStackItem *)pa;
    const CbStackItem *b = (const CbStackItem *)pb;
    if (a->z != b->z) return a->z < b->z ? -1 : 1;
    if (a->order != b->order) return a->order < b->order ? -1 : 1;
    return 0;
}

static void cb_b_paint_flow(CbBuild *b, uint32_t box_idx);
static void cb_b_paint_item(CbBuild *b, uint32_t box_idx);
static void cb_b_paint_context_body(CbBuild *b, uint32_t box_idx);

static void cb_b_collect_items(CbBuild *b, uint32_t parent_box_idx, CbStackList *items,
                               uint32_t *order_counter) {
    const CbBox *parent;
    uint32_t child;
    int guard = 0;
    if (!b || !b->layout) return;
    parent = cb_layout_box(b->layout, parent_box_idx);
    if (!parent) return;
    child = parent->first_child;
    while (child != CB_INDEX_NONE && child < b->layout->box_count && guard < 100000) {
        const CbBox *cbx = cb_layout_box(b->layout, child);
        guard++;
        if (!cbx) break;
        if (cb_b_is_hoisted(b, cbx)) {
            int has_z = 0;
            int z = cb_b_z_value(b, cbx, &has_z);
            if (!has_z) z = 0;
            cb_stack_list_push(items, child, z, (*order_counter)++);
            if (!cb_b_creates_context(b, cbx)) {
                /* Positioned without a stacking context: its positioned
                 * descendants still belong to the enclosing context. */
                cb_b_collect_items(b, child, items, order_counter);
            }
        } else {
            cb_b_collect_items(b, child, items, order_counter);
        }
        child = cbx->next_sibling;
    }
}

static void cb_b_paint_flow_body(CbBuild *b, uint32_t box_idx) {
    const CbBox *box;
    uint32_t child;
    int clips = 0;
    CbRect clip;
    if (!b || !b->layout || box_idx >= b->layout->box_count) return;
    if (b->depth >= CB_PAINT_MAX_DEPTH) return;
    b->depth++;
    box = cb_layout_box(b->layout, box_idx);
    if (!box) {
        b->depth--;
        return;
    }
    cb_b_paint_decor(b, box_idx, box);
    cb_b_paint_replaced(b, box_idx, box);
    clips = cb_b_clips_overflow(b, box, &clip);
    if (clips) cb_emit_clip_push(b, clip);

    child = box->first_child;
    while (child != CB_INDEX_NONE && child < b->layout->box_count) {
        const CbBox *cbx = cb_layout_box(b->layout, child);
        if (!cbx) break;
        if (!cb_b_is_hoisted(b, cbx)) cb_b_paint_flow(b, child);
        child = cbx->next_sibling;
    }
    cb_b_paint_text(b, box_idx, box);

    if (clips) cb_emit_clip_pop(b);
    b->depth--;
}

static void cb_b_paint_flow(CbBuild *b, uint32_t box_idx) {
    const CbBox *box;
    float opacity;
    if (!b || !b->layout || box_idx >= b->layout->box_count) return;
    box = cb_layout_box(b->layout, box_idx);
    if (!box) return;
    opacity = cb_b_opacity(b, box);
    if (opacity < 0.9999f) {
        cb_emit_layer_push(b, box_idx, opacity, CB_BLEND_NORMAL);
        if (opacity > 0.0f) cb_b_paint_flow_body(b, box_idx);
        cb_emit_layer_pop(b);
    } else {
        cb_b_paint_flow_body(b, box_idx);
    }
}

static void cb_b_paint_context_body(CbBuild *b, uint32_t box_idx) {
    const CbBox *box = cb_layout_box(b->layout, box_idx);
    CbStackList items;
    uint32_t order_counter = 0;
    uint32_t i;
    CbRect clip;
    int clips;
    if (!box) return;

    cb_b_paint_decor(b, box_idx, box);
    cb_b_paint_replaced(b, box_idx, box);

    cb_stack_list_init(&items);
    cb_b_collect_items(b, box_idx, &items, &order_counter);

    /* Negative z-index contexts, sorted. */
    {
        CbStackList neg;
        CbStackList pos;
        cb_stack_list_init(&neg);
        cb_stack_list_init(&pos);
        for (i = 0; i < items.count; i++) {
            if (items.items[i].z < 0)
                cb_stack_list_push(&neg, items.items[i].box, items.items[i].z,
                                   items.items[i].order);
            else if (items.items[i].z > 0)
                cb_stack_list_push(&pos, items.items[i].box, items.items[i].z,
                                   items.items[i].order);
        }
        if (neg.count > 1) qsort(neg.items, neg.count, sizeof(CbStackItem), cb_stack_item_cmp);
        if (pos.count > 1) qsort(pos.items, pos.count, sizeof(CbStackItem), cb_stack_item_cmp);

        for (i = 0; i < neg.count; i++) cb_b_paint_item(b, neg.items[i].box);

        /* In-flow children and the box's own inline content. */
        clips = cb_b_clips_overflow(b, box, &clip);
        if (clips) cb_emit_clip_push(b, clip);
        {
            uint32_t child = box->first_child;
            while (child != CB_INDEX_NONE && child < b->layout->box_count) {
                const CbBox *cbx = cb_layout_box(b->layout, child);
                if (!cbx) break;
                if (!cb_b_is_hoisted(b, cbx)) cb_b_paint_flow(b, child);
                child = cbx->next_sibling;
            }
            cb_b_paint_text(b, box_idx, box);
        }
        if (clips) cb_emit_clip_pop(b);

        /* Positioned z=0 / auto items in document order. */
        for (i = 0; i < items.count; i++) {
            if (items.items[i].z == 0) cb_b_paint_item(b, items.items[i].box);
        }
        /* Positive z-index contexts, sorted. */
        for (i = 0; i < pos.count; i++) cb_b_paint_item(b, pos.items[i].box);

        cb_stack_list_drop(&neg);
        cb_stack_list_drop(&pos);
    }
    cb_stack_list_drop(&items);
}

static void cb_b_paint_item(CbBuild *b, uint32_t box_idx) {
    const CbBox *box;
    float opacity;
    int has_layer = 0;
    if (!b || !b->layout || box_idx >= b->layout->box_count) return;
    if (b->depth >= CB_PAINT_MAX_DEPTH) return;
    box = cb_layout_box(b->layout, box_idx);
    if (!box) return;
    b->depth++;
    opacity = cb_b_opacity(b, box);
    if (opacity < 0.9999f) {
        cb_emit_layer_push(b, box_idx, opacity, CB_BLEND_NORMAL);
        has_layer = 1;
        if (opacity <= 0.0f) {
            cb_emit_layer_pop(b);
            b->depth--;
            return;
        }
    }
    if (cb_b_creates_context(b, box)) {
        cb_b_paint_context_body(b, box_idx);
    } else {
        /* Positioned box without a stacking context: paint it as a flow box
         * whose hoisted children were collected by the enclosing context. */
        cb_b_paint_decor(b, box_idx, box);
        cb_b_paint_replaced(b, box_idx, box);
        {
            uint32_t child = box->first_child;
            CbRect clip;
            int clips = cb_b_clips_overflow(b, box, &clip);
            if (clips) cb_emit_clip_push(b, clip);
            while (child != CB_INDEX_NONE && child < b->layout->box_count) {
                const CbBox *cbx = cb_layout_box(b->layout, child);
                if (!cbx) break;
                if (!cb_b_is_hoisted(b, cbx)) cb_b_paint_flow(b, child);
                child = cbx->next_sibling;
            }
            cb_b_paint_text(b, box_idx, box);
            if (clips) cb_emit_clip_pop(b);
        }
    }
    if (has_layer) cb_emit_layer_pop(b);
    b->depth--;
}

/* ------------------------------------------------------------------ */
/* Build entry point                                                   */
/* ------------------------------------------------------------------ */

int cb_paint_build(CbDisplayList *list, const CbLayout *layout, const CbDom *dom,
                   const CbStyleTable *styles, CbFontDb *fonts, const CbPaintOpts *opts,
                   CbPaintImageLoader load_image, void *loader_ctx) {
    CbBuild b = {0};
    CbPaintOpts o;
    uint32_t i;
    if (!list) return -1;
    cb_display_list_clear(list);
    if (opts) o = *opts;
    else cb_paint_opts_default(&o);

    b.list = list;
    b.layout = layout;
    b.dom = dom;
    b.styles = styles;
    b.fonts = fonts;
    b.opts = o;
    b.loader = load_image;
    b.loader_ctx = loader_ctx;
    b.intern = dom ? cb_dom_intern((CbDom *)dom) : NULL;
    cb_p_props_init(b.intern, &b.props);
    b.default_color = cb_color_rgba8(0, 0, 0, 255);
    b.scale = (o.scale > 0.01f && o.scale < 100.0f) ? o.scale : 1.0f;
    if (o.clip.w > 0.0f && o.clip.h > 0.0f) {
        b.tx = -o.clip.x;
        b.ty = -o.clip.y;
    } else {
        b.tx = 0.0f;
        b.ty = 0.0f;
    }

    if (o.clip.w > 0.0f && o.clip.h > 0.0f) {
        list->width = ceilf(o.clip.w * b.scale);
        list->height = ceilf(o.clip.h * b.scale);
    } else if (o.viewport.w > 0.0f && o.viewport.h > 0.0f) {
        list->width = ceilf(o.viewport.w * b.scale);
        list->height = ceilf(o.viewport.h * b.scale);
    } else if (layout) {
        float w = layout->viewport.width > 0.0f ? layout->viewport.width : layout->page_width;
        float h = layout->viewport.height > 0.0f ? layout->viewport.height : layout->page_height;
        if (w <= 0.0f) w = 1.0f;
        if (h <= 0.0f) h = 1.0f;
        list->width = ceilf(w * b.scale);
        list->height = ceilf(h * b.scale);
    } else {
        list->width = 1.0f;
        list->height = 1.0f;
    }

    if (layout && layout->box_count > 0) {
        uint32_t root_idx = layout->root;
        const CbBox *root_box;
        float root_op;
        if (root_idx >= layout->box_count) root_idx = 0;
        root_box = cb_layout_box(layout, root_idx);
        root_op = root_box ? cb_b_opacity(&b, root_box) : 1.0f;
        if (root_op < 0.9999f) {
            cb_emit_layer_push(&b, root_idx, root_op, CB_BLEND_NORMAL);
            if (root_op > 0.0f) cb_b_paint_context_body(&b, root_idx);
            cb_emit_layer_pop(&b);
        } else {
            cb_b_paint_context_body(&b, root_idx);
        }
    }

    /* Resolve encoded image indexes into stable pointers in the store. */
    for (i = 0; i < list->op_count; i++) {
        CbPaintOp *op = &list->ops[i];
        if (op->kind == CB_PAINT_OP_IMAGE || op->kind == CB_PAINT_OP_TEXT) {
            if (op->image != NULL) {
                uintptr_t idx = (uintptr_t)op->image - 1u;
                op->image = (CbImage *)cb_image_store_get(&list->images, (uint32_t)idx);
            }
        }
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Rendering                                                           */
/* ------------------------------------------------------------------ */

typedef struct CbRender {
    CbCanvas *canvas;
    CbCanvas layers[CB_PAINT_MAX_LAYERS];
    float layer_opacity[CB_PAINT_MAX_LAYERS];
    uint32_t layer_blend[CB_PAINT_MAX_LAYERS];
    uint32_t layer_count;
    CbRect clip_stack[CB_PAINT_MAX_LAYERS * 2];
    uint32_t clip_count;
    CbRect clip;
} CbRender;

static CbCanvas *cb_r_target(CbRender *r) {
    if (r->layer_count > 0) return &r->layers[r->layer_count - 1];
    return r->canvas;
}

static int cb_r_clip_is_empty(const CbRect *r) {
    return r->w <= 0.0f || r->h <= 0.0f;
}

static CbRect cb_r_clip_rect(CbRender *r, const CbRect *rect) {
    return cb_rect_intersect(rect, &r->clip);
}

static CbColor cb_r_blend_rgb(CbColor s, CbColor d, uint32_t mode) {
    CbColor o = s;
    switch (mode) {
        case CB_BLEND_MULTIPLY:
            o.r = s.r * d.r;
            o.g = s.g * d.g;
            o.b = s.b * d.b;
            break;
        case CB_BLEND_SCREEN:
            o.r = 1.0f - (1.0f - s.r) * (1.0f - d.r);
            o.g = 1.0f - (1.0f - s.g) * (1.0f - d.g);
            o.b = 1.0f - (1.0f - s.b) * (1.0f - d.b);
            break;
        case CB_BLEND_DARKEN:
            o.r = s.r < d.r ? s.r : d.r;
            o.g = s.g < d.g ? s.g : d.g;
            o.b = s.b < d.b ? s.b : d.b;
            break;
        case CB_BLEND_LIGHTEN:
            o.r = s.r > d.r ? s.r : d.r;
            o.g = s.g > d.g ? s.g : d.g;
            o.b = s.b > d.b ? s.b : d.b;
            break;
        case CB_BLEND_OVERLAY:
            o.r = d.r < 0.5f ? 2.0f * s.r * d.r : 1.0f - 2.0f * (1.0f - s.r) * (1.0f - d.r);
            o.g = d.g < 0.5f ? 2.0f * s.g * d.g : 1.0f - 2.0f * (1.0f - s.g) * (1.0f - d.g);
            o.b = d.b < 0.5f ? 2.0f * s.b * d.b : 1.0f - 2.0f * (1.0f - s.b) * (1.0f - d.b);
            break;
        default:
            break;
    }
    return o;
}

static void cb_r_blend_pixel(CbCanvas *canvas, int x, int y, CbColor src, float opacity,
                             uint32_t mode) {
    CbColor dst;
    CbColor out;
    float sa, da, oa;
    if (!canvas) return;
    if (x < 0 || y < 0 || (uint32_t)x >= canvas->width || (uint32_t)y >= canvas->height) return;
    sa = cb_p_clamp01(src.a * opacity);
    if (sa <= 0.0f) return;
    dst = cb_canvas_get(canvas, x, y);
    da = cb_p_clamp01(dst.a);
    if (mode != CB_BLEND_NORMAL && da > 0.0f) {
        src = cb_r_blend_rgb(src, dst, mode);
    }
    oa = sa + da * (1.0f - sa);
    if (oa <= 0.00001f) {
        out = cb_color_transparent();
    } else {
        out.r = (src.r * sa + dst.r * da * (1.0f - sa)) / oa;
        out.g = (src.g * sa + dst.g * da * (1.0f - sa)) / oa;
        out.b = (src.b * sa + dst.b * da * (1.0f - sa)) / oa;
        out.a = oa;
    }
    cb_canvas_set(canvas, x, y, out);
}

static void cb_r_fill_rect(CbRender *r, CbRect rect, CbColor color, uint32_t blend, float opacity) {
    CbRect clipped = cb_r_clip_rect(r, &rect);
    CbColor c = color;
    if (cb_r_clip_is_empty(&clipped)) return;
    c.a = cb_p_clamp01(c.a * opacity);
    if (c.a <= 0.0f) return;
    cb_canvas_fill_rect(cb_r_target(r), &clipped, c, (CbBlendMode)blend);
}

static void cb_r_build_round_path(CbPath *path, const CbRect *rect, const float radius[4]) {
    float x0 = rect->x;
    float y0 = rect->y;
    float x1 = rect->x + rect->w;
    float y1 = rect->y + rect->h;
    float tl = radius[0], tr = radius[1], br = radius[2], bl = radius[3];
    const float k = 0.5522847498f;
    cb_path_move_to(path, x0 + tl, y0);
    cb_path_line_to(path, x1 - tr, y0);
    if (tr > 0.0f) {
        cb_path_cubic_to(path, x1 - tr + tr * k, y0, x1, y0 + tr - tr * k, x1, y0 + tr);
    }
    cb_path_line_to(path, x1, y1 - br);
    if (br > 0.0f) {
        cb_path_cubic_to(path, x1, y1 - br + br * k, x1 - br + br * k, y1, x1 - br, y1);
    }
    cb_path_line_to(path, x0 + bl, y1);
    if (bl > 0.0f) {
        cb_path_cubic_to(path, x0 + bl - bl * k, y1, x0, y1 - bl + bl * k, x0, y1 - bl);
    }
    cb_path_line_to(path, x0, y0 + tl);
    if (tl > 0.0f) {
        cb_path_cubic_to(path, x0, y0 + tl - tl * k, x0 + tl - tl * k, y0, x0 + tl, y0);
    }
    cb_path_close(path);
}

static void cb_r_fill_round_rect(CbRender *r, CbRect rect, const float radius[4], CbColor color,
                                 uint32_t blend, float opacity) {
    CbPath path;
    CbColor c = color;
    int all_zero = 1;
    int i;
    {
        CbRect probe = cb_r_clip_rect(r, &rect);
        if (cb_r_clip_is_empty(&probe)) return;
    }
    c.a = cb_p_clamp01(c.a * opacity);
    if (c.a <= 0.0f) return;
    for (i = 0; i < 4; i++) {
        if (radius[i] > 0.01f) all_zero = 0;
    }
    if (all_zero) {
        cb_r_fill_rect(r, rect, color, blend, opacity);
        return;
    }
    cb_path_init(&path);
    cb_r_build_round_path(&path, &rect, radius);
    cb_canvas_fill_path(cb_r_target(r), &path, c, &r->clip, (CbBlendMode)blend);
    cb_path_drop(&path);
}

static void cb_r_draw_border(CbRender *r, const CbPaintOp *op) {
    CbRect rect = op->rect;
    float t = op->border_width[0];
    float rr = op->border_width[1];
    float b = op->border_width[2];
    float l = op->border_width[3];
    if (t > 0.0f)
        cb_r_fill_rect(r, cb_rect_make(rect.x, rect.y, rect.w, t), op->color, op->blend, 1.0f);
    if (b > 0.0f)
        cb_r_fill_rect(r, cb_rect_make(rect.x, rect.y + rect.h - b, rect.w, b), op->color,
                       op->blend, 1.0f);
    if (l > 0.0f) {
        float h = rect.h - t - b;
        if (h < 0.0f) h = 0.0f;
        cb_r_fill_rect(r, cb_rect_make(rect.x, rect.y + t, l, h), op->color, op->blend, 1.0f);
    }
    if (rr > 0.0f) {
        float h = rect.h - t - b;
        if (h < 0.0f) h = 0.0f;
        cb_r_fill_rect(r, cb_rect_make(rect.x + rect.w - rr, rect.y + t, rr, h), op->color,
                       op->blend, 1.0f);
    }
}

/* Draws `img` stretched over `dest` with nearest-neighbour sampling, clipped. */
static void cb_r_draw_image(CbRender *r, CbRect dest, const CbImage *img, float opacity,
                            uint32_t blend) {
    CbCanvas *target;
    int x0, y0, x1, y1;
    int x, y;
    if (!img || !img->pixels || img->width == 0 || img->height == 0) return;
    if (dest.w <= 0.0f || dest.h <= 0.0f) return;
    {
        CbRect clip = cb_r_clip_rect(r, &dest);
        if (cb_r_clip_is_empty(&clip)) return;
        x0 = (int)floorf(clip.x);
        y0 = (int)floorf(clip.y);
        x1 = (int)ceilf(clip.x + clip.w);
        y1 = (int)ceilf(clip.y + clip.h);
    }
    target = cb_r_target(r);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > (int)target->width) x1 = (int)target->width;
    if (y1 > (int)target->height) y1 = (int)target->height;
    for (y = y0; y < y1; y++) {
        float v = ((float)y + 0.5f - dest.y) / dest.h;
        uint32_t sy;
        if (v < 0.0f) v = 0.0f;
        if (v >= 1.0f) v = 0.999999f;
        sy = (uint32_t)(v * (float)img->height);
        for (x = x0; x < x1; x++) {
            float u = ((float)x + 0.5f - dest.x) / dest.w;
            uint32_t sx;
            const uint8_t *px;
            CbColor src;
            if (u < 0.0f) u = 0.0f;
            if (u >= 1.0f) u = 0.999999f;
            sx = (uint32_t)(u * (float)img->width);
            px = img->pixels + ((size_t)sy * (size_t)img->width + (size_t)sx) * 4u;
            src.r = (float)px[0] / 255.0f;
            src.g = (float)px[1] / 255.0f;
            src.b = (float)px[2] / 255.0f;
            src.a = (float)px[3] / 255.0f;
            cb_r_blend_pixel(target, x, y, src, opacity, blend);
        }
    }
}

static void cb_r_draw_shadow(CbRender *r, const CbPaintOp *op) {
    float blur = op->blur > 0.0f ? op->blur : 0.0f;
    CbCanvas tmp;
    int pad;
    float w, h;
    CbImage mask;
    CbColor c = op->color;
    if (op->rect.w <= 0.0f || op->rect.h <= 0.0f || c.a <= 0.0f) return;
    if (blur <= 0.01f) {
        cb_r_fill_rect(r, op->rect, c, op->blend, 1.0f);
        return;
    }
    pad = (int)ceilf(blur * 2.0f) + 1;
    w = ceilf(op->rect.w) + (float)pad * 2.0f;
    h = ceilf(op->rect.h) + (float)pad * 2.0f;
    if (w > 4096.0f) w = 4096.0f;
    if (h > 4096.0f) h = 4096.0f;
    if (w < 1.0f) w = 1.0f;
    if (h < 1.0f) h = 1.0f;
    if (cb_canvas_init(&tmp, (uint32_t)w, (uint32_t)h) != 0) return;
    {
        CbRect inner = cb_rect_make((float)pad, (float)pad, op->rect.w, op->rect.h);
        cb_canvas_fill_rect(&tmp, &inner, c, CB_BLEND_NORMAL);
    }
    cb_canvas_blur(&tmp, NULL, blur);
    mask.pixels = tmp.pixels;
    mask.width = tmp.width;
    mask.height = tmp.height;
    mask.owns = 0;
    {
        CbRect dest = cb_rect_make(op->rect.x - (float)pad, op->rect.y - (float)pad, w, h);
        cb_r_draw_image(r, dest, &mask, 1.0f, op->blend);
    }
    tmp.pixels = NULL;
    tmp.owns = 0;
    cb_canvas_drop(&tmp);
}

static void cb_r_composite_layer(CbRender *r, CbCanvas *layer, float opacity, uint32_t blend) {
    CbCanvas *parent = r->layer_count > 0 ? &r->layers[r->layer_count - 1] : r->canvas;
    CbImage img;
    CbRect dest;
    img.pixels = layer->pixels;
    img.width = layer->width;
    img.height = layer->height;
    img.owns = 0;
    dest = cb_rect_make(0.0f, 0.0f, (float)layer->width, (float)layer->height);
    cb_r_draw_image(r, dest, &img, opacity, blend);
    (void)parent;
}

int cb_paint_render(CbCanvas *canvas, const CbDisplayList *list, const CbPaintOpts *opts) {
    CbRender r;
    CbPaintOpts o;
    uint32_t i;
    if (!canvas || !list) return -1;
    if (opts) o = *opts;
    else cb_paint_opts_default(&o);

    memset(&r, 0, sizeof(r));
    r.canvas = canvas;
    r.clip = cb_rect_make(0.0f, 0.0f, (float)canvas->width, (float)canvas->height);

    if (o.transparent) {
        cb_canvas_clear(canvas, cb_color_transparent());
    } else {
        cb_canvas_clear(canvas, o.background);
    }

    for (i = 0; i < list->op_count; i++) {
        const CbPaintOp *op = &list->ops[i];
        switch (op->kind) {
            case CB_PAINT_OP_RECT:
                cb_r_fill_rect(&r, op->rect, op->color, op->blend, op->opacity);
                break;
            case CB_PAINT_OP_ROUND_RECT:
                cb_r_fill_round_rect(&r, op->rect, op->radius, op->color, op->blend,
                                     op->opacity);
                break;
            case CB_PAINT_OP_BORDER:
                cb_r_draw_border(&r, op);
                break;
            case CB_PAINT_OP_TEXT:
            case CB_PAINT_OP_IMAGE:
                if (op->image) {
                    cb_r_draw_image(&r, op->rect, op->image, op->opacity, op->blend);
                }
                break;
            case CB_PAINT_OP_SHADOW:
                cb_r_draw_shadow(&r, op);
                break;
            case CB_PAINT_OP_CLIP_PUSH:
                if (r.clip_count < CB_PAINT_MAX_LAYERS * 2) {
                    r.clip_stack[r.clip_count++] = r.clip;
                    r.clip = cb_rect_intersect(&r.clip, &op->rect);
                } else {
                    r.clip = cb_rect_intersect(&r.clip, &op->rect);
                }
                break;
            case CB_PAINT_OP_CLIP_POP:
                if (r.clip_count > 0) r.clip = r.clip_stack[--r.clip_count];
                break;
            case CB_PAINT_OP_LAYER_PUSH:
                if (r.layer_count < CB_PAINT_MAX_LAYERS) {
                    if (cb_canvas_init(&r.layers[r.layer_count], canvas->width, canvas->height) ==
                        0) {
                        r.layer_opacity[r.layer_count] = op->opacity;
                        r.layer_blend[r.layer_count] = op->blend;
                        r.layer_count++;
                    }
                }
                break;
            case CB_PAINT_OP_LAYER_POP:
                if (r.layer_count > 0) {
                    CbCanvas layer;
                    float lop;
                    uint32_t lblend;
                    r.layer_count--;
                    layer = r.layers[r.layer_count];
                    lop = r.layer_opacity[r.layer_count];
                    lblend = r.layer_blend[r.layer_count];
                    cb_r_composite_layer(&r, &layer, lop, lblend);
                    cb_canvas_drop(&layer);
                }
                break;
            default:
                break;
        }
    }
    while (r.layer_count > 0) {
        CbCanvas layer;
        r.layer_count--;
        layer = r.layers[r.layer_count];
        cb_r_composite_layer(&r, &layer, r.layer_opacity[r.layer_count],
                             r.layer_blend[r.layer_count]);
        cb_canvas_drop(&layer);
    }
    return 0;
}

int cb_paint_render_page(CbCanvas *canvas, const CbLayout *layout, const CbDom *dom,
                         const CbStyleTable *styles, CbFontDb *fonts, const CbPaintOpts *opts,
                         int full_page, uint32_t *out_height) {
    CbPaintOpts o;
    CbPaintOpts bo;
    CbDisplayList list;
    float scale;
    float w_css, h_css, page_h;
    uint32_t w, h;
    int rc;

    if (!canvas || !layout) return -1;
    if (opts) o = *opts;
    else cb_paint_opts_default(&o);
    scale = (o.scale > 0.01f && o.scale < 100.0f) ? o.scale : 1.0f;

    if (o.clip.w > 0.0f && o.clip.h > 0.0f) {
        w_css = o.clip.w;
        h_css = o.clip.h;
    } else {
        w_css = o.viewport.w > 0.0f
                    ? o.viewport.w
                    : (layout->viewport.width > 0.0f ? layout->viewport.width
                                                     : layout->page_width);
        h_css = o.viewport.h > 0.0f
                    ? o.viewport.h
                    : (layout->viewport.height > 0.0f ? layout->viewport.height
                                                      : layout->page_height);
        if (full_page) {
            page_h = cb_layout_full_height(layout);
            if (page_h > h_css) h_css = page_h;
        }
    }
    if (w_css <= 0.0f) w_css = 1.0f;
    if (h_css <= 0.0f) h_css = 1.0f;
    w = (uint32_t)ceilf(w_css * scale);
    h = (uint32_t)ceilf(h_css * scale);
    if (w == 0) w = 1;
    if (h == 0) h = 1;
    if (cb_canvas_init(canvas, w, h) != 0) return -1;

    bo = o;
    bo.scale = scale;
    if (o.clip.w > 0.0f && o.clip.h > 0.0f) {
        bo.clip = o.clip;
        bo.viewport = cb_rect_make(0.0f, 0.0f, w_css, h_css);
    } else {
        bo.clip = cb_rect_empty();
        bo.viewport = cb_rect_make(0.0f, 0.0f, w_css, h_css);
    }

    cb_display_list_init(&list);
    {
        CbPaintImageLoader no_loader = (CbPaintImageLoader)0;
        void *no_ctx = (void *)&list;
        rc = cb_paint_build(&list, layout, dom, styles, fonts, &bo, no_loader, no_ctx);
    }
    if (rc == 0) rc = cb_paint_render(canvas, &list, &bo);
    cb_display_list_drop(&list);
    if (out_height) *out_height = h;
    if (rc != 0) {
        cb_canvas_drop(canvas);
        return rc;
    }
    return 0;
}
