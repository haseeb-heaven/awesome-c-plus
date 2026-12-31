/* cb_font_glyf.cp — TrueType `loca`/`glyf` outlines (simple and composite).
 *
 * Points are decoded in font units, then emitted into a CbPath scaled by
 * size_px / unitsPerEm with y flipped so +y goes down (baseline origin at
 * the glyph's left side bearing start, matching cb_fonts.hp).
 */
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stddef.h>
#include <math.h>
#include "cb_font_internal.hp"












void glyf_simple(const uint8_t *d, size_t size, size_t off, size_t len, uint32_t n_contours, CbGlyfPoints *out) {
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
    points = (uint32_t)cb_font_u16(d + p + (size_t)(n_contours - 1) * 2) + 1u;
    if (points > CB_GLYF_MAX_POINTS || first + points > CB_GLYF_MAX_POINTS) return;
    for (i = 0; i < n_contours; i++) {
        uint32_t e = cb_font_u16(d + p + (size_t)i * 2);
        if (e < last || e >= points) {
            out->end_count = ends0;
            return;
        }
        last = e;
        if (out->push_end(first + e) != 0) {
            out->end_count = ends0;
            return;
        }
    }
    q = p + (size_t)n_contours * 2;
    if (q + 2 > stop) {
        out->end_count = ends0;
        return;
    }
    q += 2 + (size_t)cb_font_u16(d + q);
    flags = (uint8_t *)cb_alloc(points);
    if (!flags) {
        out->end_count = ends0;
        return;
    }
    flags_cap = 0;
    while (flags_cap < points) {
        uint8_t fl;
        if (q >= stop) {
            cb_free_mem(flags);
            out->end_count = ends0;
            return;
        }
        fl = d[q++];
        flags[flags_cap++] = fl;
        if ((fl & 8u) != 0) {
            uint8_t rep;
            if (q >= stop) {
                cb_free_mem(flags);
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
    if (out->reserve(points) != 0) {
        cb_free_mem(flags);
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
            x += (int32_t)cb_font_i16(d + q);
            q += 2;
        }
        out->xs[out->count] = (float)x;
        out->on[out->count] = (uint8_t)((fl & 1u) != 0);
        out->count++;
    }
    if (out->count != first + points) {
        out->count = first;
        out->end_count = ends0;
        cb_free_mem(flags);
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
                y += (int32_t)cb_font_i16(d + q);
                q += 2;
            }
            out->ys[first + i] = (float)y;
        }
        if (!ok) {
            out->count = first;
            out->end_count = ends0;
        }
    }
    cb_free_mem(flags);
}


int glyf_read_part(const uint8_t *d, size_t size, size_t stop, size_t at, CbGlyfPart *p) {
    uint16_t flags;
    size_t q = at + 4;
    if (at + 4 > stop) return 0;
    flags = cb_font_u16(d + at);
    p->flags = flags;
    p->glyph = cb_font_u16(d + at + 2);
    p->a1 = 0;
    p->a2 = 0;
    p->xx = 1.0f;
    p->xy = 0.0f;
    p->yx = 0.0f;
    p->yy = 1.0f;
    if ((flags & 1u) != 0) {
        if (q + 4 > stop) return 0;
        if ((flags & 2u) != 0) {
            p->a1 = (int32_t)cb_font_i16(d + q);
            p->a2 = (int32_t)cb_font_i16(d + q + 2);
        } else {
            p->a1 = (int32_t)cb_font_u16(d + q);
            p->a2 = (int32_t)cb_font_u16(d + q + 2);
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
        p->xx = cb_f2dot14(d + q);
        p->yy = p->xx;
        q += 2;
    } else if ((flags & 0x40u) != 0) {
        if (q + 4 > stop) return 0;
        p->xx = cb_f2dot14(d + q);
        p->yy = cb_f2dot14(d + q + 2);
        q += 4;
    } else if ((flags & 0x80u) != 0) {
        if (q + 8 > stop) return 0;
        p->xx = cb_f2dot14(d + q);
        p->yx = cb_f2dot14(d + q + 2);
        p->xy = cb_f2dot14(d + q + 4);
        p->yy = cb_f2dot14(d + q + 6);
        q += 8;
    }
    p->next = q;
    (void)size;
    return 1;
}

void glyf_place_part(const CbGlyfPart *p, uint32_t start, uint32_t from, CbGlyfPoints *out) {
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





void glyf_contour_to_path(const CbGlyfPoints *c, uint32_t first, uint32_t n, float k, CbPath *out) {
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
    cb_path_move_to(out, sx, sy);
    for (j = 0; j < count; j++) {
        uint32_t i = first + (from + j) % n;
        float x = c->xs[i] * k;
        float y = -c->ys[i] * k;
        if (c->on[i]) {
            if (held) cb_path_quad_to(out, hx, hy, x, y);
            else cb_path_line_to(out, x, y);
            held = 0;
        } else {
            if (held) cb_path_quad_to(out, hx, hy, (hx + x) * 0.5f, (hy + y) * 0.5f);
            hx = x;
            hy = y;
            held = 1;
        }
    }
    if (held) cb_path_quad_to(out, hx, hy, sx, sy);
    cb_path_close(out);
}




