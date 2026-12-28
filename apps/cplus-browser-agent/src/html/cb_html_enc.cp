/* cb_html_enc.cp — encoding sniffing, label canonicalisation and decoding.
 *
 * Implements cb_html.hp's encoding surface. WHATWG labels are folded to the
 * canonical encodings the decoder implements: UTF-8, UTF-16LE, UTF-16BE and
 * windows-1252 (which receives latin1/ascii/iso-8859-1 aliases).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stddef.h>
#include "../include/cb_base.hp"
#include "../include/cb_html.hp"
#include "cb_html_internal.hp"

/* windows-1252 0x80..0x9F -> Unicode. */
static const uint16_t CB_CP1252_HIGH[32] = {
    0x20AC, 0x0081, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160,
    0x2039, 0x0152, 0x008D, 0x017D, 0x008F, 0x0090, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022,
    0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x009D, 0x017E, 0x0178};

uint32_t cb_html_cp1252_codepoint(unsigned char byte) {
    if (byte >= 0x80 && byte <= 0x9F) return CB_CP1252_HIGH[byte - 0x80];
    return (uint32_t)byte;
}

void cb_html_append_utf8(CbBuf *out, uint32_t cp) {
    unsigned char buf[4];
    if (!out) return;
    if (cp == 0 || cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) cp = 0xFFFDu;
    if (cp < 0x80u) {
        buf[0] = (unsigned char)cp;
        cb_buf_append(out, (const char *)buf, 1);
    } else if (cp < 0x800u) {
        buf[0] = (unsigned char)(0xC0u | (cp >> 6));
        buf[1] = (unsigned char)(0x80u | (cp & 0x3Fu));
        cb_buf_append(out, (const char *)buf, 2);
    } else if (cp < 0x10000u) {
        buf[0] = (unsigned char)(0xE0u | (cp >> 12));
        buf[1] = (unsigned char)(0x80u | ((cp >> 6) & 0x3Fu));
        buf[2] = (unsigned char)(0x80u | (cp & 0x3Fu));
        cb_buf_append(out, (const char *)buf, 3);
    } else {
        buf[0] = (unsigned char)(0xF0u | (cp >> 18));
        buf[1] = (unsigned char)(0x80u | ((cp >> 12) & 0x3Fu));
        buf[2] = (unsigned char)(0x80u | ((cp >> 6) & 0x3Fu));
        buf[3] = (unsigned char)(0x80u | (cp & 0x3Fu));
        cb_buf_append(out, (const char *)buf, 4);
    }
}

/* ------------------------------------------------------------------ */
/* Label canonicalisation                                              */
/* ------------------------------------------------------------------ */

typedef struct CbEncAlias {
    const char *label;
    const char *canonical;
} CbEncAlias;

static const CbEncAlias CB_ENC_ALIASES[] = {
    {"utf-8", "utf-8"},
    {"utf8", "utf-8"},
    {"unicode-1-1-utf-8", "utf-8"},
    {"unicode11utf8", "utf-8"},
    {"unicode20utf8", "utf-8"},
    {"x-unicode20utf8", "utf-8"},
    {"windows-1252", "windows-1252"},
    {"cp1252", "windows-1252"},
    {"x-cp1252", "windows-1252"},
    {"ansi_x3.4-1968", "windows-1252"},
    {"ascii", "windows-1252"},
    {"us-ascii", "windows-1252"},
    {"cp819", "windows-1252"},
    {"ibm819", "windows-1252"},
    {"iso-8859-1", "windows-1252"},
    {"iso8859-1", "windows-1252"},
    {"iso88591", "windows-1252"},
    {"iso_8859-1", "windows-1252"},
    {"iso_8859-1:1987", "windows-1252"},
    {"iso-ir-100", "windows-1252"},
    {"csisolatin1", "windows-1252"},
    {"l1", "windows-1252"},
    {"latin1", "windows-1252"},
    {"utf-16", "utf-16le"},
    {"utf-16le", "utf-16le"},
    {"ucs-2", "utf-16le"},
    {"unicode", "utf-16le"},
    {"unicodefeff", "utf-16le"},
    {"utf-16be", "utf-16be"},
    {"unicodefffe", "utf-16be"},
    {NULL, NULL}};

static int enc_lower(int c) {
    if (c >= 'A' && c <= 'Z') return c + 32;
    return c;
}

CPLUS_NULLABLE const char *cb_html_encoding_canonical(const char *label) {
    char norm[64];
    size_t i = 0;
    size_t out = 0;
    if (!label) return NULL;
    while (*label && (*label == ' ' || *label == '\t' || *label == '\n' || *label == '\r' ||
                      *label == '\f')) {
        label++;
    }
    while (label[i] && i < sizeof(norm) - 1) {
        unsigned char c = (unsigned char)label[i];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f') break;
        norm[out++] = (char)enc_lower(c);
        i++;
    }
    norm[out] = 0;
    if (out == 0) return NULL;
    for (i = 0; CB_ENC_ALIASES[i].label != NULL; i++) {
        if (strcmp(CB_ENC_ALIASES[i].label, norm) == 0) return CB_ENC_ALIASES[i].canonical;
    }
    return NULL;
}

/* ------------------------------------------------------------------ */
/* Sniffing                                                            */
/* ------------------------------------------------------------------ */

static int enc_ieqn(const char *s, size_t len, size_t at, const char *lit) {
    size_t n = strlen(lit);
    size_t i;
    if (at + n > len) return 0;
    for (i = 0; i < n; i++) {
        if (enc_lower((unsigned char)s[at + i]) != enc_lower((unsigned char)lit[i])) return 0;
    }
    return 1;
}

static int enc_isspace(int c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

/* Parses an attribute value from `s` starting at `*pos`, appending to `out`. */
static void enc_read_meta_value(const char *s, size_t len, size_t *pos, CbBuf *out) {
    size_t i = *pos;
    cb_buf_clear(out);
    while (i < len && enc_isspace((unsigned char)s[i])) i++;
    if (i < len && (s[i] == '"' || s[i] == '\'')) {
        char q = s[i++];
        while (i < len && s[i] != q) {
            cb_buf_putc(out, s[i]);
            i++;
        }
        if (i < len) i++;
    } else {
        while (i < len && !enc_isspace((unsigned char)s[i]) && s[i] != '>') {
            cb_buf_putc(out, s[i]);
            i++;
        }
    }
    *pos = i;
}

/* Looks for "charset=" inside a content attribute and returns the label start
 * and length. */
static int enc_charset_in_content(const char *s, size_t len, size_t *start, size_t *n) {
    size_t i;
    for (i = 0; i + 8 <= len; i++) {
        if (enc_ieqn(s, len, i, "charset") && i + 7 < len && s[i + 7] == '=') {
            size_t j = i + 8;
            size_t b;
            while (j < len && enc_isspace((unsigned char)s[j])) j++;
            if (j < len && (s[j] == '"' || s[j] == '\'')) {
                char q = s[j++];
                b = j;
                while (j < len && s[j] != q) j++;
            } else {
                b = j;
                while (j < len && !enc_isspace((unsigned char)s[j]) && s[j] != ';' && s[j] != 0) j++;
            }
            *start = b;
            *n = j - b;
            return 1;
        }
    }
    return 0;
}

static CPLUS_NULLABLE const char *enc_sniff_meta(const char *bytes, size_t len) {
    size_t limit = len < 1024 ? len : 1024;
    size_t i = 0;
    while (i + 5 < limit) {
        if (bytes[i] == '<' && bytes[i + 1] == '!') {
            /* skip comments */
            if (i + 4 < limit && bytes[i + 2] == '-' && bytes[i + 3] == '-') {
                size_t j = i + 4;
                while (j + 2 < limit && !(bytes[j] == '-' && bytes[j + 1] == '-' && bytes[j + 2] == '>')) {
                    j++;
                }
                i = j + 3;
                continue;
            }
        }
        if (bytes[i] == '<' && enc_ieqn(bytes, limit, i + 1, "meta") &&
            i + 5 < limit && (enc_isspace((unsigned char)bytes[i + 5]) || bytes[i + 5] == '/')) {
            size_t j = i + 5;
            char attr_name[32];
            CbBuf value;
            int have_charset = 0;
            char charset_label[64];
            int have_pragma = 0;
            CbBuf content;
            cb_buf_init(&value);
            cb_buf_init(&content);
            charset_label[0] = 0;
            while (j < limit && bytes[j] != '>') {
                size_t ns = j;
                size_t nl;
                while (j < limit && enc_isspace((unsigned char)bytes[j])) j++;
                if (j >= limit || bytes[j] == '>') break;
                if (bytes[j] == '/') {
                    j++;
                    continue;
                }
                ns = j;
                while (j < limit && !enc_isspace((unsigned char)bytes[j]) &&
                       bytes[j] != '=' && bytes[j] != '>' && bytes[j] != '/') {
                    j++;
                }
                nl = j - ns;
                if (nl == 0) {
                    j++;
                    continue;
                }
                if (nl >= sizeof(attr_name)) nl = sizeof(attr_name) - 1;
                {
                    size_t k;
                    for (k = 0; k < nl; k++) attr_name[k] = (char)enc_lower((unsigned char)bytes[ns + k]);
                    attr_name[nl] = 0;
                }
                while (j < limit && enc_isspace((unsigned char)bytes[j])) j++;
                if (j < limit && bytes[j] == '=') {
                    j++;
                    enc_read_meta_value(bytes, limit, &j, &value);
                } else {
                    cb_buf_clear(&value);
                }
                if (strcmp(attr_name, "charset") == 0) {
                    size_t n = cb_buf_len(&value);
                    if (n >= sizeof(charset_label)) n = sizeof(charset_label) - 1;
                    memcpy(charset_label, cb_buf_data(&value), n);
                    charset_label[n] = 0;
                    have_charset = 1;
                } else if (strcmp(attr_name, "http-equiv") == 0) {
                    if (strcmp(cb_buf_data(&value), "content-type") == 0 ||
                        strcmp(cb_buf_data(&value), "Content-Type") == 0) {
                        have_pragma = 1;
                    }
                } else if (strcmp(attr_name, "content") == 0) {
                    cb_buf_clear(&content);
                    cb_buf_append(&content, cb_buf_data(&value), cb_buf_len(&value));
                }
            }
            if (have_charset && charset_label[0]) {
                const char *canon = cb_html_encoding_canonical(charset_label);
                if (canon) {
                    cb_buf_drop(&value);
                    cb_buf_drop(&content);
                    return canon;
                }
            }
            if (have_pragma && cb_buf_len(&content) > 0) {
                size_t st = 0, n = 0;
                if (enc_charset_in_content(cb_buf_data(&content), cb_buf_len(&content), &st, &n) &&
                    n > 0 && n < 64) {
                    char label[64];
                    const char *canon;
                    memcpy(label, cb_buf_data(&content) + st, n);
                    label[n] = 0;
                    canon = cb_html_encoding_canonical(label);
                    if (canon) {
                        cb_buf_drop(&value);
                        cb_buf_drop(&content);
                        return canon;
                    }
                }
            }
            cb_buf_drop(&value);
            cb_buf_drop(&content);
            i = j;
        }
        i++;
    }
    return NULL;
}

CPLUS_NULLABLE const char *cb_html_sniff_encoding(const char *bytes, size_t len) {
    const char *meta;
    if (!bytes) return "windows-1252";
    if (len >= 3 && (unsigned char)bytes[0] == 0xEF && (unsigned char)bytes[1] == 0xBB &&
        (unsigned char)bytes[2] == 0xBF) {
        return "utf-8";
    }
    if (len >= 2 && (unsigned char)bytes[0] == 0xFF && (unsigned char)bytes[1] == 0xFE) {
        return "utf-16le";
    }
    if (len >= 2 && (unsigned char)bytes[0] == 0xFE && (unsigned char)bytes[1] == 0xFF) {
        return "utf-16be";
    }
    meta = enc_sniff_meta(bytes, len);
    if (meta) return meta;
    return "windows-1252";
}

/* ------------------------------------------------------------------ */
/* Decoding                                                            */
/* ------------------------------------------------------------------ */

static void enc_decode_utf8(const unsigned char *b, size_t len, CbBuf *out) {
    size_t i = 0;
    if (len >= 3 && b[0] == 0xEF && b[1] == 0xBB && b[2] == 0xBF) i = 3;
    while (i < len) {
        unsigned char c = b[i];
        uint32_t cp = 0;
        size_t need = 0;
        if (c < 0x80) {
            cp = c;
            need = 0;
        } else if ((c & 0xE0) == 0xC0) {
            cp = c & 0x1F;
            need = 1;
            if (cp < 2) need = 0, cp = 0xFFFFFFFFu; /* overlong */
        } else if ((c & 0xF0) == 0xE0) {
            cp = c & 0x0F;
            need = 2;
        } else if ((c & 0xF8) == 0xF0) {
            cp = c & 0x07;
            need = 3;
        } else {
            cp = 0xFFFFFFFFu;
            need = 0;
        }
        if (cp == 0xFFFFFFFFu) {
            cb_html_append_utf8(out, 0xFFFD);
            i++;
            continue;
        }
        if (need == 0) {
            cb_html_append_utf8(out, cp);
            i++;
            continue;
        }
        if (i + need >= len) {
            cb_html_append_utf8(out, 0xFFFD);
            i++;
            continue;
        }
        {
            size_t k;
            int ok = 1;
            uint32_t v = cp;
            for (k = 1; k <= need; k++) {
                unsigned char cc = b[i + k];
                if ((cc & 0xC0) != 0x80) {
                    ok = 0;
                    break;
                }
                v = (v << 6) | (uint32_t)(cc & 0x3F);
            }
            if (!ok) {
                cb_html_append_utf8(out, 0xFFFD);
                i++;
                continue;
            }
            if ((need == 1 && v < 0x80) || (need == 2 && v < 0x800) || (need == 3 && v < 0x10000) ||
                v > 0x10FFFF || (v >= 0xD800 && v <= 0xDFFF)) {
                cb_html_append_utf8(out, 0xFFFD);
                i += need + 1;
                continue;
            }
            cb_html_append_utf8(out, v);
            i += need + 1;
        }
    }
}

static void enc_decode_utf16(const unsigned char *b, size_t len, int big_endian, CbBuf *out) {
    size_t i = 0;
    if (len >= 2) {
        if (big_endian && b[0] == 0xFE && b[1] == 0xFF) i = 2;
        if (!big_endian && b[0] == 0xFF && b[1] == 0xFE) i = 2;
    }
    while (i + 1 < len) {
        uint32_t u = big_endian ? (((uint32_t)b[i] << 8) | b[i + 1])
                                : (((uint32_t)b[i + 1] << 8) | b[i]);
        i += 2;
        if (u >= 0xD800 && u <= 0xDBFF) {
            if (i + 1 < len) {
                uint32_t lo = big_endian ? (((uint32_t)b[i] << 8) | b[i + 1])
                                         : (((uint32_t)b[i + 1] << 8) | b[i]);
                if (lo >= 0xDC00 && lo <= 0xDFFF) {
                    uint32_t cp = 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00);
                    cb_html_append_utf8(out, cp);
                    i += 2;
                    continue;
                }
            }
            cb_html_append_utf8(out, 0xFFFD);
            continue;
        }
        if (u >= 0xDC00 && u <= 0xDFFF) {
            cb_html_append_utf8(out, 0xFFFD);
            continue;
        }
        cb_html_append_utf8(out, u);
    }
}

static void enc_decode_cp1252(const unsigned char *b, size_t len, CbBuf *out) {
    size_t i;
    for (i = 0; i < len; i++) {
        uint32_t cp = cb_html_cp1252_codepoint(b[i]);
        if (cp == 0) cp = 0xFFFD;
        cb_html_append_utf8(out, cp);
    }
}

int cb_html_decode(const char *bytes, size_t len, const char *encoding, CbBuf *out) {
    const char *canon;
    const unsigned char *b = (const unsigned char *)bytes;
    if (!out) return -1;
    cb_buf_clear(out);
    if (!bytes) bytes = "";
    if (!encoding) encoding = cb_html_sniff_encoding(bytes, len);
    canon = cb_html_encoding_canonical(encoding);
    if (!canon) return -1;
    if (strcmp(canon, "utf-8") == 0) {
        enc_decode_utf8(b, len, out);
    } else if (strcmp(canon, "windows-1252") == 0) {
        enc_decode_cp1252(b, len, out);
    } else if (strcmp(canon, "utf-16le") == 0) {
        enc_decode_utf16(b, len, 0, out);
    } else if (strcmp(canon, "utf-16be") == 0) {
        enc_decode_utf16(b, len, 1, out);
    } else {
        return -1;
    }
    return 0;
}
