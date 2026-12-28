/* cb_raster_stroke.cp — stroke outlines: dashes, caps, joins and filling the
 * expanded outline with the shared anti-aliased path filler. */
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include "cb_raster_internal.hp"

#define CB_PI 3.14159265358979323846f

typedef struct CbPts {
    float *xs;
    float *ys;
    uint32_t n;
    uint32_t cap;
} CbPts;

static void cb_pts_init(CbPts *p) {
    memset(p, 0, sizeof(*p));
}

static void cb_pts_free(CbPts *p) {
    free(p->xs);
    free(p->ys);
    memset(p, 0, sizeof(*p));
}

static void cb_pts_push(CbPts *p, float x, float y) {
    if (p->n + 1u > p->cap) {
        uint32_t cap = p->cap ? p->cap * 2u : 32u;
        float *nx = (float *)realloc(p->xs, (size_t)cap * sizeof(float));
        float *ny = (float *)realloc(p->ys, (size_t)cap * sizeof(float));
        if (!nx || !ny) {
            if (nx) p->xs = nx;
            if (ny) p->ys = ny;
            return;
        }
        p->xs = nx;
        p->ys = ny;
        p->cap = cap;
    }
    p->xs[p->n] = x;
    p->ys[p->n] = y;
    p->n++;
}

static float cb_wrap_pi(float a) {
    while (a > CB_PI) a -= 2.0f * CB_PI;
    while (a < -CB_PI) a += 2.0f * CB_PI;
    return a;
}

static float cb_join_miter_limit(const CbStrokeStyle *style) {
    if (style->miter_limit > 0.0f && isfinite(style->miter_limit)) {
        if (style->miter_limit < 1.0f) return 1.0f;
        return style->miter_limit;
    }
    return 4.0f;
}

static void cb_join(CbPts *out, float vx, float vy, float ax, float ay, float bx, float by,
                    float dpx, float dpy, float dnx, float dny, float h, CbLineJoin join,
                    float miter_limit) {
    if (join == CB_JOIN_ROUND) {
        float a0 = atan2f(ay - vy, ax - vx);
        float a1 = atan2f(by - vy, bx - vx);
        float delta = cb_wrap_pi(a1 - a0);
        int steps = (int)ceilf(fabsf(delta) / (CB_PI / 8.0f));
        int k;
        if (steps < 1) steps = 1;
        cb_pts_push(out, ax, ay);
        for (k = 1; k < steps; k++) {
            float a = a0 + delta * ((float)k / (float)steps);
            cb_pts_push(out, vx + h * cosf(a), vy + h * sinf(a));
        }
        cb_pts_push(out, bx, by);
    } else if (join == CB_JOIN_MITER) {
        float det = dpx * dny - dpy * dnx;
        if (fabsf(det) < 1e-6f) {
            cb_pts_push(out, bx, by);
            return;
        }
        {
            float t = ((bx - ax) * dny - (by - ay) * dnx) / det;
            float mx = ax + dpx * t;
            float my = ay + dpy * t;
            float ex = mx - vx;
            float ey = my - vy;
            if (sqrtf(ex * ex + ey * ey) <= miter_limit * h) {
                cb_pts_push(out, mx, my);
            } else {
                cb_pts_push(out, ax, ay);
                cb_pts_push(out, bx, by);
            }
        }
    } else {
        /* bevel */
        cb_pts_push(out, ax, ay);
        cb_pts_push(out, bx, by);
    }
}

static void cb_emit_poly(CbPath *path, const CbPts *pts) {
    uint32_t i;
    if (pts->n < 3u) return;
    cb_path_move_to(path, pts->xs[0], pts->ys[0]);
    for (i = 1u; i < pts->n; i++) {
        cb_path_line_to(path, pts->xs[i], pts->ys[i]);
    }
    cb_path_close(path);
}

static void cb_emit_poly_rev(CbPath *path, const CbPts *pts) {
    uint32_t i;
    if (pts->n < 3u) return;
    cb_path_move_to(path, pts->xs[pts->n - 1u], pts->ys[pts->n - 1u]);
    for (i = pts->n - 1u; i > 0u; i--) {
        cb_path_line_to(path, pts->xs[i - 1u], pts->ys[i - 1u]);
    }
    cb_path_close(path);
}

static void cb_build_frames(const float *qx, const float *qy, uint32_t m, float *dx, float *dy,
                            float *nx, float *ny) {
    uint32_t i;
    for (i = 0; i < m; i++) {
        float ex = qx[i + 1u] - qx[i];
        float ey = qy[i + 1u] - qy[i];
        float len = sqrtf(ex * ex + ey * ey);
        if (len > 1e-9f) {
            dx[i] = ex / len;
            dy[i] = ey / len;
        } else {
            dx[i] = 1.0f;
            dy[i] = 0.0f;
        }
        nx[i] = -dy[i];
        ny[i] = dx[i];
    }
}

/* Polygon for one open polyline q[0..n-1]. */
static void cb_stroke_polyline(CbPath *out, const float *qx, const float *qy, uint32_t n, float h,
                               CbLineCap cap, CbLineJoin join, float miter_limit) {
    float *dx, *dy, *nx, *ny;
    uint32_t m, i;
    CbPts left, right, poly;
    cb_pts_init(&left);
    cb_pts_init(&right);
    cb_pts_init(&poly);
    if (n == 0u) return;
    if (n == 1u) {
        /* Zero-length subpath: round draws a disc, square a 2h box, butt nothing. */
        if (cap == CB_CAP_ROUND) {
            int k;
            for (k = 0; k < 16; k++) {
                float a = 2.0f * CB_PI * (float)k / 16.0f;
                cb_pts_push(&poly, qx[0] + h * cosf(a), qy[0] + h * sinf(a));
            }
            cb_emit_poly(out, &poly);
        } else if (cap == CB_CAP_SQUARE) {
            cb_pts_push(&poly, qx[0] - h, qy[0] - h);
            cb_pts_push(&poly, qx[0] + h, qy[0] - h);
            cb_pts_push(&poly, qx[0] + h, qy[0] + h);
            cb_pts_push(&poly, qx[0] - h, qy[0] + h);
            cb_emit_poly(out, &poly);
        }
        cb_pts_free(&left);
        cb_pts_free(&right);
        cb_pts_free(&poly);
        return;
    }
    m = n - 1u;
    dx = (float *)malloc((size_t)m * sizeof(float));
    dy = (float *)malloc((size_t)m * sizeof(float));
    nx = (float *)malloc((size_t)m * sizeof(float));
    ny = (float *)malloc((size_t)m * sizeof(float));
    if (!dx || !dy || !nx || !ny) {
        free(dx); free(dy); free(nx); free(ny);
        cb_pts_free(&left);
        cb_pts_free(&right);
        cb_pts_free(&poly);
        return;
    }
    cb_build_frames(qx, qy, m, dx, dy, nx, ny);

    /* Left side (+normal) and right side (-normal), forward. */
    cb_pts_push(&left, qx[0] + nx[0] * h, qy[0] + ny[0] * h);
    cb_pts_push(&right, qx[0] - nx[0] * h, qy[0] - ny[0] * h);
    for (i = 1u; i < m; i++) {
        cb_join(&left, qx[i], qy[i], qx[i] + nx[i - 1u] * h, qy[i] + ny[i - 1u] * h,
                qx[i] + nx[i] * h, qy[i] + ny[i] * h, dx[i - 1u], dy[i - 1u], dx[i], dy[i], h,
                join, miter_limit);
        cb_join(&right, qx[i], qy[i], qx[i] - nx[i - 1u] * h, qy[i] - ny[i - 1u] * h,
                qx[i] - nx[i] * h, qy[i] - ny[i] * h, dx[i - 1u], dy[i - 1u], dx[i], dy[i], h,
                join, miter_limit);
    }
    cb_pts_push(&left, qx[m] + nx[m - 1u] * h, qy[m] + ny[m - 1u] * h);
    cb_pts_push(&right, qx[m] - nx[m - 1u] * h, qy[m] - ny[m - 1u] * h);

    /* Polygon: left forward, end cap, right backward, start cap. */
    for (i = 0; i < left.n; i++) cb_pts_push(&poly, left.xs[i], left.ys[i]);
    {
        float ex = qx[m], ey = qy[m], ddx = dx[m - 1u], ddy = dy[m - 1u];
        float lnx = nx[m - 1u], lny = ny[m - 1u];
        if (cap == CB_CAP_SQUARE) {
            cb_pts_push(&poly, ex + lnx * h + ddx * h, ey + lny * h + ddy * h);
            cb_pts_push(&poly, ex - lnx * h + ddx * h, ey - lny * h + ddy * h);
        } else if (cap == CB_CAP_ROUND) {
            float a0 = atan2f(lny, lnx);
            float am = atan2f(ddy, ddx);
            float delta = cb_wrap_pi(am - a0);
            float sign = delta >= 0.0f ? 1.0f : -1.0f;
            int k, steps = 8;
            for (k = 1; k < steps; k++) {
                float a = a0 + sign * CB_PI * ((float)k / (float)steps);
                cb_pts_push(&poly, ex + h * cosf(a), ey + h * sinf(a));
            }
        }
    }
    for (i = right.n; i > 0u; i--) cb_pts_push(&poly, right.xs[i - 1u], right.ys[i - 1u]);
    {
        float sx = qx[0], sy = qy[0], ddx = dx[0], ddy = dy[0];
        float lnx = nx[0], lny = ny[0];
        if (cap == CB_CAP_SQUARE) {
            cb_pts_push(&poly, sx - lnx * h - ddx * h, sy - lny * h - ddy * h);
            cb_pts_push(&poly, sx + lnx * h - ddx * h, sy + lny * h - ddy * h);
        } else if (cap == CB_CAP_ROUND) {
            float a0 = atan2f(-lny, -lnx);
            float am = atan2f(-ddy, -ddx);
            float delta = cb_wrap_pi(am - a0);
            float sign = delta >= 0.0f ? 1.0f : -1.0f;
            int k, steps = 8;
            for (k = 1; k < steps; k++) {
                float a = a0 + sign * CB_PI * ((float)k / (float)steps);
                cb_pts_push(&poly, sx + h * cosf(a), sy + h * sinf(a));
            }
        }
    }

    cb_emit_poly(out, &poly);
    free(dx); free(dy); free(nx); free(ny);
    cb_pts_free(&left);
    cb_pts_free(&right);
    cb_pts_free(&poly);
}

/* Closed loop contour q[0..n-1] with q[n-1] == q[0]: emit outer + inner loops. */
static void cb_stroke_loop(CbPath *out, const float *qx, const float *qy, uint32_t n, float h,
                           CbLineJoin join, float miter_limit) {
    float *dx, *dy, *nx, *ny;
    uint32_t m, i;
    CbPts side;
    int sgn;
    if (n < 3u) return;
    m = n - 1u;
    dx = (float *)malloc((size_t)m * sizeof(float));
    dy = (float *)malloc((size_t)m * sizeof(float));
    nx = (float *)malloc((size_t)m * sizeof(float));
    ny = (float *)malloc((size_t)m * sizeof(float));
    if (!dx || !dy || !nx || !ny) {
        free(dx); free(dy); free(nx); free(ny);
        return;
    }
    cb_build_frames(qx, qy, m, dx, dy, nx, ny);
    for (sgn = 1; sgn >= -1; sgn -= 2) {
        float s = (float)sgn;
        cb_pts_init(&side);
        cb_pts_push(&side, qx[0] + s * nx[0] * h, qy[0] + s * ny[0] * h);
        for (i = 1u; i < m; i++) {
            cb_join(&side, qx[i], qy[i], qx[i] + s * nx[i - 1u] * h, qy[i] + s * ny[i - 1u] * h,
                    qx[i] + s * nx[i] * h, qy[i] + s * ny[i] * h, dx[i - 1u], dy[i - 1u], dx[i],
                    dy[i], h, join, miter_limit);
        }
        /* Wrap join at q0 between the last segment and the first. */
        cb_join(&side, qx[0], qy[0], qx[0] + s * nx[m - 1u] * h, qy[0] + s * ny[m - 1u] * h,
                qx[0] + s * nx[0] * h, qy[0] + s * ny[0] * h, dx[m - 1u], dy[m - 1u], dx[0], dy[0],
                h, join, miter_limit);
        if (sgn > 0) {
            cb_emit_poly(out, &side);
        } else {
            cb_emit_poly_rev(out, &side);
        }
        cb_pts_free(&side);
    }
    free(dx); free(dy); free(nx); free(ny);
}

static uint32_t cb_filter_polyline(const float *in_x, const float *in_y, uint32_t n, float *out_x,
                                   float *out_y) {
    uint32_t i, k = 0;
    for (i = 0; i < n; i++) {
        if (k == 0u || in_x[i] != out_x[k - 1u] || in_y[i] != out_y[k - 1u]) {
            out_x[k] = in_x[i];
            out_y[k] = in_y[i];
            k++;
        }
    }
    return k;
}

static uint32_t cb_dash_pattern(const CbStrokeStyle *style, float *pat) {
    uint32_t count = style->dash_count;
    uint32_t i, n;
    float total = 0.0f;
    if (count > 8u) count = 8u;
    if (count == 0u) return 0u;
    n = (count % 2u == 0u) ? count : count * 2u;
    for (i = 0; i < n; i++) {
        float v = style->dash[i % count];
        if (!isfinite(v) || v < 0.0f) v = 0.0f;
        pat[i] = v;
        total += v;
    }
    if (total <= 1e-6f) return 0u;
    return n;
}

static void cb_dash_contour(CbPath *out, const float *qx, const float *qy, uint32_t n, float h,
                            const float *pat, uint32_t pat_n, CbLineCap cap, CbLineJoin join,
                            float miter_limit) {
    CbPts piece;
    uint32_t seg, di = 0;
    int on = 1;
    float remain = pat[0];
    float *fx, *fy;
    uint32_t m;
    cb_pts_init(&piece);
    if (n < 2u) return;
    for (seg = 0; seg + 1u < n; seg++) {
        float sx = qx[seg], sy = qy[seg];
        float ex = qx[seg + 1u], ey = qy[seg + 1u];
        float len = sqrtf((ex - sx) * (ex - sx) + (ey - sy) * (ey - sy));
        float t = 0.0f;
        int guard = 0;
        if (len <= 1e-9f) continue;
        while (t < len - 1e-6f && guard++ < 200000) {
            float take, xa, ya, xb, yb;
            if (remain <= 1e-6f) {
                di = (di + 1u) % pat_n;
                on = !on;
                remain = pat[di];
                if (remain <= 1e-6f) continue;
            }
            take = remain < (len - t) ? remain : (len - t);
            xa = sx + (ex - sx) * (t / len);
            ya = sy + (ey - sy) * (t / len);
            xb = sx + (ex - sx) * ((t + take) / len);
            yb = sy + (ey - sy) * ((t + take) / len);
            if (on) {
                if (piece.n == 0u) cb_pts_push(&piece, xa, ya);
                cb_pts_push(&piece, xb, yb);
            }
            t += take;
            remain -= take;
            if (remain <= 1e-6f) {
                if (on && piece.n >= 2u) {
                    cb_stroke_polyline(out, piece.xs, piece.ys, piece.n, h, cap, join, miter_limit);
                }
                piece.n = 0u;
                di = (di + 1u) % pat_n;
                on = !on;
                remain = pat[di];
            }
        }
    }
    if (on && piece.n >= 2u) {
        cb_stroke_polyline(out, piece.xs, piece.ys, piece.n, h, cap, join, miter_limit);
    }
    cb_pts_free(&piece);
    (void)fx;
    (void)fy;
    (void)m;
}

void cb_canvas_stroke_path(CbCanvas *canvas, const CbPath *path, const CbStrokeStyle *style,
                           const CbRect *clip, CbBlendMode mode) {
    CbFlatPath flat;
    CbPath outline;
    float h, miter_limit;
    float pat[16];
    uint32_t pat_n;
    uint32_t ci;
    if (!canvas || !canvas->pixels || !path || !style) return;
    if (!isfinite(style->width)) return;
    if (cb_flatten_path(path, 0.2f, &flat) != 0) {
        cb_flat_path_drop(&flat);
        return;
    }
    if (flat.contours == 0u) {
        cb_flat_path_drop(&flat);
        return;
    }
    h = (style->width > 0.0f ? style->width : 1.0f) * 0.5f;
    miter_limit = cb_join_miter_limit(style);
    pat_n = cb_dash_pattern(style, pat);
    cb_path_init(&outline);
    for (ci = 0; ci < flat.contours; ci++) {
        uint32_t st = flat.contour_start[ci];
        uint32_t cnt = flat.contour_count[ci];
        int closed = flat.contour_closed[ci] != 0u;
        float *fx, *fy;
        uint32_t fn;
        if (cnt < 2u) continue;
        fx = (float *)malloc((size_t)(cnt + 1u) * sizeof(float));
        fy = (float *)malloc((size_t)(cnt + 1u) * sizeof(float));
        if (!fx || !fy) {
            free(fx);
            free(fy);
            continue;
        }
        fn = cb_filter_polyline(flat.xs + st, flat.ys + st, cnt, fx, fy);
        if (closed) {
            if (fn == 0u || fx[0] != fx[fn - 1u] || fy[0] != fy[fn - 1u]) {
                if (fn >= 1u && fn < cnt + 1u) {
                    fx[fn] = fx[0];
                    fy[fn] = fy[0];
                    fn++;
                }
            }
        }
        if (fn >= 2u) {
            if (pat_n > 0u) {
                cb_dash_contour(&outline, fx, fy, fn, h, pat, pat_n, style->cap, style->join,
                                miter_limit);
            } else if (closed) {
                cb_stroke_loop(&outline, fx, fy, fn, h, style->join, miter_limit);
            } else {
                cb_stroke_polyline(&outline, fx, fy, fn, h, style->cap, style->join, miter_limit);
            }
        } else if (pat_n == 0u && fn == 1u && !closed) {
            cb_stroke_polyline(&outline, fx, fy, 1u, h, style->cap, style->join, miter_limit);
        }
        free(fx);
        free(fy);
    }
    if (outline.verb_count > 0u) {
        cb_canvas_fill_path_rule(canvas, &outline, style->color, clip, mode, 0);
    }
    cb_path_drop(&outline);
    cb_flat_path_drop(&flat);
}

void cb_canvas_draw_line(CbCanvas *canvas, float x0, float y0, float x1, float y1,
                         const CbStrokeStyle *style, CbBlendMode mode) {
    CbPath path;
    CbRect full;
    if (!style || !canvas) return;
    cb_path_init(&path);
    cb_path_move_to(&path, x0, y0);
    cb_path_line_to(&path, x1, y1);
    full = cb_rect_make(0.0f, 0.0f, (float)canvas->width, (float)canvas->height);
    cb_canvas_stroke_path(canvas, &path, style, &full, mode);
    cb_path_drop(&path);
}
