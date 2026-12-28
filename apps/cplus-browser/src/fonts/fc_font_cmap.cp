/* fc_font_cmap.cp — `cmap` lookup for Unicode code points.
 *
 * Wave 1 supports formats 0, 4, 6, 12 and 13 (the formats a Unicode cmap
 * uses in practice); 4 and 12 are the ones chosen by fc_font_pick_cmap.
 */
#include <stdint.h>
#include <stddef.h>
#include "fc_font_internal.hp"

static uint32_t fc_cmap_format0(const uint8_t *d, size_t size, size_t at, uint32_t cp) {
    if (cp >= 256) return 0;
    return (uint32_t)fc_font_u8_at(d, size, at + 6 + cp);
}

static uint32_t fc_cmap_format4(const uint8_t *d, size_t size, size_t at, uint32_t cp) {
    uint32_t seg_x2, seg_count, lo, hi;
    size_t ends, start_codes, deltas, range_offsets;
    size_t sub_len;
    if (cp > 0xFFFFu) return 0;
    sub_len = fc_font_u16_at(d, size, at + 2);
    if (sub_len == 0 || at + sub_len > size) sub_len = size - at;
    if (sub_len < 14) return 0;
    seg_x2 = (uint32_t)fc_font_u16_at(d, size, at + 6) & 0xFFFEu;
    if (seg_x2 == 0) return 0;
    seg_count = seg_x2 / 2;
    ends = at + 14;
    start_codes = ends + 2 + seg_x2;
    deltas = start_codes + seg_x2;
    range_offsets = deltas + seg_x2;
    if (range_offsets + seg_x2 > at + sub_len) return 0;
    lo = 0;
    hi = seg_count;
    while (lo < hi) {
        uint32_t mid = (lo + hi) / 2;
        uint16_t end = fc_font_u16(d + ends + (size_t)mid * 2);
        if ((uint32_t)end < cp) lo = mid + 1;
        else hi = mid;
    }
    if (lo >= seg_count) return 0;
    {
        uint32_t start = fc_font_u16(d + start_codes + (size_t)lo * 2);
        uint16_t delta = fc_font_u16(d + deltas + (size_t)lo * 2);
        uint16_t range = fc_font_u16(d + range_offsets + (size_t)lo * 2);
        size_t ro_at = range_offsets + (size_t)lo * 2;
        if (cp < start) return 0;
        if (range == 0 || range == 0xFFFFu) return (cp + (uint32_t)delta) & 0xFFFFu;
        {
            size_t glyph_at = ro_at + (size_t)range + (size_t)(cp - start) * 2;
            uint16_t g;
            if (glyph_at + 2 > at + sub_len || glyph_at + 2 > size) return 0;
            g = fc_font_u16(d + glyph_at);
            if (g == 0) return 0;
            return ((uint32_t)g + (uint32_t)delta) & 0xFFFFu;
        }
    }
}

static uint32_t fc_cmap_format6(const uint8_t *d, size_t size, size_t at, uint32_t cp) {
    uint32_t first, count;
    if (at + 10 > size) return 0;
    first = fc_font_u16(d + at + 6);
    count = fc_font_u16(d + at + 8);
    if (cp < first || cp - first >= count) return 0;
    return fc_font_u16_at(d, size, at + 10 + (size_t)(cp - first) * 2);
}

static uint32_t fc_cmap_format12(const uint8_t *d, size_t size, size_t at, uint32_t cp,
                                 int constant) {
    uint32_t groups, lo, hi;
    if (at + 16 > size) return 0;
    groups = fc_font_u32(d + at + 12);
    if (groups > 0x100000u) return 0;
    lo = 0;
    hi = groups;
    while (lo < hi) {
        uint32_t mid = (lo + hi) / 2;
        size_t rec = at + 16 + (size_t)mid * 12;
        uint32_t start, end;
        if (rec + 12 > size) return 0;
        start = fc_font_u32(d + rec);
        end = fc_font_u32(d + rec + 4);
        if (cp < start) {
            hi = mid;
        } else if (cp > end) {
            lo = mid + 1;
        } else {
            uint32_t g = fc_font_u32(d + rec + 8);
            return constant ? g : (g + (cp - start));
        }
    }
    return 0;
}

uint32_t fc_font_cmap_raw(const fc_font_face *face, uint32_t at, uint32_t fmt, uint32_t cp) {
    const uint8_t *d;
    size_t size;
    if (!face || !face->data) return 0;
    d = face->data;
    size = face->data_size;
    if ((size_t)at + 4 > size) return 0;
    if (fmt == 4) return fc_cmap_format4(d, size, (size_t)at, cp);
    if (fmt == 12) return fc_cmap_format12(d, size, (size_t)at, cp, 0);
    if (fmt == 13) return fc_cmap_format12(d, size, (size_t)at, cp, 1);
    if (fmt == 0) return fc_cmap_format0(d, size, (size_t)at, cp);
    if (fmt == 6) return fc_cmap_format6(d, size, (size_t)at, cp);
    return 0;
}

uint32_t fc_font_face_glyph(const fc_font_face *face, uint32_t cp) {
    uint32_t g;
    if (!face || !face->data || face->cmap_at == 0) return 0;
    g = fc_font_cmap_raw(face, face->cmap_at, face->cmap_fmt, cp);
    if (g == 0 && face->symbol && cp < 0x100u) {
        g = fc_font_cmap_raw(face, face->cmap_at, face->cmap_fmt, cp + 0xF000u);
    }
    if (face->num_glyphs > 0 && g >= face->num_glyphs) return 0;
    return g;
}
