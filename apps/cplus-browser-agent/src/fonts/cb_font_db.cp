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

static CbFontFace *cb_face_for(const CbFontDb *db, CbFontId id) {
    if (!db || id == 0 || id > db->face_count) return NULL;
    return &db->faces[id - 1];
}

int cb_font_db_init(CbFontDb *db) {
    CbIntern *intern;
    if (!db) return -1;
    memset(db, 0, sizeof(*db));
    intern = &db->intern;
    if (intern->init(4096) != 0) return -1;
    return 0;
}

void cb_font_db_drop(CbFontDb *db) {
    uint32_t i;
    if (!db) return;
    for (i = 0; i < db->face_count; i++) cb_font_face_free(&db->faces[i]);
    if (db->faces) free(db->faces);
    db->faces = NULL;
    db->face_count = 0;
    db->face_capacity = 0;
    {
        CbIntern *intern = &db->intern;
        intern->drop();
    }
    db->scanned = 0;
}

static int cb_db_append(CbFontDb *db, CbFontFace *face) {
    if (db->face_count == db->face_capacity) {
        uint32_t ncap = db->face_capacity ? db->face_capacity * 2 : 32;
        CbFontFace *next = (CbFontFace *)realloc(db->faces, (size_t)ncap * sizeof(CbFontFace));
        if (!next) return -1;
        db->faces = next;
        db->face_capacity = ncap;
    }
    db->faces[db->face_count++] = *face;
    return 0;
}

static int cb_db_has_path(const CbFontDb *db, const char *path) {
    uint32_t i;
    for (i = 0; i < db->face_count; i++) {
        if (db->faces[i].path && strcmp(db->faces[i].path, path) == 0) return 1;
    }
    return 0;
}

int cb_font_db_add_file(CbFontDb *db, const char *path) {
    uint8_t *buf = NULL;
    size_t len = 0;
    uint32_t offsets[256];
    int n, i, added = 0;
    if (!db || !path || path[0] == '\0') return -1;
    if (cb_db_has_path(db, path)) return 0;
    if (cb_font_read_file(path, &buf, &len) != 0 || !buf) return -1;
    n = cb_font_file_offsets(buf, len, offsets, 256);
    if (n <= 0) {
        free(buf);
        return -1;
    }
    for (i = 0; i < n; i++) {
        CbFontFace face;
        memset(&face, 0, sizeof(face));
        face.path = cb_font_strdup(path);
        face.data = buf;
        face.data_size = len;
        face.data_loaded = 1;
        face.base = offsets[i];
        if (cb_font_face_parse(&face) != 0) {
            face.data = NULL;
            cb_font_face_free(&face);
            continue;
        }
        face.data = NULL;
        face.data_size = 0;
        face.data_loaded = 0;
        if (cb_db_append(db, &face) != 0) {
            cb_font_face_free(&face);
            continue;
        }
        added++;
    }
    free(buf);
    if (added == 0) return -1;
    return added;
}

static void cb_font_sys_sink(const char *path, void *user) {
    CbFontDb *db = (CbFontDb *)user;
    if (db && path) cb_font_db_add_file(db, path);
}

int cb_font_db_scan_system(CbFontDb *db) {
    int found;
    if (!db) return -1;
    found = cb_sysfonts_enumerate(cb_font_sys_sink, db);
    if (found < 0) return -1;
    db->scanned = 1;
    return (int)db->face_count;
}

const char *cb_font_family(const CbFontDb *db, CbFontId id) {
    CbFontFace *f = cb_face_for(db, id);
    if (!f || !f->family) return "";
    return f->family;
}

/* ------------------------------------------------------------------ */
/* Family matching                                                     */
/* ------------------------------------------------------------------ */

#ifdef __APPLE__
static const char *const CB_CHAIN_SANS[] = {
    "helvetica", "helvetica neue", "arial", "avenir next", "geneva", "sf pro",
    "san francisco", ".apple system ui", ".sf ns", "dejavu sans", "liberation sans",
    "noto sans", NULL
};
static const char *const CB_CHAIN_SERIF[] = {
    "times new roman", "times", "georgia", "palatino", "charter", "dejavu serif",
    "liberation serif", "noto serif", NULL
};
static const char *const CB_CHAIN_MONO[] = {
    "menlo", "courier new", "courier", "monaco", "sf mono", ".sf ns mono",
    "dejavu sans mono", "liberation mono", "noto sans mono", NULL
};
static const char *const CB_CHAIN_SYSTEM[] = {
    ".apple system ui", ".sf ns", "sf pro", "sf pro text", "system font", "helvetica neue",
    "helvetica", "arial", "dejavu sans", NULL
};
static const char *const CB_CHAIN_EMOJI[] = {
    "apple color emoji", "noto color emoji", "segoe ui emoji", NULL
};
#else
static const char *const CB_CHAIN_SANS[] = {
    "dejavu sans", "liberation sans", "noto sans", "arial", "helvetica", "ubuntu", "cantarell", NULL
};
static const char *const CB_CHAIN_SERIF[] = {
    "dejavu serif", "liberation serif", "noto serif", "times new roman", "times", NULL
};
static const char *const CB_CHAIN_MONO[] = {
    "dejavu sans mono", "liberation mono", "noto sans mono", "courier new", "courier", NULL
};
static const char *const CB_CHAIN_SYSTEM[] = {
    "noto sans", "dejavu sans", "liberation sans", "arial", NULL
};
static const char *const CB_CHAIN_EMOJI[] = {
    "noto color emoji", "apple color emoji", "segoe ui emoji", NULL
};
#endif

static int cb_match_score(const CbFontFace *f, const char *key, const CbFontDesc *desc,
                          int check_family) {
    int score = 0;
    int want_italic;
    int want_weight;
    if (check_family) {
        char folded[256];
        int matched = 0;
        cb_font_fold_key(f->family, folded, sizeof(folded));
        if (strcmp(folded, key) == 0) matched = 1;
        if (!matched && f->full_name) {
            cb_font_fold_key(f->full_name, folded, sizeof(folded));
            if (strcmp(folded, key) == 0) {
                matched = 1;
                score += 60;
            }
        }
        if (!matched && f->postscript) {
            cb_font_fold_key(f->postscript, folded, sizeof(folded));
            if (strcmp(folded, key) == 0) {
                matched = 1;
                score += 80;
            }
        }
        if (!matched) return -1;
    }
    want_weight = desc && desc->weight ? desc->weight : 400;
    if (want_weight < 100) want_weight = 100;
    if (want_weight > 900) want_weight = 900;
    {
        int w = (int)f->weight;
        int diff = w > want_weight ? w - want_weight : want_weight - w;
        score += diff;
        if (want_weight >= 600 && w < 600) score += 200;
        if (want_weight < 600 && w >= 600) score += 150;
    }
    want_italic = desc && desc->style != CB_FONT_STYLE_NORMAL;
    if (want_italic != (f->italic != 0)) score += 120;
    if (desc && desc->monospace && !f->monospace) score += 40;
    if (f->symbol) score += 30;
    return score;
}

static CbFontId cb_match_family(CbFontDb *db, const char *name, const CbFontDesc *desc) {
    char key[256];
    uint32_t i;
    int best = -1;
    CbFontId best_id = 0;
    cb_font_fold_key(name, key, sizeof(key));
    if (key[0] == '\0') return 0;
    for (i = 0; i < db->face_count; i++) {
        int score = cb_match_score(&db->faces[i], key, desc, 1);
        if (score < 0) continue;
        if (best < 0 || score < best) {
            best = score;
            best_id = i + 1;
        }
    }
    return best_id;
}

static CbFontId cb_match_chain(CbFontDb *db, const char *const *chain, const CbFontDesc *desc) {
    int i;
    for (i = 0; chain[i] != NULL; i++) {
        CbFontId id = cb_match_family(db, chain[i], desc);
        if (id != 0) return id;
    }
    return 0;
}

static CbFontId cb_match_any(CbFontDb *db, const CbFontDesc *desc) {
    uint32_t i;
    int best = -1;
    CbFontId best_id = 0;
    for (i = 0; i < db->face_count; i++) {
        int score = cb_match_score(&db->faces[i], "", desc, 0);
        if (score < 0) continue;
        if (best < 0 || score < best) {
            best = score;
            best_id = i + 1;
        }
    }
    return best_id;
}

CbFontId cb_font_match(CbFontDb *db, const CbFontDesc *desc, const char **out_family) {
    static const CbFontDesc default_desc = {NULL, 16.0f, 400, CB_FONT_STYLE_NORMAL, 0};
    const CbFontDesc *d = desc ? desc : &default_desc;
    char key[256];
    CbFontId id = 0;
    CbFontFace *face;
    if (!db || db->face_count == 0) {
        if (out_family) *out_family = NULL;
        return 0;
    }
    key[0] = '\0';
    if (d->family) cb_font_fold_key(d->family, key, sizeof(key));
    if (key[0] != '\0' && strcmp(key, "serif") != 0 && strcmp(key, "sans-serif") != 0 &&
        strcmp(key, "sans") != 0 && strcmp(key, "monospace") != 0 &&
        strcmp(key, "system-ui") != 0 && strcmp(key, "-apple-system") != 0 &&
        strcmp(key, "blinkmacsystemfont") != 0 && strcmp(key, "ui-sans-serif") != 0 &&
        strcmp(key, "ui-monospace") != 0 && strcmp(key, "emoji") != 0 &&
        strcmp(key, "cursive") != 0 && strcmp(key, "fantasy") != 0) {
        id = cb_match_family(db, d->family, d);
    }
    if (id == 0) {
        if (strcmp(key, "serif") == 0) id = cb_match_chain(db, CB_CHAIN_SERIF, d);
        else if (strcmp(key, "sans-serif") == 0 || strcmp(key, "sans") == 0)
            id = cb_match_chain(db, CB_CHAIN_SANS, d);
        else if (strcmp(key, "monospace") == 0) id = cb_match_chain(db, CB_CHAIN_MONO, d);
        else if (strcmp(key, "system-ui") == 0 || strcmp(key, "-apple-system") == 0 ||
                 strcmp(key, "blinkmacsystemfont") == 0 || strcmp(key, "ui-sans-serif") == 0)
            id = cb_match_chain(db, CB_CHAIN_SYSTEM, d);
        else if (strcmp(key, "ui-monospace") == 0) id = cb_match_chain(db, CB_CHAIN_MONO, d);
        else if (strcmp(key, "emoji") == 0) id = cb_match_chain(db, CB_CHAIN_EMOJI, d);
        else if (strcmp(key, "cursive") == 0 || strcmp(key, "fantasy") == 0)
            id = cb_match_chain(db, CB_CHAIN_SANS, d);
    }
    if (id == 0 && d->monospace) id = cb_match_chain(db, CB_CHAIN_MONO, d);
    if (id == 0) id = cb_match_chain(db, CB_CHAIN_SANS, d);
    if (id == 0) id = cb_match_chain(db, CB_CHAIN_SERIF, d);
    if (id == 0) id = cb_match_chain(db, CB_CHAIN_MONO, d);
    if (id == 0) id = cb_match_any(db, d);
    if (id == 0) {
        if (out_family) *out_family = NULL;
        return 0;
    }
    face = cb_face_for(db, id);
    if (out_family) *out_family = face && face->family ? face->family : NULL;
    return id;
}

/* ------------------------------------------------------------------ */
/* Metrics and glyphs                                                  */
/* ------------------------------------------------------------------ */

static float cb_face_scale(const CbFontFace *f, float size_px) {
    float upem = (float)(f->upem ? f->upem : 1000);
    if (size_px < 0.0f) size_px = 0.0f;
    return size_px / upem;
}

int cb_font_metrics(const CbFontDb *db, CbFontId id, float size_px, CbFontMetrics *out) {
    CbFontFace *f = cb_face_for(db, id);
    float k;
    if (!f || !out) return -1;
    k = cb_face_scale(f, size_px);
    out->ascent = (float)f->ascent_units * k;
    out->descent = (float)f->descent_units * k;
    out->line_gap = (float)f->line_gap_units * k;
    out->x_height = (float)f->x_height_units * k;
    out->cap_height = (float)f->cap_height_units * k;
    out->underline_position = -(float)f->underline_pos_units * k;
    out->underline_thickness = (float)f->underline_size_units * k;
    out->strikeout_position = -(float)f->strike_pos_units * k;
    out->strikeout_thickness = (float)f->strike_size_units * k;
    return 0;
}

uint32_t cb_font_glyph_for(const CbFontDb *db, CbFontId id, uint32_t codepoint) {
    CbFontFace *f = cb_face_for(db, id);
    if (!f) return 0;
    if (cb_font_face_ensure(f) != 0) return 0;
    return cb_font_face_glyph(f, codepoint);
}

int cb_font_glyph_path(const CbFontDb *db, CbFontId id, uint32_t glyph_id, float size_px, CbPath *out) {
    CbFontFace *f = cb_face_for(db, id);
    if (!f || !out) return -1;
    if (f->num_glyphs > 0 && glyph_id >= f->num_glyphs) return -1;
    if (cb_font_face_ensure(f) != 0) return -1;
    return cb_font_glyf_path(f, glyph_id, cb_face_scale(f, size_px), out);
}

int cb_font_glyph_metrics(const CbFontDb *db, CbFontId id, uint32_t glyph_id, float size_px,
                          CbGlyphMetrics *out) {
    CbFontFace *f = cb_face_for(db, id);
    float k;
    int32_t box[4];
    if (!f || !out) return -1;
    if (cb_font_face_ensure(f) != 0) return -1;
    k = cb_face_scale(f, size_px);
    out->glyph_id = glyph_id;
    out->advance = (float)cb_font_advance_units(f, glyph_id) * k;
    out->lsb = (float)cb_font_lsb_units(f, glyph_id) * k;
    if (cb_font_glyf_bbox(f, glyph_id, box)) {
        out->x0 = (float)box[0] * k;
        out->y0 = -(float)box[3] * k;
        out->x1 = (float)box[2] * k;
        out->y1 = -(float)box[1] * k;
    } else {
        out->x0 = 0.0f;
        out->y0 = 0.0f;
        out->x1 = 0.0f;
        out->y1 = 0.0f;
    }
    return 0;
}

float cb_font_glyph_advance(const CbFontDb *db, CbFontId id, uint32_t glyph_id, float size_px) {
    CbFontFace *f = cb_face_for(db, id);
    if (!f) return 0.0f;
    if (cb_font_face_ensure(f) != 0) return 0.0f;
    return (float)cb_font_advance_units(f, glyph_id) * cb_face_scale(f, size_px);
}
