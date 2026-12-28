/* fc_font_raster.cp — from-scratch grayscale glyph coverage rasterizer.
 *
 * Takes an fc_path (pixel units, y down, pen origin on the baseline) from
 * fc_font_glyf_path, flattens its quadratic curves and fills the outlines
 * with the non-zero winding rule, evaluating horizontal span coverage on
 * FC_RASTER_SUBSCAN sub-scanlines per row (anti-aliased alpha 0..255).
 *
 * fc_glyph_bitmap.left is the x offset from the pen origin to the bitmap's
 * left column; fc_glyph_bitmap.top is the y offset from the baseline to the
 * bitmap's top row (y grows down, so it is negative above the baseline).
 */
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include "fc_font_internal.hp"

#define FC_RASTER_SUBSCAN 4
#define FC_RASTER_MAX_PTS 200000u

typedef struct fc_edge {
    float x0, y0, x1, y1;
    int dir;
} fc_edge;

typedef struct fc_edges {
    fc_edge *items;
    uint32_t count;
    uint32_t cap;
} fc_edges;

static int edges_push(fc_edges *e, float x0, float y0, float x1, float y1) {
    fc_edge *it;
    if (e->count == e->cap) {
        uint32_t cap = e->cap ? e->cap * 2 : 256;
        fc_edge *next = (fc_edge *)realloc(e->items, (size_t)cap * sizeof(fc_edge));
        if (!next) return -1;
        e->items = next;
        e->cap = cap;
    }
    it = &e->items[e->count++];
    it->x0 = x0;
    it->y0 = y0;
    it->x1 = x1;
    it->y1 = y1;
    it->dir = y1 > y0 ? 1 : -1;
    return 0;
}

static void edges_line(fc_edges *e, float x0, float y0, float x1, float y1) {
    if (y0 == y1) return;
    (void)edges_push(e, x0, y0, x1, y1);
}

static int quad_steps(float x0, float y0, float cx, float cy, float x1, float y1) {
    float dx = x1 - x0, dy = y1 - y0;
    float chord = (float)sqrt((double)(dx * dx + dy * dy));
    float cdx = cx - (x0 + x1) * 0.5f, cdy = cy - (y0 + y1) * 0.5f;
    float bow = (float)sqrt((double)(cdx * cdx + cdy * cdy));
    float est = chord + bow * 2.0f;
    int n = (int)(est * 0.75f) + 2;
    if (n < 2) n = 2;
    if (n > 32) n = 32;
    return n;
}

static void edges_quad(fc_edges *e, float x0, float y0, float cx, float cy, float x1, float y1) {
    int n = quad_steps(x0, y0, cx, cy, x1, y1);
    float px = x0, py = y0;
    int i;
    for (i = 1; i <= n; i++) {
        float t = (float)i / (float)n;
        float mt = 1.0f - t;
        float nx = mt * mt * x0 + 2.0f * mt * t * cx + t * t * x1;
        float ny = mt * mt * y0 + 2.0f * mt * t * cy + t * t * y1;
        edges_line(e, px, py, nx, ny);
        px = nx;
        py = ny;
    }
}

static int flatten_path(const fc_path *path, fc_edges *edges) {
    uint32_t vi, pi = 0;
    float sx = 0.0f, sy = 0.0f, cx = 0.0f, cy = 0.0f;
    int have = 0;
    for (vi = 0; vi < path->verb_count; vi++) {
        uint8_t v = path->verbs[vi];
        if (v == FC_PATH_MOVE) {
            if (pi >= path->point_count) return -1;
            sx = cx = path->points[pi].x;
            sy = cy = path->points[pi].y;
            have = 1;
            pi += 1;
        } else if (v == FC_PATH_LINE) {
            if (pi >= path->point_count) return -1;
            if (have) edges_line(edges, cx, cy, path->points[pi].x, path->points[pi].y);
            cx = path->points[pi].x;
            cy = path->points[pi].y;
            pi += 1;
        } else if (v == FC_PATH_QUAD) {
            if (pi + 1 >= path->point_count) return -1;
            if (have) {
                edges_quad(edges, cx, cy, path->points[pi].x, path->points[pi].y,
                           path->points[pi + 1].x, path->points[pi + 1].y);
            }
            cx = path->points[pi + 1].x;
            cy = path->points[pi + 1].y;
            pi += 2;
        } else if (v == FC_PATH_CLOSE) {
            if (have) edges_line(edges, cx, cy, sx, sy);
            cx = sx;
            cy = sy;
        }
        if (edges->count > FC_RASTER_MAX_PTS) return -1;
    }
    return edges->count > 0 ? 0 : -1;
}

typedef struct fc_cross {
    float x;
    int dir;
} fc_cross;

static void sort_cross(fc_cross *a, int n) {
    int i, j;
    for (i = 1; i < n; i++) {
        fc_cross key = a[i];
        j = i - 1;
        while (j >= 0 && (a[j].x > key.x)) {
            a[j + 1] = a[j];
            j--;
        }
        a[j + 1] = key;
    }
}

int fc_font_rasterize_path(const fc_path *path, fc_glyph_bitmap *out) {
    fc_edges edges;
    float minx = 1e30f, miny = 1e30f, maxx = -1e30f, maxy = -1e30f;
    int left, top, w, h;
    CPLUS_NULLABLE float *cov = NULL;
    CPLUS_NULLABLE fc_cross *cross = NULL;
    uint32_t max_cross;
    int row, sub, ci, n;
    int rc = -1;
    if (!path || !out) return -1;
    memset(&edges, 0, sizeof(edges));
    if (flatten_path(path, &edges) != 0) {
        if (edges.items) free(edges.items);
        return -1;
    }
    {
        uint32_t i;
        for (i = 0; i < edges.count; i++) {
            fc_edge *e = &edges.items[i];
            if (e->x0 < minx) minx = e->x0;
            if (e->x0 > maxx) maxx = e->x0;
            if (e->x1 < minx) minx = e->x1;
            if (e->x1 > maxx) maxx = e->x1;
            if (e->y0 < miny) miny = e->y0;
            if (e->y0 > maxy) maxy = e->y0;
            if (e->y1 < miny) miny = e->y1;
            if (e->y1 > maxy) maxy = e->y1;
        }
    }
    left = (int)floor((double)minx);
    top = (int)floor((double)miny);
    {
        int right = (int)ceil((double)maxx);
        int bottom = (int)ceil((double)maxy);
        w = right - left;
        h = bottom - top;
    }
    if (w <= 0 || h <= 0) {
        free(edges.items);
        return -1;
    }
    if (w > 4096) w = 4096;
    if (h > 4096) h = 4096;
    cov = (float *)calloc((size_t)w * (size_t)h, sizeof(float));
    max_cross = edges.count + 2;
    cross = (fc_cross *)malloc((size_t)max_cross * sizeof(fc_cross));
    if (!cov || !cross) goto done;
    for (row = 0; row < h; row++) {
        float *rowcov = cov + (size_t)row * (size_t)w;
        for (sub = 0; sub < FC_RASTER_SUBSCAN; sub++) {
            float y = (float)top + (float)row + ((float)sub + 0.5f) / (float)FC_RASTER_SUBSCAN;
            n = 0;
            {
                uint32_t i;
                for (i = 0; i < edges.count; i++) {
                    fc_edge *e = &edges.items[i];
                    float lo = e->y0 < e->y1 ? e->y0 : e->y1;
                    float hi = e->y0 < e->y1 ? e->y1 : e->y0;
                    float t;
                    if (!(y >= lo && y < hi)) continue;
                    t = (y - e->y0) / (e->y1 - e->y0);
                    cross[n].x = e->x0 + t * (e->x1 - e->x0) - (float)left;
                    cross[n].dir = e->dir;
                    n++;
                }
            }
            if (n < 2) continue;
            sort_cross(cross, n);
            {
                int wind = 0;
                float span_start = 0.0f;
                int have_span = 0;
                for (ci = 0; ci < n; ci++) {
                    int prev = wind;
                    wind += cross[ci].dir;
                    if (prev == 0 && wind != 0) {
                        span_start = cross[ci].x;
                        have_span = 1;
                    } else if (prev != 0 && wind == 0 && have_span) {
                        float xa = span_start;
                        float xb = cross[ci].x;
                        int ia, ib, px;
                        if (xa > xb) {
                            float tmp = xa;
                            xa = xb;
                            xb = tmp;
                        }
                        if (xb <= 0.0f || xa >= (float)w) {
                            have_span = 0;
                            continue;
                        }
                        if (xa < 0.0f) xa = 0.0f;
                        if (xb > (float)w) xb = (float)w;
                        ia = (int)floor((double)xa);
                        ib = (int)floor((double)xb);
                        for (px = ia; px <= ib && px < w; px++) {
                            float x0 = (float)px > xa ? (float)px : xa;
                            float x1 = (float)(px + 1) < xb ? (float)(px + 1) : xb;
                            if (x1 > x0) rowcov[px] += (x1 - x0);
                        }
                        have_span = 0;
                    }
                }
            }
        }
    }
    out->w = (uint32_t)w;
    out->h = (uint32_t)h;
    out->left = left;
    out->top = top;
    out->advance = 0.0f;
    out->alpha = (unsigned char *)malloc((size_t)w * (size_t)h);
    if (!out->alpha) goto done;
    {
        float inv = 255.0f / (float)FC_RASTER_SUBSCAN;
        int i;
        size_t total = (size_t)w * (size_t)h;
        unsigned char *abuf = out->alpha;
        for (i = 0; i < (int)total; i++) {
            float a = cov[i] * inv;
            if (a < 0.0f) a = 0.0f;
            if (a > 255.0f) a = 255.0f;
            abuf[i] = (unsigned char)(a + 0.5f);
        }
    }
    rc = 0;
done:
    if (cov) free(cov);
    if (cross) free(cross);
    if (edges.items) free(edges.items);
    return rc;
}
