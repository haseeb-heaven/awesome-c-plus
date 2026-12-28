/* fc_svg.cp — public SVG entry points (fc_svg.hp): parse, size, render and
 * the gzip .svgz helper. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "../include/fc_svg.hp"
#include "../include/fc_net.hp"
#include "fc_svg_internal.h"

int fc_svg_render(const fc_svg_doc *doc, fc_canvas *canvas, const fc_rect *viewport) {
    fc_rect vp;
    float vb_x, vb_y, vb_w, vb_h;
    float sx, sy;
    fc_svg_matrix base;
    int i;
    if (doc == (const fc_svg_doc *)0 || canvas == (fc_canvas *)0)
        return -1;
    if (canvas->pixels == (unsigned char *)0)
        return -1;
    if (viewport != (const fc_rect *)0) {
        vp = *viewport;
    } else {
        vp.x = 0.0f;
        vp.y = 0.0f;
        vp.w = doc->width;
        vp.h = doc->height;
    }
    if (doc->has_viewbox) {
        vb_x = doc->vb_x;
        vb_y = doc->vb_y;
        vb_w = doc->vb_w;
        vb_h = doc->vb_h;
    } else {
        vb_x = 0.0f;
        vb_y = 0.0f;
        vb_w = doc->width;
        vb_h = doc->height;
    }
    if (vb_w <= 0.0f)
        vb_w = 1.0f;
    if (vb_h <= 0.0f)
        vb_h = 1.0f;
    sx = vp.w / vb_w;
    sy = vp.h / vb_h;
    base = fc_svg_identity();
    base.a = sx;
    base.d = sy;
    base.e = vp.x - vb_x * sx;
    base.f = vp.y - vb_y * sy;
    for (i = 0; i < doc->child_count; i++)
        fc_svg_render_element(canvas, doc, &doc->children[i], base);
    return 0;
}

int fc_svg_gunzip(const unsigned char *data, uint32_t len, unsigned char **out, uint32_t *out_len) {
    if (data == (const unsigned char *)0 || out == (unsigned char **)0 || out_len == (uint32_t *)0)
        return -1;
    if (len < 2u || data[0] != 0x1Fu || data[1] != 0x8Bu)
        return -1;
    return fc_net_inflate_gzip(data, len, out, out_len);
}
