/* Zstandard benchmark — C+ port of benches/zstd/c/main.c (anomalyco/blood-benchmarks).
 * Links the system libzstd (FFI) like the C rival:
 *   zstd MODE ITERS LEVEL DUMP_DIR FILE...
 *   MODE: c_warm/c_fresh (compress, checksum on), c_stream22 (level 22, windowLog 22),
 *         d_warm/d_fresh (decompress), verify (check dump files against originals). */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cplus/cplus.h"
#define ZSTD_STATIC_LINKING_ONLY
#include <zstd.h>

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
    if (argc < 6) {
        fprintf(stderr, "usage: zstd MODE ITERS LEVEL DUMP_DIR FILE...\n");
        return 1;
    }
    const char *mode = *(argv + 1);
    int iters = atoi(*(argv + 2));
    int level = atoi(*(argv + 3));
    const char *dump = *(argv + 4);
    int nf = argc - 5;
    managed uint8_t **files = cplus_new_array(uint8_t *, (size_t)nf);
    managed size_t *lens = cplus_new_array(size_t, (size_t)nf);
    if (files == NULL || lens == NULL) return 2;
    size_t raw_total = 0, max_in = 0;
    for (int i = 0; i < nf; i++) {
        files[i] = read_file(*(argv + 5 + i), &lens[i]);
        raw_total += lens[i];
        if (lens[i] > max_in) max_in = lens[i];
    }
    size_t room = ZSTD_compressBound(max_in) + 131072;
    if (room < max_in + (max_in >> 6) + 131072) room = max_in + (max_in >> 6) + 131072;
    managed uint8_t *out = cplus_new_array(uint8_t, room);
    if (out == NULL) return 2;
    memset(out, 1, room);

    if (strcmp(mode, "c_warm") == 0 || strcmp(mode, "c_fresh") == 0) {
        int warm = strcmp(mode, "c_warm") == 0;
        ZSTD_CCtx *cctx = warm ? ZSTD_createCCtx() : NULL;
        size_t out_total = 0;
        for (int it = 0; it < iters; it++) {
            out_total = 0;
            for (int i = 0; i < nf; i++) {
                ZSTD_CCtx *c = warm ? cctx : ZSTD_createCCtx();
                ZSTD_CCtx_setParameter(c, ZSTD_c_compressionLevel, level);
                ZSTD_CCtx_setParameter(c, ZSTD_c_checksumFlag, 1);
                size_t w = ZSTD_compress2(c, out, room, files[i], lens[i]);
                if (!warm) ZSTD_freeCCtx(c);
                if (ZSTD_isError(w)) return 4;
                out_total += w;
                if (it == 0 && strcmp(dump, "-") != 0) {
                    char p[512];
                    snprintf(p, sizeof(p), "%s/in%d.zst", dump, i);
                    FILE *f = fopen(p, "wb");
                    if (f == NULL) return 5;
                    if (fwrite(out, 1, w, f) != w) { fclose(f); return 5; }
                    fclose(f);
                }
            }
        }
        if (cctx != NULL) ZSTD_freeCCtx(cctx);
        fprintf(stderr, "mode=%s in=%zu out=%zu\n", mode, raw_total, out_total);
        printf("ok in=%zu\n", raw_total);
        return 0;
    }

    if (strcmp(mode, "c_stream22") == 0) {
        ZSTD_CCtx *cctx = ZSTD_createCCtx();
        size_t out_total = 0;
        for (int it = 0; it < iters; it++) {
            out_total = 0;
            for (int i = 0; i < nf; i++) {
                ZSTD_CCtx_reset(cctx, ZSTD_reset_session_only);
                ZSTD_CCtx_setParameter(cctx, ZSTD_c_compressionLevel, level);
                ZSTD_CCtx_setParameter(cctx, ZSTD_c_windowLog, 22);
                ZSTD_CCtx_setParameter(cctx, ZSTD_c_checksumFlag, 0);
                ZSTD_inBuffer inb = { files[i], lens[i], 0 };
                ZSTD_outBuffer outb = { out, room, 0 };
                size_t r = ZSTD_compressStream2(cctx, &outb, &inb, ZSTD_e_end);
                if (ZSTD_isError(r) || r != 0) return 4;
                out_total += outb.pos;
            }
        }
        ZSTD_freeCCtx(cctx);
        fprintf(stderr, "mode=c_stream22 in=%zu out=%zu\n", raw_total, out_total);
        printf("ok in=%zu\n", raw_total);
        return 0;
    }

    if (strcmp(mode, "d_warm") == 0 || strcmp(mode, "d_fresh") == 0) {
        int warm = strcmp(mode, "d_warm") == 0;
        managed uint8_t **comp = cplus_new_array(uint8_t *, (size_t)nf);
        managed size_t *clens = cplus_new_array(size_t, (size_t)nf);
        if (comp == NULL || clens == NULL) return 2;
        for (int i = 0; i < nf; i++) {
            char p[512];
            snprintf(p, sizeof(p), "%s/in%d.zst", dump, i);
            comp[i] = read_file(p, &clens[i]);
        }
        ZSTD_DCtx *dctx = warm ? ZSTD_createDCtx() : NULL;
        uint64_t digest = 14695981039346656037ULL;
        size_t out_total = 0;
        for (int it = 0; it < iters; it++) {
            out_total = 0;
            for (int i = 0; i < nf; i++) {
                ZSTD_DCtx *d = warm ? dctx : ZSTD_createDCtx();
                size_t w = ZSTD_decompressDCtx(d, out, room, comp[i], clens[i]);
                if (!warm) ZSTD_freeDCtx(d);
                if (ZSTD_isError(w) || w != lens[i]) return 6;
                out_total += w;
                if (it == 0) digest = fnv1a_bytes(digest, out, w);
            }
        }
        if (dctx != NULL) ZSTD_freeDCtx(dctx);
        printf("ok in=%zu out=%zu fnv=%016llx\n", raw_total, out_total, (unsigned long long)digest);
        return 0;
    }

    if (strcmp(mode, "verify") == 0) {
        ZSTD_DCtx *dctx = ZSTD_createDCtx();
        int fails = 0;
        const char *pfx = level == 22 ? "bs" : "b";
        for (int i = 0; i < nf; i++) {
            char p[512];
            snprintf(p, sizeof(p), "%s/%s%d.zst", dump, pfx, i);
            size_t cl = 0;
            uint8_t *cb = read_file(p, &cl);
            size_t w = ZSTD_decompressDCtx(dctx, out, room, cb, cl);
            if (ZSTD_isError(w) || w != lens[i] || memcmp(out, files[i], lens[i]) != 0) {
                fprintf(stderr, "FAIL %s: %s\n", p, ZSTD_isError(w) ? ZSTD_getErrorName(w) : "mismatch");
                fails++;
            }
            free(cb);
        }
        ZSTD_freeDCtx(dctx);
        fprintf(stderr, "verify(%s) fails=%d/%d\n", pfx, fails, nf);
        return fails ? 1 : 0;
    }
    return 1;
}
