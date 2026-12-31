/* fc_html_util.cp — growable buffers and UTF-8 helpers for fc_html. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "fc_html_internal.hp"

void *fc_html_buf_realloc(void *p, size_t n) { return realloc(p, n); }
void fc_html_buf_free(void *p) { free(p); }

void fc_utf8_encode(uint32_t cp, char out[8], uint32_t *out_len) {
    unsigned char tmp[4];
    uint32_t n = 0u;
    if (cp <= 0x7Fu) {
        tmp[0] = (unsigned char)cp;
        n = 1u;
    } else if (cp <= 0x7FFu) {
        tmp[0] = (unsigned char)(0xC0u | (cp >> 6));
        tmp[1] = (unsigned char)(0x80u | (cp & 0x3Fu));
        n = 2u;
    } else if (cp <= 0xFFFFu) {
        tmp[0] = (unsigned char)(0xE0u | (cp >> 12));
        tmp[1] = (unsigned char)(0x80u | ((cp >> 6) & 0x3Fu));
        tmp[2] = (unsigned char)(0x80u | (cp & 0x3Fu));
        n = 3u;
    } else if (cp <= 0x10FFFFu) {
        tmp[0] = (unsigned char)(0xF0u | (cp >> 18));
        tmp[1] = (unsigned char)(0x80u | ((cp >> 12) & 0x3Fu));
        tmp[2] = (unsigned char)(0x80u | ((cp >> 6) & 0x3Fu));
        tmp[3] = (unsigned char)(0x80u | (cp & 0x3Fu));
        n = 4u;
    } else {
        tmp[0] = 0xEFu;
        tmp[1] = 0xBFu;
        tmp[2] = 0xBDu;
        n = 3u;
    }
    memcpy(out, tmp, n);
    *out_len = n;
}

/* Decode arbitrary bytes as UTF-8 with U+FFFD replacement for invalid
 * sequences.  Returns malloc'd NUL-terminated output. */
uint32_t fc_utf8_decode_lossy(const unsigned char *src, uint32_t len, char **out, uint32_t *out_len) {
    FCSBuf b;
    uint32_t i = 0u;
    b.init();
    while (i < len) {
        unsigned char c = src[i];
        if (c < 0x80u) {
            b.append( (const char *)&c, 1u);
            i++;
            continue;
        }
        if (c >= 0xC2u && c <= 0xDFu && i + 1u < len && (src[i + 1u] & 0xC0u) == 0x80u) {
            b.append( (const char *)(src + i), 2u);
            i += 2u;
            continue;
        }
        if (c >= 0xE0u && c <= 0xEFu && i + 2u < len &&
            (src[i + 1u] & 0xC0u) == 0x80u && (src[i + 2u] & 0xC0u) == 0x80u) {
            uint32_t cp = ((uint32_t)(c & 0x0Fu) << 12) | ((uint32_t)(src[i + 1u] & 0x3Fu) << 6) |
                          (uint32_t)(src[i + 2u] & 0x3Fu);
            if (cp >= 0x800u && !(cp >= 0xD800u && cp <= 0xDFFFu)) {
                b.append( (const char *)(src + i), 3u);
                i += 3u;
                continue;
            }
        }
        if (c >= 0xF0u && c <= 0xF4u && i + 3u < len &&
            (src[i + 1u] & 0xC0u) == 0x80u && (src[i + 2u] & 0xC0u) == 0x80u &&
            (src[i + 3u] & 0xC0u) == 0x80u) {
            uint32_t cp = ((uint32_t)(c & 0x07u) << 18) | ((uint32_t)(src[i + 1u] & 0x3Fu) << 12) |
                          ((uint32_t)(src[i + 2u] & 0x3Fu) << 6) | (uint32_t)(src[i + 3u] & 0x3Fu);
            if (cp >= 0x10000u && cp <= 0x10FFFFu) {
                b.append( (const char *)(src + i), 4u);
                i += 4u;
                continue;
            }
        }
        b.append_utf8( 0xFFFDu);
        i++;
    }
    {
        uint32_t n = b.len;
        char *p = b.detach();
        if (p == (char *)0)
            p = (char *)calloc(1u, 1u);
        *out = p;
        *out_len = n;
        return n;
    }
}
