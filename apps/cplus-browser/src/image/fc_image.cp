/* fc_image.cp — image decoding, loading, caching and scaling (Wave 1).
 *
 * Implements fc_image.hp:
 *   - PNG decoder: own zlib/DEFLATE inflater (fc_image_inflate.cp), row
 *     unfiltering (None/Sub/Up/Average/Paeth), 1/2/4/8/16-bit samples,
 *     grayscale / RGB / palette / gray+alpha / RGBA, tRNS, Adam7 interlace.
 *   - JPEG decoder via the vendored stb_image shim (src/image/fc_stb_shim.c).
 *   - BMP (1/4/8/16/24/32-bit, BI_RGB + BI_BITFIELDS, top-down/bottom-up),
 *     TGA (truecolor/grayscale, raw + RLE) and GIF (first frame, LZW,
 *     interlaced) decoders written in C+.
 *   - data: URLs (base64), http(s) via fc_net_fetch, local paths via
 *     fc_net_read_file with fc_net_resolve_url, per-URL bitmap cache and
 *     nearest-neighbour scaling.
 *   - WebP, ICO, TIFF and DDS are sniffed but not decoded in Wave 1.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "../include/fc_image.hp"
#include "../include/fc_net.hp"
#include "fc_image_internal.h"
#include "fc_image_ext.hp"

/* Default document base URL + network gate for subresource loading. */
static char fc_image_base_url[2048] = "";
static int fc_image_network_enabled = 1;

void fc_image_set_base_url(const char *url) {
    if (url == (const char *)0)
        url = "";
    snprintf(fc_image_base_url, sizeof(fc_image_base_url), "%s", url);
}

void fc_image_set_network_enabled(int enabled) {
    fc_image_network_enabled = enabled != 0 ? 1 : 0;
}

/* stb_image shim (fc_stb_shim.c) — JPEG only. */
extern unsigned char *stbi_load_from_memory(const unsigned char *buffer, int len,
                                            int *x, int *y, int *channels_in_file,
                                            int desired_channels);
extern void stbi_image_free(void *retval_from_stbi_load);

#define FC_IMAGE_MAX_PIXELS 67108864u  /* 8192 x 8192 */

/* ------------------------------------------------------------------ */
/* little-endian readers                                              */
/* ------------------------------------------------------------------ */

static uint32_t fc_le16(const unsigned char *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8);
}

static uint32_t fc_le32(const unsigned char *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint32_t fc_be32(const unsigned char *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static unsigned char fc_clamp8(int v) {
    if (v < 0)
        return 0;
    if (v > 255)
        return 255;
    return (unsigned char)v;
}

int fc_image_bitmap_alloc(fc_bitmap *out, uint32_t w, uint32_t h) {
    unsigned char *pixels;
    if (out == (fc_bitmap *)0)
        return -1;
    out->width = 0u;
    out->height = 0u;
    out->rgba = (unsigned char *)0;
    if (w == 0u || h == 0u || w > 16384u || h > 16384u)
        return -1;
    if ((uint64_t)w * (uint64_t)h > (uint64_t)FC_IMAGE_MAX_PIXELS)
        return -1;
    pixels = (unsigned char *)calloc((size_t)w * (size_t)h * 4u, 1u);
    if (pixels == (unsigned char *)0)
        return -1;
    out->width = w;
    out->height = h;
    out->rgba = pixels;
    return 0;
}

void fc_image_bitmap_drop(fc_bitmap *bmp) {
    if (bmp == (fc_bitmap *)0)
        return;
    if (bmp->rgba != (unsigned char *)0)
        free(bmp->rgba);
    bmp->rgba = (unsigned char *)0;
    bmp->width = 0u;
    bmp->height = 0u;
}

/* ------------------------------------------------------------------ */
/* PNG                                                                */
/* ------------------------------------------------------------------ */

static int fc_png_unfilter(const unsigned char *src, uint32_t src_len, uint32_t width,
                           uint32_t height, uint32_t bit_depth, uint32_t color_type,
                           unsigned char **out_rows, uint32_t *out_row_bytes) {
    uint32_t channels;
    uint32_t bits_per_pixel;
    uint32_t bpp;
    uint32_t row_bytes;
    uint32_t y;
    unsigned char *rows;

    switch (color_type) {
    case 0: channels = 1u; break;
    case 2: channels = 3u; break;
    case 3: channels = 1u; break;
    case 4: channels = 2u; break;
    case 6: channels = 4u; break;
    default: return -1;
    }
    bits_per_pixel = channels * bit_depth;
    bpp = (bits_per_pixel + 7u) / 8u;
    if (bpp == 0u)
        bpp = 1u;
    row_bytes = (width * bits_per_pixel + 7u) / 8u;
    if ((uint64_t)height * (uint64_t)(row_bytes + 1u) > (uint64_t)src_len)
        return -1;
    rows = (unsigned char *)calloc((size_t)height * (size_t)(row_bytes == 0u ? 1u : row_bytes), 1u);
    if (rows == (unsigned char *)0)
        return -1;
    for (y = 0; y < height; y++) {
        const unsigned char *in = src + (size_t)y * (size_t)(row_bytes + 1u);
        unsigned char *row = rows + (size_t)y * (size_t)row_bytes;
        const unsigned char *prev = y > 0u ? rows + (size_t)(y - 1u) * (size_t)row_bytes : (const unsigned char *)0;
        unsigned filter = in[0];
        uint32_t x;
        for (x = 0; x < row_bytes; x++) {
            unsigned raw = in[1u + x];
            int a = x >= bpp ? (int)row[x - bpp] : 0;
            int b = prev != (const unsigned char *)0 ? (int)prev[x] : 0;
            int c = (prev != (const unsigned char *)0 && x >= bpp) ? (int)prev[x - bpp] : 0;
            int v;
            switch (filter) {
            case 0: v = (int)raw; break;
            case 1: v = (int)raw + a; break;
            case 2: v = (int)raw + b; break;
            case 3: v = (int)raw + ((a + b) >> 1); break;
            case 4: {
                int p = a + b - c;
                int pa = p > a ? p - a : a - p;
                int pb = p > b ? p - b : b - p;
                int pc = p > c ? p - c : c - p;
                int pr = (pa <= pb && pa <= pc) ? a : (pb <= pc ? b : c);
                v = (int)raw + pr;
                break;
            }
            default:
                free(rows);
                return -1;
            }
            row[x] = (unsigned char)(v & 0xFF);
        }
    }
    *out_rows = rows;
    *out_row_bytes = row_bytes;
    return 0;
}

static unsigned fc_png_sample(const unsigned char *row, uint32_t x, uint32_t channels,
                              uint32_t bit_depth, uint32_t ch) {
    if (bit_depth >= 8u) {
        uint32_t off = (x * channels + ch) * (bit_depth / 8u);
        if (bit_depth == 16u)
            return ((unsigned)row[off] << 8) | (unsigned)row[off + 1u];
        return (unsigned)row[off];
    } else {
        uint32_t bitpos = (x * channels + ch) * bit_depth;
        unsigned byte = row[bitpos >> 3];
        int shift = 8 - (int)bit_depth - (int)(bitpos & 7u);
        return (byte >> shift) & ((1u << bit_depth) - 1u);
    }
}

static unsigned char fc_png_scale8(unsigned v, uint32_t bit_depth) {
    if (bit_depth == 16u)
        return (unsigned char)(v >> 8);
    if (bit_depth == 8u)
        return (unsigned char)v;
    return (unsigned char)((v * 255u) / ((1u << bit_depth) - 1u));
}

static int fc_png_convert(const unsigned char *rows, uint32_t row_bytes, uint32_t pw, uint32_t ph,
                          uint32_t bit_depth, uint32_t color_type, const unsigned char *plte,
                          uint32_t plte_len, const unsigned char *trns, uint32_t trns_len,
                          fc_bitmap *bmp, uint32_t x0, uint32_t y0, uint32_t dx, uint32_t dy) {
    uint32_t channels;
    uint32_t y;
    uint32_t maxv = (1u << bit_depth) - 1u;
    switch (color_type) {
    case 0: channels = 1u; break;
    case 2: channels = 3u; break;
    case 3: channels = 1u; break;
    case 4: channels = 2u; break;
    case 6: channels = 4u; break;
    default: return -1;
    }
    for (y = 0; y < ph; y++) {
        const unsigned char *row = rows + (size_t)y * (size_t)row_bytes;
        uint32_t x;
        for (x = 0; x < pw; x++) {
            unsigned char r = 0, g = 0, b = 0, a = 255;
            uint32_t sx = x0 + x * dx;
            uint32_t sy = y0 + y * dy;
            unsigned char *dst;
            if (sx >= bmp->width || sy >= bmp->height)
                continue;
            dst = bmp->rgba + ((size_t)sy * (size_t)bmp->width + (size_t)sx) * 4u;
            if (color_type == 0u) {
                unsigned v = fc_png_sample(row, x, channels, bit_depth, 0u);
                unsigned char v8 = fc_png_scale8(v, bit_depth);
                r = v8;
                g = v8;
                b = v8;
                if (trns != (const unsigned char *)0 && trns_len >= 2u) {
                    unsigned tv = ((unsigned)trns[0] << 8) | (unsigned)trns[1];
                    if (v == tv)
                        a = 0;
                }
            } else if (color_type == 2u) {
                unsigned vr = fc_png_sample(row, x, channels, bit_depth, 0u);
                unsigned vg = fc_png_sample(row, x, channels, bit_depth, 1u);
                unsigned vb = fc_png_sample(row, x, channels, bit_depth, 2u);
                r = fc_png_scale8(vr, bit_depth);
                g = fc_png_scale8(vg, bit_depth);
                b = fc_png_scale8(vb, bit_depth);
                if (trns != (const unsigned char *)0 && trns_len >= 6u) {
                    unsigned tr = ((unsigned)trns[0] << 8) | (unsigned)trns[1];
                    unsigned tg = ((unsigned)trns[2] << 8) | (unsigned)trns[3];
                    unsigned tb = ((unsigned)trns[4] << 8) | (unsigned)trns[5];
                    if (vr == tr && vg == tg && vb == tb)
                        a = 0;
                }
            } else if (color_type == 3u) {
                unsigned idx = fc_png_sample(row, x, channels, bit_depth, 0u);
                if (idx * 3u + 2u < plte_len) {
                    r = plte[idx * 3u];
                    g = plte[idx * 3u + 1u];
                    b = plte[idx * 3u + 2u];
                }
                if (trns != (const unsigned char *)0 && idx < trns_len)
                    a = trns[idx];
            } else if (color_type == 4u) {
                unsigned v = fc_png_sample(row, x, channels, bit_depth, 0u);
                unsigned av = fc_png_sample(row, x, channels, bit_depth, 1u);
                r = fc_png_scale8(v, bit_depth);
                g = r;
                b = r;
                a = fc_png_scale8(av, bit_depth);
            } else {
                unsigned vr = fc_png_sample(row, x, channels, bit_depth, 0u);
                unsigned vg = fc_png_sample(row, x, channels, bit_depth, 1u);
                unsigned vb = fc_png_sample(row, x, channels, bit_depth, 2u);
                unsigned va = fc_png_sample(row, x, channels, bit_depth, 3u);
                r = fc_png_scale8(vr, bit_depth);
                g = fc_png_scale8(vg, bit_depth);
                b = fc_png_scale8(vb, bit_depth);
                a = fc_png_scale8(va, bit_depth);
            }
            (void)maxv;
            dst[0] = r;
            dst[1] = g;
            dst[2] = b;
            dst[3] = a;
        }
    }
    return 0;
}

int fc_image_decode_png(const unsigned char *bytes, uint32_t len, fc_bitmap *out) {
    static const unsigned char sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    static const uint32_t ax0[7] = {0, 4, 0, 2, 0, 1, 0};
    static const uint32_t ay0[7] = {0, 0, 4, 0, 2, 0, 1};
    static const uint32_t adx[7] = {8, 8, 4, 4, 2, 2, 1};
    static const uint32_t ady[7] = {8, 8, 8, 4, 4, 2, 2};
    uint32_t pos = 8u;
    uint32_t width = 0u, height = 0u, bit_depth = 0u, color_type = 0u, interlace = 0u;
    int have_ihdr = 0;
    unsigned char plte[768];
    uint32_t plte_len = 0u;
    unsigned char trns[256];
    uint32_t trns_len = 0u;
    fc_buf idat;
    CPLUS_NULLABLE unsigned char *raw = (unsigned char *)0;
    uint32_t raw_len = 0u;
    uint32_t offset = 0u;
    int pass;

    memset(&idat, 0, sizeof(idat));
    if (bytes == (const unsigned char *)0 || out == (fc_bitmap *)0 || len < 33u)
        return -1;
    if (memcmp(bytes, sig, 8u) != 0)
        return -1;
    while (pos + 12u <= len) {
        uint32_t clen = fc_be32(bytes + pos);
        const unsigned char *ctype = bytes + pos + 4u;
        const unsigned char *cdata = bytes + pos + 8u;
        if (clen > len || pos + 12u + clen > len)
            break;
        if (memcmp(ctype, "IHDR", 4u) == 0) {
            if (clen < 13u)
                return -1;
            width = fc_be32(cdata);
            height = fc_be32(cdata + 4u);
            bit_depth = cdata[8];
            color_type = cdata[9];
            if (cdata[10] != 0u || cdata[11] != 0u)
                return -1;
            interlace = cdata[12];
            if (interlace > 1u)
                return -1;
            have_ihdr = 1;
        } else if (memcmp(ctype, "PLTE", 4u) == 0) {
            if (clen > sizeof(plte))
                clen = (uint32_t)sizeof(plte);
            memcpy(plte, cdata, clen);
            plte_len = clen;
        } else if (memcmp(ctype, "tRNS", 4u) == 0) {
            if (clen > sizeof(trns))
                clen = (uint32_t)sizeof(trns);
            memcpy(trns, cdata, clen);
            trns_len = clen;
        } else if (memcmp(ctype, "IDAT", 4u) == 0) {
            if (fc_buf_append(&idat, cdata, clen) != 0) {
                fc_buf_free(&idat);
                return -1;
            }
        } else if (memcmp(ctype, "IEND", 4u) == 0) {
            break;
        }
        pos += 12u + clen;
    }
    if (!have_ihdr || idat.len == 0u || width == 0u || height == 0u) {
        fc_buf_free(&idat);
        return -1;
    }
    /* Legal colour-type / bit-depth combinations. */
    if (color_type == 0u) {
        if (!(bit_depth == 1u || bit_depth == 2u || bit_depth == 4u || bit_depth == 8u || bit_depth == 16u)) {
            fc_buf_free(&idat);
            return -1;
        }
    } else if (color_type == 2u || color_type == 4u || color_type == 6u) {
        if (!(bit_depth == 8u || bit_depth == 16u)) {
            fc_buf_free(&idat);
            return -1;
        }
    } else if (color_type == 3u) {
        if (!(bit_depth == 1u || bit_depth == 2u || bit_depth == 4u || bit_depth == 8u) || plte_len < 3u) {
            fc_buf_free(&idat);
            return -1;
        }
    } else {
        fc_buf_free(&idat);
        return -1;
    }
    if (fc_inflate_zlib(idat.data, idat.len, &raw, &raw_len) != 0) {
        fc_buf_free(&idat);
        return -1;
    }
    fc_buf_free(&idat);
    if (fc_image_bitmap_alloc(out, width, height) != 0) {
        free(raw);
        return -1;
    }
    if (interlace == 0u) {
        CPLUS_NULLABLE unsigned char *rows = (unsigned char *)0;
        uint32_t row_bytes = 0u;
        if (fc_png_unfilter(raw, raw_len, width, height, bit_depth, color_type, &rows, &row_bytes) != 0) {
            free(raw);
            fc_image_bitmap_drop(out);
            return -1;
        }
        fc_png_convert(rows, row_bytes, width, height, bit_depth, color_type, plte, plte_len,
                       trns, trns_len, out, 0u, 0u, 1u, 1u);
        free(rows);
    } else {
        offset = 0u;
        for (pass = 0; pass < 7; pass++) {
            uint32_t pw = 0u, ph = 0u, row_bytes = 0u;
            CPLUS_NULLABLE unsigned char *rows = (unsigned char *)0;
            if (width > ax0[pass])
                pw = (width - ax0[pass] + adx[pass] - 1u) / adx[pass];
            if (height > ay0[pass])
                ph = (height - ay0[pass] + ady[pass] - 1u) / ady[pass];
            if (pw == 0u || ph == 0u)
                continue;
            if (fc_png_unfilter(raw + offset, raw_len - offset, pw, ph, bit_depth, color_type, &rows, &row_bytes) != 0) {
                free(raw);
                fc_image_bitmap_drop(out);
                return -1;
            }
            fc_png_convert(rows, row_bytes, pw, ph, bit_depth, color_type, plte, plte_len,
                           trns, trns_len, out, ax0[pass], ay0[pass], adx[pass], ady[pass]);
            offset += ph * (row_bytes + 1u);
            free(rows);
        }
    }
    free(raw);
    return 0;
}

/* ------------------------------------------------------------------ */
/* JPEG (stb_image shim)                                              */
/* ------------------------------------------------------------------ */

int fc_image_decode_jpeg(const unsigned char *bytes, uint32_t len, fc_bitmap *out) {
    int w = 0, h = 0, comp = 0;
    unsigned char *pixels;
    if (bytes == (const unsigned char *)0 || out == (fc_bitmap *)0 || len == 0u)
        return -1;
    pixels = stbi_load_from_memory(bytes, (int)len, &w, &h, &comp, 4);
    if (pixels == (unsigned char *)0 || w <= 0 || h <= 0) {
        if (pixels != (unsigned char *)0)
            stbi_image_free(pixels);
        return -1;
    }
    /* stb_image allocates through the C library, which the C+ runtime does
     * not track; copy into a managed bitmap so fc_image_bitmap_drop releases
     * a single owned buffer (a raw stb pointer freed from C+ code trips the
     * runtime's retired-address check when malloc reuses a recent address). */
    if (fc_image_bitmap_alloc(out, (uint32_t)w, (uint32_t)h) != 0) {
        stbi_image_free(pixels);
        return -1;
    }
    memcpy(out->rgba, pixels, (size_t)w * (size_t)h * 4u);
    stbi_image_free(pixels);
    return 0;
}

/* ------------------------------------------------------------------ */
/* BMP                                                                */
/* ------------------------------------------------------------------ */

static unsigned char fc_bmp_channel(uint32_t v, uint32_t mask) {
    uint32_t shift = 0u, bits = 0u, maxv;
    if (mask == 0u)
        return 0;
    while (((mask >> shift) & 1u) == 0u && shift < 32u)
        shift++;
    while (((mask >> (shift + bits)) & 1u) != 0u && shift + bits < 32u)
        bits++;
    if (bits == 0u)
        return 0;
    maxv = (bits == 32u) ? 0xFFFFFFFFu : ((1u << bits) - 1u);
    return (unsigned char)(((v & mask) >> shift) * 255u / maxv);
}

int fc_image_decode_bmp(const unsigned char *d, uint32_t len, fc_bitmap *out) {
    uint32_t pixel_offset, dib, width, height, bpp, compression, colors_used;
    int top_down = 0;
    uint32_t palette_off, palette_entry, palette_count = 0u;
    uint32_t row_stride;
    uint32_t mask_r = 0u, mask_g = 0u, mask_b = 0u, mask_a = 0u;
    uint32_t y;
    if (d == (const unsigned char *)0 || out == (fc_bitmap *)0 || len < 26u)
        return -1;
    if (d[0] != 'B' || d[1] != 'M')
        return -1;
    pixel_offset = fc_le32(d + 10u);
    dib = fc_le32(d + 14u);
    if (dib == 12u) {
        width = fc_le16(d + 18u);
        height = fc_le16(d + 20u);
        bpp = fc_le16(d + 24u);
        compression = 0u;
        colors_used = 0u;
        palette_off = 14u + 12u;
        palette_entry = 3u;
    } else if (dib >= 40u && len >= 54u) {
        int32_t sw = (int32_t)fc_le32(d + 18u);
        int32_t sh = (int32_t)fc_le32(d + 22u);
        if (sw <= 0)
            return -1;
        if (sh < 0) {
            top_down = 1;
            sh = -sh;
        }
        width = (uint32_t)sw;
        height = (uint32_t)sh;
        bpp = fc_le16(d + 28u);
        compression = fc_le32(d + 30u);
        colors_used = fc_le32(d + 46u);
        palette_off = 14u + dib;
        palette_entry = 4u;
        if (compression == 3u || compression == 6u) {
            mask_r = fc_le32(d + 54u);
            mask_g = fc_le32(d + 58u);
            mask_b = fc_le32(d + 62u);
            if (compression == 6u || dib >= 56u)
                mask_a = fc_le32(d + 66u);
        }
    } else {
        return -1;
    }
    if (width == 0u || height == 0u)
        return -1;
    if (bpp != 1u && bpp != 4u && bpp != 8u && bpp != 16u && bpp != 24u && bpp != 32u)
        return -1;
    if (compression != 0u && compression != 3u && compression != 6u)
        return -1;
    if (bpp <= 8u) {
        palette_count = colors_used != 0u ? colors_used : (1u << bpp);
        if (palette_count > 256u)
            palette_count = 256u;
    }
    row_stride = ((width * bpp + 31u) / 32u) * 4u;
    if (pixel_offset > len || (uint64_t)pixel_offset + (uint64_t)row_stride * (uint64_t)height > (uint64_t)len)
        return -1;
    if (fc_image_bitmap_alloc(out, width, height) != 0)
        return -1;
    if (bpp == 16u && compression == 0u) {
        mask_r = 0x7C00u;
        mask_g = 0x03E0u;
        mask_b = 0x001Fu;
    } else if (bpp == 32u && compression == 0u) {
        mask_r = 0x00FF0000u;
        mask_g = 0x0000FF00u;
        mask_b = 0x000000FFu;
        mask_a = 0xFF000000u;
    } else if (bpp == 32u && compression == 3u && mask_a == 0u) {
        mask_a = 0u;
    }
    for (y = 0; y < height; y++) {
        uint32_t src_y = top_down ? y : (height - 1u - y);
        const unsigned char *row = d + pixel_offset + (size_t)src_y * (size_t)row_stride;
        uint32_t x;
        for (x = 0; x < width; x++) {
            unsigned char *dst = out->rgba + ((size_t)y * (size_t)width + (size_t)x) * 4u;
            if (bpp <= 8u) {
                unsigned idx;
                uint32_t bit = x * bpp;
                unsigned byte = row[bit >> 3];
                unsigned shift = 8u - bpp - (bit & 7u);
                idx = (byte >> shift) & ((1u << bpp) - 1u);
                if (idx < palette_count && palette_off + (idx + 1u) * palette_entry <= len) {
                    const unsigned char *pe = d + palette_off + idx * palette_entry;
                    dst[0] = pe[2];
                    dst[1] = pe[1];
                    dst[2] = pe[0];
                    dst[3] = 255;
                }
            } else if (bpp == 24u) {
                const unsigned char *p = row + x * 3u;
                dst[0] = p[2];
                dst[1] = p[1];
                dst[2] = p[0];
                dst[3] = 255;
            } else if (bpp == 16u) {
                uint32_t v = fc_le16(row + x * 2u);
                dst[0] = fc_bmp_channel(v, mask_r);
                dst[1] = fc_bmp_channel(v, mask_g);
                dst[2] = fc_bmp_channel(v, mask_b);
                dst[3] = mask_a != 0u ? fc_bmp_channel(v, mask_a) : 255;
            } else {
                uint32_t v = fc_le32(row + x * 4u);
                dst[0] = fc_bmp_channel(v, mask_r);
                dst[1] = fc_bmp_channel(v, mask_g);
                dst[2] = fc_bmp_channel(v, mask_b);
                dst[3] = mask_a != 0u ? fc_bmp_channel(v, mask_a) : 255;
            }
        }
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* TGA                                                                */
/* ------------------------------------------------------------------ */

int fc_image_decode_tga(const unsigned char *d, uint32_t len, fc_bitmap *out) {
    uint32_t id_len, cmap_type, img_type, cmap_len, cmap_depth, width, height, bpp, desc;
    uint32_t pos, bytes_pp, i;
    int rle, top_down, gray;
    unsigned char palette[768];
    uint32_t palette_count = 0u;
    if (d == (const unsigned char *)0 || out == (fc_bitmap *)0 || len < 18u)
        return -1;
    id_len = d[0];
    cmap_type = d[1];
    img_type = d[2];
    cmap_len = fc_le16(d + 5u);
    cmap_depth = d[7];
    width = fc_le16(d + 12u);
    height = fc_le16(d + 14u);
    bpp = d[16];
    desc = d[17];
    if (width == 0u || height == 0u || width > 16384u || height > 16384u)
        return -1;
    rle = 0;
    gray = 0;
    if (img_type == 2u) {
        /* truecolor */
    } else if (img_type == 3u) {
        gray = 1;
    } else if (img_type == 10u) {
        rle = 1;
    } else if (img_type == 11u) {
        rle = 1;
        gray = 1;
    } else if (img_type == 1u || img_type == 9u) {
        /* colour-mapped */
    } else {
        return -1;
    }
    pos = 18u + id_len;
    if (cmap_type != 0u || img_type == 1u || img_type == 9u) {
        uint32_t cm_bytes = cmap_len * ((cmap_depth + 7u) / 8u);
        if (cmap_type == 0u)
            cm_bytes = 0u;
        if (cmap_depth == 24u || cmap_depth == 32u) {
            uint32_t n = cmap_len;
            if (n > 256u)
                n = 256u;
            palette_count = n;
            if (pos + cm_bytes > len)
                return -1;
            for (i = 0; i < n; i++) {
                const unsigned char *pe = d + pos + i * (cmap_depth / 8u);
                palette[i * 3u] = pe[2];
                palette[i * 3u + 1u] = pe[1];
                palette[i * 3u + 2u] = pe[0];
            }
        }
        pos += cm_bytes;
    }
    if (gray)
        bpp = 8u;
    bytes_pp = (bpp + 7u) / 8u;
    if (bytes_pp == 0u || bytes_pp > 4u)
        return -1;
    if (pos + (size_t)width * (size_t)height * (size_t)bytes_pp > (size_t)len && !rle)
        return -1;
    top_down = (desc & 0x20u) != 0u ? 1 : 0;
    if (fc_image_bitmap_alloc(out, width, height) != 0)
        return -1;
    {
        uint32_t total = width * height;
        uint32_t out_i = 0u;
        unsigned char pix[4];
        while (out_i < total) {
            uint32_t run = 1u;
            int repeat = 0;
            uint32_t k;
            if (rle) {
                unsigned hdr;
                if (pos >= len)
                    break;
                hdr = d[pos++];
                run = (uint32_t)(hdr & 0x7Fu) + 1u;
                repeat = (hdr & 0x80u) != 0u ? 1 : 0;
                if (out_i + run > total)
                    run = total - out_i;
                if (repeat) {
                    if (pos + bytes_pp > len)
                        break;
                    memcpy(pix, d + pos, bytes_pp);
                    pos += bytes_pp;
                }
            }
            for (k = 0; k < run; k++) {
                uint32_t idx = out_i + k;
                uint32_t x = idx % width;
                uint32_t y = idx / width;
                uint32_t sy = top_down ? y : (height - 1u - y);
                unsigned char *dst;
                if (!repeat) {
                    if (pos + bytes_pp > len)
                        break;
                    memcpy(pix, d + pos, bytes_pp);
                    pos += bytes_pp;
                }
                if (x >= out->width || sy >= out->height)
                    continue;
                dst = out->rgba + ((size_t)sy * (size_t)out->width + (size_t)x) * 4u;
                if (gray) {
                    dst[0] = pix[0];
                    dst[1] = pix[0];
                    dst[2] = pix[0];
                    dst[3] = 255;
                } else if (img_type == 1u || img_type == 9u) {
                    unsigned pi = pix[0];
                    if (pi < palette_count) {
                        dst[0] = palette[pi * 3u];
                        dst[1] = palette[pi * 3u + 1u];
                        dst[2] = palette[pi * 3u + 2u];
                    }
                    dst[3] = 255;
                } else if (bpp == 24u) {
                    dst[0] = pix[2];
                    dst[1] = pix[1];
                    dst[2] = pix[0];
                    dst[3] = 255;
                } else if (bpp == 32u) {
                    dst[0] = pix[2];
                    dst[1] = pix[1];
                    dst[2] = pix[0];
                    dst[3] = (desc & 0x0Fu) != 0u ? pix[3] : 255;
                } else if (bpp == 16u || bpp == 15u) {
                    uint32_t v = fc_le16(pix);
                    dst[0] = (unsigned char)((((v >> 10) & 0x1Fu) * 255u) / 31u);
                    dst[1] = (unsigned char)((((v >> 5) & 0x1Fu) * 255u) / 31u);
                    dst[2] = (unsigned char)(((v & 0x1Fu) * 255u) / 31u);
                    dst[3] = 255;
                }
            }
            out_i += run;
        }
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* GIF (first frame)                                                  */
/* ------------------------------------------------------------------ */

typedef struct fc_gif_lzw {
    int min_code_size;
    int clear_code;
    int end_code;
    int next_code;
    int code_size;
    int prefix[4096];
    unsigned char suffix[4096];
    unsigned char stack[4096];
} fc_gif_lzw;

static int fc_gif_lzw_reset(fc_gif_lzw *st) {
    int i;
    st->clear_code = 1 << st->min_code_size;
    st->end_code = st->clear_code + 1;
    st->next_code = st->end_code + 1;
    st->code_size = st->min_code_size + 1;
    if (st->min_code_size < 2 || st->min_code_size > 11)
        return -1;
    for (i = 0; i < st->clear_code; i++) {
        st->prefix[i] = -1;
        st->suffix[i] = (unsigned char)i;
    }
    return 0;
}

static int fc_gif_lzw_decode(fc_gif_lzw *st, const unsigned char *data, uint32_t len,
                             unsigned char *out, uint32_t out_cap, uint32_t *out_len) {
    uint32_t bitpos = 0u;
    int prev = -1;
    uint32_t olen = 0u;
    while ((uint64_t)bitpos + (uint64_t)st->code_size <= (uint64_t)len * 8u) {
        uint32_t bytepos = bitpos >> 3;
        int bitshift = (int)(bitpos & 7u);
        uint32_t raw = 0u;
        uint32_t code;
        int k;
        for (k = 0; k < 3; k++) {
            if (bytepos + (uint32_t)k < len)
                raw |= (uint32_t)data[bytepos + (uint32_t)k] << (8 * k);
        }
        code = (raw >> bitshift) & ((1u << st->code_size) - 1u);
        bitpos += (uint32_t)st->code_size;
        if ((int)code == st->clear_code) {
            fc_gif_lzw_reset(st);
            prev = -1;
            continue;
        }
        if ((int)code == st->end_code)
            break;
        if (prev < 0) {
            if ((int)code >= st->clear_code)
                break;
            if (olen < out_cap)
                out[olen++] = st->suffix[code];
            prev = (int)code;
            continue;
        }
        {
            int special = 0;
            int cur;
            int sp = 0;
            int walk;
            unsigned char first_char;
            int i;
            if ((int)code == st->next_code) {
                special = 1;
                cur = prev;
            } else if ((int)code < st->next_code) {
                cur = (int)code;
            } else {
                break;
            }
            walk = cur;
            while (walk >= st->clear_code && sp < 4090) {
                st->stack[sp++] = st->suffix[walk];
                walk = st->prefix[walk];
            }
            if (walk < 0 || walk >= st->clear_code)
                break;
            st->stack[sp++] = st->suffix[walk];
            first_char = st->suffix[walk];
            for (i = sp - 1; i >= 0; i--) {
                if (olen < out_cap)
                    out[olen++] = st->stack[i];
            }
            if (special) {
                if (olen < out_cap)
                    out[olen++] = first_char;
            }
            if (st->next_code < 4096) {
                st->prefix[st->next_code] = prev;
                st->suffix[st->next_code] = first_char;
                st->next_code++;
                if (st->next_code >= (1 << st->code_size) && st->code_size < 12)
                    st->code_size++;
            }
            prev = (int)code;
        }
    }
    *out_len = olen;
    return 0;
}

int fc_image_decode_gif(const unsigned char *d, uint32_t len, fc_bitmap *out) {
    uint32_t screen_w, screen_h, pos;
    unsigned char gct[768];
    uint32_t gct_count = 0u;
    int gct_flag;
    int transparent = -1;
    uint32_t disp_w = 0u, disp_h = 0u, disp_x = 0u, disp_y = 0u;
    unsigned char lct[768];
    uint32_t lct_count = 0u;
    int lct_flag = 0;
    int interlaced = 0;
    fc_buf sub;
    CPLUS_NULLABLE unsigned char *indices = (unsigned char *)0;
    uint32_t index_len = 0u;
    int have_image = 0;
    if (d == (const unsigned char *)0 || out == (fc_bitmap *)0 || len < 13u)
        return -1;
    if (memcmp(d, "GIF87a", 6u) != 0 && memcmp(d, "GIF89a", 6u) != 0)
        return -1;
    screen_w = fc_le16(d + 6u);
    screen_h = fc_le16(d + 8u);
    gct_flag = (d[10] & 0x80u) != 0u ? 1 : 0;
    if (gct_flag) {
        gct_count = 2u << (d[10] & 0x07u);
        if (gct_count > 256u)
            gct_count = 256u;
        pos = 13u;
        if (pos + gct_count * 3u > len)
            return -1;
        memcpy(gct, d + pos, gct_count * 3u);
        pos += gct_count * 3u;
    } else {
        pos = 13u;
    }
    while (pos < len && !have_image) {
        unsigned b = d[pos++];
        if (b == 0x3Bu)
            break;
        if (b == 0x21u) {
            unsigned label;
            if (pos >= len)
                break;
            label = d[pos++];
            if (label == 0xF9u && pos < len) {
                uint32_t block_size = d[pos++];
                if (block_size >= 4u && pos + 4u <= len) {
                    if ((d[pos] & 1u) != 0u)
                        transparent = d[pos + 3u];
                }
                pos += block_size;
            }
            while (pos < len && d[pos] != 0u)
                pos += 1u + (uint32_t)d[pos];
            if (pos < len)
                pos++;
            continue;
        }
        if (b == 0x2Cu) {
            unsigned flags;
            unsigned min_code_size;
            if (pos + 9u > len)
                break;
            disp_x = fc_le16(d + pos);
            disp_y = fc_le16(d + pos + 2u);
            disp_w = fc_le16(d + pos + 4u);
            disp_h = fc_le16(d + pos + 6u);
            flags = d[pos + 8u];
            pos += 9u;
            lct_flag = (flags & 0x80u) != 0u ? 1 : 0;
            interlaced = (flags & 0x40u) != 0u ? 1 : 0;
            if (lct_flag) {
                lct_count = 2u << (flags & 0x07u);
                if (lct_count > 256u)
                    lct_count = 256u;
                if (pos + lct_count * 3u > len)
                    break;
                memcpy(lct, d + pos, lct_count * 3u);
                pos += lct_count * 3u;
            }
            if (pos >= len)
                break;
            min_code_size = d[pos++];
            memset(&sub, 0, sizeof(sub));
            while (pos < len && d[pos] != 0u) {
                uint32_t sz = d[pos++];
                if (pos + sz > len)
                    break;
                fc_buf_append(&sub, d + pos, sz);
                pos += sz;
            }
            if (pos < len && d[pos] == 0u)
                pos++;
            if (disp_w == 0u || disp_h == 0u) {
                fc_buf_free(&sub);
                break;
            }
            indices = (unsigned char *)calloc((size_t)disp_w * (size_t)disp_h, 1u);
            if (indices == (unsigned char *)0) {
                fc_buf_free(&sub);
                return -1;
            }
            {
                fc_gif_lzw st;
                st.min_code_size = (int)min_code_size;
                if (fc_gif_lzw_reset(&st) != 0 ||
                    fc_gif_lzw_decode(&st, sub.data, sub.len, indices, disp_w * disp_h, &index_len) != 0) {
                    free(indices);
                    fc_buf_free(&sub);
                    return -1;
                }
            }
            fc_buf_free(&sub);
            have_image = 1;
            break;
        }
        /* Unknown block: stop. */
        break;
    }
    if (!have_image || indices == (unsigned char *)0) {
        free(indices);
        return -1;
    }
    {
    const unsigned char *idx_src = indices;
    {
        uint32_t w = screen_w != 0u ? screen_w : disp_w;
        uint32_t h = screen_h != 0u ? screen_h : disp_h;
        uint32_t cy;
        if (w == 0u || h == 0u) {
            w = disp_w;
            h = disp_h;
        }
        if (fc_image_bitmap_alloc(out, w, h) != 0) {
            free(indices);
            return -1;
        }
        memset(out->rgba, 0, (size_t)w * (size_t)h * 4u);
        {
            const unsigned char *ct = lct_flag ? lct : gct;
            uint32_t ct_count = lct_flag ? lct_count : gct_count;
            uint32_t *row_order = (uint32_t *)malloc((size_t)disp_h * sizeof(uint32_t));
            if (row_order != (unsigned char *)0) {
                uint32_t ri = 0u;
                if (interlaced) {
                    static const uint32_t starts[4] = {0, 4, 2, 1};
                    static const uint32_t steps[4] = {8, 8, 4, 2};
                    int p;
                    for (p = 0; p < 4; p++) {
                        uint32_t r;
                        for (r = starts[p]; r < disp_h; r += steps[p])
                            row_order[ri++] = r;
                    }
                } else {
                    for (cy = 0; cy < disp_h; cy++)
                        row_order[ri++] = cy;
                }
                for (cy = 0; cy < disp_h; cy++) {
                    uint32_t src_row = row_order[cy];
                    uint32_t cx;
                    for (cx = 0; cx < disp_w; cx++) {
                        uint32_t idx = src_row * disp_w + cx;
                        unsigned pi;
                        uint32_t dx = disp_x + cx;
                        uint32_t dy = disp_y + cy;
                        unsigned char *dst;
                        if (idx >= index_len || dx >= out->width || dy >= out->height)
                            continue;
                        pi = idx_src[idx];
                        if (transparent >= 0 && (int)pi == transparent)
                            continue;
                        if (pi < ct_count) {
                            dst = out->rgba + ((size_t)dy * (size_t)out->width + (size_t)dx) * 4u;
                            dst[0] = ct[pi * 3u];
                            dst[1] = ct[pi * 3u + 1u];
                            dst[2] = ct[pi * 3u + 2u];
                            dst[3] = 255;
                        }
                    }
                }
                free(row_order);
            }
        }
    }
    }
    free(indices);
    return 0;
}

/* ------------------------------------------------------------------ */
/* format dispatch                                                    */
/* ------------------------------------------------------------------ */

static int fc_image_is_tga(const unsigned char *b, uint32_t len) {
    uint32_t img_type, w, h, bpp;
    if (len < 18u)
        return 0;
    img_type = b[2];
    w = fc_le16(b + 12u);
    h = fc_le16(b + 14u);
    bpp = b[16];
    if (img_type != 1u && img_type != 2u && img_type != 3u && img_type != 9u &&
        img_type != 10u && img_type != 11u)
        return 0;
    if (w == 0u || h == 0u || w > 16384u || h > 16384u)
        return 0;
    if (bpp != 8u && bpp != 15u && bpp != 16u && bpp != 24u && bpp != 32u)
        return 0;
    if (b[1] != 0u && b[1] != 1u)
        return 0;
    return 1;
}

int fc_image_decode(const unsigned char *bytes, uint32_t len, fc_bitmap *out) {
    if (bytes == (const unsigned char *)0 || out == (fc_bitmap *)0 || len < 4u)
        return -1;
    out->width = 0u;
    out->height = 0u;
    out->rgba = (unsigned char *)0;
    if (len >= 8u && bytes[0] == 137u && bytes[1] == 'P' && bytes[2] == 'N' && bytes[3] == 'G')
        return fc_image_decode_png(bytes, len, out);
    if (bytes[0] == 0xFFu && bytes[1] == 0xD8u && bytes[2] == 0xFFu)
        return fc_image_decode_jpeg(bytes, len, out);
    if (len >= 6u && memcmp(bytes, "GIF87a", 6u) == 0)
        return fc_image_decode_gif(bytes, len, out);
    if (len >= 6u && memcmp(bytes, "GIF89a", 6u) == 0)
        return fc_image_decode_gif(bytes, len, out);
    if (bytes[0] == 'B' && bytes[1] == 'M')
        return fc_image_decode_bmp(bytes, len, out);
    if (len >= 12u && memcmp(bytes, "RIFF", 4u) == 0 && memcmp(bytes + 8u, "WEBP", 4u) == 0)
        return -1; /* WebP: not decoded in Wave 1 */
    if (len >= 4u && bytes[0] == 0 && bytes[1] == 0 && bytes[2] == 1 && bytes[3] == 0)
        return -1; /* ICO: not decoded in Wave 1 */
    if (len >= 4u && ((bytes[0] == 'I' && bytes[1] == 'I' && bytes[2] == 42) ||
                      (bytes[0] == 'M' && bytes[1] == 'M' && bytes[2] == 0 && bytes[3] == 42)))
        return -1; /* TIFF: not decoded in Wave 1 */
    if (len >= 4u && memcmp(bytes, "DDS ", 4u) == 0)
        return -1; /* DDS: not decoded in Wave 1 */
    if (fc_image_is_tga(bytes, len))
        return fc_image_decode_tga(bytes, len, out);
    return -1;
}

/* ------------------------------------------------------------------ */
/* base64 (data: URLs)                                                */
/* ------------------------------------------------------------------ */

static int fc_b64_val(unsigned char c) {
    if (c >= 'A' && c <= 'Z') return (int)(c - 'A');
    if (c >= 'a' && c <= 'z') return (int)(c - 'a') + 26;
    if (c >= '0' && c <= '9') return (int)(c - '0') + 52;
    if (c == '+' || c == '-') return 62;
    if (c == '/' || c == '_') return 63;
    return -1;
}

int fc_base64_decode(const char *in, uint32_t len, unsigned char **out, uint32_t *out_len) {
    unsigned char *dst;
    uint32_t i, o = 0u;
    int vals[4];
    int vc = 0;
    if (in == (char *)0 || out == (unsigned char **)0 || out_len == (uint32_t *)0)
        return -1;
    dst = (unsigned char *)malloc((size_t)(len / 4u + 1u) * 3u + 4u);
    if (dst == (unsigned char *)0)
        return -1;
    for (i = 0; i < len; i++) {
        unsigned char c = (unsigned char)in[i];
        int v;
        if (c == '=' || c == '\n' || c == '\r' || c == ' ' || c == '\t') {
            if (c == '=') {
                vc = 0;
                break;
            }
            continue;
        }
        v = fc_b64_val(c);
        if (v < 0)
            continue;
        vals[vc++] = v;
        if (vc == 4) {
            uint32_t triple = ((uint32_t)vals[0] << 18) | ((uint32_t)vals[1] << 12) |
                              ((uint32_t)vals[2] << 6) | (uint32_t)vals[3];
            dst[o++] = (unsigned char)((triple >> 16) & 0xFFu);
            dst[o++] = (unsigned char)((triple >> 8) & 0xFFu);
            dst[o++] = (unsigned char)(triple & 0xFFu);
            vc = 0;
        }
    }
    if (vc == 2) {
        uint32_t triple = ((uint32_t)vals[0] << 18) | ((uint32_t)vals[1] << 12);
        dst[o++] = (unsigned char)((triple >> 16) & 0xFFu);
    } else if (vc == 3) {
        uint32_t triple = ((uint32_t)vals[0] << 18) | ((uint32_t)vals[1] << 12) |
                          ((uint32_t)vals[2] << 6);
        dst[o++] = (unsigned char)((triple >> 16) & 0xFFu);
        dst[o++] = (unsigned char)((triple >> 8) & 0xFFu);
    }
    *out = dst;
    *out_len = o;
    return 0;
}

/* ------------------------------------------------------------------ */
/* nearest-neighbour scaling                                          */
/* ------------------------------------------------------------------ */

void fc_image_scale_nearest(const fc_bitmap *src, uint32_t dw, uint32_t dh, fc_bitmap *out) {
    uint32_t y, x;
    if (src == (const fc_bitmap *)0 || out == (fc_bitmap *)0)
        return;
    out->width = 0u;
    out->height = 0u;
    out->rgba = (unsigned char *)0;
    if (src->rgba == (unsigned char *)0 || src->width == 0u || src->height == 0u)
        return;
    if (dw == 0u)
        dw = 1u;
    if (dh == 0u)
        dh = 1u;
    if (fc_image_bitmap_alloc(out, dw, dh) != 0)
        return;
    for (y = 0; y < dh; y++) {
        uint32_t sy = (uint32_t)(((uint64_t)y * (uint64_t)src->height) / (uint64_t)dh);
        if (sy >= src->height)
            sy = src->height - 1u;
        for (x = 0; x < dw; x++) {
            uint32_t sx = (uint32_t)(((uint64_t)x * (uint64_t)src->width) / (uint64_t)dw);
            const unsigned char *sp;
            unsigned char *dp;
            if (sx >= src->width)
                sx = src->width - 1u;
            sp = src->rgba + ((size_t)sy * (size_t)src->width + (size_t)sx) * 4u;
            dp = out->rgba + ((size_t)y * (size_t)dw + (size_t)x) * 4u;
            dp[0] = sp[0];
            dp[1] = sp[1];
            dp[2] = sp[2];
            dp[3] = sp[3];
        }
    }
}

/* ------------------------------------------------------------------ */
/* cache + loader                                                     */
/* ------------------------------------------------------------------ */

typedef struct fc_image_cache_entry {
    char *key;
    fc_bitmap bmp;
} fc_image_cache_entry;

struct fc_image_cache {
    fc_image_cache_entry *entries;
    uint32_t count;
    uint32_t cap;
};

fc_image_cache *fc_image_cache_new(void) {
    fc_image_cache *c = (fc_image_cache *)calloc(1u, sizeof(fc_image_cache));
    return c;
}

void fc_image_cache_drop(fc_image_cache *cache) {
    uint32_t i;
    if (cache == (fc_image_cache *)0)
        return;
    for (i = 0; i < cache->count; i++) {
        if (cache->entries[i].key != (char *)0)
            free(cache->entries[i].key);
        fc_image_bitmap_drop(&cache->entries[i].bmp);
    }
    if (cache->entries != (fc_image_cache_entry *)0)
        free(cache->entries);
    free(cache);
}

static int fc_image_cache_put(fc_image_cache *cache, const char *key, const fc_bitmap *bmp) {
    fc_image_cache_entry *e;
    size_t klen;
    if (cache == (fc_image_cache *)0 || key == (const char *)0 || bmp == (const fc_bitmap *)0)
        return -1;
    if (cache->count == cache->cap) {
        uint32_t ncap = cache->cap == 0u ? 8u : cache->cap * 2u;
        fc_image_cache_entry *grown = (fc_image_cache_entry *)realloc(cache->entries, (size_t)ncap * sizeof(fc_image_cache_entry));
        if (grown == (fc_image_cache_entry *)0)
            return -1;
        cache->entries = grown;
        cache->cap = ncap;
    }
    e = &cache->entries[cache->count];
    memset(e, 0, sizeof(*e));
    klen = strlen(key);
    e->key = (char *)malloc(klen + 1u);
    if (e->key == (char *)0)
        return -1;
    memcpy(e->key, key, klen + 1u);
    e->bmp.width = bmp->width;
    e->bmp.height = bmp->height;
    e->bmp.rgba = (unsigned char *)malloc((size_t)bmp->width * (size_t)bmp->height * 4u);
    if (e->bmp.rgba == (unsigned char *)0) {
        free(e->key);
        e->key = (char *)0;
        return -1;
    }
    memcpy(e->bmp.rgba, bmp->rgba, (size_t)bmp->width * (size_t)bmp->height * 4u);
    cache->count++;
    return 0;
}

static const fc_bitmap *fc_image_cache_get(const fc_image_cache *cache, const char *key) {
    uint32_t i;
    if (cache == (fc_image_cache *)0 || key == (const char *)0)
        return (const fc_bitmap *)0;
    for (i = 0; i < cache->count; i++) {
        if (cache->entries[i].key != (char *)0 && strcmp(cache->entries[i].key, key) == 0)
            return &cache->entries[i].bmp;
    }
    return (const fc_bitmap *)0;
}

static int fc_image_copy_bitmap(const fc_bitmap *src, fc_bitmap *out) {
    if (fc_image_bitmap_alloc(out, src->width, src->height) != 0)
        return -1;
    memcpy(out->rgba, src->rgba, (size_t)src->width * (size_t)src->height * 4u);
    return 0;
}

/* Resolve the image URL to a cache key + final location string. */
static int fc_image_resolve(const char *url, const char *base_url, char *out, uint32_t cap) {
    size_t ulen;
    if (url == (const char *)0 || out == (char *)0 || cap == 0u)
        return -1;
    ulen = strlen(url);
    if (ulen >= cap)
        return -1;
    if (strncmp(url, "data:", 5u) == 0 || strncmp(url, "http://", 7u) == 0 ||
        strncmp(url, "https://", 8u) == 0 || strncmp(url, "file://", 7u) == 0) {
        memcpy(out, url, ulen + 1u);
        return 0;
    }
    if (base_url != (const char *)0 && base_url[0] != '\0') {
        if (fc_net_resolve_url(base_url, url, out, cap) == 0 && out[0] != '\0')
            return 0;
    }
    memcpy(out, url, ulen + 1u);
    return 0;
}

static int fc_image_decode_data_url(const char *url, fc_bitmap *out) {
    const char *rest, *comma;
    size_t header_len;
    int is_base64 = 0;
    if (strncmp(url, "data:", 5u) != 0)
        return -1;
    rest = url + 5;
    comma = strchr(rest, ',');
    if (comma == (const char *)0)
        return -1;
    header_len = (size_t)(comma - rest);
    {
        char header[128];
        size_t n = header_len < sizeof(header) - 1u ? header_len : sizeof(header) - 1u;
        memcpy(header, rest, n);
        header[n] = '\0';
        if (strstr(header, "base64") != (char *)0)
            is_base64 = 1;
    }
    if (is_base64) {
        CPLUS_NULLABLE unsigned char *bytes = (unsigned char *)0;
        uint32_t blen = 0u;
        int rc;
        comma++;
        if (fc_base64_decode(comma, (uint32_t)strlen(comma), &bytes, &blen) != 0)
            return -1;
        rc = fc_image_decode(bytes, blen, out);
        free(bytes);
        return rc;
    } else {
        comma++;
        return fc_image_decode((const unsigned char *)comma, (uint32_t)strlen(comma), out);
    }
}

static int fc_image_load_raw(const char *where, fc_bitmap *out) {
    if (strncmp(where, "data:", 5u) == 0)
        return fc_image_decode_data_url(where, out);
    if (strncmp(where, "http://", 7u) == 0 || strncmp(where, "https://", 8u) == 0 ||
        strncmp(where, "file://", 7u) == 0) {
        fc_net_opts opts;
        if (strncmp(where, "http://", 7u) == 0 || strncmp(where, "https://", 8u) == 0) {
            if (!fc_image_network_enabled)
                return -1;
        }
        fc_http_response resp;
        int rc;
        memset(&resp, 0, sizeof(resp));
        fc_net_opts_default(&opts);
        opts.follow_redirects = 1;
        opts.use_cache = 1;
        rc = fc_net_fetch(where, &opts, (fc_cookie_jar *)0, &resp);
        if (rc != 0 || resp.status < 200 || resp.status >= 300 || resp.body == (unsigned char *)0) {
            fc_net_response_drop(&resp);
            return -1;
        }
        rc = fc_image_decode(resp.body, resp.body_len, out);
        fc_net_response_drop(&resp);
        return rc;
    } else {
        CPLUS_NULLABLE unsigned char *bytes = (unsigned char *)0;
        uint32_t blen = 0u;
        int rc;
        if (fc_net_read_file(where, &bytes, &blen) != 0 || bytes == (unsigned char *)0)
            return -1;
        {
            const unsigned char *fb = bytes;
            rc = fc_image_decode(fb, blen, out);
            free(bytes);
            return rc;
        }
    }
}

int fc_image_load(fc_image_cache *cache, const char *url, const char *base_url, fc_bitmap *out) {
    char resolved[2048];
    const fc_bitmap *cached;
    fc_bitmap bmp;
    if (url == (const char *)0 || out == (fc_bitmap *)0)
        return -1;
    out->width = 0u;
    out->height = 0u;
    out->rgba = (unsigned char *)0;
    if (base_url == (const char *)0 || base_url[0] == '\0')
        base_url = fc_image_base_url;
    if (fc_image_resolve(url, base_url, resolved, (uint32_t)sizeof(resolved)) != 0)
        return -1;
    cached = fc_image_cache_get(cache, resolved);
    if (cached != (const fc_bitmap *)0)
        return fc_image_copy_bitmap(cached, out);
    memset(&bmp, 0, sizeof(bmp));
    if (fc_image_load_raw(resolved, &bmp) != 0) {
        fc_image_bitmap_drop(&bmp);
        return -1;
    }
    if (cache != (fc_image_cache *)0)
        fc_image_cache_put(cache, resolved, &bmp);
    *out = bmp;
    return 0;
}
