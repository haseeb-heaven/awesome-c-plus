/* cb_html_entity.cp — named and numeric HTML character reference decoding.
 * Named data lives in cb_html_entity_table.hp (WHATWG html5, 2231 entries). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stddef.h>
#include "../include/cb_base.hp"
#include "../include/cb_html.hp"
#include "cb_html_internal.hp"
#include "cb_html_entity_table.hp"

static int ent_ieq_lower(int c) {
    if (c >= 'A' && c <= 'Z') return c + 32;
    return c;
}

static int ent_is_alnum(int c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

/* Exact lookup of a name of length `len` in the sorted table. */
static CPLUS_NULLABLE const char *ent_lookup(const char *name, size_t len) {
    int lo = 0;
    int hi = CB_ENTITY_COUNT - 1;
    while (lo <= hi) {
        int mid = lo + (hi - lo) / 2;
        const char *k = CB_ENTITY_TABLE[mid].name;
        size_t klen = strlen(k);
        size_t common = klen < len ? klen : len;
        int cmp = memcmp(k, name, common);
        if (cmp == 0) {
            if (klen == len) return CB_ENTITY_TABLE[mid].utf8;
            cmp = klen < len ? -1 : 1;
        }
        if (cmp < 0) {
            lo = mid + 1;
        } else {
            hi = mid - 1;
        }
    }
    return NULL;
}

size_t cb_html_entity_decode_ex(const char *s, size_t len, CbBuf *out, int in_attr) {
    size_t i;
    if (!s || len < 2 || !out) return 0;
    if (s[0] != '&') return 0;
    if (s[1] == '#') {
        uint32_t cp = 0;
        size_t digits = 0;
        int overflow = 0;
        i = 2;
        if (i < len && (s[i] == 'x' || s[i] == 'X')) {
            i++;
            while (i < len && digits < 16) {
                int c = (unsigned char)s[i];
                uint32_t d;
                if (c >= '0' && c <= '9') d = (uint32_t)(c - '0');
                else if (c >= 'a' && c <= 'f') d = (uint32_t)(c - 'a' + 10);
                else if (c >= 'A' && c <= 'F') d = (uint32_t)(c - 'A' + 10);
                else break;
                if (cp > 0x10FFFFu / 16u) overflow = 1;
                cp = cp * 16u + d;
                if (cp > 0x10FFFFu) overflow = 1;
                digits++;
                i++;
            }
        } else {
            while (i < len && digits < 16) {
                int c = (unsigned char)s[i];
                if (c < '0' || c > '9') break;
                if (cp > 0x10FFFFu / 10u) overflow = 1;
                cp = cp * 10u + (uint32_t)(c - '0');
                if (cp > 0x10FFFFu) overflow = 1;
                digits++;
                i++;
            }
        }
        if (digits == 0) return 0;
        if (i < len && s[i] == ';') i++;
        if (overflow || cp > 0x10FFFFu || cp == 0 || (cp >= 0xD800u && cp <= 0xDFFFu)) {
            cp = 0xFFFDu;
        } else if (cp >= 0x80u && cp <= 0x9Fu) {
            cp = cb_html_cp1252_codepoint((unsigned char)cp);
        }
        cb_html_append_utf8(out, cp);
        return i;
    }
    /* Named reference: longest matching name wins. */
    {
        size_t max_try = len - 1;
        size_t try_len;
        if (max_try > CB_ENTITY_MAX_NAME) max_try = CB_ENTITY_MAX_NAME;
        for (try_len = max_try; try_len >= 1; try_len--) {
            CPLUS_NULLABLE const char *val = ent_lookup(s + 1, try_len);
            if (!val) continue;
            if (in_attr && s[1 + try_len - 1] != ';') {
                int next = (1 + try_len < len) ? (unsigned char)s[1 + try_len] : 0;
                if (next == '=' || ent_is_alnum(next)) continue;
            }
            cb_buf_puts(out, val);
            return 1 + try_len;
        }
    }
    return 0;
}

size_t cb_html_decode_entity(const char *s, size_t len, CbBuf *out) {
    return cb_html_entity_decode_ex(s, len, out, 0);
}
