/* cb_raster_path.cp — CbPath construction, arcs and curve flattening. */
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include "cb_raster_internal.hp"

#define CB_PI 3.14159265358979323846f

static int cb_path_reserve_verbs(CbPath *path, uint32_t extra) {
    uint32_t need, cap;
    uint8_t *grown;
    if (!path) return -1;
    need = path->verb_count + extra;
    if (need <= path->verb_capacity) return 0;
    cap = path->verb_capacity ? path->verb_capacity : 16u;
    while (cap < need) cap *= 2u;
    grown = (uint8_t *)realloc(path->verbs, (size_t)cap);
    if (!grown) return -1;
    path->verbs = grown;
    path->verb_capacity = cap;
    return 0;
}

static int cb_path_reserve_points(CbPath *path, uint32_t extra) {
    uint32_t need, cap;
    CbPoint *grown;
    if (!path) return -1;
    need = path->point_count + extra;
    if (need <= path->point_capacity) return 0;
    cap = path->point_capacity ? path->point_capacity : 16u;
    while (cap < need) cap *= 2u;
    grown = (CbPoint *)realloc(path->points, (size_t)cap * sizeof(CbPoint));
    if (!grown) return -1;
    path->points = grown;
    path->point_capacity = cap;
    return 0;
}

static int cb_path_push_verb(CbPath *path, uint8_t verb) {
    if (cb_path_reserve_verbs(path, 1u) != 0) return -1;
    path->verbs[path->verb_count++] = verb;
    return 0;
}

static int cb_path_push_point(CbPath *path, float x, float y) {
    CbPoint *p;
    if (cb_path_reserve_points(path, 1u) != 0) return -1;
    p = &path->points[path->point_count++];
    p->x = x;
    p->y = y;
    return 0;
}

void cb_path_init(CbPath *path) {
    if (!path) return;
    memset(path, 0, sizeof(*path));
}

void cb_path_drop(CbPath *path) {
    if (!path) return;
    free(path->verbs);
    free(path->points);
    memset(path, 0, sizeof(*path));
}

void cb_path_clear(CbPath *path) {
    if (!path) return;
    path->verb_count = 0;
    path->point_count = 0;
}

int cb_path_move_to(CbPath *path, float x, float y) {
    if (!path) return -1;
    if (cb_path_push_verb(path, CB_PATH_MOVE) != 0) return -1;
    return cb_path_push_point(path, x, y);
}

int cb_path_line_to(CbPath *path, float x, float y) {
    if (!path) return -1;
    if (cb_path_push_verb(path, CB_PATH_LINE) != 0) return -1;
    return cb_path_push_point(path, x, y);
}

int cb_path_quad_to(CbPath *path, float cx, float cy, float x, float y) {
    if (!path) return -1;
    if (cb_path_push_verb(path, CB_PATH_QUAD) != 0) return -1;
    if (cb_path_push_point(path, cx, cy) != 0) return -1;
    return cb_path_push_point(path, x, y);
}

int cb_path_cubic_to(CbPath *path, float c1x, float c1y, float c2x, float c2y, float x, float y) {
    if (!path) return -1;
    if (cb_path_push_verb(path, CB_PATH_CUBIC) != 0) return -1;
    if (cb_path_push_point(path, c1x, c1y) != 0) return -1;
    if (cb_path_push_point(path, c2x, c2y) != 0) return -1;
    return cb_path_push_point(path, x, y);
}

int cb_path_close(CbPath *path) {
    if (!path) return -1;
    return cb_path_push_verb(path, CB_PATH_CLOSE);
}

int cb_path_rect(CbPath *path, const CbRect *rect) {
    float x0, y0, x1, y1;
    if (!path || !rect) return -1;
    x0 = rect->x;
    y0 = rect->y;
    x1 = rect->x + rect->w;
    y1 = rect->y + rect->h;
    if (x1 < x0) { float t = x0; x0 = x1; x1 = t; }
    if (y1 < y0) { float t = y0; y0 = y1; y1 = t; }
    if (x1 <= x0 || y1 <= y0) return 0;
    if (cb_path_move_to(path, x0, y0) != 0) return -1;
    if (cb_path_line_to(path, x1, y0) != 0) return -1;
    if (cb_path_line_to(path, x1, y1) != 0) return -1;
    if (cb_path_line_to(path, x0, y1) != 0) return -1;
    return cb_path_close(path);
}

int cb_path_round_rect(CbPath *path, const CbRect *rect, float radius) {
    float x0, y0, x1, y1, r, mx, my, k;
    if (!path || !rect) return -1;
    x0 = rect->x;
    y0 = rect->y;
    x1 = rect->x + rect->w;
    y1 = rect->y + rect->h;
    if (x1 < x0) { float t = x0; x0 = x1; x1 = t; }
    if (y1 < y0) { float t = y0; y0 = y1; y1 = t; }
    mx = (x1 - x0) * 0.5f;
    my = (y1 - y0) * 0.5f;
    if (mx <= 0.0f || my <= 0.0f) return 0;
    if (radius <= 0.0f) return cb_path_rect(path, rect);
    r = radius;
    if (r > mx) r = mx;
    if (r > my) r = my;
    k = r * 0.5522847498f; /* cubic circle constant */
    if (cb_path_move_to(path, x0 + r, y0) != 0) return -1;
    if (cb_path_line_to(path, x1 - r, y0) != 0) return -1;
    if (cb_path_cubic_to(path, x1 - r + k, y0, x1, y0 + r - k, x1, y0 + r) != 0) return -1;
    if (cb_path_line_to(path, x1, y1 - r) != 0) return -1;
    if (cb_path_cubic_to(path, x1, y1 - r + k, x1 - r + k, y1, x1 - r, y1) != 0) return -1;
    if (cb_path_line_to(path, x0 + r, y1) != 0) return -1;
    if (cb_path_cubic_to(path, x0 + r - k, y1, x0, y1 - r + k, x0, y1 - r) != 0) return -1;
    if (cb_path_line_to(path, x0, y0 + r) != 0) return -1;
    if (cb_path_cubic_to(path, x0, y0 + r - k, x0 + r - k, y0, x0 + r, y0) != 0) return -1;
    return cb_path_close(path);
}

/* Elliptical arc as cubic segments. Positive sweep is clockwise in device
 * coordinates (y down), matching the upstream raster contract. */
int cb_path_arc(CbPath *path, float cx, float cy, float rx, float ry,
                float start_angle, float sweep) {
    int segments, i;
    float step, angle, px, py;
    if (!path) return -1;
    if (sweep == 0.0f || rx == 0.0f || ry == 0.0f) return 0;
    if (fabsf(sweep) > 2.0f * CB_PI * 4.0f) sweep = (sweep < 0.0f ? -1.0f : 1.0f) * 2.0f * CB_PI * 4.0f;
    segments = (int)ceilf(fabsf(sweep) / (CB_PI * 0.5f));
    if (segments < 1) segments = 1;
    step = sweep / (float)segments;
    px = cx + rx * cosf(start_angle);
    py = cy + ry * sinf(start_angle);
    if (path->verb_count == 0 || path->verbs[path->verb_count - 1] == CB_PATH_CLOSE) {
        if (cb_path_move_to(path, px, py) != 0) return -1;
    } else if (cb_path_line_to(path, px, py) != 0) {
        return -1;
    }
    for (i = 0; i < segments; i++) {
        float a0 = start_angle + step * (float)i;
        float a1 = a0 + step;
        float k = 4.0f / 3.0f * tanf(step * 0.25f);
        float x0 = cx + rx * cosf(a0);
        float y0 = cy + ry * sinf(a0);
        float x1 = cx + rx * cosf(a1);
        float y1 = cy + ry * sinf(a1);
        float d0x = -rx * sinf(a0) * k;
        float d0y = ry * cosf(a0) * k;
        float d1x = -rx * sinf(a1) * k;
        float d1y = ry * cosf(a1) * k;
        if (cb_path_cubic_to(path, x0 + d0x, y0 + d0y, x1 - d1x, y1 - d1y, x1, y1) != 0) return -1;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Flattening                                                          */
/* ------------------------------------------------------------------ */

static int cb_flat_append_point(CbFlatPath *flat, float x, float y) {
    if (flat->count + 1u > flat->capacity) {
        uint32_t cap = flat->capacity ? flat->capacity * 2u : 32u;
        float *nx = (float *)realloc(flat->xs, (size_t)cap * sizeof(float));
        float *ny = (float *)realloc(flat->ys, (size_t)cap * sizeof(float));
        if (!nx || !ny) {
            if (nx) flat->xs = nx;
            if (ny) flat->ys = ny;
            return -1;
        }
        flat->xs = nx;
        flat->ys = ny;
        flat->capacity = cap;
    }
    flat->xs[flat->count] = x;
    flat->ys[flat->count] = y;
    flat->count++;
    return 0;
}

static int cb_flat_start_contour(CbFlatPath *flat, float x, float y) {
    if (flat->contours + 1u > flat->contour_capacity) {
        uint32_t cap = flat->contour_capacity ? flat->contour_capacity * 2u : 8u;
        uint32_t *ns = (uint32_t *)realloc(flat->contour_start, (size_t)cap * sizeof(uint32_t));
        uint32_t *nc = (uint32_t *)realloc(flat->contour_count, (size_t)cap * sizeof(uint32_t));
        uint8_t *ncl = (uint8_t *)realloc(flat->contour_closed, (size_t)cap);
        if (!ns || !nc || !ncl) {
            if (ns) flat->contour_start = ns;
            if (nc) flat->contour_count = nc;
            if (ncl) flat->contour_closed = ncl;
            return -1;
        }
        flat->contour_start = ns;
        flat->contour_count = nc;
        flat->contour_closed = ncl;
        flat->contour_capacity = cap;
    }
    flat->contour_start[flat->contours] = flat->count;
    flat->contour_count[flat->contours] = 1u;
    flat->contour_closed[flat->contours] = 0;
    flat->contours++;
    return cb_flat_append_point(flat, x, y);
}

static int cb_flat_add_point(CbFlatPath *flat, float x, float y) {
    if (flat->contours == 0) return cb_flat_start_contour(flat, x, y);
    flat->contour_count[flat->contours - 1u]++;
    return cb_flat_append_point(flat, x, y);
}

static void cb_flat_quad_rec(CbFlatPath *flat, float x0, float y0, float cx, float cy,
                             float x1, float y1, float tol, int depth) {
    float mx = 0.5f * (x0 + x1);
    float my = 0.5f * (y0 + y1);
    float dx = cx - mx;
    float dy = cy - my;
    if (depth >= 12 || (dx * dx + dy * dy) <= tol * tol) {
        cb_flat_add_point(flat, x1, y1);
        return;
    }
    {
        float c0x = 0.5f * (x0 + cx);
        float c0y = 0.5f * (y0 + cy);
        float c1x = 0.5f * (cx + x1);
        float c1y = 0.5f * (cy + y1);
        float mdx = 0.5f * (c0x + c1x);
        float mdy = 0.5f * (c0y + c1y);
        cb_flat_quad_rec(flat, x0, y0, c0x, c0y, mdx, mdy, tol, depth + 1);
        cb_flat_quad_rec(flat, mdx, mdy, c1x, c1y, x1, y1, tol, depth + 1);
    }
}

static void cb_flat_cubic_rec(CbFlatPath *flat, float x0, float y0, float c1x, float c1y,
                              float c2x, float c2y, float x1, float y1, float tol, int depth) {
    float dx = x1 - x0;
    float dy = y1 - y0;
    float len2 = dx * dx + dy * dy;
    float d1, d2, flatness = 0.0f;
    if (len2 > 1e-9f) {
        d1 = fabsf((c1x - x1) * dy - (c1y - y1) * dx);
        d2 = fabsf((c2x - x1) * dy - (c2y - y1) * dx);
        flatness = (d1 > d2 ? d1 : d2) / sqrtf(len2);
    } else {
        float ax = c1x - x0, ay = c1y - y0;
        float bx = c2x - x0, by = c2y - y0;
        d1 = sqrtf(ax * ax + ay * ay);
        d2 = sqrtf(bx * bx + by * by);
        flatness = d1 > d2 ? d1 : d2;
    }
    if (depth >= 14 || flatness <= tol) {
        cb_flat_add_point(flat, x1, y1);
        return;
    }
    {
        float abx = 0.5f * (x0 + c1x), aby = 0.5f * (y0 + c1y);
        float bcx = 0.5f * (c1x + c2x), bcy = 0.5f * (c1y + c2y);
        float cdx = 0.5f * (c2x + x1), cdy = 0.5f * (c2y + y1);
        float abcx = 0.5f * (abx + bcx), abcy = 0.5f * (aby + bcy);
        float bcdx = 0.5f * (bcx + cdx), bcdy = 0.5f * (bcy + cdy);
        float mx = 0.5f * (abcx + bcdx), my = 0.5f * (abcy + bcdy);
        cb_flat_cubic_rec(flat, x0, y0, abx, aby, abcx, abcy, mx, my, tol, depth + 1);
        cb_flat_cubic_rec(flat, mx, my, bcdx, bcdy, cdx, cdy, x1, y1, tol, depth + 1);
    }
}

int cb_flatten_path(const CbPath *path, float tolerance, CbFlatPath *out) {
    uint32_t vi, pi;
    float cx = 0.0f, cy = 0.0f;
    float sx = 0.0f, sy = 0.0f;
    int have_current = 0;
    int in_contour = 0;
    if (!out) return -1;
    memset(out, 0, sizeof(*out));
    if (!path) return 0;
    if (tolerance <= 0.0f) tolerance = 0.25f;
    pi = 0;
    for (vi = 0; vi < path->verb_count; vi++) {
        uint8_t verb = path->verbs[vi];
        if (verb == CB_PATH_MOVE) {
            if (pi >= path->point_count) break;
            cx = path->points[pi].x;
            cy = path->points[pi].y;
            pi++;
            sx = cx;
            sy = cy;
            have_current = 1;
            in_contour = 1;
            if (cb_flat_start_contour(out, cx, cy) != 0) return -1;
        } else if (verb == CB_PATH_LINE) {
            float x, y;
            if (pi >= path->point_count) break;
            x = path->points[pi].x;
            y = path->points[pi].y;
            pi++;
            if (!in_contour) {
                if (cb_flat_start_contour(out, have_current ? cx : 0.0f, have_current ? cy : 0.0f) != 0) return -1;
                in_contour = 1;
            }
            if (cb_flat_add_point(out, x, y) != 0) return -1;
            cx = x;
            cy = y;
            have_current = 1;
        } else if (verb == CB_PATH_QUAD) {
            float qx, qy, x, y;
            if (pi + 1u >= path->point_count) break;
            qx = path->points[pi].x;
            qy = path->points[pi].y;
            x = path->points[pi + 1u].x;
            y = path->points[pi + 1u].y;
            pi += 2u;
            if (!in_contour) {
                if (cb_flat_start_contour(out, have_current ? cx : 0.0f, have_current ? cy : 0.0f) != 0) return -1;
                in_contour = 1;
            }
            cb_flat_quad_rec(out, cx, cy, qx, qy, x, y, tolerance, 0);
            cx = x;
            cy = y;
            have_current = 1;
        } else if (verb == CB_PATH_CUBIC) {
            float c1x, c1y, c2x, c2y, x, y;
            if (pi + 2u >= path->point_count) break;
            c1x = path->points[pi].x;
            c1y = path->points[pi].y;
            c2x = path->points[pi + 1u].x;
            c2y = path->points[pi + 1u].y;
            x = path->points[pi + 2u].x;
            y = path->points[pi + 2u].y;
            pi += 3u;
            if (!in_contour) {
                if (cb_flat_start_contour(out, have_current ? cx : 0.0f, have_current ? cy : 0.0f) != 0) return -1;
                in_contour = 1;
            }
            cb_flat_cubic_rec(out, cx, cy, c1x, c1y, c2x, c2y, x, y, tolerance, 0);
            cx = x;
            cy = y;
            have_current = 1;
        } else if (verb == CB_PATH_CLOSE) {
            if (in_contour) {
                uint32_t ci = out->contours - 1u;
                uint32_t st = out->contour_start[ci];
                uint32_t cnt = out->contour_count[ci];
                if (cnt >= 2u) {
                    float lx = out->xs[out->count - 1u];
                    float ly = out->ys[out->count - 1u];
                    float fx = out->xs[st];
                    float fy = out->ys[st];
                    if (lx != fx || ly != fy) {
                        if (cb_flat_add_point(out, fx, fy) != 0) return -1;
                    }
                    cx = fx;
                    cy = fy;
                }
                out->contour_closed[ci] = 1;
                in_contour = 0;
            }
        }
    }
    return 0;
}

void cb_flat_path_drop(CbFlatPath *flat) {
    if (!flat) return;
    free(flat->xs);
    free(flat->ys);
    free(flat->contour_start);
    free(flat->contour_count);
    free(flat->contour_closed);
    memset(flat, 0, sizeof(*flat));
}
