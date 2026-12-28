/* fc_font_glyf.cp — TrueType `loca`/`glyf` outlines (simple and composite).
 *
 * Points are decoded in font units, then emitted into an fc_path scaled by
 * size_px / unitsPerEm with y flipped so +y goes down (pen origin on the
 * baseline at the glyph's left side bearing).
 */
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stddef.h>
#include <math.h>
#include "fc_font_internal.hp"

#define FC_GLYF_MAX_POINTS 10000u
#define FC_GLYF_MAX_PARTS 64u
#define FC_GLYF_MAX_DEPTH 8u

typedef struct FcGlyfPoints {
    float *xs;
    float *ys;
    uint8_t *on;
    uint32_t count;
    uint32_t cap;
    uint32_t *ends;
    uint32_t end_count;
    uint32_t end_cap;
} FcGlyfPoints;

static void gp_free(FcGlyfPoints *p) {
    if (p->xs) free(p->xs);
    if (p->ys) free(p->ys);
    if (p->on) free(p->on);
    if (p->ends) free(p->ends);
    memset(p, 0, sizeof(*p));
}

static int gp_reserve(FcGlyfPoints *p, uint32_t extra) {
    uint32_t need = p->count + extra;
    uint32_t cap;
    if (need > FC_GLYF_MAX_POINTS) return -1;
    if (need <= p->cap) return 0;
    cap = p->cap ? p->cap : 64;
    while (cap < need) cap *= 2;
    if (cap > FC_GLYF_MAX_POINTS) cap = FC_GLYF_MAX_POINTS;
    {
        float *nx = (float *)realloc(p->xs, (size_t)cap * sizeof(float));
        float *ny;
        uint8_t *no;
        if (!nx) return -1;
        p->xs = nx;
        ny = (float *)realloc(p->ys, (size_t)cap * sizeof(float));
        if (!ny) return -1;
        p->ys = ny;
        no = (uint8_t *)realloc(p->on, (size_t)cap * sizeof(uint8_t));
        if (!no) return -1;
        p->on = no;
        p->cap = cap;
    }
    return 0;
}

static int gp_push_end(FcGlyfPoints *p, uint32_t end) {
    if (p->end_count == p->end_cap) {
        uint32_t ncap = p->end_cap ? p->end_cap * 2 : 16;
        uint32_t *next = (uint32_t *)realloc(p->ends, (size_t)ncap * sizeof(uint32_t));
        if (!next) return -1;
        p->ends = next;
        p->end_cap = ncap;
    }
    p->ends[p->end_count++] = end;
    return 0;
}

static float fc_f2dot14(const uint8_t *p) {
    return (float)fc_font_i16(p) / 16384.0f;
}

static int glyf_slice(const fc_font_face *f, uint32_t gid, size_t *out_off, size_t *out_len) {
    const uint8_t *d = f->data;
    size_t size = f->data_size;
    uint32_t a, b;
    if (!d || f->loca.length == 0 || f->glyf.length == 0) return 0;
    if (f->num_glyphs > 0 && gid >= f->num_glyphs) return 0;
    if (f->loca_long) {
        size_t at = (size_t)f->loca.offset + (size_t)gid * 4;
        if (at + 8 > (size_t)f->loca.offset + f->loca.length || at + 8 > size) return 0;
        a = fc_font_u32(d + at);
        b = fc_font_u32(d + at + 4);
    } else {
        size_t at = (size_t)f->loca.offset + (size_t)gid * 2;
        if (at + 4 > (size_t)f->loca.offset + f->loca.length || at + 4 > size) return 0;
        a = (uint32_t)fc_font_u16(d + at) * 2u;
        b = (uint32_t)fc_font_u16(d + at + 2) * 2u;
    }
    if (b <= a || a >= f->glyf.length) return 0;
    if (b > f->glyf.length) b = f->glyf.length;
    *out_off = (size_t)f->glyf.offset + a;
    *out_len = (size_t)(b - a);
    return 1;
}

static void glyf_simple(const uint8_t *d, size_t size, size_t off, size_t len, uint32_t n_contours,
                        FcGlyfPoints *out) {
    size_t p = off + 10;
    size_t stop = off + len;
    size_t ends0 = out->end_count;
    uint32_t first = out->count;
    uint32_t points, i;
    uint32_t last = 0;
    size_t q;
    uint8_t *flags;
    uint32_t flags_cap = 0;
    int32_t x = 0, y = 0;
    if (n_contours == 0) return;
    if (p + (size_t)n_contours * 2 > stop) return;
    points = (uint32_t)fc_font_u16(d + p + (size_t)(n_contours - 1) * 2) + 1u;
    if (points > FC_GLYF_MAX_POINTS || first + points > FC_GLYF_MAX_POINTS) return;
    for (i = 0; i < n_contours; i++) {
        uint32_t e = fc_font_u16(d + p + (size_t)i * 2);
        if (e < last || e >= points) {
            out->end_count = ends0;
            return;
        }
        last = e;
        if (gp_push_end(out, first + e) != 0) {
            out->end_count = ends0;
            return;
        }
    }
    q = p + (size_t)n_contours * 2;
    if (q + 2 > stop) {
        out->end_count = ends0;
        return;
    }
    q += 2 + (size_t)fc_font_u16(d + q);
    flags = (uint8_t *)malloc(points);
    if (!flags) {
        out->end_count = ends0;
        return;
    }
    flags_cap = 0;
    while (flags_cap < points) {
        uint8_t fl;
        if (q >= stop) {
            free(flags);
            out->end_count = ends0;
            return;
        }
        fl = d[q++];
        flags[flags_cap++] = fl;
        if ((fl & 8u) != 0) {
            uint8_t rep;
            if (q >= stop) {
                free(flags);
                out->end_count = ends0;
                return;
            }
            rep = d[q++];
            while (rep > 0 && flags_cap < points) {
                flags[flags_cap++] = fl;
                rep--;
            }
        }
    }
    if (gp_reserve(out, points) != 0) {
        free(flags);
        out->end_count = ends0;
        return;
    }
    for (i = 0; i < points; i++) {
        uint8_t fl = flags[i];
        if ((fl & 2u) != 0) {
            int32_t v;
            if (q >= stop) break;
            v = (int32_t)d[q++];
            x += (fl & 16u) != 0 ? v : -v;
        } else if ((fl & 16u) == 0) {
            if (q + 2 > stop) break;
            x += (int32_t)fc_font_i16(d + q);
            q += 2;
        }
        out->xs[out->count] = (float)x;
        out->on[out->count] = (uint8_t)((fl & 1u) != 0);
        out->count++;
    }
    if (out->count != first + points) {
        out->count = first;
        out->end_count = ends0;
        free(flags);
        return;
    }
    {
        int ok = 1;
        for (i = 0; i < points; i++) {
            uint8_t fl = flags[i];
            if ((fl & 4u) != 0) {
                int32_t v;
                if (q >= stop) {
                    ok = 0;
                    break;
                }
                v = (int32_t)d[q++];
                y += (fl & 32u) != 0 ? v : -v;
            } else if ((fl & 32u) == 0) {
                if (q + 2 > stop) {
                    ok = 0;
                    break;
                }
                y += (int32_t)fc_font_i16(d + q);
                q += 2;
            }
            out->ys[first + i] = (float)y;
        }
        if (!ok) {
            out->count = first;
            out->end_count = ends0;
        }
    }
    free(flags);
}

static void glyf_points(const fc_font_face *f, uint32_t gid, uint32_t depth, uint32_t *budget,
                        FcGlyfPoints *out);

typedef struct FcGlyfPart {
    uint32_t glyph;
    uint32_t flags;
    int32_t a1;
    int32_t a2;
    float xx, xy, yx, yy;
    size_t next;
} FcGlyfPart;

static int glyf_read_part(const uint8_t *d, size_t size, size_t stop, size_t at, FcGlyfPart *p) {
    uint16_t flags;
    size_t q = at + 4;
    if (at + 4 > stop) return 0;
    flags = fc_font_u16(d + at);
    p->flags = flags;
    p->glyph = fc_font_u16(d + at + 2);
    p->a1 = 0;
    p->a2 = 0;
    p->xx = 1.0f;
    p->xy = 0.0f;
    p->yx = 0.0f;
    p->yy = 1.0f;
    if ((flags & 1u) != 0) {
        if (q + 4 > stop) return 0;
        if ((flags & 2u) != 0) {
            p->a1 = (int32_t)fc_font_i16(d + q);
            p->a2 = (int32_t)fc_font_i16(d + q + 2);
        } else {
            p->a1 = (int32_t)fc_font_u16(d + q);
            p->a2 = (int32_t)fc_font_u16(d + q + 2);
        }
        q += 4;
    } else {
        if (q + 2 > stop) return 0;
        if ((flags & 2u) != 0) {
            p->a1 = (int32_t)(int8_t)d[q];
            p->a2 = (int32_t)(int8_t)d[q + 1];
        } else {
            p->a1 = (int32_t)d[q];
            p->a2 = (int32_t)d[q + 1];
        }
        q += 2;
    }
    if ((flags & 8u) != 0) {
        if (q + 2 > stop) return 0;
        p->xx = fc_f2dot14(d + q);
        p->yy = p->xx;
        q += 2;
    } else if ((flags & 0x40u) != 0) {
        if (q + 4 > stop) return 0;
        p->xx = fc_f2dot14(d + q);
        p->yy = fc_f2dot14(d + q + 2);
        q += 4;
    } else if ((flags & 0x80u) != 0) {
        if (q + 8 > stop) return 0;
        p->xx = fc_f2dot14(d + q);
        p->yx = fc_f2dot14(d + q + 2);
        p->xy = fc_f2dot14(d + q + 4);
        p->yy = fc_f2dot14(d + q + 6);
        q += 8;
    }
    p->next = q;
    (void)size;
    return 1;
}

static void glyf_place_part(const FcGlyfPart *p, uint32_t start, uint32_t from, FcGlyfPoints *out) {
    uint32_t n = out->count;
    uint32_t i;
    float dx = (float)p->a1;
    float dy = (float)p->a2;
    int plain = p->xx == 1.0f && p->yy == 1.0f && p->xy == 0.0f && p->yx == 0.0f;
    if (!plain) {
        for (i = from; i < n; i++) {
            float x = out->xs[i];
            float y = out->ys[i];
            out->xs[i] = x * p->xx + y * p->xy;
            out->ys[i] = x * p->yx + y * p->yy;
        }
    }
    if ((p->flags & 2u) == 0) {
        uint32_t a = start + (uint32_t)p->a1;
        uint32_t b = from + (uint32_t)p->a2;
        if (a >= from || b >= n) return;
        dx = out->xs[a] - out->xs[b];
        dy = out->ys[a] - out->ys[b];
    } else if ((p->flags & 0x800u) != 0 && !plain) {
        dx = dx * (float)sqrt((double)(p->xx * p->xx + p->yx * p->yx));
        dy = dy * (float)sqrt((double)(p->xy * p->xy + p->yy * p->yy));
    }
    if (dx != 0.0f || dy != 0.0f) {
        for (i = from; i < n; i++) {
            out->xs[i] += dx;
            out->ys[i] += dy;
        }
    }
}

static void glyf_composite(const fc_font_face *f, const uint8_t *d, size_t size, size_t off, size_t len,
                           uint32_t depth, uint32_t *budget, FcGlyfPoints *out) {
    size_t q = off + 10;
    size_t stop = off + len;
    uint32_t start = out->count;
    if (stop > size) stop = size;
    while (q + 4 <= stop && *budget > 0) {
        FcGlyfPart part;
        uint32_t from;
        if (!glyf_read_part(d, size, stop, q, &part)) break;
        q = part.next;
        from = out->count;
        glyf_points(f, part.glyph, depth + 1, budget, out);
        glyf_place_part(&part, start, from, out);
        if ((part.flags & 0x20u) == 0) break;
    }
}

static void glyf_points(const fc_font_face *f, uint32_t gid, uint32_t depth, uint32_t *budget,
                        FcGlyfPoints *out) {
    size_t off = 0, len = 0;
    const uint8_t *d;
    int16_t n;
    if (!f || !f->data || depth > FC_GLYF_MAX_DEPTH || *budget == 0) return;
    if (!glyf_slice(f, gid, &off, &len)) return;
    if (len < 10) return;
    *budget -= 1;
    d = f->data;
    n = fc_font_i16(d + off);
    if (n > 0) glyf_simple(d, f->data_size, off, len, (uint32_t)n, out);
    else if (n < 0) glyf_composite(f, d, f->data_size, off, len, depth, budget, out);
}

static int path_push(fc_path *p, uint8_t verb, const fc_path_point *pts, uint32_t n) {
    if (p->verb_count == p->verb_cap) {
        uint32_t cap = p->verb_cap ? p->verb_cap * 2 : 16;
        uint8_t *next = (uint8_t *)realloc(p->verbs, cap);
        if (!next) return -1;
        p->verbs = next;
        p->verb_cap = cap;
    }
    if (n > 0) {
        if (p->point_count + n > p->point_cap) {
            uint32_t cap = p->point_cap ? p->point_cap * 2 : 32;
            fc_path_point *next;
            while (cap < p->point_count + n) cap *= 2;
            next = (fc_path_point *)realloc(p->points, (size_t)cap * sizeof(fc_path_point));
            if (!next) return -1;
            p->points = next;
            p->point_cap = cap;
        }
        memcpy(p->points + p->point_count, pts, (size_t)n * sizeof(fc_path_point));
        p->point_count += n;
    }
    p->verbs[p->verb_count++] = verb;
    return 0;
}

static void path_move(fc_path *p, float x, float y) {
    fc_path_point pt;
    pt.x = x;
    pt.y = y;
    (void)path_push(p, FC_PATH_MOVE, &pt, 1);
}

static void path_line(fc_path *p, float x, float y) {
    fc_path_point pt;
    pt.x = x;
    pt.y = y;
    (void)path_push(p, FC_PATH_LINE, &pt, 1);
}

static void path_quad(fc_path *p, float cx, float cy, float x, float y) {
    fc_path_point pts[2];
    pts[0].x = cx;
    pts[0].y = cy;
    pts[1].x = x;
    pts[1].y = y;
    (void)path_push(p, FC_PATH_QUAD, pts, 2);
}

static void path_close(fc_path *p) {
    (void)path_push(p, FC_PATH_CLOSE, (const fc_path_point *)0, 0);
}

static void glyf_contour_to_path(const FcGlyfPoints *c, uint32_t first, uint32_t n, float k,
                                 fc_path *out) {
    uint32_t s = 0;
    float sx = 0.0f, sy = 0.0f;
    uint32_t from = 0;
    uint32_t count = n;
    uint32_t j;
    int held = 0;
    float hx = 0.0f, hy = 0.0f;
    while (s < n && !c->on[first + s]) s++;
    if (s < n) {
        sx = c->xs[first + s] * k;
        sy = -c->ys[first + s] * k;
        from = s + 1;
        count = n - 1;
    } else {
        sx = (c->xs[first] + c->xs[first + n - 1]) * 0.5f * k;
        sy = -(c->ys[first] + c->ys[first + n - 1]) * 0.5f * k;
    }
    path_move(out, sx, sy);
    for (j = 0; j < count; j++) {
        uint32_t i = first + (from + j) % n;
        float x = c->xs[i] * k;
        float y = -c->ys[i] * k;
        if (c->on[i]) {
            if (held) path_quad(out, hx, hy, x, y);
            else path_line(out, x, y);
            held = 0;
        } else {
            if (held) path_quad(out, hx, hy, (hx + x) * 0.5f, (hy + y) * 0.5f);
            hx = x;
            hy = y;
            held = 1;
        }
    }
    if (held) path_quad(out, hx, hy, sx, sy);
    path_close(out);
}

int fc_font_glyf_path(const fc_font_face *face, uint32_t gid, float scale, fc_path *out) {
    FcGlyfPoints pts;
    uint32_t budget = FC_GLYF_MAX_PARTS;
    uint32_t first = 0;
    uint32_t e;
    if (!face || !face->data || !out) return -1;
    if (face->glyf.length == 0 || face->loca.length == 0) return -1;
    memset(&pts, 0, sizeof(pts));
    glyf_points(face, gid, 0, &budget, &pts);
    if (pts.count == 0) {
        gp_free(&pts);
        return -1;
    }
    for (e = 0; e < pts.end_count; e++) {
        uint32_t last = pts.ends[e];
        if (last >= pts.count) break;
        if (last >= first) {
            uint32_t n = last - first + 1;
            if (n >= 2) glyf_contour_to_path(&pts, first, n, scale, out);
        }
        first = last + 1;
    }
    gp_free(&pts);
    if (out->verb_count == 0) return -1;
    return 0;
}

int fc_font_glyf_bbox(const fc_font_face *face, uint32_t gid, int32_t box[4]) {
    size_t off = 0, len = 0;
    const uint8_t *d;
    if (!face || !face->data || !box) return 0;
    if (!glyf_slice(face, gid, &off, &len)) return 0;
    if (len < 10) return 0;
    d = face->data;
    box[0] = (int32_t)fc_font_i16(d + off + 2);
    box[1] = (int32_t)fc_font_i16(d + off + 4);
    box[2] = (int32_t)fc_font_i16(d + off + 6);
    box[3] = (int32_t)fc_font_i16(d + off + 8);
    return 1;
}
