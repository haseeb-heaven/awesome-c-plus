/* fc_paint_image.cp — replaced images and url() background images. */
#include <math.h>
#include <string.h>
#include <stdint.h>
#include "../include/fc_paint.hp"
#include "../include/fc_image.hp"
#include "fc_paint_internal.hp"

void fc_paint_draw_bitmap(fc_paint_ctx *ctx, const fc_bitmap *bmp,
                          const fc_rect *r, float alpha) {
    fc_canvas tmp;
    fc_canvas *dst;
    int32_t dx;
    int32_t dy;
    if (ctx == (fc_paint_ctx *)0 || ctx->canvas == (fc_canvas *)0)
        return;
    if (bmp == (const fc_bitmap *)0 || r == (const fc_rect *)0)
        return;
    if (bmp->width == 0u || bmp->height == 0u || bmp->rgba == (unsigned char *)0)
        return;
    if (r->w <= 0.0f || r->h <= 0.0f || alpha <= 0.0f)
        return;
    tmp.width = bmp->width;
    tmp.height = bmp->height;
    tmp.stride = bmp->width * 4u;
    tmp.pixels = bmp->rgba;
    dst = ctx->canvas;
    dx = (int32_t)floorf(r->x + 0.5f);
    dy = (int32_t)floorf(r->y + 0.5f);
    fc_canvas_blit(dst, &tmp, dx, dy, alpha);
}

static int fc_paint_scale_to(const fc_bitmap *src, uint32_t dw, uint32_t dh, fc_bitmap *out) {
    if (dw == 0u)
        dw = 1u;
    if (dh == 0u)
        dh = 1u;
    if (src->width == dw && src->height == dh) {
        *out = *src;
        return 0;
    }
    fc_image_scale_nearest(src, dw, dh, out);
    if (out->rgba == (unsigned char *)0)
        return -1;
    return 0;
}

int fc_paint_draw_background_image(fc_paint_ctx *ctx, const char *url,
                                   const fc_rect *r, float opacity) {
    fc_bitmap bmp;
    fc_bitmap scaled;
    uint32_t tw;
    uint32_t th;
    int rc;
    if (ctx == (fc_paint_ctx *)0 || ctx->images == (fc_image_cache *)0 ||
        url == (const char *)0 || r == (const fc_rect *)0)
        return -1;
    if (r->w <= 0.0f || r->h <= 0.0f || opacity <= 0.0f)
        return -1;
    memset(&bmp, 0, sizeof(bmp));
    if (fc_image_load(ctx->images, url, "", &bmp) != 0)
        return -1;
    if (bmp.width == 0u || bmp.height == 0u) {
        fc_image_bitmap_drop(&bmp);
        return -1;
    }
    tw = (uint32_t)floorf(r->w + 0.5f);
    th = (uint32_t)floorf(r->h + 0.5f);
    if (tw == 0u)
        tw = 1u;
    if (th == 0u)
        th = 1u;
    rc = fc_paint_scale_to(&bmp, tw, th, &scaled);
    if (rc != 0) {
        fc_image_bitmap_drop(&bmp);
        return -1;
    }
    fc_paint_draw_bitmap(ctx, &scaled, r, opacity);
    if (scaled.rgba != bmp.rgba)
        fc_image_bitmap_drop(&bmp);
    fc_image_bitmap_drop(&scaled);
    return 0;
}

void fc_paint_image(fc_paint_ctx *ctx, const fc_box *box, const fc_computed *st) {
    const char * CPLUS_NULLABLE url;
    fc_bitmap bmp;
    fc_rect r;
    fc_bitmap scaled;
    uint32_t tw;
    uint32_t th;
    int rc;
    float opacity;
    const char *attr;

    if (ctx == (fc_paint_ctx *)0 || box == (const fc_box *)0 || st == (const fc_computed *)0)
        return;
    if (ctx->images == (fc_image_cache *)0 || ctx->canvas == (fc_canvas *)0)
        return;
    opacity = st->opacity;
    if (opacity <= 0.0f)
        return;
    url = (const char *)0;
    if (box->src_url_id != FC_NONE_ID && box->src_url_id != 0u)
        url = fc_paint_intern_str(ctx, box->src_url_id);
    if ((url == (const char *)0 || *url == '\0') && ctx->doc != (const fc_document *)0 &&
        box->node != FC_NONE_ID) {
        attr = fc_dom_get_attr(ctx->doc, box->node, "src");
        if (attr != (const char *)0)
            url = attr;
    }
    if (url == (const char *)0 || *url == '\0')
        return;
    r.x = box->x;
    r.y = box->y;
    r.w = box->w;
    r.h = box->h;
    if (r.w <= 0.0f || r.h <= 0.0f)
        return;
    memset(&bmp, 0, sizeof(bmp));
    if (fc_image_load(ctx->images, url, "", &bmp) != 0)
        return;
    if (bmp.width == 0u || bmp.height == 0u) {
        fc_image_bitmap_drop(&bmp);
        return;
    }
    tw = (uint32_t)floorf(r.w + 0.5f);
    th = (uint32_t)floorf(r.h + 0.5f);
    if (tw == 0u)
        tw = 1u;
    if (th == 0u)
        th = 1u;
    rc = fc_paint_scale_to(&bmp, tw, th, &scaled);
    if (rc != 0) {
        fc_image_bitmap_drop(&bmp);
        return;
    }
    fc_paint_draw_bitmap(ctx, &scaled, &r, opacity);
    if (scaled.rgba != bmp.rgba)
        fc_image_bitmap_drop(&bmp);
    fc_image_bitmap_drop(&scaled);
}
