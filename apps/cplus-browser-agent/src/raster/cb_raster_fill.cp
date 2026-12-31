/* cb_raster_fill.cp — scanline path fill helpers plus the public wrappers.
 * The anti-aliased nonzero/even-odd fill lives on CbCanvas::fill_path_rule
 * in cb_raster.hp; this unit provides the span/crossing helpers it calls. */
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include "cb_raster_internal.hp"

int cb_cross_cmp(const void *pa, const void *pb) {
    const CbCross *a = (const CbCross *)pa;
    const CbCross *b = (const CbCross *)pb;
    if (a->x < b->x) return -1;
    if (a->x > b->x) return 1;
    if (a->dir < b->dir) return -1;
    if (a->dir > b->dir) return 1;
    return 0;
}

void cb_add_span(float *cov, int xlo, int xhi, float xa, float xb, float weight) {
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

void cb_canvas_fill_path_rule(CbCanvas *canvas, const CbPath *path, CbColor color,
                              const CbRect *clip, CbBlendMode mode, int even_odd) {
    if (canvas) canvas->fill_path_rule(path, color, clip, mode, even_odd);
}

void cb_canvas_fill_path(CbCanvas *canvas, const CbPath *path, CbColor color, const CbRect *clip,
                         CbBlendMode mode) {
    if (canvas) canvas->fill_path(path, color, clip, mode);
}
