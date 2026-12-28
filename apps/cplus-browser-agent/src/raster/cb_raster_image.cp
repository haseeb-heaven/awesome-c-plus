/* cb_raster_image.cp — image decode (shim), bilinear resample and canvas blit. */
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include "cb_raster_internal.hp"

static int cb_sample_axis(float u, uint32_t size, uint32_t *i0, uint32_t *i1, float *frac) {
    float maxi;
    if (size == 0u) return -1;
    maxi = (float)(size - 1u);
    if (u <= 0.0f) {
        *i0 = 0u;
        *i1 = 0u;
        *frac = 0.0f;
        return 0;
    }
    if (u >= maxi) {
        *i0 = size - 1u;
        *i1 = size - 1u;
        *frac = 0.0f;
        return 0;
    }
    {
        uint32_t a = (uint32_t)floorf(u);
        uint32_t b = a + 1u;
        if (a >= size) a = size - 1u;
        if (b >= size) b = size - 1u;
        *i0 = a;
        *i1 = b;
        *frac = u - (float)a;
        return 0;
    }
}

int cb_image_decode(const unsigned char *data, size_t len, CbImage *out, const char **err) {
    CPLUS_NULLABLE unsigned char *px = NULL;
    uint32_t w = 0u, h = 0u;
    if (!out) return -1;
    memset(out, 0, sizeof(*out));
    if (cb_shim_image_decode(data, len, &px, &w, &h, err) != 0) return -1;
    if (!px) {
        if (err) *err = "decoder returned an empty image";
        return -1;
    }
    if (w == 0u || h == 0u) {
        cb_shim_image_free(px);
        if (err) *err = "decoder returned an empty image";
        return -1;
    }
    {
        size_t bytes = (size_t)w * (size_t)h * 4u;
        unsigned char *copy;
        if ((uint64_t)w * (uint64_t)h * 4u > (uint64_t)SIZE_MAX) {
            cb_shim_image_free(px);
            if (err) *err = "decoded image is too large";
            return -1;
        }
        copy = (unsigned char *)malloc(bytes);
        if (!copy) {
            cb_shim_image_free(px);
            if (err) *err = "out of memory decoding image";
            return -1;
        }
        memcpy(copy, px, bytes);
        cb_shim_image_free(px);
        out->pixels = copy;
    }
    out->width = w;
    out->height = h;
    out->owns = 1;
    return 0;
}

void cb_image_free(CbImage *image) {
    if (!image) return;
    if (image->owns && image->pixels) free(image->pixels);
    memset(image, 0, sizeof(*image));
}

int cb_image_resize(const CbImage *src, uint32_t width, uint32_t height, CbImage *dst) {
    uint8_t *out;
    uint32_t x, y;
    if (!src || !src->pixels || !dst || src->width == 0u || src->height == 0u) return -1;
    if (width == 0u || height == 0u || width > (1u << 20) || height > (1u << 20)) return -1;
    out = (uint8_t *)malloc((size_t)width * (size_t)height * 4u);
    if (!out) return -1;
    for (y = 0; y < height; y++) {
        float v = ((float)y + 0.5f) * (float)src->height / (float)height - 0.5f;
        uint32_t y0 = 0, y1 = 0;
        float fy = 0.0f;
        cb_sample_axis(v, src->height, &y0, &y1, &fy);
        for (x = 0; x < width; x++) {
            float u = ((float)x + 0.5f) * (float)src->width / (float)width - 0.5f;
            uint32_t x0 = 0, x1 = 0;
            float fx = 0.0f;
            const uint8_t *p00, *p10, *p01, *p11;
            float w00, w10, w01, w11;
            float ar, ag, ab, aa;
            uint8_t *o;
            cb_sample_axis(u, src->width, &x0, &x1, &fx);
            p00 = src->pixels + ((size_t)y0 * src->width + x0) * 4u;
            p10 = src->pixels + ((size_t)y0 * src->width + x1) * 4u;
            p01 = src->pixels + ((size_t)y1 * src->width + x0) * 4u;
            p11 = src->pixels + ((size_t)y1 * src->width + x1) * 4u;
            w00 = (1.0f - fx) * (1.0f - fy);
            w10 = fx * (1.0f - fy);
            w01 = (1.0f - fx) * fy;
            w11 = fx * fy;
            {
                float a00 = (float)p00[3] / 255.0f;
                float a10 = (float)p10[3] / 255.0f;
                float a01 = (float)p01[3] / 255.0f;
                float a11 = (float)p11[3] / 255.0f;
                aa = w00 * a00 + w10 * a10 + w01 * a01 + w11 * a11;
                ar = w00 * ((float)p00[0] / 255.0f) * a00 + w10 * ((float)p10[0] / 255.0f) * a10 +
                     w01 * ((float)p01[0] / 255.0f) * a01 + w11 * ((float)p11[0] / 255.0f) * a11;
                ag = w00 * ((float)p00[1] / 255.0f) * a00 + w10 * ((float)p10[1] / 255.0f) * a10 +
                     w01 * ((float)p01[1] / 255.0f) * a01 + w11 * ((float)p11[1] / 255.0f) * a11;
                ab = w00 * ((float)p00[2] / 255.0f) * a00 + w10 * ((float)p10[2] / 255.0f) * a10 +
                     w01 * ((float)p01[2] / 255.0f) * a01 + w11 * ((float)p11[2] / 255.0f) * a11;
            }
            o = out + ((size_t)y * width + x) * 4u;
            if (aa > 1e-6f) {
                float r = ar / aa, g = ag / aa, b = ab / aa;
                int iv;
                iv = (int)(r * 255.0f + 0.5f); if (iv < 0) iv = 0; if (iv > 255) iv = 255; o[0] = (uint8_t)iv;
                iv = (int)(g * 255.0f + 0.5f); if (iv < 0) iv = 0; if (iv > 255) iv = 255; o[1] = (uint8_t)iv;
                iv = (int)(b * 255.0f + 0.5f); if (iv < 0) iv = 0; if (iv > 255) iv = 255; o[2] = (uint8_t)iv;
            } else {
                o[0] = 0;
                o[1] = 0;
                o[2] = 0;
            }
            {
                int ia = (int)(aa * 255.0f + 0.5f);
                if (ia < 0) ia = 0;
                if (ia > 255) ia = 255;
                o[3] = (uint8_t)ia;
            }
        }
    }
    dst->pixels = out;
    dst->width = width;
    dst->height = height;
    dst->owns = 1;
    return 0;
}

int cb_canvas_draw_image(CbCanvas *dst, const CbImage *src, int dx, int dy, float opacity,
                         CbBlendMode mode) {
    uint32_t ix, iy;
    if (!dst || !dst->pixels || !src || !src->pixels) return -1;
    if (!isfinite(opacity)) opacity = 0.0f;
    if (opacity < 0.0f) opacity = 0.0f;
    if (opacity > 1.0f) opacity = 1.0f;
    if (opacity <= 0.0f) return 0;
    for (iy = 0; iy < src->height; iy++) {
        int y = dy + (int)iy;
        if (y < 0 || (uint32_t)y >= dst->height) continue;
        for (ix = 0; ix < src->width; ix++) {
            int x = dx + (int)ix;
            const uint8_t *sp;
            if (x < 0 || (uint32_t)x >= dst->width) continue;
            sp = src->pixels + ((size_t)iy * src->width + ix) * 4u;
            if (sp[3] == 0u) continue;
            cb_blend_pixel(dst, x, y, (float)sp[0] / 255.0f, (float)sp[1] / 255.0f,
                           (float)sp[2] / 255.0f, (float)sp[3] / 255.0f, opacity, mode);
        }
    }
    return 0;
}
