/* paint_harness.cp — TEST ONLY driver for the paint module.
 *
 * Compiled by tests/cplus-browser/test_paint.py together with the paint
 * sources; it supplies a small contract-conforming canvas + stub fonts,
 * images and SVG so the paint module can be exercised on its own before the
 * other Wave 1 streams land.  Never part of the product build. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "../../include/fc_paint.hp"
#include "../../include/fc_image.hp"
#include "../../include/fc_svg.hp"
#include "../fc_paint_internal.hp"
#include "../../fonts/fc_fonts_fallback.hp"

/* ================================================================== */
/* test canvas                                                        */
/* ================================================================== */

static float h_clamp01(float v) {
    if (v < 0.0f)
        return 0.0f;
    if (v > 1.0f)
        return 1.0f;
    return v;
}

static void h_blend(unsigned char *dst, fc_color c) {
    float sa = h_clamp01(c.a);
    float da;
    float out_a;
    float sr, sg, sb;
    if (sa <= 0.0f)
        return;
    sr = h_clamp01(c.r) * 255.0f;
    sg = h_clamp01(c.g) * 255.0f;
    sb = h_clamp01(c.b) * 255.0f;
    da = (float)dst[3] / 255.0f;
    out_a = sa + da * (1.0f - sa);
    if (out_a <= 0.0f)
        return;
    dst[0] = (unsigned char)((sr * sa + (float)dst[0] * da * (1.0f - sa)) / out_a + 0.5f);
    dst[1] = (unsigned char)((sg * sa + (float)dst[1] * da * (1.0f - sa)) / out_a + 0.5f);
    dst[2] = (unsigned char)((sb * sa + (float)dst[2] * da * (1.0f - sa)) / out_a + 0.5f);
    dst[3] = (unsigned char)(out_a * 255.0f + 0.5f);
}

int fc_canvas_init(fc_canvas *c, uint32_t width, uint32_t height, fc_color background) {
    size_t n;
    uint32_t i;
    if (c == (fc_canvas *)0 || width == 0u || height == 0u)
        return -1;
    c->width = width;
    c->height = height;
    c->stride = width * 4u;
    n = (size_t)c->stride * height;
    c->pixels = (unsigned char *)malloc(n);
    if (c->pixels == (unsigned char *)0)
        return -1;
    for (i = 0u; i < width * height; i++) {
        unsigned char *p = c->pixels + (size_t)i * 4u;
        p[0] = (unsigned char)(h_clamp01(background.r) * 255.0f + 0.5f);
        p[1] = (unsigned char)(h_clamp01(background.g) * 255.0f + 0.5f);
        p[2] = (unsigned char)(h_clamp01(background.b) * 255.0f + 0.5f);
        p[3] = (unsigned char)(h_clamp01(background.a) * 255.0f + 0.5f);
    }
    return 0;
}

void fc_canvas_drop(fc_canvas *c) {
    if (c == (fc_canvas *)0)
        return;
    if (c->pixels != (unsigned char *)0)
        free(c->pixels);
    c->pixels = (unsigned char *)0;
    c->width = 0u;
    c->height = 0u;
    c->stride = 0u;
}

void fc_canvas_clear(fc_canvas *c, fc_color color) {
    uint32_t i;
    if (c == (fc_canvas *)0 || c->pixels == (unsigned char *)0)
        return;
    for (i = 0u; i < c->width * c->height; i++)
        h_blend(c->pixels + (size_t)i * 4u, color);
}

void fc_canvas_fill_rect(fc_canvas *c, const fc_rect *r, fc_color color) {
    int32_t x0, y0, x1, y1;
    int32_t px, py;
    if (c == (fc_canvas *)0 || r == (const fc_rect *)0 || c->pixels == (unsigned char *)0)
        return;
    if (r->w <= 0.0f || r->h <= 0.0f || color.a <= 0.0f)
        return;
    x0 = (int32_t)floorf(r->x);
    y0 = (int32_t)floorf(r->y);
    x1 = (int32_t)ceilf(r->x + r->w);
    y1 = (int32_t)ceilf(r->y + r->h);
    if (x0 < 0)
        x0 = 0;
    if (y0 < 0)
        y0 = 0;
    if (x1 > (int32_t)c->width)
        x1 = (int32_t)c->width;
    if (y1 > (int32_t)c->height)
        y1 = (int32_t)c->height;
    for (py = y0; py < y1; py++) {
        for (px = x0; px < x1; px++)
            h_blend(c->pixels + (size_t)py * c->stride + (size_t)px * 4u, color);
    }
}

void fc_canvas_fill_round_rect(fc_canvas *c, const fc_rect *r, float radius, fc_color color) {
    int32_t x0, y0, x1, y1;
    int32_t px, py;
    float rr;
    if (c == (fc_canvas *)0 || r == (const fc_rect *)0 || c->pixels == (unsigned char *)0)
        return;
    if (r->w <= 0.0f || r->h <= 0.0f || color.a <= 0.0f)
        return;
    rr = radius;
    if (rr > r->w * 0.5f)
        rr = r->w * 0.5f;
    if (rr > r->h * 0.5f)
        rr = r->h * 0.5f;
    if (rr <= 0.0f) {
        fc_canvas_fill_rect(c, r, color);
        return;
    }
    x0 = (int32_t)floorf(r->x);
    y0 = (int32_t)floorf(r->y);
    x1 = (int32_t)ceilf(r->x + r->w);
    y1 = (int32_t)ceilf(r->y + r->h);
    if (x0 < 0)
        x0 = 0;
    if (y0 < 0)
        y0 = 0;
    if (x1 > (int32_t)c->width)
        x1 = (int32_t)c->width;
    if (y1 > (int32_t)c->height)
        y1 = (int32_t)c->height;
    for (py = y0; py < y1; py++) {
        for (px = x0; px < x1; px++) {
            float cx = (float)px + 0.5f;
            float cy = (float)py + 0.5f;
            int skip = 0;
            if (cx < r->x + rr && cy < r->y + rr) {
                float dx = (r->x + rr) - cx;
                float dy = (r->y + rr) - cy;
                if (dx * dx + dy * dy > rr * rr)
                    skip = 1;
            } else if (cx > r->x + r->w - rr && cy < r->y + rr) {
                float dx = cx - (r->x + r->w - rr);
                float dy = (r->y + rr) - cy;
                if (dx * dx + dy * dy > rr * rr)
                    skip = 1;
            } else if (cx < r->x + rr && cy > r->y + r->h - rr) {
                float dx = (r->x + rr) - cx;
                float dy = cy - (r->y + r->h - rr);
                if (dx * dx + dy * dy > rr * rr)
                    skip = 1;
            } else if (cx > r->x + r->w - rr && cy > r->y + r->h - rr) {
                float dx = cx - (r->x + r->w - rr);
                float dy = cy - (r->y + r->h - rr);
                if (dx * dx + dy * dy > rr * rr)
                    skip = 1;
            }
            if (!skip)
                h_blend(c->pixels + (size_t)py * c->stride + (size_t)px * 4u, color);
        }
    }
}

void fc_canvas_stroke_rect(fc_canvas *c, const fc_rect *r, float thickness, fc_color color) {
    fc_rect s;
    if (c == (fc_canvas *)0 || r == (const fc_rect *)0 || thickness <= 0.0f)
        return;
    s = fc_rect_make(r->x, r->y, r->w, thickness);
    fc_canvas_fill_rect(c, &s, color);
    s = fc_rect_make(r->x, r->y + r->h - thickness, r->w, thickness);
    fc_canvas_fill_rect(c, &s, color);
    s = fc_rect_make(r->x, r->y, thickness, r->h);
    fc_canvas_fill_rect(c, &s, color);
    s = fc_rect_make(r->x + r->w - thickness, r->y, thickness, r->h);
    fc_canvas_fill_rect(c, &s, color);
}

static fc_color h_sample_stops(const fc_gradient_stop *stops, uint32_t count, float t) {
    fc_color c0;
    fc_color c1;
    fc_color out;
    uint32_t i;
    float local;
    if (count == 0u) {
        out.r = 0.0f;
        out.g = 0.0f;
        out.b = 0.0f;
        out.a = 0.0f;
        return out;
    }
    if (t <= stops[0].t)
        return stops[0].color;
    if (t >= stops[count - 1u].t)
        return stops[count - 1u].color;
    for (i = 0u; i + 1u < count; i++) {
        if (t >= stops[i].t && t <= stops[i + 1u].t) {
            float span = stops[i + 1u].t - stops[i].t;
            local = span > 0.0f ? (t - stops[i].t) / span : 0.0f;
            c0 = stops[i].color;
            c1 = stops[i + 1u].color;
            out.r = c0.r + (c1.r - c0.r) * local;
            out.g = c0.g + (c1.g - c0.g) * local;
            out.b = c0.b + (c1.b - c0.b) * local;
            out.a = c0.a + (c1.a - c0.a) * local;
            return out;
        }
    }
    return stops[count - 1u].color;
}

void fc_canvas_fill_linear_gradient(fc_canvas *c, const fc_rect *r,
                                    const fc_gradient_stop *stops, uint32_t stop_count,
                                    float angle_deg) {
    int32_t x0, y0, x1, y1;
    int32_t px, py;
    float rad;
    float dx, dy, len;
    if (c == (fc_canvas *)0 || r == (const fc_rect *)0 || stops == (const fc_gradient_stop *)0)
        return;
    if (r->w <= 0.0f || r->h <= 0.0f || stop_count == 0u)
        return;
    rad = (angle_deg - 90.0f) * 3.14159265358979323846f / 180.0f;
    dx = cosf(rad);
    dy = sinf(rad);
    len = r->w * fabsf(dx) + r->h * fabsf(dy);
    if (len < 1.0f)
        len = 1.0f;
    x0 = (int32_t)floorf(r->x);
    y0 = (int32_t)floorf(r->y);
    x1 = (int32_t)ceilf(r->x + r->w);
    y1 = (int32_t)ceilf(r->y + r->h);
    if (x0 < 0)
        x0 = 0;
    if (y0 < 0)
        y0 = 0;
    if (x1 > (int32_t)c->width)
        x1 = (int32_t)c->width;
    if (y1 > (int32_t)c->height)
        y1 = (int32_t)c->height;
    for (py = y0; py < y1; py++) {
        for (px = x0; px < x1; px++) {
            float rel_x = (float)px + 0.5f - r->x;
            float rel_y = (float)py + 0.5f - r->y;
            float proj = (rel_x * dx + rel_y * dy) / len;
            fc_color col;
            if (proj < 0.0f)
                proj = 0.0f;
            if (proj > 1.0f)
                proj = 1.0f;
            col = h_sample_stops(stops, stop_count, proj);
            h_blend(c->pixels + (size_t)py * c->stride + (size_t)px * 4u, col);
        }
    }
}

void fc_canvas_fill_radial_gradient(fc_canvas *c, const fc_rect *r,
                                    const fc_gradient_stop *stops, uint32_t stop_count) {
    int32_t x0, y0, x1, y1;
    int32_t px, py;
    float cx, cy, maxr;
    if (c == (fc_canvas *)0 || r == (const fc_rect *)0 || stops == (const fc_gradient_stop *)0)
        return;
    if (r->w <= 0.0f || r->h <= 0.0f || stop_count == 0u)
        return;
    cx = r->x + r->w * 0.5f;
    cy = r->y + r->h * 0.5f;
    maxr = (r->w > r->h ? r->w : r->h) * 0.5f;
    if (maxr < 1.0f)
        maxr = 1.0f;
    x0 = (int32_t)floorf(r->x);
    y0 = (int32_t)floorf(r->y);
    x1 = (int32_t)ceilf(r->x + r->w);
    y1 = (int32_t)ceilf(r->y + r->h);
    if (x0 < 0)
        x0 = 0;
    if (y0 < 0)
        y0 = 0;
    if (x1 > (int32_t)c->width)
        x1 = (int32_t)c->width;
    if (y1 > (int32_t)c->height)
        y1 = (int32_t)c->height;
    for (py = y0; py < y1; py++) {
        for (px = x0; px < x1; px++) {
            float dx = (float)px + 0.5f - cx;
            float dy = (float)py + 0.5f - cy;
            float t = sqrtf(dx * dx + dy * dy) / maxr;
            fc_color col;
            if (t > 1.0f)
                t = 1.0f;
            col = h_sample_stops(stops, stop_count, t);
            h_blend(c->pixels + (size_t)py * c->stride + (size_t)px * 4u, col);
        }
    }
}

void fc_canvas_fill_shadow(fc_canvas *c, const fc_rect *r, float dx, float dy,
                           float blur, fc_color color) {
    int passes;
    int i;
    fc_rect s;
    if (c == (fc_canvas *)0 || r == (const fc_rect *)0 || color.a <= 0.0f)
        return;
    if (blur <= 0.0f || blur < 1.0f) {
        s = fc_rect_make(r->x + dx, r->y + dy, r->w, r->h);
        fc_canvas_fill_rect(c, &s, color);
        return;
    }
    passes = (int)(blur * 0.5f);
    if (passes < 2)
        passes = 2;
    if (passes > 10)
        passes = 10;
    for (i = 0; i < passes; i++) {
        float t = (float)i / (float)passes;
        float off = blur * t;
        fc_color col = color;
        col.a = color.a * (1.0f - t) * 0.5f;
        if (col.a <= 0.0f)
            continue;
        s = fc_rect_make(r->x + dx - off, r->y + dy - off, r->w + off * 2.0f, r->h + off * 2.0f);
        fc_canvas_fill_rect(c, &s, col);
    }
}

void fc_canvas_blend_rect(fc_canvas *c, const fc_rect *r, fc_color color, float alpha) {
    color.a = color.a * alpha;
    fc_canvas_fill_rect(c, r, color);
}

void fc_canvas_blit(fc_canvas *dst, const fc_canvas *src, int32_t dx, int32_t dy, float alpha) {
    uint32_t x, y;
    if (dst == (fc_canvas *)0 || src == (const fc_canvas *)0)
        return;
    if (dst->pixels == (unsigned char *)0 || src->pixels == (unsigned char *)0)
        return;
    if (alpha <= 0.0f)
        return;
    for (y = 0u; y < src->height; y++) {
        int32_t dyy = dy + (int32_t)y;
        if (dyy < 0 || dyy >= (int32_t)dst->height)
            continue;
        for (x = 0u; x < src->width; x++) {
            int32_t dxx = dx + (int32_t)x;
            const unsigned char *sp;
            fc_color col;
            if (dxx < 0 || dxx >= (int32_t)dst->width)
                continue;
            sp = src->pixels + (size_t)y * src->stride + (size_t)x * 4u;
            if (sp[3] == 0u)
                continue;
            col.r = (float)sp[0] / 255.0f;
            col.g = (float)sp[1] / 255.0f;
            col.b = (float)sp[2] / 255.0f;
            col.a = ((float)sp[3] / 255.0f) * alpha;
            h_blend(dst->pixels + (size_t)dyy * dst->stride + (size_t)dxx * 4u, col);
        }
    }
}

void fc_canvas_draw_alpha(fc_canvas *c, int32_t x, int32_t y, uint32_t w, uint32_t h,
                          const unsigned char *alpha, fc_color color) {
    uint32_t gx, gy;
    if (c == (fc_canvas *)0 || alpha == (const unsigned char *)0 || c->pixels == (unsigned char *)0)
        return;
    for (gy = 0u; gy < h; gy++) {
        int32_t py = y + (int32_t)gy;
        if (py < 0 || py >= (int32_t)c->height)
            continue;
        for (gx = 0u; gx < w; gx++) {
            int32_t px = x + (int32_t)gx;
            unsigned a = alpha[(size_t)gy * w + gx];
            fc_color col = color;
            if (a == 0u)
                continue;
            if (px < 0 || px >= (int32_t)c->width)
                continue;
            col.a = color.a * ((float)a / 255.0f);
            h_blend(c->pixels + (size_t)py * c->stride + (size_t)px * 4u, col);
        }
    }
}

void fc_canvas_clip_rect(fc_canvas *c, const fc_rect *r) {
    uint32_t x, y;
    if (c == (fc_canvas *)0 || r == (const fc_rect *)0 || c->pixels == (unsigned char *)0)
        return;
    for (y = 0u; y < c->height; y++) {
        for (x = 0u; x < c->width; x++) {
            float px = (float)x + 0.5f;
            float py = (float)y + 0.5f;
            if (px < r->x || py < r->y || px >= r->x + r->w || py >= r->y + r->h) {
                unsigned char *p = c->pixels + (size_t)y * c->stride + (size_t)x * 4u;
                p[0] = 0u;
                p[1] = 0u;
                p[2] = 0u;
                p[3] = 0u;
            }
        }
    }
}

/* ================================================================== */
/* stub fonts                                                         */
/* ================================================================== */

int fc_fonts_init(fc_font_db *db) {
    if (db == (fc_font_db *)0)
        return -1;
    memset(db, 0, sizeof(*db));
    db->face_count = 1u;
    return 0;
}

void fc_fonts_drop(fc_font_db *db) {
    if (db != (fc_font_db *)0)
        memset(db, 0, sizeof(*db));
}

fc_font_id fc_fonts_resolve(fc_font_db *db, const char *family, uint32_t weight, int italic) {
    (void)db;
    (void)family;
    (void)weight;
    (void)italic;
    return 1u;
}

int fc_fonts_metrics(const fc_font_db *db, fc_font_id font, fc_font_metrics *out) {
    (void)db;
    (void)font;
    if (out == (fc_font_metrics *)0)
        return -1;
    out->ascent = 800.0f;
    out->descent = 200.0f;
    out->line_gap = 0.0f;
    out->x_height = 500.0f;
    out->cap_height = 700.0f;
    out->units_per_em = 1000.0f;
    return 0;
}

float fc_fonts_measure(const fc_font_db *db, fc_font_id font, float font_size,
                       const char *text, uint32_t len) {
    (void)db;
    (void)font;
    if (text == (const char *)0)
        return 0.0f;
    return (float)len * font_size * 0.6f;
}

int fc_fonts_glyph(fc_font_db *db, fc_font_id font, fc_glyph_id gid,
                   float font_size, fc_glyph_bitmap *out) {
    uint32_t w;
    uint32_t h;
    uint32_t i;
    (void)db;
    (void)font;
    (void)gid;
    if (out == (fc_glyph_bitmap *)0)
        return -1;
    if (font_size < 2.0f)
        font_size = 2.0f;
    w = (uint32_t)(font_size * 0.5f);
    h = (uint32_t)font_size;
    if (w < 1u)
        w = 1u;
    if (h < 1u)
        h = 1u;
    out->w = w;
    out->h = h;
    out->left = 0;
    out->top = -(int32_t)h;
    out->advance = font_size * 0.6f;
    {
        unsigned char *am = (unsigned char *)malloc((size_t)w * h);
        if (am == (unsigned char *)0)
            return -1;
        for (i = 0u; i < w * h; i++)
            am[i] = 255u;
        out->alpha = am;
    }
    return 0;
}

void fc_fonts_bitmap_drop(fc_glyph_bitmap *bmp) {
    if (bmp == (fc_glyph_bitmap *)0)
        return;
    if (bmp->alpha != (unsigned char *)0)
        free(bmp->alpha);
    bmp->alpha = (unsigned char *)0;
}

int fc_fonts_shape(fc_font_db *db, fc_font_id font, float font_size,
                   const char *text, uint32_t len,
                   fc_glyph_id *out_glyphs, float *out_advances, uint32_t cap,
                   uint32_t *out_count) {
    uint32_t i;
    (void)db;
    (void)font;
    if (out_count == (uint32_t *)0)
        return -1;
    *out_count = 0u;
    if (text == (const char *)0 || out_glyphs == (fc_glyph_id *)0 || out_advances == (float *)0)
        return -1;
    for (i = 0u; i < len && i < cap; i++) {
        out_glyphs[i] = (fc_glyph_id)(65u + (text[i] & 31u));
        out_advances[i] = font_size * 0.6f;
        (*out_count)++;
    }
    return 0;
}

int fc_fonts_shape_span(fc_font_db *db, fc_font_id font, float font_size,
                        const char *text, uint32_t len,
                        fc_glyph_span *out, uint32_t cap, uint32_t *out_count) {
    uint32_t i;
    (void)db;
    if (out_count == (uint32_t *)0)
        return -1;
    *out_count = 0u;
    if (text == (const char *)0 || out == (fc_glyph_span *)0)
        return -1;
    for (i = 0u; i < len && i < cap; i++) {
        out[i].font = font;
        out[i].glyph = (fc_glyph_id)(65u + ((unsigned char)text[i] & 31u));
        out[i].advance = font_size * 0.6f;
        out[i].codepoint = (uint32_t)(unsigned char)text[i];
        (*out_count)++;
    }
    return 0;
}

/* ================================================================== */
/* stub images                                                        */
/* ================================================================== */

void fc_image_scale_nearest(const fc_bitmap *src, uint32_t dw, uint32_t dh, fc_bitmap *out) {
    uint32_t x, y;
    if (src == (const fc_bitmap *)0 || out == (fc_bitmap *)0)
        return;
    if (src->width == 0u || src->height == 0u || dw == 0u || dh == 0u)
        return;
    out->width = dw;
    out->height = dh;
    out->rgba = (unsigned char *)malloc((size_t)dw * dh * 4u);
    if (out->rgba == (unsigned char *)0)
        return;
    for (y = 0u; y < dh; y++) {
        for (x = 0u; x < dw; x++) {
            uint32_t sx = (uint32_t)((uint64_t)x * src->width / dw);
            uint32_t sy = (uint32_t)((uint64_t)y * src->height / dh);
            const unsigned char *sp = src->rgba + ((size_t)sy * src->width + sx) * 4u;
            unsigned char *dp = out->rgba + ((size_t)y * dw + x) * 4u;
            memcpy(dp, sp, 4u);
        }
    }
}

void fc_image_bitmap_drop(fc_bitmap *bmp) {
    if (bmp == (fc_bitmap *)0)
        return;
    if (bmp->rgba != (unsigned char *)0)
        free(bmp->rgba);
    bmp->rgba = (unsigned char *)0;
    bmp->width = 0u;
    bmp->height = 0u;
}

int fc_image_load(fc_image_cache *cache, const char *url, const char *base_url, fc_bitmap *out) {
    unsigned char *px;
    static const unsigned char pattern[16] = {
        255, 0, 0, 255, 0, 255, 0, 255,
        0, 0, 255, 255, 255, 255, 0, 255};
    (void)cache;
    (void)base_url;
    if (url == (const char *)0 || out == (fc_bitmap *)0)
        return -1;
    if (strcmp(url, "checker") != 0)
        return -1;
    px = (unsigned char *)malloc(16u);
    if (px == (unsigned char *)0)
        return -1;
    memcpy(px, pattern, 16u);
    out->width = 2u;
    out->height = 2u;
    out->rgba = px;
    return 0;
}

/* ================================================================== */
/* stub svg                                                           */
/* ================================================================== */

typedef struct h_svg_doc {
    int dummy;
} h_svg_doc;

static h_svg_doc h_svg_singleton;

static fc_svg_doc * CPLUS_NULLABLE h_svg_parse_impl(const char *xml, uint32_t len) {
    if (xml == (const char *)0 || len == 0u)
        return (fc_svg_doc *)0;
    if (strstr(xml, "<svg") == (char *)0)
        return (fc_svg_doc *)0;
    return (fc_svg_doc *)&h_svg_singleton;
}

fc_svg_doc *fc_svg_parse(const char *xml, uint32_t len) {
    return h_svg_parse_impl(xml, len);
}

void fc_svg_drop(fc_svg_doc *doc) {
    (void)doc;
}

int fc_svg_size(const fc_svg_doc *doc, float *out_w, float *out_h) {
    (void)doc;
    if (out_w != (float *)0)
        *out_w = 0.0f;
    if (out_h != (float *)0)
        *out_h = 0.0f;
    return 0;
}

int fc_svg_render(const fc_svg_doc *doc, fc_canvas *canvas, const fc_rect *viewport) {
    fc_rect r;
    fc_color cyan;
    if (doc == (fc_svg_doc *)0 || canvas == (fc_canvas *)0 || viewport == (const fc_rect *)0)
        return -1;
    r = *viewport;
    cyan.r = 0.0f;
    cyan.g = 1.0f;
    cyan.b = 1.0f;
    cyan.a = 1.0f;
    fc_canvas_fill_rect(canvas, &r, cyan);
    return 0;
}

/* ================================================================== */
/* tiny scene builder (DOM / styles / layout arenas)                  */
/* ================================================================== */

typedef struct h_doc {
    fc_document doc;
    FCIntern intern;
    fc_style_set styles;
    fc_layout layout;
} h_doc;

static fc_color h_rgb(unsigned r, unsigned g, unsigned b) {
    fc_color c;
    c.r = (float)r / 255.0f;
    c.g = (float)g / 255.0f;
    c.b = (float)b / 255.0f;
    c.a = 1.0f;
    return c;
}

static void h_doc_init(h_doc *hd) {
    FCIntern *fc_ref_0 = &hd->intern;
    FCArena *fc_ref_1 = &hd->doc.nodes;
    FCArena *fc_ref_2 = &hd->doc.attrs;
    FCArena *fc_ref_3 = &hd->doc.text;
    FCArena *fc_ref_4 = &hd->styles.computed;
    FCArena *fc_ref_5 = &hd->layout.boxes;
    FCArena *fc_ref_6 = &hd->layout.text;
    FCArena *fc_ref_7 = &hd->layout.order;
    memset(hd, 0, sizeof(*hd));
    fc_ref_0->init();
    fc_ref_1->init( 1024u);
    fc_ref_2->init( 1024u);
    fc_ref_3->init( 1024u);
    hd->doc.intern = &hd->intern;
    hd->doc.root = FC_NONE_ID;
    fc_ref_4->init( 1024u);
    for (;;) {
        uint32_t off = fc_ref_4->alloc( (uint32_t)sizeof(fc_computed));
        fc_computed *st;
        if (off == FC_NONE_ID)
            break;
        st = (fc_computed *)fc_ref_4->ptr( off);
        memset(st, 0, sizeof(*st));
        st->display = 1u;
        st->opacity = 1.0f;
        st->font_size = 16.0f;
        st->line_height = 1.2f;
        st->color = h_rgb(0, 0, 0);
        hd->styles.node_count++;
        if (hd->styles.node_count >= 32u)
            break;
    }
    fc_ref_5->init( 2048u);
    fc_ref_6->init( 1024u);
    fc_ref_7->init( 128u);
    hd->layout.root = 0u;
    hd->layout.doc_width = 64.0f;
    hd->layout.doc_height = 32.0f;
    hd->layout.viewport_w = 64u;
    hd->layout.viewport_h = 32u;
    hd->layout.intern = &hd->intern;
}

static void h_doc_free(h_doc *hd) {
    FCArena *fc_ref_0 = &hd->doc.nodes;
    FCArena *fc_ref_1 = &hd->doc.attrs;
    FCArena *fc_ref_2 = &hd->doc.text;
    FCIntern *fc_ref_3 = &hd->intern;
    FCArena *fc_ref_4 = &hd->styles.computed;
    FCArena *fc_ref_5 = &hd->layout.boxes;
    FCArena *fc_ref_6 = &hd->layout.text;
    FCArena *fc_ref_7 = &hd->layout.order;
    fc_ref_0->drop();
    fc_ref_1->drop();
    fc_ref_2->drop();
    fc_ref_3->drop();
    fc_ref_4->drop();
    fc_ref_5->drop();
    fc_ref_6->drop();
    fc_ref_7->drop();
}

static fc_computed *h_style(h_doc *hd, uint32_t node) {
    FCArena *fc_ref_0 = &hd->styles.computed;
    if (node >= hd->styles.node_count)
        return (fc_computed *)0;
    return (fc_computed *)fc_ref_0->ptr(
                                       node * (uint32_t)sizeof(fc_computed));
}

static fc_box *h_box(h_doc *hd, uint32_t kind, uint32_t node, float x, float y, float w, float h) {
    FCArena *fc_ref_0 = &hd->layout.boxes;
    uint32_t off = fc_ref_0->alloc( (uint32_t)sizeof(fc_box));
    fc_box *b;
    if (off == FC_NONE_ID)
        return (fc_box *)0;
    b = (fc_box *)fc_ref_0->ptr( off);
    memset(b, 0, sizeof(*b));
    b->kind = kind;
    b->node = node;
    b->parent = FC_NONE_ID;
    b->first_child = FC_NONE_ID;
    b->next_sibling = FC_NONE_ID;
    b->prev_sibling = FC_NONE_ID;
    b->fragment_of = FC_NONE_ID;
    b->src_url_id = FC_NONE_ID;
    b->x = x;
    b->y = y;
    b->w = w;
    b->h = h;
    return b;
}

static void h_link(fc_box *parent, fc_box *child, uint32_t parent_id, uint32_t child_id) {
    if (parent->first_child == FC_NONE_ID)
        parent->first_child = child_id;
    if (child->prev_sibling != FC_NONE_ID) {
        /* caller set next_sibling of the previous sibling already */
    }
    child->parent = parent_id;
}

static fc_node_id h_node(h_doc *hd, uint32_t kind, const char *tag) {
    FCArena *fc_ref_0 = &hd->doc.nodes;
    FCIntern *fc_ref_1 = &hd->intern;
    uint32_t off = fc_ref_0->alloc( (uint32_t)sizeof(fc_node));
    fc_node *n;
    if (off == FC_NONE_ID)
        return FC_NONE_ID;
    n = (fc_node *)fc_ref_0->ptr( off);
    memset(n, 0, sizeof(*n));
    n->kind = kind;
    n->tag_id = tag != (const char *)0 ? fc_ref_1->cstr( tag) : 0u;
    n->parent = FC_NONE_ID;
    n->first_child = FC_NONE_ID;
    n->last_child = FC_NONE_ID;
    n->prev_sibling = FC_NONE_ID;
    n->next_sibling = FC_NONE_ID;
    n->attrs_off = FC_NONE_ID;
    n->attr_count = 0u;
    n->text_off = 0u;
    n->text_len = 0u;
    return off / (uint32_t)sizeof(fc_node);
}

static void h_attrs(h_doc *hd, fc_node_id id, const char *const *names,
                    const char *const *values, uint32_t count) {
    FCArena *fc_ref_0 = &hd->doc.nodes;
    FCArena *fc_ref_1 = &hd->doc.attrs;
    FCIntern *fc_ref_2 = &hd->intern;
    fc_node *n = (fc_node *)fc_ref_0->ptr( id * (uint32_t)sizeof(fc_node));
    uint32_t arr_off;
    uint32_t i;
    fc_attr *attrs;
    if (n == (fc_node *)0 || count == 0u)
        return;
    arr_off = fc_ref_1->alloc( count * (uint32_t)sizeof(fc_attr));
    if (arr_off == FC_NONE_ID)
        return;
    attrs = (fc_attr *)fc_ref_1->ptr( arr_off);
    memset(attrs, 0, count * sizeof(fc_attr));
    for (i = 0u; i < count; i++) {
        uint32_t vlen = (uint32_t)strlen(values[i]);
        uint32_t voff = fc_ref_1->copy( values[i], vlen + 1u);
        attrs[i].name_id = fc_ref_2->cstr( names[i]);
        attrs[i].value_off = voff;
        attrs[i].value_len = vlen;
    }
    n->attrs_off = arr_off;
    n->attr_count = count;
}

/* Accessors used by the paint module (stub implementations). */
const fc_node *fc_dom_node(const fc_document *doc, fc_node_id id) {
    FCArena *fc_ref_0 = &doc->nodes;
    if (doc == (const fc_document *)0 || id == FC_NONE_ID)
        return (const fc_node *)0;
    if ((size_t)(id + 1u) * sizeof(fc_node) > (size_t)doc->nodes.len)
        return (const fc_node *)0;
    return (const fc_node *)fc_ref_0->ptr( id * (uint32_t)sizeof(fc_node));
}

static const char h_empty_tag[1] = {'\0'};

const char *fc_dom_tag(const fc_document *doc, fc_node_id id) {
    FCIntern *fc_ref_0 = doc->intern;
    const fc_node *n = fc_dom_node(doc, id);
    if (n == (const fc_node *)0)
        return h_empty_tag;
    return fc_ref_0->str( n->tag_id);
}

static const char h_empty_text[1] = {'\0'};

const char *fc_dom_text(const fc_document *doc, fc_node_id id, uint32_t *len) {
    FCArena *fc_ref_0 = &doc->text;
    const fc_node *n = fc_dom_node(doc, id);
    if (n == (const fc_node *)0) {
        if (len != (uint32_t *)0)
            *len = 0u;
        return h_empty_text;
    }
    if (len != (uint32_t *)0)
        *len = n->text_len;
    {
        const char *t = (const char *)fc_ref_0->ptr( n->text_off);
        return t != (const char *)0 ? t : h_empty_text;
    }
}

static const char h_empty_attr[1] = {'\0'};

const char *fc_dom_get_attr(const fc_document *doc, fc_node_id node, const char *name) {
    FCArena *fc_ref_0 = &doc->attrs;
    FCIntern *fc_ref_1 = doc->intern;
    const fc_node *n = fc_dom_node(doc, node);
    const fc_attr *attrs;
    uint32_t i;
    if (n == (const fc_node *)0 || n->attrs_off == FC_NONE_ID)
        return h_empty_attr;
    attrs = (const fc_attr *)fc_ref_0->ptr( n->attrs_off);
    if (attrs == (const fc_attr *)0)
        return h_empty_attr;
    for (i = 0u; i < n->attr_count; i++) {
        const char *aname = fc_ref_1->str( attrs[i].name_id);
        if (aname != (const char *)0 && strcmp(aname, name) == 0) {
            const char *v = (const char *)fc_ref_0->ptr( attrs[i].value_off);
            return v != (const char *)0 ? v : h_empty_attr;
        }
    }
    return h_empty_attr;
}

const fc_computed *fc_style_for(const fc_style_set *set, fc_node_id node) {
    FCArena *fc_ref_0 = &set->computed;
    if (set == (const fc_style_set *)0 || node == FC_NONE_ID || node >= set->node_count)
        return (const fc_computed *)0;
    return (const fc_computed *)fc_ref_0->ptr(
                                             node * (uint32_t)sizeof(fc_computed));
}

const fc_box *fc_layout_box(const fc_layout *lay, fc_box_id id) {
    FCArena *fc_ref_0 = &lay->boxes;
    if (lay == (const fc_layout *)0 || id == FC_NONE_ID)
        return (const fc_box *)0;
    if ((size_t)(id + 1u) * sizeof(fc_box) > (size_t)lay->boxes.len)
        return (const fc_box *)0;
    return (const fc_box *)fc_ref_0->ptr( id * (uint32_t)sizeof(fc_box));
}

uint32_t fc_layout_paint_order(const fc_layout *lay, fc_box_id **out_ids) {
    uint32_t n = 0u;
    if (lay != (const fc_layout *)0 && out_ids != (fc_box_id **)0)
        n = lay->order.len / 4u;
    return n;
}

float fc_layout_content_height(const fc_layout *lay) {
    if (lay == (const fc_layout *)0)
        return 0.0f;
    return lay->doc_height;
}

/* ================================================================== */
/* output                                                             */
/* ================================================================== */

static int h_write_raw(const fc_canvas *c, const char *path) {
    FILE *f;
    if (path == (const char *)0)
        return -1;
    f = fopen(path, "wb");
    if (f == (FILE *)0)
        return -1;
    fprintf(f, "%u %u\n", c->width, c->height);
    if (fwrite(c->pixels, (size_t)c->stride, c->height, f) != c->height) {
        fclose(f);
        return -1;
    }
    fclose(f);
    return 0;
}

static int h_render(h_doc *hd, fc_canvas *canvas, const char *out_path) {
    fc_paint_ctx ctx;
    fc_font_db fonts;
    int rc;
    memset(&fonts, 0, sizeof(fonts));
    fc_fonts_init(&fonts);
    memset(&ctx, 0, sizeof(ctx));
    ctx.doc = &hd->doc;
    ctx.styles = &hd->styles;
    ctx.layout = &hd->layout;
    ctx.fonts = &fonts;
    ctx.images = (fc_image_cache *)1; /* non-null marker for stub loader */
    ctx.canvas = canvas;
    rc = fc_paint_render(&ctx);
    fc_fonts_drop(&fonts);
    if (rc != 0)
        return rc;
    return h_write_raw(canvas, out_path);
}

/* ================================================================== */
/* scenes                                                             */
/* ================================================================== */

static int scene_background(const char *out) {
    h_doc hd;
    FCArena *fc_ref_0 = &hd.layout.boxes;
    fc_canvas cv;
    fc_computed *st;
    fc_box *b0;
    fc_box *b1;
    h_doc_init(&hd);
    b0 = h_box(&hd, FC_BOX_BLOCK, 0u, 0.0f, 0.0f, 64.0f, 32.0f);
    b1 = h_box(&hd, FC_BOX_BLOCK, 1u, 8.0f, 8.0f, 24.0f, 16.0f);
    fc_layout_box(&hd.layout, 0u);
    hd.layout.root = 0u;
    b0 = (fc_box *)fc_ref_0->ptr( 0u);
    b0->first_child = 1u;
    b1 = (fc_box *)fc_ref_0->ptr( (uint32_t)sizeof(fc_box));
    b1->parent = 0u;
    st = h_style(&hd, 1u);
    st->background_color = h_rgb(0x33, 0x66, 0xcc);
    fc_canvas_init(&cv, 64u, 32u, h_rgb(255, 255, 255));
    h_render(&hd, &cv, out);
    fc_canvas_drop(&cv);
    h_doc_free(&hd);
    return 0;
}

static int scene_rounded(const char *out) {
    h_doc hd;
    FCArena *fc_ref_0 = &hd.layout.boxes;
    fc_canvas cv;
    fc_computed *st;
    fc_box *b0;
    fc_box *b1;
    h_doc_init(&hd);
    b0 = h_box(&hd, FC_BOX_BLOCK, 0u, 0.0f, 0.0f, 64.0f, 32.0f);
    b1 = h_box(&hd, FC_BOX_BLOCK, 1u, 0.0f, 0.0f, 32.0f, 32.0f);
    b0 = (fc_box *)fc_ref_0->ptr( 0u);
    b0->first_child = 1u;
    b1 = (fc_box *)fc_ref_0->ptr( (uint32_t)sizeof(fc_box));
    b1->parent = 0u;
    st = h_style(&hd, 1u);
    st->background_color = h_rgb(255, 0, 0);
    st->border_radius = 8.0f;
    fc_canvas_init(&cv, 64u, 32u, h_rgb(255, 255, 255));
    h_render(&hd, &cv, out);
    fc_canvas_drop(&cv);
    h_doc_free(&hd);
    return 0;
}

static int scene_border(const char *out) {
    h_doc hd;
    FCArena *fc_ref_0 = &hd.layout.boxes;
    fc_canvas cv;
    fc_computed *st;
    fc_box *b0;
    uint32_t i;
    h_doc_init(&hd);
    b0 = h_box(&hd, FC_BOX_BLOCK, 0u, 0.0f, 0.0f, 64.0f, 32.0f);
    h_box(&hd, FC_BOX_BLOCK, 1u, 4.0f, 4.0f, 40.0f, 18.0f);
    h_box(&hd, FC_BOX_BLOCK, 2u, 4.0f, 26.0f, 40.0f, 4.0f);
    b0 = (fc_box *)fc_ref_0->ptr( 0u);
    b0->first_child = 1u;
    ((fc_box *)fc_ref_0->ptr( (uint32_t)sizeof(fc_box)))->next_sibling = 2u;
    st = h_style(&hd, 1u);
    for (i = 0u; i < 4u; i++) {
        st->border_width[i] = 3.0f;
        st->border_style[i] = 1u;
        st->border_color[i] = h_rgb(0, 160, 0);
    }
    st = h_style(&hd, 2u);
    st->border_width[0] = 2.0f;
    st->border_style[0] = 2u;
    st->border_color[0] = h_rgb(255, 0, 0);
    fc_canvas_init(&cv, 64u, 32u, h_rgb(255, 255, 255));
    h_render(&hd, &cv, out);
    fc_canvas_drop(&cv);
    h_doc_free(&hd);
    return 0;
}

static int scene_gradient(const char *out) {
    h_doc hd;
    FCArena *fc_ref_0 = &hd.layout.boxes;
    FCIntern *fc_ref_1 = &hd.intern;
    fc_canvas cv;
    fc_computed *st;
    fc_box *b0;
    uint32_t g1, g2;
    h_doc_init(&hd);
    b0 = h_box(&hd, FC_BOX_BLOCK, 0u, 0.0f, 0.0f, 64.0f, 32.0f);
    h_box(&hd, FC_BOX_BLOCK, 1u, 0.0f, 0.0f, 40.0f, 10.0f);
    h_box(&hd, FC_BOX_BLOCK, 2u, 0.0f, 14.0f, 40.0f, 14.0f);
    b0->first_child = 1u;
    ((fc_box *)fc_ref_0->ptr( (uint32_t)sizeof(fc_box)))->next_sibling = 2u;
    g1 = fc_ref_1->cstr( "linear-gradient(90deg, #000000 0%, #ffffff 100%)");
    g2 = fc_ref_1->cstr( "radial-gradient(circle, #ff0000 0%, #0000ff 100%)");
    st = h_style(&hd, 1u);
    st->background_image = g1;
    st = h_style(&hd, 2u);
    st->background_image = g2;
    fc_canvas_init(&cv, 64u, 32u, h_rgb(255, 255, 255));
    h_render(&hd, &cv, out);
    fc_canvas_drop(&cv);
    h_doc_free(&hd);
    return 0;
}

static int scene_shadow(const char *out) {
    h_doc hd;
    fc_canvas cv;
    fc_computed *st;
    fc_box *b0;
    h_doc_init(&hd);
    b0 = h_box(&hd, FC_BOX_BLOCK, 0u, 0.0f, 0.0f, 64.0f, 32.0f);
    h_box(&hd, FC_BOX_BLOCK, 1u, 10.0f, 8.0f, 20.0f, 10.0f);
    b0->first_child = 1u;
    st = h_style(&hd, 1u);
    st->background_color = h_rgb(0, 0, 255);
    st->has_shadow = 1u;
    st->shadow_x = 4.0f;
    st->shadow_y = 4.0f;
    st->shadow_blur = 2.0f;
    st->shadow_color = h_rgb(0, 0, 0);
    fc_canvas_init(&cv, 64u, 32u, h_rgb(255, 255, 255));
    h_render(&hd, &cv, out);
    fc_canvas_drop(&cv);
    h_doc_free(&hd);
    return 0;
}

static int scene_text(const char *out) {
    h_doc hd;
    FCArena *fc_ref_0 = &hd.layout.text;
    fc_canvas cv;
    fc_computed *st;
    fc_box *b0;
    fc_box *b1;
    uint32_t off;
    h_doc_init(&hd);
    b0 = h_box(&hd, FC_BOX_BLOCK, 0u, 0.0f, 0.0f, 64.0f, 32.0f);
    b1 = h_box(&hd, FC_BOX_TEXT, 1u, 4.0f, 4.0f, 20.0f, 16.0f);
    b0->first_child = 1u;
    b1->parent = 0u;
    off = fc_ref_0->copy( "A", 1u);
    b1->text_off = off;
    b1->text_len = 1u;
    st = h_style(&hd, 1u);
    st->color = h_rgb(0, 0, 0);
    st->font_size = 16.0f;
    st->line_height = 16.0f;
    st->text_decoration = 1u;
    fc_canvas_init(&cv, 64u, 32u, h_rgb(255, 255, 255));
    h_render(&hd, &cv, out);
    fc_canvas_drop(&cv);
    h_doc_free(&hd);
    return 0;
}

static int scene_image(const char *out) {
    h_doc hd;
    fc_canvas cv;
    fc_box *b0;
    fc_box *b1;
    const char *names[1] = {"src"};
    const char *values[1] = {"checker"};
    h_doc_init(&hd);
    h_node(&hd, 0u, "div");
    h_node(&hd, 1u, "img");
    h_attrs(&hd, 1u, names, values, 1u);
    b0 = h_box(&hd, FC_BOX_BLOCK, 0u, 0.0f, 0.0f, 64.0f, 32.0f);
    b1 = h_box(&hd, FC_BOX_REPLACED, 1u, 4.0f, 4.0f, 16.0f, 16.0f);
    b0->first_child = 1u;
    b1->parent = 0u;
    fc_canvas_init(&cv, 64u, 32u, h_rgb(255, 255, 255));
    h_render(&hd, &cv, out);
    fc_canvas_drop(&cv);
    h_doc_free(&hd);
    return 0;
}

static int scene_svg(const char *out) {
    h_doc hd;
    FCArena *fc_ref_0 = &hd.layout.text;
    fc_canvas cv;
    fc_box *b0;
    fc_box *b1;
    uint32_t off;
    h_doc_init(&hd);
    h_node(&hd, 0u, "div");
    h_node(&hd, 1u, "svg");
    b0 = h_box(&hd, FC_BOX_BLOCK, 0u, 0.0f, 0.0f, 64.0f, 32.0f);
    b1 = h_box(&hd, FC_BOX_BLOCK, 1u, 4.0f, 4.0f, 20.0f, 10.0f);
    b0->first_child = 1u;
    b1->parent = 0u;
    off = fc_ref_0->copy( "svg", 3u);
    (void)off;
    fc_canvas_init(&cv, 64u, 32u, h_rgb(255, 255, 255));
    h_render(&hd, &cv, out);
    fc_canvas_drop(&cv);
    h_doc_free(&hd);
    return 0;
}

static int scene_stacking(const char *out) {
    h_doc hd;
    FCArena *fc_ref_0 = &hd.layout.boxes;
    fc_canvas cv;
    fc_computed *st;
    fc_box *b0;
    int i;
    h_doc_init(&hd);
    b0 = h_box(&hd, FC_BOX_BLOCK, 0u, 0.0f, 0.0f, 64.0f, 32.0f);
    h_box(&hd, FC_BOX_BLOCK, 1u, 4.0f, 4.0f, 20.0f, 20.0f);
    h_box(&hd, FC_BOX_BLOCK, 2u, 10.0f, 10.0f, 20.0f, 20.0f);
    h_box(&hd, FC_BOX_BLOCK, 3u, 12.0f, 12.0f, 10.0f, 10.0f);
    b0->first_child = 1u;
    for (i = 1; i <= 3; i++) {
        fc_box *b = (fc_box *)fc_ref_0->ptr( (uint32_t)i * (uint32_t)sizeof(fc_box));
        b->parent = 0u;
        b->prev_sibling = i == 1 ? FC_NONE_ID : (uint32_t)(i - 1);
        b->next_sibling = i == 3 ? FC_NONE_ID : (uint32_t)(i + 1);
    }
    st = h_style(&hd, 1u);
    st->background_color = h_rgb(255, 0, 0);
    st = h_style(&hd, 2u);
    st->background_color = h_rgb(0, 0, 255);
    st->z_index = 5;
    st->position = 1u;
    st = h_style(&hd, 3u);
    st->background_color = h_rgb(0, 255, 0);
    st->z_index = -1;
    fc_canvas_init(&cv, 64u, 32u, h_rgb(255, 255, 255));
    h_render(&hd, &cv, out);
    fc_canvas_drop(&cv);
    h_doc_free(&hd);
    return 0;
}

static int scene_clip(const char *out) {
    h_doc hd;
    FCArena *fc_ref_0 = &hd.layout.boxes;
    fc_canvas cv;
    fc_computed *st;
    fc_box *b0;
    h_doc_init(&hd);
    b0 = h_box(&hd, FC_BOX_BLOCK, 0u, 0.0f, 0.0f, 64.0f, 32.0f);
    h_box(&hd, FC_BOX_BLOCK, 1u, 4.0f, 4.0f, 20.0f, 20.0f);
    h_box(&hd, FC_BOX_BLOCK, 2u, 10.0f, 10.0f, 30.0f, 30.0f);
    b0->first_child = 1u;
    st = h_style(&hd, 1u);
    st->overflow = 1u;
    st->background_color = h_rgb(240, 240, 240);
    st = h_style(&hd, 2u);
    st->background_color = h_rgb(0, 0, 255);
    ((fc_box *)fc_ref_0->ptr( (uint32_t)sizeof(fc_box)))->first_child = 2u;
    fc_canvas_init(&cv, 64u, 32u, h_rgb(255, 255, 255));
    h_render(&hd, &cv, out);
    fc_canvas_drop(&cv);
    h_doc_free(&hd);
    return 0;
}

static int scene_order(const char *out) {
    h_doc hd;
    FCArena *fc_ref_0 = &hd.layout.boxes;
    FCArena *fc_ref_1 = &hd.layout.order;
    fc_canvas cv;
    fc_computed *st;
    fc_box *b0;
    uint32_t i;
    const uint32_t order[3] = {0u, 2u, 1u};
    h_doc_init(&hd);
    b0 = h_box(&hd, FC_BOX_BLOCK, 0u, 0.0f, 0.0f, 64.0f, 32.0f);
    h_box(&hd, FC_BOX_BLOCK, 1u, 4.0f, 4.0f, 20.0f, 20.0f);
    h_box(&hd, FC_BOX_BLOCK, 2u, 10.0f, 10.0f, 20.0f, 20.0f);
    b0->first_child = 1u;
    ((fc_box *)fc_ref_0->ptr( (uint32_t)sizeof(fc_box)))->next_sibling = 2u;
    st = h_style(&hd, 1u);
    st->background_color = h_rgb(255, 0, 0);
    st = h_style(&hd, 2u);
    st->background_color = h_rgb(0, 0, 255);
    for (i = 0u; i < 3u; i++) {
        uint32_t off = fc_ref_1->alloc( 4u);
        uint32_t *slot = (uint32_t *)fc_ref_1->ptr( off);
        *slot = order[i];
    }
    fc_canvas_init(&cv, 64u, 32u, h_rgb(255, 255, 255));
    h_render(&hd, &cv, out);
    fc_canvas_drop(&cv);
    h_doc_free(&hd);
    return 0;
}

static int scene_form(const char *out) {
    h_doc hd;
    fc_canvas cv;
    fc_box *b0;
    const char *names[2] = {"type", "placeholder"};
    const char *values[2] = {"text", "Name"};
    h_doc_init(&hd);
    h_node(&hd, 0u, "div");
    h_node(&hd, 1u, "input");
    h_attrs(&hd, 1u, names, values, 2u);
    b0 = h_box(&hd, FC_BOX_BLOCK, 0u, 0.0f, 0.0f, 64.0f, 32.0f);
    h_box(&hd, FC_BOX_BLOCK, 1u, 4.0f, 4.0f, 40.0f, 16.0f);
    b0->first_child = 1u;
    fc_canvas_init(&cv, 64u, 32u, h_rgb(255, 255, 255));
    h_render(&hd, &cv, out);
    fc_canvas_drop(&cv);
    h_doc_free(&hd);
    return 0;
}

int main(int argc, char **argv) {
    const char *scene;
    const char *out;
    if (argc < 2) {
        fprintf(stderr, "usage: paint_harness <scene|selftest> [out.raw]\n");
        return 2;
    }
    scene = argv[1];
    if (strcmp(scene, "selftest") == 0)
        return fc_paint_selftest();
    if (argc < 3) {
        fprintf(stderr, "missing output path\n");
        return 2;
    }
    out = argv[2];
    if (strcmp(scene, "background") == 0)
        return scene_background(out);
    if (strcmp(scene, "rounded") == 0)
        return scene_rounded(out);
    if (strcmp(scene, "border") == 0)
        return scene_border(out);
    if (strcmp(scene, "gradient") == 0)
        return scene_gradient(out);
    if (strcmp(scene, "shadow") == 0)
        return scene_shadow(out);
    if (strcmp(scene, "text") == 0)
        return scene_text(out);
    if (strcmp(scene, "image") == 0)
        return scene_image(out);
    if (strcmp(scene, "svg") == 0)
        return scene_svg(out);
    if (strcmp(scene, "stacking") == 0)
        return scene_stacking(out);
    if (strcmp(scene, "clip") == 0)
        return scene_clip(out);
    if (strcmp(scene, "order") == 0)
        return scene_order(out);
    if (strcmp(scene, "form") == 0)
        return scene_form(out);
    fprintf(stderr, "unknown scene %s\n", scene);
    return 2;
}
