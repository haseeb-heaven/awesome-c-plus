/* fc_svg_render.cp — rasterize an SVG document onto an fc_canvas.
 *
 * Shapes: rect (rounded corners), circle, ellipse, line, polyline,
 * polygon, path (M/L/H/V/C/S/Q/T/A/Z), text (box fallback), groups and
 * <use> (resolved at parse time).  Fills and strokes support straight
 * alpha, linear and radial gradients (gradientUnits userSpaceOnUse and
 * objectBoundingBox), full affine transforms with accumulated matrices, and
 * viewBox scaling through the viewport rectangle passed to fc_svg_render.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include "../include/fc_svg.hp"
#include "fc_svg_internal.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* ------------------------------------------------------------------ */
/* pixel helpers                                                      */
/* ------------------------------------------------------------------ */

static void fc_svg_blend_px(unsigned char *dst, unsigned r, unsigned g, unsigned b, float alpha) {
    if (alpha <= 0.0f)
        return;
    if (alpha >= 1.0f) {
        dst[0] = (unsigned char)r;
        dst[1] = (unsigned char)g;
        dst[2] = (unsigned char)b;
        dst[3] = 255;
        return;
    }
    {
        float sa = alpha;
        float da = (float)dst[3] / 255.0f;
        float out_a = sa + da * (1.0f - sa);
        if (out_a <= 0.00001f)
            return;
        dst[0] = (unsigned char)(((float)r * sa + (float)dst[0] * da * (1.0f - sa)) / out_a + 0.5f);
        dst[1] = (unsigned char)(((float)g * sa + (float)dst[1] * da * (1.0f - sa)) / out_a + 0.5f);
        dst[2] = (unsigned char)(((float)b * sa + (float)dst[2] * da * (1.0f - sa)) / out_a + 0.5f);
        dst[3] = (unsigned char)(out_a * 255.0f + 0.5f);
    }
}

static void fc_svg_put(fc_canvas *c, int x, int y, unsigned r, unsigned g, unsigned b, float alpha) {
    unsigned char *dst;
    if (c == (fc_canvas *)0 || c->pixels == (unsigned char *)0)
        return;
    if (x < 0 || y < 0 || (uint32_t)x >= c->width || (uint32_t)y >= c->height)
        return;
    dst = c->pixels + (size_t)y * (size_t)c->stride + (size_t)x * 4u;
    fc_svg_blend_px(dst, r, g, b, alpha);
}

static unsigned char fc_svg_to8(float v) {
    if (v <= 0.0f)
        return 0;
    if (v >= 1.0f)
        return 255;
    return (unsigned char)(v * 255.0f + 0.5f);
}

/* ------------------------------------------------------------------ */
/* resolved paints (solid or gradient, in device space)               */
/* ------------------------------------------------------------------ */

typedef struct fc_svg_rpaint {
    int kind; /* 0 none, 1 solid, 2 linear, 3 radial */
    unsigned r, g, b;
    float alpha;
    float x1, y1, x2, y2;
    float cx, cy, rad;
    const fc_svg_gradient *grad;
    float opacity;
} fc_svg_rpaint;

static fc_color fc_svg_sample_stops(const fc_svg_gradient *g, float t) {
    fc_color c;
    int i;
    c.r = 0.0f; c.g = 0.0f; c.b = 0.0f; c.a = 0.0f;
    if (g == (const fc_svg_gradient *)0 || g->stop_count == 0)
        return c;
    if (t < 0.0f)
        t = 0.0f;
    if (t > 1.0f)
        t = 1.0f;
    if (t <= g->stops[0].offset)
        return g->stops[0].color;
    for (i = 1; i < g->stop_count; i++) {
        if (t <= g->stops[i].offset) {
            float o0 = g->stops[i - 1].offset;
            float o1 = g->stops[i].offset;
            float f = o1 > o0 ? (t - o0) / (o1 - o0) : 0.0f;
            const fc_color *a = &g->stops[i - 1].color;
            const fc_color *b = &g->stops[i].color;
            c.r = a->r + (b->r - a->r) * f;
            c.g = a->g + (b->g - a->g) * f;
            c.b = a->b + (b->b - a->b) * f;
            c.a = a->a + (b->a - a->a) * f;
            return c;
        }
    }
    return g->stops[g->stop_count - 1].color;
}

static void fc_svg_rpaint_at(const fc_svg_rpaint *p, float x, float y,
                             unsigned *r, unsigned *g, unsigned *b, float *a) {
    *r = p->r;
    *g = p->g;
    *b = p->b;
    *a = p->alpha;
    if (p->kind == 2) {
        float dx = p->x2 - p->x1;
        float dy = p->y2 - p->y1;
        float len2 = dx * dx + dy * dy;
        float t = len2 > 0.00001f ? ((x - p->x1) * dx + (y - p->y1) * dy) / len2 : 0.0f;
        fc_color c = fc_svg_sample_stops(p->grad, t);
        *r = fc_svg_to8(c.r);
        *g = fc_svg_to8(c.g);
        *b = fc_svg_to8(c.b);
        *a = c.a * p->opacity;
    } else if (p->kind == 3) {
        float t = 0.0f;
        if (p->rad > 0.00001f) {
            float dx = x - p->cx;
            float dy = y - p->cy;
            t = (float)sqrt((double)(dx * dx + dy * dy)) / p->rad;
        }
        {
            fc_color c = fc_svg_sample_stops(p->grad, t);
            *r = fc_svg_to8(c.r);
            *g = fc_svg_to8(c.g);
            *b = fc_svg_to8(c.b);
            *a = c.a * p->opacity;
        }
    }
}

static fc_rect fc_svg_device_bbox(fc_svg_matrix m, float x0, float y0, float x1, float y1) {
    float xs[4], ys[4];
    fc_rect r;
    int i;
    xs[0] = m.a * x0 + m.c * y0 + m.e; ys[0] = m.b * x0 + m.d * y0 + m.f;
    xs[1] = m.a * x1 + m.c * y0 + m.e; ys[1] = m.b * x1 + m.d * y0 + m.f;
    xs[2] = m.a * x1 + m.c * y1 + m.e; ys[2] = m.b * x1 + m.d * y1 + m.f;
    xs[3] = m.a * x0 + m.c * y1 + m.e; ys[3] = m.b * x0 + m.d * y1 + m.f;
    r.x = xs[0]; r.y = ys[0];
    r.w = 0.0f; r.h = 0.0f;
    for (i = 1; i < 4; i++) {
        if (xs[i] < r.x) r.x = xs[i];
        if (ys[i] < r.y) r.y = ys[i];
    }
    {
        float maxx = xs[0], maxy = ys[0];
        for (i = 1; i < 4; i++) {
            if (xs[i] > maxx) maxx = xs[i];
            if (ys[i] > maxy) maxy = ys[i];
        }
        r.w = maxx - r.x;
        r.h = maxy - r.y;
    }
    return r;
}

static fc_svg_rpaint fc_svg_resolve_paint(const fc_svg_paint *p, float opacity,
                                          const fc_svg_doc *doc, fc_svg_matrix m,
                                          fc_rect bbox) {
    fc_svg_rpaint rp;
    memset(&rp, 0, sizeof(rp));
    rp.kind = 0;
    rp.opacity = opacity;
    if (p == (const fc_svg_paint *)0 || p->kind == FC_SVG_PAINT_NONE)
        return rp;
    if (p->kind == FC_SVG_PAINT_SOLID) {
        rp.kind = 1;
        rp.r = fc_svg_to8(p->color.r);
        rp.g = fc_svg_to8(p->color.g);
        rp.b = fc_svg_to8(p->color.b);
        rp.alpha = p->color.a * opacity;
        return rp;
    }
    if (doc == (const fc_svg_doc *)0 || p->grad < 0 || p->grad >= doc->grad_count)
        return rp;
    {
        const fc_svg_gradient *g = &doc->grads[p->grad];
        if (g->stop_count == 0)
            return rp;
        rp.grad = g;
        if (g->radial) {
            float cxp, cyp, rad;
            if (g->user_space) {
                cxp = m.a * g->cx + m.c * g->cy + m.e;
                cyp = m.b * g->cx + m.d * g->cy + m.f;
                rad = g->r * (float)sqrt(fabs((double)(m.a * m.d - m.b * m.c)));
            } else {
                cxp = bbox.x + g->cx * bbox.w;
                cyp = bbox.y + g->cy * bbox.h;
                rad = g->r * ((bbox.w + bbox.h) * 0.5f);
            }
            rp.kind = 3;
            rp.cx = cxp;
            rp.cy = cyp;
            rp.rad = rad;
            rp.r = fc_svg_to8(g->stops[0].color.r);
            rp.g = fc_svg_to8(g->stops[0].color.g);
            rp.b = fc_svg_to8(g->stops[0].color.b);
            rp.alpha = g->stops[0].color.a * opacity;
        } else {
            float x1, y1, x2, y2;
            if (g->user_space) {
                x1 = m.a * g->x1 + m.c * g->y1 + m.e;
                y1 = m.b * g->x1 + m.d * g->y1 + m.f;
                x2 = m.a * g->x2 + m.c * g->y2 + m.e;
                y2 = m.b * g->x2 + m.d * g->y2 + m.f;
            } else {
                x1 = bbox.x + g->x1 * bbox.w;
                y1 = bbox.y + g->y1 * bbox.h;
                x2 = bbox.x + g->x2 * bbox.w;
                y2 = bbox.y + g->y2 * bbox.h;
            }
            rp.kind = 2;
            rp.x1 = x1; rp.y1 = y1; rp.x2 = x2; rp.y2 = y2;
            rp.r = fc_svg_to8(g->stops[0].color.r);
            rp.g = fc_svg_to8(g->stops[0].color.g);
            rp.b = fc_svg_to8(g->stops[0].color.b);
            rp.alpha = g->stops[0].color.a * opacity;
        }
    }
    return rp;
}

/* Flatten a gradient into a solid colour (used for strokes and text). */
static void fc_svg_rpaint_solid(const fc_svg_rpaint *p, unsigned *r, unsigned *g, unsigned *b, float *a) {
    *r = p->r;
    *g = p->g;
    *b = p->b;
    *a = p->alpha;
}

/* ------------------------------------------------------------------ */
/* rasterizers                                                        */
/* ------------------------------------------------------------------ */

static int fc_svg_int_of(float v) {
    if (!isfinite(v))
        return 0;
    if (v > 1.0e9f)
        return 1000000000;
    if (v < -1.0e9f)
        return -1000000000;
    return (int)v;
}

static void fc_svg_fill_rect_rpaint(fc_canvas *c, fc_rect r, float radius,
                                    const fc_svg_rpaint *p) {
    int x0, y0, x1, y1, py, px;
    if (p->kind == 0 || r.w <= 0.0f || r.h <= 0.0f)
        return;
    x0 = fc_svg_int_of(floorf(r.x));
    y0 = fc_svg_int_of(floorf(r.y));
    x1 = fc_svg_int_of(ceilf(r.x + r.w));
    y1 = fc_svg_int_of(ceilf(r.y + r.h));
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > (int)c->width) x1 = (int)c->width;
    if (y1 > (int)c->height) y1 = (int)c->height;
    for (py = y0; py < y1; py++) {
        for (px = x0; px < x1; px++) {
            unsigned cr = 0, cg = 0, cb = 0;
            float ca = 0.0f;
            if (radius > 0.001f) {
                float fx = (float)px + 0.5f;
                float fy = (float)py + 0.5f;
                float cx = fx < r.x + radius ? r.x + radius : (fx > r.x + r.w - radius ? r.x + r.w - radius : fx);
                float cy = fy < r.y + radius ? r.y + radius : (fy > r.y + r.h - radius ? r.y + r.h - radius : fy);
                float dx = fx - cx;
                float dy = fy - cy;
                if (dx * dx + dy * dy > radius * radius)
                    continue;
            }
            fc_svg_rpaint_at(p, (float)px + 0.5f, (float)py + 0.5f, &cr, &cg, &cb, &ca);
            fc_svg_put(c, px, py, cr, cg, cb, ca);
        }
    }
}

static void fc_svg_fill_ellipse(fc_canvas *c, float cx, float cy, float rx, float ry,
                                const fc_svg_rpaint *p) {
    int x0, y0, x1, y1, py, px;
    if (p->kind == 0 || rx <= 0.0f || ry <= 0.0f)
        return;
    x0 = fc_svg_int_of(floorf(cx - rx));
    y0 = fc_svg_int_of(floorf(cy - ry));
    x1 = fc_svg_int_of(ceilf(cx + rx));
    y1 = fc_svg_int_of(ceilf(cy + ry));
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > (int)c->width) x1 = (int)c->width;
    if (y1 > (int)c->height) y1 = (int)c->height;
    for (py = y0; py < y1; py++) {
        for (px = x0; px < x1; px++) {
            float dx = ((float)px - cx) / rx;
            float dy = ((float)py - cy) / ry;
            if (dx * dx + dy * dy <= 1.0f) {
                unsigned cr = 0, cg = 0, cb = 0;
                float ca = 0.0f;
                fc_svg_rpaint_at(p, (float)px + 0.5f, (float)py + 0.5f, &cr, &cg, &cb, &ca);
                fc_svg_put(c, px, py, cr, cg, cb, ca);
            }
        }
    }
}

static void fc_svg_stroke_ellipse(fc_canvas *c, float cx, float cy, float rx, float ry,
                                  float width, const fc_svg_rpaint *p) {
    int x0, y0, x1, y1, py, px;
    float inner_x, inner_y;
    if (p->kind == 0)
        return;
    if (rx <= 0.0f || ry <= 0.0f)
        return;
    inner_x = rx - width;
    if (inner_x < 0.001f)
        inner_x = 0.001f;
    inner_y = ry - width;
    if (inner_y < 0.001f)
        inner_y = 0.001f;
    x0 = fc_svg_int_of(floorf(cx - rx));
    y0 = fc_svg_int_of(floorf(cy - ry));
    x1 = fc_svg_int_of(ceilf(cx + rx));
    y1 = fc_svg_int_of(ceilf(cy + ry));
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > (int)c->width) x1 = (int)c->width;
    if (y1 > (int)c->height) y1 = (int)c->height;
    for (py = y0; py < y1; py++) {
        for (px = x0; px < x1; px++) {
            float dx = ((float)px - cx) / rx;
            float dy = ((float)py - cy) / ry;
            float d = dx * dx + dy * dy;
            float ox = ((float)px - cx) / inner_x;
            float oy = ((float)py - cy) / inner_y;
            float di = ox * ox + oy * oy;
            if (d <= 1.0f && di >= 1.0f) {
                unsigned cr = 0, cg = 0, cb = 0;
                float ca = 0.0f;
                fc_svg_rpaint_solid(p, &cr, &cg, &cb, &ca);
                fc_svg_put(c, px, py, cr, cg, cb, ca);
            }
        }
    }
}

static void fc_svg_draw_line(fc_canvas *c, float x1, float y1, float x2, float y2,
                             float width, const fc_svg_rpaint *p) {
    float dx = x2 - x1;
    float dy = y2 - y1;
    float adx = dx < 0.0f ? -dx : dx;
    float ady = dy < 0.0f ? -dy : dy;
    int steps = fc_svg_int_of(ceilf(adx > ady ? adx : ady));
    float half = width * 0.5f;
    int i;
    unsigned cr = 0, cg = 0, cb = 0;
    float ca = 0.0f;
    if (p->kind == 0)
        return;
    fc_svg_rpaint_solid(p, &cr, &cg, &cb, &ca);
    if (steps < 1)
        steps = 1;
    if (steps > 4096)
        steps = 4096;
    for (i = 0; i <= steps; i++) {
        float t = (float)i / (float)steps;
        float x = x1 + dx * t;
        float y = y1 + dy * t;
        int x0 = fc_svg_int_of(floorf(x - half));
        int y0 = fc_svg_int_of(floorf(y - half));
        int x3 = fc_svg_int_of(ceilf(x + half));
        int y3 = fc_svg_int_of(ceilf(y + half));
        int py, px;
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        if (x3 > (int)c->width) x3 = (int)c->width;
        if (y3 > (int)c->height) y3 = (int)c->height;
        for (py = y0; py < y3; py++) {
            for (px = x0; px < x3; px++)
                fc_svg_put(c, px, py, cr, cg, cb, ca);
        }
    }
}

static void fc_svg_fill_polygon(fc_canvas *c, const float *pts, int n, const fc_svg_rpaint *p) {
    float min_y = 0.0f, max_y = 0.0f;
    float *xs;
    int i, y;
    if (p->kind == 0 || n < 3)
        return;
    xs = (float *)malloc((size_t)n * sizeof(float));
    if (xs == (float *)0)
        return;
    min_y = pts[1];
    max_y = pts[1];
    for (i = 1; i < n; i++) {
        float yv = pts[i * 2 + 1];
        if (yv < min_y) min_y = yv;
        if (yv > max_y) max_y = yv;
    }
    {
        int y0 = fc_svg_int_of(floorf(min_y));
        int y1 = fc_svg_int_of(ceilf(max_y));
        if (y0 < 0) y0 = 0;
        if (y1 > (int)c->height) y1 = (int)c->height;
        for (y = y0; y < y1; y++) {
            float yc = (float)y + 0.5f;
            int count = 0;
            int j;
            for (i = 0; i < n; i++) {
                float ax = pts[i * 2];
                float ay = pts[i * 2 + 1];
                float bx = pts[((i + 1) % n) * 2];
                float by = pts[((i + 1) % n) * 2 + 1];
                if ((ay <= yc && by > yc) || (by <= yc && ay > yc)) {
                    float t = (yc - ay) / (by - ay);
                    xs[count++] = ax + t * (bx - ax);
                }
            }
            /* sort */
            for (i = 1; i < count; i++) {
                float key = xs[i];
                j = i - 1;
                while (j >= 0 && xs[j] > key) {
                    xs[j + 1] = xs[j];
                    j--;
                }
                xs[j + 1] = key;
            }
            for (i = 0; i + 1 < count; i += 2) {
                int x0 = fc_svg_int_of(floorf(xs[i]));
                int x1 = fc_svg_int_of(ceilf(xs[i + 1]));
                int x;
                if (x0 < 0) x0 = 0;
                if (x1 > (int)c->width) x1 = (int)c->width;
                for (x = x0; x < x1; x++) {
                    unsigned cr = 0, cg = 0, cb = 0;
                    float ca = 0.0f;
                    fc_svg_rpaint_at(p, (float)x + 0.5f, yc, &cr, &cg, &cb, &ca);
                    fc_svg_put(c, x, y, cr, cg, cb, ca);
                }
            }
        }
    }
    free(xs);
}

/* ------------------------------------------------------------------ */
/* path / arc tessellation                                            */
/* ------------------------------------------------------------------ */

typedef struct fc_svg_ptbuf {
    float *pts;
    int count;
    int cap;
} fc_svg_ptbuf;

static int fc_svg_pt_push(fc_svg_ptbuf *b, float x, float y) {
    if (!isfinite(x) || !isfinite(y))
        return 0;
    if (b->count * 2 + 2 > b->cap) {
        int ncap = b->cap == 0 ? 32 : b->cap * 2;
        float *grown = (float *)realloc(b->pts, (size_t)ncap * 2u * sizeof(float));
        if (grown == (float *)0)
            return -1;
        b->pts = grown;
        b->cap = ncap;
    }
    b->pts[b->count * 2] = x;
    b->pts[b->count * 2 + 1] = y;
    b->count++;
    return 0;
}

static float fc_svg_vec_angle(float ux, float uy, float vx, float vy) {
    double dot = (double)ux * (double)vx + (double)uy * (double)vy;
    double len = sqrt((double)(ux * ux + uy * uy) * (double)(vx * vx + vy * vy));
    double cross = (double)ux * (double)vy - (double)uy * (double)vx;
    double ang;
    if (!(len > 0.0))
        return 0.0f;
    {
        double ratio = dot / len;
        if (ratio > 1.0)
            ratio = 1.0;
        else if (ratio < -1.0)
            ratio = -1.0;
        ang = acos(ratio);
    }
    if (cross < 0.0)
        ang = -ang;
    return (float)ang;
}

static void fc_svg_arc_points(fc_svg_ptbuf *b, float x0, float y0, const fc_svg_cmd *cmd) {
    float rx = cmd->a < 0.0f ? -cmd->a : cmd->a;
    float ry = cmd->b < 0.0f ? -cmd->b : cmd->b;
    float phi = cmd->c * (float)(M_PI / 180.0);
    float x2 = cmd->e;
    float y2 = cmd->f;
    int large = cmd->flag1;
    int sweep = cmd->flag2;
    float cosp = (float)cos(phi);
    float sinp = (float)sin(phi);
    float dx2 = (x0 - x2) * 0.5f;
    float dy2 = (y0 - y2) * 0.5f;
    float x1p = cosp * dx2 + sinp * dy2;
    float y1p = -sinp * dx2 + cosp * dy2;
    float lambda, sign, sq, coef, cxp, cyp, cx, cy, theta1, dtheta;
    int i, segs;
    if (!isfinite(rx) || !isfinite(ry) || !isfinite(x0) || !isfinite(y0) || !isfinite(x2) ||
        !isfinite(y2) || !isfinite(phi) || rx == 0.0f || ry == 0.0f) {
        fc_svg_pt_push(b, x2, y2);
        return;
    }
    lambda = (x1p * x1p) / (rx * rx) + (y1p * y1p) / (ry * ry);
    if (lambda > 1.0f) {
        float s = (float)sqrt((double)lambda);
        rx *= s;
        ry *= s;
    }
    {
        double num = (double)rx * rx * ry * ry - (double)rx * rx * y1p * y1p -
                     (double)ry * ry * x1p * x1p;
        double den = (double)rx * rx * y1p * y1p + (double)ry * ry * x1p * x1p;
        if (num < 0.0)
            num = 0.0;
        sq = den > 0.0 ? (float)sqrt(num / den) : 0.0f;
    }
    sign = (large != sweep) ? 1.0f : -1.0f;
    coef = sign * sq;
    cxp = coef * ((rx * y1p) / ry);
    cyp = coef * (-(ry * x1p) / rx);
    cx = cosp * cxp - sinp * cyp + (x0 + x2) * 0.5f;
    cy = sinp * cxp + cosp * cyp + (y0 + y2) * 0.5f;
    theta1 = fc_svg_vec_angle(1.0f, 0.0f, (x1p - cxp) / rx, (y1p - cyp) / ry);
    dtheta = fc_svg_vec_angle((x1p - cxp) / rx, (y1p - cyp) / ry,
                              (-x1p - cxp) / rx, (-y1p - cyp) / ry);
    if (!sweep && dtheta > 0.0f)
        dtheta -= (float)(2.0 * M_PI);
    else if (sweep && dtheta < 0.0f)
        dtheta += (float)(2.0 * M_PI);
    if (!isfinite(theta1))
        theta1 = 0.0f;
    if (!isfinite(dtheta))
        dtheta = 0.0f;
    segs = fc_svg_int_of(ceilf((dtheta < 0.0f ? -dtheta : dtheta) / (float)(M_PI / 16.0)));
    if (segs < 2)
        segs = 2;
    if (segs > 64)
        segs = 64;
    for (i = 1; i <= segs; i++) {
        float t = theta1 + dtheta * ((float)i / (float)segs);
        float px = cx + rx * (float)cos(t) * cosp - ry * (float)sin(t) * sinp;
        float py = cy + rx * (float)cos(t) * sinp + ry * (float)sin(t) * cosp;
        fc_svg_pt_push(b, px, py);
    }
}

/* Convert a command list into a polygon (user space) and also emit stroke
 * segments via the callback-style second pass. */
static int fc_svg_path_points(const fc_svg_cmd *cmds, int n, fc_svg_ptbuf *b) {
    float cx = 0.0f, cy = 0.0f, sx = 0.0f, sy = 0.0f;
    int i;
    for (i = 0; i < n; i++) {
        const fc_svg_cmd *c = &cmds[i];
        switch (c->kind) {
        case FC_SVG_CMD_MOVE:
            cx = c->a; cy = c->b; sx = cx; sy = cy;
            fc_svg_pt_push(b, cx, cy);
            break;
        case FC_SVG_CMD_LINE:
            cx = c->a; cy = c->b;
            fc_svg_pt_push(b, cx, cy);
            break;
        case FC_SVG_CMD_HLINE:
            cx = c->a;
            fc_svg_pt_push(b, cx, cy);
            break;
        case FC_SVG_CMD_VLINE:
            cy = c->a;
            fc_svg_pt_push(b, cx, cy);
            break;
        case FC_SVG_CMD_CUBIC:
        case FC_SVG_CMD_SCUBIC:
        case FC_SVG_CMD_QUAD:
        case FC_SVG_CMD_SQUAD: {
            float x1, y1, x2, y2, x3, y3;
            int steps = 12, k;
            float px = cx, py = cy;
            if (c->kind == FC_SVG_CMD_CUBIC) {
                x1 = c->a; y1 = c->b; x2 = c->c; y2 = c->d; x3 = c->e; y3 = c->f;
            } else if (c->kind == FC_SVG_CMD_SCUBIC) {
                x1 = cx; y1 = cy; x2 = c->a; y2 = c->b; x3 = c->c; y3 = c->d;
            } else if (c->kind == FC_SVG_CMD_QUAD) {
                x1 = c->a; y1 = c->b; x3 = c->c; y3 = c->d;
                x2 = x1; y2 = y1;
            } else {
                x1 = cx; y1 = cy; x3 = c->a; y3 = c->b;
                x2 = x1; y2 = y1;
            }
            for (k = 1; k <= steps; k++) {
                float t = (float)k / (float)steps;
                float mt = 1.0f - t;
                float nx, ny;
                if (c->kind == FC_SVG_CMD_CUBIC || c->kind == FC_SVG_CMD_SCUBIC) {
                    float t2 = t * t;
                    float t3 = t2 * t;
                    float mt2 = mt * mt;
                    float mt3 = mt2 * mt;
                    nx = mt3 * px + 3.0f * mt2 * t * x1 + 3.0f * mt * t2 * x2 + t3 * x3;
                    ny = mt3 * py + 3.0f * mt2 * t * y1 + 3.0f * mt * t2 * y2 + t3 * y3;
                } else {
                    /* quadratic: use true quadratic through ctrl (x1,y1) and end x3,y3 */
                    nx = mt * mt * px + 2.0f * mt * t * x1 + t * t * x3;
                    ny = mt * mt * py + 2.0f * mt * t * y1 + t * t * y3;
                    (void)x2;
                    (void)y2;
                }
                fc_svg_pt_push(b, nx, ny);
            }
            cx = x3;
            cy = y3;
            break;
        }
        case FC_SVG_CMD_ARC:
            fc_svg_arc_points(b, cx, cy, c);
            cx = c->e;
            cy = c->f;
            break;
        case FC_SVG_CMD_CLOSE:
            cx = sx;
            cy = sy;
            break;
        default:
            break;
        }
    }
    return 0;
}

static void fc_svg_transform_points(const float *src, int n, fc_svg_matrix m, float *dst) {
    int i;
    for (i = 0; i < n; i++) {
        float x = src[i * 2];
        float y = src[i * 2 + 1];
        dst[i * 2] = m.a * x + m.c * y + m.e;
        dst[i * 2 + 1] = m.b * x + m.d * y + m.f;
    }
}

/* ------------------------------------------------------------------ */
/* element rendering                                                  */
/* ------------------------------------------------------------------ */

static void fc_svg_stroke_seg(fc_canvas *c, fc_svg_matrix m, float x1, float y1,
                              float x2, float y2, float width, const fc_svg_rpaint *p) {
    float ax = m.a * x1 + m.c * y1 + m.e;
    float ay = m.b * x1 + m.d * y1 + m.f;
    float bx = m.a * x2 + m.c * y2 + m.e;
    float by = m.b * x2 + m.d * y2 + m.f;
    fc_svg_draw_line(c, ax, ay, bx, by, width, p);
}

static void fc_svg_render_stroke_path(fc_canvas *c, const fc_svg_cmd *cmds, int n,
                                      fc_svg_matrix m, float width, const fc_svg_rpaint *p) {
    float cx = 0.0f, cy = 0.0f, sx = 0.0f, sy = 0.0f;
    int i;
    for (i = 0; i < n; i++) {
        const fc_svg_cmd *cm = &cmds[i];
        if (cm->kind == FC_SVG_CMD_MOVE) {
            cx = cm->a; cy = cm->b; sx = cx; sy = cy;
        } else if (cm->kind == FC_SVG_CMD_LINE || cm->kind == FC_SVG_CMD_HLINE ||
                   cm->kind == FC_SVG_CMD_VLINE) {
            float nx = cx, ny = cy;
            if (cm->kind == FC_SVG_CMD_LINE) {
                nx = cm->a;
                ny = cm->b;
            } else if (cm->kind == FC_SVG_CMD_HLINE) {
                nx = cm->a;
            } else {
                ny = cm->a;
            }
            fc_svg_stroke_seg(c, m, cx, cy, nx, ny, width, p);
            cx = nx;
            cy = ny;
        } else if (cm->kind == FC_SVG_CMD_CLOSE) {
            fc_svg_stroke_seg(c, m, cx, cy, sx, sy, width, p);
            cx = sx;
            cy = sy;
        } else {
            fc_svg_ptbuf pb;
            fc_svg_cmd only;
            float px, py;
            int k;
            memset(&pb, 0, sizeof(pb));
            fc_svg_pt_push(&pb, cx, cy);
            only = *cm;
            if (only.kind == FC_SVG_CMD_SCUBIC) {
                only.kind = FC_SVG_CMD_CUBIC;
                only.a = cx;
                only.b = cy;
                only.c = cm->a;
                only.d = cm->b;
                only.e = cm->c;
                only.f = cm->d;
            } else if (only.kind == FC_SVG_CMD_SQUAD) {
                only.kind = FC_SVG_CMD_QUAD;
                only.a = cx;
                only.b = cy;
                only.c = cm->a;
                only.d = cm->b;
            }
            if (only.kind == FC_SVG_CMD_CUBIC || only.kind == FC_SVG_CMD_QUAD ||
                only.kind == FC_SVG_CMD_ARC) {
                int before = pb.count;
                /* path_points expects the current point at 0,0 for the first
                 * segment; emulate by translating the command to the origin
                 * and offsetting the generated points back. */
                fc_svg_cmd shifted = only;
                if (shifted.kind == FC_SVG_CMD_CUBIC) {
                    shifted.a -= cx; shifted.b -= cy;
                    shifted.c -= cx; shifted.d -= cy;
                    shifted.e -= cx; shifted.f -= cy;
                } else if (shifted.kind == FC_SVG_CMD_QUAD) {
                    shifted.a -= cx; shifted.b -= cy;
                    shifted.c -= cx; shifted.d -= cy;
                } else {
                    shifted.e -= cx;
                    shifted.f -= cy;
                }
                fc_svg_path_points(&shifted, 1, &pb);
                for (k = before; k < pb.count; k++) {
                    pb.pts[k * 2] += cx;
                    pb.pts[k * 2 + 1] += cy;
                }
            } else if (only.kind == FC_SVG_CMD_LINE) {
                fc_svg_pt_push(&pb, only.a, only.b);
            } else if (only.kind == FC_SVG_CMD_HLINE) {
                fc_svg_pt_push(&pb, only.a, cy);
            } else if (only.kind == FC_SVG_CMD_VLINE) {
                fc_svg_pt_push(&pb, cx, only.a);
            }
            if (pb.count > 0) {
                px = pb.pts[0];
                py = pb.pts[1];
                for (k = 1; k < pb.count; k++) {
                    float nx = pb.pts[k * 2];
                    float ny = pb.pts[k * 2 + 1];
                    fc_svg_stroke_seg(c, m, px, py, nx, ny, width, p);
                    px = nx;
                    py = ny;
                }
                cx = px;
                cy = py;
            }
            if (pb.pts != (float *)0)
                free(pb.pts);
        }
    }
}

void fc_svg_render_element(fc_canvas *canvas, const fc_svg_doc *doc, const fc_svg_el *el,
                           fc_svg_matrix parent) {
    fc_svg_matrix m;
    float scale_all;
    if (canvas == (fc_canvas *)0 || doc == (const fc_svg_doc *)0 || el == (const fc_svg_el *)0)
        return;
    if (canvas->pixels == (unsigned char *)0)
        return;
    m = fc_svg_matrix_mul(parent, el->transform);
    scale_all = (float)sqrt(fabs((double)(m.a * m.d - m.b * m.c)));
    switch (el->kind) {
    case FC_SVG_EL_GROUP: {
        int i;
        for (i = 0; i < el->child_count; i++)
            fc_svg_render_element(canvas, doc, &el->children[i], m);
        break;
    }
    case FC_SVG_EL_RECT: {
        int axis = (fabs((double)m.b) < 1e-6 && fabs((double)m.c) < 1e-6) ? 1 : 0;
        fc_rect rc;
        fc_svg_rpaint fill;
        fc_svg_rpaint stroke;
        if (axis) {
            float x1 = m.a * el->x + m.e;
            float y1 = m.d * el->y + m.f;
            float x2 = m.a * (el->x + el->w) + m.e;
            float y2 = m.d * (el->y + el->h) + m.f;
            rc.x = x1 < x2 ? x1 : x2;
            rc.y = y1 < y2 ? y1 : y2;
            rc.w = (x1 < x2 ? x2 : x1) - rc.x;
            rc.h = (y1 < y2 ? y2 : y1) - rc.y;
        } else {
            rc = fc_svg_device_bbox(m, el->x, el->y, el->x + el->w, el->y + el->h);
        }
        fill = fc_svg_resolve_paint(&el->style.fill, el->style.fill_opacity * el->style.opacity, doc, m, rc);
        stroke = fc_svg_resolve_paint(&el->style.stroke, el->style.stroke_opacity * el->style.opacity, doc, m, rc);
        if (fill.kind != 0) {
            float rx = el->rx * scale_all;
            float ry = el->ry * scale_all;
            float rad = rx > ry ? rx : ry;
            if (axis && fill.kind == 1 && rad <= 0.01f) {
                fc_color col;
                col.r = (float)fill.r / 255.0f;
                col.g = (float)fill.g / 255.0f;
                col.b = (float)fill.b / 255.0f;
                col.a = fill.alpha;
                fc_canvas_fill_rect(canvas, &rc, col);
            } else if (axis) {
                fc_svg_fill_rect_rpaint(canvas, rc, rad, &fill);
            } else {
                float pts[8];
                float dpts[8];
                pts[0] = el->x; pts[1] = el->y;
                pts[2] = el->x + el->w; pts[3] = el->y;
                pts[4] = el->x + el->w; pts[5] = el->y + el->h;
                pts[6] = el->x; pts[7] = el->y + el->h;
                fc_svg_transform_points(pts, 4, m, dpts);
                fc_svg_fill_polygon(canvas, dpts, 4, &fill);
            }
        }
        if (stroke.kind != 0) {
            float width = el->style.stroke_width * scale_all;
            if (width < 0.5f)
                width = 0.5f;
            if (axis && stroke.kind == 1 && el->rx <= 0.01f && el->ry <= 0.01f) {
                fc_color col;
                col.r = (float)stroke.r / 255.0f;
                col.g = (float)stroke.g / 255.0f;
                col.b = (float)stroke.b / 255.0f;
                col.a = stroke.alpha;
                fc_canvas_stroke_rect(canvas, &rc, width, col);
            } else {
                float pts[8];
                float dpts[8];
                int i;
                pts[0] = el->x; pts[1] = el->y;
                pts[2] = el->x + el->w; pts[3] = el->y;
                pts[4] = el->x + el->w; pts[5] = el->y + el->h;
                pts[6] = el->x; pts[7] = el->y + el->h;
                fc_svg_transform_points(pts, 4, m, dpts);
                for (i = 0; i < 4; i++) {
                    int j = (i + 1) % 4;
                    fc_svg_draw_line(canvas, dpts[i * 2], dpts[i * 2 + 1],
                                     dpts[j * 2], dpts[j * 2 + 1], width, &stroke);
                }
            }
        }
        break;
    }
    case FC_SVG_EL_CIRCLE:
    case FC_SVG_EL_ELLIPSE: {
        float cx = m.a * el->x + m.c * el->y + m.e;
        float cy = m.b * el->x + m.d * el->y + m.f;
        float rx, ry;
        if (el->kind == FC_SVG_EL_CIRCLE) {
            rx = el->w * scale_all;
            ry = el->w * scale_all;
        } else {
            rx = el->w * (float)sqrt((double)(m.a * m.a + m.b * m.b));
            ry = el->h * (float)sqrt((double)(m.c * m.c + m.d * m.d));
        }
        {
            fc_rect bbox;
            fc_svg_rpaint fill;
            fc_svg_rpaint stroke;
            bbox.x = cx - rx;
            bbox.y = cy - ry;
            bbox.w = rx * 2.0f;
            bbox.h = ry * 2.0f;
            fill = fc_svg_resolve_paint(&el->style.fill, el->style.fill_opacity * el->style.opacity, doc, m, bbox);
            stroke = fc_svg_resolve_paint(&el->style.stroke, el->style.stroke_opacity * el->style.opacity, doc, m, bbox);
            if (fill.kind != 0)
                fc_svg_fill_ellipse(canvas, cx, cy, rx, ry, &fill);
            if (stroke.kind != 0) {
                float width = el->style.stroke_width * scale_all;
                if (width < 0.5f)
                    width = 0.5f;
                fc_svg_stroke_ellipse(canvas, cx, cy, rx, ry, width, &stroke);
            }
        }
        break;
    }
    case FC_SVG_EL_LINE: {
        fc_svg_rpaint stroke;
        fc_rect bbox;
        float ax, ay, bx, by, width;
        bbox = fc_svg_device_bbox(m, el->x, el->y, el->w, el->h);
        stroke = fc_svg_resolve_paint(&el->style.stroke, el->style.stroke_opacity * el->style.opacity, doc, m, bbox);
        if (stroke.kind == 0)
            break;
        ax = m.a * el->x + m.c * el->y + m.e;
        ay = m.b * el->x + m.d * el->y + m.f;
        bx = m.a * el->w + m.c * el->h + m.e;
        by = m.b * el->w + m.d * el->h + m.f;
        width = el->style.stroke_width * scale_all;
        if (width < 0.5f)
            width = 0.5f;
        fc_svg_draw_line(canvas, ax, ay, bx, by, width, &stroke);
        break;
    }
    case FC_SVG_EL_POLYLINE:
    case FC_SVG_EL_POLYGON: {
        int n = el->point_count;
        float *dpts;
        fc_rect bbox;
        fc_svg_rpaint fill;
        fc_svg_rpaint stroke;
        if (n <= 0 || el->points == (float *)0)
            break;
        dpts = (float *)malloc((size_t)n * 2u * sizeof(float));
        if (dpts == (float *)0)
            break;
        fc_svg_transform_points(el->points, n, m, dpts);
        bbox = fc_svg_device_bbox(m, el->points[0], el->points[1], el->points[0], el->points[1]);
        {
            int i;
            bbox.x = dpts[0]; bbox.y = dpts[1]; bbox.w = 0.0f; bbox.h = 0.0f;
            for (i = 1; i < n; i++) {
                float x = dpts[i * 2], y = dpts[i * 2 + 1];
                if (x < bbox.x) { bbox.w += bbox.x - x; bbox.x = x; }
                if (y < bbox.y) { bbox.h += bbox.y - y; bbox.y = y; }
                if (x > bbox.x + bbox.w) bbox.w = x - bbox.x;
                if (y > bbox.y + bbox.h) bbox.h = y - bbox.y;
            }
        }
        fill = fc_svg_resolve_paint(&el->style.fill, el->style.fill_opacity * el->style.opacity, doc, m, bbox);
        stroke = fc_svg_resolve_paint(&el->style.stroke, el->style.stroke_opacity * el->style.opacity, doc, m, bbox);
        if (el->kind == FC_SVG_EL_POLYGON && fill.kind != 0)
            fc_svg_fill_polygon(canvas, dpts, n, &fill);
        if (stroke.kind != 0) {
            float width = el->style.stroke_width * scale_all;
            int i;
            int edges = el->kind == FC_SVG_EL_POLYGON ? n : n - 1;
            if (width < 0.5f)
                width = 0.5f;
            for (i = 0; i < edges; i++) {
                int j = (i + 1) % n;
                fc_svg_draw_line(canvas, dpts[i * 2], dpts[i * 2 + 1],
                                 dpts[j * 2], dpts[j * 2 + 1], width, &stroke);
            }
        }
        free(dpts);
        break;
    }
    case FC_SVG_EL_PATH: {
        fc_svg_ptbuf pb;
        fc_svg_rpaint fill;
        fc_svg_rpaint stroke;
        fc_rect bbox;
        int i;
        CPLUS_NULLABLE float *dpts = (float *)0;
        if (el->cmds == (fc_svg_cmd *)0 || el->cmd_count <= 0)
            break;
        memset(&pb, 0, sizeof(pb));
        fc_svg_path_points(el->cmds, el->cmd_count, &pb);
        if (pb.count > 0) {
            dpts = (float *)malloc((size_t)pb.count * 2u * sizeof(float));
            if (dpts != (float *)0)
                fc_svg_transform_points(pb.pts, pb.count, m, dpts);
        }
        bbox.x = 0.0f; bbox.y = 0.0f; bbox.w = 0.0f; bbox.h = 0.0f;
        if (dpts != (float *)0 && pb.count > 0) {
            bbox.x = dpts[0]; bbox.y = dpts[1];
            for (i = 1; i < pb.count; i++) {
                float x = dpts[i * 2], y = dpts[i * 2 + 1];
                if (x < bbox.x) { bbox.w += bbox.x - x; bbox.x = x; }
                if (y < bbox.y) { bbox.h += bbox.y - y; bbox.y = y; }
                if (x > bbox.x + bbox.w) bbox.w = x - bbox.x;
                if (y > bbox.y + bbox.h) bbox.h = y - bbox.y;
            }
        }
        fill = fc_svg_resolve_paint(&el->style.fill, el->style.fill_opacity * el->style.opacity, doc, m, bbox);
        stroke = fc_svg_resolve_paint(&el->style.stroke, el->style.stroke_opacity * el->style.opacity, doc, m, bbox);
        if (fill.kind != 0 && dpts != (float *)0)
            fc_svg_fill_polygon(canvas, dpts, pb.count, &fill);
        if (stroke.kind != 0) {
            float width = el->style.stroke_width * scale_all;
            if (width < 0.5f)
                width = 0.5f;
            fc_svg_render_stroke_path(canvas, el->cmds, el->cmd_count, m, width, &stroke);
        }
        if (dpts != (float *)0)
            free(dpts);
        if (pb.pts != (float *)0)
            free(pb.pts);
        break;
    }
    case FC_SVG_EL_TEXT: {
        const char *t = el->text != (char *)0 ? el->text : "";
        fc_svg_rpaint fill;
        fc_rect bbox;
        float tx = m.a * el->x + m.c * el->y + m.e;
        float ty = m.b * el->x + m.d * el->y + m.f;
        float fs = el->font_size * scale_all;
        float baseline = ty + fs * 0.8f;
        float cx = tx;
        unsigned cr = 0, cg = 0, cb = 0;
        float ca = 0.0f;
        bbox.x = tx; bbox.y = ty - fs; bbox.w = fs * (float)strlen(t); bbox.h = fs * 1.8f;
        fill = fc_svg_resolve_paint(&el->style.fill, 1.0f * el->style.opacity, doc, m, bbox);
        if (fill.kind == 0) {
            fill.kind = 1;
            fill.r = 0; fill.g = 0; fill.b = 0; fill.alpha = 1.0f * el->style.opacity;
        }
        fc_svg_rpaint_solid(&fill, &cr, &cg, &cb, &ca);
        while (*t != '\0') {
            unsigned char ch = (unsigned char)*t;
            int adv = 1;
            if ((ch & 0x80u) == 0u) adv = 1;
            else if ((ch & 0xE0u) == 0xC0u) adv = 2;
            else if ((ch & 0xF0u) == 0xE0u) adv = 3;
            else if ((ch & 0xF8u) == 0xF0u) adv = 4;
            {
                float pw = fs * 0.6f;
                float ph = fs;
                float bx = cx;
                float by = baseline - ph;
                int x0 = fc_svg_int_of(floorf(bx));
                int y0 = fc_svg_int_of(floorf(by));
                int x1 = fc_svg_int_of(ceilf(bx + pw));
                int y1 = fc_svg_int_of(ceilf(by + ph));
                int px, py;
                if (x0 < 0) x0 = 0;
                if (y0 < 0) y0 = 0;
                if (x1 > (int)canvas->width) x1 = (int)canvas->width;
                if (y1 > (int)canvas->height) y1 = (int)canvas->height;
                for (py = y0; py < y1; py++) {
                    for (px = x0; px < x1; px++) {
                        unsigned r2 = 0, g2 = 0, b2 = 0;
                        float a2 = 0.0f;
                        if (fill.kind >= 2)
                            fc_svg_rpaint_at(&fill, (float)px + 0.5f, (float)py + 0.5f, &r2, &g2, &b2, &a2);
                        else {
                            r2 = cr; g2 = cg; b2 = cb; a2 = ca;
                        }
                        fc_svg_put(canvas, px, py, r2, g2, b2, a2);
                    }
                }
                cx += pw + 2.0f * scale_all;
            }
            t += adv;
        }
        break;
    }
    default:
        break;
    }
}
