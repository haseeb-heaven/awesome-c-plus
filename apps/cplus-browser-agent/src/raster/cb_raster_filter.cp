/* cb_raster_filter.cp — blur and alpha mask wrappers. The filter bodies live
 * on CbCanvas::blur / CbCanvas::apply_alpha in cb_raster.hp. */
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include "cb_raster_internal.hp"

void cb_canvas_blur(CbCanvas *canvas, const CbRect *rect, float sigma) {
    if (canvas) canvas->blur(rect, sigma);
}

void cb_canvas_apply_alpha(CbCanvas *canvas, const CbRect *rect, float factor) {
    if (canvas) canvas->apply_alpha(rect, factor);
}
