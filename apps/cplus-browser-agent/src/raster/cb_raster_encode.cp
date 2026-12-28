/* cb_raster_encode.cp — PNG and JPEG encoding through the stb shim. */
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "cb_raster_internal.hp"

int cb_image_encode_png(const CbCanvas *canvas, CbBuf *out) {
    CPLUS_NULLABLE unsigned char *encoded = NULL;
    size_t encoded_len = 0;
    int rc;
    if (!out) return -1;
    cb_buf_clear(out);
    if (!canvas || !canvas->pixels || canvas->width == 0u || canvas->height == 0u) return -1;
    rc = cb_shim_encode_png(canvas->pixels, (int)canvas->width, (int)canvas->height,
                            (int)canvas->stride, &encoded, &encoded_len);
    if (rc != 0 || !encoded) return -1;
    rc = cb_buf_append(out, (const char *)encoded, encoded_len);
    cb_shim_buffer_free(encoded);
    return rc == 0 ? 0 : -1;
}

int cb_image_encode_jpeg(const CbCanvas *canvas, int quality, CbBuf *out) {
    unsigned char *rgb;
    CPLUS_NULLABLE unsigned char *encoded = NULL;
    size_t encoded_len = 0;
    uint32_t x, y;
    int rc;
    if (!out) return -1;
    cb_buf_clear(out);
    if (!canvas || !canvas->pixels || canvas->width == 0u || canvas->height == 0u) return -1;
    if (quality < 1) quality = 1;
    if (quality > 100) quality = 100;
    rgb = (unsigned char *)malloc((size_t)canvas->width * (size_t)canvas->height * 3u);
    if (!rgb) return -1;
    for (y = 0; y < canvas->height; y++) {
        const uint8_t *row = canvas->pixels + (size_t)y * canvas->stride;
        for (x = 0; x < canvas->width; x++) {
            const uint8_t *p = row + (size_t)x * 4u;
            size_t di = ((size_t)y * canvas->width + x) * 3u;
            uint32_t a = p[3];
            uint32_t inv = 255u - a;
            rgb[di] = (uint8_t)((p[0] * a + 255u * inv + 127u) / 255u);
            rgb[di + 1u] = (uint8_t)((p[1] * a + 255u * inv + 127u) / 255u);
            rgb[di + 2u] = (uint8_t)((p[2] * a + 255u * inv + 127u) / 255u);
        }
    }
    rc = cb_shim_encode_jpeg(rgb, (int)canvas->width, (int)canvas->height, quality, &encoded,
                             &encoded_len);
    free(rgb);
    if (rc != 0 || !encoded) return -1;
    rc = cb_buf_append(out, (const char *)encoded, encoded_len);
    cb_shim_buffer_free(encoded);
    return rc == 0 ? 0 : -1;
}
