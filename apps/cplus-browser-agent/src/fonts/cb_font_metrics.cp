/* cb_font_metrics.cp — horizontal metrics (hmtx) and the legacy `kern` table. */
#include <stdint.h>
#include <stddef.h>
#include "cb_font_internal.hp"





int cb_kern_format0(const uint8_t *d, size_t size, size_t at, size_t avail, uint32_t left, uint32_t right) {
    uint32_t n_pairs, lo, hi;
    size_t pairs_at;
    if (at + 8 > size || avail < 8) return 0;
    n_pairs = cb_font_u16(d + at);
    pairs_at = at + 8;
    if (pairs_at + (size_t)n_pairs * 6 > size || pairs_at + (size_t)n_pairs * 6 > at + avail) return 0;
    {
        uint32_t key = (left << 16) | (right & 0xFFFFu);
        lo = 0;
        hi = n_pairs;
        while (lo < hi) {
            uint32_t mid = (lo + hi) / 2;
            size_t rec = pairs_at + (size_t)mid * 6;
            uint32_t k = ((uint32_t)cb_font_u16(d + rec) << 16) | (uint32_t)cb_font_u16(d + rec + 2);
            if (key == k) return (int)cb_font_i16(d + rec + 4);
            if (key < k) hi = mid;
            else lo = mid + 1;
        }
    }
    return 0;
}

/* Legacy Microsoft/OpenType `kern` table (version 0), horizontal format 0
 * subtables. Apple's version 1.0 layout and format 2 class tables are not
 * read in Wave 1. */

