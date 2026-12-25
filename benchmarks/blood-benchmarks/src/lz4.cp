/* LZ4 block + Frame benchmark — C+ port of benches/lz4/c/main.c (anomalyco/blood-benchmarks).
 * Links the system liblz4 (FFI) like the C rival:
 *   lz4 MODE ITERS DUMP_DIR FILE...
 *   MODE: dump_c (write cb*.lz4b + cf*.lz4), bc (block compress), bd_pre (block
 *         decompress of dump), fc (frame compress), fd_pre (frame decompress of
 *         dump), verify_b / verify_f. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cplus/cplus.h"
#include <lz4.h>
#include <lz4frame.h>

static uint64_t fnv_bytes(uint64_t h, const uint8_t *p, size_t n) {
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

static void write_file(const char *path, const uint8_t *p, size_t n) {
    FILE *f = fopen(path, "wb");
    if (f == NULL) {
        fprintf(stderr, "error: cannot write %s\n", path);
        exit(5);
    }
    if (n > 0 && fwrite(p, 1, n, f) != n) exit(5);
    fclose(f);
}

int main(int argc, char **argv) {
    if (argc < 5) {
        fprintf(stderr, "usage: lz4 MODE ITERS DUMP FILE...\n");
        return 1;
    }
    const char *mode = *(argv + 1);
    int iters = atoi(*(argv + 2));
    const char *dump = *(argv + 3);
    int nf = argc - 4;
    managed uint8_t **files = cplus_new_array(uint8_t *, (size_t)nf);
    managed size_t *lens = cplus_new_array(size_t, (size_t)nf);
    if (files == NULL || lens == NULL) return 2;
    size_t raw_total = 0, max_in = 0;
    for (int i = 0; i < nf; i++) {
        files[i] = read_file(*(argv + 4 + i), &lens[i]);
        raw_total += lens[i];
        if (lens[i] > max_in) max_in = lens[i];
    }

    if (strcmp(mode, "dump_c") == 0) {
        size_t cap = (size_t)LZ4_compressBound((int)max_in) + 65536;
        managed uint8_t *out = cplus_new_array(uint8_t, cap);
        if (out == NULL) return 2;
        LZ4F_preferences_t prefs = LZ4F_INIT_PREFERENCES;
        prefs.frameInfo.blockSizeID = LZ4F_max4MB;
        prefs.frameInfo.blockMode = LZ4F_blockIndependent;
        prefs.frameInfo.contentChecksumFlag = LZ4F_contentChecksumEnabled;
        size_t fcap = LZ4F_compressFrameBound(max_in, &prefs);
        managed uint8_t *fout = cplus_new_array(uint8_t, fcap);
        if (fout == NULL) return 2;
        LZ4F_cctx *cctx = NULL;
        LZ4F_createCompressionContext(&cctx, LZ4F_VERSION);
        for (int i = 0; i < nf; i++) {
            int w = LZ4_compress_default((const char *)files[i], (char *)out, (int)lens[i], (int)cap);
            if (w < 0) return 4;
            char fn[512];
            snprintf(fn, sizeof(fn), "%s/cb%d.lz4b", dump, i);
            write_file(fn, out, (size_t)w);
            prefs.frameInfo.contentSize = lens[i];
            size_t fw = LZ4F_compressFrame_usingCDict(cctx, fout, fcap, files[i], lens[i], NULL, &prefs);
            if (LZ4F_isError(fw)) return 4;
            snprintf(fn, sizeof(fn), "%s/cf%d.lz4", dump, i);
            write_file(fn, fout, fw);
        }
        return 0;
    }

    if (strcmp(mode, "bd_pre") == 0) {
        managed uint8_t **comp = cplus_new_array(uint8_t *, (size_t)nf);
        managed size_t *clens = cplus_new_array(size_t, (size_t)nf);
        if (comp == NULL || clens == NULL) return 2;
        for (int i = 0; i < nf; i++) {
            char fn[512];
            snprintf(fn, sizeof(fn), "%s/cb%d.lz4b", dump, i);
            comp[i] = read_file(fn, &clens[i]);
        }
        managed uint8_t *dec = cplus_new_array(uint8_t, max_in + 64);
        if (dec == NULL) return 2;
        memset(dec, 1, max_in);
        uint64_t digest = 14695981039346656037ULL;
        for (int it = 0; it < iters; it++) {
            for (int i = 0; i < nf; i++) {
                int w = LZ4_decompress_safe((const char *)comp[i], (char *)dec, (int)clens[i], (int)lens[i]);
                if (w != (int)lens[i]) return 6;
                if (it == 0) digest = fnv_bytes(digest, dec, (size_t)w);
            }
        }
        printf("ok in=%zu out=%zu fnv=%016llx\n", raw_total, raw_total, (unsigned long long)digest);
        return 0;
    }

    if (strcmp(mode, "fd_pre") == 0) {
        managed uint8_t **comp = cplus_new_array(uint8_t *, (size_t)nf);
        managed size_t *clens = cplus_new_array(size_t, (size_t)nf);
        if (comp == NULL || clens == NULL) return 2;
        for (int i = 0; i < nf; i++) {
            char fn[512];
            snprintf(fn, sizeof(fn), "%s/cf%d.lz4", dump, i);
            comp[i] = read_file(fn, &clens[i]);
        }
        managed uint8_t *dec = cplus_new_array(uint8_t, max_in + 64);
        if (dec == NULL) return 2;
        memset(dec, 1, max_in);
        LZ4F_dctx *dctx = NULL;
        LZ4F_createDecompressionContext(&dctx, LZ4F_VERSION);
        uint64_t digest = 14695981039346656037ULL;
        for (int it = 0; it < iters; it++) {
            for (int i = 0; i < nf; i++) {
                size_t dst_sz = lens[i] + 64, src_sz = clens[i];
                size_t r = LZ4F_decompress(dctx, dec, &dst_sz, comp[i], &src_sz, NULL);
                if (LZ4F_isError(r) || r != 0 || dst_sz != lens[i] || src_sz != clens[i]) return 8;
                if (it == 0) digest = fnv_bytes(digest, dec, dst_sz);
            }
        }
        printf("ok in=%zu out=%zu fnv=%016llx\n", raw_total, raw_total, (unsigned long long)digest);
        return 0;
    }

    if (strcmp(mode, "bc") == 0) {
        size_t cap = (size_t)LZ4_compressBound((int)max_in) + 65536;
        managed uint8_t *out = cplus_new_array(uint8_t, cap);
        if (out == NULL) return 2;
        memset(out, 1, cap);
        LZ4_stream_t *st = LZ4_createStream();
        size_t out_total = 0;
        for (int it = 0; it < iters; it++) {
            out_total = 0;
            for (int i = 0; i < nf; i++) {
                LZ4_resetStream_fast(st);
                int w = LZ4_compress_fast_continue(st, (const char *)files[i], (char *)out, (int)lens[i], (int)cap, 1);
                if (w < 0) return 4;
                out_total += (size_t)w;
            }
        }
        fprintf(stderr, "mode=bc_c in=%zu out=%zu\n", raw_total, out_total);
        printf("ok in=%zu\n", raw_total);
        return 0;
    }

    if (strcmp(mode, "fc") == 0) {
        LZ4F_preferences_t prefs = LZ4F_INIT_PREFERENCES;
        prefs.frameInfo.blockSizeID = LZ4F_max4MB;
        prefs.frameInfo.blockMode = LZ4F_blockIndependent;
        prefs.frameInfo.contentChecksumFlag = LZ4F_contentChecksumEnabled;
        size_t fcap = LZ4F_compressFrameBound(max_in, &prefs);
        managed uint8_t *fout = cplus_new_array(uint8_t, fcap);
        if (fout == NULL) return 2;
        memset(fout, 1, fcap);
        LZ4F_cctx *cctx = NULL;
        LZ4F_createCompressionContext(&cctx, LZ4F_VERSION);
        size_t out_total = 0;
        for (int it = 0; it < iters; it++) {
            out_total = 0;
            for (int i = 0; i < nf; i++) {
                prefs.frameInfo.contentSize = lens[i];
                size_t w = LZ4F_compressFrame_usingCDict(cctx, fout, fcap, files[i], lens[i], NULL, &prefs);
                if (LZ4F_isError(w)) return 4;
                out_total += w;
            }
        }
        fprintf(stderr, "mode=fc_c in=%zu out=%zu\n", raw_total, out_total);
        printf("ok in=%zu\n", raw_total);
        return 0;
    }

    if (strcmp(mode, "verify_b") == 0) {
        managed uint8_t *dec = cplus_new_array(uint8_t, max_in + 64);
        if (dec == NULL) return 2;
        int fails = 0;
        for (int i = 0; i < nf; i++) {
            char p[512];
            snprintf(p, sizeof(p), "%s/b%d.lz4b", dump, i);
            size_t cl = 0;
            uint8_t *cb = read_file(p, &cl);
            int w = LZ4_decompress_safe((const char *)cb, (char *)dec, (int)cl, (int)lens[i]);
            if (w != (int)lens[i] || memcmp(dec, files[i], lens[i]) != 0) {
                fprintf(stderr, "FAIL block %d\n", i);
                fails++;
            }
            free(cb);
        }
        fprintf(stderr, "verify_b fails=%d/%d\n", fails, nf);
        return fails ? 1 : 0;
    }

    if (strcmp(mode, "verify_f") == 0) {
        LZ4F_dctx *dctx = NULL;
        LZ4F_createDecompressionContext(&dctx, LZ4F_VERSION);
        managed uint8_t *dec = cplus_new_array(uint8_t, max_in + 64);
        if (dec == NULL) return 2;
        int fails = 0;
        for (int i = 0; i < nf; i++) {
            char p[512];
            snprintf(p, sizeof(p), "%s/f%d.lz4", dump, i);
            size_t cl = 0;
            uint8_t *cb = read_file(p, &cl);
            size_t dst_sz = lens[i] + 64, src_sz = cl;
            size_t r = LZ4F_decompress(dctx, dec, &dst_sz, cb, &src_sz, NULL);
            if (LZ4F_isError(r) || r != 0 || dst_sz != lens[i] || src_sz != cl || memcmp(dec, files[i], lens[i]) != 0) {
                fprintf(stderr, "FAIL frame %d\n", i);
                fails++;
                LZ4F_resetDecompressionContext(dctx);
            }
            free(cb);
        }
        fprintf(stderr, "verify_f fails=%d/%d\n", fails, nf);
        return fails ? 1 : 0;
    }
    return 1;
}
