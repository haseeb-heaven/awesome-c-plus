/* fc_paint_text.cp — text run painting through fc_fonts + fc_canvas. */
#include <math.h>
#include <string.h>
#include <stdint.h>
#include "../include/fc_paint.hp"
#include "fc_paint_internal.hp"
#include "../fonts/fc_fonts_fallback.hp"

#define FC_PAINT_SHAPE_CAP 512u

static fc_font_id fc_paint_pick_font(fc_paint_ctx *ctx, const fc_computed *st) {
    static const char *families[] = {"sans-serif", "Helvetica", "Arial",
                                     "DejaVu Sans", "Liberation Sans",
                                     (const char *)0};
    uint32_t weight;
    int italic;
    uint32_t i;
    if (ctx->fonts == (fc_font_db *)0)
        return FC_NONE_ID;
    weight = st != (const fc_computed *)0 && st->font_weight > 0u ? st->font_weight : FC_WEIGHT_REGULAR;
    italic = st != (const fc_computed *)0 && st->font_style != 0u;
    for (i = 0; families[i] != (const char *)0; i++) {
        fc_font_id id = fc_fonts_resolve(ctx->fonts, families[i], weight, italic);
        if (id != FC_NONE_ID)
            return id;
    }
    return FC_NONE_ID;
}

float fc_paint_baseline(const fc_font_db *db, fc_font_id font, float font_size,
                        float top, float box_h) {
    fc_font_metrics m;
    float ascent;
    float descent;
    float line_h;
    float leading;
    if (font_size <= 0.0f)
        font_size = 16.0f;
    line_h = box_h > 0.0f ? box_h : font_size * 1.2f;
    if (db != (const fc_font_db *)0 && font != FC_NONE_ID &&
        fc_fonts_metrics(db, font, &m) == 0 && m.units_per_em > 0.0f) {
        float scale = font_size / m.units_per_em;
        ascent = m.ascent * scale;
        descent = m.descent * scale;
        if (ascent < 0.0f)
            ascent = -ascent;
        if (descent < 0.0f)
            descent = -descent;
        leading = line_h - (ascent + descent);
        if (leading < 0.0f)
            leading = 0.0f;
        return top + leading * 0.5f + ascent;
    }
    leading = line_h - font_size;
    if (leading < 0.0f)
        leading = 0.0f;
    return top + leading * 0.5f + font_size * 0.8f;
}

void fc_paint_text_at(fc_paint_ctx *ctx, float x, float baseline,
                      const char *text, uint32_t len,
                      const fc_computed *st, fc_color color) {
    fc_font_id font;
    float font_size;
    fc_glyph_span spans[FC_PAINT_SHAPE_CAP];
    uint32_t count = 0u;
    uint32_t i;
    float pen_x;

    if (ctx == (fc_paint_ctx *)0 || ctx->canvas == (fc_canvas *)0 ||
        ctx->fonts == (fc_font_db *)0)
        return;
    if (text == (const char *)0 || len == 0u)
        return;
    if (color.a <= 0.0f)
        return;
    font = fc_paint_pick_font(ctx, st);
    if (font == FC_NONE_ID)
        return;
    font_size = st != (const fc_computed *)0 && st->font_size > 0.0f ? st->font_size : 16.0f;
    if (fc_fonts_shape_span(ctx->fonts, font, font_size, text, len,
                            spans, FC_PAINT_SHAPE_CAP, &count) != 0)
        return;
    if (count == 0u)
        return;
    pen_x = x;
    for (i = 0u; i < count; i++) {
        fc_glyph_bitmap bmp;
        memset(&bmp, 0, sizeof(bmp));
        if (fc_fonts_glyph(ctx->fonts, spans[i].font, spans[i].glyph, font_size, &bmp) == 0) {
            if (bmp.alpha != (unsigned char *)0 && bmp.w > 0u && bmp.h > 0u) {
                int32_t gx = (int32_t)floorf(pen_x + 0.5f) + bmp.left;
                int32_t gy = (int32_t)floorf(baseline + 0.5f) + bmp.top;
                fc_canvas_draw_alpha(ctx->canvas, gx, gy, bmp.w, bmp.h, bmp.alpha, color);
            }
            fc_fonts_bitmap_drop(&bmp);
        }
        if (i < FC_PAINT_SHAPE_CAP)
            pen_x += spans[i].advance;
    }
}

void fc_paint_text(fc_paint_ctx *ctx, const fc_box *box, const fc_computed *st) {
    FCArena *fc_ref_0 = &ctx->layout->text;
    const char *text;
    float font_size;
    float box_h;
    float baseline;
    float opacity;
    float pen_end;
    fc_color color;
    fc_font_id font;

    if (ctx == (fc_paint_ctx *)0 || box == (const fc_box *)0 || st == (const fc_computed *)0)
        return;
    if (ctx->layout == (const fc_layout *)0 || ctx->canvas == (fc_canvas *)0)
        return;
    if (box->text_len == 0u)
        return;
    text = (const char *)fc_ref_0->ptr( box->text_off);
    if (text == (const char *)0)
        return;
    opacity = st->opacity;
    if (opacity <= 0.0f)
        return;
    color = fc_paint_scale_alpha(st->color, opacity);
    if (color.a <= 0.0f)
        return;
    font_size = st->font_size > 0.0f ? st->font_size : 16.0f;
    box_h = box->h;
    if (box_h <= 0.0f) {
        if (st->line_height > 0.0f)
            box_h = st->line_height < 4.0f ? st->line_height * font_size : st->line_height;
        else
            box_h = font_size * 1.2f;
    } else if (st->line_height >= 4.0f && st->line_height < box_h) {
        box_h = st->line_height;
    }
    font = fc_paint_pick_font(ctx, st);
    baseline = fc_paint_baseline(ctx->fonts, font, font_size, box->y, box_h);
    fc_paint_text_at(ctx, box->x, baseline, text, box->text_len, st, color);

    if (st->text_decoration != 0u && ctx->fonts != (fc_font_db *)0 && font != FC_NONE_ID) {
        float width = fc_fonts_measure(ctx->fonts, font, font_size, text, box->text_len);
        float thickness = font_size / 16.0f;
        if (thickness < 1.0f)
            thickness = 1.0f;
        pen_end = box->x + width;
        if ((st->text_decoration & 1u) != 0u) {
            fc_rect r = fc_rect_make(box->x, baseline + thickness * 1.5f,
                                     pen_end - box->x, thickness);
            fc_canvas_fill_rect(ctx->canvas, &r, color);
        }
        if ((st->text_decoration & 2u) != 0u) {
            fc_rect r = fc_rect_make(box->x, baseline - font_size * 0.3f,
                                     pen_end - box->x, thickness);
            fc_canvas_fill_rect(ctx->canvas, &r, color);
        }
    }
}
