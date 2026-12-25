/* Brotli decode benchmark — C+ port of benches/brotli/c/main.c (anomalyco/blood-benchmarks).
 * Links system libbrotli (FFI) like the C rival:
 *   brotli MODE ITERS_OR_Q COMP_DIR FILE...
 *   MODE: enc (quality = ITERS_OR_Q, writes in%d.br) | d_reuse | d_fresh
 * Decode prints the same "ok in=.. out=.. fnv=.." digest line as the C driver. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cplus/cplus.h"
#include <brotli/decode.h>
#include <brotli/encode.h>

static uint64_t fnv1a_bytes(uint64_t h, const uint8_t *p, size_t n) {
    for (size_t i = 0; i < n; i++) {
        h ^= (uint64_t)(*p);
        h *= 1099511628211ULL;
        p++;
    }
    return h;
}

static uint8_t *read_file(const char *path, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        fprintf(stderr, "error: cannot open %s\n", path);
        exit(2);
    }
    if (fseek(f, 0, SEEK_END) != 0) exit(2);
    long sz = ftell(f);
    if (sz < 0) exit(2);
    if (fseek(f, 0, SEEK_SET) != 0) exit(2);
    uint8_t *buf = (uint8_t *)malloc((size_t)sz + 1);
    if (buf == NULL) exit(2);
    if (sz > 0 && fread(buf, 1, (size_t)sz, f) != (size_t)sz) exit(2);
    fclose(f);
    *out_len = (size_t)sz;
    return buf;
}

int main(int argc, char **argv) {
    if (argc < 5) {
        fprintf(stderr, "usage: brotli MODE ITERS_OR_Q COMP_DIR FILE...\n");
        return 1;
    }
    const char *mode = *(argv + 1);
    int iters = atoi(*(argv + 2));
    const char *cdir = *(argv + 3);
    int nf = argc - 4;

    if (strcmp(mode, "enc") == 0) {
        int q = iters;
        for (int i = 0; i < nf; i++) {
            size_t n = 0;
            uint8_t *raw = read_file(*(argv + 4 + i), &n);
            size_t cap = BrotliEncoderMaxCompressedSize(n);
            if (cap == 0) cap = n + 1024;
            uint8_t *dst = (uint8_t *)malloc(cap);
            if (dst == NULL) return 2;
            size_t out_sz = cap;
            if (!BrotliEncoderCompress(q, BROTLI_DEFAULT_WINDOW, BROTLI_MODE_GENERIC, n, raw, &out_sz, dst)) {
                fprintf(stderr, "brotli enc fail %d\n", i);
                return 3;
            }
            char p[512];
            snprintf(p, sizeof(p), "%s/in%d.br", cdir, i);
            FILE *f = fopen(p, "wb");
            if (f == NULL) return 5;
            if (fwrite(dst, 1, out_sz, f) != out_sz) { fclose(f); return 5; }
            fclose(f);
            free(dst);
            free(raw);
        }
        return 0;
    }

    managed size_t *sizes = cplus_new_array(size_t, (size_t)nf);
    managed uint8_t **comp = cplus_new_array(uint8_t *, (size_t)nf);
    managed size_t *clens = cplus_new_array(size_t, (size_t)nf);
    if (sizes == NULL || comp == NULL || clens == NULL) return 2;
    size_t raw_total = 0, max_in = 0;
    for (int i = 0; i < nf; i++) {
        uint8_t *orig = read_file(*(argv + 4 + i), &sizes[i]);
        free(orig);
        raw_total += sizes[i];
        if (sizes[i] > max_in) max_in = sizes[i];
        char p[512];
        snprintf(p, sizeof(p), "%s/in%d.br", cdir, i);
        comp[i] = read_file(p, &clens[i]);
    }
    managed uint8_t *out = cplus_new_array(uint8_t, max_in + 65536);
    if (out == NULL) return 2;
    memset(out, 1, max_in + 65536);
    uint64_t digest = 14695981039346656037ULL;
    size_t out_total = 0;
    int reuse = strcmp(mode, "d_reuse") == 0;
    for (int it = 0; it < iters; it++) {
        out_total = 0;
        for (int i = 0; i < nf; i++) {
            size_t want = sizes[i];
            uint8_t *dst = reuse ? out : (uint8_t *)malloc(want + 1);
            size_t decoded = want;
            BrotliDecoderResult r = BrotliDecoderDecompress(clens[i], comp[i], &decoded, dst);
            if (r != BROTLI_DECODER_RESULT_SUCCESS || decoded != want) {
                fprintf(stderr, "brotli dec fail %d: r=%d decoded=%zu want=%zu\n", i, (int)r, decoded, want);
                return 6;
            }
            out_total += decoded;
            if (it == 0) digest = fnv1a_bytes(digest, dst, decoded);
            if (!reuse) free(dst);
        }
    }
    printf("ok in=%zu out=%zu fnv=%016llx\n", raw_total, out_total, (unsigned long long)digest);
    return 0;
}
