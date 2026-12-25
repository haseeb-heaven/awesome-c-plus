/* C+ stb demo: a typographic poster rendered with stb_truetype.
 *
 * Library: stb_truetype (public domain / MIT), vendored in third_party/stb
 * and wrapped by stdlib/text.hp.  The glyph bitmaps are composited into an
 * RGB canvas that is written as a real PNG through stb_image_write.
 *
 *   sh examples/stb_demos/run.sh
 *   CPLUS_FONT=/path/to/font.ttf sh examples/stb_demos/run.sh
 *
 * The demo is deterministic: same font, same pixels.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "stdlib/error.hp"
#include "stdlib/image.hp"
#include "stdlib/text.hp"

#define POSTER_WIDTH 960
#define POSTER_HEIGHT 640
#define POSTER_PNG "screenshots/stb_text_poster.png"

static const char *const font_candidates[] = {
    "/System/Library/Fonts/Supplemental/Arial.ttf",
    "/System/Library/Fonts/Supplemental/Verdana.ttf",
    "/Library/Fonts/Arial.ttf",
    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
    "/usr/share/fonts/TTF/DejaVuSans.ttf",
    "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
    "C:\\Windows\\Fonts\\arial.ttf",
    NULL,
};

typedef struct {
    unsigned char red;
    unsigned char green;
    unsigned char blue;
} Color3;

/* Renders one line of text and blends it in; returns the inked pixel count
 * and the advance width in pixels. */
static int draw_line(font *face, unsigned char *canvas, const char *text,
                     float pixel_height, int origin_x, int origin_y,
                     Color3 color, int *out_width) {
    float advance = face->width(text, pixel_height);
    float line_box = face->line_height(pixel_height);
    int bitmap_width = (int)advance + 4;
    int bitmap_height = (int)line_box + 4;
    int ink = 0;
    error err = error();
    if (out_width != NULL)
        *out_width = (int)advance;
    if (bitmap_width <= 0 || bitmap_height <= 0)
        return 0;
    unsigned char *coverage = (unsigned char *)calloc(
        (size_t)bitmap_width * (size_t)bitmap_height, 1u);
    if (coverage == NULL)
        return 0;
    if (face->render(text, pixel_height, coverage, bitmap_width, bitmap_height,
                     &err) == STDLIB_OK) {
        for (int row = 0; row < bitmap_height; row++) {
            int canvas_y = origin_y + row;
            if (canvas_y < 0 || canvas_y >= POSTER_HEIGHT)
                continue;
            for (int column = 0; column < bitmap_width; column++) {
                int canvas_x = origin_x + column;
                if (canvas_x < 0 || canvas_x >= POSTER_WIDTH)
                    continue;
                unsigned int alpha =
                    (unsigned int)coverage[(size_t)row * (size_t)bitmap_width +
                                           (size_t)column];
                if (alpha == 0u)
                    continue;
                ink++;
                size_t at =
                    ((size_t)canvas_y * POSTER_WIDTH + (size_t)canvas_x) * 3u;
                unsigned int keep = 255u - alpha;
                canvas[at] = (unsigned char)(((unsigned int)canvas[at] * keep +
                                              (unsigned int)color.red * alpha) /
                                             255u);
                canvas[at + 1] = (unsigned char)(
                    ((unsigned int)canvas[at + 1] * keep +
                     (unsigned int)color.green * alpha) /
                    255u);
                canvas[at + 2] = (unsigned char)(
                    ((unsigned int)canvas[at + 2] * keep +
                     (unsigned int)color.blue * alpha) /
                    255u);
            }
        }
    } else {
        fprintf(stderr, "TEXT_POSTER render failed: %s\n", err.what());
    }
    free(coverage);
    return ink;
}

int main(void) {
    const char *override_path = getenv("CPLUS_FONT");
    const char *path = override_path != NULL && override_path[0] != '\0'
                           ? override_path
                           : font_find(font_candidates);
    error err = error();
    if (path == NULL) {
        print("TEXT_POSTER skipped=no-font (set CPLUS_FONT)");
        return 1;
    }

    font face = font(path, &err);
    if (!face.valid()) {
        print("TEXT_POSTER fail=load", err.what());
        return 2;
    }

    unsigned char *canvas = (unsigned char *)calloc(
        (size_t)POSTER_WIDTH * (size_t)POSTER_HEIGHT * 3u, 1u);
    if (canvas == NULL) {
        print("TEXT_POSTER fail=alloc");
        face.drop();
        return 3;
    }

    /* Background: vertical indigo gradient with a faint dot grid. */
    for (int y = 0; y < POSTER_HEIGHT; y++) {
        unsigned int shade = (unsigned int)(y * 90 / POSTER_HEIGHT);
        for (int x = 0; x < POSTER_WIDTH; x++) {
            size_t at = ((size_t)y * POSTER_WIDTH + (size_t)x) * 3u;
            unsigned int dot = ((x % 48 == 0) && (y % 48 == 0)) ? 26u : 0u;
            canvas[at] = (unsigned char)(10u + shade + dot);
            canvas[at + 1] = (unsigned char)(14u + shade / 2u + dot);
            canvas[at + 2] = (unsigned char)(30u + shade + dot);
        }
    }

    Color3 title_color = {130, 200, 255};
    Color3 subtitle_color = {200, 210, 230};
    Color3 accent_color = {150, 230, 170};
    Color3 warm_color = {235, 190, 120};
    Color3 glyph_color = {240, 240, 250};

    int ink_total = 0;
    int line_width = 0;
    int y = 64;
    ink_total += draw_line(&face, canvas, "stb_truetype", 88.0f, 56, y,
                           title_color, &line_width);
    y += 118;
    ink_total += draw_line(&face, canvas,
                           "single-file C libraries, rendered in Modern C+",
                           32.0f, 60, y, subtitle_color, &line_width);
    y += 62;
    ink_total += draw_line(&face, canvas,
                           "nothings/stb  ->  stdlib/text.hp", 26.0f, 60, y,
                           accent_color, &line_width);
    y += 56;
    ink_total += draw_line(&face, canvas,
                           "stb_image - stb_image_write - stb_rect_pack - stb_truetype",
                           20.0f, 60, y, warm_color, &line_width);
    y += 70;
    ink_total += draw_line(&face, canvas, "0123456789  Aa Bb Cc Dd Ee",
                           44.0f, 56, y, glyph_color, &line_width);
    y += 76;
    ink_total += draw_line(&face, canvas, "The quick brown fox jumps over the lazy dog",
                           28.0f, 60, y, subtitle_color, &line_width);
    y += 56;
    ink_total += draw_line(&face, canvas, "THE QUICK BROWN FOX JUMPS OVER THE LAZY DOG",
                           20.0f, 60, y, accent_color, &line_width);
    y += 52;
    ink_total += draw_line(&face, canvas, "Sphinx of black quartz, judge my vow.",
                           20.0f, 60, y, warm_color, &line_width);

    image poster = image_from_pixels(canvas, POSTER_WIDTH, POSTER_HEIGHT, 3, &err);
    int status = 0;
    if (!poster.valid() || poster.write_png(POSTER_PNG, &err) != STDLIB_OK) {
        print("TEXT_POSTER fail=png", err.what());
        status = 4;
    } else {
        print("TEXT_POSTER png=", POSTER_PNG, " width=", POSTER_WIDTH,
              " height=", POSTER_HEIGHT, " ink=", ink_total);
        print("TEXT_POSTER font=", path, " bytes=", face.size_bytes());
    }

    poster.drop();
    free(canvas);
    face.drop();
    return status;
}
