/* cb_raster_fill.cp — anti-aliased scanline path fill (nonzero + even-odd)
 * with rectangular clipping. 16 sub-scanlines per row for vertical coverage
 * and analytic horizontal coverage per span. */
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include "cb_raster_internal.hp"

#define CB_FILL_SUBROWS 16
#define CB_FLATTEN_TOLERANCE 0.25f

typedef struct CbFillEdge {
    float x0;
    float y0;
    float x1;
    float y1;
    int dir;
} CbFillEdge;

typedef struct CbCross {
    float x;
    int dir;
} CbCross;

static int cb_cross_cmp(const void *pa, const void *pb) {
    const CbCross *a = (const CbCross *)pa;
    const CbCross *b = (const CbCross *)pb;
    if (a->x < b->x) return -1;
    if (a->x > b->x) return 1;
    if (a->dir < b->dir) return -1;
    if (a->dir > b->dir) return 1;
    return 0;
}

static void cb_add_span(float *cov, int xlo, int xhi, float xa, float xb, float weight) {
    int ix0, ix1, px;
    if (xb <= xa) return;
    ix0 = (int)floorf(xa);
    ix1 = (int)floorf(xb);
    if (ix0 < xlo) ix0 = xlo;
    if (ix1 > xhi - 1) ix1 = xhi - 1;
    for (px = ix0; px <= ix1; px++) {
        float l = xa > (float)px ? xa : (float)px;
        float r = xb < (float)(px + 1) ? xb : (float)(px + 1);
        if (r > l) cov[px - xlo] += (r - l) * weight;
    }
}

void cb_canvas_fill_path_rule(CbCanvas *canvas, const CbPath *path, CbColor color,
                              const CbRect *clip, CbBlendMode mode, int even_odd) {
    CbFlatPath flat;
    CbFillEdge *edges;
    uint32_t edge_count = 0, edge_cap = 64;
    uint32_t ci;
    float minx = 0.0f, miny = 0.0f, maxx = 0.0f, maxy = 0.0f;
    int have_bounds = 0;
    int bx0 = 0, by0 = 0, bx1 = 0, by1 = 0;
    int py, px;

    if (!canvas || !canvas->pixels || !path) return;
    if (cb_flatten_path(path, CB_FLATTEN_TOLERANCE, &flat) != 0) {
        cb_flat_path_drop(&flat);
        return;
    }
    edges = (CbFillEdge *)malloc((size_t)edge_cap * sizeof(CbFillEdge));
    if (!edges) {
        cb_flat_path_drop(&flat);
        return;
    }
    /* Gather non-horizontal edges (all contours implicitly closed). */
    for (ci = 0; ci < flat.contours; ci++) {
        uint32_t st = flat.contour_start[ci];
        uint32_t cnt = flat.contour_count[ci];
        uint32_t k;
        if (cnt < 2u) continue;
        for (k = 0; k < cnt; k++) {
            uint32_t ia = st + k;
            uint32_t ib = st + ((k + 1u) % cnt);
            float ax = flat.xs[ia], ay = flat.ys[ia];
            float bx = flat.xs[ib], by = flat.ys[ib];
            float x0, y0, x1, y1;
            int dir;
            if (!isfinite(ax) || !isfinite(ay) || !isfinite(bx) || !isfinite(by)) continue;
            if (!have_bounds) {
                minx = maxx = ax;
                miny = maxy = ay;
                have_bounds = 1;
            }
            if (ax < minx) minx = ax;
            if (ax > maxx) maxx = ax;
            if (ay < miny) miny = ay;
            if (ay > maxy) maxy = ay;
            if (ay == by) continue;
            if (ay < by) {
                x0 = ax; y0 = ay; x1 = bx; y1 = by; dir = 1;
            } else {
                x0 = bx; y0 = by; x1 = ax; y1 = ay; dir = -1;
            }
            if (edge_count + 1u > edge_cap) {
                uint32_t cap = edge_cap * 2u;
                CbFillEdge *grown = (CbFillEdge *)realloc(edges, (size_t)cap * sizeof(CbFillEdge));
                if (!grown) {
                    free(edges);
                    cb_flat_path_drop(&flat);
                    return;
                }
                edges = grown;
                edge_cap = cap;
            }
            edges[edge_count].x0 = x0;
            edges[edge_count].y0 = y0;
            edges[edge_count].x1 = x1;
            edges[edge_count].y1 = y1;
            edges[edge_count].dir = dir;
            edge_count++;
        }
    }
    if (!have_bounds || edge_count == 0u) {
        free(edges);
        cb_flat_path_drop(&flat);
        return;
    }
    if (!cb_clip_bounds(canvas, clip, &bx0, &by0, &bx1, &by1)) {
        free(edges);
        cb_flat_path_drop(&flat);
        return;
    }
    {
        int fy0 = (int)floorf(miny);
        int fy1 = (int)ceilf(maxy);
        if (fy0 > by0) by0 = fy0;
        if (fy1 < by1) by1 = fy1;
        if (by1 <= by0) {
            free(edges);
            cb_flat_path_drop(&flat);
            return;
        }
    }
    {
    CbCross *crossings = (CbCross *)malloc((size_t)edge_count * sizeof(CbCross));
    float *cov = (float *)malloc((size_t)(bx1 - bx0) * sizeof(float));
    if (!crossings || !cov) {
        free(crossings);
        free(cov);
        free(edges);
        cb_flat_path_drop(&flat);
        return;
    }

    for (py = by0; py < by1; py++) {
        int sub;
        memset(cov, 0, (size_t)(bx1 - bx0) * sizeof(float));
        for (sub = 0; sub < CB_FILL_SUBROWS; sub++) {
            float ys = (float)py + ((float)sub + 0.5f) / (float)CB_FILL_SUBROWS;
            uint32_t n = 0;
            uint32_t k;
            int winding = 0;
            for (k = 0; k < edge_count; k++) {
                CbFillEdge *e = &edges[k];
                if (ys >= e->y0 && ys < e->y1) {
                    float t = (ys - e->y0) / (e->y1 - e->y0);
                    crossings[n].x = e->x0 + (e->x1 - e->x0) * t;
                    crossings[n].dir = e->dir;
                    n++;
                }
            }
            if (n < 2u) continue;
            qsort(crossings, (size_t)n, sizeof(CbCross), cb_cross_cmp);
            for (k = 0; k + 1u < n; k++) {
                int inside;
                winding += crossings[k].dir;
                inside = even_odd ? (winding & 1) : (winding != 0);
                if (inside) {
                    cb_add_span(cov, bx0, bx1, crossings[k].x, crossings[k + 1u].x,
                                1.0f / (float)CB_FILL_SUBROWS);
                }
            }
        }
        for (px = bx0; px < bx1; px++) {
            float c = cov[px - bx0];
            if (c <= 0.0f) continue;
            if (clip) {
                c *= cb_pixel_clip_coverage(clip, px, py);
                if (c <= 0.0f) continue;
            }
            if (c > 1.0f) c = 1.0f;
            cb_blend_pixel(canvas, px, py, color.r, color.g, color.b, color.a, c, mode);
        }
    }
    free(crossings);
    free(cov);
    }
    free(edges);
    cb_flat_path_drop(&flat);
}

void cb_canvas_fill_path(CbCanvas *canvas, const CbPath *path, CbColor color, const CbRect *clip,
                         CbBlendMode mode) {
    cb_canvas_fill_path_rule(canvas, path, color, clip, mode, 0);
}
