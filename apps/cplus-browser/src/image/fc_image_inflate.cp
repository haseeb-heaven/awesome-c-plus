/* fc_image_inflate.cp — RFC 1951 DEFLATE decoder + RFC 1950 zlib wrapper.
 *
 * Used by the PNG decoder (IDAT zlib stream).  Bit-at-a-time canonical
 * Huffman decoding (puff-style), stored / fixed / dynamic blocks, and an
 * Adler-32 check on the zlib trailer.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "../include/fc_image.hp"
#include "fc_image_internal.h"

/* ------------------------------------------------------------------ */
/* growable byte buffer                                               */
/* ------------------------------------------------------------------ */

int fc_buf_reserve(fc_buf *b, uint32_t extra) {
    if (b == (fc_buf *)0)
        return -1;
    if (extra > 0xFFFFFFFFu - b->len)
        return -1;
    if (b->len + extra > b->cap) {
        uint32_t need = b->len + extra;
        uint32_t ncap = b->cap == 0u ? 1024u : b->cap;
        unsigned char *grown;
        while (ncap < need) {
            if (ncap > 0x7FFFFFFFu) {
                ncap = need;
                break;
            }
            ncap *= 2u;
        }
        grown = (unsigned char *)realloc(b->data, ncap);
        if (grown == (unsigned char *)0)
            return -1;
        b->data = grown;
        b->cap = ncap;
    }
    return 0;
}

int fc_buf_append(fc_buf *b, const unsigned char *src, uint32_t n) {
    if (n == 0u)
        return 0;
    if (fc_buf_reserve(b, n) != 0)
        return -1;
    memcpy(b->data + b->len, src, n);
    b->len += n;
    return 0;
}

int fc_buf_byte(fc_buf *b, unsigned char v) {
    if (fc_buf_reserve(b, 1u) != 0)
        return -1;
    b->data[b->len++] = v;
    return 0;
}

void fc_buf_free(fc_buf *b) {
    if (b == (fc_buf *)0)
        return;
    if (b->data != (unsigned char *)0)
        free(b->data);
    b->data = (unsigned char *)0;
    b->len = 0u;
    b->cap = 0u;
}

/* ------------------------------------------------------------------ */
/* bit reader                                                         */
/* ------------------------------------------------------------------ */

class FIBits {
    const unsigned char *src;
    uint32_t len;
    uint32_t pos;
    uint32_t bitbuf;
    int bitcnt;
    int overrun;

    FIBits(void) {
        this->src = (const unsigned char *)0;
        this->len = 0u;
        this->pos = 0u;
        this->bitbuf = 0u;
        this->bitcnt = 0;
        this->overrun = 0;
    }

    void init(const unsigned char *src, uint32_t len) {
        this->src = src;
        this->len = len;
        this->pos = 0u;
        this->bitbuf = 0u;
        this->bitcnt = 0;
        this->overrun = 0;
    }

    int need(int n) {
        while (this->bitcnt < n) {
            if (this->pos >= this->len) {
                this->overrun = 1;
                return -1;
            }
            this->bitbuf |= ((uint32_t)this->src[this->pos++]) << this->bitcnt;
            this->bitcnt += 8;
        }
        return 0;
    }

    uint32_t get(int n) {
        uint32_t v;
        if (n <= 0)
            return 0u;
        if (this->need(n) != 0)
            return 0u;
        v = this->bitbuf & ((1u << n) - 1u);
        this->bitbuf >>= n;
        this->bitcnt -= n;
        return v;
    }
};

/* ------------------------------------------------------------------ */
/* canonical Huffman tables                                           */
/* ------------------------------------------------------------------ */

#define FC_HUFF_MAXBITS 15
#define FC_HUFF_MAXSYMS 288

class FIHuff {
    int count[FC_HUFF_MAXBITS + 1];
    int symbol[FC_HUFF_MAXSYMS];

    FIHuff(void) {
        int i;
        for (i = 0; i <= FC_HUFF_MAXBITS; i++) this->count[i] = 0;
        for (i = 0; i < FC_HUFF_MAXSYMS; i++) this->symbol[i] = 0;
    }

int build(const int *lengths, int nsyms) {
    int offs[FC_HUFF_MAXBITS + 1];
    int len, sym, left;
    for (len = 0; len <= FC_HUFF_MAXBITS; len++)
        this->count[len] = 0;
    for (sym = 0; sym < nsyms; sym++) {
        if (lengths[sym] < 0 || lengths[sym] > FC_HUFF_MAXBITS)
            return -1;
        this->count[lengths[sym]]++;
    }
    /* Reject over-subscribed or incomplete codes (an empty code is allowed). */
    left = 1;
    for (len = 1; len <= FC_HUFF_MAXBITS; len++) {
        left <<= 1;
        left -= this->count[len];
        if (left < 0)
            return -1;
    }
    offs[1] = 0;
    for (len = 1; len < FC_HUFF_MAXBITS; len++)
        offs[len + 1] = offs[len] + this->count[len];
    for (sym = 0; sym < nsyms; sym++) {
        if (lengths[sym] != 0) {
            int idx = offs[lengths[sym]]++;
            if (idx < 0 || idx >= FC_HUFF_MAXSYMS)
                return -1;
            this->symbol[idx] = sym;
        }
    }
    return 0;
}
};

static int fc_huff_decode(FIBits *b, const FIHuff *h) {
    int code = 0;
    int first = 0;
    int index = 0;
    int len;
    for (len = 1; len <= FC_HUFF_MAXBITS; len++) {
        int count;
        code |= (int)b->get( 1);
        if (b->overrun)
            return -1;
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

/* ------------------------------------------------------------------ */
/* literal / distance tables                                          */
/* ------------------------------------------------------------------ */

static const uint16_t fc_len_base[29] = {
    3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
    35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
};
static const unsigned char fc_len_extra[29] = {
    0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
    3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
};
static const uint16_t fc_dist_base[30] = {
    1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
    257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193,
    12289, 16385, 24577
};
static const unsigned char fc_dist_extra[30] = {
    0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
    7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
};

static int fc_inflate_codes(FIBits *b, const FIHuff *lencode, const FIHuff *distcode, fc_buf *out) {
    for (;;) {
        int sym = fc_huff_decode(b, lencode);
        if (sym < 0)
            return -1;
        if (sym < 256) {
            if (fc_buf_byte(out, (unsigned char)sym) != 0)
                return -1;
        } else if (sym == 256) {
            return 0;
        } else {
            int li = sym - 257;
            uint32_t length, dist, i;
            int dsym;
            if (li >= 29)
                return -1;
            length = (uint32_t)fc_len_base[li] + b->get( (int)fc_len_extra[li]);
            dsym = fc_huff_decode(b, distcode);
            if (dsym < 0 || dsym >= 30)
                return -1;
            dist = (uint32_t)fc_dist_base[dsym] + b->get( (int)fc_dist_extra[dsym]);
            if (b->overrun || dist == 0u || dist > out->len)
                return -1;
            if (fc_buf_reserve(out, length) != 0)
                return -1;
            for (i = 0; i < length; i++) {
                unsigned char v = out->data[out->len - dist];
                out->data[out->len++] = v;
            }
        }
    }
}

static int fc_inflate_fixed(FIBits *b, fc_buf *out) {
    FIHuff lencode;
    FIHuff distcode;
    int lengths[288];
    int i;
    for (i = 0; i < 144; i++) lengths[i] = 8;
    for (i = 144; i < 256; i++) lengths[i] = 9;
    for (i = 256; i < 280; i++) lengths[i] = 7;
    for (i = 280; i < 288; i++) lengths[i] = 8;
    if (lencode.build( lengths, 288) != 0)
        return -1;
    for (i = 0; i < 30; i++) lengths[i] = 5;
    if (distcode.build( lengths, 30) != 0)
        return -1;
    return fc_inflate_codes(b, &lencode, &distcode, out);
}

static int fc_inflate_dynamic(FIBits *b, fc_buf *out) {
    static const int order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    FIHuff lencode;
    FIHuff distcode;
    int lengths[320];
    int nlen, ndist, ncode, index, i;
    nlen = (int)b->get( 5) + 257;
    ndist = (int)b->get( 5) + 1;
    ncode = (int)b->get( 4) + 4;
    if (b->overrun || nlen > 286 || ndist > 30)
        return -1;
    for (i = 0; i < 19; i++)
        lengths[i] = 0;
    for (i = 0; i < ncode; i++)
        lengths[order[i]] = (int)b->get( 3);
    if (b->overrun)
        return -1;
    if (lencode.build( lengths, 19) != 0)
        return -1;
    index = 0;
    while (index < nlen + ndist) {
        int sym = fc_huff_decode(b, &lencode);
        int rep, val;
        if (sym < 0)
            return -1;
        if (sym < 16) {
            lengths[index++] = sym;
        } else {
            if (sym == 16) {
                if (index == 0)
                    return -1;
                val = lengths[index - 1];
                rep = 3 + (int)b->get( 2);
            } else if (sym == 17) {
                val = 0;
                rep = 3 + (int)b->get( 3);
            } else {
                val = 0;
                rep = 11 + (int)b->get( 7);
            }
            if (b->overrun)
                return -1;
            while (rep-- > 0 && index < nlen + ndist)
                lengths[index++] = val;
        }
    }
    if (lengths[256] == 0)
        return -1;
    if (lencode.build( lengths, nlen) != 0)
        return -1;
    if (distcode.build( lengths + nlen, ndist) != 0)
        return -1;
    return fc_inflate_codes(b, &lencode, &distcode, out);
}

static int fc_inflate_raw(const unsigned char *src, uint32_t len, fc_buf *out) {
    FIBits b;
    int last = 0;
    b.init( src, len);
    while (!last) {
        int type;
        last = (int)b.get( 1);
        type = (int)b.get( 2);
        if (b.overrun)
            return -1;
        if (type == 0) {
            uint32_t blen, nlen;
            b.bitbuf = 0u;
            b.bitcnt = 0;
            if (b.pos + 4u > b.len)
                return -1;
            blen = (uint32_t)b.src[b.pos] | ((uint32_t)b.src[b.pos + 1] << 8);
            nlen = (uint32_t)b.src[b.pos + 2] | ((uint32_t)b.src[b.pos + 3] << 8);
            b.pos += 4u;
            if ((blen ^ 0xFFFFu) != nlen)
                return -1;
            if (b.pos + blen > b.len)
                return -1;
            if (fc_buf_append(out, b.src + b.pos, blen) != 0)
                return -1;
            b.pos += blen;
        } else if (type == 1) {
            if (fc_inflate_fixed(&b, out) != 0)
                return -1;
        } else if (type == 2) {
            if (fc_inflate_dynamic(&b, out) != 0)
                return -1;
        } else {
            return -1;
        }
        if (b.overrun)
            return -1;
    }
    return 0;
}

static uint32_t fc_adler32(const unsigned char *data, uint32_t len) {
    uint32_t a = 1u, b = 0u;
    uint32_t i;
    for (i = 0; i < len; i++) {
        a = (a + data[i]) % 65521u;
        b = (b + a) % 65521u;
    }
    return (b << 16) | a;
}

int fc_inflate_zlib(const unsigned char *src, uint32_t len, unsigned char **out, uint32_t *out_len) {
    uint32_t cmf, flg, hdr = 2u;
    fc_buf b;
    uint32_t expected, actual;
    if (src == (const unsigned char *)0 || out == (unsigned char **)0 || out_len == (uint32_t *)0)
        return -1;
    if (len < 6u)
        return -1;
    cmf = src[0];
    flg = src[1];
    if ((cmf & 0x0Fu) != 8u || (cmf >> 4) > 7u)
        return -1;
    if (((cmf * 256u) + flg) % 31u != 0u)
        return -1;
    if ((flg & 0x20u) != 0u)
        hdr += 4u;
    if (len < hdr + 4u)
        return -1;
    memset(&b, 0, sizeof(b));
    if (fc_inflate_raw(src + hdr, len - hdr - 4u, &b) != 0) {
        fc_buf_free(&b);
        return -1;
    }
    expected = ((uint32_t)src[len - 4u] << 24) | ((uint32_t)src[len - 3u] << 16) |
               ((uint32_t)src[len - 2u] << 8) | (uint32_t)src[len - 1u];
    actual = fc_adler32(b.data, b.len);
    if (expected != actual) {
        fc_buf_free(&b);
        return -1;
    }
    *out = b.data;
    *out_len = b.len;
    return 0;
}
