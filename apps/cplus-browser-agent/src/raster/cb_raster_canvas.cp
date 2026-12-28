/* cb_raster_canvas.cp — CbCanvas lifecycle, pixel access, alpha compositing
 * and blend modes. Pixels are stored straight (non-premultiplied) RGBA8;
 * blending converts to premultiplied values internally. */
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include "cb_raster_internal.hp"

static float cb_clamp01(float v) {
    if (v < 0.0f) return 0.0f;
    if (v > 1.0f) return 1.0f;
    return v;
}

static uint8_t cb_to_u8(float v) {
    int i;
    v = cb_clamp01(v);
    i = (int)(v * 255.0f + 0.5f);
    if (i < 0) i = 0;
    if (i > 255) i = 255;
    return (uint8_t)i;
}

CbColor cb_color_premultiply(CbColor c) {
    float a = cb_clamp01(c.a);
    CbColor out;
    out.r = cb_clamp01(c.r) * a;
    out.g = cb_clamp01(c.g) * a;
    out.b = cb_clamp01(c.b) * a;
    out.a = a;
    return out;
}

CbColor cb_color_unpremultiply(CbColor c) {
    CbColor out;
    out.a = cb_clamp01(c.a);
    if (out.a <= 0.0f) {
        out.r = 0.0f;
        out.g = 0.0f;
        out.b = 0.0f;
        return out;
    }
    out.r = cb_clamp01(c.r / out.a);
    out.g = cb_clamp01(c.g / out.a);
    out.b = cb_clamp01(c.b / out.a);
    return out;
}

float cb_srgb_to_linear(float c) {
    c = cb_clamp01(c);
    if (c <= 0.04045f) return c / 12.92f;
    return powf((c + 0.055f) / 1.055f, 2.4f);
}

float cb_linear_to_srgb(float c) {
    c = cb_clamp01(c);
    if (c <= 0.0031308f) return c * 12.92f;
    return 1.055f * powf(c, 1.0f / 2.4f) - 0.055f;
}

int cb_canvas_init(CbCanvas *canvas, uint32_t width, uint32_t height) {
    size_t bytes;
    if (!canvas) return -1;
    memset(canvas, 0, sizeof(*canvas));
    if (width == 0u || height == 0u) return -1;
    if (width > (uint32_t)(1u << 20) || height > (uint32_t)(1u << 20)) return -1;
    bytes = (size_t)width * (size_t)height * 4u;
    canvas->pixels = (uint8_t *)calloc(bytes, 1u);
    if (!canvas->pixels) return -1;
    canvas->width = width;
    canvas->height = height;
    canvas->stride = width * 4u;
    canvas->owns = 1;
    return 0;
}

void cb_canvas_drop(CbCanvas *canvas) {
    if (!canvas) return;
    if (canvas->owns && canvas->pixels) free(canvas->pixels);
    memset(canvas, 0, sizeof(*canvas));
}

void cb_canvas_clear(CbCanvas *canvas, CbColor color) {
    uint8_t r, g, b, a;
    size_t i, n;
    if (!canvas || !canvas->pixels) return;
    r = cb_to_u8(color.r);
    g = cb_to_u8(color.g);
    b = cb_to_u8(color.b);
    a = cb_to_u8(color.a);
    n = (size_t)canvas->stride * (size_t)canvas->height;
    if (r == g && g == b && b == a && r == 0u) {
        memset(canvas->pixels, 0, n);
        return;
    }
    for (i = 0; i + 3u < n; i += 4u) {
        canvas->pixels[i] = r;
        canvas->pixels[i + 1u] = g;
        canvas->pixels[i + 2u] = b;
        canvas->pixels[i + 3u] = a;
    }
}

CbColor cb_canvas_get(const CbCanvas *canvas, int x, int y) {
    CbColor c;
    const uint8_t *px;
    if (!canvas || !canvas->pixels || x < 0 || y < 0 ||
        (uint32_t)x >= canvas->width || (uint32_t)y >= canvas->height) {
        c.r = 0.0f;
        c.g = 0.0f;
        c.b = 0.0f;
        c.a = 0.0f;
        return c;
    }
    px = canvas->pixels + (size_t)y * canvas->stride + (size_t)x * 4u;
    c.r = (float)px[0] / 255.0f;
    c.g = (float)px[1] / 255.0f;
    c.b = (float)px[2] / 255.0f;
    c.a = (float)px[3] / 255.0f;
    return c;
}

void cb_canvas_set(CbCanvas *canvas, int x, int y, CbColor color) {
    uint8_t *px;
    if (!canvas || !canvas->pixels || x < 0 || y < 0 ||
        (uint32_t)x >= canvas->width || (uint32_t)y >= canvas->height) return;
    px = canvas->pixels + (size_t)y * canvas->stride + (size_t)x * 4u;
    px[0] = cb_to_u8(color.r);
    px[1] = cb_to_u8(color.g);
    px[2] = cb_to_u8(color.b);
    px[3] = cb_to_u8(color.a);
}

static float cb_blend_channel(CbBlendMode mode, float cs, float cd) {
    cs = cb_clamp01(cs);
    cd = cb_clamp01(cd);
    switch (mode) {
        case CB_BLEND_MULTIPLY:
            return cs * cd;
        case CB_BLEND_SCREEN:
            return cs + cd - cs * cd;
        case CB_BLEND_OVERLAY:
            return cd <= 0.5f ? 2.0f * cs * cd : 1.0f - 2.0f * (1.0f - cs) * (1.0f - cd);
        case CB_BLEND_DARKEN:
            return cs < cd ? cs : cd;
        case CB_BLEND_LIGHTEN:
            return cs > cd ? cs : cd;
        case CB_BLEND_NORMAL:
        default:
            return cs;
    }
}

void cb_blend_pixel(CbCanvas *c, int x, int y, float r, float g, float b, float a,
                    float coverage, CbBlendMode mode) {
    uint8_t *px;
    float sa, da, ao;
    float sr, sg, sb, dr, dg, db;
    float br, bg, bb, or_, og, ob;
    if (!c || !c->pixels || x < 0 || y < 0 ||
        (uint32_t)x >= c->width || (uint32_t)y >= c->height) return;
    if (coverage <= 0.0f) return;
    sa = cb_clamp01(a) * cb_clamp01(coverage);
    if (sa <= 0.0f) return;
    px = c->pixels + (size_t)y * c->stride + (size_t)x * 4u;
    da = (float)px[3] / 255.0f;
    dr = (float)px[0] / 255.0f;
    dg = (float)px[1] / 255.0f;
    db = (float)px[2] / 255.0f;
    sr = cb_clamp01(r);
    sg = cb_clamp01(g);
    sb = cb_clamp01(b);
    ao = sa + da - sa * da;
    if (ao <= 0.0f) {
        px[0] = 0;
        px[1] = 0;
        px[2] = 0;
        px[3] = 0;
        return;
    }
    br = cb_blend_channel(mode, sr, dr);
    bg = cb_blend_channel(mode, sg, dg);
    bb = cb_blend_channel(mode, sb, db);
    or_ = ((1.0f - da) * sa * sr + (1.0f - sa) * da * dr + sa * da * br) / ao;
    og = ((1.0f - da) * sa * sg + (1.0f - sa) * da * dg + sa * da * bg) / ao;
    ob = ((1.0f - da) * sa * sb + (1.0f - sa) * da * db + sa * da * bb) / ao;
    px[0] = cb_to_u8(or_);
    px[1] = cb_to_u8(og);
    px[2] = cb_to_u8(ob);
    px[3] = cb_to_u8(ao);
}

float cb_pixel_clip_coverage(const CbRect *clip, int x, int y) {
    float l, r, t, b;
    if (!clip) return 1.0f;
    l = (float)x > clip->x ? (float)x : clip->x;
    r = (float)(x + 1) < clip->x + clip->w ? (float)(x + 1) : clip->x + clip->w;
    t = (float)y > clip->y ? (float)y : clip->y;
    b = (float)(y + 1) < clip->y + clip->h ? (float)(y + 1) : clip->y + clip->h;
    if (r <= l || b <= t) return 0.0f;
    return (r - l) * (b - t);
}

int cb_clip_bounds(const CbCanvas *c, const CbRect *clip, int *x0, int *y0, int *x1, int *y1) {
    int cx0 = 0, cy0 = 0, cx1 = (int)c->width, cy1 = (int)c->height;
    if (!c) return 0;
    if (clip) {
        int fx0 = (int)floorf(clip->x);
        int fy0 = (int)floorf(clip->y);
        int fx1 = (int)ceilf(clip->x + clip->w);
        int fy1 = (int)ceilf(clip->y + clip->h);
        if (fx0 > cx0) cx0 = fx0;
        if (fy0 > cy0) cy0 = fy0;
        if (fx1 < cx1) cx1 = fx1;
        if (fy1 < cy1) cy1 = fy1;
    }
    *x0 = cx0;
    *y0 = cy0;
    *x1 = cx1;
    *y1 = cy1;
    return (cx1 > cx0 && cy1 > cy0) ? 1 : 0;
}

void cb_canvas_fill_rect(CbCanvas *canvas, const CbRect *rect, CbColor color, CbBlendMode mode) {
    float x0, y0, x1, y1;
    int ix0, iy0, ix1, iy1, x, y;
    if (!canvas || !canvas->pixels || !rect) return;
    if (rect->w <= 0.0f || rect->h <= 0.0f) return;
    x0 = rect->x < 0.0f ? 0.0f : rect->x;
    y0 = rect->y < 0.0f ? 0.0f : rect->y;
    x1 = rect->x + rect->w;
    y1 = rect->y + rect->h;
    if (x0 > (float)canvas->width) x0 = (float)canvas->width;
    if (y0 > (float)canvas->height) y0 = (float)canvas->height;
    if (x1 > (float)canvas->width) x1 = (float)canvas->width;
    if (y1 > (float)canvas->height) y1 = (float)canvas->height;
    if (x1 <= x0 || y1 <= y0) return;
    ix0 = (int)x0;
    iy0 = (int)y0;
    ix1 = (int)x1;
    iy1 = (int)y1;
    /* Integer-aligned fast path. */
    if ((float)ix0 == x0 && (float)iy0 == y0 && (float)ix1 == x1 && (float)iy1 == y1) {
        for (y = iy0; y < iy1; y++) {
            for (x = ix0; x < ix1; x++) {
                cb_blend_pixel(canvas, x, y, color.r, color.g, color.b, color.a, 1.0f, mode);
            }
        }
        return;
    }
    /* Fractional edges: analytic per-pixel coverage. */
    for (y = iy0; y <= iy1 && y < (int)canvas->height; y++) {
        float cy0 = (float)y > y0 ? (float)y : y0;
        float cy1 = (float)(y + 1) < y1 ? (float)(y + 1) : y1;
        if (cy1 <= cy0) continue;
        for (x = ix0; x <= ix1 && x < (int)canvas->width; x++) {
            float cx0 = (float)x > x0 ? (float)x : x0;
            float cx1 = (float)(x + 1) < x1 ? (float)(x + 1) : x1;
            float cov;
            if (cx1 <= cx0) continue;
            cov = (cx1 - cx0) * (cy1 - cy0);
            if (cov > 0.0f) {
                cb_blend_pixel(canvas, x, y, color.r, color.g, color.b, color.a, cov, mode);
            }
        }
    }
}

void cb_canvas_fill_round_rect(CbCanvas *canvas, const CbRect *rect, const float radius[4],
                               CbColor color, CbBlendMode mode) {
    CbPath path;
    float x0, y0, x1, y1, w, h;
    float rtl, rtr, rbr, rbl, k = 0.5522847498f;
    float scale = 1.0f;
    if (!canvas || !rect) return;
    if (rect->w <= 0.0f || rect->h <= 0.0f) return;
    if (!radius) {
        cb_canvas_fill_rect(canvas, rect, color, mode);
        return;
    }
    x0 = rect->x;
    y0 = rect->y;
    x1 = rect->x + rect->w;
    y1 = rect->y + rect->h;
    w = x1 - x0;
    h = y1 - y0;
    rtl = radius[0] > 0.0f ? radius[0] : 0.0f;
    rtr = radius[1] > 0.0f ? radius[1] : 0.0f;
    rbr = radius[2] > 0.0f ? radius[2] : 0.0f;
    rbl = radius[3] > 0.0f ? radius[3] : 0.0f;
    if (rtl == 0.0f && rtr == 0.0f && rbr == 0.0f && rbl == 0.0f) {
        cb_canvas_fill_rect(canvas, rect, color, mode);
        return;
    }
    if (rtl + rtr > w && rtl + rtr > 0.0f) {
        float s = w / (rtl + rtr);
        if (s < scale) scale = s;
    }
    if (rbl + rbr > w && rbl + rbr > 0.0f) {
        float s = w / (rbl + rbr);
        if (s < scale) scale = s;
    }
    if (rtl + rbl > h && rtl + rbl > 0.0f) {
        float s = h / (rtl + rbl);
        if (s < scale) scale = s;
    }
    if (rtr + rbr > h && rtr + rbr > 0.0f) {
        float s = h / (rtr + rbr);
        if (s < scale) scale = s;
    }
    if (scale < 1.0f) {
        rtl *= scale;
        rtr *= scale;
        rbr *= scale;
        rbl *= scale;
    }
    cb_path_init(&path);
    cb_path_move_to(&path, x0 + rtl, y0);
    cb_path_line_to(&path, x1 - rtr, y0);
    if (rtr > 0.0f)
        cb_path_cubic_to(&path, x1 - rtr + rtr * k, y0, x1, y0 + rtr - rtr * k, x1, y0 + rtr);
    cb_path_line_to(&path, x1, y1 - rbr);
    if (rbr > 0.0f)
        cb_path_cubic_to(&path, x1, y1 - rbr + rbr * k, x1 - rbr + rbr * k, y1, x1 - rbr, y1);
    cb_path_line_to(&path, x0 + rbl, y1);
    if (rbl > 0.0f)
        cb_path_cubic_to(&path, x0 + rbl - rbl * k, y1, x0, y1 - rbl + rbl * k, x0, y1 - rbl);
    cb_path_line_to(&path, x0, y0 + rtl);
    if (rtl > 0.0f)
        cb_path_cubic_to(&path, x0, y0 + rtl - rtl * k, x0 + rtl - rtl * k, y0, x0 + rtl, y0);
    cb_path_close(&path);
    cb_canvas_fill_path_rule(canvas, &path, color, NULL, mode, 0);
    cb_path_drop(&path);
}
