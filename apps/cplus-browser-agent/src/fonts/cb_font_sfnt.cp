/* cb_font_sfnt.cp — sfnt (TrueType/OpenType) and TTC header parsing.
 *
 * Reads the table directory, `name` (family / style / full / PostScript),
 * `head` (unitsPerEm, loca format), `maxp`, `hhea`, `OS/2` and `post`
 * metadata into a CbFontFace. File bytes are loaded lazily so scanning a
 * few hundred system fonts does not keep every font file in memory.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdint.h>
#include "cb_font_internal.hp"

CPLUS_NULLABLE char *cb_font_strdup(const char *s) {
    size_t n;
    char *copy;
    if (!s) s = "";
    n = strlen(s);
    copy = (char *)cb_alloc(n + 1);
    if (!copy) return NULL;
    memcpy(copy, s, n + 1);
    return copy;
}

int cb_font_read_file(const char *path, uint8_t **out, size_t *out_size) {
    FILE *fp;
    uint8_t *buf = NULL;
    long len = -1;
    size_t got = 0;
    int ok = 0;
    if (!path || !out || !out_size) return -1;
    *out = NULL;
    *out_size = 0;
    fp = fopen(path, "rb");
    if (!fp) return -1;
    if (fseek(fp, 0, SEEK_END) == 0) {
        len = ftell(fp);
        if (len > 12 && len <= 128l * 1024l * 1024l && fseek(fp, 0, SEEK_SET) == 0) {
            buf = (uint8_t *)cb_alloc((size_t)len);
            if (buf) {
                got = fread(buf, 1, (size_t)len, fp);
                ok = got == (size_t)len;
            }
        }
    }
    fclose(fp);
    if (!ok || !buf) {
        if (buf) cb_free_mem(buf);
        return -1;
    }
    *out = buf;
    *out_size = (size_t)len;
    return 0;
}

/* Lowercases and strips everything except [a-z0-9] so "Helvetica" and
 * "Helvetica Neue" compare predictably; spaces are kept as single spaces. */
void cb_font_fold_key(const char *in, char *out, size_t cap) {
    size_t j = 0;
    size_t i;
    if (cap == 0) return;
    if (!in) {
        out[0] = '\0';
        return;
    }
    for (i = 0; in[i] != '\0' && j + 1 < cap; i++) {
        unsigned char c = (unsigned char)in[i];
        if (c == '\t' || c == '\n' || c == '\r') c = ' ';
        if (c >= 'A' && c <= 'Z') c = (unsigned char)(c - 'A' + 'a');
        out[j++] = (char)c;
    }
    while (j > 0 && out[j - 1] == ' ') j--;
    out[j] = '\0';
}

int cb_font_file_offsets(const uint8_t *data, size_t size, uint32_t *out, int cap) {
    uint32_t sig;
    if (!data || !out || cap <= 0 || size < 12) return 0;
    sig = cb_font_u32(data);
    if (sig == 0x74746366u) { /* 'ttcf' */
        uint32_t n = cb_font_u32(data + 8);
        uint32_t i;
        int count = 0;
        if (n > 256) n = 256;
        if ((size_t)12 + (size_t)n * 4 > size) return 0;
        for (i = 0; i < n && count < cap; i++) {
            uint32_t at = cb_font_u32(data + 12 + i * 4);
            int dup = 0;
            int k;
            if (at <= 0 || (size_t)at + 12 > size) continue;
            for (k = 0; k < count; k++) {
                if (out[k] == at) dup = 1;
            }
            if (!dup) out[count++] = at;
        }
        return count;
    }
    if (sig == 0x00010000u || sig == 0x4F54544Fu || sig == 0x74727565u) {
        out[0] = 0;
        return 1;
    }
    return 0;
}





void cb_font_pick_raw(char *dst, size_t cap, int *score, int next_score, const uint8_t *src, size_t len) {
    if (len == 0 || len + 1 > cap) return;
    if (*score >= 0 && next_score < *score) return;
    memcpy(dst, src, len);
    dst[len] = '\0';
    *score = next_score;
}

void cb_font_utf16be(char *dst, size_t cap, const uint8_t *src, size_t len, int *out_score, int score) {
    size_t i = 0;
    size_t j = 0;
    if (cap == 0) return;
    while (i + 2 <= len && j + 4 < cap) {
        uint32_t cp = ((uint32_t)src[i] << 8) | (uint32_t)src[i + 1];
        i += 2;
        if (cp >= 0xD800 && cp <= 0xDBFF && i + 2 <= len) {
            uint32_t lo = ((uint32_t)src[i] << 8) | (uint32_t)src[i + 1];
            if (lo >= 0xDC00 && lo <= 0xDFFF) {
                cp = 0x10000u + ((cp - 0xD800u) << 10) + (lo - 0xDC00u);
                i += 2;
            }
        }
        if (cp >= 0xDC00 && cp <= 0xDFFF) cp = 0xFFFDu;
        if (cp < 0x80u) {
            dst[j++] = (char)(unsigned char)cp;
        } else if (cp < 0x800u) {
            dst[j++] = (char)(unsigned char)(0xC0u | (cp >> 6));
            dst[j++] = (char)(unsigned char)(0x80u | (cp & 0x3Fu));
        } else if (cp < 0x10000u) {
            dst[j++] = (char)(unsigned char)(0xE0u | (cp >> 12));
            dst[j++] = (char)(unsigned char)(0x80u | ((cp >> 6) & 0x3Fu));
            dst[j++] = (char)(unsigned char)(0x80u | (cp & 0x3Fu));
        } else {
            dst[j++] = (char)(unsigned char)(0xF0u | (cp >> 18));
            dst[j++] = (char)(unsigned char)(0x80u | ((cp >> 12) & 0x3Fu));
            dst[j++] = (char)(unsigned char)(0x80u | ((cp >> 6) & 0x3Fu));
            dst[j++] = (char)(unsigned char)(0x80u | (cp & 0x3Fu));
        }
    }
    dst[j] = '\0';
    *out_score = score;
}

void cb_font_latin1(char *dst, size_t cap, const uint8_t *src, size_t len, int *out_score, int score) {
    size_t i;
    size_t j = 0;
    if (cap == 0) return;
    for (i = 0; i < len && j + 3 < cap; i++) {
        uint32_t c = src[i];
        if (c < 0x80u) {
            dst[j++] = (char)(unsigned char)c;
        } else {
            dst[j++] = (char)(unsigned char)(0xC0u | (c >> 6));
            dst[j++] = (char)(unsigned char)(0x80u | (c & 0x3Fu));
        }
    }
    dst[j] = '\0';
    *out_score = score;
}












