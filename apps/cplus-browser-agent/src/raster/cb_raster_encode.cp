/* cb_raster_encode.cp — PNG and JPEG encoder wrappers. The encoder bodies
 * live on CbCanvas::encode_png / encode_jpeg in cb_raster.hp. */
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "cb_raster_internal.hp"

int cb_image_encode_png(const CbCanvas *canvas, CbBuf *out) {
    CbCanvas *m = (CbCanvas *)canvas;
    return m ? m->encode_png(out) : -1;
}

int cb_image_encode_jpeg(const CbCanvas *canvas, int quality, CbBuf *out) {
    CbCanvas *m = (CbCanvas *)canvas;
    return m ? m->encode_jpeg(quality, out) : -1;
}
