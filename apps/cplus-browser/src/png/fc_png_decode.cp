/* fc_png_decode.cp — from-scratch PNG decoder (W1-1).
 *
 * Own zlib/DEFLATE inflater (stored, fixed and dynamic Huffman blocks),
 * CRC-checked chunk parser, all five scanline filters, Adam7 interlacing and
 * expansion to RGBA8 for colour types 0/2/3/4/6 with bit depths 1/2/4/8/16
 * (tRNS honoured).  No external zlib dependency.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "../include/fc_base.hp"
#include "../include/fc_canvas.hp"
#include "../include/fc_png.hp"
#include "fc_png_ext.hp"

static void *fc_pngdec_mem_alloc(size_t n) { return malloc(n); }
static void *fc_pngdec_mem_calloc(size_t n, size_t size) { return calloc(n, size); }
static void *fc_pngdec_mem_realloc(void *p, size_t n) { return realloc(p, n); }
static void fc_pngdec_mem_free(void *p) { free(p); }

/* ------------------------------------------------------------------ */
/* growable byte sink                                                 */
/* ------------------------------------------------------------------ */

class FCOBuf {
    unsigned char *d;
    uint32_t len;
    uint32_t cap;
    int oom;

    FCOBuf(void) {
        this->d = (unsigned char *)0;
        this->len = 0u;
        this->cap = 0u;
        this->oom = 0;
    }

    void drop(void) {
        if (this->d != (unsigned char *)0)
            fc_pngdec_mem_free(this->d);
        this->d = (unsigned char *)0;
        this->len = 0u;
        this->cap = 0u;
        this->oom = 0;
    }

    int reserve(uint32_t extra) {
        if (this->oom)
            return -1;
        if (this->len + extra > this->cap) {
            uint32_t nc = this->cap == 0u ? 1024u : this->cap;
            unsigned char *nd;
            while (nc < this->len + extra) {
                if (nc > 0x40000000u) {
                    this->oom = 1;
                    return -1;
                }
                nc *= 2u;
            }
            nd = (unsigned char *)fc_pngdec_mem_realloc(this->d, nc);
            if (nd == (unsigned char *)0) {
                this->oom = 1;
                return -1;
            }
            this->d = nd;
            this->cap = nc;
        }
        return 0;
    }

    void byte(int v) {
        if (this->reserve(1u) != 0)
            return;
        this->d[this->len++] = (unsigned char)(v & 0xFF);
    }
};

/* ------------------------------------------------------------------ */
/* zlib inflate                                                       */
/* ------------------------------------------------------------------ */

static const int fc_inf_len_base[29] = {
    3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
    35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
};
static const int fc_inf_len_extra[29] = {
    0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
    3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
};
static const int fc_inf_dist_base[30] = {
    1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
    257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577
};
static const int fc_inf_dist_extra[30] = {
    0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
    7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
};

class FCHuff {
    int count[16];
    int symbol[320];

    FCHuff(void) {
        int i;
        for (i = 0; i < 16; i++) this->count[i] = 0;
        for (i = 0; i < 320; i++) this->symbol[i] = 0;
    }

int build(const unsigned char *lengths, int n) {
    int i, len, left;
    int offs[16];
    for (i = 0; i < n; i++) {
        if (lengths[i] > 15) {
            return -1;
        }
        this->count[lengths[i]]++;
    }
    if (this->count[0] == n)
        return 0;
    left = 1;
    for (len = 1; len <= 15; len++) {
        left <<= 1;
        left -= this->count[len];
        if (left < 0)
            return -1;
    }
    offs[1] = 0;
    for (len = 1; len < 15; len++)
        offs[len + 1] = offs[len] + this->count[len];
    for (i = 0; i < n; i++) {
        if (lengths[i] != 0)
            this->symbol[offs[lengths[i]]++] = i;
    }
    return left;
}
};

class FCInf {
    const unsigned char *in;
    uint32_t inlen;
    uint32_t inpos;
    uint32_t bitbuf;
    int bitcnt;
    FCOBuf out;
    int err;

    FCInf(void) {
        this->in = (const unsigned char *)0;
        this->inlen = 0u;
        this->inpos = 0u;
        this->bitbuf = 0u;
        this->bitcnt = 0;
        this->err = 0;
    }

int bits(int n, uint32_t *out) {
    if (this->err)
        return -1;
    while (this->bitcnt < n) {
        if (this->inpos >= this->inlen) {
            this->err = 1;
            return -1;
        }
        this->bitbuf |= (uint32_t)this->in[this->inpos++] << this->bitcnt;
        this->bitcnt += 8;
    }
    *out = this->bitbuf & ((1u << n) - 1u);
    this->bitbuf >>= n;
    this->bitcnt -= n;
    return 0;
}

int stored(void) {
    uint32_t len, nlen;
    if (this->err)
        return -1;
    this->bitbuf = 0u;
    this->bitcnt = 0;
    if (this->inpos + 4u > this->inlen) {
        this->err = 1;
        return -1;
    }
    len = (uint32_t)this->in[this->inpos] | ((uint32_t)this->in[this->inpos + 1u] << 8);
    nlen = (uint32_t)this->in[this->inpos + 2u] | ((uint32_t)this->in[this->inpos + 3u] << 8);
    this->inpos += 4u;
    if ((len ^ 0xFFFFu) != nlen) {
        this->err = 1;
        return -1;
    }
    if (this->inpos + len > this->inlen) {
        this->err = 1;
        return -1;
    }
    if (this->out.reserve( len) != 0) {
        this->err = 1;
        return -1;
    }
    if (len > 0u)
        memcpy(this->out.d + this->out.len, this->in + this->inpos, len);
    this->out.len += len;
    this->inpos += len;
    return 0;
}

int decode(const FCHuff *h) {
    int code = 0, first = 0, index = 0, len;
    for (len = 1; len <= 15; len++) {
        uint32_t bit = 0u;
        int count;
        if (this->bits(1, &bit) != 0)
            return -1;
        code |= (int)bit;
        count = h->count[len];
        if (code - count < first)
            return h->symbol[index + (code - first)];
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    return -1;
}

int codes(const FCHuff *lit, const FCHuff *dist) {
    for (;;) {
        int sym = this->decode( lit);
        if (sym < 0) {
            this->err = 1;
            return -1;
        }
        if (sym < 256) {
            this->out.byte( (unsigned char)sym);
            if (this->out.oom) {
                this->err = 1;
                return -1;
            }
        } else if (sym == 256) {
            return 0;
        } else {
            int li = sym - 257;
            int len, di, dlen;
            uint32_t extra = 0u;
            if (li >= 29) {
                this->err = 1;
                return -1;
            }
            len = fc_inf_len_base[li];
            if (fc_inf_len_extra[li] > 0) {
                if (this->bits( fc_inf_len_extra[li], &extra) != 0)
                    return -1;
                len += (int)extra;
            }
            di = this->decode( dist);
            if (di < 0 || di >= 30) {
                this->err = 1;
                return -1;
            }
            dlen = fc_inf_dist_base[di];
            if (fc_inf_dist_extra[di] > 0) {
                if (this->bits( fc_inf_dist_extra[di], &extra) != 0)
                    return -1;
                dlen += (int)extra;
            }
            if ((uint32_t)dlen > this->out.len) {
                this->err = 1;
                return -1;
            }
            if (this->out.reserve( (uint32_t)len) != 0) {
                this->err = 1;
                return -1;
            }
            {
                int k;
                for (k = 0; k < len; k++) {
                    unsigned char b = this->out.d[this->out.len - (uint32_t)dlen];
                    this->out.d[this->out.len] = b;
                    this->out.len++;
                }
            }
        }
    }
}

int dynamic(void) {
    static const int order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    uint32_t v = 0u;
    int hlit, hdist, hclen, total, idx, i;
    unsigned char lens[320];
    unsigned char cl[19];
    FCHuff cl_huff;
    FCHuff lit_huff;
    FCHuff dist_huff;
    memset(lens, 0, sizeof(lens));
    memset(cl, 0, sizeof(cl));
    if (this->bits( 5, &v) != 0) return -1;
    hlit = (int)v + 257;
    if (this->bits( 5, &v) != 0) return -1;
    hdist = (int)v + 1;
    if (this->bits( 4, &v) != 0) return -1;
    hclen = (int)v + 4;
    if (hlit > 286 || hdist > 30) {
        this->err = 1;
        return -1;
    }
    for (i = 0; i < hclen; i++) {
        if (this->bits( 3, &v) != 0) return -1;
        cl[order[i]] = (unsigned char)v;
    }
    if (cl_huff.build( cl, 19) < 0) {
        this->err = 1;
        return -1;
    }
    total = hlit + hdist;
    idx = 0;
    while (idx < total) {
        int sym = this->decode( &cl_huff);
        if (sym < 0) {
            this->err = 1;
            return -1;
        }
        if (sym < 16) {
            lens[idx++] = (unsigned char)sym;
        } else {
            int repeat = 0, val = 0;
            uint32_t eb = 0u;
            if (sym == 16) {
                if (idx == 0) {
                    this->err = 1;
                    return -1;
                }
                if (this->bits( 2, &eb) != 0) return -1;
                repeat = 3 + (int)eb;
                val = lens[idx - 1];
            } else if (sym == 17) {
                if (this->bits( 3, &eb) != 0) return -1;
                repeat = 3 + (int)eb;
                val = 0;
            } else {
                if (this->bits( 7, &eb) != 0) return -1;
                repeat = 11 + (int)eb;
                val = 0;
            }
            if (idx + repeat > total) {
                this->err = 1;
                return -1;
            }
            while (repeat-- > 0)
                lens[idx++] = (unsigned char)val;
        }
    }
    if (lens[256] == 0) {
        this->err = 1;
        return -1;
    }
    if (lit_huff.build( lens, hlit) < 0) {
        this->err = 1;
        return -1;
    }
    if (dist_huff.build( lens + hlit, hdist) < 0) {
        this->err = 1;
        return -1;
    }
    return this->codes( &lit_huff, &dist_huff);
}

int fixed(void) {
    unsigned char lens[288];
    unsigned char dlens[32];
    FCHuff lit_huff;
    FCHuff dist_huff;
    int i;
    for (i = 0; i < 144; i++) lens[i] = 8u;
    for (i = 144; i < 256; i++) lens[i] = 9u;
    for (i = 256; i < 280; i++) lens[i] = 7u;
    for (i = 280; i < 288; i++) lens[i] = 8u;
    for (i = 0; i < 32; i++) dlens[i] = 5u;
    if (lit_huff.build( lens, 288) < 0) {
        this->err = 1;
        return -1;
    }
    if (dist_huff.build( dlens, 32) < 0) {
        this->err = 1;
        return -1;
    }
    return this->codes( &lit_huff, &dist_huff);
}
};

/* Inflate a zlib stream into out (malloc'd, caller frees). Returns 0 ok. */
static int fc_zlib_inflate(const unsigned char *src, uint32_t len, unsigned char **out, uint32_t *out_len) {
    FCInf s;
    uint32_t cmf = 0u, flg = 0u, final = 0u, type = 0u;
    s.in = src;
    s.inlen = len;
    *out = (unsigned char *)0;
    *out_len = 0u;
    if (s.bits( 8, &cmf) != 0 || s.bits( 8, &flg) != 0)
        goto fail;
    if ((cmf & 0x0Fu) != 8u || ((cmf * 256u + flg) % 31u) != 0u || (flg & 0x20u) != 0u)
        goto fail;
    do {
        if (s.bits( 1, &final) != 0 || s.bits( 2, &type) != 0)
            goto fail;
        if (type == 0u) {
            if (s.stored() != 0)
                goto fail;
        } else if (type == 1u) {
            if (s.fixed() != 0)
                goto fail;
        } else if (type == 2u) {
            if (s.dynamic() != 0)
                goto fail;
        } else {
            goto fail;
        }
    } while (final == 0u);
    /* Byte-align, then verify Adler-32. */
    s.bitbuf = 0u;
    s.bitcnt = 0;
    if (s.inpos + 4u > s.inlen)
        goto fail;
    {
        uint32_t want = ((uint32_t)s.in[s.inpos] << 24) | ((uint32_t)s.in[s.inpos + 1u] << 16) |
                        ((uint32_t)s.in[s.inpos + 2u] << 8) | (uint32_t)s.in[s.inpos + 3u];
        uint32_t a = 1u, b = 0u, i;
        for (i = 0u; i < s.out.len; i++) {
            a += (uint32_t)s.out.d[i];
            if (a >= 65521u) a -= 65521u;
            b += a;
            if (b >= 65521u) b -= 65521u;
        }
        if (((b << 16) | a) != want)
            goto fail;
    }
    if (s.out.oom || (s.out.len > 0u && s.out.d == (unsigned char *)0))
        goto fail;
    *out = s.out.d;
    *out_len = s.out.len;
    return 0;
fail:
    s.out.drop();
    return -1;
}

/* ------------------------------------------------------------------ */
/* PNG parsing                                                        */
/* ------------------------------------------------------------------ */

static uint32_t fc_be32(const unsigned char *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static uint32_t fc_be32_off(const unsigned char *p, uint32_t off) {
    return ((uint32_t)p[off] << 24) | ((uint32_t)p[off + 1u] << 16) |
           ((uint32_t)p[off + 2u] << 8) | (uint32_t)p[off + 3u];
}

static uint32_t fc_crc_indexed(const unsigned char *b, uint32_t off, uint32_t len) {
    uint32_t c = 0xFFFFFFFFu;
    uint32_t i;
    int k;
    for (i = 0u; i < len; i++) {
        c ^= (uint32_t)b[off + i];
        for (k = 0; k < 8; k++) {
            if (c & 1u)
                c = 0xEDB88320u ^ (c >> 1);
            else
                c >>= 1;
        }
    }
    return c ^ 0xFFFFFFFFu;
}

static int fc_tag_is(const unsigned char *b, uint32_t off, const char *tag) {
    return b[off] == (unsigned char)tag[0] && b[off + 1u] == (unsigned char)tag[1] &&
           b[off + 2u] == (unsigned char)tag[2] && b[off + 3u] == (unsigned char)tag[3];
}

typedef struct fc_png_info {
    uint32_t width;
    uint32_t height;
    int depth;
    int ctype;
    int channels;
    int interlace;
    unsigned char palette[256 * 4];
    int palette_count;
    int has_palette;
    int trns_alpha[256];
    int has_trns_alpha;
    uint32_t trns_gray;
    uint32_t trns_r, trns_g, trns_b;
    int has_trns_color;
} fc_png_info;

static unsigned char fc_paeth_decode(unsigned char a, unsigned char b, unsigned char c) {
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

/* Unfilter one (sub-)image and return the raw filtered-data bytes. */
static CPLUS_NULLABLE unsigned char *fc_unfilter(const unsigned char *raw, uint32_t raw_len,
                                  uint32_t pw, uint32_t ph, uint32_t rowbytes, int bpp,
                                  uint32_t *consumed) {
    unsigned char *out;
    uint32_t y, pos = 0u;
    if (pw == 0u || ph == 0u) {
        *consumed = 0u;
        return (unsigned char *)0;
    }
    if ((size_t)ph * (size_t)(rowbytes + 1u) > (size_t)raw_len) {
        /* truncated */
        return (unsigned char *)0;
    }
    out = (unsigned char *)malloc((size_t)ph * (size_t)rowbytes);
    if (out == (unsigned char *)0)
        return (unsigned char *)0;
    for (y = 0u; y < ph; y++) {
        unsigned char filter = raw[pos];
        const unsigned char *src = raw + pos + 1u;
        unsigned char *dst = out + (size_t)y * (size_t)rowbytes;
        const unsigned char *prev = y > 0u ? out + (size_t)(y - 1u) * (size_t)rowbytes : (const unsigned char *)0;
        uint32_t i;
        if (filter > 4u) {
            free(out);
            return (unsigned char *)0;
        }
        for (i = 0u; i < rowbytes; i++) {
            unsigned char a = i >= (uint32_t)bpp ? dst[i - (uint32_t)bpp] : 0u;
            unsigned char b = prev != (const unsigned char *)0 ? prev[i] : 0u;
            unsigned char c = (prev != (const unsigned char *)0 && i >= (uint32_t)bpp) ? prev[i - (uint32_t)bpp] : 0u;
            unsigned char v = src[i];
            if (filter == 1u)
                v = (unsigned char)(((int)v + (int)a) & 0xFF);
            else if (filter == 2u)
                v = (unsigned char)(((int)v + (int)b) & 0xFF);
            else if (filter == 3u) {
                unsigned char bavg = (unsigned char)((((int)a + (int)b) / 2) & 0xFF);
                v = (unsigned char)(((int)v + (int)bavg) & 0xFF);
            }
            else if (filter == 4u)
                v = (unsigned char)(((int)v + (int)fc_paeth_decode(a, b, c)) & 0xFF);
            dst[i] = v;
        }
        pos += rowbytes + 1u;
    }
    *consumed = pos;
    return out;
}

static unsigned fc_sample_bits(const unsigned char *row, uint32_t *bitpos, int bits) {
    uint32_t byte_index = (*bitpos) >> 3;
    uint32_t bit_off = (*bitpos) & 7u;
    uint32_t byte_val = (uint32_t)row[byte_index];
    uint32_t shifted = byte_val >> (8u - (uint32_t)bits - bit_off);
    unsigned mask = (1u << bits) - 1u;
    *bitpos += (uint32_t)bits;
    return (unsigned)(shifted & mask);
}

static unsigned fc_scale_sample(unsigned v, int depth) {
    unsigned maxv;
    if (depth >= 8)
        return v;
    maxv = (1u << depth) - 1u;
    return (v * 255u + maxv / 2u) / maxv;
}

/* Expand one unfiltered row of pw pixels into RGBA8. */
static int fc_expand_row(const fc_png_info *info, const unsigned char *row, uint32_t pw,
                         unsigned char *dst) {
    uint32_t x;
    int depth = info->depth;
    int ctype = info->ctype;
    if (depth < 8) {
        uint32_t bitpos = 0u;
        for (x = 0u; x < pw; x++) {
            unsigned v = fc_sample_bits(row, &bitpos, depth);
            unsigned char *o = dst + (size_t)x * 4u;
            if (ctype == 3) {
                if ((int)v < info->palette_count) {
                    o[0] = info->palette[v * 4u + 0u];
                    o[1] = info->palette[v * 4u + 1u];
                    o[2] = info->palette[v * 4u + 2u];
                    if (info->has_trns_alpha)
                        o[3] = (unsigned char)info->trns_alpha[v];
                    else
                        o[3] = 255u;
                } else {
                    o[0] = 0u; o[1] = 0u; o[2] = 0u; o[3] = 0u;
                }
            } else {
                unsigned g = fc_scale_sample(v, depth);
                int alpha = 255;
                if (info->has_trns_color && (unsigned)info->trns_gray == v)
                    alpha = 0;
                o[0] = (unsigned char)g;
                o[1] = (unsigned char)g;
                o[2] = (unsigned char)g;
                o[3] = (unsigned char)alpha;
            }
        }
        return 0;
    }
    if (depth == 8) {
        for (x = 0u; x < pw; x++) {
            const unsigned char *s = row + (size_t)x * (size_t)info->channels;
            unsigned char *o = dst + (size_t)x * 4u;
            if (ctype == 0) {
                unsigned char g = s[0];
                int alpha = (info->has_trns_color && info->trns_gray == (uint32_t)g) ? 0 : 255;
                o[0] = g; o[1] = g; o[2] = g; o[3] = (unsigned char)alpha;
            } else if (ctype == 2) {
                int alpha = 255;
                if (info->has_trns_color && info->trns_r == (uint32_t)s[0] && info->trns_g == (uint32_t)s[1] && info->trns_b == (uint32_t)s[2])
                    alpha = 0;
                o[0] = s[0]; o[1] = s[1]; o[2] = s[2]; o[3] = (unsigned char)alpha;
            } else if (ctype == 3) {
                unsigned idx = s[0];
                if ((int)idx < info->palette_count) {
                    o[0] = info->palette[idx * 4u + 0u];
                    o[1] = info->palette[idx * 4u + 1u];
                    o[2] = info->palette[idx * 4u + 2u];
                    if (info->has_trns_alpha)
                        o[3] = (unsigned char)info->trns_alpha[idx];
                    else
                        o[3] = 255u;
                } else {
                    o[0] = 0u; o[1] = 0u; o[2] = 0u; o[3] = 0u;
                }
            } else if (ctype == 4) {
                o[0] = s[0]; o[1] = s[0]; o[2] = s[0]; o[3] = s[1];
            } else {
                o[0] = s[0]; o[1] = s[1]; o[2] = s[2]; o[3] = s[3];
            }
        }
        return 0;
    }
    /* depth == 16: take the high byte of every sample. */
    for (x = 0u; x < pw; x++) {
        const unsigned char *s = row + (size_t)x * (size_t)info->channels * 2u;
        unsigned char *o = dst + (size_t)x * 4u;
        if (ctype == 0) {
            unsigned char g = s[0];
            int alpha = 255;
            if (info->has_trns_color) {
                unsigned full = ((unsigned)s[0] << 8) | s[1];
                if (full == info->trns_gray) alpha = 0;
            }
            o[0] = g; o[1] = g; o[2] = g; o[3] = (unsigned char)alpha;
        } else if (ctype == 2) {
            int alpha = 255;
            if (info->has_trns_color) {
                unsigned r = ((unsigned)s[0] << 8) | s[1];
                unsigned g = ((unsigned)s[2] << 8) | s[3];
                unsigned b = ((unsigned)s[4] << 8) | s[5];
                if (r == info->trns_r && g == info->trns_g && b == info->trns_b) alpha = 0;
            }
            o[0] = s[0]; o[1] = s[2]; o[2] = s[4]; o[3] = (unsigned char)alpha;
        } else if (ctype == 4) {
            o[0] = s[0]; o[1] = s[0]; o[2] = s[0]; o[3] = s[2];
        } else {
            o[0] = s[0]; o[1] = s[2]; o[2] = s[4]; o[3] = s[6];
        }
    }
    return 0;
}

static int fc_valid_depth(int ctype, int depth) {
    if (ctype == 0) return depth == 1 || depth == 2 || depth == 4 || depth == 8 || depth == 16;
    if (ctype == 2) return depth == 8 || depth == 16;
    if (ctype == 3) return depth == 1 || depth == 2 || depth == 4 || depth == 8;
    if (ctype == 4) return depth == 8 || depth == 16;
    if (ctype == 6) return depth == 8 || depth == 16;
    return 0;
}

static int fc_decode_pass(const fc_png_info *info, const unsigned char *raw, uint32_t raw_len,
                          uint32_t *consumed, unsigned char *rgba, uint32_t xoff, uint32_t yoff,
                          uint32_t xstep, uint32_t ystep) {
    uint32_t pw, ph, rowbytes;
    int bpp;
    unsigned char *rows, *line;
    uint32_t y, x;
    if (info->width <= xoff || info->height <= yoff) {
        *consumed = 0u;
        return 0;
    }
    pw = (info->width - xoff + xstep - 1u) / xstep;
    ph = (info->height - yoff + ystep - 1u) / ystep;
    rowbytes = (pw * (uint32_t)info->channels * (uint32_t)info->depth + 7u) / 8u;
    bpp = (info->channels * info->depth + 7) / 8;
    if (bpp < 1) bpp = 1;
    rows = fc_unfilter(raw, raw_len, pw, ph, rowbytes, bpp, consumed);
    if (rows == (unsigned char *)0)
        return -1;
    line = (unsigned char *)malloc((size_t)pw * 4u);
    if (line == (unsigned char *)0) {
        free(rows);
        return -1;
    }
    for (y = 0u; y < ph; y++) {
        fc_expand_row(info, rows + (size_t)y * (size_t)rowbytes, pw, line);
        for (x = 0u; x < pw; x++) {
            uint32_t dx = xoff + x * xstep;
            uint32_t dy = yoff + y * ystep;
            memcpy(rgba + ((size_t)dy * (size_t)info->width + (size_t)dx) * 4u, line + (size_t)x * 4u, 4u);
        }
    }
    free(line);
    free(rows);
    return 0;
}

int fc_png_decode(const unsigned char *bytes, uint32_t len, fc_png_image *out) {
    static const unsigned char sig[8] = {137u, 80u, 78u, 71u, 13u, 10u, 26u, 10u};
    static const uint32_t adam7_xoff[7] = {0u, 4u, 0u, 2u, 0u, 1u, 0u};
    static const uint32_t adam7_yoff[7] = {0u, 0u, 4u, 0u, 2u, 0u, 1u};
    static const uint32_t adam7_xstep[7] = {8u, 8u, 4u, 4u, 2u, 2u, 1u};
    static const uint32_t adam7_ystep[7] = {8u, 8u, 8u, 4u, 4u, 2u, 2u};
    fc_png_info info;
    CPLUS_NULLABLE unsigned char *idat = NULL;
    uint32_t idat_len = 0u, idat_cap = 0u;
    CPLUS_NULLABLE unsigned char *raw = NULL;
    uint32_t raw_len = 0u;
    CPLUS_NULLABLE unsigned char *rgba = NULL;
    uint32_t pos = 8u, i = 0u;
    int have_ihdr = 0, have_iend = 0, rc = -1;
    if (out == (fc_png_image *)0)
        return -1;
    out->width = 0u;
    out->height = 0u;
    out->rgba = (unsigned char *)0;
    if (bytes == (const unsigned char *)0 || len < 8u || memcmp(bytes, sig, 8u) != 0)
        return -1;
    memset(&info, 0, sizeof(info));
    while (pos + 12u <= len) {
        uint32_t clen = fc_be32_off(bytes, pos);
        uint32_t type_off = pos + 4u;
        uint32_t data_off = pos + 8u;
        uint32_t crc_got, crc_want;
        if (clen > len - pos - 12u)
            goto done;
        crc_got = fc_be32_off(bytes, data_off + clen);
        crc_want = fc_crc_indexed(bytes, type_off, clen + 4u);
        if (crc_got != crc_want)
            goto done;
        if (fc_tag_is(bytes, type_off, "IHDR")) {
            if (clen != 13u || have_ihdr)
                goto done;
            info.width = fc_be32_off(bytes, data_off);
            info.height = fc_be32_off(bytes, data_off + 4u);
            info.depth = (int)bytes[data_off + 8u];
            info.ctype = (int)bytes[data_off + 9u];
            info.interlace = (int)bytes[data_off + 12u];
            if (info.width == 0u || info.height == 0u || info.width > 65536u || info.height > 65536u)
                goto done;
            if (bytes[data_off + 10u] != 0u || bytes[data_off + 11u] != 0u || (info.interlace != 0 && info.interlace != 1))
                goto done;
            if (!fc_valid_depth(info.ctype, info.depth))
                goto done;
            info.channels = info.ctype == 0 ? 1 : info.ctype == 2 ? 3 : info.ctype == 3 ? 1 : info.ctype == 4 ? 2 : 4;
            have_ihdr = 1;
        } else if (fc_tag_is(bytes, type_off, "PLTE")) {
            uint32_t n, i;
            if (!have_ihdr || clen % 3u != 0u || clen / 3u > 256u)
                goto done;
            n = clen / 3u;
            for (i = 0u; i < n; i++) {
                info.palette[i * 4u + 0u] = bytes[data_off + i * 3u + 0u];
                info.palette[i * 4u + 1u] = bytes[data_off + i * 3u + 1u];
                info.palette[i * 4u + 2u] = bytes[data_off + i * 3u + 2u];
                info.palette[i * 4u + 3u] = 255u;
            }
            info.palette_count = (int)n;
            info.has_palette = 1;
        } else if (fc_tag_is(bytes, type_off, "tRNS")) {
            uint32_t i;
            if (!have_ihdr)
                goto done;
            if (info.ctype == 3) {
                if (clen > 256u)
                    goto done;
                for (i = 0u; i < clen; i++)
                    info.trns_alpha[i] = (int)bytes[data_off + i];
                info.has_trns_alpha = 1;
            } else if (info.ctype == 0) {
                if (clen != 2u)
                    goto done;
                info.trns_gray = ((uint32_t)bytes[data_off] << 8) | (uint32_t)bytes[data_off + 1u];
                info.has_trns_color = 1;
            } else if (info.ctype == 2) {
                if (clen != 6u)
                    goto done;
                info.trns_r = ((uint32_t)bytes[data_off] << 8) | (uint32_t)bytes[data_off + 1u];
                info.trns_g = ((uint32_t)bytes[data_off + 2u] << 8) | (uint32_t)bytes[data_off + 3u];
                info.trns_b = ((uint32_t)bytes[data_off + 4u] << 8) | (uint32_t)bytes[data_off + 5u];
                info.has_trns_color = 1;
            }
        } else if (fc_tag_is(bytes, type_off, "IDAT")) {
            if (!have_ihdr)
                goto done;
            if (idat_len + clen > idat_cap) {
                uint32_t nc = idat_cap == 0u ? 4096u : idat_cap;
                unsigned char *nd;
                while (nc < idat_len + clen)
                    nc *= 2u;
                nd = (unsigned char *)realloc(idat, nc);
                if (nd == (unsigned char *)0)
                    goto done;
                idat = nd;
                idat_cap = nc;
            }
            if (idat != NULL) {
                for (i = 0u; i < clen; i++)
                    idat[idat_len + i] = bytes[data_off + i];
                idat_len += clen;
            }
        } else if (fc_tag_is(bytes, type_off, "IEND")) {
            have_iend = 1;
            pos += 12u + clen;
            break;
        }
        pos += 12u + clen;
    }
    if (!have_ihdr || !have_iend || idat_len == 0u)
        goto done;
    if (info.ctype == 3 && !info.has_palette)
        goto done;
    if (fc_zlib_inflate(idat, idat_len, &raw, &raw_len) != 0)
        goto done;
    if ((size_t)info.width * (size_t)info.height > (size_t)0x10000000u)
        goto done;
    rgba = (unsigned char *)malloc((size_t)info.width * (size_t)info.height * 4u);
    if (rgba == (unsigned char *)0)
        goto done;
    memset(rgba, 0, (size_t)info.width * (size_t)info.height * 4u);
    {
        uint32_t off = 0u;
        if (info.interlace == 0) {
            uint32_t used = 0u;
            if (fc_decode_pass(&info, raw + off, raw_len - off, &used, rgba, 0u, 0u, 1u, 1u) != 0)
                goto done;
        } else {
            int pass;
            for (pass = 0; pass < 7; pass++) {
                uint32_t used = 0u;
                if (fc_decode_pass(&info, raw + off, raw_len - off, &used, rgba,
                                   adam7_xoff[pass], adam7_yoff[pass], adam7_xstep[pass], adam7_ystep[pass]) != 0)
                    goto done;
                off += used;
                if (off > raw_len)
                    goto done;
            }
        }
    }
    out->width = info.width;
    out->height = info.height;
    out->rgba = rgba;
    rgba = NULL;
    rc = 0;
done:
    if (idat != (unsigned char *)0) free(idat);
    if (raw != (unsigned char *)0) free(raw);
    if (rgba != (unsigned char *)0) free(rgba);
    return rc;
}

void fc_png_image_drop(fc_png_image *img) {
    if (img == (fc_png_image *)0)
        return;
    if (img->rgba != (unsigned char *)0)
        free(img->rgba);
    img->rgba = (unsigned char *)0;
    img->width = 0u;
    img->height = 0u;
}

int fc_png_decode_canvas(const unsigned char *bytes, uint32_t len, fc_canvas *out) {
    fc_png_image img;
    fc_color bg;
    if (out == (fc_canvas *)0)
        return -1;
    if (fc_png_decode(bytes, len, &img) != 0)
        return -1;
    bg.r = 0.0f; bg.g = 0.0f; bg.b = 0.0f; bg.a = 0.0f;
    if (fc_canvas_init(out, img.width, img.height, bg) != 0) {
        fc_png_image_drop(&img);
        return -1;
    }
    memcpy(out->pixels, img.rgba, (size_t)img.width * (size_t)img.height * 4u);
    fc_png_image_drop(&img);
    return 0;
}

int fc_png_read_file(const char *path, fc_png_image *out) {
    CPLUS_NULLABLE FILE *f = NULL;
    CPLUS_NULLABLE unsigned char *buf = NULL;
    long size = -1;
    int rc = -1;
    size_t got = 0u;
    if (path == (const char *)0 || out == (fc_png_image *)0)
        return -1;
    out->width = 0u;
    out->height = 0u;
    out->rgba = (unsigned char *)0;
    f = fopen(path, "rb");
    if (f != NULL) {
        if (fseek(f, 0, SEEK_END) == 0) {
            size = ftell(f);
            if (size > 0 && fseek(f, 0, SEEK_SET) == 0) {
                buf = (unsigned char *)malloc((size_t)size);
                if (buf != NULL)
                    got = fread(buf, 1u, (size_t)size, f);
            }
        }
        fclose(f);
    }
    if (buf != NULL && size > 0 && got == (size_t)size)
        rc = fc_png_decode(buf, (uint32_t)size, out);
    if (buf != NULL)
        free(buf);
    return rc;
}
