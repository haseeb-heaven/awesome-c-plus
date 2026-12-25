/* C+ stb demo: a procedural image pipeline through stb_image and
 * stb_image_write.
 *
 *   1. generate a fractal value-noise "plasma" in memory,
 *   2. encode it as a PNG (stb_image_write),
 *   3. decode the PNG back (stb_image) and compare it pixel by pixel,
 *   4. box-blur the decoded pixels and encode the result as a second PNG.
 *
 *   sh examples/stb_demos/run.sh
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "stdlib/error.hp"
#include "stdlib/image.hp"

#define LAB_WIDTH 512
#define LAB_HEIGHT 256
#define PLASMA_PNG "screenshots/stb_image_plasma.png"
#define BLURRED_PNG "screenshots/stb_image_blurred.png"

/* Integer hash: deterministic on every platform (no floating point). */
static unsigned int hash2(unsigned int x, unsigned int y) {
    unsigned int value = x * 374761393u + y * 668265263u;
    value = (value ^ (value >> 13)) * 1274126177u;
    return value ^ (value >> 16);
}

/* Linear interpolation with a fixed-point weight in 0..256. */
static int lerp_fixed(int from, int to, int weight) {
    return from + (((to - from) * weight) >> 8);
}

/* Bilinearly interpolated value noise on a grid of `cell` pixels. */
static unsigned int value_noise(unsigned int x, unsigned int y,
                                unsigned int cell) {
    // Double division: integer division by a variable cannot be proven
    // nonzero, while floating division has defined semantics and the cast
    // back is a checked conversion.
    unsigned int grid_x = (unsigned int)((double)x / (double)cell);
    unsigned int grid_y = (unsigned int)((double)y / (double)cell);
    unsigned int local_x = x - grid_x * cell;
    unsigned int local_y = y - grid_y * cell;
    unsigned int weight_x =
        (unsigned int)(((double)local_x * 256.0) / (double)cell);
    unsigned int weight_y =
        (unsigned int)(((double)local_y * 256.0) / (double)cell);
    int n00 = (int)(hash2(grid_x, grid_y) & 255u);
    int n10 = (int)(hash2(grid_x + 1u, grid_y) & 255u);
    int n01 = (int)(hash2(grid_x, grid_y + 1u) & 255u);
    int n11 = (int)(hash2(grid_x + 1u, grid_y + 1u) & 255u);
    int top = lerp_fixed(n00, n10, (int)weight_x);
    int bottom = lerp_fixed(n01, n11, (int)weight_x);
    return (unsigned int)lerp_fixed(top, bottom, (int)weight_y);
}

static unsigned char clamp_byte(int value) {
    if (value < 0)
        return 0;
    if (value > 255)
        return 255;
    return (unsigned char)value;
}

/* Three octaves of value noise, 0..255. */
static unsigned int plasma_at(unsigned int x, unsigned int y) {
    unsigned int total = value_noise(x, y, 64u) +
                          value_noise(x, y, 32u) / 2u +
                          value_noise(x, y, 16u) / 4u;
    return total * 255u / (255u + 127u + 63u);
}

int main(void) {
    error err = error();
    unsigned char *plasma = (unsigned char *)calloc(
        (size_t)LAB_WIDTH * (size_t)LAB_HEIGHT * 3u, 1u);
    if (plasma == NULL) {
        print("IMAGE_LAB fail=alloc");
        return 1;
    }

    unsigned long long checksum = 1469598103934665603ULL;
    for (int y = 0; y < LAB_HEIGHT; y++) {
        for (int x = 0; x < LAB_WIDTH; x++) {
            unsigned int value = plasma_at((unsigned int)x, (unsigned int)y);
            int level = (int)value;
            size_t at = ((size_t)y * LAB_WIDTH + (size_t)x) * 3u;
            plasma[at] = clamp_byte(level * 2 - 128);
            plasma[at + 1] = clamp_byte(255 - abs(level - 128) * 2);
            plasma[at + 2] = clamp_byte(255 - level * 2);
            checksum ^= plasma[at];
            checksum *= 1099511628211ULL;
            checksum ^= plasma[at + 1];
            checksum *= 1099511628211ULL;
            checksum ^= plasma[at + 2];
            checksum *= 1099511628211ULL;
        }
    }

    image encoded =
        image_from_pixels(plasma, LAB_WIDTH, LAB_HEIGHT, 3, &err);
    if (!encoded.valid() || encoded.write_png(PLASMA_PNG, &err) != STDLIB_OK) {
        print("IMAGE_LAB fail=png", err.what());
        free(plasma);
        encoded.drop();
        return 2;
    }
    encoded.drop();

    /* Decode the PNG back and compare it with the generated pixels. */
    image decoded = image(PLASMA_PNG, 3, &err);
    if (!decoded.valid()) {
        print("IMAGE_LAB fail=decode", err.what());
        free(plasma);
        return 3;
    }
    int mismatches = 0;
    if (decoded.width() != LAB_WIDTH || decoded.height() != LAB_HEIGHT)
        mismatches = -1;
    else {
        for (int y = 0; y < LAB_HEIGHT && mismatches == 0; y++) {
            for (int x = 0; x < LAB_WIDTH; x++) {
                const unsigned char *pixel = decoded.pixel(x, y);
                size_t at = ((size_t)y * LAB_WIDTH + (size_t)x) * 3u;
                if (pixel == NULL || pixel[0] != plasma[at] ||
                    pixel[1] != plasma[at + 1] || pixel[2] != plasma[at + 2]) {
                    mismatches++;
                    break;
                }
            }
        }
    }

    /* 3x3 box blur of the decoded pixels, encoded as a second PNG. */
    unsigned char *blurred = (unsigned char *)calloc(
        (size_t)LAB_WIDTH * (size_t)LAB_HEIGHT * 3u, 1u);
    if (blurred == NULL) {
        print("IMAGE_LAB fail=alloc-blur");
        free(plasma);
        decoded.drop();
        return 4;
    }
    for (int y = 0; y < LAB_HEIGHT; y++) {
        for (int x = 0; x < LAB_WIDTH; x++) {
            unsigned int total[3] = {0u, 0u, 0u};
            unsigned int samples = 0u;
            for (int dy = -1; dy <= 1; dy++) {
                for (int dx = -1; dx <= 1; dx++) {
                    int sx = x + dx;
                    int sy = y + dy;
                    if (sx < 0 || sx >= LAB_WIDTH || sy < 0 || sy >= LAB_HEIGHT)
                        continue;
                    const unsigned char *pixel = decoded.pixel(sx, sy);
                    if (pixel == NULL)
                        continue;
                    total[0] += pixel[0];
                    total[1] += pixel[1];
                    total[2] += pixel[2];
                    samples++;
                }
            }
            size_t at = ((size_t)y * LAB_WIDTH + (size_t)x) * 3u;
            blurred[at] =
                (unsigned char)((double)total[0] / (double)samples);
            blurred[at + 1] =
                (unsigned char)((double)total[1] / (double)samples);
            blurred[at + 2] =
                (unsigned char)((double)total[2] / (double)samples);
        }
    }
    image smooth =
        image_from_pixels(blurred, LAB_WIDTH, LAB_HEIGHT, 3, &err);
    int status = 0;
    if (!smooth.valid() || smooth.write_png(BLURRED_PNG, &err) != STDLIB_OK) {
        print("IMAGE_LAB fail=png-blur", err.what());
        status = 5;
    } else {
        print("IMAGE_LAB plasma=", PLASMA_PNG, " blurred=", BLURRED_PNG,
              " width=", LAB_WIDTH, " height=", LAB_HEIGHT,
              " mismatches=", mismatches, " checksum=", checksum);
    }

    smooth.drop();
    decoded.drop();
    free(blurred);
    free(plasma);
    return status;
}
