/* fc_canvas.cp — Wave 1 RGBA8 software canvas (implements fc_canvas.hp).
 *
 * Straight-alpha RGBA8 buffer, source-over compositing, axis-aligned rects
 * (with sub-pixel area coverage), rounded rects, gradient fills, blurred box
 * shadows, blits and alpha-mask (glyph) drawing.  `fc_canvas_clip_rect`
 * intersects a per-canvas clip rectangle that every drawing call honours;
 * reset it with `fc_canvas_clip_reset`.  Path fill and stroking live in
 * fc_canvas_path.cp and share the helpers declared in fc_canvas_internal.hp.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "../include/fc_base.hp"
#include "fc_canvas_internal.hp"

/* ------------------------------------------------------------------ */
/* scalar + colour helpers                                            */
/* ------------------------------------------------------------------ */

float fc_unit_clamp(float v) {
    if (!(v > 0.0f))
        return 0.0f;
    if (v > 1.0f)
        return 1.0f;
    return v;
}

unsigned char fc_unit_byte(float v) {
    float s;
    if (!(v > 0.0f))
        return 0u;
    if (v >= 1.0f)
        return 255u;
    s = v * 255.0f + 0.5f;
    if (s <= 0.0f)
        return 0u;
    if (s >= 255.0f)
        return 255u;
    return (unsigned char)s;
}

/* Source-over blend of a straight-alpha colour into one pixel. */
void fc_pixel_blend(unsigned char *dst, float r, float g, float b, float a) {
    float sa, da, out_a, inv, keep;
    unsigned char nr, ng, nb, na;
    if (dst == (unsigned char *)0)
        return;
    if (!(a > 0.0f))
        return;
    if (a > 1.0f)
        a = 1.0f;
    if (a >= 1.0f) {
        dst[0] = fc_unit_byte(r);
        dst[1] = fc_unit_byte(g);
        dst[2] = fc_unit_byte(b);
        dst[3] = 255u;
        return;
    }
    sa = a;
    da = (float)dst[3] / 255.0f;
    out_a = sa + da * (1.0f - sa);
    if (!(out_a > 0.0f)) {
        dst[0] = 0u;
        dst[1] = 0u;
        dst[2] = 0u;
        dst[3] = 0u;
        return;
    }
    inv = 1.0f / out_a;
    keep = da * (1.0f - sa) * inv;
    nr = fc_unit_byte(r * sa * inv + ((float)dst[0] / 255.0f) * keep);
    ng = fc_unit_byte(g * sa * inv + ((float)dst[1] / 255.0f) * keep);
    nb = fc_unit_byte(b * sa * inv + ((float)dst[2] / 255.0f) * keep);
    na = fc_unit_byte(out_a);
    dst[0] = nr;
    dst[1] = ng;
    dst[2] = nb;
    dst[3] = na;
}

/* ------------------------------------------------------------------ */
/* clip state (frozen fc_canvas has no clip field, so keep a side table) */
/* ------------------------------------------------------------------ */

typedef struct fc_clip_entry {
    const fc_canvas *key;
    int active;
    fc_rect rect;
} fc_clip_entry;

static CPLUS_NULLABLE fc_clip_entry *g_clip_entries = (fc_clip_entry *)0;
static uint32_t g_clip_count = 0u;
static uint32_t g_clip_cap = 0u;

static CPLUS_NULLABLE fc_clip_entry *fc_clip_find(const fc_canvas *c, int create) {
    uint32_t i;
    fc_clip_entry *grown;
    uint32_t ncap;
    for (i = 0u; i < g_clip_count; i++) {
        if (g_clip_entries[i].key == c)
            return &g_clip_entries[i];
    }
    if (!create)
        return (fc_clip_entry *)0;
    if (g_clip_count == g_clip_cap) {
        ncap = g_clip_cap == 0u ? 8u : g_clip_cap * 2u;
        grown = (fc_clip_entry *)realloc(g_clip_entries, (size_t)ncap * sizeof(fc_clip_entry));
        if (grown == (fc_clip_entry *)0)
            return (fc_clip_entry *)0;
        g_clip_entries = grown;
        g_clip_cap = ncap;
    }
    grown = &g_clip_entries[g_clip_count++];
    grown->key = c;
    grown->active = 0;
    grown->rect.x = 0.0f;
    grown->rect.y = 0.0f;
    grown->rect.w = 0.0f;
    grown->rect.h = 0.0f;
    return grown;
}

static void fc_clip_forget(const fc_canvas *c) {
    uint32_t i;
    if (c == (const fc_canvas *)0)
        return;
    for (i = 0u; i < g_clip_count; i++) {
        if (g_clip_entries[i].key == c) {
            g_clip_entries[i] = g_clip_entries[g_clip_count - 1u];
            g_clip_count--;
            return;
        }
    }
}

int fc_canvas_effective_clip(const fc_canvas *c, int32_t *ox0, int32_t *oy0, int32_t *ox1, int32_t *oy1) {
    int32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    CPLUS_NULLABLE fc_clip_entry *e;
    if (c == (const fc_canvas *)0 || c->pixels == (unsigned char *)0)
        return 0;
    x1 = (int32_t)c->width;
    y1 = (int32_t)c->height;
    e = fc_clip_find(c, 0);
    if (e != (fc_clip_entry *)0 && e->active) {
        int32_t cx0 = (int32_t)ceilf(e->rect.x - 0.5f);
        int32_t cy0 = (int32_t)ceilf(e->rect.y - 0.5f);
        int32_t cx1 = (int32_t)floorf(e->rect.x + e->rect.w - 0.5f) + 1;
        int32_t cy1 = (int32_t)floorf(e->rect.y + e->rect.h - 0.5f) + 1;
        if (cx0 > x0) x0 = cx0;
        if (cy0 > y0) y0 = cy0;
        if (cx1 < x1) x1 = cx1;
        if (cy1 < y1) y1 = cy1;
    }
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > (int32_t)c->width) x1 = (int32_t)c->width;
    if (y1 > (int32_t)c->height) y1 = (int32_t)c->height;
    if (x0 > x1) x0 = x1;
    if (y0 > y1) y0 = y1;
    if (ox0 != (int32_t *)0) *ox0 = x0;
    if (oy0 != (int32_t *)0) *oy0 = y0;
    if (ox1 != (int32_t *)0) *ox1 = x1;
    if (oy1 != (int32_t *)0) *oy1 = y1;
    return (x1 > x0 && y1 > y0) ? 1 : 0;
}

void fc_canvas_clip_rect(fc_canvas *c, const fc_rect *r) {
    CPLUS_NULLABLE fc_clip_entry *e;
    fc_rect rx, inter;
    if (c == (fc_canvas *)0 || r == (const fc_rect *)0)
        return;
    rx = *r;
    if (rx.w < 0.0f) { rx.x += rx.w; rx.w = -rx.w; }
    if (rx.h < 0.0f) { rx.y += rx.h; rx.h = -rx.h; }
    e = fc_clip_find(c, 1);
    if (e == (fc_clip_entry *)0)
        return;
    if (!e->active) {
        e->active = 1;
        e->rect = rx;
        return;
    }
    if (fc_rect_intersect(&e->rect, &rx, &inter)) {
        e->rect = inter;
    } else {
        e->rect.x = 0.0f;
        e->rect.y = 0.0f;
        e->rect.w = 0.0f;
        e->rect.h = 0.0f;
    }
}

void fc_canvas_clip_reset(fc_canvas *c) {
    fc_clip_forget(c);
}

int fc_canvas_clip_get(const fc_canvas *c, fc_rect *out) {
    CPLUS_NULLABLE fc_clip_entry *e;
    if (out != (fc_rect *)0) {
        out->x = 0.0f;
        out->y = 0.0f;
        out->w = 0.0f;
        out->h = 0.0f;
    }
    if (c == (const fc_canvas *)0)
        return 0;
    e = fc_clip_find(c, 0);
    if (e == (fc_clip_entry *)0 || !e->active)
        return 0;
    if (out != (fc_rect *)0)
        *out = e->rect;
    return 1;
}

int fc_canvas_draw_pixel(fc_canvas *c, int32_t x, int32_t y, fc_color color, float coverage) {
    int32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    float a;
    unsigned char *px;
    if (c == (fc_canvas *)0 || c->pixels == (unsigned char *)0)
        return 0;
    if (x < 0 || y < 0 || (uint32_t)x >= c->width || (uint32_t)y >= c->height)
        return 0;
    if (!fc_canvas_effective_clip(c, &x0, &y0, &x1, &y1))
        return 0;
    if (x < x0 || x >= x1 || y < y0 || y >= y1)
        return 0;
    a = color.a * coverage;
    if (!(a > 0.0f))
        return 0;
    px = c->pixels + (size_t)y * (size_t)c->stride + (size_t)x * 4u;
    fc_pixel_blend(px, color.r, color.g, color.b, a);
    return 1;
}

/* ------------------------------------------------------------------ */
/* lifecycle                                                          */
/* ------------------------------------------------------------------ */

int fc_canvas_init(fc_canvas *c, uint32_t width, uint32_t height, fc_color background) {
    size_t total;
    unsigned char *buf;
    if (c == (fc_canvas *)0)
        return -1;
    c->width = 0u;
    c->height = 0u;
    c->stride = 0u;
    c->pixels = (unsigned char *)0;
    if (width == 0u || height == 0u || width > 65536u || height > 65536u)
        return -1;
    total = (size_t)width * (size_t)height * 4u;
    if (total / 4u / (size_t)width != (size_t)height)
        return -1;
    buf = (unsigned char *)malloc(total);
    if (buf == (unsigned char *)0)
        return -1;
    c->width = width;
    c->height = height;
    c->stride = width * 4u;
    c->pixels = buf;
    fc_clip_forget(c);
    fc_canvas_clear(c, background);
    return 0;
}

void fc_canvas_drop(fc_canvas *c) {
    if (c == (fc_canvas *)0)
        return;
    fc_clip_forget(c);
    if (c->pixels != (unsigned char *)0)
        free(c->pixels);
    c->pixels = (unsigned char *)0;
    c->width = 0u;
    c->height = 0u;
    c->stride = 0u;
}

void fc_canvas_clear(fc_canvas *c, fc_color color) {
    unsigned char r, g, b, a;
    uint32_t x, y;
    unsigned char *row;
    if (c == (fc_canvas *)0 || c->pixels == (unsigned char *)0)
        return;
    r = fc_unit_byte(color.r);
    g = fc_unit_byte(color.g);
    b = fc_unit_byte(color.b);
    a = fc_unit_byte(color.a);
    for (y = 0u; y < c->height; y++) {
        row = c->pixels + (size_t)y * (size_t)c->stride;
        for (x = 0u; x < c->width; x++) {
            row[x * 4u + 0u] = r;
            row[x * 4u + 1u] = g;
            row[x * 4u + 2u] = b;
            row[x * 4u + 3u] = a;
        }
    }
}

/* ------------------------------------------------------------------ */
/* rects                                                              */
/* ------------------------------------------------------------------ */

float fc_rect_coverage(float px, float py, float rx, float ry, float rw, float rh) {
    float cx, cy, ix0, ix1, iy0, iy1;
    if (!(rw > 0.0f) || !(rh > 0.0f))
        return 0.0f;
    ix0 = px > rx ? px : rx;
    ix1 = (px + 1.0f) < (rx + rw) ? (px + 1.0f) : (rx + rw);
    if (!(ix1 > ix0))
        return 0.0f;
    iy0 = py > ry ? py : ry;
    iy1 = (py + 1.0f) < (ry + rh) ? (py + 1.0f) : (ry + rh);
    if (!(iy1 > iy0))
        return 0.0f;
    cx = ix1 - ix0;
    cy = iy1 - iy0;
    return cx * cy;
}

static void fc_rect_bounds(float x, float y, float w, float h, float *ox, float *oy, float *ow, float *oh) {
    if (w < 0.0f) { x += w; w = -w; }
    if (h < 0.0f) { y += h; h = -h; }
    *ox = x;
    *oy = y;
    *ow = w;
    *oh = h;
}

void fc_canvas_fill_rect(fc_canvas *c, const fc_rect *r, fc_color color) {
    float x, y, w, h;
    int32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0, px, py, bx0, by0, bx1, by1;
    if (c == (fc_canvas *)0 || r == (const fc_rect *)0)
        return;
    if (!(color.a > 0.0f))
        return;
    x = r->x;
    y = r->y;
    w = r->w;
    h = r->h;
    if (x != x || y != y || w != w || h != h)
        return;
    fc_rect_bounds(x, y, w, h, &x, &y, &w, &h);
    if (!(w > 0.0f) || !(h > 0.0f))
        return;
    if (!fc_canvas_effective_clip(c, &x0, &y0, &x1, &y1))
        return;
    bx0 = (int32_t)floorf(x);
    by0 = (int32_t)floorf(y);
    bx1 = (int32_t)ceilf(x + w);
    by1 = (int32_t)ceilf(y + h);
    if (bx0 < x0) bx0 = x0;
    if (by0 < y0) by0 = y0;
    if (bx1 > x1) bx1 = x1;
    if (by1 > y1) by1 = y1;
    for (py = by0; py < by1; py++) {
        for (px = bx0; px < bx1; px++) {
            float cov = fc_rect_coverage((float)px, (float)py, x, y, w, h);
            if (cov > 0.0f)
                fc_canvas_draw_pixel(c, px, py, color, cov);
        }
    }
}

static int fc_rrect_inside(const fc_rect *r, float rad, float px, float py) {
    float rel_x, rel_y, dx, dy;
    if (px < r->x || py < r->y || px > r->x + r->w || py > r->y + r->h)
        return 0;
    rel_x = px - r->x;
    rel_y = py - r->y;
    if (rel_x < rad && rel_y < rad) {
        dx = rad - rel_x; dy = rad - rel_y;
        return (dx * dx + dy * dy) <= rad * rad;
    }
    if (rel_x > r->w - rad && rel_y < rad) {
        dx = rel_x - (r->w - rad); dy = rad - rel_y;
        return (dx * dx + dy * dy) <= rad * rad;
    }
    if (rel_x < rad && rel_y > r->h - rad) {
        dx = rad - rel_x; dy = rel_y - (r->h - rad);
        return (dx * dx + dy * dy) <= rad * rad;
    }
    if (rel_x > r->w - rad && rel_y > r->h - rad) {
        dx = rel_x - (r->w - rad); dy = rel_y - (r->h - rad);
        return (dx * dx + dy * dy) <= rad * rad;
    }
    return 1;
}

void fc_canvas_fill_round_rect(fc_canvas *c, const fc_rect *r, float radius, fc_color color) {
    fc_rect rr;
    float x, y, w, h, rad, min_dim;
    int32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0, px, py, bx0, by0, bx1, by1;
    if (c == (fc_canvas *)0 || r == (const fc_rect *)0)
        return;
    if (!(color.a > 0.0f))
        return;
    fc_rect_bounds(r->x, r->y, r->w, r->h, &x, &y, &w, &h);
    if (!(w > 0.0f) || !(h > 0.0f))
        return;
    rr.x = x; rr.y = y; rr.w = w; rr.h = h;
    if (!(radius > 0.0f)) {
        fc_canvas_fill_rect(c, &rr, color);
        return;
    }
    min_dim = w < h ? w : h;
    rad = radius > min_dim * 0.5f ? min_dim * 0.5f : radius;
    if (!fc_canvas_effective_clip(c, &x0, &y0, &x1, &y1))
        return;
    bx0 = (int32_t)floorf(x);
    by0 = (int32_t)floorf(y);
    bx1 = (int32_t)ceilf(x + w);
    by1 = (int32_t)ceilf(y + h);
    if (bx0 < x0) bx0 = x0;
    if (by0 < y0) by0 = y0;
    if (bx1 > x1) bx1 = x1;
    if (by1 > y1) by1 = y1;
    for (py = by0; py < by1; py++) {
        for (px = bx0; px < bx1; px++) {
            float cov;
            int interior_x = ((float)px + 1.0f > x + rad) && ((float)px < x + w - rad);
            int interior_y = ((float)py + 1.0f > y + rad) && ((float)py < y + h - rad);
            if (interior_x || interior_y) {
                cov = fc_rect_coverage((float)px, (float)py, x, y, w, h);
            } else {
                int sy, sx, hits = 0;
                for (sy = 0; sy < 4; sy++) {
                    for (sx = 0; sx < 4; sx++) {
                        float fx = (float)px + ((float)sx + 0.5f) * 0.25f;
                        float fy = (float)py + ((float)sy + 0.5f) * 0.25f;
                        if (fc_rrect_inside(&rr, rad, fx, fy))
                            hits++;
                    }
                }
                cov = (float)hits / 16.0f;
            }
            if (cov > 0.0f)
                fc_canvas_draw_pixel(c, px, py, color, cov);
        }
    }
}

void fc_canvas_stroke_rect(fc_canvas *c, const fc_rect *r, float thickness, fc_color color) {
    float x, y, w, h, t;
    int32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0, px, py, bx0, by0, bx1, by1;
    if (c == (fc_canvas *)0 || r == (const fc_rect *)0)
        return;
    if (!(thickness > 0.0f) || !(color.a > 0.0f))
        return;
    fc_rect_bounds(r->x, r->y, r->w, r->h, &x, &y, &w, &h);
    if (!(w > 0.0f) || !(h > 0.0f))
        return;
    t = thickness;
    if (t > w * 0.5f) t = w * 0.5f;
    if (t > h * 0.5f) t = h * 0.5f;
    if (!fc_canvas_effective_clip(c, &x0, &y0, &x1, &y1))
        return;
    bx0 = (int32_t)floorf(x);
    by0 = (int32_t)floorf(y);
    bx1 = (int32_t)ceilf(x + w);
    by1 = (int32_t)ceilf(y + h);
    if (bx0 < x0) bx0 = x0;
    if (by0 < y0) by0 = y0;
    if (bx1 > x1) bx1 = x1;
    if (by1 > y1) by1 = y1;
    for (py = by0; py < by1; py++) {
        for (px = bx0; px < bx1; px++) {
            float outer = fc_rect_coverage((float)px, (float)py, x, y, w, h);
            float inner = 0.0f;
            float cov;
            if (outer <= 0.0f)
                continue;
            if (w - 2.0f * t > 0.0f && h - 2.0f * t > 0.0f)
                inner = fc_rect_coverage((float)px, (float)py, x + t, y + t, w - 2.0f * t, h - 2.0f * t);
            cov = outer - inner;
            if (cov > 0.0f)
                fc_canvas_draw_pixel(c, px, py, color, cov);
        }
    }
}

void fc_canvas_blend_rect(fc_canvas *c, const fc_rect *r, fc_color color, float alpha) {
    fc_color c2;
    if (c == (fc_canvas *)0 || r == (const fc_rect *)0)
        return;
    if (!(alpha > 0.0f))
        return;
    if (alpha > 1.0f)
        alpha = 1.0f;
    c2 = color;
    c2.a = color.a * alpha;
    fc_canvas_fill_rect(c, r, c2);
}

/* ------------------------------------------------------------------ */
/* gradients                                                          */
/* ------------------------------------------------------------------ */

static fc_color fc_color_lerp(fc_color a, fc_color b, float t) {
    fc_color out;
    out.r = a.r + (b.r - a.r) * t;
    out.g = a.g + (b.g - a.g) * t;
    out.b = a.b + (b.b - a.b) * t;
    out.a = a.a + (b.a - a.a) * t;
    return out;
}

static fc_color fc_gradient_eval(const fc_gradient_stop *sorted, uint32_t n, float t) {
    uint32_t i;
    if (n == 0u) {
        fc_color z; z.r = 0.0f; z.g = 0.0f; z.b = 0.0f; z.a = 0.0f;
        return z;
    }
    if (t <= sorted[0].t)
        return sorted[0].color;
    for (i = 0u; i + 1u < n; i++) {
        if (t <= sorted[i + 1u].t) {
            float span = sorted[i + 1u].t - sorted[i].t;
            float lt = span > 0.0f ? (t - sorted[i].t) / span : 0.0f;
            return fc_color_lerp(sorted[i].color, sorted[i + 1u].color, lt);
        }
    }
    return sorted[n - 1u].color;
}

static fc_gradient_stop *fc_gradient_sort(const fc_gradient_stop *stops, uint32_t stop_count) {
    fc_gradient_stop *copy;
    uint32_t i, j;
    if (stops == (const fc_gradient_stop *)0 || stop_count == 0u)
        return (fc_gradient_stop *)0;
    copy = (fc_gradient_stop *)malloc((size_t)stop_count * sizeof(fc_gradient_stop));
    if (copy == (fc_gradient_stop *)0)
        return (fc_gradient_stop *)0;
    memcpy(copy, stops, (size_t)stop_count * sizeof(fc_gradient_stop));
    for (i = 1u; i < stop_count; i++) {
        fc_gradient_stop key = copy[i];
        j = i;
        while (j > 0u && copy[j - 1u].t > key.t) {
            copy[j] = copy[j - 1u];
            j--;
        }
        copy[j] = key;
    }
    return copy;
}

fc_color fc_gradient_sample_linear(const fc_rect *r, const fc_gradient_stop *sorted, uint32_t stop_count,
                                   float angle_deg, float px, float py) {
    float rad, dx, dy, len, proj, t;
    if (r == (const fc_rect *)0 || sorted == (const fc_gradient_stop *)0 || stop_count == 0u) {
        fc_color z; z.r = 0.0f; z.g = 0.0f; z.b = 0.0f; z.a = 0.0f;
        return z;
    }
    rad = (angle_deg - 90.0f) * 0.017453292519943295f;
    dx = cosf(rad);
    dy = sinf(rad);
    len = fabsf(r->w * dx) + fabsf(r->h * dy);
    if (!(len > 1e-6f))
        len = 1.0f;
    proj = ((px - r->x) * dx + (py - r->y) * dy) / len;
    t = proj < 0.0f ? 0.0f : (proj > 1.0f ? 1.0f : proj);
    return fc_gradient_eval(sorted, stop_count, t);
}

fc_color fc_gradient_sample_radial(const fc_rect *r, const fc_gradient_stop *sorted, uint32_t stop_count,
                                   float px, float py) {
    float cx, cy, rx, ry, radius, dx, dy, dist, t;
    if (r == (const fc_rect *)0 || sorted == (const fc_gradient_stop *)0 || stop_count == 0u) {
        fc_color z; z.r = 0.0f; z.g = 0.0f; z.b = 0.0f; z.a = 0.0f;
        return z;
    }
    rx = r->w * 0.5f;
    ry = r->h * 0.5f;
    cx = r->x + rx;
    cy = r->y + ry;
    radius = sqrtf(rx * rx + ry * ry);
    if (!(radius > 1e-6f))
        radius = 1.0f;
    dx = px - cx;
    dy = py - cy;
    dist = sqrtf(dx * dx + dy * dy);
    t = dist / radius;
    if (t > 1.0f) t = 1.0f;
    return fc_gradient_eval(sorted, stop_count, t);
}

void fc_canvas_fill_linear_gradient(fc_canvas *c, const fc_rect *r,
                                    const fc_gradient_stop *stops, uint32_t stop_count,
                                    float angle_deg) {
    fc_gradient_stop *sorted;
    fc_rect rr;
    float x, y, w, h;
    int32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0, px, py, bx0, by0, bx1, by1;
    if (c == (fc_canvas *)0 || r == (const fc_rect *)0 || stops == (const fc_gradient_stop *)0 || stop_count == 0u)
        return;
    fc_rect_bounds(r->x, r->y, r->w, r->h, &x, &y, &w, &h);
    if (!(w > 0.0f) || !(h > 0.0f))
        return;
    rr.x = x; rr.y = y; rr.w = w; rr.h = h;
    sorted = fc_gradient_sort(stops, stop_count);
    if (sorted == (fc_gradient_stop *)0)
        return;
    if (!fc_canvas_effective_clip(c, &x0, &y0, &x1, &y1)) {
        free(sorted);
        return;
    }
    bx0 = (int32_t)floorf(x);
    by0 = (int32_t)floorf(y);
    bx1 = (int32_t)ceilf(x + w);
    by1 = (int32_t)ceilf(y + h);
    if (bx0 < x0) bx0 = x0;
    if (by0 < y0) by0 = y0;
    if (bx1 > x1) bx1 = x1;
    if (by1 > y1) by1 = y1;
    for (py = by0; py < by1; py++) {
        for (px = bx0; px < bx1; px++) {
            float cov = fc_rect_coverage((float)px, (float)py, x, y, w, h);
            fc_color col;
            if (!(cov > 0.0f))
                continue;
            col = fc_gradient_sample_linear(&rr, sorted, stop_count, angle_deg, (float)px + 0.5f, (float)py + 0.5f);
            fc_canvas_draw_pixel(c, px, py, col, cov);
        }
    }
    free(sorted);
}

void fc_canvas_fill_radial_gradient(fc_canvas *c, const fc_rect *r,
                                    const fc_gradient_stop *stops, uint32_t stop_count) {
    fc_gradient_stop *sorted;
    fc_rect rr;
    float x, y, w, h;
    int32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0, px, py, bx0, by0, bx1, by1;
    if (c == (fc_canvas *)0 || r == (const fc_rect *)0 || stops == (const fc_gradient_stop *)0 || stop_count == 0u)
        return;
    fc_rect_bounds(r->x, r->y, r->w, r->h, &x, &y, &w, &h);
    if (!(w > 0.0f) || !(h > 0.0f))
        return;
    rr.x = x; rr.y = y; rr.w = w; rr.h = h;
    sorted = fc_gradient_sort(stops, stop_count);
    if (sorted == (fc_gradient_stop *)0)
        return;
    if (!fc_canvas_effective_clip(c, &x0, &y0, &x1, &y1)) {
        free(sorted);
        return;
    }
    bx0 = (int32_t)floorf(x);
    by0 = (int32_t)floorf(y);
    bx1 = (int32_t)ceilf(x + w);
    by1 = (int32_t)ceilf(y + h);
    if (bx0 < x0) bx0 = x0;
    if (by0 < y0) by0 = y0;
    if (bx1 > x1) bx1 = x1;
    if (by1 > y1) by1 = y1;
    for (py = by0; py < by1; py++) {
        for (px = bx0; px < bx1; px++) {
            float cov = fc_rect_coverage((float)px, (float)py, x, y, w, h);
            fc_color col;
            if (!(cov > 0.0f))
                continue;
            col = fc_gradient_sample_radial(&rr, sorted, stop_count, (float)px + 0.5f, (float)py + 0.5f);
            fc_canvas_draw_pixel(c, px, py, col, cov);
        }
    }
    free(sorted);
}

/* ------------------------------------------------------------------ */
/* blurred box shadow                                                 */
/* ------------------------------------------------------------------ */

static void fc_box_blur_row(float *src, float *dst, int32_t w, int32_t h, int32_t r) {
    int32_t y, x;
    size_t base;
    int32_t span = 2 * r + 1;
    for (y = 0; y < h; y++) {
        float sum = 0.0f;
        base = (size_t)y * (size_t)w;
        for (x = -r; x <= r; x++) {
            int32_t sx = x < 0 ? 0 : (x >= w ? w - 1 : x);
            sum += src[base + (size_t)sx];
        }
        for (x = 0; x < w; x++) {
            int32_t add_x = x + r + 1;
            int32_t sub_x = x - r;
            dst[base + (size_t)x] = sum / (float)span;
            if (add_x >= w) add_x = w - 1;
            if (sub_x < 0) sub_x = 0;
            sum += src[base + (size_t)add_x] - src[base + (size_t)sub_x];
        }
    }
}

static void fc_box_blur_col(float *src, float *dst, int32_t w, int32_t h, int32_t r) {
    int32_t x, y;
    int32_t span = 2 * r + 1;
    for (x = 0; x < w; x++) {
        float sum = 0.0f;
        for (y = -r; y <= r; y++) {
            int32_t sy = y < 0 ? 0 : (y >= h ? h - 1 : y);
            sum += src[(size_t)sy * (size_t)w + (size_t)x];
        }
        for (y = 0; y < h; y++) {
            int32_t add_y = y + r + 1;
            int32_t sub_y = y - r;
            dst[(size_t)y * (size_t)w + (size_t)x] = sum / (float)span;
            if (add_y >= h) add_y = h - 1;
            if (sub_y < 0) sub_y = 0;
            sum += src[(size_t)add_y * (size_t)w + (size_t)x] - src[(size_t)sub_y * (size_t)w + (size_t)x];
        }
    }
}

void fc_canvas_fill_shadow(fc_canvas *c, const fc_rect *r, float dx, float dy,
                           float blur, fc_color color) {
    float x, y, w, h, bx, by, bw, bh;
    int32_t cx0 = 0, cy0 = 0, cx1 = 0, cy1 = 0;
    int32_t gx0, gy0, gx1, gy1, gw, gh, px, py;
    int32_t rad, pad, pass;
    float *mask, *tmp;
    fc_rect shifted;
    if (c == (fc_canvas *)0 || r == (const fc_rect *)0)
        return;
    if (!(color.a > 0.0f))
        return;
    fc_rect_bounds(r->x + dx, r->y + dy, r->w, r->h, &x, &y, &w, &h);
    if (!(w > 0.0f) || !(h > 0.0f))
        return;
    if (!(blur > 0.5f)) {
        shifted.x = x; shifted.y = y; shifted.w = w; shifted.h = h;
        fc_canvas_fill_rect(c, &shifted, color);
        return;
    }
    if (!fc_canvas_effective_clip(c, &cx0, &cy0, &cx1, &cy1))
        return;
    rad = (int32_t)(blur * 0.5f + 0.5f);
    if (rad < 1) rad = 1;
    if (rad > 256) rad = 256;
    pad = rad * 3 + 1;
    bx = x - (float)pad;
    by = y - (float)pad;
    bw = w + (float)pad * 2.0f;
    bh = h + (float)pad * 2.0f;
    gx0 = (int32_t)floorf(bx);
    gy0 = (int32_t)floorf(by);
    gx1 = (int32_t)ceilf(bx + bw);
    gy1 = (int32_t)ceilf(by + bh);
    if (gx0 < cx0) gx0 = cx0;
    if (gy0 < cy0) gy0 = cy0;
    if (gx1 > cx1) gx1 = cx1;
    if (gy1 > cy1) gy1 = cy1;
    if (gx1 <= gx0 || gy1 <= gy0)
        return;
    gw = gx1 - gx0;
    gh = gy1 - gy0;
    mask = (float *)calloc((size_t)gw * (size_t)gh, sizeof(float));
    tmp = (float *)calloc((size_t)gw * (size_t)gh, sizeof(float));
    if (mask != (float *)0 && tmp != (float *)0) {
        for (py = gy0; py < gy1; py++) {
            for (px = gx0; px < gx1; px++) {
                float cov = fc_rect_coverage((float)px, (float)py, x, y, w, h);
                mask[(size_t)(py - gy0) * (size_t)gw + (size_t)(px - gx0)] = cov;
            }
        }
        for (pass = 0; pass < 3; pass++) {
            fc_box_blur_row(mask, tmp, gw, gh, rad);
            fc_box_blur_col(tmp, mask, gw, gh, rad);
        }
        for (py = gy0; py < gy1; py++) {
            for (px = gx0; px < gx1; px++) {
                float cov = mask[(size_t)(py - gy0) * (size_t)gw + (size_t)(px - gx0)];
                if (cov > 0.0f)
                    fc_canvas_draw_pixel(c, px, py, color, cov > 1.0f ? 1.0f : cov);
            }
        }
    }
    if (mask != (float *)0) free(mask);
    if (tmp != (float *)0) free(tmp);
}

/* ------------------------------------------------------------------ */
/* blits and masks                                                    */
/* ------------------------------------------------------------------ */

void fc_canvas_blit(fc_canvas *dst, const fc_canvas *src, int32_t dx, int32_t dy, float alpha) {
    CPLUS_NULLABLE unsigned char *copy = NULL;
    const unsigned char *spx;
    int32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0, sx, sy;
    uint32_t sw, sh;
    if (dst == (fc_canvas *)0 || src == (const fc_canvas *)0)
        return;
    if (dst->pixels == (unsigned char *)0 || src->pixels == (unsigned char *)0)
        return;
    if (!(alpha > 0.0f))
        return;
    if (alpha > 1.0f)
        alpha = 1.0f;
    if (!fc_canvas_effective_clip(dst, &x0, &y0, &x1, &y1))
        return;
    sw = src->width;
    sh = src->height;
    if (sw == 0u || sh == 0u)
        return;
    spx = src->pixels;
    if (dst->pixels == src->pixels) {
        copy = (unsigned char *)malloc((size_t)sh * (size_t)src->stride);
        if (copy == (unsigned char *)0)
            return;
        memcpy(copy, src->pixels, (size_t)sh * (size_t)src->stride);
        spx = copy;
    }
    for (sy = 0; sy < (int32_t)sh; sy++) {
        int32_t ty = dy + sy;
        const unsigned char *row;
        if (ty < y0 || ty >= y1)
            continue;
        row = spx + (size_t)sy * (size_t)src->stride;
        for (sx = 0; sx < (int32_t)sw; sx++) {
            int32_t tx = dx + sx;
            const unsigned char *p;
            float a;
            if (tx < x0 || tx >= x1)
                continue;
            p = row + (size_t)sx * 4u;
            a = ((float)p[3] / 255.0f) * alpha;
            if (!(a > 0.0f))
                continue;
            fc_pixel_blend(dst->pixels + (size_t)ty * (size_t)dst->stride + (size_t)tx * 4u,
                           (float)p[0] / 255.0f, (float)p[1] / 255.0f, (float)p[2] / 255.0f, a);
        }
    }
    if (copy != (unsigned char *)0)
        free(copy);
}

void fc_canvas_draw_alpha(fc_canvas *c, int32_t x, int32_t y, uint32_t w, uint32_t h,
                          const unsigned char *alpha, fc_color color) {
    uint32_t mx, my;
    if (c == (fc_canvas *)0 || alpha == (const unsigned char *)0)
        return;
    if (!(color.a > 0.0f))
        return;
    for (my = 0u; my < h; my++) {
        for (mx = 0u; mx < w; mx++) {
            unsigned char m = alpha[(size_t)my * (size_t)w + (size_t)mx];
            float cov;
            if (m == 0u)
                continue;
            cov = (float)m / 255.0f;
            fc_canvas_draw_pixel(c, x + (int32_t)mx, y + (int32_t)my, color, cov);
        }
    }
}

static void fc_sample_rgba(const fc_canvas *src, int32_t sx, int32_t sy, float out[4]) {
    int32_t cx = sx < 0 ? 0 : (sx >= (int32_t)src->width ? (int32_t)src->width - 1 : sx);
    int32_t cy = sy < 0 ? 0 : (sy >= (int32_t)src->height ? (int32_t)src->height - 1 : sy);
    const unsigned char *p = src->pixels + (size_t)cy * (size_t)src->stride + (size_t)cx * 4u;
    out[0] = (float)p[0] / 255.0f;
    out[1] = (float)p[1] / 255.0f;
    out[2] = (float)p[2] / 255.0f;
    out[3] = (float)p[3] / 255.0f;
}

void fc_canvas_blit_scaled(fc_canvas *dst, const fc_canvas *src, const fc_rect *dst_rect,
                           float alpha, int smooth) {
    float x, y, w, h;
    int32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0, px, py, bx0, by0, bx1, by1;
    if (dst == (fc_canvas *)0 || src == (const fc_canvas *)0 || dst_rect == (const fc_rect *)0)
        return;
    if (dst->pixels == (unsigned char *)0 || src->pixels == (unsigned char *)0)
        return;
    if (src->width == 0u || src->height == 0u)
        return;
    if (!(alpha > 0.0f))
        return;
    if (alpha > 1.0f)
        alpha = 1.0f;
    fc_rect_bounds(dst_rect->x, dst_rect->y, dst_rect->w, dst_rect->h, &x, &y, &w, &h);
    if (!(w > 0.0f) || !(h > 0.0f))
        return;
    if (!fc_canvas_effective_clip(dst, &x0, &y0, &x1, &y1))
        return;
    bx0 = (int32_t)floorf(x);
    by0 = (int32_t)floorf(y);
    bx1 = (int32_t)ceilf(x + w);
    by1 = (int32_t)ceilf(y + h);
    if (bx0 < x0) bx0 = x0;
    if (by0 < y0) by0 = y0;
    if (bx1 > x1) bx1 = x1;
    if (by1 > y1) by1 = y1;
    for (py = by0; py < by1; py++) {
        for (px = bx0; px < bx1; px++) {
            float cov = fc_rect_coverage((float)px, (float)py, x, y, w, h);
            float u, v;
            fc_color col;
            if (!(cov > 0.0f))
                continue;
            u = (((float)px + 0.5f) - x) / w * (float)src->width;
            v = (((float)py + 0.5f) - y) / h * (float)src->height;
            if (smooth) {
                float fu = u - 0.5f;
                float fv = v - 0.5f;
                int32_t u0 = (int32_t)floorf(fu);
                int32_t v0 = (int32_t)floorf(fv);
                float tx = fu - (float)u0;
                float ty = fv - (float)v0;
                float p00[4], p10[4], p01[4], p11[4], acc[4];
                int k;
                if (tx < 0.0f) tx = 0.0f;
                if (ty < 0.0f) ty = 0.0f;
                fc_sample_rgba(src, u0, v0, p00);
                fc_sample_rgba(src, u0 + 1, v0, p10);
                fc_sample_rgba(src, u0, v0 + 1, p01);
                fc_sample_rgba(src, u0 + 1, v0 + 1, p11);
                for (k = 0; k < 4; k++) {
                    float top = p00[k] * (1.0f - tx) + p10[k] * tx;
                    float bot = p01[k] * (1.0f - tx) + p11[k] * tx;
                    acc[k] = top * (1.0f - ty) + bot * ty;
                }
                col.r = acc[0];
                col.g = acc[1];
                col.b = acc[2];
                col.a = acc[3];
            } else {
                float s[4];
                int32_t su = (int32_t)floorf(u);
                int32_t sv = (int32_t)floorf(v);
                fc_sample_rgba(src, su, sv, s);
                col.r = s[0];
                col.g = s[1];
                col.b = s[2];
                col.a = s[3];
            }
            col.a *= alpha;
            if (col.a > 0.0f)
                fc_canvas_draw_pixel(dst, px, py, col, cov);
        }
    }
}

/* ------------------------------------------------------------------ */
/* selftest                                                           */
/* ------------------------------------------------------------------ */

static int fc_canvas_check(const char *name, int ok) {
    fprintf(stderr, "fc_canvas: %-36s %s\n", name, ok ? "ok" : "FAIL");
    return ok ? 0 : 1;
}

static int fc_pixel_eq(const fc_canvas *c, uint32_t x, uint32_t y, unsigned r, unsigned g, unsigned b, unsigned a, int tol) {
    const unsigned char *p;
    if (c == (const fc_canvas *)0 || c->pixels == (unsigned char *)0 || x >= c->width || y >= c->height)
        return 0;
    p = c->pixels + (size_t)y * (size_t)c->stride + (size_t)x * 4u;
    if ((int)p[0] < (int)r - tol || (int)p[0] > (int)r + tol) return 0;
    if ((int)p[1] < (int)g - tol || (int)p[1] > (int)g + tol) return 0;
    if ((int)p[2] < (int)b - tol || (int)p[2] > (int)b + tol) return 0;
    if ((int)p[3] < (int)a - tol || (int)p[3] > (int)a + tol) return 0;
    return 1;
}

int fc_canvas_selftest(void) {
    int fails = 0;
    fc_canvas c, s, d;
    fc_color white, black, red, half;
    fc_rect r;
    fc_gradient_stop stops[2];
    fc_path path;
    unsigned char mask[4];

    white.r = 1.0f; white.g = 1.0f; white.b = 1.0f; white.a = 1.0f;
    black.r = 0.0f; black.g = 0.0f; black.b = 0.0f; black.a = 1.0f;
    red.r = 1.0f; red.g = 0.0f; red.b = 0.0f; red.a = 1.0f;
    half = black; half.a = 0.5f;

    fails += fc_canvas_check("init", fc_canvas_init(&c, 16u, 16u, white) == 0 && c.stride == 64u);
    fails += fc_canvas_check("init rejects zero size", fc_canvas_init(&s, 0u, 4u, white) != 0);
    r = fc_rect_make(2.0f, 3.0f, 4.0f, 5.0f);
    fc_canvas_fill_rect(&c, &r, black);
    fails += fc_canvas_check("fill_rect inside/outside", fc_pixel_eq(&c, 2u, 3u, 0, 0, 0, 255, 0) && fc_pixel_eq(&c, 1u, 3u, 255, 255, 255, 255, 0) && fc_pixel_eq(&c, 5u, 7u, 0, 0, 0, 255, 0) && fc_pixel_eq(&c, 6u, 8u, 255, 255, 255, 255, 0));
    fc_canvas_clear(&c, white);
    r = fc_rect_make(0.0f, 0.0f, 4.0f, 4.0f);
    fc_canvas_fill_rect(&c, &r, half);
    fails += fc_canvas_check("alpha blend 50%", fc_pixel_eq(&c, 1u, 1u, 128, 128, 128, 255, 1));
    r = fc_rect_make(0.0f, 0.0f, 8.0f, 8.0f);
    fc_canvas_fill_rect(&c, &r, red);
    r = fc_rect_make(0.0f, 0.0f, 4.0f, 4.0f);
    fc_canvas_blend_rect(&c, &r, white, 0.5f);
    fails += fc_canvas_check("blend_rect 50% white over red", fc_pixel_eq(&c, 0u, 0u, 255, 128, 128, 255, 1));

    fc_canvas_clear(&c, white);
    r = fc_rect_make(2.0f, 2.0f, 12.0f, 12.0f);
    fc_canvas_fill_round_rect(&c, &r, 4.0f, black);
    fails += fc_canvas_check("round_rect center vs corner", fc_pixel_eq(&c, 8u, 8u, 0, 0, 0, 255, 0) && fc_pixel_eq(&c, 2u, 2u, 255, 255, 255, 255, 0));

    fc_canvas_clear(&c, white);
    r = fc_rect_make(2.0f, 2.0f, 10.0f, 10.0f);
    fc_canvas_stroke_rect(&c, &r, 2.0f, black);
    fails += fc_canvas_check("stroke_rect border vs interior", fc_pixel_eq(&c, 2u, 2u, 0, 0, 0, 255, 0) && fc_pixel_eq(&c, 7u, 7u, 255, 255, 255, 255, 0) && fc_pixel_eq(&c, 11u, 6u, 0, 0, 0, 255, 0));

    fc_canvas_clear(&c, white);
    stops[0].t = 0.0f; stops[0].color = black;
    stops[1].t = 1.0f; stops[1].color = white;
    r = fc_rect_make(0.0f, 0.0f, 16.0f, 16.0f);
    fc_canvas_fill_linear_gradient(&c, &r, stops, 2u, 180.0f);
    {
        const unsigned char *top = c.pixels;
        const unsigned char *bot = c.pixels + (size_t)15u * (size_t)c.stride;
        fails += fc_canvas_check("linear gradient 180deg", top[0] < 32u && bot[0] > 223u);
    }
    fc_canvas_clear(&c, white);
    r = fc_rect_make(0.0f, 0.0f, 16.0f, 16.0f);
    fc_canvas_fill_linear_gradient(&c, &r, stops, 2u, 90.0f);
    fails += fc_canvas_check("linear gradient 90deg", c.pixels[0] < 32u && c.pixels[(size_t)15u * 4u] > 223u);

    fc_canvas_clear(&c, white);
    stops[0].color = red;
    stops[1].color = black;
    r = fc_rect_make(0.0f, 0.0f, 16.0f, 16.0f);
    fc_canvas_fill_radial_gradient(&c, &r, stops, 2u);
    fails += fc_canvas_check("radial gradient center vs corner", fc_pixel_eq(&c, 7u, 7u, 239, 0, 0, 255, 4) && fc_pixel_eq(&c, 0u, 0u, 16, 0, 0, 255, 5));

    fc_canvas_clear(&c, white);
    r = fc_rect_make(4.0f, 4.0f, 6.0f, 6.0f);
    fc_canvas_fill_shadow(&c, &r, 0.0f, 0.0f, 6.0f, half);
    {
        const unsigned char *pc = c.pixels + (size_t)7u * (size_t)c.stride + (size_t)7u * 4u;
        const unsigned char *pe = c.pixels + (size_t)7u * (size_t)c.stride + (size_t)2u * 4u;
        fails += fc_canvas_check("shadow blur gradient", pc[0] < pe[0] && pe[0] < 255u && pe[3] == 255u);
        fails += fc_canvas_check("shadow edge soft", pe[0] > 128u && pe[0] < 255u);
    }

    fc_canvas_init(&s, 2u, 2u, red);
    fc_canvas_init(&d, 4u, 4u, white);
    fc_canvas_blit(&d, &s, 1, 1, 1.0f);
    fails += fc_canvas_check("blit positions", fc_pixel_eq(&d, 1u, 1u, 255, 0, 0, 255, 0) && fc_pixel_eq(&d, 0u, 0u, 255, 255, 255, 255, 0));
    fc_canvas_clear(&d, white);
    r = fc_rect_make(0.0f, 0.0f, 4.0f, 4.0f);
    fc_canvas_blit_scaled(&d, &s, &r, 1.0f, 0);
    fails += fc_canvas_check("blit_scaled fills dst", fc_pixel_eq(&d, 0u, 0u, 255, 0, 0, 255, 0) && fc_pixel_eq(&d, 3u, 3u, 255, 0, 0, 255, 0));
    fc_canvas_drop(&s);

    fc_canvas_clear(&c, white);
    mask[0] = 0u; mask[1] = 255u; mask[2] = 255u; mask[3] = 0u;
    fc_canvas_draw_alpha(&c, 0, 0, 2u, 2u, mask, black);
    fails += fc_canvas_check("draw_alpha mask", fc_pixel_eq(&c, 1u, 0u, 0, 0, 0, 255, 0) && fc_pixel_eq(&c, 0u, 0u, 255, 255, 255, 255, 0) && fc_pixel_eq(&c, 1u, 1u, 255, 255, 255, 255, 0));

    fc_canvas_clear(&c, white);
    r = fc_rect_make(0.0f, 0.0f, 8.0f, 16.0f);
    fc_canvas_clip_rect(&c, &r);
    r = fc_rect_make(0.0f, 0.0f, 16.0f, 16.0f);
    fc_canvas_fill_rect(&c, &r, black);
    fails += fc_canvas_check("clip_rect limits draw", fc_pixel_eq(&c, 7u, 0u, 0, 0, 0, 255, 0) && fc_pixel_eq(&c, 8u, 0u, 255, 255, 255, 255, 0));
    fc_canvas_clip_reset(&c);
    fc_canvas_fill_rect(&c, &r, black);
    fails += fc_canvas_check("clip_reset restores", fc_pixel_eq(&c, 12u, 0u, 0, 0, 0, 255, 0));
    fc_canvas_drop(&c);

    /* path fill: nonzero vs even-odd donut. */
    fc_canvas_init(&c, 16u, 16u, white);
    fc_path_init(&path);
    r = fc_rect_make(2.0f, 2.0f, 12.0f, 12.0f);
    fc_path_rect(&path, &r);
    r = fc_rect_make(6.0f, 6.0f, 4.0f, 4.0f);
    fc_path_rect(&path, &r);
    fc_canvas_fill_path(&c, &path, black, FC_FILL_NONZERO);
    fails += fc_canvas_check("path nonzero fills hole", fc_pixel_eq(&c, 7u, 7u, 0, 0, 0, 255, 0) && fc_pixel_eq(&c, 1u, 1u, 255, 255, 255, 255, 0));
    fc_canvas_clear(&c, white);
    fc_canvas_fill_path(&c, &path, black, FC_FILL_EVENODD);
    fails += fc_canvas_check("path evenodd leaves hole", fc_pixel_eq(&c, 7u, 7u, 255, 255, 255, 255, 0) && fc_pixel_eq(&c, 3u, 3u, 0, 0, 0, 255, 0));
    fc_path_drop(&path);

    /* stroked polyline: miter corner and round cap. */
    fc_canvas_clear(&c, white);
    fc_path_init(&path);
    fc_path_move_to(&path, 4.0f, 4.0f);
    fc_path_line_to(&path, 12.0f, 4.0f);
    fc_path_line_to(&path, 12.0f, 12.0f);
    fc_canvas_stroke_path(&c, &path, 4.0f, black, FC_CAP_BUTT, FC_JOIN_MITER);
    fails += fc_canvas_check("stroke horizontal + vertical", fc_pixel_eq(&c, 6u, 4u, 0, 0, 0, 255, 0) && fc_pixel_eq(&c, 12u, 8u, 0, 0, 0, 255, 0) && fc_pixel_eq(&c, 12u, 10u, 0, 0, 0, 255, 0));
    fails += fc_canvas_check("stroke butt cap stays inside", fc_pixel_eq(&c, 1u, 4u, 255, 255, 255, 255, 0) && fc_pixel_eq(&c, 12u, 12u, 255, 255, 255, 255, 0));
    fc_path_drop(&path);

    fc_canvas_clear(&c, white);
    fc_path_init(&path);
    fc_path_move_to(&path, 6.0f, 8.0f);
    fc_path_line_to(&path, 10.0f, 8.0f);
    fc_canvas_stroke_path(&c, &path, 4.0f, black, FC_CAP_ROUND, FC_JOIN_MITER);
    fails += fc_canvas_check("stroke round cap extends", fc_pixel_eq(&c, 5u, 8u, 0, 0, 0, 255, 0) && fc_pixel_eq(&c, 3u, 8u, 255, 255, 255, 255, 0));
    fc_path_drop(&path);

    fc_canvas_clear(&c, white);
    fc_path_init(&path);
    fc_path_move_to(&path, 4.0f, 8.0f);
    fc_path_line_to(&path, 12.0f, 8.0f);
    fc_canvas_stroke_path(&c, &path, 4.0f, black, FC_CAP_SQUARE, FC_JOIN_MITER);
    fails += fc_canvas_check("stroke square cap extends", fc_pixel_eq(&c, 2u, 8u, 0, 0, 0, 255, 0) && fc_pixel_eq(&c, 1u, 8u, 255, 255, 255, 255, 0));
    fc_path_drop(&path);

    fc_canvas_drop(&c);
    fc_canvas_drop(&d);
    fprintf(stderr, "fc_canvas: %s (%d failure%s)\n", fails == 0 ? "PASS" : "FAIL", fails, fails == 1 ? "" : "s");
    return fails == 0 ? 0 : 1;
}
