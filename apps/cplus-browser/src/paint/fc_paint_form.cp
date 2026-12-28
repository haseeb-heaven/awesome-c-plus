/* fc_paint_form.cp — default appearance for form controls (input, button,
 * textarea, select): background, border, placeholder/value text, checkbox. */
#include <math.h>
#include <string.h>
#include <stdint.h>
#include "../include/fc_paint.hp"
#include "fc_paint_internal.hp"

static fc_color fc_paint_rgb8(unsigned r, unsigned g, unsigned b, unsigned a) {
    fc_color c;
    c.r = (float)r / 255.0f;
    c.g = (float)g / 255.0f;
    c.b = (float)b / 255.0f;
    c.a = (float)a / 255.0f;
    return c;
}

static void fc_paint_form_border(fc_canvas *c, const fc_rect *r, float w, fc_color col) {
    fc_rect s;
    if (r->w <= 0.0f || r->h <= 0.0f || w <= 0.0f)
        return;
    s = fc_rect_make(r->x, r->y, r->w, w);
    fc_canvas_fill_rect(c, &s, col);
    s = fc_rect_make(r->x, r->y + r->h - w, r->w, w);
    fc_canvas_fill_rect(c, &s, col);
    s = fc_rect_make(r->x, r->y, w, r->h);
    fc_canvas_fill_rect(c, &s, col);
    s = fc_rect_make(r->x + r->w - w, r->y, w, r->h);
    fc_canvas_fill_rect(c, &s, col);
}

static int fc_paint_has_any_border(const fc_computed *st, const fc_box *box) {
    uint32_t i;
    for (i = 0u; i < 4u; i++) {
        if (st->border_width[i] > 0.0f && st->border_style[i] != 0u)
            return 1;
        if (box->border[i] > 0.0f)
            return 1;
    }
    return 0;
}

static void fc_paint_form_text(fc_paint_ctx *ctx, float x, float top, float box_h,
                               const char *text, const fc_computed *st, fc_color col) {
    float fs;
    fc_rect r;
    float baseline;
    if (text == (const char *)0 || *text == '\0')
        return;
    fs = st->font_size > 0.0f ? st->font_size : 16.0f;
    r.x = x;
    r.y = top;
    r.w = 0.0f;
    r.h = box_h;
    baseline = top + (box_h - fs) * 0.5f + fs * 0.8f;
    fc_paint_text_at(ctx, x, baseline, text, (uint32_t)strlen(text), st, col);
    (void)r;
}

static void fc_paint_checkbox(fc_paint_ctx *ctx, const fc_box *box, const fc_document *doc,
                              uint32_t node) {
    float size = 14.0f;
    float cx = box->x + (box->w - size) * 0.5f;
    float cy = box->y + (box->h - size) * 0.5f;
    fc_canvas *c = ctx->canvas;
    fc_rect r;
    fc_color white = fc_paint_rgb8(255, 255, 255, 255);
    fc_color edge = fc_paint_rgb8(100, 100, 100, 255);
    r = fc_rect_make(cx, cy, size, size);
    fc_canvas_fill_rect(c, &r, white);
    fc_paint_form_border(c, &r, 1.0f, edge);
    if (doc != (const fc_document *)0 && node != FC_NONE_ID &&
        fc_dom_get_attr(doc, node, "checked") != (const char *)0) {
        fc_color blue = fc_paint_rgb8(50, 120, 220, 255);
        r = fc_rect_make(cx + 3.0f, cy + 3.0f, size - 6.0f, size - 6.0f);
        fc_canvas_fill_rect(c, &r, blue);
    }
}

int fc_paint_form_control(fc_paint_ctx *ctx, const fc_box *box, const fc_computed *st) {
    const char *tag;
    const char *input_type;
    fc_rect r;
    fc_canvas *c;
    fc_color bg;
    float opacity;
    float box_h;
    float fs;
    const char *value;
    const char *placeholder;

    if (ctx == (fc_paint_ctx *)0 || ctx->canvas == (fc_canvas *)0 ||
        box == (const fc_box *)0 || st == (const fc_computed *)0)
        return 0;
    if (ctx->doc == (const fc_document *)0 || box->node == FC_NONE_ID)
        return 0;
    tag = fc_dom_tag(ctx->doc, box->node);
    if (tag == (const char *)0)
        return 0;
    if (strcmp(tag, "input") != 0 && strcmp(tag, "button") != 0 &&
        strcmp(tag, "textarea") != 0 && strcmp(tag, "select") != 0)
        return 0;
    opacity = st->opacity;
    if (opacity <= 0.0f || st->visibility == 1u)
        return 1;
    r = fc_rect_make(box->x, box->y, box->w, box->h);
    if (r.w <= 0.0f || r.h <= 0.0f)
        return 1;
    c = ctx->canvas;
    input_type = fc_dom_get_attr(ctx->doc, box->node, "type");
    if (input_type == (const char *)0)
        input_type = "text";

    if (st->background_color.a > 0.0f) {
        fc_paint_shadow(ctx, box, st);
        fc_paint_background(ctx, box, st);
    } else {
        if (strcmp(tag, "button") == 0 ||
            (strcmp(tag, "input") == 0 &&
             (strcmp(input_type, "submit") == 0 || strcmp(input_type, "button") == 0))) {
            bg = fc_paint_rgb8(240, 240, 240, 255);
        } else {
            bg = fc_paint_rgb8(255, 255, 255, 255);
        }
        bg = fc_paint_scale_alpha(bg, opacity);
        if (st->border_radius > 0.0f) {
            float rad = st->border_radius;
            float maxrad = (r.w < r.h ? r.w : r.h) * 0.5f;
            if (rad > maxrad)
                rad = maxrad;
            fc_canvas_fill_round_rect(c, &r, rad, bg);
        } else {
            fc_canvas_fill_rect(c, &r, bg);
        }
    }
    if (fc_paint_has_any_border(st, box))
        fc_paint_borders(ctx, box, st);
    else
        fc_paint_form_border(c, &r, 1.0f, fc_paint_rgb8(170, 170, 170, 255));

    fs = st->font_size > 0.0f ? st->font_size : 16.0f;
    box_h = box->h;
    if (strcmp(tag, "input") == 0) {
        if (strcmp(input_type, "submit") == 0 || strcmp(input_type, "button") == 0) {
            value = fc_dom_get_attr(ctx->doc, box->node, "value");
            if (value == (const char *)0 || *value == '\0')
                value = "Submit";
            fc_paint_form_text(ctx, box->x + 12.0f, box->y, box_h, value, st,
                               fc_paint_scale_alpha(st->color, opacity));
        } else if (strcmp(input_type, "checkbox") == 0 ||
                   strcmp(input_type, "radio") == 0) {
            fc_paint_checkbox(ctx, box, ctx->doc, box->node);
        } else {
            value = fc_dom_get_attr(ctx->doc, box->node, "value");
            placeholder = fc_dom_get_attr(ctx->doc, box->node, "placeholder");
            if (value != (const char *)0 && *value != '\0') {
                if (strcmp(input_type, "password") == 0) {
                    uint32_t n = (uint32_t)strlen(value);
                    uint32_t i;
                    char stars[128];
                    if (n > sizeof(stars) - 1u)
                        n = sizeof(stars) - 1u;
                    for (i = 0u; i < n; i++)
                        stars[i] = '*';
                    stars[n] = '\0';
                    fc_paint_form_text(ctx, box->x + 8.0f, box->y, box_h, stars, st,
                                       fc_paint_scale_alpha(st->color, opacity));
                } else {
                    fc_paint_form_text(ctx, box->x + 8.0f, box->y, box_h, value, st,
                                       fc_paint_scale_alpha(st->color, opacity));
                }
            } else if (placeholder != (const char *)0 && *placeholder != '\0') {
                fc_paint_form_text(ctx, box->x + 8.0f, box->y, box_h, placeholder, st,
                                   fc_paint_scale_alpha(fc_paint_rgb8(150, 150, 150, 255), opacity));
            }
        }
    } else if (strcmp(tag, "textarea") == 0) {
        value = fc_dom_get_attr(ctx->doc, box->node, "value");
        if (value != (const char *)0 && *value != '\0') {
            fc_paint_form_text(ctx, box->x + 8.0f, box->y + 8.0f, fs * 1.2f, value, st,
                               fc_paint_scale_alpha(st->color, opacity));
        }
    }
    return 1;
}
