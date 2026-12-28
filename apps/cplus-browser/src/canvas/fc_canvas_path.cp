/* fc_canvas_path.cp — vector paths for the W1-1 canvas.
 *
 * A path is a verb stream (move/line/quad/cubic/close).  Filling flattens
 * Béziers to line segments and rasterizes them with 4x vertical sub-scanline
 * coverage plus analytic horizontal spans, so edges are anti-aliased and both
 * non-zero and even-odd fill rules are supported.  Stroking builds a union
 * of segment quads, join gadgets (miter / round / bevel) and caps (butt /
 * round / square) and fills it as a non-zero polygon union.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "../include/fc_base.hp"
#include "fc_canvas_internal.hp"

#define FC_PATH_PI 3.14159265358979323846f

/* ------------------------------------------------------------------ */
/* path construction                                                  */
/* ------------------------------------------------------------------ */

void fc_path_init(fc_path *p) {
    if (p == (fc_path *)0)
        return;
    memset(p, 0, sizeof(*p));
}

void fc_path_drop(fc_path *p) {
    if (p == (fc_path *)0)
        return;
    if (p->verbs != (unsigned char *)0)
        free(p->verbs);
    if (p->coords != (float *)0)
        free(p->coords);
    memset(p, 0, sizeof(*p));
}

void fc_path_clear(fc_path *p) {
    if (p == (fc_path *)0)
        return;
    p->verb_count = 0u;
    p->coord_count = 0u;
    p->start_x = 0.0f;
    p->start_y = 0.0f;
    p->cur_x = 0.0f;
    p->cur_y = 0.0f;
    p->has_current = 0;
    p->subpath_open = 0;
}

static int fc_path_reserve(fc_path *p, uint32_t ncoords) {
    if (p->verb_count == p->verb_cap) {
        uint32_t nc = p->verb_cap == 0u ? 32u : p->verb_cap * 2u;
        unsigned char *nv = (unsigned char *)realloc(p->verbs, nc);
        if (nv == (unsigned char *)0)
            return -1;
        p->verbs = nv;
        p->verb_cap = nc;
    }
    if (p->coord_count + ncoords > p->coord_cap) {
        uint32_t nc = p->coord_cap == 0u ? 64u : p->coord_cap;
        float *nv;
        while (nc < p->coord_count + ncoords)
            nc *= 2u;
        nv = (float *)realloc(p->coords, (size_t)nc * sizeof(float));
        if (nv == (float *)0)
            return -1;
        p->coords = nv;
        p->coord_cap = nc;
    }
    return 0;
}

static int fc_path_push(fc_path *p, unsigned char verb, int ncoords, float a, float b, float c, float d, float e, float f) {
    if (fc_path_reserve(p, (uint32_t)ncoords) != 0)
        return -1;
    p->verbs[p->verb_count++] = verb;
    if (ncoords >= 2) { p->coords[p->coord_count++] = a; p->coords[p->coord_count++] = b; }
    if (ncoords >= 4) { p->coords[p->coord_count++] = c; p->coords[p->coord_count++] = d; }
    if (ncoords >= 6) { p->coords[p->coord_count++] = e; p->coords[p->coord_count++] = f; }
    return 0;
}

int fc_path_move_to(fc_path *p, float x, float y) {
    if (p == (fc_path *)0)
        return -1;
    if (fc_path_push(p, FC_PATH_MOVE, 2, x, y, 0.0f, 0.0f, 0.0f, 0.0f) != 0)
        return -1;
    p->start_x = x;
    p->start_y = y;
    p->cur_x = x;
    p->cur_y = y;
    p->has_current = 1;
    p->subpath_open = 1;
    return 0;
}

int fc_path_line_to(fc_path *p, float x, float y) {
    if (p == (fc_path *)0)
        return -1;
    if (!p->has_current)
        return fc_path_move_to(p, x, y);
    if (fc_path_push(p, FC_PATH_LINE, 2, x, y, 0.0f, 0.0f, 0.0f, 0.0f) != 0)
        return -1;
    p->cur_x = x;
    p->cur_y = y;
    return 0;
}

int fc_path_quad_to(fc_path *p, float cx, float cy, float x, float y) {
    if (p == (fc_path *)0)
        return -1;
    if (!p->has_current)
        return fc_path_move_to(p, x, y);
    if (fc_path_push(p, FC_PATH_QUAD, 4, cx, cy, x, y, 0.0f, 0.0f) != 0)
        return -1;
    p->cur_x = x;
    p->cur_y = y;
    return 0;
}

int fc_path_cubic_to(fc_path *p, float c1x, float c1y, float c2x, float c2y, float x, float y) {
    if (p == (fc_path *)0)
        return -1;
    if (!p->has_current)
        return fc_path_move_to(p, x, y);
    if (fc_path_push(p, FC_PATH_CUBIC, 6, c1x, c1y, c2x, c2y, x, y) != 0)
        return -1;
    p->cur_x = x;
    p->cur_y = y;
    return 0;
}

int fc_path_close(fc_path *p) {
    if (p == (fc_path *)0)
        return -1;
    if (!p->has_current)
        return 0;
    if (fc_path_push(p, FC_PATH_CLOSE, 0, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f) != 0)
        return -1;
    p->cur_x = p->start_x;
    p->cur_y = p->start_y;
    p->subpath_open = 0;
    return 0;
}

int fc_path_arc(fc_path *p, float cx, float cy, float r, float start_deg, float end_deg, int ccw) {
    float sweep, start;
    int steps, i;
    if (p == (fc_path *)0)
        return -1;
    if (!(r > 0.0f))
        return 0;
    sweep = end_deg - start_deg;
    if (ccw) {
        if (sweep > 0.0f)
            sweep -= 360.0f;
    } else {
        if (sweep < 0.0f)
            sweep += 360.0f;
    }
    if (fabsf(sweep) < 1e-6f)
        return 0;
    steps = (int)ceilf(fabsf(sweep) / 4.0f);
    if (steps < 1) steps = 1;
    if (steps > 360) steps = 360;
    start = start_deg * (FC_PATH_PI / 180.0f);
    sweep = sweep * (FC_PATH_PI / 180.0f);
    for (i = 0; i <= steps; i++) {
        float ang = start + sweep * (float)i / (float)steps;
        float x = cx + r * cosf(ang);
        float y = cy + r * sinf(ang);
        int rc;
        if (i == 0 && !p->subpath_open)
            rc = fc_path_move_to(p, x, y);
        else
            rc = fc_path_line_to(p, x, y);
        if (rc != 0)
            return -1;
    }
    return 0;
}

int fc_path_rect(fc_path *p, const fc_rect *r) {
    if (p == (fc_path *)0 || r == (const fc_rect *)0)
        return -1;
    if (fc_path_move_to(p, r->x, r->y) != 0) return -1;
    if (fc_path_line_to(p, r->x + r->w, r->y) != 0) return -1;
    if (fc_path_line_to(p, r->x + r->w, r->y + r->h) != 0) return -1;
    if (fc_path_line_to(p, r->x, r->y + r->h) != 0) return -1;
    return fc_path_close(p);
}

int fc_path_round_rect(fc_path *p, const fc_rect *r, float radius) {
    float x, y, w, h, rad, min_dim;
    int steps, i;
    if (p == (fc_path *)0 || r == (const fc_rect *)0)
        return -1;
    x = r->x; y = r->y; w = r->w; h = r->h;
    if (w < 0.0f) { x += w; w = -w; }
    if (h < 0.0f) { y += h; h = -h; }
    min_dim = w < h ? w : h;
    rad = radius > min_dim * 0.5f ? min_dim * 0.5f : radius;
    if (!(rad > 0.0f)) {
        fc_rect rr;
        rr.x = x; rr.y = y; rr.w = w; rr.h = h;
        return fc_path_rect(p, &rr);
    }
    steps = (int)(rad * 0.75f);
    if (steps < 3) steps = 3;
    if (steps > 24) steps = 24;
    if (fc_path_move_to(p, x + rad, y) != 0) return -1;
    if (fc_path_line_to(p, x + w - rad, y) != 0) return -1;
    for (i = 1; i <= steps; i++) {
        float ang = -0.5f * FC_PATH_PI + (0.5f * FC_PATH_PI) * (float)i / (float)steps;
        if (fc_path_line_to(p, x + w - rad + rad * cosf(ang), y + rad + rad * sinf(ang)) != 0) return -1;
    }
    if (fc_path_line_to(p, x + w, y + h - rad) != 0) return -1;
    for (i = 1; i <= steps; i++) {
        float ang = (0.5f * FC_PATH_PI) * (float)i / (float)steps;
        if (fc_path_line_to(p, x + w - rad + rad * cosf(ang), y + h - rad + rad * sinf(ang)) != 0) return -1;
    }
    if (fc_path_line_to(p, x + rad, y + h) != 0) return -1;
    for (i = 1; i <= steps; i++) {
        float ang = 0.5f * FC_PATH_PI + (0.5f * FC_PATH_PI) * (float)i / (float)steps;
        if (fc_path_line_to(p, x + rad + rad * cosf(ang), y + h - rad + rad * sinf(ang)) != 0) return -1;
    }
    if (fc_path_line_to(p, x, y + rad) != 0) return -1;
    for (i = 1; i <= steps; i++) {
        float ang = FC_PATH_PI + (0.5f * FC_PATH_PI) * (float)i / (float)steps;
        if (fc_path_line_to(p, x + rad + rad * cosf(ang), y + rad + rad * sinf(ang)) != 0) return -1;
    }
    return fc_path_close(p);
}

/* ------------------------------------------------------------------ */
/* flattening                                                         */
/* ------------------------------------------------------------------ */

typedef struct fc_flat_sub {
    float *pts;
    uint32_t count;
    uint32_t cap;
    int closed;
} fc_flat_sub;

typedef struct fc_flat_path {
    fc_flat_sub *subs;
    uint32_t count;
    uint32_t cap;
} fc_flat_path;

static void fc_flat_free(fc_flat_path *fp) {
    uint32_t i;
    if (fp == (fc_flat_path *)0)
        return;
    for (i = 0u; i < fp->count; i++) {
        if (fp->subs[i].pts != (float *)0)
            free(fp->subs[i].pts);
    }
    if (fp->subs != (fc_flat_sub *)0)
        free(fp->subs);
    fp->subs = (fc_flat_sub *)0;
    fp->count = 0u;
    fp->cap = 0u;
}

static CPLUS_NULLABLE fc_flat_sub *fc_flat_new_sub(fc_flat_path *fp) {
    fc_flat_sub *s;
    if (fp->count == fp->cap) {
        uint32_t nc = fp->cap == 0u ? 4u : fp->cap * 2u;
        fc_flat_sub *ns = (fc_flat_sub *)realloc(fp->subs, (size_t)nc * sizeof(fc_flat_sub));
        if (ns == (fc_flat_sub *)0)
            return (fc_flat_sub *)0;
        fp->subs = ns;
        fp->cap = nc;
    }
    s = &fp->subs[fp->count++];
    memset(s, 0, sizeof(*s));
    return s;
}

static int fc_flat_add(fc_flat_sub *s, float x, float y) {
    if (s->count == s->cap) {
        uint32_t nc = s->cap == 0u ? 16u : s->cap * 2u;
        float *np = (float *)realloc(s->pts, (size_t)nc * 2u * sizeof(float));
        if (np == (float *)0)
            return -1;
        s->pts = np;
        s->cap = nc;
    }
    s->pts[s->count * 2u + 0u] = x;
    s->pts[s->count * 2u + 1u] = y;
    s->count++;
    return 0;
}

static float fc_seg_dist(float px, float py, float x0, float y0, float x1, float y1) {
    float dx = x1 - x0, dy = y1 - y0;
    float len2 = dx * dx + dy * dy;
    float t, cx, cy;
    if (len2 < 1e-12f)
        return sqrtf((px - x0) * (px - x0) + (py - y0) * (py - y0));
    t = ((px - x0) * dx + (py - y0) * dy) / len2;
    if (t < 0.0f) t = 0.0f;
    if (t > 1.0f) t = 1.0f;
    cx = x0 + t * dx - px;
    cy = y0 + t * dy - py;
    return sqrtf(cx * cx + cy * cy);
}

static int fc_flat_quad(fc_flat_sub *s, float x0, float y0, float cx, float cy, float x1, float y1, int depth) {
    if (depth <= 0 || fc_seg_dist(cx, cy, x0, y0, x1, y1) < 0.2f)
        return fc_flat_add(s, x1, y1);
    {
        float x01 = (x0 + cx) * 0.5f, y01 = (y0 + cy) * 0.5f;
        float x12 = (cx + x1) * 0.5f, y12 = (cy + y1) * 0.5f;
        float xm = (x01 + x12) * 0.5f, ym = (y01 + y12) * 0.5f;
        if (fc_flat_quad(s, x0, y0, x01, y01, xm, ym, depth - 1) != 0)
            return -1;
        return fc_flat_quad(s, xm, ym, x12, y12, x1, y1, depth - 1);
    }
}

static int fc_flat_cubic(fc_flat_sub *s, float x0, float y0, float c1x, float c1y,
                         float c2x, float c2y, float x1, float y1, int depth) {
    float d1, d2;
    if (depth <= 0) {
        return fc_flat_add(s, x1, y1);
    }
    d1 = fc_seg_dist(c1x, c1y, x0, y0, x1, y1);
    d2 = fc_seg_dist(c2x, c2y, x0, y0, x1, y1);
    if (d1 < 0.15f && d2 < 0.15f)
        return fc_flat_add(s, x1, y1);
    {
        float x01 = (x0 + c1x) * 0.5f, y01 = (y0 + c1y) * 0.5f;
        float x12 = (c1x + c2x) * 0.5f, y12 = (c1y + c2y) * 0.5f;
        float x23 = (c2x + x1) * 0.5f, y23 = (c2y + y1) * 0.5f;
        float xa = (x01 + x12) * 0.5f, ya = (y01 + y12) * 0.5f;
        float xb = (x12 + x23) * 0.5f, yb = (y12 + y23) * 0.5f;
        float xm = (xa + xb) * 0.5f, ym = (ya + yb) * 0.5f;
        if (fc_flat_cubic(s, x0, y0, x01, y01, xa, ya, xm, ym, depth - 1) != 0)
            return -1;
        return fc_flat_cubic(s, xm, ym, xb, yb, x23, y23, x1, y1, depth - 1);
    }
}

static int fc_flatten_path(const fc_path *p, fc_flat_path *out) {
    uint32_t vi, ci = 0u;
    CPLUS_NULLABLE fc_flat_sub *cur = NULL;
    float cx = 0.0f, cy = 0.0f, sx = 0.0f, sy = 0.0f;
    memset(out, 0, sizeof(*out));
    if (p == (const fc_path *)0)
        return 0;
    for (vi = 0u; vi < p->verb_count; vi++) {
        unsigned char v = p->verbs[vi];
        if (v == FC_PATH_MOVE) {
            float x = p->coords[ci], y = p->coords[ci + 1u];
            ci += 2u;
            cur = fc_flat_new_sub(out);
            if (cur == (fc_flat_sub *)0)
                goto fail;
            if (fc_flat_add(cur, x, y) != 0)
                goto fail;
            cx = x; cy = y; sx = x; sy = y;
        } else if (v == FC_PATH_LINE) {
            float x = p->coords[ci], y = p->coords[ci + 1u];
            ci += 2u;
            if (cur == (fc_flat_sub *)0) {
                cur = fc_flat_new_sub(out);
                if (cur == (fc_flat_sub *)0 || fc_flat_add(cur, x, y) != 0)
                    goto fail;
            } else if (fc_flat_add(cur, x, y) != 0) {
                goto fail;
            }
            cx = x; cy = y;
        } else if (v == FC_PATH_QUAD) {
            float qx = p->coords[ci], qy = p->coords[ci + 1u];
            float x = p->coords[ci + 2u], y = p->coords[ci + 3u];
            ci += 4u;
            if (cur == (fc_flat_sub *)0) {
                cur = fc_flat_new_sub(out);
                if (cur == (fc_flat_sub *)0 || fc_flat_add(cur, cx, cy) != 0)
                    goto fail;
            }
            if (fc_flat_quad(cur, cx, cy, qx, qy, x, y, 10) != 0)
                goto fail;
            cx = x; cy = y;
        } else if (v == FC_PATH_CUBIC) {
            float c1x = p->coords[ci], c1y = p->coords[ci + 1u];
            float c2x = p->coords[ci + 2u], c2y = p->coords[ci + 3u];
            float x = p->coords[ci + 4u], y = p->coords[ci + 5u];
            ci += 6u;
            if (cur == (fc_flat_sub *)0) {
                cur = fc_flat_new_sub(out);
                if (cur == (fc_flat_sub *)0 || fc_flat_add(cur, cx, cy) != 0)
                    goto fail;
            }
            if (fc_flat_cubic(cur, cx, cy, c1x, c1y, c2x, c2y, x, y, 10) != 0)
                goto fail;
            cx = x; cy = y;
        } else if (v == FC_PATH_CLOSE) {
            if (cur != (fc_flat_sub *)0)
                cur->closed = 1;
            cx = sx; cy = sy;
            cur = (fc_flat_sub *)0;
        }
    }
    return 0;
fail:
    fc_flat_free(out);
    return -1;
}

/* ------------------------------------------------------------------ */
/* scanline rasterizer                                                */
/* ------------------------------------------------------------------ */

typedef struct fc_crossing {
    float x;
    int dir;
} fc_crossing;

static int fc_crossing_cmp(const void *a, const void *b) {
    const fc_crossing *ca = (const fc_crossing *)a;
    const fc_crossing *cb = (const fc_crossing *)b;
    if (ca->x < cb->x) return -1;
    if (ca->x > cb->x) return 1;
    return 0;
}

#define FC_SUB_SAMPLES 4

void fc_rasterize_edges(const float *edges, uint32_t edge_count, int fill_rule,
                        int32_t clip_x0, int32_t clip_y0, int32_t clip_x1, int32_t clip_y1,
                        fc_scanline_fn fn, void *user) {
    float min_x = 1e30f, min_y = 1e30f, max_x = -1e30f, max_y = -1e30f;
    uint32_t i;
    int32_t bx0, by0, bx1, by1, width, py;
    float *cov;
    fc_crossing *cross;
    uint32_t cross_cap = 64u;
    if (edges == (const float *)0 || edge_count == 0u || fn == (fc_scanline_fn)0)
        return;
    for (i = 0u; i < edge_count; i++) {
        const float *e = edges + (size_t)i * 4u;
        float ex0 = e[0], ey0 = e[1], ex1 = e[2], ey1 = e[3];
        if (ex0 < min_x) min_x = ex0;
        if (ex0 > max_x) max_x = ex0;
        if (ex1 < min_x) min_x = ex1;
        if (ex1 > max_x) max_x = ex1;
        if (ey0 < min_y) min_y = ey0;
        if (ey0 > max_y) max_y = ey0;
        if (ey1 < min_y) min_y = ey1;
        if (ey1 > max_y) max_y = ey1;
    }
    bx0 = (int32_t)floorf(min_x);
    by0 = (int32_t)floorf(min_y);
    bx1 = (int32_t)ceilf(max_x);
    by1 = (int32_t)ceilf(max_y);
    if (bx0 < clip_x0) bx0 = clip_x0;
    if (by0 < clip_y0) by0 = clip_y0;
    if (bx1 > clip_x1) bx1 = clip_x1;
    if (by1 > clip_y1) by1 = clip_y1;
    if (bx1 <= bx0 || by1 <= by0)
        return;
    width = bx1 - bx0;
    cov = (float *)malloc((size_t)width * sizeof(float));
    cross = (fc_crossing *)malloc((size_t)cross_cap * sizeof(fc_crossing));
    if (cov != (float *)0 && cross != (fc_crossing *)0) {
    for (py = by0; py < by1; py++) {
        int sub;
        memset(cov, 0, (size_t)width * sizeof(float));
        for (sub = 0; sub < FC_SUB_SAMPLES; sub++) {
            float sy = (float)py + ((float)sub + 0.5f) / (float)FC_SUB_SAMPLES;
            uint32_t n = 0u, k;
            uint32_t cap = cross_cap;
            int inside = 0;
            int winding = 0;
            float span_start = 0.0f;
            for (i = 0u; i < edge_count; i++) {
                const float *e = edges + (size_t)i * 4u;
                float ey0 = e[1], ey1 = e[3];
                float t, ex;
                int dir;
                if (ey0 <= sy && sy < ey1) {
                    dir = 1;
                } else if (ey1 <= sy && sy < ey0) {
                    dir = -1;
                } else {
                    continue;
                }
                if (n == cap) {
                    uint32_t ncap = cap * 2u;
                    fc_crossing *nc = (fc_crossing *)realloc(cross, (size_t)ncap * sizeof(fc_crossing));
                    if (nc == (fc_crossing *)0)
                        break;
                    cross = nc;
                    cap = ncap;
                    cross_cap = ncap;
                }
                t = (sy - ey0) / (ey1 - ey0);
                ex = e[0] + t * (e[2] - e[0]);
                cross[n].x = ex;
                cross[n].dir = dir;
                n++;
            }
            if (n < 2u)
                continue;
            qsort(cross, (size_t)n, sizeof(fc_crossing), fc_crossing_cmp);
            inside = 0;
            winding = 0;
            span_start = 0.0f;
            for (k = 0u; k < n; k++) {
                float x = cross[k].x;
                int was_inside = inside;
                if (fill_rule == FC_FILL_EVENODD) {
                    inside = !inside;
                } else {
                    winding += cross[k].dir;
                    inside = winding != 0;
                }
                if (!was_inside && inside) {
                    span_start = x;
                } else if (was_inside && !inside) {
                    float xa = span_start;
                    float xb = x;
                    int32_t px;
                    if (xb <= xa)
                        continue;
                    if (xa < (float)bx0) xa = (float)bx0;
                    if (xb > (float)bx1) xb = (float)bx1;
                    if (xb <= xa)
                        continue;
                    {
                        int32_t p0 = (int32_t)floorf(xa);
                        int32_t p1 = (int32_t)floorf(xb);
                        if (p1 >= bx1) p1 = bx1 - 1;
                        for (px = p0; px <= p1; px++) {
                            float l = (float)px > xa ? (float)px : xa;
                            float r = ((float)px + 1.0f) < xb ? ((float)px + 1.0f) : xb;
                            if (r > l)
                                cov[px - bx0] += (r - l) * (1.0f / (float)FC_SUB_SAMPLES);
                        }
                    }
                }
            }
        }
        fn(py, bx0, (uint32_t)width, cov, user);
    }
    }
    if (cov != (float *)0) free(cov);
    if (cross != (fc_crossing *)0) free(cross);
}

/* ------------------------------------------------------------------ */
/* path filling                                                       */
/* ------------------------------------------------------------------ */

typedef struct fc_fill_ctx {
    fc_canvas *c;
    fc_color color;
    int gradient;
    fc_rect grect;
    const fc_gradient_stop *stops;
    uint32_t stop_count;
    float angle;
} fc_fill_ctx;

static void fc_fill_row(int32_t py, int32_t x0, uint32_t count, const float *coverage, void *user) {
    fc_fill_ctx *ctx = (fc_fill_ctx *)user;
    uint32_t i;
    for (i = 0u; i < count; i++) {
        float cov = coverage[i];
        if (!(cov > 0.0f))
            continue;
        if (cov > 1.0f) cov = 1.0f;
        if (ctx->gradient) {
            fc_color col = fc_gradient_sample_linear(&ctx->grect, ctx->stops, ctx->stop_count, ctx->angle,
                                                     (float)(x0 + (int32_t)i) + 0.5f, (float)py + 0.5f);
            fc_canvas_draw_pixel(ctx->c, x0 + (int32_t)i, py, col, cov);
        } else {
            fc_canvas_draw_pixel(ctx->c, x0 + (int32_t)i, py, ctx->color, cov);
        }
    }
}

static int fc_flat_to_edges(const fc_flat_path *fp, float **out_edges, uint32_t *out_count) {
    uint32_t total = 0u, i, j, k = 0u;
    float *edges;
    for (i = 0u; i < fp->count; i++) {
        if (fp->subs[i].count >= 2u)
            total += fp->subs[i].count;
    }
    *out_count = 0u;
    if (total == 0u) {
        return 0;
    }
    edges = (float *)malloc((size_t)total * 4u * sizeof(float));
    if (edges == (float *)0)
        return -1;
    for (i = 0u; i < fp->count; i++) {
        const fc_flat_sub *s = &fp->subs[i];
        for (j = 0u; j < s->count; j++) {
            uint32_t a = j, b = (j + 1u) % s->count;
            float x0 = s->pts[a * 2u], y0 = s->pts[a * 2u + 1u];
            float x1 = s->pts[b * 2u], y1 = s->pts[b * 2u + 1u];
            if (x0 == x1 && y0 == y1)
                continue;
            edges[k * 4u + 0u] = x0;
            edges[k * 4u + 1u] = y0;
            edges[k * 4u + 2u] = x1;
            edges[k * 4u + 3u] = y1;
            k++;
        }
    }
    *out_edges = edges;
    *out_count = k;
    return 0;
}

static void fc_fill_flat(fc_canvas *c, const fc_flat_path *fp, int fill_rule, fc_fill_ctx *ctx) {
    CPLUS_NULLABLE float *edges = NULL;
    uint32_t edge_count = 0u;
    int32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    if (!fc_canvas_effective_clip(c, &x0, &y0, &x1, &y1))
        return;
    if (fc_flat_to_edges(fp, &edges, &edge_count) != 0)
        return;
    if (edges != (float *)0 && edge_count > 0u)
        fc_rasterize_edges(edges, edge_count, fill_rule, x0, y0, x1, y1, fc_fill_row, ctx);
    if (edges != (float *)0)
        free(edges);
}

void fc_canvas_fill_path(fc_canvas *c, const fc_path *path, fc_color color, int fill_rule) {
    fc_flat_path fp;
    fc_fill_ctx ctx;
    if (c == (fc_canvas *)0 || path == (const fc_path *)0)
        return;
    if (!(color.a > 0.0f))
        return;
    if (fc_flatten_path(path, &fp) != 0)
        return;
    memset(&ctx, 0, sizeof(ctx));
    ctx.c = c;
    ctx.color = color;
    ctx.gradient = 0;
    fc_fill_flat(c, &fp, fill_rule == FC_FILL_EVENODD ? FC_FILL_EVENODD : FC_FILL_NONZERO, &ctx);
    fc_flat_free(&fp);
}

void fc_canvas_fill_path_linear_gradient(fc_canvas *c, const fc_path *path, int fill_rule,
                                         const fc_gradient_stop *stops, uint32_t stop_count,
                                         float angle_deg) {
    fc_flat_path fp;
    fc_fill_ctx ctx;
    fc_gradient_stop *sorted;
    uint32_t i, j;
    float min_x = 1e30f, min_y = 1e30f, max_x = -1e30f, max_y = -1e30f;
    if (c == (fc_canvas *)0 || path == (const fc_path *)0 || stops == (const fc_gradient_stop *)0 || stop_count == 0u)
        return;
    if (fc_flatten_path(path, &fp) != 0)
        return;
    for (i = 0u; i < fp.count; i++) {
        const fc_flat_sub *s = &fp.subs[i];
        for (j = 0u; j < s->count; j++) {
            float px = s->pts[j * 2u], py = s->pts[j * 2u + 1u];
            if (px < min_x) min_x = px;
            if (px > max_x) max_x = px;
            if (py < min_y) min_y = py;
            if (py > max_y) max_y = py;
        }
    }
    if (!(max_x > min_x) || !(max_y > min_y) || fp.count == 0u) {
        fc_flat_free(&fp);
        return;
    }
    sorted = (fc_gradient_stop *)malloc((size_t)stop_count * sizeof(fc_gradient_stop));
    if (sorted == (fc_gradient_stop *)0) {
        fc_flat_free(&fp);
        return;
    }
    memcpy(sorted, stops, (size_t)stop_count * sizeof(fc_gradient_stop));
    for (i = 1u; i < stop_count; i++) {
        fc_gradient_stop key = sorted[i];
        j = i;
        while (j > 0u && sorted[j - 1u].t > key.t) {
            sorted[j] = sorted[j - 1u];
            j--;
        }
        sorted[j] = key;
    }
    memset(&ctx, 0, sizeof(ctx));
    ctx.c = c;
    ctx.gradient = 1;
    ctx.grect.x = min_x;
    ctx.grect.y = min_y;
    ctx.grect.w = max_x - min_x;
    ctx.grect.h = max_y - min_y;
    ctx.stops = sorted;
    ctx.stop_count = stop_count;
    ctx.angle = angle_deg;
    fc_fill_flat(c, &fp, fill_rule == FC_FILL_EVENODD ? FC_FILL_EVENODD : FC_FILL_NONZERO, &ctx);
    free(sorted);
    fc_flat_free(&fp);
}

/* ------------------------------------------------------------------ */
/* stroke outline construction                                        */
/* ------------------------------------------------------------------ */

typedef struct fc_edge_list {
    float *e;
    uint32_t count;
    uint32_t cap;
    int oom;
} fc_edge_list;

static void fc_el_push(fc_edge_list *el, float x0, float y0, float x1, float y1) {
    if (el->oom)
        return;
    if (el->count == el->cap) {
        uint32_t nc = el->cap == 0u ? 64u : el->cap * 2u;
        float *ne = (float *)realloc(el->e, (size_t)nc * 4u * sizeof(float));
        if (ne == (float *)0) {
            el->oom = 1;
            return;
        }
        el->e = ne;
        el->cap = nc;
    }
    el->e[el->count * 4u + 0u] = x0;
    el->e[el->count * 4u + 1u] = y0;
    el->e[el->count * 4u + 2u] = x1;
    el->e[el->count * 4u + 3u] = y1;
    el->count++;
}

/* Append a closed polygon, normalized to counter-clockwise winding so that
 * overlapping pieces of a stroke union never cancel under non-zero fill. */
static void fc_el_poly(fc_edge_list *el, const float *pts, uint32_t n) {
    uint32_t i;
    double area = 0.0;
    if (n < 3u)
        return;
    for (i = 0u; i < n; i++) {
        uint32_t j = (i + 1u) % n;
        area += (double)pts[i * 2u] * (double)pts[j * 2u + 1u] - (double)pts[j * 2u] * (double)pts[i * 2u + 1u];
    }
    if (fabs(area) < 1e-9)
        return;
    for (i = 0u; i < n; i++) {
        uint32_t j = (i + 1u) % n;
        uint32_t a = i, b = j;
        if (area < 0.0) {
            a = n - 1u - i;
            b = n - 1u - j;
        }
        fc_el_push(el, pts[a * 2u], pts[a * 2u + 1u], pts[b * 2u], pts[b * 2u + 1u]);
    }
}

static void fc_el_fan(fc_edge_list *el, float cx, float cy, float r, float a0, float a1, int steps) {
    float tri[6];
    int i;
    if (steps < 1)
        steps = 1;
    tri[0] = cx;
    tri[1] = cy;
    for (i = 0; i < steps; i++) {
        float t0 = a0 + (a1 - a0) * (float)i / (float)steps;
        float t1 = a0 + (a1 - a0) * (float)(i + 1) / (float)steps;
        tri[2] = cx + r * cosf(t0);
        tri[3] = cy + r * sinf(t0);
        tri[4] = cx + r * cosf(t1);
        tri[5] = cy + r * sinf(t1);
        fc_el_poly(el, tri, 3u);
    }
}

static void fc_el_circle(fc_edge_list *el, float cx, float cy, float r) {
    fc_el_fan(el, cx, cy, r, 0.0f, 2.0f * FC_PATH_PI, 32);
}

static void fc_el_square_at(fc_edge_list *el, float cx, float cy, float half) {
    float q[8];
    q[0] = cx - half; q[1] = cy - half;
    q[2] = cx + half; q[3] = cy - half;
    q[4] = cx + half; q[5] = cy + half;
    q[6] = cx - half; q[7] = cy + half;
    fc_el_poly(el, q, 4u);
}

static void fc_el_segment(fc_edge_list *el, float x0, float y0, float x1, float y1, float half) {
    float dx = x1 - x0, dy = y1 - y0;
    float len = sqrtf(dx * dx + dy * dy);
    float nx, ny;
    float q[8];
    if (!(len > 1e-6f))
        return;
    nx = -dy / len * half;
    ny = dx / len * half;
    q[0] = x0 + nx; q[1] = y0 + ny;
    q[2] = x1 + nx; q[3] = y1 + ny;
    q[4] = x1 - nx; q[5] = y1 - ny;
    q[6] = x0 - nx; q[7] = y0 - ny;
    fc_el_poly(el, q, 4u);
}

static void fc_el_join(fc_edge_list *el, float ax, float ay, float px, float py, float bx, float by,
                       float half, int join) {
    float d1x = px - ax, d1y = py - ay;
    float d2x = bx - px, d2y = by - py;
    float l1 = sqrtf(d1x * d1x + d1y * d1y);
    float l2 = sqrtf(d2x * d2x + d2y * d2y);
    float n1x, n1y, n2x, n2y, cross, o1x, o1y, o2x, o2y;
    if (!(l1 > 1e-6f) || !(l2 > 1e-6f))
        return;
    d1x /= l1; d1y /= l1;
    d2x /= l2; d2y /= l2;
    n1x = -d1y * half; n1y = d1x * half;
    n2x = -d2y * half; n2y = d2x * half;
    cross = d1x * d2y - d1y * d2x;
    if (fabsf(cross) < 1e-6f)
        return;
    if (cross > 0.0f) {
        o1x = -n1x; o1y = -n1y;
        o2x = -n2x; o2y = -n2y;
    } else {
        o1x = n1x; o1y = n1y;
        o2x = n2x; o2y = n2y;
    }
    if (join == FC_JOIN_ROUND) {
        float a1 = atan2f(o1y, o1x);
        float a2 = atan2f(o2y, o2x);
        float delta = a2 - a1;
        int steps;
        while (delta > FC_PATH_PI) delta -= 2.0f * FC_PATH_PI;
        while (delta < -FC_PATH_PI) delta += 2.0f * FC_PATH_PI;
        steps = (int)(fabsf(delta) * half * 1.5f);
        if (steps < 2) steps = 2;
        if (steps > 32) steps = 32;
        fc_el_fan(el, px, py, half, a1, a1 + delta, steps);
        return;
    }
    if (join == FC_JOIN_BEVEL) {
        float tri[6];
        tri[0] = px + o1x; tri[1] = py + o1y;
        tri[2] = px; tri[3] = py;
        tri[4] = px + o2x; tri[5] = py + o2y;
        fc_el_poly(el, tri, 3u);
        return;
    }
    {
        float mx = o1x + o2x, my = o1y + o2y;
        float ml = sqrtf(mx * mx + my * my);
        float denom, ratio;
        float tri[6];
        if (!(ml > 1e-6f)) {
            tri[0] = px + o1x; tri[1] = py + o1y;
            tri[2] = px; tri[3] = py;
            tri[4] = px + o2x; tri[5] = py + o2y;
            fc_el_poly(el, tri, 3u);
            return;
        }
        mx /= ml; my /= ml;
        denom = (mx * o1x + my * o1y) / half;
        if (!(denom > 1e-4f)) {
            tri[0] = px + o1x; tri[1] = py + o1y;
            tri[2] = px; tri[3] = py;
            tri[4] = px + o2x; tri[5] = py + o2y;
            fc_el_poly(el, tri, 3u);
            return;
        }
        ratio = 1.0f / denom;
        if (ratio > 4.0f) {
            tri[0] = px + o1x; tri[1] = py + o1y;
            tri[2] = px; tri[3] = py;
            tri[4] = px + o2x; tri[5] = py + o2y;
            fc_el_poly(el, tri, 3u);
            return;
        }
        tri[0] = px + o1x; tri[1] = py + o1y;
        tri[2] = px + mx * half * ratio; tri[3] = py + my * half * ratio;
        tri[4] = px + o2x; tri[5] = py + o2y;
        fc_el_poly(el, tri, 3u);
    }
}

static void fc_el_cap(fc_edge_list *el, float px, float py, float dx, float dy, float half, int cap) {
    float len = sqrtf(dx * dx + dy * dy);
    float ux, uy, nx, ny;
    if (!(len > 1e-6f))
        return;
    ux = dx / len;
    uy = dy / len;
    nx = -uy * half;
    ny = ux * half;
    if (cap == FC_CAP_SQUARE) {
        float q[8];
        q[0] = px + nx; q[1] = py + ny;
        q[2] = px + nx + ux * half; q[3] = py + ny + uy * half;
        q[4] = px - nx + ux * half; q[5] = py - ny + uy * half;
        q[6] = px - nx; q[7] = py - ny;
        fc_el_poly(el, q, 4u);
        return;
    }
    if (cap == FC_CAP_ROUND) {
        float ac = atan2f(uy, ux);
        fc_el_fan(el, px, py, half, ac - 0.5f * FC_PATH_PI, ac + 0.5f * FC_PATH_PI, 12);
        return;
    }
}

static void fc_stroke_sub(fc_edge_list *el, const fc_flat_sub *s, float half, int cap, int join) {
    uint32_t n = s->count, i;
    const float *p = s->pts;
    if (n == 0u)
        return;
    if (n == 1u) {
        if (cap == FC_CAP_ROUND)
            fc_el_circle(el, p[0], p[1], half);
        else if (cap == FC_CAP_SQUARE)
            fc_el_square_at(el, p[0], p[1], half);
        return;
    }
    for (i = 0u; i + 1u < n; i++)
        fc_el_segment(el, p[i * 2u], p[i * 2u + 1u], p[(i + 1u) * 2u], p[(i + 1u) * 2u + 1u], half);
    if (s->closed) {
        fc_el_segment(el, p[(n - 1u) * 2u], p[(n - 1u) * 2u + 1u], p[0], p[1], half);
        for (i = 0u; i < n; i++) {
            uint32_t prev = (i + n - 1u) % n;
            uint32_t next = (i + 1u) % n;
            fc_el_join(el, p[prev * 2u], p[prev * 2u + 1u], p[i * 2u], p[i * 2u + 1u],
                       p[next * 2u], p[next * 2u + 1u], half, join);
        }
    } else {
        for (i = 1u; i + 1u < n; i++) {
            fc_el_join(el, p[(i - 1u) * 2u], p[(i - 1u) * 2u + 1u], p[i * 2u], p[i * 2u + 1u],
                       p[(i + 1u) * 2u], p[(i + 1u) * 2u + 1u], half, join);
        }
        fc_el_cap(el, p[0], p[1], p[0] - p[2u], p[1] - p[3u], half, cap);
        fc_el_cap(el, p[(n - 1u) * 2u], p[(n - 1u) * 2u + 1u],
                  p[(n - 1u) * 2u] - p[(n - 2u) * 2u], p[(n - 1u) * 2u + 1u] - p[(n - 2u) * 2u + 1u], half, cap);
    }
}

void fc_canvas_stroke_path(fc_canvas *c, const fc_path *path, float width, fc_color color,
                           int cap, int join) {
    fc_flat_path fp;
    fc_edge_list el;
    fc_fill_ctx ctx;
    uint32_t i;
    int32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    float half;
    if (c == (fc_canvas *)0 || path == (const fc_path *)0)
        return;
    if (!(width > 0.0f) || !(color.a > 0.0f))
        return;
    if (fc_flatten_path(path, &fp) != 0)
        return;
    memset(&el, 0, sizeof(el));
    half = width * 0.5f;
    for (i = 0u; i < fp.count; i++)
        fc_stroke_sub(&el, &fp.subs[i], half, cap, join);
    if (!el.oom && el.count > 0u) {
        if (fc_canvas_effective_clip(c, &x0, &y0, &x1, &y1)) {
            memset(&ctx, 0, sizeof(ctx));
            ctx.c = c;
            ctx.color = color;
            ctx.gradient = 0;
            fc_rasterize_edges(el.e, el.count, FC_FILL_NONZERO, x0, y0, x1, y1, fc_fill_row, &ctx);
        }
    }
    if (el.e != (float *)0)
        free(el.e);
    fc_flat_free(&fp);
}
