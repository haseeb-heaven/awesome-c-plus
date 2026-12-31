/* fc_paint_selftest.cp — built-in paint checks (also driven by test_paint.py
 * through the test harness).  Builds a small synthetic box tree, paints it
 * and checks the canvas pixels. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "../include/fc_paint.hp"
#include "../include/fc_fonts.hp"
#include "fc_paint_internal.hp"

#define FC_PAINT_ST_W 64u
#define FC_PAINT_ST_H 48u

static int fc_paint_st_check(const char *name, int ok) {
    fprintf(stderr, "fc_paint: %-34s %s\n", name, ok ? "ok" : "FAIL");
    return ok ? 0 : 1;
}

static fc_color fc_paint_st_rgba(unsigned r, unsigned g, unsigned b, unsigned a) {
    fc_color c;
    c.r = (float)r / 255.0f;
    c.g = (float)g / 255.0f;
    c.b = (float)b / 255.0f;
    c.a = (float)a / 255.0f;
    return c;
}

static unsigned char * CPLUS_NULLABLE fc_paint_st_px(const fc_canvas *c, uint32_t x, uint32_t y) {
    if (x >= c->width || y >= c->height)
        return (unsigned char *)0;
    return c->pixels + (size_t)y * c->stride + (size_t)x * 4u;
}

static fc_box * CPLUS_NULLABLE fc_paint_st_box(fc_layout *lay, uint32_t id) {
    FCArena *fc_ref_0 = &lay->boxes;
    uint32_t off = fc_ref_0->alloc( (uint32_t)sizeof(fc_box));
    fc_box *b;
    if (off == FC_NONE_ID)
        return (fc_box *)0;
    b = (fc_box *)fc_ref_0->ptr( off);
    if (b == (fc_box *)0)
        return (fc_box *)0;
    memset(b, 0, sizeof(*b));
    b->node = id;
    b->parent = FC_NONE_ID;
    b->first_child = FC_NONE_ID;
    b->next_sibling = FC_NONE_ID;
    b->prev_sibling = FC_NONE_ID;
    b->fragment_of = FC_NONE_ID;
    b->src_url_id = FC_NONE_ID;
    return b;
}

static fc_computed * CPLUS_NULLABLE fc_paint_st_style_at(fc_style_set *set, uint32_t node) {
    FCArena *fc_ref_0 = &set->computed;
    uint32_t off;
    fc_computed *st;
    while (set->node_count <= node) {
        off = fc_ref_0->alloc( (uint32_t)sizeof(fc_computed));
        if (off == FC_NONE_ID)
            return (fc_computed *)0;
        st = (fc_computed *)fc_ref_0->ptr( off);
        if (st == (fc_computed *)0)
            return (fc_computed *)0;
        memset(st, 0, sizeof(*st));
        st->display = 1u;
        st->opacity = 1.0f;
        st->font_size = 16.0f;
        st->line_height = 1.2f;
        st->color = fc_paint_st_rgba(0, 0, 0, 255);
        set->node_count++;
    }
    st = (fc_computed *)fc_ref_0->ptr( node * (uint32_t)sizeof(fc_computed));
    return st;
}

static int fc_paint_st_build(fc_layout *lay, fc_style_set *styles, FCIntern *intern) {
    FCArena *fc_ref_0 = &lay->boxes;
    FCArena *fc_ref_1 = &lay->text;
    FCArena *fc_ref_2 = &lay->order;
    FCArena *fc_ref_3 = &styles->computed;
    fc_box *b0;
    fc_box *b1;
    fc_box *b2;
    fc_box *b3;
    fc_box *b4;
    fc_computed *st;
    uint32_t off;
    char *text;
    uint32_t grad_id;

    memset(lay, 0, sizeof(*lay));
    fc_ref_0->init( 4096u);
    fc_ref_1->init( 256u);
    fc_ref_2->init( 64u);
    lay->root = 0u;
    lay->doc_width = (float)FC_PAINT_ST_W;
    lay->doc_height = (float)FC_PAINT_ST_H;
    lay->viewport_w = FC_PAINT_ST_W;
    lay->viewport_h = FC_PAINT_ST_H;
    lay->intern = intern;

    memset(styles, 0, sizeof(*styles));
    fc_ref_3->init( 4096u);
    st = fc_paint_st_style_at(styles, 0u);
    if (st == (fc_computed *)0)
        return -1;
    st = fc_paint_st_style_at(styles, 1u);
    st = fc_paint_st_style_at(styles, 2u);
    st = fc_paint_st_style_at(styles, 3u);
    st = fc_paint_st_style_at(styles, 4u);
    if (st == (fc_computed *)0)
        return -1;

    /* box 0: root block, transparent, 64x48 */
    b0 = fc_paint_st_box(lay, 0u);
    if (b0 == (fc_box *)0)
        return -1;
    b0->kind = FC_BOX_BLOCK;
    b0->w = (float)FC_PAINT_ST_W;
    b0->h = (float)FC_PAINT_ST_H;
    b0->first_child = 1u;

    /* box 1: red background + 2px blue border */
    b1 = fc_paint_st_box(lay, 1u);
    if (b1 == (fc_box *)0)
        return -1;
    b1->kind = FC_BOX_BLOCK;
    b1->parent = 0u;
    b1->next_sibling = 2u;
    b1->x = 4.0f;
    b1->y = 4.0f;
    b1->w = 24.0f;
    b1->h = 12.0f;
    st = fc_paint_st_style_at(styles, 1u);
    st->background_color = fc_paint_st_rgba(255, 0, 0, 255);
    st->border_width[0] = 2.0f;
    st->border_width[1] = 2.0f;
    st->border_width[2] = 2.0f;
    st->border_width[3] = 2.0f;
    st->border_color[0] = fc_paint_st_rgba(0, 0, 255, 255);
    st->border_color[1] = fc_paint_st_rgba(0, 0, 255, 255);
    st->border_color[2] = fc_paint_st_rgba(0, 0, 255, 255);
    st->border_color[3] = fc_paint_st_rgba(0, 0, 255, 255);
    st->border_style[0] = 1u;
    st->border_style[1] = 1u;
    st->border_style[2] = 1u;
    st->border_style[3] = 1u;

    /* box 2: black -> white linear gradient, 90deg */
    b2 = fc_paint_st_box(lay, 2u);
    if (b2 == (fc_box *)0)
        return -1;
    b2->kind = FC_BOX_BLOCK;
    b2->parent = 0u;
    b2->prev_sibling = 1u;
    b2->next_sibling = 3u;
    b2->x = 32.0f;
    b2->y = 4.0f;
    b2->w = 24.0f;
    b2->h = 12.0f;
    grad_id = intern->cstr( "linear-gradient(90deg, #000000 0%, #ffffff 100%)");
    st = fc_paint_st_style_at(styles, 2u);
    st->background_image = grad_id;

    /* box 3: text run "A" */
    b3 = fc_paint_st_box(lay, 3u);
    if (b3 == (fc_box *)0)
        return -1;
    b3->kind = FC_BOX_TEXT;
    b3->parent = 0u;
    b3->prev_sibling = 2u;
    b3->next_sibling = 4u;
    b3->x = 4.0f;
    b3->y = 22.0f;
    b3->w = 20.0f;
    b3->h = 12.0f;
    off = fc_ref_1->copy( "A", 1u);
    b3->text_off = off;
    b3->text_len = 1u;
    text = (char *)fc_ref_1->ptr( off);
    (void)text;
    st = fc_paint_st_style_at(styles, 3u);
    st->color = fc_paint_st_rgba(0, 0, 0, 255);
    st->font_size = 16.0f;
    st->line_height = 12.0f;

    /* box 4: green box with shadow */
    b4 = fc_paint_st_box(lay, 4u);
    if (b4 == (fc_box *)0)
        return -1;
    b4->kind = FC_BOX_BLOCK;
    b4->parent = 0u;
    b4->prev_sibling = 3u;
    b4->x = 34.0f;
    b4->y = 26.0f;
    b4->w = 16.0f;
    b4->h = 8.0f;
    st = fc_paint_st_style_at(styles, 4u);
    st->background_color = fc_paint_st_rgba(0, 200, 0, 255);
    st->has_shadow = 1u;
    st->shadow_x = 3.0f;
    st->shadow_y = 3.0f;
    st->shadow_blur = 2.0f;
    st->shadow_color = fc_paint_st_rgba(0, 0, 0, 255);
    return 0;
}

static void fc_paint_st_free(fc_layout *lay, fc_style_set *styles) {
    FCArena *fc_ref_0 = &lay->boxes;
    FCArena *fc_ref_1 = &lay->text;
    FCArena *fc_ref_2 = &lay->order;
    FCArena *fc_ref_3 = &styles->computed;
    fc_ref_0->drop();
    fc_ref_1->drop();
    fc_ref_2->drop();
    fc_ref_3->drop();
}

int fc_paint_selftest(void) {
    FCIntern intern;
    fc_layout lay;
    fc_style_set styles;
    FCArena *fc_ref_0 = &styles.computed;
    FCArena *fc_ref_1 = &lay.order;
    fc_font_db fonts;
    fc_paint_ctx ctx;
    fc_canvas canvas;
    fc_canvas canvas2;
    unsigned char *px;
    int fails = 0;
    int fonts_ok = 0;
    fc_color white;
    uint32_t i;
    const uint32_t order_ids[5] = {0u, 1u, 2u, 3u, 4u};

    memset(&intern, 0, sizeof(intern));
    if (intern.init() != 0)
        return 1;
    memset(&fonts, 0, sizeof(fonts));
    if (fc_fonts_init(&fonts) == 0)
        fonts_ok = 1;

    white = fc_paint_st_rgba(255, 255, 255, 255);
    memset(&canvas, 0, sizeof(canvas));
    fails += fc_paint_st_check("canvas init",
                               fc_canvas_init(&canvas, FC_PAINT_ST_W, FC_PAINT_ST_H, white) == 0);
    if (fc_paint_st_build(&lay, &styles, &intern) != 0) {
        fails++;
        fc_paint_st_check("scene build", 0);
        fc_ref_0->drop();
        intern.drop();
        if (fonts_ok)
            fc_fonts_drop(&fonts);
        return fails;
    }
    memset(&ctx, 0, sizeof(ctx));
    ctx.layout = &lay;
    ctx.styles = &styles;
    ctx.canvas = &canvas;
    ctx.fonts = fonts_ok ? &fonts : (fc_font_db *)0;
    ctx.images = (fc_image_cache *)0;

    fails += fc_paint_st_check("fc_paint_render", fc_paint_render(&ctx) == 0);

    px = fc_paint_st_px(&canvas, 4u, 4u);
    fails += fc_paint_st_check("border top-left blue",
                               px != (unsigned char *)0 && px[2] > 200u && px[0] < 60u);
    px = fc_paint_st_px(&canvas, 16u, 10u);
    fails += fc_paint_st_check("background red",
                               px != (unsigned char *)0 && px[0] > 200u && px[1] < 60u && px[2] < 60u);
    px = fc_paint_st_px(&canvas, 33u, 10u);
    fails += fc_paint_st_check("gradient start dark",
                               px != (unsigned char *)0 && px[0] < 60u && px[2] < 60u);
    px = fc_paint_st_px(&canvas, 55u, 10u);
    fails += fc_paint_st_check("gradient end light",
                               px != (unsigned char *)0 && px[0] > 200u && px[2] > 200u);
    px = fc_paint_st_px(&canvas, 44u, 10u);
    fails += fc_paint_st_check("gradient midpoint gray",
                               px != (unsigned char *)0 && px[0] > 80u && px[0] < 180u &&
                               fabsf((float)px[0] - (float)px[1]) < 8.0f);
    px = fc_paint_st_px(&canvas, 38u, 30u);
    fails += fc_paint_st_check("box green",
                               px != (unsigned char *)0 && px[1] > 150u && px[0] < 80u);

    {
        int shadow_seen = 0;
        for (i = 30u; i < 36u; i++) {
            px = fc_paint_st_px(&canvas, 51u, i);
            if (px != (unsigned char *)0 && (px[0] < 250u || px[1] < 250u || px[2] < 250u))
                shadow_seen = 1;
        }
        fails += fc_paint_st_check("box shadow drawn", shadow_seen);
    }
    if (fonts_ok) {
        int text_seen = 0;
        uint32_t x, y;
        for (y = 20u; y < 36u && !text_seen; y++) {
            for (x = 4u; x < 40u && !text_seen; x++) {
                px = fc_paint_st_px(&canvas, x, y);
                if (px != (unsigned char *)0 && px[0] < 80u && px[1] < 80u && px[2] < 80u)
                    text_seen = 1;
            }
        }
        fails += fc_paint_st_check("text run drawn", text_seen);
    }

    /* flat paint-order list must match the tree walk. */
    memset(&canvas2, 0, sizeof(canvas2));
    fc_canvas_init(&canvas2, FC_PAINT_ST_W, FC_PAINT_ST_H, white);
    for (i = 0u; i < 5u; i++) {
        uint32_t off = fc_ref_1->alloc( 4u);
        if (off != FC_NONE_ID) {
            uint32_t *slot = (uint32_t *)fc_ref_1->ptr( off);
            if (slot != (uint32_t *)0)
                *slot = order_ids[i];
        }
    }
    ctx.canvas = &canvas2;
    fails += fc_paint_st_check("render flat order", fc_paint_render(&ctx) == 0);
    {
        int same = 1;
        uint32_t k;
        for (k = 0u; k < FC_PAINT_ST_W * FC_PAINT_ST_H * 4u; k++) {
            if (canvas.pixels[k] != canvas2.pixels[k]) {
                same = 0;
                break;
            }
        }
        fails += fc_paint_st_check("flat order matches tree", same);
    }

    fc_canvas_drop(&canvas);
    fc_canvas_drop(&canvas2);
    fc_paint_st_free(&lay, &styles);
    intern.drop();
    if (fonts_ok)
        fc_fonts_drop(&fonts);
    return fails;
}
