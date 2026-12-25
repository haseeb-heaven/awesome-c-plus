/*
 * mandelbrot.h — Mandelbrot set renderer with smooth 256-entry palette.
 * Writes 0x00RRGGBB pixels into a caller buffer; deterministic.
 */
#ifndef MANDELBROT_H
#define MANDELBROT_H
#include <stdint.h>
#include <math.h>

static inline int mandelbrot_escape(double cr, double ci, int max_iter) {
    double zr = 0, zi = 0;
    int i = 0;
    while (i < max_iter) {
        double zr2 = zr * zr, zi2 = zi * zi;
        if (zr2 + zi2 > 4.0) break;
        zi = 2.0 * zr * zi + ci;
        zr = zr2 - zi2 + cr;
        i++;
    }
    return i;
}
static inline uint32_t mandelbrot_palette(int iter, int max_iter) {
    if (iter >= max_iter) return 0x000000;
    double k = (double)iter / (double)max_iter;
    double r = 9.0 * (1 - k) * k * k * k;
    double g = 15.0 * (1 - k) * (1 - k) * k * k;
    double b = 8.5 * (1 - k) * (1 - k) * (1 - k) * k;
    int ri = (int)(r * 255.0), gi = (int)(g * 255.0), bi = (int)(b * 255.0);
    if (ri > 255) ri = 255; if (gi > 255) gi = 255; if (bi > 255) bi = 255;
    return ((uint32_t)ri << 16) | ((uint32_t)gi << 8) | (uint32_t)bi;
}
/* Returns number of pixels that escaped (outside the set). */
static inline int mandelbrot_render(uint32_t *px, int w, int h, double cx, double cy, double zoom, int max_iter) {
    int escaped = 0;
    double span = 3.2 / zoom;
    for (int y = 0; y < h; y++) {
        double ci = cy + ((double)y - 0.5 * h) / (double)h * span;
        for (int x = 0; x < w; x++) {
            double cr = cx + ((double)x - 0.5 * w) / (double)w * span * ((double)w / (double)h);
            int it = mandelbrot_escape(cr, ci, max_iter);
            if (it < max_iter) escaped++;
            px[(size_t)y * (size_t)w + (size_t)x] = mandelbrot_palette(it, max_iter);
        }
    }
    return escaped;
}
#endif
