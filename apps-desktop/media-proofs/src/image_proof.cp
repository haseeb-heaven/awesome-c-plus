/* C+ media proof: image encode/decode through stdlib/image.hp.
 *
 * Library: stb_image + stb_image_write (public domain / MIT), vendored in
 * third_party/stb and wrapped by stdlib/image.hp.
 *
 * Proof: build a gradient in memory, write it as PNG, decode the PNG back,
 * compare a few pixels and report the exact dimensions/channels.
 *
 *   sh examples/apps/build.sh image_proof
 *   ./out/image_proof
 */
#include <stdio.h>
#include "stdlib/error.hp"
#include "stdlib/image.hp"

#define W 64
#define H 64

int main(void) {
    error err = error();
    unsigned char pixels[W * H * 3];
    int x;
    int y;
    int mismatches = 0;

    for (y = 0; y < H; y++) {
        for (x = 0; x < W; x++) {
            size_t at = ((size_t)y * W + (size_t)x) * 3;
            int red = x * 4;
            int green = y * 4;
            int blue = (x + y) * 2;
            pixels[at] = (unsigned char)red;
            pixels[at + 1] = (unsigned char)green;
            pixels[at + 2] = (unsigned char)blue;
        }
    }

    image source = image_from_pixels(pixels, W, H, 3, &err);
    if (!source.valid()) {
        print("IMAGE_PROOF fail=source", err.what());
        return 1;
    }
    if (source.write_png("out/image_proof.png", &err) != STDLIB_OK) {
        print("IMAGE_PROOF fail=write", err.what());
        return 2;
    }

    image loaded = image("out/image_proof.png", 3, &err);
    if (!loaded.valid()) {
        print("IMAGE_PROOF fail=reload", err.what());
        return 3;
    }

    for (y = 0; y < H; y++) {
        for (x = 0; x < W; x++) {
            const unsigned char *a = source.pixel(x, y);
            const unsigned char *b = loaded.pixel(x, y);
            if (a[0] != b[0] || a[1] != b[1] || a[2] != b[2])
                mismatches++;
        }
    }

    print("IMAGE_PROOF w=", loaded.width(), " h=", loaded.height(),
          " channels=", loaded.channels());
    print("IMAGE_PROOF bytes=", loaded.size_bytes(), " mismatches=", mismatches,
          " roundtrip=", mismatches == 0 ? 1 : 0);

    loaded.drop();
    source.drop();
    return mismatches == 0 ? 0 : 4;
}
