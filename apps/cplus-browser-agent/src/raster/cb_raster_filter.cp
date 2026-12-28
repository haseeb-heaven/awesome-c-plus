/* cb_raster_filter.cp — separable Gaussian blur (premultiplied) and alpha mask. */
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include "cb_raster_internal.hp"

static void cb_rect_region(const CbCanvas *canvas, const CbRect *rect, int *x0, int *y0, int *x1,
                           int *y1) {
    int rx0 = 0, ry0 = 0, rx1 = (int)canvas->width, ry1 = (int)canvas->height;
    if (rect) {
        rx0 = (int)floorf(rect->x);
        ry0 = (int)floorf(rect->y);
        rx1 = (int)ceilf(rect->x + rect->w);
        ry1 = (int)ceilf(rect->y + rect->h);
    }
    if (rx0 < 0) rx0 = 0;
    if (ry0 < 0) ry0 = 0;
    if (rx1 > (int)canvas->width) rx1 = (int)canvas->width;
    if (ry1 > (int)canvas->height) ry1 = (int)canvas->height;
    if (rx1 < rx0) rx1 = rx0;
    if (ry1 < ry0) ry1 = ry0;
    *x0 = rx0;
    *y0 = ry0;
    *x1 = rx1;
    *y1 = ry1;
}

static uint8_t cb_filter_u8(float v) {
    int i;
    if (v <= 0.0f) return 0;
    if (v >= 1.0f) return 255;
    i = (int)(v * 255.0f + 0.5f);
    if (i < 0) i = 0;
    if (i > 255) i = 255;
    return (uint8_t)i;
}

void cb_canvas_blur(CbCanvas *canvas, const CbRect *rect, float sigma) {
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0, w, h, radius, k;
    float *src, *tmp, *kernel;
    float sum = 0.0f;
    int x, y, i;
    const float pi = 3.14159265358979323846f;
    if (!canvas || !canvas->pixels) return;
    if (!isfinite(sigma) || sigma <= 0.0f) return;
    cb_rect_region(canvas, rect, &x0, &y0, &x1, &y1);
    w = x1 - x0;
    h = y1 - y0;
    if (w <= 0 || h <= 0) return;
    if (sigma > 512.0f) sigma = 512.0f;
    radius = (int)ceilf(sigma * 3.0f);
    if (radius > 4096) radius = 4096;
    if (radius < 1) return;
    kernel = (float *)malloc((size_t)(radius * 2 + 1) * sizeof(float));
    src = (float *)malloc((size_t)w * (size_t)h * 4u * sizeof(float));
    tmp = (float *)malloc((size_t)w * (size_t)h * 4u * sizeof(float));
    if (!kernel || !src || !tmp) {
        free(kernel);
        free(src);
        free(tmp);
        return;
    }
    for (k = -radius; k <= radius; k++) {
        float v = expf(-(float)(k * k) / (2.0f * sigma * sigma));
        kernel[k + radius] = v;
        sum += v;
    }
    for (k = 0; k <= radius * 2; k++) kernel[k] /= sum;

    /* Load premultiplied region. */
    for (y = 0; y < h; y++) {
        for (x = 0; x < w; x++) {
            const uint8_t *p = canvas->pixels + (size_t)(y0 + y) * canvas->stride +
                               (size_t)(x0 + x) * 4u;
            float a = (float)p[3] / 255.0f;
            float *d = src + ((size_t)y * w + x) * 4u;
            d[0] = (float)p[0] / 255.0f * a;
            d[1] = (float)p[1] / 255.0f * a;
            d[2] = (float)p[2] / 255.0f * a;
            d[3] = a;
        }
    }
    /* Horizontal pass. */
    for (y = 0; y < h; y++) {
        for (x = 0; x < w; x++) {
            float acc0 = 0.0f, acc1 = 0.0f, acc2 = 0.0f, acc3 = 0.0f;
            for (k = -radius; k <= radius; k++) {
                int sx = x + k;
                const float *s;
                float wt;
                if (sx < 0) sx = 0;
                if (sx >= w) sx = w - 1;
                s = src + ((size_t)y * w + sx) * 4u;
                wt = kernel[k + radius];
                acc0 += s[0] * wt;
                acc1 += s[1] * wt;
                acc2 += s[2] * wt;
                acc3 += s[3] * wt;
            }
            {
                float *d = tmp + ((size_t)y * w + x) * 4u;
                d[0] = acc0;
                d[1] = acc1;
                d[2] = acc2;
                d[3] = acc3;
            }
        }
    }
    /* Vertical pass + store unpremultiplied. */
    for (y = 0; y < h; y++) {
        for (x = 0; x < w; x++) {
            float acc0 = 0.0f, acc1 = 0.0f, acc2 = 0.0f, acc3 = 0.0f;
            uint8_t *o;
            for (k = -radius; k <= radius; k++) {
                int sy = y + k;
                const float *s;
                float wt;
                if (sy < 0) sy = 0;
                if (sy >= h) sy = h - 1;
                s = tmp + ((size_t)sy * w + x) * 4u;
                wt = kernel[k + radius];
                acc0 += s[0] * wt;
                acc1 += s[1] * wt;
                acc2 += s[2] * wt;
                acc3 += s[3] * wt;
            }
            o = canvas->pixels + (size_t)(y0 + y) * canvas->stride + (size_t)(x0 + x) * 4u;
            if (acc3 > 1e-6f) {
                o[0] = cb_filter_u8(acc0 / acc3);
                o[1] = cb_filter_u8(acc1 / acc3);
                o[2] = cb_filter_u8(acc2 / acc3);
                o[3] = cb_filter_u8(acc3);
            } else {
                o[0] = 0;
                o[1] = 0;
                o[2] = 0;
                o[3] = 0;
            }
        }
    }
    (void)i;
    (void)pi;
    free(kernel);
    free(src);
    free(tmp);
}

void cb_canvas_apply_alpha(CbCanvas *canvas, const CbRect *rect, float factor) {
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0, x, y;
    if (!canvas || !canvas->pixels) return;
    if (!isfinite(factor)) factor = 0.0f;
    if (factor < 0.0f) factor = 0.0f;
    if (factor > 1.0f) factor = 1.0f;
    cb_rect_region(canvas, rect, &x0, &y0, &x1, &y1);
    for (y = y0; y < y1; y++) {
        uint8_t *row = canvas->pixels + (size_t)y * canvas->stride;
        for (x = x0; x < x1; x++) {
            uint8_t *p = row + (size_t)x * 4u;
            float a = (float)p[3] / 255.0f * factor;
            p[3] = cb_filter_u8(a);
        }
    }
}
