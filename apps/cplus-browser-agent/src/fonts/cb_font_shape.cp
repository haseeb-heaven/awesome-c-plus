/* cb_font_shape.cp — Wave 1 text layout: UTF-8 decode, cmap lookup per code
 * point, hmtx advances and legacy `kern` pair adjustment. Full GSUB/GPOS
 * shaping arrives with cb_font_shape_complex in Wave 2.
 */
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stddef.h>
#include "cb_font_internal.hp"

void cb_glyph_run_init(CbGlyphRun *run) {
    if (!run) return;
    memset(run, 0, sizeof(*run));
}

void cb_glyph_run_drop(CbGlyphRun *run) {
    if (!run) return;
    if (run->glyphs) free(run->glyphs);
    memset(run, 0, sizeof(*run));
}

static int cb_run_push(CbGlyphRun *run, const CbGlyph *g) {
    if (run->count == run->capacity) {
        uint32_t ncap = run->capacity ? run->capacity * 2 : 32;
        CbGlyph *next = (CbGlyph *)realloc(run->glyphs, (size_t)ncap * sizeof(CbGlyph));
        if (!next) return -1;
        run->glyphs = next;
        run->capacity = ncap;
    }
    run->glyphs[run->count++] = *g;
    return 0;
}

/* Decodes one UTF-8 scalar at `s`; invalid sequences yield U+FFFD and
 * consume one byte, so malformed input never loops. */
static size_t cb_utf8_next(const char *s, size_t len, uint32_t *out_cp) {
    const unsigned char *p = (const unsigned char *)s;
    unsigned char c;
    if (len == 0) {
        *out_cp = 0;
        return 0;
    }
    c = p[0];
    if (c < 0x80u) {
        *out_cp = c;
        return 1;
    }
    if ((c & 0xE0u) == 0xC0u && len >= 2 && (p[1] & 0xC0u) == 0x80u) {
        uint32_t cp = ((uint32_t)(c & 0x1Fu) << 6) | (uint32_t)(p[1] & 0x3Fu);
        if (cp >= 0x80u) {
            *out_cp = cp;
            return 2;
        }
    } else if ((c & 0xF0u) == 0xE0u && len >= 3 && (p[1] & 0xC0u) == 0x80u &&
               (p[2] & 0xC0u) == 0x80u) {
        uint32_t cp = ((uint32_t)(c & 0x0Fu) << 12) | ((uint32_t)(p[1] & 0x3Fu) << 6) |
                      (uint32_t)(p[2] & 0x3Fu);
        if (cp >= 0x800u && !(cp >= 0xD800u && cp <= 0xDFFFu)) {
            *out_cp = cp;
            return 3;
        }
    } else if ((c & 0xF8u) == 0xF0u && len >= 4 && (p[1] & 0xC0u) == 0x80u &&
               (p[2] & 0xC0u) == 0x80u && (p[3] & 0xC0u) == 0x80u) {
        uint32_t cp = ((uint32_t)(c & 0x07u) << 18) | ((uint32_t)(p[1] & 0x3Fu) << 12) |
                      ((uint32_t)(p[2] & 0x3Fu) << 6) | (uint32_t)(p[3] & 0x3Fu);
        if (cp >= 0x10000u && cp <= 0x10FFFFu) {
            *out_cp = cp;
            return 4;
        }
    }
    *out_cp = 0xFFFDu;
    return 1;
}

static int cb_face_has_kern(const CbFontFace *f) {
    return f && f->kern.length >= 6;
}

int cb_font_shape(CbFontDb *db, CbFontId id, const char *utf8, size_t len, float size_px,
                  CbGlyphRun *run) {
    CbFontFace *f;
    float k;
    size_t at = 0;
    uint32_t i;
    float x = 0.0f;
    if (!run) return -1;
    cb_glyph_run_init(run);
    if (!db || id == 0 || id > db->face_count) return -1;
    f = &db->faces[id - 1];
    if (cb_font_face_ensure(f) != 0) return -1;
    run->font = id;
    run->size_px = size_px < 0.0f ? 0.0f : size_px;
    k = run->size_px / (float)(f->upem ? f->upem : 1000);
    if (!utf8) len = 0;
    while (at < len) {
        uint32_t cp = 0;
        size_t step = cb_utf8_next(utf8 + at, len - at, &cp);
        uint32_t gid = cb_font_face_glyph(f, cp);
        CbGlyph g;
        g.glyph_id = gid;
        g.x = 0.0f;
        g.y = 0.0f;
        g.advance = (float)cb_font_advance_units(f, gid) * k;
        g.cluster = (uint32_t)at;
        if (cb_run_push(run, &g) != 0) {
            cb_glyph_run_drop(run);
            return -1;
        }
        at += step;
    }
    if (cb_face_has_kern(f)) {
        for (i = 1; i < run->count; i++) {
            int kern = cb_font_kern_units(f, run->glyphs[i - 1].glyph_id, run->glyphs[i].glyph_id);
            if (kern != 0) run->glyphs[i - 1].advance += (float)kern * k;
        }
    }
    for (i = 0; i < run->count; i++) {
        run->glyphs[i].x = x;
        x += run->glyphs[i].advance;
    }
    run->width = x;
    return 0;
}

float cb_font_text_width(CbFontDb *db, CbFontId id, const char *utf8, size_t len, float size_px) {
    CbGlyphRun run;
    float width;
    if (cb_font_shape(db, id, utf8, len, size_px, &run) != 0) return 0.0f;
    width = run.width;
    cb_glyph_run_drop(&run);
    return width;
}
