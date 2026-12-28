/* fc_image_internal.h — internal helpers shared by the image decoders.
 * Not a public contract: only files under src/image/ include this. */
#ifndef FC_IMAGE_INTERNAL_H
#define FC_IMAGE_INTERNAL_H

#include <stdint.h>
#include "../include/fc_image.hp"

typedef struct fc_buf {
    unsigned char *data;
    uint32_t len;
    uint32_t cap;
} fc_buf;

int fc_buf_reserve(fc_buf *b, uint32_t extra);
int fc_buf_append(fc_buf *b, const unsigned char *src, uint32_t n);
int fc_buf_byte(fc_buf *b, unsigned char v);
void fc_buf_free(fc_buf *b);

/* DEFLATE / zlib (fc_image_inflate.cp). */
int fc_inflate_zlib(const unsigned char *src, uint32_t len, unsigned char **out, uint32_t *out_len);

/* Decoders; each returns 0 on success and fills out->width/height/rgba. */
int fc_image_decode_png(const unsigned char *bytes, uint32_t len, fc_bitmap *out);
int fc_image_decode_jpeg(const unsigned char *bytes, uint32_t len, fc_bitmap *out);
int fc_image_decode_bmp(const unsigned char *bytes, uint32_t len, fc_bitmap *out);
int fc_image_decode_tga(const unsigned char *bytes, uint32_t len, fc_bitmap *out);
int fc_image_decode_gif(const unsigned char *bytes, uint32_t len, fc_bitmap *out);

int fc_base64_decode(const char *in, uint32_t len, unsigned char **out, uint32_t *out_len);
int fc_image_bitmap_alloc(fc_bitmap *out, uint32_t w, uint32_t h);

#endif /* FC_IMAGE_INTERNAL_H */
