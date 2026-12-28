/* fc_font_metrics.cp — horizontal metrics (hmtx) and the legacy `kern` table. */
#include <stdint.h>
#include <stddef.h>
#include "fc_font_internal.hp"

int32_t fc_font_advance_units(const fc_font_face *face, uint32_t gid) {
    uint32_t idx;
    if (!face || !face->data || face->hmtx.length < 4 || face->num_hmetrics == 0) {
        if (face && face->upem) return (int32_t)face->upem;
        return 0;
    }
    idx = gid < face->num_hmetrics ? gid : face->num_hmetrics - 1;
    if ((size_t)idx * 4 + 2 > face->hmtx.length) return 0;
    return (int32_t)fc_font_u16(face->data + face->hmtx.offset + (size_t)idx * 4);
}

int32_t fc_font_lsb_units(const fc_font_face *face, uint32_t gid) {
    size_t at;
    if (!face || !face->data || face->hmtx.length < 4) return 0;
    if (gid < face->num_hmetrics) {
        at = (size_t)gid * 4 + 2;
        if (at + 2 > face->hmtx.length) return 0;
        return (int32_t)fc_font_i16(face->data + face->hmtx.offset + at);
    }
    at = (size_t)face->num_hmetrics * 4 + (size_t)(gid - face->num_hmetrics) * 2;
    if (at + 2 > face->hmtx.length) return 0;
    return (int32_t)fc_font_i16(face->data + face->hmtx.offset + at);
}

static int fc_kern_format0(const uint8_t *d, size_t size, size_t at, size_t avail, uint32_t left,
                           uint32_t right) {
    uint32_t n_pairs, lo, hi;
    size_t pairs_at;
    if (at + 8 > size || avail < 8) return 0;
    n_pairs = fc_font_u16(d + at);
    pairs_at = at + 8;
    if (pairs_at + (size_t)n_pairs * 6 > size || pairs_at + (size_t)n_pairs * 6 > at + avail) return 0;
    {
        uint32_t key = (left << 16) | (right & 0xFFFFu);
        lo = 0;
        hi = n_pairs;
        while (lo < hi) {
            uint32_t mid = (lo + hi) / 2;
            size_t rec = pairs_at + (size_t)mid * 6;
            uint32_t k = ((uint32_t)fc_font_u16(d + rec) << 16) | (uint32_t)fc_font_u16(d + rec + 2);
            if (key == k) return (int)fc_font_i16(d + rec + 4);
            if (key < k) hi = mid;
            else lo = mid + 1;
        }
    }
    return 0;
}

/* Legacy Microsoft/OpenType `kern` table (version 0), horizontal format 0
 * subtables. Apple's version 1.0 layout and format 2 class tables are not
 * read in Wave 1. */
int fc_font_kern_units(const fc_font_face *face, uint32_t left, uint32_t right) {
    const uint8_t *d;
    size_t size;
    size_t base, end;
    uint16_t version, n_tables;
    uint32_t i;
    int total = 0;
    if (!face || !face->data || face->kern.length < 4) return 0;
    d = face->data;
    size = face->data_size;
    base = face->kern.offset;
    end = base + face->kern.length;
    if (end > size) end = size;
    if (base + 4 > end) return 0;
    version = fc_font_u16(d + base);
    if (version != 0) return 0;
    n_tables = fc_font_u16(d + base + 2);
    {
        size_t at = base + 4;
        for (i = 0; i < n_tables && at + 6 <= end; i++) {
            uint16_t length = fc_font_u16(d + at + 2);
            uint16_t coverage = fc_font_u16(d + at + 4);
            size_t sub_end = at + (length > 6 ? length : 6);
            uint16_t format = (uint16_t)(coverage >> 8);
            if (sub_end > end) sub_end = end;
            if ((coverage & 0x0001u) != 0 && format == 0) {
                total += fc_kern_format0(d, size, at + 6, sub_end - (at + 6), left, right);
            }
            at += length > 6 ? length : 6;
        }
    }
    return total;
}
