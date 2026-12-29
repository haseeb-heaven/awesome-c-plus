/* fc_font_shape.cp — Wave 1 text layout: UTF-8 decode, cmap lookup per
 * code point, hmtx advances and legacy `kern` pair adjustment.
 *
 * Full GSUB/GPOS shaping and bidi/line breaking arrive in Wave 2; this unit
 * implements the frozen fc_fonts_shape()/fc_fonts_measure() contract with
 * one glyph per Unicode scalar.
 */
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stddef.h>
#include "fc_font_internal.hp"
#include "fc_fonts_fallback.hp"

/* Decodes one UTF-8 scalar at `s`; invalid sequences yield U+FFFD and
 * consume one byte, so malformed input never loops. */
static uint32_t fc_utf8_next(const char *s, uint32_t len, uint32_t at, uint32_t *out_cp) {
    const unsigned char *p = (const unsigned char *)s + at;
    unsigned char c;
    if (at >= len) {
        *out_cp = 0;
        return 0;
    }
    c = p[0];
    if (c < 0x80u) {
        *out_cp = c;
        return 1;
    }
    if ((c & 0xE0u) == 0xC0u && at + 2 <= len && (p[1] & 0xC0u) == 0x80u) {
        uint32_t cp = ((uint32_t)(c & 0x1Fu) << 6) | (uint32_t)(p[1] & 0x3Fu);
        if (cp >= 0x80u) {
            *out_cp = cp;
            return 2;
        }
    } else if ((c & 0xF0u) == 0xE0u && at + 3 <= len && (p[1] & 0xC0u) == 0x80u &&
               (p[2] & 0xC0u) == 0x80u) {
        uint32_t cp = ((uint32_t)(c & 0x0Fu) << 12) | ((uint32_t)(p[1] & 0x3Fu) << 6) |
                      (uint32_t)(p[2] & 0x3Fu);
        if (cp >= 0x800u && !(cp >= 0xD800u && cp <= 0xDFFFu)) {
            *out_cp = cp;
            return 3;
        }
    } else if ((c & 0xF8u) == 0xF0u && at + 4 <= len && (p[1] & 0xC0u) == 0x80u &&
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

int fc_fonts_shape(fc_font_db *db, fc_font_id font, float font_size,
                   const char *text, uint32_t len,
                   fc_glyph_id *out_glyphs, float *out_advances, uint32_t cap,
                   uint32_t *out_count) {
    fc_font_face *f;
    float k;
    uint32_t at = 0;
    uint32_t count = 0;
    fc_glyph_id prev_gid = 0;
    int have_prev = 0;
    if (!db || font == 0 || font == FC_NONE_ID || font > db->face_count) return -1;
    if (out_count) *out_count = 0;
    if (!out_glyphs || !out_advances) return -1;
    f = ((fc_font_face *)db->faces) + (font - 1);
    if (fc_font_face_ensure(f) != 0) return -1;
    k = (font_size < 0.0f ? 0.0f : font_size) / (float)(f->upem ? f->upem : 1000);
    if (!text) len = 0;
    while (at < len) {
        uint32_t cp = 0;
        uint32_t step = fc_utf8_next(text, len, at, &cp);
        uint32_t gid = fc_font_face_glyph(f, cp);
        float adv = (float)fc_font_advance_units(f, gid) * k;
        if (count >= cap) break;
        if (have_prev && f->kern.length >= 6) {
            int kern = fc_font_kern_units(f, prev_gid, gid);
            if (kern != 0) out_advances[count - 1] += (float)kern * k;
        }
        out_glyphs[count] = (fc_glyph_id)(gid > 0xFFFFu ? 0u : gid);
        out_advances[count] = adv;
        prev_gid = (fc_glyph_id)(gid > 0xFFFFu ? 0u : gid);
        have_prev = 1;
        count++;
        at += step;
    }
    if (out_count) *out_count = count;
    return 0;
}

float fc_fonts_measure(const fc_font_db *db, fc_font_id font, float font_size,
                       const char *text, uint32_t len) {
    fc_font_face *f;
    fc_font_face *prev_face;
    float width = 0.0f;
    uint32_t at = 0;
    uint32_t prev_gid = 0;
    int have_prev = 0;
    if (!db || font == 0 || font == FC_NONE_ID || font > db->face_count) return 0.0f;
    f = ((fc_font_face *)db->faces) + (font - 1);
    if (fc_font_face_ensure(f) != 0) return 0.0f;
    prev_face = f;
    if (!text) len = 0;
    while (at < len) {
        uint32_t cp = 0;
        uint32_t step = fc_utf8_next(text, len, at, &cp);
        fc_font_face *use_face = f;
        uint32_t gid = fc_font_face_glyph(f, cp);
        float k;
        if (gid == 0u) {
            fc_font_id fb_font = FC_NONE_ID;
            uint32_t fb_gid = 0u;
            if (fc_fonts_fallback_resolve((fc_font_db *)db, font, cp, &fb_font, &fb_gid) &&
                fb_font != FC_NONE_ID && fb_font <= db->face_count) {
                use_face = ((fc_font_face *)db->faces) + (fb_font - 1);
                gid = fb_gid;
            }
        }
        k = (font_size < 0.0f ? 0.0f : font_size) / (float)(use_face->upem ? use_face->upem : 1000);
        if (have_prev && prev_face == use_face && use_face->kern.length >= 6) {
            int kern = fc_font_kern_units(use_face, prev_gid, gid);
            if (kern != 0) width += (float)kern * k;
        }
        width += (float)fc_font_advance_units(use_face, gid) * k;
        prev_face = use_face;
        prev_gid = gid;
        have_prev = 1;
        at += step;
    }
    return width;
}
