/* cb_raster_canvas.cp — CbCanvas lifecycle, pixel access and alpha
 * compositing live on the CbCanvas class in cb_raster.hp; this unit keeps
 * the colour helpers and the public cb_canvas_* compatibility wrappers. */
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include "cb_raster_internal.hp"

CbColor cb_color_premultiply(CbColor c) {
    float a = cb_rs_clamp01(c.a);
    CbColor out;
    out.r = cb_rs_clamp01(c.r) * a;
    out.g = cb_rs_clamp01(c.g) * a;
    out.b = cb_rs_clamp01(c.b) * a;
    out.a = a;
    return out;
}

CbColor cb_color_unpremultiply(CbColor c) {
    CbColor out;
    out.a = cb_rs_clamp01(c.a);
    if (out.a <= 0.0f) {
        out.r = 0.0f;
        out.g = 0.0f;
        out.b = 0.0f;
        return out;
    }
    out.r = cb_rs_clamp01(c.r / out.a);
    out.g = cb_rs_clamp01(c.g / out.a);
    out.b = cb_rs_clamp01(c.b / out.a);
    return out;
}

float cb_srgb_to_linear(float c) {
    c = cb_rs_clamp01(c);
    if (c <= 0.04045f) return c / 12.92f;
    return powf((c + 0.055f) / 1.055f, 2.4f);
}

float cb_linear_to_srgb(float c) {
    c = cb_rs_clamp01(c);
    if (c <= 0.0031308f) return c * 12.92f;
    return 1.055f * powf(c, 1.0f / 2.4f) - 0.055f;
}

int cb_canvas_init(CbCanvas *canvas, uint32_t width, uint32_t height) {
    return canvas ? canvas->init(width, height) : -1;
}

void cb_canvas_drop(CbCanvas *canvas) {
    if (canvas) canvas->drop();
}

void cb_canvas_clear(CbCanvas *canvas, CbColor color) {
    if (canvas) canvas->clear(color);
}

CbColor cb_canvas_get(const CbCanvas *canvas, int x, int y) {
    CbCanvas *m = (CbCanvas *)canvas;
    if (!m) {
        return cb_color_transparent();
    }
    return m->get(x, y);
}

void cb_canvas_set(CbCanvas *canvas, int x, int y, CbColor color) {
    if (canvas) canvas->set(x, y, color);
}

void cb_canvas_fill_rect(CbCanvas *canvas, const CbRect *rect, CbColor color, CbBlendMode mode) {
    if (canvas) canvas->fill_rect(rect, color, mode);
}

void cb_canvas_fill_round_rect(CbCanvas *canvas, const CbRect *rect, const float radius[4],
                               CbColor color, CbBlendMode mode) {
    if (canvas) canvas->fill_round_rect(rect, radius, color, mode);
}
