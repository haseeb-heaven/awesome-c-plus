/* cb_font_shape.cp — Wave 1 text layout: UTF-8 decode, cmap lookup per code
 * point, hmtx advances and legacy `kern` pair adjustment. Full GSUB/GPOS
 * shaping arrives with cb_font_shape_complex in Wave 2.
 */
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stddef.h>
#include "cb_font_internal.hp"







/* Decodes one UTF-8 scalar at `s`; invalid sequences yield U+FFFD and
 * consume one byte, so malformed input never loops. */
size_t cb_utf8_next(const char *s, size_t len, uint32_t *out_cp) {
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

/* compatibility wrappers: delegate to the class methods */
int cb_font_shape(CbFontDb *db, CbFontId id, const char *utf8, size_t len, float size_px, CbGlyphRun *run) {
    return db->shape(id, utf8, len, size_px, run);
}

float cb_font_text_width(CbFontDb *db, CbFontId id, const char *utf8, size_t len, float size_px) {
    return db->text_width(id, utf8, len, size_px);
}

void cb_glyph_run_init(CbGlyphRun *run) {
    run->init();
}

void cb_glyph_run_drop(CbGlyphRun *run) {
    run->drop();
}
