/* fc_png.cp — from-scratch PNG encoder (implements fc_png.hp).
 *
 * RGBA8 canvas -> PNG: IHDR (8-bit RGBA), IDAT (per-scanline adaptive filter
 * selection, then a zlib stream built from an own DEFLATE encoder: LZ77 +
 * fixed Huffman when that beats stored blocks), IEND.  Table-driven CRC32
 * (poly 0xEDB88320) and Adler-32.  Output is deterministic: same pixels in,
 * same bytes out.  No external zlib dependency.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "../include/fc_base.hp"
#include "../include/fc_canvas.hp"
#include "../include/fc_png.hp"
#include "fc_png_ext.hp"

static const unsigned char FC_PNG_SIG[8] = {137u, 80u, 78u, 71u, 13u, 10u, 26u, 10u};

/* ------------------------------------------------------------------ */
/* CRC32 / Adler32                                                    */
/* ------------------------------------------------------------------ */

static uint32_t g_crc_table[256];
static int g_crc_ready = 0;

static void fc_crc_init(void) {
    uint32_t n;
    if (g_crc_ready)
        return;
    for (n = 0u; n < 256u; n++) {
        uint32_t c = n;
        int k;
        for (k = 0; k < 8; k++) {
            if (c & 1u)
                c = 0xEDB88320u ^ (c >> 1);
            else
                c >>= 1;
        }
        g_crc_table[n] = c;
    }
    g_crc_ready = 1;
}

uint32_t fc_png_crc32(const unsigned char *data, uint32_t len) {
    uint32_t c = 0xFFFFFFFFu;
    uint32_t i;
    fc_crc_init();
    if (data == (const unsigned char *)0)
        return 0u;
    for (i = 0u; i < len; i++)
        c = g_crc_table[(c ^ (uint32_t)data[i]) & 0xFFu] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

static uint32_t fc_adler32(const unsigned char *data, uint32_t len) {
    uint32_t a = 1u, b = 0u;
    uint32_t i;
    for (i = 0u; i < len; i++) {
        a += (uint32_t)data[i];
        if (a >= 65521u) a -= 65521u;
        b += a;
        if (b >= 65521u) b -= 65521u;
    }
    return (b << 16) | a;
}

/* ------------------------------------------------------------------ */
/* growable byte buffer                                               */
/* ------------------------------------------------------------------ */

typedef struct fc_bytes {
    CPLUS_NULLABLE unsigned char *d;
    uint32_t len;
    uint32_t cap;
    int oom;
} fc_bytes;

static int fc_bytes_reserve(fc_bytes *b, uint32_t extra) {
    if (b->oom)
        return -1;
    if (b->len + extra > b->cap) {
        uint32_t nc = b->cap == 0u ? 256u : b->cap;
        unsigned char *nd;
        while (nc < b->len + extra) {
            if (nc > 0x40000000u) {
                b->oom = 1;
                return -1;
            }
            nc *= 2u;
        }
        nd = (unsigned char *)realloc(b->d, nc);
        if (nd == (unsigned char *)0) {
            b->oom = 1;
            return -1;
        }
        b->d = nd;
        b->cap = nc;
    }
    return 0;
}

static void fc_bytes_put(fc_bytes *b, const unsigned char *src, uint32_t n) {
    if (fc_bytes_reserve(b, n) != 0)
        return;
    if (n > 0u)
        memcpy(b->d + b->len, src, n);
    b->len += n;
}

static void fc_bytes_byte(fc_bytes *b, int v) {
    if (fc_bytes_reserve(b, 1u) != 0)
        return;
    b->d[b->len++] = (unsigned char)(v & 0xFF);
}

static void fc_bytes_be32(fc_bytes *b, uint32_t v) {
    unsigned char t[4];
    t[0] = (unsigned char)((v >> 24) & 0xFFu);
    t[1] = (unsigned char)((v >> 16) & 0xFFu);
    t[2] = (unsigned char)((v >> 8) & 0xFFu);
    t[3] = (unsigned char)(v & 0xFFu);
    fc_bytes_put(b, t, 4u);
}

static void fc_png_chunk(fc_bytes *out, const char *type, CPLUS_NULLABLE const unsigned char *data, uint32_t len) {
    uint32_t crc;
    fc_bytes_be32(out, len);
    fc_bytes_put(out, (const unsigned char *)type, 4u);
    if (len > 0u && data != (const unsigned char *)0)
        fc_bytes_put(out, data, len);
    crc = fc_png_crc32(out->d + out->len - 4u - len, len + 4u);
    fc_bytes_be32(out, crc);
}

/* ------------------------------------------------------------------ */
/* DEFLATE (fixed Huffman LZ77, stored fallback)                      */
/* ------------------------------------------------------------------ */

typedef struct fc_bitw {
    unsigned char *d;
    uint32_t len;
    uint32_t cap;
    uint64_t bits;
    int nbits;
    int oom;
} fc_bitw;

static void fc_bw_reserve(fc_bitw *bw, uint32_t extra) {
    uint32_t nc;
    unsigned char *nd;
    if (bw->oom || bw->len + extra <= bw->cap)
        return;
    nc = bw->cap == 0u ? 256u : bw->cap;
    while (nc < bw->len + extra) {
        if (nc > 0x40000000u) {
            bw->oom = 1;
            return;
        }
        nc *= 2u;
    }
    nd = (unsigned char *)realloc(bw->d, nc);
    if (nd == (unsigned char *)0) {
        bw->oom = 1;
        return;
    }
    bw->d = nd;
    bw->cap = nc;
}

static void fc_bw_byte(fc_bitw *bw, unsigned char v) {
    if (bw->oom)
        return;
    if (bw->len + 1u > bw->cap)
        fc_bw_reserve(bw, 1u);
    if (bw->oom)
        return;
    bw->d[bw->len++] = v;
}

static void fc_bw_put(fc_bitw *bw, uint32_t value, int nbits) {
    if (bw->oom)
        return;
    if (bw->len + 8u > bw->cap)
        fc_bw_reserve(bw, 8u);
    if (bw->oom)
        return;
    bw->bits |= ((uint64_t)(value & ((1u << nbits) - 1u))) << bw->nbits;
    bw->nbits += nbits;
    while (bw->nbits >= 8) {
        bw->d[bw->len++] = (unsigned char)(bw->bits & 0xFFu);
        bw->bits >>= 8;
        bw->nbits -= 8;
    }
}

static void fc_bw_flush(fc_bitw *bw) {
    if (bw->nbits > 0 && !bw->oom) {
        if (bw->len + 1u > bw->cap)
            fc_bw_reserve(bw, 1u);
        if (!bw->oom)
            bw->d[bw->len++] = (unsigned char)(bw->bits & 0xFFu);
        bw->bits = 0u;
        bw->nbits = 0;
    }
}

static const int fc_len_base[29] = {
    3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
    35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
};
static const int fc_len_extra[29] = {
    0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
    3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
};
static const int fc_dist_base[30] = {
    1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
    257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577
};
static const int fc_dist_extra[30] = {
    0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
    7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
};

static uint32_t g_rev_code[288];
static unsigned char g_rev_len[288];
static uint32_t g_rev5[32];
static int g_rev_ready = 0;

static void fc_rev_tables_init(void) {
    int sym, i;
    if (g_rev_ready)
        return;
    for (sym = 0; sym < 288; sym++) {
        uint32_t code, rev = 0u;
        int len;
        if (sym <= 143) { code = (uint32_t)(0x30 + sym); len = 8; }
        else if (sym <= 255) { code = (uint32_t)(0x190 + sym - 144); len = 9; }
        else if (sym <= 279) { code = (uint32_t)(sym - 256); len = 7; }
        else { code = (uint32_t)(0xC0 + sym - 280); len = 8; }
        for (i = 0; i < len; i++)
            rev = (rev << 1) | ((code >> i) & 1u);
        g_rev_code[sym] = rev;
        g_rev_len[sym] = (unsigned char)len;
    }
    for (sym = 0; sym < 32; sym++) {
        uint32_t rev = 0u;
        for (i = 0; i < 5; i++)
            rev = (rev << 1) | (((uint32_t)sym >> i) & 1u);
        g_rev5[sym] = rev;
    }
    g_rev_ready = 1;
}

static void fc_emit_litlen(fc_bitw *bw, int sym) {
    fc_bw_put(bw, g_rev_code[sym], g_rev_len[sym]);
}

static void fc_emit_match(fc_bitw *bw, int length, int distance) {
    int li = 0, di = 0, i;
    for (i = 28; i >= 0; i--) {
        if (length >= fc_len_base[i]) {
            li = i;
            break;
        }
    }
    fc_emit_litlen(bw, 257 + li);
    if (fc_len_extra[li] > 0)
        fc_bw_put(bw, (uint32_t)(length - fc_len_base[li]), fc_len_extra[li]);
    for (i = 29; i >= 0; i--) {
        if (distance >= fc_dist_base[i]) {
            di = i;
            break;
        }
    }
    fc_bw_put(bw, g_rev5[di], 5);
    if (fc_dist_extra[di] > 0)
        fc_bw_put(bw, (uint32_t)(distance - fc_dist_base[di]), fc_dist_extra[di]);
}

#define FC_LZ_WINDOW 32768
#define FC_LZ_HASH_BITS 15
#define FC_LZ_HASH_SIZE (1 << FC_LZ_HASH_BITS)
#define FC_LZ_MIN_MATCH 3
#define FC_LZ_MAX_MATCH 258
#define FC_LZ_MAX_CHAIN 24

static uint32_t fc_lz_hash(const unsigned char *p) {
    return (((uint32_t)p[0] << 10) ^ ((uint32_t)p[1] << 5) ^ (uint32_t)p[2]) & (FC_LZ_HASH_SIZE - 1u);
}

static int fc_match_len(const unsigned char *a, const unsigned char *b, uint32_t maxlen) {
    uint32_t n = 0u;
    while (n + 8u <= maxlen) {
        uint64_t va = 0u, vb = 0u, x;
        memcpy(&va, a + n, 8u);
        memcpy(&vb, b + n, 8u);
        x = va ^ vb;
        if (x != 0u) {
            int sh = 0;
            while (((x >> (sh * 8)) & 0xFFu) == 0u) sh++;
            return (int)(n + (uint32_t)sh);
        }
        n += 8u;
    }
    while (n < maxlen && a[n] == b[n]) n++;
    return (int)n;
}

/* Builds a zlib stream for `data` into *out (caller frees). Returns 0 ok. */
static int fc_zlib_deflate(const unsigned char *data, uint32_t len, CPLUS_NULLABLE unsigned char **out, uint32_t *out_len) {
    int32_t *head = (int32_t *)0, *prev = (int32_t *)0;
    fc_bitw bw;
    uint32_t pos = 0u, i;
    int rc = -1;
    *out = (unsigned char *)0;
    *out_len = 0u;
    if (len == 0u) {
        fc_bytes b;
        b.d = (unsigned char *)0;
        b.len = 0u;
        b.cap = 0u;
        b.oom = 0;
        fc_bytes_byte(&b, 0x78u);
        fc_bytes_byte(&b, 0x9Cu);
        fc_bytes_byte(&b, 0x01u);
        fc_bytes_byte(&b, 0x00u);
        fc_bytes_byte(&b, 0x00u);
        fc_bytes_byte(&b, 0xFFu);
        fc_bytes_byte(&b, 0xFFu);
        fc_bytes_be32(&b, fc_adler32(data, 0u));
        if (!b.oom && b.len > 0u && b.d != (unsigned char *)0) {
            *out = b.d;
            *out_len = b.len;
            return 0;
        }
        if (b.d != (unsigned char *)0) free(b.d);
        return -1;
    }
    fc_rev_tables_init();
    head = (int32_t *)malloc(FC_LZ_HASH_SIZE * sizeof(int32_t));
    prev = (int32_t *)malloc((size_t)len * sizeof(int32_t));
    if (head == (int32_t *)0 || prev == (int32_t *)0)
        goto cleanup;
    memset(head, 0xFF, FC_LZ_HASH_SIZE * sizeof(int32_t));

    bw.d = (unsigned char *)0;
    bw.len = 0u;
    bw.cap = len + len / 8u + 64u;
    bw.bits = 0u;
    bw.nbits = 0;
    bw.oom = 0;
    bw.d = (unsigned char *)malloc(bw.cap);
    if (!bw.d) {
        bw.cap = 0u;
        bw.oom = 1;
        goto cleanup;
    }
    fc_bw_byte(&bw, 0x78u);
    fc_bw_byte(&bw, 0x9Cu);
    fc_bw_put(&bw, 1u, 1);   /* BFINAL */
    fc_bw_put(&bw, 1u, 2);   /* BTYPE = 01 fixed Huffman */

    while (pos < len) {
        int best_len = 0, best_dist = 0, chain = 0;
        if (pos + FC_LZ_MIN_MATCH <= len) {
            uint32_t h = fc_lz_hash(data + pos);
            int32_t cand = head[h];
            prev[pos] = cand;
            head[h] = (int32_t)pos;
            while (cand >= 0 && chain < FC_LZ_MAX_CHAIN) {
                uint32_t dist = pos - (uint32_t)cand;
                int mlen;
                uint32_t avail;
                if (dist == 0u || dist > FC_LZ_WINDOW)
                    break;
                avail = len - pos;
                if (avail > FC_LZ_MAX_MATCH)
                    avail = FC_LZ_MAX_MATCH;
                mlen = fc_match_len(data + (uint32_t)cand, data + pos, avail);
                if (mlen > best_len) {
                    best_len = mlen;
                    best_dist = (int)dist;
                    if (best_len >= FC_LZ_MAX_MATCH)
                        break;
                }
                cand = prev[(uint32_t)cand];
                chain++;
            }
        }
        if (best_len >= FC_LZ_MIN_MATCH) {
            fc_emit_match(&bw, best_len, best_dist);
            {
                int k;
                for (k = 1; k < best_len && pos + (uint32_t)k + FC_LZ_MIN_MATCH <= len; k++) {
                    uint32_t hh = fc_lz_hash(data + pos + (uint32_t)k);
                    prev[pos + (uint32_t)k] = head[hh];
                    head[hh] = (int32_t)(pos + (uint32_t)k);
                }
            }
            pos += (uint32_t)best_len;
        } else {
            fc_emit_litlen(&bw, (int)data[pos]);
            pos++;
        }
    }
    fc_emit_litlen(&bw, 256);
    fc_bw_flush(&bw);
    if (!bw.oom && bw.d != (unsigned char *)0) {
        uint32_t ad = fc_adler32(data, len);
        unsigned char adb[4];
        adb[0] = (unsigned char)((ad >> 24) & 0xFFu);
        adb[1] = (unsigned char)((ad >> 16) & 0xFFu);
        adb[2] = (unsigned char)((ad >> 8) & 0xFFu);
        adb[3] = (unsigned char)(ad & 0xFFu);
        for (i = 0u; i < 4u; i++)
            fc_bw_byte(&bw, adb[i]);
        if (!bw.oom) {
            *out = bw.d;
            *out_len = bw.len;
            bw.d = (unsigned char *)0;
            rc = 0;
        }
    }
    if (bw.d != (unsigned char *)0)
        free(bw.d);
cleanup:
    if (head != (int32_t *)0) free(head);
    if (prev != (int32_t *)0) free(prev);
    return rc;
}

/* Stored-block zlib stream (always valid, used when it beats fixed Huffman). */
static int fc_zlib_stored(const unsigned char *data, uint32_t len, CPLUS_NULLABLE unsigned char **out, uint32_t *out_len) {
    fc_bytes b;
    uint32_t i = 0u;
    *out = (unsigned char *)0;
    *out_len = 0u;
    b.d = (unsigned char *)0;
    b.len = 0u;
    b.cap = 0u;
    b.oom = 0;
    fc_bytes_byte(&b, 0x78u);
    fc_bytes_byte(&b, 0x01u);
    while (i < len) {
        uint32_t rem = len - i;
        uint32_t chunk = rem > 65535u ? 65535u : rem;
        uint32_t nlen = ~chunk & 0xFFFFu;
        fc_bytes_byte(&b, rem <= 65535u ? 0x01u : 0x00u);
        fc_bytes_byte(&b, (unsigned char)(chunk & 0xFFu));
        fc_bytes_byte(&b, (unsigned char)((chunk >> 8) & 0xFFu));
        fc_bytes_byte(&b, (unsigned char)(nlen & 0xFFu));
        fc_bytes_byte(&b, (unsigned char)((nlen >> 8) & 0xFFu));
        fc_bytes_put(&b, data + i, chunk);
        i += chunk;
    }
    if (len == 0u) {
        fc_bytes_byte(&b, 0x01u);
        fc_bytes_byte(&b, 0x00u);
        fc_bytes_byte(&b, 0x00u);
        fc_bytes_byte(&b, 0xFFu);
        fc_bytes_byte(&b, 0xFFu);
    }
    fc_bytes_be32(&b, fc_adler32(data, len));
    if (b.oom || b.d == (unsigned char *)0) {
        if (b.d != (unsigned char *)0) free(b.d);
        return -1;
    }
    *out = b.d;
    *out_len = b.len;
    return 0;
}

/* ------------------------------------------------------------------ */
/* scanline filters                                                   */
/* ------------------------------------------------------------------ */

static unsigned char fc_paeth(unsigned char a, unsigned char b, unsigned char c) {
    int p = (int)a + (int)b - (int)c;
    int pa = p - (int)a;
    int pb = p - (int)b;
    int pc = p - (int)c;
    if (pa < 0) pa = -pa;
    if (pb < 0) pb = -pb;
    if (pc < 0) pc = -pc;
    if (pa <= pb && pa <= pc)
        return a;
    if (pb <= pc)
        return b;
    return c;
}

static void fc_filter_row(int filter, const unsigned char *row, const unsigned char *prev,
                          uint32_t rowbytes, uint32_t bpp, unsigned char *out) {
    uint32_t i;
    for (i = 0u; i < rowbytes; i++) {
        unsigned char a = i >= bpp ? row[i - bpp] : 0u;
        unsigned char b = prev != (const unsigned char *)0 ? prev[i] : 0u;
        unsigned char c = (prev != (const unsigned char *)0 && i >= bpp) ? prev[i - bpp] : 0u;
        unsigned char x = row[i];
        unsigned char v;
        switch (filter) {
            case 1: v = (unsigned char)(((int)x - (int)a) & 0xFF); break;
            case 2: v = (unsigned char)(((int)x - (int)b) & 0xFF); break;
            case 3: { int avg = ((int)a + (int)b) / 2; v = (unsigned char)(((int)x - avg) & 0xFF); break; }
            case 4: v = (unsigned char)(((int)x - (int)fc_paeth(a, b, c)) & 0xFF); break;
            default: v = x; break;
        }
        out[i] = v;
    }
}

static uint32_t fc_filter_score(const unsigned char *row, uint32_t rowbytes) {
    uint32_t i, score = 0u;
    for (i = 0u; i < rowbytes; i++) {
        int v = (int)(signed char)row[i];
        score += (uint32_t)(v < 0 ? -v : v);
    }
    return score;
}

/* ------------------------------------------------------------------ */
/* public encoder                                                     */
/* ------------------------------------------------------------------ */

int fc_png_encode_rgba(uint32_t width, uint32_t height, const unsigned char *rgba,
                       unsigned char **out_bytes, uint32_t *out_len) {
    fc_bytes res;
    unsigned char ihdr[13];
    CPLUS_NULLABLE unsigned char *raw = NULL;
    CPLUS_NULLABLE unsigned char *trial = NULL;
    CPLUS_NULLABLE unsigned char *z = NULL;
    uint32_t zlen = 0u, rowbytes, rawlen, y;
    const uint32_t bpp = 4u;
    if (out_bytes == (unsigned char **)0 || out_len == (uint32_t *)0)
        return -1;
    *out_bytes = (unsigned char *)0;
    *out_len = 0u;
    if (width == 0u || height == 0u || rgba == (const unsigned char *)0)
        return -1;
    rowbytes = width * 4u;
    if (width > 65536u || height > 65536u || rowbytes / 4u != width)
        return -1;
    rawlen = (rowbytes + 1u) * height;
    if (rawlen / (rowbytes + 1u) != height)
        return -1;
    raw = (unsigned char *)malloc(rawlen);
    if (raw != NULL) {
        for (y = 0u; y < height; y++) {
            const unsigned char *row = rgba + (size_t)y * (size_t)rowbytes;
            const unsigned char *prev = y > 0u ? rgba + (size_t)(y - 1u) * (size_t)rowbytes : (const unsigned char *)0;
            uint32_t scores[5] = {0u, 0u, 0u, 0u, 0u};
            uint32_t i;
            int best = 0, f;
            unsigned char *dst = raw + (size_t)y * (size_t)(rowbytes + 1u);
            for (i = 0u; i < rowbytes; i++) {
                unsigned char a = i >= bpp ? row[i - bpp] : 0u;
                unsigned char b = prev != (const unsigned char *)0 ? prev[i] : 0u;
                unsigned char c = (prev != (const unsigned char *)0 && i >= bpp) ? prev[i - bpp] : 0u;
                unsigned char x = row[i];
                int v;
                int d0, d1, d2, d3, d4;
                d0 = (int)(signed char)x;
                v = (int)x - (int)a; d1 = (int)(signed char)(unsigned char)(v & 0xFF);
                v = (int)x - (int)b; d2 = (int)(signed char)(unsigned char)(v & 0xFF);
                v = (int)x - (((int)a + (int)b) / 2); d3 = (int)(signed char)(unsigned char)(v & 0xFF);
                v = (int)x - (int)fc_paeth(a, b, c); d4 = (int)(signed char)(unsigned char)(v & 0xFF);
                scores[0] += (uint32_t)(d0 < 0 ? -d0 : d0);
                scores[1] += (uint32_t)(d1 < 0 ? -d1 : d1);
                scores[2] += (uint32_t)(d2 < 0 ? -d2 : d2);
                scores[3] += (uint32_t)(d3 < 0 ? -d3 : d3);
                scores[4] += (uint32_t)(d4 < 0 ? -d4 : d4);
            }
            for (f = 1; f < 5; f++) {
                if (scores[f] < scores[best])
                    best = f;
            }
            fc_filter_row(best, row, prev, rowbytes, bpp, dst + 1u);
            dst[0] = (unsigned char)best;
        }
    }
    if (trial != NULL) {
        free(trial);
        trial = NULL;
    }
    if (raw != NULL) {
        CPLUS_NULLABLE unsigned char *stored = NULL;
        uint32_t stored_len = 0u;
        if (fc_zlib_deflate(raw, rawlen, &z, &zlen) != 0)
            z = NULL;
        {
            uint32_t nchunks = (rawlen + 65534u) / 65535u;
            uint32_t want_stored = 6u + rawlen + 5u * nchunks;
            if (rawlen == 0u)
                want_stored = 11u;
            if (z == NULL || want_stored < zlen) {
                if (fc_zlib_stored(raw, rawlen, &stored, &stored_len) != 0)
                    stored = NULL;
            }
        }
        if (stored != NULL) {
            if (z == NULL || stored_len < zlen) {
                if (z != NULL) free(z);
                z = stored;
                zlen = stored_len;
            } else {
                free(stored);
            }
        }
        free(raw);
        raw = NULL;
    }
    if (z == NULL)
        return -1;

    res.d = NULL;
    res.len = 0u;
    res.cap = 0u;
    res.oom = 0;
    fc_bytes_put(&res, FC_PNG_SIG, 8u);
    ihdr[0] = (unsigned char)((width >> 24) & 0xFFu);
    ihdr[1] = (unsigned char)((width >> 16) & 0xFFu);
    ihdr[2] = (unsigned char)((width >> 8) & 0xFFu);
    ihdr[3] = (unsigned char)(width & 0xFFu);
    ihdr[4] = (unsigned char)((height >> 24) & 0xFFu);
    ihdr[5] = (unsigned char)((height >> 16) & 0xFFu);
    ihdr[6] = (unsigned char)((height >> 8) & 0xFFu);
    ihdr[7] = (unsigned char)(height & 0xFFu);
    ihdr[8] = 8u;   /* bit depth */
    ihdr[9] = 6u;   /* colour type: RGBA */
    ihdr[10] = 0u;  /* compression: deflate */
    ihdr[11] = 0u;  /* filter method: adaptive */
    ihdr[12] = 0u;  /* interlace: none */
    fc_png_chunk(&res, "IHDR", ihdr, 13u);
    fc_png_chunk(&res, "IDAT", z, zlen);
    fc_png_chunk(&res, "IEND", (const unsigned char *)0, 0u);
    free(z);
    if (res.oom || res.d == (unsigned char *)0) {
        if (res.d != (unsigned char *)0) free(res.d);
        return -1;
    }
    *out_bytes = res.d;
    *out_len = res.len;
    return 0;
}

int fc_png_encode(const fc_canvas *c, unsigned char **out_bytes, uint32_t *out_len) {
    unsigned char *packed;
    size_t total;
    uint32_t y;
    int rc;
    if (c == (const fc_canvas *)0 || c->pixels == (unsigned char *)0)
        return -1;
    if (c->stride == c->width * 4u) {
        return fc_png_encode_rgba(c->width, c->height, c->pixels, out_bytes, out_len);
    }
    total = (size_t)c->width * (size_t)c->height * 4u;
    packed = (unsigned char *)malloc(total);
    if (packed == (unsigned char *)0)
        return -1;
    for (y = 0u; y < c->height; y++)
        memcpy(packed + (size_t)y * (size_t)c->width * 4u, c->pixels + (size_t)y * (size_t)c->stride,
               (size_t)c->width * 4u);
    rc = fc_png_encode_rgba(c->width, c->height, packed, out_bytes, out_len);
    free(packed);
    return rc;
}

int fc_png_write(const fc_canvas *c, const char *path) {
    CPLUS_NULLABLE unsigned char *bytes = NULL;
    uint32_t len = 0u;
    CPLUS_NULLABLE FILE *f = NULL;
    int rc = -1;
    if (path == (const char *)0)
        return -1;
    if (fc_png_encode(c, &bytes, &len) != 0 || bytes == NULL)
        return -1;
    f = fopen(path, "wb");
    if (f != NULL && bytes != NULL) {
        size_t wrote = fwrite(bytes, 1u, (size_t)len, f);
        int closed = fclose(f);
        if (wrote == (size_t)len && closed == 0)
            rc = 0;
    } else if (f != NULL) {
        fclose(f);
    }
    if (bytes != NULL)
        free(bytes);
    return rc;
}

/* ------------------------------------------------------------------ */
/* selftest                                                           */
/* ------------------------------------------------------------------ */

static int fc_png_check(const char *name, int ok) {
    fprintf(stderr, "fc_png: %-36s %s\n", name, ok ? "ok" : "FAIL");
    return ok ? 0 : 1;
}

int fc_png_selftest(void) {
    int fails = 0;
    const unsigned char *s = (const unsigned char *)"123456789";
    fc_canvas c;
    fc_color red, blue, green;
    fc_rect r;
    CPLUS_NULLABLE unsigned char *bytes = NULL;
    CPLUS_NULLABLE unsigned char *again = NULL;
    uint32_t len = 0u, len2 = 0u;
    fc_png_image img;

    fails += fc_png_check("crc32 known vector", fc_png_crc32(s, 9u) == 0xCBF43926u);
    fails += fc_png_check("crc32 empty", fc_png_crc32(s, 0u) == 0u);

    red.r = 1.0f; red.g = 0.0f; red.b = 0.0f; red.a = 1.0f;
    green.r = 0.0f; green.g = 1.0f; green.b = 0.0f; green.a = 1.0f;
    blue.r = 0.0f; blue.g = 0.0f; blue.b = 1.0f; blue.a = 1.0f;
    fc_canvas_init(&c, 8u, 4u, red);
    r = fc_rect_make(2.0f, 1.0f, 4.0f, 2.0f);
    fc_canvas_fill_rect(&c, &r, green);
    r = fc_rect_make(6.0f, 0.0f, 2.0f, 4.0f);
    fc_canvas_fill_rect(&c, &r, blue);

    fails += fc_png_check("encode ok", fc_png_encode(&c, &bytes, &len) == 0 && bytes != (unsigned char *)0 && len > 32u);
    if (bytes != (unsigned char *)0) {
        fails += fc_png_check("signature", memcmp(bytes, FC_PNG_SIG, 8u) == 0);
        fails += fc_png_check("IHDR chunk", len > 24u && memcmp(bytes + 12u, "IHDR", 4u) == 0 && bytes[16] == 0u && bytes[17] == 0u && bytes[18] == 0u && bytes[19] == 8u && bytes[20] == 0u && bytes[21] == 0u && bytes[22] == 0u && bytes[23] == 4u && bytes[24] == 8u && bytes[25] == 6u && bytes[26] == 0u && bytes[27] == 0u && bytes[28] == 0u);
        fails += fc_png_check("deterministic", fc_png_encode(&c, &again, &len2) == 0 && len2 == len && memcmp(bytes, again, (size_t)len) == 0);
        if (again != (unsigned char *)0) free(again);
    }
    memset(&img, 0, sizeof(img));
    fails += fc_png_check("decode ok", bytes != (unsigned char *)0 && fc_png_decode(bytes, len, &img) == 0);
    if (img.rgba != (unsigned char *)0) {
        fails += fc_png_check("decode dimensions", img.width == 8u && img.height == 4u);
        fails += fc_png_check("decode pixels",
                              img.rgba[(0u * 8u + 0u) * 4u + 0u] == 255u && img.rgba[(0u * 8u + 0u) * 4u + 3u] == 255u &&
                              img.rgba[(1u * 8u + 3u) * 4u + 1u] == 255u && img.rgba[(1u * 8u + 3u) * 4u + 0u] == 0u &&
                              img.rgba[(2u * 8u + 7u) * 4u + 2u] == 255u && img.rgba[(2u * 8u + 7u) * 4u + 1u] == 0u);
        fc_png_image_drop(&img);
    }
    if (bytes != (unsigned char *)0) free(bytes);
    fc_canvas_drop(&c);

    /* tiny 1x1 round trip */
    {
        fc_canvas one;
        fc_color cc;
        cc.r = 0.2f; cc.g = 0.4f; cc.b = 0.6f; cc.a = 0.5f;
        fc_canvas_init(&one, 1u, 1u, cc);
        bytes = NULL;
        len = 0u;
        memset(&img, 0, sizeof(img));
        fails += fc_png_check("1x1 roundtrip", fc_png_encode(&one, &bytes, &len) == 0 && bytes != (unsigned char *)0 && fc_png_decode(bytes, len, &img) == 0 && img.rgba != (unsigned char *)0 && img.rgba[0] >= 50u && img.rgba[0] <= 52u && img.rgba[1] >= 101u && img.rgba[1] <= 103u && img.rgba[2] >= 152u && img.rgba[2] <= 154u && img.rgba[3] >= 127u && img.rgba[3] <= 128u);
        if (bytes != (unsigned char *)0) free(bytes);
        if (img.rgba != (unsigned char *)0) fc_png_image_drop(&img);
        fc_canvas_drop(&one);
    }

    fprintf(stderr, "fc_png: %s (%d failure%s)\n", fails == 0 ? "PASS" : "FAIL", fails, fails == 1 ? "" : "s");
    return fails == 0 ? 0 : 1;
}
