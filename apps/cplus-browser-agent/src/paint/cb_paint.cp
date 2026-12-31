/* cb_paint.cp — Wave 1 stream W1-7 (paint): display-list builder and
 * software renderer for cplus-browser-agent.
 *
 * Implements the frozen cb_paint.hp contract:
 *   cb_paint_build()       layout + computed styles -> CbDisplayList
 *   cb_paint_render()      CbDisplayList -> CbCanvas
 *   cb_paint_render_page() both, sized to the viewport or full page
 *
 * The state machines live on the CbBuild / CbRender classes (and CbProps /
 * CbStackList) in cb_paint_internal.hp; the public cb_paint_* functions are
 * thin wrappers. The CSS value parsing and shadow/round-rect geometry stay
 * here as free helpers.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdint.h>
#include <stddef.h>

#include "cb_paint_internal.hp"

/* ------------------------------------------------------------------ */
/* Small parsing helpers                                               */
/* ------------------------------------------------------------------ */

int cb_p_ascii_lower(int c) {
    if (c >= 'A' && c <= 'Z') return c + ('a' - 'A');
    return c;
}

int cb_p_strncaseeq(const char *a, const char *b, size_t n) {
    size_t i;
    for (i = 0; i < n; i++) {
        int ca = cb_p_ascii_lower((unsigned char)a[i]);
        int cb = cb_p_ascii_lower((unsigned char)b[i]);
        if (ca != cb) return 0;
        if (ca == 0) return 1;
    }
    return 1;
}

int cb_p_strcaseeq(const char *a, const char *b) {
    size_t la, lb;
    if (!a || !b) return 0;
    la = strlen(a);
    lb = strlen(b);
    if (la != lb) return 0;
    return cb_p_strncaseeq(a, b, la);
}

void cb_p_skip_ws(const char **s) {
    while (**s == ' ' || **s == '\t' || **s == '\n' || **s == '\r' || **s == '\f') (*s)++;
}

int cb_p_hexval(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

float cb_p_clamp01(float v) {
    if (v < 0.0f) return 0.0f;
    if (v > 1.0f) return 1.0f;
    return v;
}

int cb_p_parse_named_color(const char *name, size_t len, CbColor *out) {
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

double cb_p_parse_number(const char *s, const char **out_end) {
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
int cb_p_parse_color_token(const char **sp, CbColor *out) {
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
            *out = cb_color_rgba8((uint8_t)(v0 * 17), (uint8_t)(v1 * 17), (uint8_t)(v2 * 17), (uint8_t)(v3 * 17));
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
            *out = cb_color_rgba8((uint8_t)(v0 * 16 + v1), (uint8_t)(v2 * 16 + v3), (uint8_t)(v4 * 16 + v5), (uint8_t)v6);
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

float cb_p_parse_length(const char *s, float pct, float fallback) {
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
int cb_p_extract_url(const char *s, char *out, size_t out_cap) {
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
int cb_p_parse_first_color(const char *raw, CbColor *out) {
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
    opts->viewport = cb_rect_make(0.0f, 0.0f, 0.0f, 0.0f);
    opts->clip = cb_rect_make(0.0f, 0.0f, 0.0f, 0.0f);
    opts->text_aa = 0;
}

/* ------------------------------------------------------------------ */
/* Image store and display list wrappers                               */
/* ------------------------------------------------------------------ */

int cb_image_store_add(CbImageStore *store, CbImage image) {
    return store ? store->add(&image) : -1;
}

void cb_image_store_drop(CbImageStore *store) {
    if (store) store->drop();
}

const CbImage *cb_image_store_get(const CbImageStore *store, uint32_t index) {
    CbImageStore *m = (CbImageStore *)store;
    return m ? m->get(index) : NULL;
}

void cb_display_list_init(CbDisplayList *list) {
    if (list) list->init();
}

void cb_display_list_clear(CbDisplayList *list) {
    if (list) list->clear();
}

void cb_display_list_drop(CbDisplayList *list) {
    if (list) list->drop();
}

void cb_op_default(CbPaintOp *op) {
    memset(op, 0, sizeof(*op));
    op->box = CB_INDEX_NONE;
    op->node = CB_NODE_NONE;
    op->opacity = 1.0f;
    op->blend = CB_BLEND_NORMAL;
}

/* ------------------------------------------------------------------ */
/* Shadow segment parsing                                              */
/* ------------------------------------------------------------------ */

int cb_b_parse_shadow_segment(const char *seg, size_t len, float *dx, float *dy,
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

/* ------------------------------------------------------------------ */
/* Stacking-order comparator                                           */
/* ------------------------------------------------------------------ */

int cb_stack_item_cmp(const void *pa, const void *pb) {
    const CbStackItem *a = (const CbStackItem *)pa;
    const CbStackItem *b = (const CbStackItem *)pb;
    if (a->z != b->z) return a->z < b->z ? -1 : 1;
    if (a->order != b->order) return a->order < b->order ? -1 : 1;
    return 0;
}

/* ------------------------------------------------------------------ */
/* Renderer helpers                                                    */
/* ------------------------------------------------------------------ */

int cb_r_clip_is_empty(const CbRect *r) {
    return r->w <= 0.0f || r->h <= 0.0f;
}

CbRect cb_r_clip_rect(CbRender *r, const CbRect *rect) {
    return cb_rect_intersect(rect, &r->clip);
}

CbColor cb_r_blend_rgb(CbColor s, CbColor d, uint32_t mode) {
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

void cb_r_build_round_path(CbPath *path, const CbRect *rect, const float radius[4]) {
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

/* ------------------------------------------------------------------ */
/* Entry points                                                        */
/* ------------------------------------------------------------------ */

int cb_paint_build(CbDisplayList *list, const CbLayout *layout, const CbDom *dom,
                   const CbStyleTable *styles, CbFontDb *fonts, const CbPaintOpts *opts,
                   CbPaintImageLoader load_image, void *loader_ctx) {
    CbBuild b;
    memset(&b, 0, sizeof(CbBuild));
    return b.build(list, layout, dom, styles, fonts, opts, load_image, loader_ctx);
}

int cb_paint_render(CbCanvas *canvas, const CbDisplayList *list, const CbPaintOpts *opts) {
    CbRender r;
    memset(&r, 0, sizeof(CbRender));
    return r.render(canvas, list, opts);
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
        bo.clip = cb_rect_make(0.0f, 0.0f, 0.0f, 0.0f);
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
