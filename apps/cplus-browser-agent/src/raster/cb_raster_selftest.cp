/* cb_raster_selftest.cp — in-module checks for the raster surface.
 * Returns the number of failed checks (0 = pass). main.cp --selftest can call
 * cb_raster_selftest() (declared in cb_raster_internal.hp) and add the result
 * to its own pass/fail counters. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include "cb_raster_internal.hp"

typedef struct CbRasterCheck {
    int passed;
    int failed;
} CbRasterCheck;

static void cb_rt_check(CbRasterCheck *st, int cond, const char *name) {
    if (cond) {
        st->passed++;
    } else {
        st->failed++;
        fprintf(stderr, "raster selftest: FAIL %s\n", name);
    }
}

static int cb_near(float a, float b, float tol) {
    float d = a - b;
    if (d < 0.0f) d = -d;
    return d <= tol;
}

static int cb_u8_near(uint8_t a, int b, int tol) {
    int d = (int)a - b;
    if (d < 0) d = -d;
    return d <= tol;
}

static int cb_selftest_canvas_pixels(CbRasterCheck *st) {
    CbCanvas c;
    CbColor red = cb_color_rgba8(255, 0, 0, 255);
    CbColor tr;
    cb_canvas_init(&c, 64, 48);
    tr = cb_canvas_get(&c, 0, 0);
    cb_rt_check(st, tr.a == 0.0f && c.width == 64 && c.height == 48 && c.stride == 256,
                "canvas init is transparent 64x48");
    cb_canvas_clear(&c, cb_color_rgba8(255, 255, 255, 255));
    tr = cb_canvas_get(&c, 63, 47);
    cb_rt_check(st, cb_near(tr.r, 1.0f, 0.01f) && cb_near(tr.a, 1.0f, 0.01f), "canvas clear white");
    cb_canvas_set(&c, 5, 6, red);
    tr = cb_canvas_get(&c, 5, 6);
    cb_rt_check(st, cb_near(tr.r, 1.0f, 0.01f) && cb_near(tr.g, 0.0f, 0.01f), "canvas set/get");
    tr = cb_canvas_get(&c, -1, 6);
    cb_rt_check(st, tr.a == 0.0f, "canvas get out of bounds transparent");
    cb_canvas_clear(&c, cb_color_rgba8(0, 0, 0, 0));
    {
        CbRect r = cb_rect_make(10.0f, 10.0f, 20.0f, 20.0f);
        cb_canvas_fill_rect(&c, &r, red, CB_BLEND_NORMAL);
    }
    tr = cb_canvas_get(&c, 15, 15);
    cb_rt_check(st, cb_near(tr.r, 1.0f, 0.01f) && cb_near(tr.a, 1.0f, 0.01f), "fill_rect inside");
    tr = cb_canvas_get(&c, 9, 15);
    cb_rt_check(st, tr.a == 0.0f, "fill_rect outside");
    {
        CbRect r2 = cb_rect_make(10.25f, 10.0f, 1.5f, 1.0f);
        cb_canvas_clear(&c, cb_color_rgba8(0, 0, 0, 0));
        cb_canvas_fill_rect(&c, &r2, cb_color_rgba8(0, 0, 255, 255), CB_BLEND_NORMAL);
        tr = cb_canvas_get(&c, 10, 10);
        cb_rt_check(st, cb_u8_near((uint8_t)(tr.a * 255.0f + 0.5f), 191, 2),
                    "fill_rect fractional coverage");
    }
    cb_canvas_drop(&c);
    cb_rt_check(st, c.pixels == NULL && c.width == 0u, "canvas drop");
    return 0;
}

static int cb_selftest_paths_fill(CbRasterCheck *st) {
    CbCanvas c;
    CbPath p;
    CbColor red = cb_color_rgba8(255, 0, 0, 255);
    CbColor blue = cb_color_rgba8(0, 0, 255, 255);
    CbRect clip = cb_rect_make(8.0f, 8.0f, 8.0f, 8.0f);
    CbColor px;

    cb_canvas_init(&c, 32, 32);
    cb_path_init(&p);
    cb_path_move_to(&p, 4.0f, 4.0f);
    cb_path_line_to(&p, 24.0f, 4.0f);
    cb_path_line_to(&p, 24.0f, 24.0f);
    cb_path_line_to(&p, 4.0f, 24.0f);
    cb_path_line_to(&p, 4.0f, 4.0f);
    cb_path_close(&p);
    cb_rt_check(st, p.verb_count == 6u && p.point_count == 5u, "path verbs/points count");
    cb_canvas_fill_path(&c, &p, red, NULL, CB_BLEND_NORMAL);
    px = cb_canvas_get(&c, 12, 12);
    cb_rt_check(st, cb_near(px.r, 1.0f, 0.02f) && cb_near(px.a, 1.0f, 0.02f), "fill_path polygon");
    px = cb_canvas_get(&c, 2, 2);
    cb_rt_check(st, px.a == 0.0f, "fill_path outside polygon");
    {
        CbPath fp;
        CbRect fr = cb_rect_make(4.5f, 10.0f, 8.0f, 8.0f);
        cb_path_init(&fp);
        cb_path_rect(&fp, &fr);
        cb_canvas_clear(&c, cb_color_rgba8(0, 0, 0, 0));
        cb_canvas_fill_path(&c, &fp, red, NULL, CB_BLEND_NORMAL);
        px = cb_canvas_get(&c, 4, 12);
        cb_rt_check(st, px.a > 0.3f && px.a < 0.7f, "fill_path edge antialiasing");
        cb_path_drop(&fp);
        cb_canvas_clear(&c, cb_color_rgba8(0, 0, 0, 0));
        cb_canvas_fill_path(&c, &p, red, NULL, CB_BLEND_NORMAL);
    }

    /* Clip rect */
    cb_canvas_clear(&c, cb_color_rgba8(0, 0, 0, 0));
    cb_canvas_fill_path(&c, &p, red, &clip, CB_BLEND_NORMAL);
    px = cb_canvas_get(&c, 6, 12);
    cb_rt_check(st, px.a == 0.0f, "fill_path clipped outside clip rect");
    px = cb_canvas_get(&c, 12, 12);
    cb_rt_check(st, cb_near(px.a, 1.0f, 0.02f), "fill_path inside clip rect");

    /* Nonzero vs even-odd nested squares (same winding). */
    cb_canvas_clear(&c, cb_color_rgba8(0, 0, 0, 0));
    cb_path_clear(&p);
    cb_path_rect(&p, &(CbRect){2.0f, 2.0f, 28.0f, 28.0f});
    cb_path_rect(&p, &(CbRect){10.0f, 10.0f, 12.0f, 12.0f});
    cb_canvas_fill_path(&c, &p, red, NULL, CB_BLEND_NORMAL);
    px = cb_canvas_get(&c, 16, 16);
    cb_rt_check(st, cb_near(px.a, 1.0f, 0.02f), "nonzero fills nested same-winding");
    cb_canvas_clear(&c, cb_color_rgba8(0, 0, 0, 0));
    cb_canvas_fill_path_rule(&c, &p, red, NULL, CB_BLEND_NORMAL, 1);
    px = cb_canvas_get(&c, 16, 16);
    cb_rt_check(st, px.a < 0.02f, "evenodd leaves nested hole");
    px = cb_canvas_get(&c, 5, 16);
    cb_rt_check(st, cb_near(px.a, 1.0f, 0.02f), "evenodd fills ring");

    /* Quad and cubic curves reach their endpoints. */
    cb_canvas_clear(&c, cb_color_rgba8(0, 0, 0, 0));
    cb_path_clear(&p);
    cb_path_move_to(&p, 4.0f, 20.0f);
    cb_path_quad_to(&p, 16.0f, 0.0f, 28.0f, 20.0f);
    cb_path_cubic_to(&p, 24.0f, 28.0f, 8.0f, 28.0f, 4.0f, 20.0f);
    cb_path_close(&p);
    cb_canvas_fill_path(&c, &p, red, NULL, CB_BLEND_NORMAL);
    px = cb_canvas_get(&c, 16, 16);
    cb_rt_check(st, px.a > 0.5f, "quad+cubic fill interior");

    /* Arc: full circle. */
    cb_canvas_clear(&c, cb_color_rgba8(0, 0, 0, 0));
    cb_path_clear(&p);
    cb_path_arc(&p, 16.0f, 16.0f, 10.0f, 10.0f, 0.0f, 6.2831853f);
    cb_path_close(&p);
    cb_canvas_fill_path(&c, &p, blue, NULL, CB_BLEND_NORMAL);
    px = cb_canvas_get(&c, 16, 16);
    cb_rt_check(st, cb_near(px.b, 1.0f, 0.02f) && px.a > 0.99f, "arc circle center");
    px = cb_canvas_get(&c, 28, 16);
    cb_rt_check(st, px.a < 0.02f, "arc circle outside");

    /* Round rect */
    cb_canvas_clear(&c, cb_color_rgba8(0, 0, 0, 0));
    {
        CbRect rr = cb_rect_make(4.0f, 4.0f, 24.0f, 24.0f);
        CbPath rp;
        cb_path_init(&rp);
        cb_path_round_rect(&rp, &rr, 6.0f);
        cb_canvas_fill_path(&c, &rp, red, NULL, CB_BLEND_NORMAL);
        cb_path_drop(&rp);
    }
    px = cb_canvas_get(&c, 16, 16);
    cb_rt_check(st, px.a > 0.99f, "round_rect center");
    px = cb_canvas_get(&c, 4, 4);
    cb_rt_check(st, px.a < 0.02f, "round_rect corner cut");
    {
        float radii[4] = {4.0f, 4.0f, 4.0f, 4.0f};
        CbRect rr = cb_rect_make(4.0f, 4.0f, 24.0f, 24.0f);
        cb_canvas_clear(&c, cb_color_rgba8(0, 0, 0, 0));
        cb_canvas_fill_round_rect(&c, &rr, radii, red, CB_BLEND_NORMAL);
        px = cb_canvas_get(&c, 16, 16);
        cb_rt_check(st, px.a > 0.99f, "fill_round_rect center");
        px = cb_canvas_get(&c, 4, 4);
        cb_rt_check(st, px.a < 0.02f, "fill_round_rect corner cut");
    }
    cb_path_drop(&p);
    cb_canvas_drop(&c);
    return 0;
}

static int cb_selftest_stroke(CbRasterCheck *st) {
    CbCanvas c;
    CbStrokeStyle style;
    CbPath p;
    CbColor px;
    cb_canvas_init(&c, 48, 32);
    memset(&style, 0, sizeof(style));
    style.width = 4.0f;
    style.color = cb_color_rgba8(0, 0, 0, 255);
    style.cap = CB_CAP_BUTT;
    style.join = CB_JOIN_MITER;
    style.miter_limit = 4.0f;
    cb_canvas_draw_line(&c, 10.0f, 16.0f, 38.0f, 16.0f, &style, CB_BLEND_NORMAL);
    px = cb_canvas_get(&c, 24, 16);
    cb_rt_check(st, cb_near(px.a, 1.0f, 0.02f), "stroke line center opaque");
    px = cb_canvas_get(&c, 24, 12);
    cb_rt_check(st, px.a < 0.02f, "stroke line outside width");
    px = cb_canvas_get(&c, 9, 16);
    cb_rt_check(st, px.a < 0.02f, "stroke butt cap stops at endpoint");
    px = cb_canvas_get(&c, 24, 14);
    cb_rt_check(st, cb_near(px.a, 1.0f, 0.02f), "stroke width coverage");

    style.cap = CB_CAP_ROUND;
    cb_canvas_clear(&c, cb_color_rgba8(0, 0, 0, 0));
    cb_canvas_draw_line(&c, 10.0f, 16.0f, 38.0f, 16.0f, &style, CB_BLEND_NORMAL);
    px = cb_canvas_get(&c, 8, 16);
    cb_rt_check(st, px.a > 0.5f, "stroke round cap extends");

    style.cap = CB_CAP_SQUARE;
    cb_canvas_clear(&c, cb_color_rgba8(0, 0, 0, 0));
    cb_canvas_draw_line(&c, 10.0f, 16.0f, 38.0f, 16.0f, &style, CB_BLEND_NORMAL);
    px = cb_canvas_get(&c, 8, 16);
    cb_rt_check(st, cb_near(px.a, 1.0f, 0.02f), "stroke square cap extends fully");

    /* Dash: 4 on, 4 off. */
    style.cap = CB_CAP_BUTT;
    style.dash[0] = 4.0f;
    style.dash[1] = 4.0f;
    style.dash_count = 2;
    cb_canvas_clear(&c, cb_color_rgba8(0, 0, 0, 0));
    cb_canvas_draw_line(&c, 10.0f, 16.0f, 42.0f, 16.0f, &style, CB_BLEND_NORMAL);
    px = cb_canvas_get(&c, 12, 16);
    cb_rt_check(st, cb_near(px.a, 1.0f, 0.02f), "dash on segment");
    px = cb_canvas_get(&c, 16, 16);
    cb_rt_check(st, px.a < 0.02f, "dash gap");
    px = cb_canvas_get(&c, 20, 16);
    cb_rt_check(st, cb_near(px.a, 1.0f, 0.02f), "dash second on segment");
    style.dash_count = 0u;

    /* Polyline with round join and closed rect. */
    cb_canvas_clear(&c, cb_color_rgba8(0, 0, 0, 0));
    cb_path_init(&p);
    cb_path_move_to(&p, 6.0f, 6.0f);
    cb_path_line_to(&p, 42.0f, 6.0f);
    cb_path_line_to(&p, 42.0f, 26.0f);
    cb_path_line_to(&p, 6.0f, 26.0f);
    cb_path_close(&p);
    style.join = CB_JOIN_ROUND;
    style.cap = CB_CAP_ROUND;
    style.width = 6.0f;
    cb_canvas_stroke_path(&c, &p, &style, NULL, CB_BLEND_NORMAL);
    px = cb_canvas_get(&c, 24, 6);
    cb_rt_check(st, cb_near(px.a, 1.0f, 0.02f), "stroke closed path top edge");
    px = cb_canvas_get(&c, 6, 26);
    cb_rt_check(st, cb_near(px.a, 1.0f, 0.02f), "stroke closed path closing edge");
    px = cb_canvas_get(&c, 24, 16);
    cb_rt_check(st, px.a < 0.02f, "stroke closed path interior empty");
    cb_path_drop(&p);
    cb_canvas_drop(&c);
    return 0;
}

static int cb_selftest_blends(CbRasterCheck *st) {
    CbCanvas c;
    CbRect r = cb_rect_make(0.0f, 0.0f, 4.0f, 4.0f);
    CbColor base = cb_color_rgba8(128, 128, 128, 255);
    CbColor half = cb_color_rgba8(128, 128, 128, 255);
    CbColor px;

    cb_canvas_init(&c, 4, 4);
    cb_canvas_fill_rect(&c, &r, base, CB_BLEND_NORMAL);
    cb_canvas_fill_rect(&c, &r, half, CB_BLEND_MULTIPLY);
    px = cb_canvas_get(&c, 1, 1);
    cb_rt_check(st, cb_u8_near((uint8_t)(px.r * 255.0f + 0.5f), 64, 2), "blend multiply");

    cb_canvas_clear(&c, base);
    cb_canvas_fill_rect(&c, &r, half, CB_BLEND_SCREEN);
    px = cb_canvas_get(&c, 1, 1);
    cb_rt_check(st, cb_u8_near((uint8_t)(px.r * 255.0f + 0.5f), 192, 2), "blend screen");

    cb_canvas_clear(&c, base);
    cb_canvas_fill_rect(&c, &r, cb_color_rgba8(0, 0, 0, 255), CB_BLEND_DARKEN);
    px = cb_canvas_get(&c, 1, 1);
    cb_rt_check(st, px.r <= 0.01f && px.a > 0.99f, "blend darken");

    cb_canvas_clear(&c, base);
    cb_canvas_fill_rect(&c, &r, cb_color_rgba8(255, 255, 255, 255), CB_BLEND_LIGHTEN);
    px = cb_canvas_get(&c, 1, 1);
    cb_rt_check(st, px.r >= 0.99f, "blend lighten");

    cb_canvas_clear(&c, base);
    cb_canvas_fill_rect(&c, &r, half, CB_BLEND_OVERLAY);
    px = cb_canvas_get(&c, 1, 1);
    cb_rt_check(st, cb_u8_near((uint8_t)(px.r * 255.0f + 0.5f), 128, 3), "blend overlay at 0.5");

    /* Alpha compositing: 50% red over opaque white -> 255,128,128. */
    cb_canvas_clear(&c, cb_color_rgba8(255, 255, 255, 255));
    cb_canvas_fill_rect(&c, &r, cb_color_rgba8(255, 0, 0, 128), CB_BLEND_NORMAL);
    px = cb_canvas_get(&c, 1, 1);
    cb_rt_check(st, px.r >= 0.98f && cb_u8_near((uint8_t)(px.g * 255.0f + 0.5f), 127, 3),
                "alpha composite red over white");

    /* Premultiply helpers + sRGB transfer. */
    {
        CbColor p = cb_color_premultiply(cb_color_rgba8(255, 128, 0, 128));
        CbColor u = cb_color_unpremultiply(p);
        cb_rt_check(st, cb_near(p.r, 128.0f / 255.0f, 0.01f) && cb_near(u.r, 1.0f, 0.01f),
                    "premultiply/unpremultiply round trip");
        cb_rt_check(st, cb_near(cb_linear_to_srgb(cb_srgb_to_linear(0.5f)), 0.5f, 0.002f),
                    "srgb transfer round trip");
    }
    cb_canvas_drop(&c);
    return 0;
}

static int cb_selftest_image(CbRasterCheck *st) {
    CbCanvas c;
    CbImage img, resized;
    int rc;
    memset(&img, 0, sizeof(img));
    img.width = 2u;
    img.height = 2u;
    img.pixels = (uint8_t *)malloc(16u);
    img.owns = 1;
    /* 2x2 checker: red, green / blue, white */
    img.pixels[0] = 255; img.pixels[1] = 0; img.pixels[2] = 0; img.pixels[3] = 255;
    img.pixels[4] = 0; img.pixels[5] = 255; img.pixels[6] = 0; img.pixels[7] = 255;
    img.pixels[8] = 0; img.pixels[9] = 0; img.pixels[10] = 255; img.pixels[11] = 255;
    img.pixels[12] = 255; img.pixels[13] = 255; img.pixels[14] = 255; img.pixels[15] = 255;
    cb_image_resize(&img, 4u, 4u, &resized);
    cb_rt_check(st, resized.width == 4u && resized.height == 4u && resized.pixels != NULL,
                "image resize dims");
    {
        uint8_t *rp = resized.pixels;
        cb_rt_check(st, rp[0] == 255 && rp[1] == 0, "bilinear top-left stays red");
        cb_rt_check(st, rp[60] == 255 && rp[61] == 255, "bilinear bottom-right stays white");
        /* Center of a 4x4 bilinear upscale averages all four texels (~128-ish). */
        cb_rt_check(st, rp[40] > 100 && rp[41] > 100 && rp[42] > 100,
                    "bilinear mixes neighbors");
    }
    cb_image_free(&resized);
    cb_canvas_init(&c, 16, 16);
    rc = cb_canvas_draw_image(&c, &img, 4, 4, 1.0f, CB_BLEND_NORMAL);
    cb_rt_check(st, rc == 0, "draw_image rc");
    {
        CbColor px = cb_canvas_get(&c, 4, 4);
        CbColor p2 = cb_canvas_get(&c, 5, 4);
        cb_rt_check(st, cb_near(px.r, 1.0f, 0.01f) && cb_near(px.a, 1.0f, 0.01f),
                    "draw_image pixel copied");
        cb_rt_check(st, cb_near(p2.g, 1.0f, 0.01f), "draw_image second pixel");
    }
    cb_canvas_clear(&c, cb_color_rgba8(0, 0, 0, 0));
    cb_canvas_draw_image(&c, &img, 0, 0, 0.5f, CB_BLEND_NORMAL);
    {
        CbColor px = cb_canvas_get(&c, 0, 0);
        cb_rt_check(st, cb_u8_near((uint8_t)(px.a * 255.0f + 0.5f), 128, 2), "draw_image opacity");
    }
    cb_image_free(&img);
    cb_rt_check(st, img.pixels == NULL && img.owns == 0, "image free");
    cb_canvas_drop(&c);
    return 0;
}

static int cb_selftest_encode(CbRasterCheck *st) {
    CbCanvas c;
    CbBuf buf;
    CbImage decoded;
    CbRect r;
    CbPath p;
    CbColor px;
    int rc;

    cb_canvas_init(&c, 32, 24);
    cb_canvas_clear(&c, cb_color_rgba8(16, 32, 48, 255));
    r = cb_rect_make(4.0f, 4.0f, 12.0f, 10.0f);
    cb_canvas_fill_rect(&c, &r, cb_color_rgba8(220, 30, 40, 255), CB_BLEND_NORMAL);
    cb_path_init(&p);
    cb_path_arc(&p, 20.0f, 12.0f, 7.0f, 7.0f, 0.0f, 6.2831853f);
    cb_path_close(&p);
    cb_canvas_fill_path(&c, &p, cb_color_rgba8(30, 200, 80, 255), NULL, CB_BLEND_NORMAL);
    cb_path_drop(&p);

    buf.init();
    rc = cb_image_encode_png(&c, &buf);
    cb_rt_check(st, rc == 0 && buf.len > 40u, "png encode");
    cb_rt_check(st, buf.len >= 8u && (uint8_t)buf.data[0] == 0x89 && buf.data[1] == 'P' &&
                       buf.data[2] == 'N' && buf.data[3] == 'G',
                "png signature");
    memset(&decoded, 0, sizeof(decoded));
    rc = cb_image_decode((const unsigned char *)buf.data, buf.len, &decoded, NULL);
    cb_rt_check(st, rc == 0 && decoded.width == 32u && decoded.height == 24u, "png decode roundtrip");
    if (rc == 0) {
        px = cb_canvas_get(&c, 8, 8);
        {
            uint8_t *d = decoded.pixels + ((size_t)8u * 32u + 8u) * 4u;
            cb_rt_check(st, cb_u8_near(d[0], (int)(px.r * 255.0f + 0.5f), 1) &&
                               cb_u8_near(d[1], (int)(px.g * 255.0f + 0.5f), 1),
                        "png pixel roundtrip");
        }
        cb_image_free(&decoded);
    }
    buf.clear();
    rc = cb_image_encode_jpeg(&c, 85, &buf);
    cb_rt_check(st, rc == 0 && buf.len > 100u, "jpeg encode");
    cb_rt_check(st, buf.len >= 3u && (uint8_t)buf.data[0] == 0xFF &&
                       (uint8_t)buf.data[1] == 0xD8 && (uint8_t)buf.data[2] == 0xFF,
                "jpeg soi");
    buf.drop();
    cb_canvas_drop(&c);
    return 0;
}

static int cb_selftest_filters(CbRasterCheck *st) {
    CbCanvas c;
    CbRect r;
    CbColor px;
    float sum_before = 0.0f, sum_after = 0.0f;
    int x, y;

    cb_canvas_init(&c, 16, 16);
    cb_canvas_set(&c, 8, 8, cb_color_rgba8(255, 20, 20, 255));
    cb_canvas_blur(&c, NULL, 1.0f);
    px = cb_canvas_get(&c, 8, 8);
    cb_rt_check(st, px.a > 0.01f && px.a < 0.99f, "blur spreads center alpha");
    px = cb_canvas_get(&c, 9, 8);
    cb_rt_check(st, px.a > 0.01f, "blur spreads to neighbor");
    px = cb_canvas_get(&c, 1, 1);
    cb_rt_check(st, px.a < 0.001f, "blur leaves far pixel transparent");

    cb_canvas_clear(&c, cb_color_rgba8(0, 0, 0, 0));
    cb_canvas_set(&c, 8, 8, cb_color_rgba8(255, 255, 255, 255));
    cb_canvas_blur(&c, NULL, 1.5f);
    for (y = 0; y < 16; y++)
        for (x = 0; x < 16; x++) sum_after += cb_canvas_get(&c, x, y).a;
    cb_rt_check(st, cb_near(sum_after, 1.0f, 0.15f), "blur preserves total alpha");
    (void)sum_before;

    r = cb_rect_make(0.0f, 0.0f, 16.0f, 16.0f);
    cb_canvas_clear(&c, cb_color_rgba8(100, 100, 100, 255));
    cb_canvas_apply_alpha(&c, &r, 0.5f);
    px = cb_canvas_get(&c, 3, 3);
    cb_rt_check(st, cb_u8_near((uint8_t)(px.a * 255.0f + 0.5f), 128, 2),
                "apply_alpha halves alpha");
    cb_canvas_drop(&c);
    return 0;
}

int cb_raster_selftest(void) {
    CbRasterCheck st;
    st.passed = 0;
    st.failed = 0;
    cb_selftest_canvas_pixels(&st);
    cb_selftest_paths_fill(&st);
    cb_selftest_stroke(&st);
    cb_selftest_blends(&st);
    cb_selftest_image(&st);
    cb_selftest_encode(&st);
    cb_selftest_filters(&st);
    printf("raster selftest: %d passed, %d failed\n", st.passed, st.failed);
    return st.failed;
}
