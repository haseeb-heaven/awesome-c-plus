/* cb_raster_image.cp — image decode (shim), bilinear resample and canvas blit
 * wrappers. The bodies live on CbImage and CbCanvas in cb_raster.hp. */
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include "cb_raster_internal.hp"

int cb_image_decode(const unsigned char *data, size_t len, CbImage *out, const char **err) {
    return out ? out->decode(data, len, err) : -1;
}

void cb_image_free(CbImage *image) {
    if (image) image->drop();
}

int cb_image_resize(const CbImage *src, uint32_t width, uint32_t height, CbImage *dst) {
    CbImage *m = (CbImage *)src;
    return m ? m->resize(width, height, dst) : -1;
}

int cb_canvas_draw_image(CbCanvas *dst, const CbImage *src, int dx, int dy, float opacity,
                         CbBlendMode mode) {
    return dst ? dst->draw_image(src, dx, dy, opacity, mode) : -1;
}
