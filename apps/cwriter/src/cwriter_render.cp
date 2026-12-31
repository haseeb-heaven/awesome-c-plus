/*
 * cwriter_render.cp — translation unit for the SDL3 renderer and editor
 * classes declared inline in cwriter_render.hp, plus the two plain-C entry
 * points main.cp calls across the SDL3 boundary.
 */
#include "cwriter.hp"
#include "cwriter_io.hp"
#include "cwriter_layout.hp"
#include "cwriter_render.hp"
#include "cwriter.h"

int cw_render_png(const void *d, int page, const char *out, float zoom, char *err, int errsz) {
    CwPngExport ex;
    return ex.render((const CwDoc *)d, page, out, zoom, err, errsz);
}

int cw_run_gui(void *d, const char *open_path, const char *shot_path) {
    CwEditor ed = CwEditor();
    return ed.run_gui((CwDoc *)d, open_path, shot_path);
}
