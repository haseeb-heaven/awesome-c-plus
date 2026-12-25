/* C+ media proof: real font rasterisation through stdlib/text.hp.
 *
 * Library: stb_truetype (public domain / MIT), vendored in third_party/stb and
 * wrapped by stdlib/text.hp.
 *
 * Proof: find a TrueType font that exists on this machine (override with the
 * CPLUS_FONT environment variable), measure a string, rasterise it into an
 * 8-bit coverage bitmap, count inked pixels and write a PNG through
 * stdlib/image.hp so the result is inspectable.
 *
 *   sh examples/apps/build.sh text_proof
 *   CPLUS_FONT=/path/to/font.ttf ./out/text_proof
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "stdlib/error.hp"
#include "stdlib/image.hp"
#include "stdlib/text.hp"

#define TEXT "C+ stdlib text.hp"
#define PX 48.0f
#define PAD 12

static const char *const candidates[] = {
    "/System/Library/Fonts/Supplemental/Arial.ttf",
    "/System/Library/Fonts/Supplemental/Verdana.ttf",
    "/Library/Fonts/Arial.ttf",
    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
    "/usr/share/fonts/TTF/DejaVuSans.ttf",
    "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
    "C:\\Windows\\Fonts\\arial.ttf",
    NULL,
};

int main(void) {
    const char *override = getenv("CPLUS_FONT");
    const char *path = override != NULL && override[0] != '\0'
                           ? override
                           : font_find(candidates);
    error err = error();
    int width;
    int height;
    int ink = 0;
    int x;
    int y;
    size_t pixel_count;
    unsigned char *alpha;
    unsigned char *rgb;

    if (path == NULL) {
        print("TEXT_PROOF skipped=no-font (set CPLUS_FONT)");
        return 1;
    }

    font face = font(path, &err);
    if (!face.valid()) {
        print("TEXT_PROOF fail=load", err.what());
        return 2;
    }

    width = (int)(face.width(TEXT, PX) + 0.5f) + PAD * 2;
    height = (int)(face.line_height(PX) + 0.5f) + PAD * 2;
    if (width <= 0 || height <= 0 || width > 4096 || height > 1024) {
        print("TEXT_PROOF fail=size", width, height);
        return 3;
    }

    {
        size_t wide = (size_t)width;
        size_t tall = (size_t)height;
        pixel_count = wide * tall;
    }
    alpha = (unsigned char *)malloc(pixel_count);
    rgb = (unsigned char *)malloc(pixel_count * 3u);
    if (alpha == NULL || rgb == NULL) {
        free(alpha);
        free(rgb);
        print("TEXT_PROOF fail=alloc");
        return 4;
    }

    if (face.render(TEXT, PX, alpha, width, height, &err) != STDLIB_OK) {
        free(alpha);
        free(rgb);
        print("TEXT_PROOF fail=render", err.what());
        return 5;
    }

    for (y = 0; y < height; y++) {
        for (x = 0; x < width; x++) {
            size_t at = (size_t)y * (size_t)width + (size_t)x;
            unsigned char coverage = alpha[at];
            size_t out = at * 3u;
            unsigned int background = 255u - (unsigned int)coverage;
            unsigned int red = ((unsigned int)coverage * 235u + background * 14u) / 255u;
            unsigned int green = ((unsigned int)coverage * 245u + background * 20u) / 255u;
            unsigned int blue = ((unsigned int)coverage * 255u + background * 34u) / 255u;
            /* White ink on a dark blue background, like a terminal. */
            rgb[out] = (unsigned char)red;
            rgb[out + 1] = (unsigned char)green;
            rgb[out + 2] = (unsigned char)blue;
            if (coverage > 0)
                ink++;
        }
    }

    image proof = image_from_pixels(rgb, width, height, 3, &err);
    if (!proof.valid() ||
        proof.write_png("out/text_proof.png", &err) != STDLIB_OK) {
        free(alpha);
        free(rgb);
        print("TEXT_PROOF fail=png", err.what());
        return 6;
    }

    {
        float ascent_px = face.ascent(PX) * 100.0f;
        int ascent_centi = (int)ascent_px;
        print("TEXT_PROOF font=", path, " bytes=", face.size_bytes(),
              " px=", (int)PX);
        print("TEXT_PROOF w=", width, " h=", height, " ink=", ink,
              " ascent_centi=", ascent_centi);
    }
    print("TEXT_PROOF png=out/text_proof.png");

    proof.drop();
    free(alpha);
    free(rgb);
    face.drop();
    return ink > 100 ? 0 : 7;
}
