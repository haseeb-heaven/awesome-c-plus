/*
 * cwriter.h — thin plain-C module boundary: the SDL3-backed render/GUI entry
 * points exported by cwriter_render.cp. All document, layout and IO state lives
 * in the Modern C+ classes in cwriter.hp, cwriter_io.hp and cwriter_layout.hp.
 */
#ifndef CWRITER_H
#define CWRITER_H

int cw_render_png(const void *d, int page, const char *out, float zoom, char *err, int errsz);
int cw_run_gui(void *d, const char *open_path, const char *shot_path);

#endif
