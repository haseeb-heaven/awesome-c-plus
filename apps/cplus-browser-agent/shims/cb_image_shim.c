/* cb_image_shim.c — C ABI around the SDK's vendored stb_image / stb_image_write.
 *
 * Compiled by build.sh with `clang -O2 -c` and linked into the C+ binary.
 * Every allocation returned to C+ is freed through cb_shim_image_free or
 * cb_shim_buffer_free; no stb symbol leaks into the C+ translation units.
 */
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stddef.h>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_BMP
#define STBI_ONLY_GIF
#include "stb_image.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

int cb_shim_image_decode(const unsigned char *data, size_t len, unsigned char **out_pixels,
                         uint32_t *out_w, uint32_t *out_h, const char **err) {
    int w = 0, h = 0, n = 0;
    unsigned char *px;
    if (err) *err = NULL;
    if (!data || len == 0 || !out_pixels || !out_w || !out_h) {
        if (err) *err = "empty or invalid image input";
        return -1;
    }
    px = stbi_load_from_memory(data, (int)len, &w, &h, &n, 4);
    if (!px || w <= 0 || h <= 0) {
        if (err) *err = stbi_failure_reason();
        if (!*err) *err = "unsupported or corrupt image";
        return -1;
    }
    *out_pixels = px;
    *out_w = (uint32_t)w;
    *out_h = (uint32_t)h;
    return 0;
}

void cb_shim_image_free(void *p) {
    if (p) stbi_image_free(p);
}

typedef struct CbShimWriter {
    unsigned char *data;
    size_t len;
    size_t cap;
} CbShimWriter;

static void cb_shim_write_cb(void *ctx, void *data, int size) {
    CbShimWriter *writer = (CbShimWriter *)ctx;
    size_t need;
    if (!writer || !data || size <= 0) return;
    need = writer->len + (size_t)size;
    if (need > writer->cap) {
        size_t next = writer->cap ? writer->cap * 2 : 4096;
        unsigned char *grown;
        while (next < need) next *= 2;
        grown = (unsigned char *)realloc(writer->data, next);
        if (!grown) return;
        writer->data = grown;
        writer->cap = next;
    }
    memcpy(writer->data + writer->len, data, (size_t)size);
    writer->len = need;
}

int cb_shim_encode_png(const unsigned char *rgba, int w, int h, int stride,
                       unsigned char **out_data, size_t *out_len) {
    CbShimWriter writer;
    int ok;
    if (!rgba || w <= 0 || h <= 0 || !out_data || !out_len) return -1;
    if (stride <= 0) stride = w * 4;
    writer.data = NULL;
    writer.len = 0;
    writer.cap = 0;
    ok = stbi_write_png_to_func(cb_shim_write_cb, &writer, w, h, 4, rgba, stride);
    if (!ok || !writer.data) {
        free(writer.data);
        return -1;
    }
    *out_data = writer.data;
    *out_len = writer.len;
    return 0;
}

int cb_shim_encode_jpeg(const unsigned char *rgb, int w, int h, int quality,
                        unsigned char **out_data, size_t *out_len) {
    CbShimWriter writer;
    int ok;
    if (!rgb || w <= 0 || h <= 0 || !out_data || !out_len) return -1;
    if (quality < 1) quality = 1;
    if (quality > 100) quality = 100;
    writer.data = NULL;
    writer.len = 0;
    writer.cap = 0;
    ok = stbi_write_jpg_to_func(cb_shim_write_cb, &writer, w, h, 3, rgb, quality);
    if (!ok || !writer.data) {
        free(writer.data);
        return -1;
    }
    *out_data = writer.data;
    *out_len = writer.len;
    return 0;
}

void cb_shim_buffer_free(void *p) {
    free(p);
}
