/* cb_font_db.cp — the font database: file registration, system scan,
 * family matching, and the public cb_font_* metric/glyph entry points.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdint.h>
#include <stddef.h>
#include "cb_font_internal.hp"
#include "../include/cb_raster.hp"

/* Implemented in shims/cb_sysfonts_shim.c. */
extern int cb_sysfonts_enumerate(void (*sink)(const char *path, void *user), void *user);













void cb_font_sys_sink(const char *path, void *user) {
    CbFontDb *db = (CbFontDb *)user;
    if (db && path) cb_font_db_add_file(db, path);
}





/* ------------------------------------------------------------------ */
/* Family matching                                                     */
/* ------------------------------------------------------------------ */













/* ------------------------------------------------------------------ */
/* Metrics and glyphs                                                  */
/* ------------------------------------------------------------------ */

/* compatibility wrappers: delegate to the class methods */
int cb_font_db_init(CbFontDb *db) {
    return db->init();
}

void cb_font_db_drop(CbFontDb *db) {
    db->drop();
}

int cb_font_db_add_file(CbFontDb *db, const char *path) {
    return db->add_file(path);
}

int cb_font_db_scan_system(CbFontDb *db) {
    return db->scan_system();
}

const char * cb_font_family(const CbFontDb *db, CbFontId id) {
    CbFontDb *m = (CbFontDb *)db;
    return m->family(id);
}


CbFontId cb_font_match(CbFontDb *db, const CbFontDesc *desc, const char **out_family) {
    return db->match(desc, out_family);
}

int cb_font_metrics(const CbFontDb *db, CbFontId id, float size_px, CbFontMetrics *out) {
    CbFontDb *m = (CbFontDb *)db;
    return m->metrics(id, size_px, out);
}


uint32_t cb_font_glyph_for(const CbFontDb *db, CbFontId id, uint32_t codepoint) {
    CbFontDb *m = (CbFontDb *)db;
    return m->glyph_for(id, codepoint);
}


int cb_font_glyph_path(const CbFontDb *db, CbFontId id, uint32_t glyph_id, float size_px, CbPath *out) {
    CbFontDb *m = (CbFontDb *)db;
    return m->glyph_path(id, glyph_id, size_px, out);
}


int cb_font_glyph_metrics(const CbFontDb *db, CbFontId id, uint32_t glyph_id, float size_px, CbGlyphMetrics *out) {
    CbFontDb *m = (CbFontDb *)db;
    return m->glyph_metrics(id, glyph_id, size_px, out);
}


float cb_font_glyph_advance(const CbFontDb *db, CbFontId id, uint32_t glyph_id, float size_px) {
    CbFontDb *m = (CbFontDb *)db;
    return m->glyph_advance(id, glyph_id, size_px);
}

