/* zlib / DEFLATE benchmark — C+ port of benches/zlib/c/main.c (anomalyco/blood-benchmarks).
 * Uses the system libdeflate (FFI) exactly like the C rival:
 *   zlib MODE ITERS LEVEL DUMP_DIR FILE...
 *   MODE: zc/rc=compress (zlib/raw), zd/rd=decompress, vz/vr=verify dump files.
 * Output format and FNV-1a digest match the original driver. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cplus/cplus.h"
#include <libdeflate.h>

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
        fprintf(stderr, "usage: zlib MODE ITERS LEVEL DUMP_DIR FILE...\n");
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
    size_t raw_total = 0;
    for (int i = 0; i < nf; i++) {
        files[i] = read_file(*(argv + 5 + i), &lens[i]);
        raw_total += lens[i];
    }
    size_t room = 67108864ULL;
    managed uint8_t *out = cplus_new_array(uint8_t, room);
    if (out == NULL) return 2;
    memset(out, 1, room);

    int is_zlib = (strcmp(mode, "zc") == 0 || strcmp(mode, "zd") == 0 || strcmp(mode, "vz") == 0);
    const char *ext = is_zlib ? "zz" : "def";
    int is_comp = (strcmp(mode, "zc") == 0 || strcmp(mode, "rc") == 0);
    int is_ver = (strcmp(mode, "vz") == 0 || strcmp(mode, "vr") == 0);

    if (is_comp) {
        struct libdeflate_compressor *c = libdeflate_alloc_compressor(level);
        if (c == NULL) return 3;
        size_t out_total = 0;
        for (int it = 0; it < iters; it++) {
            out_total = 0;
            for (int i = 0; i < nf; i++) {
                size_t w = is_zlib
                    ? libdeflate_zlib_compress(c, files[i], lens[i], out, room)
                    : libdeflate_deflate_compress(c, files[i], lens[i], out, room);
                if (w == 0) return 4;
                out_total += w;
                if (it == 0 && strcmp(dump, "-") != 0) {
                    char p[512];
                    snprintf(p, sizeof(p), "%s/in%d.%s", dump, i, ext);
                    FILE *f = fopen(p, "wb");
                    if (f == NULL) return 5;
                    if (fwrite(out, 1, w, f) != w) { fclose(f); return 5; }
                    fclose(f);
                }
            }
        }
        libdeflate_free_compressor(c);
        fprintf(stderr, "mode=%s lvl=%d in=%zu out=%zu\n", mode, level, raw_total, out_total);
        printf("ok in=%zu\n", raw_total);
        return 0;
    }
    struct libdeflate_decompressor *d = libdeflate_alloc_decompressor();
    if (is_ver) {
        int fails = 0;
        for (int i = 0; i < nf; i++) {
            char p[512];
            snprintf(p, sizeof(p), "%s/b%d.%s", dump, i, ext);
            size_t cl = 0, got = 0;
            uint8_t *cb = read_file(p, &cl);
            enum libdeflate_result r = is_zlib
                ? libdeflate_zlib_decompress(d, cb, cl, out, room, &got)
                : libdeflate_deflate_decompress(d, cb, cl, out, room, &got);
            if (r != LIBDEFLATE_SUCCESS || got != lens[i] || memcmp(out, files[i], lens[i]) != 0) {
                fprintf(stderr, "FAIL %s r=%d got=%zu want=%zu\n", p, (int)r, got, lens[i]);
                fails++;
            }
            free(cb);
        }
        libdeflate_free_decompressor(d);
        fprintf(stderr, "verify(%s) fails=%d/%d\n", ext, fails, nf);
        return fails ? 1 : 0;
    }
    managed uint8_t **comp = cplus_new_array(uint8_t *, (size_t)nf);
    managed size_t *clens = cplus_new_array(size_t, (size_t)nf);
    if (comp == NULL || clens == NULL) return 2;
    for (int i = 0; i < nf; i++) {
        char p[512];
        snprintf(p, sizeof(p), "%s/in%d.%s", dump, i, ext);
        comp[i] = read_file(p, &clens[i]);
    }
    uint64_t digest = 14695981039346656037ULL;
    size_t out_total = 0;
    for (int it = 0; it < iters; it++) {
        out_total = 0;
        for (int i = 0; i < nf; i++) {
            size_t got = 0;
            enum libdeflate_result r = is_zlib
                ? libdeflate_zlib_decompress(d, comp[i], clens[i], out, room, &got)
                : libdeflate_deflate_decompress(d, comp[i], clens[i], out, room, &got);
            if (r != LIBDEFLATE_SUCCESS || got != lens[i]) return 6;
            out_total += got;
            if (it == 0) digest = fnv1a_bytes(digest, out, got);
        }
    }
    libdeflate_free_decompressor(d);
    printf("ok in=%zu out=%zu fnv=%016llx\n", raw_total, out_total, (unsigned long long)digest);
    return 0;
}
