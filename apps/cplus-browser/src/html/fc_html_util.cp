/* fc_html_util.cp — growable buffers and UTF-8 helpers for fc_html. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "fc_html_internal.hp"

void fc_sbuf_init(fc_sbuf *b) {
    b->data = (char *)0;
    b->len = 0u;
    b->cap = 0u;
}

void fc_sbuf_free(fc_sbuf *b) {
    if (b == (fc_sbuf *)0)
        return;
    if (b->data != (char *)0)
        free(b->data);
    b->data = (char *)0;
    b->len = 0u;
    b->cap = 0u;
}

int fc_sbuf_reserve(fc_sbuf *b, uint32_t extra) {
    uint32_t need;
    uint32_t ncap;
    char *grown;
    if (b == (fc_sbuf *)0)
        return -1;
    need = b->len + extra + 1u;
    if (need <= b->cap && b->data != (char *)0)
        return 0;
    ncap = b->cap == 0u ? 64u : b->cap;
    while (ncap < need) {
        if (ncap > 0x40000000u)
            return -1;
        ncap *= 2u;
    }
    grown = (char *)realloc(b->data, ncap);
    if (grown == (char *)0)
        return -1;
    b->data = grown;
    b->cap = ncap;
    return 0;
}

int fc_sbuf_append(fc_sbuf *b, const char *s, uint32_t len) {
    if (b == (fc_sbuf *)0)
        return -1;
    if (len == 0u) {
        if (b->data == (char *)0) {
            if (fc_sbuf_reserve(b, 0u) != 0)
                return -1;
            b->data[0] = '\0';
        }
        return 0;
    }
    if (fc_sbuf_reserve(b, len) != 0)
        return -1;
    if (s != (const char *)0)
        memcpy(b->data + b->len, s, len);
    b->len += len;
    b->data[b->len] = '\0';
    return 0;
}

int fc_sbuf_append_byte(fc_sbuf *b, char c) {
    return fc_sbuf_append(b, &c, 1u);
}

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

int fc_sbuf_append_utf8(fc_sbuf *b, uint32_t cp) {
    char tmp[8];
    uint32_t n = 0u;
    fc_utf8_encode(cp, tmp, &n);
    return fc_sbuf_append(b, tmp, n);
}

int fc_sbuf_lower_append(fc_sbuf *b, unsigned char c) {
    if (c >= 'A' && c <= 'Z')
        c = (unsigned char)(c + 32);
    return fc_sbuf_append(b, (const char *)&c, 1u);
}

char * CPLUS_NULLABLE fc_sbuf_cstr(fc_sbuf *b) {
    static char empty_buf[1] = {'\0'};
    if (b == (fc_sbuf *)0)
        return (char *)0;
    if (b->data == (char *)0) {
        if (fc_sbuf_reserve(b, 0u) != 0)
            return empty_buf;
        b->data[0] = '\0';
    }
    return b->data;
}

/* Decode arbitrary bytes as UTF-8 with U+FFFD replacement for invalid
 * sequences.  Returns malloc'd NUL-terminated output. */
uint32_t fc_utf8_decode_lossy(const unsigned char *src, uint32_t len, char **out, uint32_t *out_len) {
    fc_sbuf b;
    uint32_t i = 0u;
    fc_sbuf_init(&b);
    while (i < len) {
        unsigned char c = src[i];
        if (c < 0x80u) {
            fc_sbuf_append(&b, (const char *)&c, 1u);
            i++;
            continue;
        }
        if (c >= 0xC2u && c <= 0xDFu && i + 1u < len && (src[i + 1u] & 0xC0u) == 0x80u) {
            fc_sbuf_append(&b, (const char *)(src + i), 2u);
            i += 2u;
            continue;
        }
        if (c >= 0xE0u && c <= 0xEFu && i + 2u < len &&
            (src[i + 1u] & 0xC0u) == 0x80u && (src[i + 2u] & 0xC0u) == 0x80u) {
            uint32_t cp = ((uint32_t)(c & 0x0Fu) << 12) | ((uint32_t)(src[i + 1u] & 0x3Fu) << 6) |
                          (uint32_t)(src[i + 2u] & 0x3Fu);
            if (cp >= 0x800u && !(cp >= 0xD800u && cp <= 0xDFFFu)) {
                fc_sbuf_append(&b, (const char *)(src + i), 3u);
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
                fc_sbuf_append(&b, (const char *)(src + i), 4u);
                i += 4u;
                continue;
            }
        }
        fc_sbuf_append_utf8(&b, 0xFFFDu);
        i++;
    }
    *out = fc_sbuf_cstr(&b);
    *out_len = b.len;
    if (b.data == (char *)0)
        *out = (char *)calloc(1u, 1u);
    return b.len;
}
