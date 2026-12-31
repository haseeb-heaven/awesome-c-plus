/* cb_raster_path.cp — CbPath construction, arcs and flattening live on the
 * CbPath / CbFlatPath classes in cb_raster.hp; this unit keeps the public
 * cb_path_* wrappers and the flatten entry points. */
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include "cb_raster_internal.hp"

void cb_path_init(CbPath *path) {
    if (path) path->init();
}

void cb_path_drop(CbPath *path) {
    if (path) path->drop();
}

void cb_path_clear(CbPath *path) {
    if (path) path->clear();
}

int cb_path_move_to(CbPath *path, float x, float y) {
    return path ? path->move_to(x, y) : -1;
}

int cb_path_line_to(CbPath *path, float x, float y) {
    return path ? path->line_to(x, y) : -1;
}

int cb_path_quad_to(CbPath *path, float cx, float cy, float x, float y) {
    return path ? path->quad_to(cx, cy, x, y) : -1;
}

int cb_path_cubic_to(CbPath *path, float c1x, float c1y, float c2x, float c2y, float x, float y) {
    return path ? path->cubic_to(c1x, c1y, c2x, c2y, x, y) : -1;
}

int cb_path_close(CbPath *path) {
    return path ? path->close() : -1;
}

int cb_path_rect(CbPath *path, const CbRect *rect) {
    return path ? path->rect(rect) : -1;
}

int cb_path_round_rect(CbPath *path, const CbRect *rect, float radius) {
    return path ? path->round_rect(rect, radius) : -1;
}

int cb_path_arc(CbPath *path, float cx, float cy, float rx, float ry,
                float start_angle, float sweep) {
    return path ? path->arc(cx, cy, rx, ry, start_angle, sweep) : -1;
}

int cb_flatten_path(const CbPath *path, float tolerance, CbFlatPath *out) {
    return out ? out->flatten(path, tolerance) : -1;
}

void cb_flat_path_drop(CbFlatPath *flat) {
    if (flat) flat->drop();
}
