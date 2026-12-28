/* cb_net_decode.cp — Content-Encoding decoding: gzip, deflate, br.
 *
 * Wave 1, stream W1-9 (net + cli). zlib handles gzip/deflate and libbrotli
 * (when the SDK/system provides it) handles br.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <stdint.h>

#include <zlib.h>
#ifdef CB_HAVE_BROTLI
#include <brotli/decode.h>
#endif

#include "../include/cb_base.hp"
#include "../include/cb_net.hp"

static void decode_trim(const char **s, size_t *len) {
    const char *p = *s;
    size_t n = *len;
    while (n > 0 && (p[0] == ' ' || p[0] == '\t')) {
        p++;
        n--;
    }
    while (n > 0 && (p[n - 1] == ' ' || p[n - 1] == '\t')) n--;
    *s = p;
    *len = n;
}

static CbNetError decode_zlib_stream(const unsigned char *in, size_t in_len, int window_bits,
                                     int allow_multimember, CbBuf *out) {
    z_stream zs;
    unsigned char chunk[32768];
    int rc;
    memset(&zs, 0, sizeof(zs));
    if (inflateInit2(&zs, window_bits) != Z_OK) return CB_NET_ERR_DECODE;
    zs.next_in = (Bytef *)in;
    zs.avail_in = (uInt)(in_len > 0x7fffffffu ? 0x7fffffffu : in_len);
    for (;;) {
        zs.next_out = chunk;
        zs.avail_out = (uInt)sizeof(chunk);
        rc = inflate(&zs, Z_NO_FLUSH);
        if (zs.avail_out < sizeof(chunk)) {
            size_t produced = sizeof(chunk) - zs.avail_out;
            if (cb_buf_append(out, (const char *)chunk, produced) != 0) {
                inflateEnd(&zs);
                return CB_NET_ERR_OOM;
            }
        }
        if (rc == Z_STREAM_END) {
            if (allow_multimember && zs.avail_in > 0) {
                if (inflateReset(&zs) != Z_OK) {
                    inflateEnd(&zs);
                    return CB_NET_ERR_DECODE;
                }
                continue;
            }
            break;
        }
        if (rc == Z_OK) {
            if (zs.avail_in == 0 && zs.avail_out > 0) break;
            continue;
        }
        if (rc == Z_BUF_ERROR && zs.avail_in == 0) break;
        inflateEnd(&zs);
        return CB_NET_ERR_DECODE;
    }
    inflateEnd(&zs);
    return CB_NET_OK;
}

static CbNetError decode_gzip(const unsigned char *in, size_t in_len, CbBuf *out) {
    CbNetError rc;
    cb_buf_clear(out);
    rc = decode_zlib_stream(in, in_len, 15 + 16, 1, out);
    if (rc != CB_NET_OK) cb_buf_clear(out);
    return rc;
}

static CbNetError decode_deflate(const unsigned char *in, size_t in_len, CbBuf *out) {
    CbNetError rc;
    cb_buf_clear(out);
    rc = decode_zlib_stream(in, in_len, 15, 0, out);
    if (rc == CB_NET_OK) return rc;
    cb_buf_clear(out);
    rc = decode_zlib_stream(in, in_len, -15, 0, out);
    if (rc != CB_NET_OK) cb_buf_clear(out);
    return rc;
}

#ifdef CB_HAVE_BROTLI
static CbNetError decode_brotli(const unsigned char *in, size_t in_len, CbBuf *out) {
    BrotliDecoderState *st;
    const uint8_t *next_in = (const uint8_t *)in;
    size_t avail_in = in_len;
    uint8_t chunk[32768];
    CbNetError rc = CB_NET_OK;

    cb_buf_clear(out);
    st = BrotliDecoderCreateInstance(NULL, NULL, NULL);
    if (!st) return CB_NET_ERR_OOM;
    for (;;) {
        uint8_t *next_out = chunk;
        size_t avail_out = sizeof(chunk);
        size_t total_out = 0;
        BrotliDecoderResult res =
            BrotliDecoderDecompressStream(st, &avail_in, &next_in, &avail_out, &next_out, &total_out);
        if (sizeof(chunk) - avail_out > 0) {
            if (cb_buf_append(out, (const char *)chunk, sizeof(chunk) - avail_out) != 0) {
                rc = CB_NET_ERR_OOM;
                break;
            }
        }
        if (res == BROTLI_DECODER_RESULT_SUCCESS) break;
        if (res == BROTLI_DECODER_RESULT_NEEDS_MORE_OUTPUT) continue;
        if (res == BROTLI_DECODER_RESULT_NEEDS_MORE_INPUT && avail_in > 0) continue;
        rc = CB_NET_ERR_DECODE;
        break;
    }
    BrotliDecoderDestroyInstance(st);
    if (rc != CB_NET_OK) cb_buf_clear(out);
    return rc;
}
#endif

CbNetError cb_net_decode_body(const char *content_encoding, const unsigned char *in, size_t in_len,
                              CbBuf *out) {
    const char *enc;
    size_t enc_len;
    const char *p;
    const char *comma;
    const char *parts[32];
    size_t lens[32];
    size_t count = 0, i;
    CbNetError rc = CB_NET_OK;

    if (!out) return CB_NET_ERR_OOM;
    cb_buf_clear(out);
    if (!content_encoding || content_encoding[0] == '\0') {
        if (in_len > 0 && in) {
            if (cb_buf_append(out, (const char *)in, in_len) != 0) return CB_NET_ERR_OOM;
        }
        return CB_NET_OK;
    }

    /* Collect comma-separated encodings. */
    p = content_encoding;
    for (;;) {
        comma = strchr(p, ',');
        enc = p;
        enc_len = comma ? (size_t)(comma - p) : strlen(p);
        decode_trim(&enc, &enc_len);
        if (enc_len > 0 && count < 32) {
            parts[count] = enc;
            lens[count] = enc_len;
            count++;
        }
        if (!comma) break;
        p = comma + 1;
    }

    /* Apply decoders in reverse order (last applied encoding is decoded first). */
    {
        unsigned char *cur;
        size_t cur_len;
        if (count == 0) return CB_NET_OK;
        cur = (unsigned char *)malloc(in_len ? in_len : 1);
        if (!cur) return CB_NET_ERR_OOM;
        if (in_len > 0 && in) memcpy(cur, in, in_len);
        cur_len = in_len;
        for (i = count; i > 0; i--) {
            const char *e = parts[i - 1];
            size_t el = lens[i - 1];
            CbBuf step;
            unsigned char *next;
            cb_buf_init(&step);
            if ((el == 8 && strncasecmp(e, "identity", 8) == 0) ||
                (el == 7 && strncasecmp(e, "identity", 7) == 0)) {
                rc = CB_NET_OK;
                if (cb_buf_append(&step, (const char *)cur, cur_len) != 0) rc = CB_NET_ERR_OOM;
            } else if ((el == 4 && strncasecmp(e, "gzip", 4) == 0) ||
                       (el == 6 && strncasecmp(e, "x-gzip", 6) == 0)) {
                rc = decode_gzip(cur, cur_len, &step);
            } else if (el == 2 && strncasecmp(e, "xz", 2) == 0) {
                rc = CB_NET_ERR_DECODE;
            } else if (el == 7 && strncasecmp(e, "deflate", 7) == 0) {
                rc = decode_deflate(cur, cur_len, &step);
            } else if (el == 2 && strncasecmp(e, "br", 2) == 0) {
#ifdef CB_HAVE_BROTLI
                rc = decode_brotli(cur, cur_len, &step);
#else
                rc = CB_NET_ERR_UNSUPPORTED;
#endif
            } else if (el == 8 && strncasecmp(e, "compress", 8) == 0) {
                rc = CB_NET_ERR_UNSUPPORTED;
            } else if (el == 1 && e[0] == '*') {
                rc = CB_NET_OK;
                if (cb_buf_append(&step, (const char *)cur, cur_len) != 0) rc = CB_NET_ERR_OOM;
            } else {
                rc = CB_NET_ERR_UNSUPPORTED;
            }
            if (rc != CB_NET_OK) {
                cb_buf_drop(&step);
                break;
            }
            next = (unsigned char *)malloc(cb_buf_len(&step) ? cb_buf_len(&step) : 1);
            if (!next) {
                cb_buf_drop(&step);
                rc = CB_NET_ERR_OOM;
                break;
            }
            if (cb_buf_len(&step) > 0) memcpy(next, cb_buf_cstr(&step), cb_buf_len(&step));
            free(cur);
            cur = next;
            cur_len = cb_buf_len(&step);
            cb_buf_drop(&step);
        }
        if (rc == CB_NET_OK) {
            if (cb_buf_append(out, (const char *)cur, cur_len) != 0) rc = CB_NET_ERR_OOM;
        }
        free(cur);
    }
    if (rc != CB_NET_OK) cb_buf_clear(out);
    return rc;
}
