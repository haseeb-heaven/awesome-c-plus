/* crsync — incremental file synchronization in Modern C+.
 *
 * rsync-style delta transfer: the receiver describes its existing file with
 * weak rolling checksums + SHA-256 block signatures, the sender matches blocks
 * and ships only literals + block references, and the receiver rebuilds the
 * file atomically.  Works over a local fork or an ssh transport (`host:path`),
 * push or pull, with --dry-run, --delete, --exclude, perms and mtimes. */
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include "cplus/cplus.h"
#include "crsync_sha256.hp"
#include "crsync_delta.hp"
#include "crsync_proto.hp"
#include "crsync_common.hp"

#define CRSYNC_VERSION "1.0.0"
#define CRSYNC_LITERAL_CHUNK (256u * 1024u)

static void crsync_usage(FILE *out) {
    fprintf(out,
        "crsync %s — incremental file synchronization (delta transfer over local or ssh)\n"
        "\n"
        "USAGE:\n"
        "  crsync [OPTIONS] SRC... DEST\n"
        "  crsync [OPTIONS] SRC... [user@]HOST:DEST      push over ssh\n"
        "  crsync [OPTIONS] [user@]HOST:SRC... DEST      pull over ssh\n"
        "\n"
        "  A trailing slash on a directory source copies its contents; without one\n"
        "  the directory itself appears under DEST.  DEST is created if missing.\n"
        "\n"
        "OPTIONS:\n"
        "  -a, --archive        archive mode: -r -l -t -p\n"
        "  -r, --recursive      recurse into directories\n"
        "  -l, --links          copy symlinks as symlinks\n"
        "  -p, --perms          preserve permission bits\n"
        "  -t, --times          preserve modification times\n"
        "  -n, --dry-run        show what would change without writing anything\n"
        "      --delete         delete files in DEST that are not in the sources\n"
        "      --exclude=PAT    exclude paths matching PAT (*, **, ?, [set]); repeatable\n"
        "      --exclude-from=F read exclude patterns from file F, one per line\n"
        "  -c, --checksum       compare content (delta) instead of size+mtime\n"
        "  -W, --whole-file     skip the delta algorithm and resend whole files\n"
        "      --block-size=N   delta block size in bytes (default: adaptive 4K-64K)\n"
        "  -e, --rsh=CMD        remote shell command (default: ssh)\n"
        "      --rsync-path=CMD remote crsync binary (default: crsync)\n"
        "      --stats          print transfer statistics\n"
        "  -v, --verbose        list each file as it is processed\n"
        "  -q, --quiet          suppress non-error output\n"
        "  -h, --help           show this help and exit\n"
        "  -V, --version        show version and exit\n"
        "      --selftest       run the built-in unit checks and exit\n"
        "\n"
        "PROTOCOL:\n"
        "  crsync --server [--sender] [FLAGS] . PATH...   internal transport mode\n"
        "\n"
        "EXIT CODES: 0 success, 1 transfer/runtime error, 2 usage error.\n",
        CRSYNC_VERSION);
}

static void crsync_version(void) {
    printf("crsync %s\n", CRSYNC_VERSION);
    printf("protocol CRSYNC1, sha256 block signatures, rolling weak checksum\n");
    printf("C+ %s\n", "0.4.0-alpha");
}

static void crsync_warn(const char *fmt, const char *a) {
    fprintf(stderr, "crsync: ");
    fprintf(stderr, fmt, a);
    fprintf(stderr, "\n");
}

/* ------------------------------------------------------------------ */
/* Selftest                                                            */
/* ------------------------------------------------------------------ */

static int st_failures = 0;
static int st_checks = 0;

static void st_check(int cond, const char *name) {
    st_checks += 1;
    if (cond) {
        printf("ok %d - %s\n", st_checks, name);
    } else {
        st_failures += 1;
        printf("not ok %d - %s\n", st_checks, name);
    }
}

static uint32_t st_rand_state = 0x12345678u;

static uint8_t st_rand_byte(void) {
    st_rand_state = st_rand_state * 1664525u + 1013904223u;
    return (uint8_t)(st_rand_state >> 24);
}

static uint8_t *apply_plan_mem(const crsync_token_vec *plan, const uint8_t *base,
                               uint64_t base_len, uint32_t block_size, const uint8_t *src,
                               uint64_t src_len, uint64_t *out_len) {
    uint8_t *out = (uint8_t *)crsync_raw_alloc((size_t)(src_len > 0 ? src_len : 1u));
    uint64_t pos = 0;
    size_t i;
    if (out == (uint8_t *)0)
        return (uint8_t *)0;
    for (i = 0; i < plan->count; i++) {
        const crsync_token *t = &plan->items[i];
        if (t->kind == CRSYNC_TOKEN_LITERAL) {
            memcpy(out + pos, src + t->offset, t->len);
            pos += t->len;
        } else {
            uint32_t j;
            for (j = 0; j < t->count; j++) {
                uint64_t off = (uint64_t)(t->block + j) * block_size;
                uint64_t blen = base_len - off;
                if (blen > block_size)
                    blen = block_size;
                memcpy(out + pos, base + off, (size_t)blen);
                pos += blen;
            }
        }
    }
    *out_len = pos;
    return out;
}

static void selftest_sha256(void) {
    char hex[CRSYNC_DIGEST_LEN * 2 + 1];
    uint8_t d[CRSYNC_DIGEST_LEN];
    crsync_sha256_once("", 0, d);
    crsync_hex(d, CRSYNC_DIGEST_LEN, hex);
    st_check(strcmp(hex, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855") == 0,
             "sha256 of empty string");
    crsync_sha256_once("abc", 3, d);
    crsync_hex(d, CRSYNC_DIGEST_LEN, hex);
    st_check(strcmp(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") == 0,
             "sha256 of abc");
    {
        size_t n = 1000000u;
        uint8_t *buf = (uint8_t *)crsync_raw_alloc(n);
        crsync_sha256 c;
        if (buf != (uint8_t *)0) {
            memset(buf, 'a', n);
            crsync_sha256_init(&c);
            crsync_sha256_update(&c, buf, 10u);
            crsync_sha256_update(&c, buf + 10u, n - 10u);
            crsync_sha256_final(&c, d);
            crsync_hex(d, CRSYNC_DIGEST_LEN, hex);
            st_check(strcmp(hex, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0") == 0,
                     "sha256 of one million a (chunked update)");
            crsync_raw_free(buf);
        }
    }
}

static void selftest_rolling(void) {
    uint8_t buf[1024];
    int i;
    uint32_t weak;
    int ok = 1;
    for (i = 0; i < 1024; i++)
        buf[i] = st_rand_byte();
    weak = crsync_roll_sum(buf, 64u);
    for (i = 0; i + 64 < 1000; i++) {
        uint32_t recomputed;
        weak = crsync_roll_step(weak, 64u, buf[i], buf[i + 64]);
        recomputed = crsync_roll_sum(buf + i + 1, 64u);
        if (weak != recomputed) {
            ok = 0;
            break;
        }
    }
    st_check(ok, "rolling checksum step matches full window recompute");
    st_check(crsync_choose_block_size(100u) == 4096u && crsync_choose_block_size(1024u * 1024u) == 16384u &&
                 crsync_choose_block_size(100u * 1024u * 1024u) == 65536u,
             "adaptive block size thresholds");
}

static void selftest_delta(void) {
    uint64_t n = 262144u;
    uint8_t *arena = (uint8_t *)crsync_raw_alloc(524800u);
    uint8_t *base = arena;
    uint8_t *src = arena + 262144u;
    crsync_signature sig;
    crsync_token_vec plan;
    uint64_t out_len = 0;
    uint8_t *out;
    int ok;
    if (arena == (uint8_t *)0) {
        st_check(0, "delta selftest allocation");
        return;
    }
    {
        uint64_t i;
        for (i = 0; i < n; i++)
            base[i] = (uint8_t)((st_rand_byte() ^ (i >> 8)) & 0xFFu);
    }
    /* identical file: zero literals */
    st_check(crsync_sig_build(base, n, 4096u, &sig) == 0, "signature of 256 KiB base");
    ok = crsync_delta_plan(base, n, &sig, &plan) == 0;
    out = apply_plan_mem(&plan, base, n, sig.block_size, base, n, &out_len);
    ok = ok && out != (uint8_t *)0 && out_len == n && memcmp(out, base, (size_t)n) == 0;
    {
        uint64_t lit = 0;
        size_t i;
        for (i = 0; i < plan.count; i++)
            if (plan.items[i].kind == CRSYNC_TOKEN_LITERAL)
                lit += plan.items[i].len;
        st_check(ok && lit == 0, "identical file plans as pure block copies");
    }
    crsync_raw_free(out);
    crsync_tokens_free(&plan);
    crsync_sig_free(&sig);

    /* mutated file: overwrite 100 bytes, append 137, check reconstruction */
    memcpy(src, base, (size_t)n);
    {
        uint64_t i;
        for (i = 0; i < 100; i++)
            src[100000u + i] = (uint8_t)((src[100000u + i] ^ 0x5A) & 0xFFu);
        for (i = 0; i < 137; i++)
            src[n + i] = st_rand_byte();
    }
    ok = crsync_sig_build(base, n, 4096u, &sig) == 0;
    ok = ok && crsync_delta_plan(src, n + 137u, &sig, &plan) == 0;
    out = apply_plan_mem(&plan, base, n, sig.block_size, src, n + 137u, &out_len);
    ok = ok && out != (uint8_t *)0 && out_len == n + 137u && memcmp(out, src, (size_t)n + 137u) == 0;
    {
        uint64_t lit = 0;
        size_t i;
        for (i = 0; i < plan.count; i++)
            if (plan.items[i].kind == CRSYNC_TOKEN_LITERAL)
                lit += plan.items[i].len;
        st_check(ok, "mutated file reconstructs byte-identically");
        st_check(lit <= 4096u * 4u + 137u + 4096u, "mutated file ships only local literals");
    }
    crsync_raw_free(out);
    crsync_tokens_free(&plan);
    crsync_sig_free(&sig);

    /* insertion shifts the stream; rolling match must still recover */
    memcpy(src, base, (size_t)n);
    {
        uint64_t i;
        memmove(src + 5000, src + 5000, (size_t)(n - 5000u));
        for (i = 0; i < 300; i++)
            src[5000u + i] = st_rand_byte();
    }
    ok = crsync_sig_build(base, n, 4096u, &sig) == 0;
    ok = ok && crsync_delta_plan(src, n, &sig, &plan) == 0;
    out = apply_plan_mem(&plan, base, n, sig.block_size, src, n, &out_len);
    ok = ok && out != (uint8_t *)0 && out_len == n && memcmp(out, src, (size_t)n) == 0;
    {
        uint64_t lit = 0;
        size_t i;
        for (i = 0; i < plan.count; i++)
            if (plan.items[i].kind == CRSYNC_TOKEN_LITERAL)
                lit += plan.items[i].len;
        st_check(ok, "insertion in the middle reconstructs byte-identically");
        st_check(lit < 4096u * 6u, "insertion ships at most a few blocks of literal data");
    }
    crsync_raw_free(out);
    crsync_tokens_free(&plan);
    crsync_sig_free(&sig);

    /* empty base: everything literal */
    src[0] = 42;
    ok = crsync_delta_plan(src, 1u, &sig, &plan) == 0;
    st_check(ok && plan.count == 1 && plan.items[0].kind == CRSYNC_TOKEN_LITERAL && plan.items[0].len == 1u,
             "empty signature plans one literal");
    crsync_tokens_free(&plan);
    crsync_raw_free(arena);
}

static void selftest_glob(void) {
    st_check(crsync_glob_match("*.log", "app.log") == 1, "glob *.log matches app.log");
    st_check(crsync_glob_match("*.log", "dir/app.log") == 0, "glob * does not cross slash");
    st_check(crsync_glob_match("**/*.log", "a/b/app.log") == 1, "glob ** crosses directories");
    st_check(crsync_glob_match("**/*.log", "app.log") == 1, "glob **/ matches zero directories");
    st_check(crsync_glob_match("build/**", "build/x/y.o") == 1, "glob trailing **");
    st_check(crsync_glob_match("file?.txt", "file1.txt") == 1 && crsync_glob_match("file?.txt", "file10.txt") == 0,
             "glob ? matches one character");
    st_check(crsync_glob_match("[ab]x", "ax") == 1 && crsync_glob_match("[!ab]x", "ax") == 0, "glob character classes");
    {
        crsync_opts o;
        crsync_opts_init(&o);
        crsync_opts_add_exclude(&o, "*.tmp");
        crsync_opts_add_exclude(&o, "cache/");
        crsync_opts_add_exclude(&o, "docs/private/*.md");
        st_check(crsync_is_excluded(&o, "a/b/x.tmp", 0) == 1, "exclude basename pattern");
        st_check(crsync_is_excluded(&o, "cache", 1) == 1 && crsync_is_excluded(&o, "cache", 0) == 0,
                 "exclude trailing slash only matches directories");
        st_check(crsync_is_excluded(&o, "docs/private/notes.md", 0) == 1 &&
                     crsync_is_excluded(&o, "docs/public/notes.md", 0) == 0,
                 "exclude path pattern");
        crsync_opts_free(&o);
    }
    st_check(crsync_relpath_ok("a/b/c.txt") == 1, "relative path accepted");
    st_check(crsync_relpath_ok("../escape") == 0, "parent traversal rejected");
    st_check(crsync_relpath_ok("/abs") == 0, "absolute path rejected");
    st_check(crsync_relpath_ok("a/../../b") == 0, "embedded traversal rejected");
    st_check(crsync_relpath_ok("a//b") == 0 && crsync_relpath_ok("a/./b") == 0, "empty and dot segments rejected");
}

static void selftest_protocol(void) {
    int fds[2];
    crsync_writer w;
    crsync_reader r;
    crsync_buf out;
    crsync_buf in;
    if (pipe(fds) != 0) {
        st_check(0, "protocol pipe");
        return;
    }
    crsync_writer_init(&w, fds[1]);
    crsync_reader_init(&r, fds[0]);
    crsync_buf_init(&out);
    crsync_buf_init(&in);
    crsync_buf_put_str(&out, "hello/world");
    crsync_buf_put_u64(&out, 0x0102030405060708ULL);
    crsync_buf_put_u32(&out, 0xDEADBEEFu);
    crsync_send_msg(&w, CRSYNC_MSG_S_FILE, &out);
    crsync_buf_reset(&out);
    crsync_buf_put_u32(&out, 12345u);
    crsync_send_msg(&w, CRSYNC_MSG_R_SIG, &out);
    crsync_writer_flush(&w);
    {
        uint8_t type = 0;
        crsync_cur cur;
        CPLUS_NULLABLE char *s = (char *)0;
        uint64_t v = 0;
        uint32_t u = 0;
        int ok = crsync_read_msg(&r, &type, &in) == 0 && type == CRSYNC_MSG_S_FILE;
        crsync_cur_init(&cur, in.data, in.len);
        ok = ok && crsync_cur_get_str(&cur, &s) == 0 && strcmp(s, "hello/world") == 0;
        ok = ok && crsync_cur_get_u64(&cur, &v) == 0 && v == 0x0102030405060708ULL;
        ok = ok && crsync_cur_get_u32(&cur, &u) == 0 && u == 0xDEADBEEFu;
        crsync_raw_free(s);
        st_check(ok, "framed message round trip");
        ok = crsync_read_msg(&r, &type, &in) == 0 && type == CRSYNC_MSG_R_SIG;
        crsync_cur_init(&cur, in.data, in.len);
        ok = ok && crsync_cur_get_u32(&cur, &u) == 0 && u == 12345u;
        st_check(ok, "second framed message round trip");
    }
    crsync_buf_free(&out);
    crsync_buf_free(&in);
    crsync_writer_free(&w);
    close(fds[0]);
    close(fds[1]);
}

static int crsync_selftest(void) {
    st_checks = 0;
    st_failures = 0;
    printf("crsync selftest: unit checks\n");
    selftest_sha256();
    selftest_rolling();
    selftest_delta();
    selftest_glob();
    selftest_protocol();
    printf("selftest: %d checks, %d failed\n", st_checks, st_failures);
    return st_failures == 0 ? 0 : 1;
}

/* ------------------------------------------------------------------ */
/* Sender                                                              */
/* ------------------------------------------------------------------ */

typedef struct sender_ctx {
    crsync_writer w;
    crsync_reader r;
    const crsync_opts *opts;
    uint64_t total_size;
    uint64_t literal_bytes;
    uint64_t matched_blocks;
    uint64_t matched_bytes;
    uint64_t files_sent;
    uint64_t files_skipped;
    uint64_t files_seen;
    int failed;
} sender_ctx;

static int sender_read_message(sender_ctx *s, uint8_t *type, crsync_buf *payload) {
    int rc = crsync_read_msg(&s->r, type, payload);
    if (rc == -1) {
        fprintf(stderr, "crsync: connection closed by receiver\n");
        s->failed = 1;
        return -1;
    }
    if (rc == -2) {
        fprintf(stderr, "crsync: malformed frame from receiver\n");
        s->failed = 1;
        return -1;
    }
    if (*type == CRSYNC_MSG_R_ABORT) {
        crsync_cur cur;
        CPLUS_NULLABLE char *msg = (char *)0;
        crsync_cur_init(&cur, payload->data, payload->len);
        if (crsync_cur_get_str(&cur, &msg) == 0) {
            fprintf(stderr, "crsync: receiver aborted: %s\n", msg);
            crsync_raw_free(msg);
        } else {
            fprintf(stderr, "crsync: receiver aborted\n");
        }
        s->failed = 1;
        return -1;
    }
    return 0;
}

static int sender_send_file(sender_ctx *s, const char *fs_path, const char *rel) {
    crsync_map m;
    struct stat st;
    uint64_t flen = 0;
    crsync_buf p;
    crsync_buf reply;
    uint8_t type = 0;
    uint32_t mode;
    int64_t mtime;
    int rc;
    int i;
    (void)i;

    rc = crsync_map_open(&m, fs_path);
    if (rc != 0) {
        if (rc == -2) {
            crsync_warn("skipping non-regular file %s", rel);
            return 0;
        }
        crsync_warn("cannot open source file %s", fs_path);
        s->failed = 1;
        return -1;
    }
    if (stat(fs_path, &st) != 0) {
        crsync_map_close(&m);
        crsync_warn("cannot stat source file %s", fs_path);
        s->failed = 1;
        return -1;
    }
    mode = (uint32_t)(st.st_mode & 07777);
    mtime = crsync_stat_mtime_ns(&st);
    flen = m.len;
    s->files_seen += 1;
    s->total_size += flen;

    crsync_buf_init(&p);
    crsync_buf_put_str(&p, rel);
    crsync_buf_put_u64(&p, m.len);
    crsync_buf_put_u32(&p, mode);
    crsync_buf_put_u64(&p, (uint64_t)mtime);
    if (crsync_send_msg(&s->w, CRSYNC_MSG_S_FILE, &p) != 0) {
        crsync_buf_free(&p);
        crsync_map_close(&m);
        crsync_warn("write failed while announcing %s", rel);
        s->failed = 1;
        return -1;
    }
    crsync_buf_free(&p);

    crsync_buf_init(&reply);
    if (sender_read_message(s, &type, &reply) != 0) {
        crsync_buf_free(&reply);
        crsync_map_close(&m);
        return -1;
    }
    if (type == CRSYNC_MSG_R_SKIP) {
        crsync_buf_free(&reply);
        crsync_map_close(&m);
        s->files_skipped += 1;
        if (s->opts->verbose)
            printf("%s is up to date (%llu bytes)\n", rel, (unsigned long long)flen);
        return 0;
    }
    if (type != CRSYNC_MSG_R_SIG) {
        fprintf(stderr, "crsync: unexpected message %u from receiver\n", (unsigned)type);
        crsync_buf_free(&reply);
        crsync_map_close(&m);
        s->failed = 1;
        return -1;
    }
    {
        crsync_cur cur;
        uint32_t sig_bs = 0;
        uint32_t sig_count = 0;
        crsync_signature sig;
        crsync_token_vec plan;
        uint64_t literal = 0;
        uint64_t matched = 0;
        uint64_t matched_bytes = 0;
        uint64_t i2;
        uint8_t digest[CRSYNC_DIGEST_LEN];
        int ok = 1;

        crsync_cur_init(&cur, reply.data, reply.len);
        if (crsync_cur_get_u32(&cur, &sig_bs) != 0 || crsync_cur_get_u32(&cur, &sig_count) != 0) {
            fprintf(stderr, "crsync: truncated signature for %s\n", rel);
            crsync_buf_free(&reply);
            crsync_map_close(&m);
            s->failed = 1;
            return -1;
        }
        if (sig_bs > CRSYNC_MAX_BLOCK_SIZE || sig_count > (64u * 1024u * 1024u)) {
            fprintf(stderr, "crsync: bad signature parameters for %s\n", rel);
            crsync_buf_free(&reply);
            crsync_map_close(&m);
            s->failed = 1;
            return -1;
        }
        sig.block_size = sig_bs;
        sig.count = sig_count;
        sig.blocks = (crsync_block_sig *)0;
        if (sig_count > 0) {
            uint32_t b;
            sig.blocks = (crsync_block_sig *)crsync_raw_alloc((size_t)sig_count * sizeof(crsync_block_sig));
            if (sig.blocks == (crsync_block_sig *)0) {
                fprintf(stderr, "crsync: out of memory reading signature\n");
                crsync_buf_free(&reply);
                crsync_map_close(&m);
                s->failed = 1;
                return -1;
            }
            for (b = 0; b < sig_count; b++) {
                if (crsync_cur_get_u32(&cur, &sig.blocks[b].weak) != 0 ||
                    crsync_cur_get_u32(&cur, &sig.blocks[b].len) != 0 ||
                    crsync_cur_get_bytes(&cur, sig.blocks[b].strong, CRSYNC_DIGEST_LEN) != 0) {
                    fprintf(stderr, "crsync: truncated block signature for %s\n", rel);
                    ok = 0;
                    break;
                }
            }
        }
        crsync_buf_free(&reply);
        if (!ok) {
            crsync_sig_free(&sig);
            crsync_map_close(&m);
            s->failed = 1;
            return -1;
        }
        if (crsync_delta_plan(m.data, m.len, &sig, &plan) != 0) {
            fprintf(stderr, "crsync: out of memory planning delta for %s\n", rel);
            crsync_sig_free(&sig);
            crsync_map_close(&m);
            s->failed = 1;
            return -1;
        }
        for (i2 = 0; i2 < plan.count && ok; i2++) {
            const crsync_token *t = &plan.items[i2];
            if (t->kind == CRSYNC_TOKEN_COPY) {
                crsync_buf_put_u32(&p, t->block);
                crsync_buf_put_u32(&p, t->count);
                if (crsync_send_msg(&s->w, CRSYNC_MSG_S_COPY, &p) != 0)
                    ok = 0;
                crsync_buf_reset(&p);
                matched += t->count;
                {
                    uint32_t kb;
                    for (kb = 0; kb < t->count; kb++)
                        matched_bytes += sig.blocks[t->block + kb].len;
                }
            } else {
                uint32_t done = 0;
                while (done < t->len && ok) {
                    uint32_t chunk = t->len - done;
                    if (chunk > CRSYNC_LITERAL_CHUNK)
                        chunk = CRSYNC_LITERAL_CHUNK;
                    crsync_buf_reset(&p);
                    crsync_buf_put_bytes(&p, m.data + t->offset + done, chunk);
                    if (crsync_send_msg(&s->w, CRSYNC_MSG_S_LITERAL, &p) != 0)
                        ok = 0;
                    done += chunk;
                }
                literal += t->len;
                crsync_buf_reset(&p);
            }
        }
        crsync_buf_free(&p);
        if (ok) {
            crsync_buf_init(&p);
            crsync_sha256_once(m.data, (size_t)m.len, digest);
            crsync_buf_put_u64(&p, m.len);
            crsync_buf_put_bytes(&p, digest, CRSYNC_DIGEST_LEN);
            if (crsync_send_msg(&s->w, CRSYNC_MSG_S_END_FILE, &p) != 0)
                ok = 0;
            crsync_buf_free(&p);
        }
        crsync_tokens_free(&plan);
        crsync_sig_free(&sig);
        crsync_map_close(&m);
        if (!ok) {
            crsync_warn("write failed while sending %s", rel);
            s->failed = 1;
            return -1;
        }
        crsync_buf_init(&reply);
        if (sender_read_message(s, &type, &reply) != 0) {
            crsync_buf_free(&reply);
            return -1;
        }
        crsync_buf_free(&reply);
        if (type != CRSYNC_MSG_R_ACK) {
            fprintf(stderr, "crsync: receiver did not acknowledge %s (message %u)\n", rel, (unsigned)type);
            s->failed = 1;
            return -1;
        }
        s->files_sent += 1;
        s->literal_bytes += literal;
        s->matched_blocks += matched;
        s->matched_bytes += matched_bytes;
        if (s->opts->verbose) {
            double pct = flen > 0 ? (100.0 * (double)matched_bytes) / (double)flen : 0.0;
            printf("%s  %llu bytes  literal %llu, matched %llu blocks (%llu bytes, %.1f%% reused)\n",
                   rel, (unsigned long long)flen, (unsigned long long)literal,
                   (unsigned long long)matched, (unsigned long long)matched_bytes, pct);
        }
        return 0;
    }
}

static int sender_compare_names(const void *a, const void *b) {
    const char *const *sa = (const char *const *)a;
    const char *const *sb = (const char *const *)b;
    return strcmp(*sa, *sb);
}

static int sender_send_dir(sender_ctx *s, const char *rel, const struct stat *st) {
    crsync_buf p;
    crsync_buf_init(&p);
    crsync_buf_put_str(&p, rel);
    crsync_buf_put_u32(&p, (uint32_t)(st->st_mode & 07777));
    crsync_buf_put_u64(&p, (uint64_t)crsync_stat_mtime_ns(st));
    if (crsync_send_msg(&s->w, CRSYNC_MSG_S_DIR, &p) != 0) {
        crsync_buf_free(&p);
        s->failed = 1;
        crsync_warn("write failed announcing directory %s", rel);
        return -1;
    }
    crsync_buf_free(&p);
    return 0;
}

static int sender_send_link(sender_ctx *s, const char *rel, const char *fs_path) {
    char *target = (char *)crsync_raw_alloc(4097u);
    ssize_t n;
    crsync_buf p;
    if (target == (char *)0) {
        s->failed = 1;
        return -1;
    }
    n = readlink(fs_path, target, 4096u);
    if (n < 0) {
        crsync_warn("cannot read symlink %s", rel);
        crsync_raw_free(target);
        return 0;
    }
    target[n] = '\0';
    crsync_buf_init(&p);
    crsync_buf_put_str(&p, rel);
    crsync_buf_put_str(&p, target);
    if (crsync_send_msg(&s->w, CRSYNC_MSG_S_LINK, &p) != 0) {
        crsync_buf_free(&p);
        s->failed = 1;
        crsync_warn("write failed announcing symlink %s", rel);
        return -1;
    }
    crsync_buf_free(&p);
    crsync_raw_free(target);
    s->files_seen += 1;
    return 0;
}

static int sender_walk(sender_ctx *s, const char *fs_dir, const char *rel_dir) {
    DIR *d = opendir(fs_dir);
    struct dirent *e;
    char **names;
    size_t count = 0;
    size_t cap = 32u;
    size_t i;
    if (d == (DIR *)0) {
        crsync_warn("cannot read directory %s", fs_dir);
        s->failed = 1;
        return -1;
    }
    names = (char **)crsync_raw_alloc(cap * sizeof(char *));
    if (names == (char **)0) {
        closedir(d);
        s->failed = 1;
        return -1;
    }
    while ((e = readdir(d)) != (struct dirent *)0) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
            continue;
        if (count == cap) {
            size_t next = cap * 2u;
            char **grown = (char **)crsync_raw_realloc(names, next * sizeof(char *));
            if (grown == (char **)0)
                break;
            names = grown;
            cap = next;
        }
        names[count] = crsync_strdup(e->d_name);
        if (names[count] != (char *)0)
            count += 1u;
    }
    closedir(d);
    if (count > 1)
        qsort(names, count, sizeof(char *), sender_compare_names);
    for (i = 0; i < count && !s->failed; i++) {
        char *fs_path = crsync_join(fs_dir, names[i]);
        char *rel = rel_dir[0] != '\0' ? crsync_join(rel_dir, names[i]) : crsync_strdup(names[i]);
        struct stat st;
        if (fs_path == (char *)0 || rel == (char *)0) {
            crsync_raw_free(fs_path);
            crsync_raw_free(rel);
            s->failed = 1;
            break;
        }
        if (lstat(fs_path, &st) != 0) {
            crsync_warn("cannot stat %s", fs_path);
            crsync_raw_free(fs_path);
            crsync_raw_free(rel);
            continue;
        }
        if (S_ISDIR(st.st_mode)) {
            if (crsync_is_excluded(s->opts, rel, 1)) {
                crsync_raw_free(fs_path);
                crsync_raw_free(rel);
                continue;
            }
            if (s->opts->recursive) {
                if (sender_send_dir(s, rel, &st) == 0)
                    sender_walk(s, fs_path, rel);
            } else if (s->opts->verbose) {
                printf("skipping directory %s (use -r)\n", rel);
            }
        } else if (S_ISREG(st.st_mode)) {
            if (!crsync_is_excluded(s->opts, rel, 0))
                sender_send_file(s, fs_path, rel);
        } else if (S_ISLNK(st.st_mode)) {
            if (!crsync_is_excluded(s->opts, rel, 0)) {
                if (s->opts->preserve_links)
                    sender_send_link(s, rel, fs_path);
                else if (!s->opts->quiet)
                    fprintf(stderr, "crsync: skipping symlink %s (use -l)\n", rel);
            }
        } else if (s->opts->verbose) {
            printf("skipping special file %s\n", rel);
        }
        crsync_raw_free(fs_path);
        crsync_raw_free(rel);
    }
    for (i = 0; i < count; i++)
        crsync_raw_free(names[i]);
    crsync_raw_free(names);
    return s->failed ? -1 : 0;
}

/* Announce one source argument (file or directory) with rsync trailing-slash
 * semantics.  Returns 0 or -1 on failure. */
static int sender_send_source(sender_ctx *s, const char *src,
                             CPLUS_NULLABLE const char *name_override) {
    struct stat st;
    size_t len = strlen(src);
    int trailing = len > 1u && src[len - 1] == '/';
    char *clean;
    if (lstat(src, &st) != 0) {
        crsync_warn("source not found: %s", src);
        s->failed = 1;
        return -1;
    }
    clean = crsync_strdup(src);
    if (clean == (char *)0) {
        s->failed = 1;
        return -1;
    }
    while (len > 1u && clean[len - 1] == '/')
        clean[--len] = '\0';
    if (S_ISDIR(st.st_mode)) {
        const char *base = strrchr(clean, '/');
        base = base != (const char *)0 ? base + 1 : clean;
        if (name_override != (const char *)0)
            base = name_override;
        if (!s->opts->recursive) {
            if (!s->opts->quiet)
                fprintf(stderr, "crsync: skipping directory %s (use -r)\n", clean);
            crsync_raw_free(clean);
            return 0;
        }
        if (trailing || name_override != (const char *)0) {
            sender_walk(s, clean, "");
        } else {
            if (strcmp(base, ".") == 0 || base[0] == '\0') {
                sender_walk(s, clean, "");
            } else if (!crsync_is_excluded(s->opts, base, 1)) {
                if (sender_send_dir(s, base, &st) == 0)
                    sender_walk(s, clean, base);
            }
        }
    } else if (S_ISREG(st.st_mode)) {
        const char *base = name_override;
        if (base == (const char *)0) {
            const char *slash = strrchr(clean, '/');
            base = slash != (const char *)0 ? slash + 1 : clean;
        }
        if (!crsync_is_excluded(s->opts, base, 0))
            sender_send_file(s, clean, base);
    } else if (S_ISLNK(st.st_mode)) {
        const char *base = name_override;
        if (base == (const char *)0) {
            const char *slash = strrchr(clean, '/');
            base = slash != (const char *)0 ? slash + 1 : clean;
        }
        if (s->opts->preserve_links) {
            sender_send_link(s, base, clean);
        } else if (!s->opts->quiet) {
            fprintf(stderr, "crsync: skipping symlink %s (use -l)\n", clean);
        }
    } else {
        crsync_warn("skipping special file %s", clean);
    }
    crsync_raw_free(clean);
    return s->failed ? -1 : 0;
}

/* ------------------------------------------------------------------ */
/* Receiver                                                            */
/* ------------------------------------------------------------------ */

typedef struct receiver_dir {
    char *path;
    uint32_t mode;
    int64_t mtime;
} receiver_dir;

typedef struct receiver_ctx {
    const crsync_opts *opts;
    const char *dest;
    crsync_reader r;
    crsync_writer w;
    crsync_set seen;
    receiver_dir *dirs;
    size_t dir_count;
    size_t dir_cap;
    uint64_t files_written;
    uint64_t files_skipped;
    uint64_t files_deleted;
    uint64_t links_created;
    uint64_t bytes_written;
    uint64_t tmp_seq;
    int failed;
} receiver_ctx;

static int receiver_send_abort(receiver_ctx *st, const char *msg) {
    crsync_buf p;
    fprintf(stderr, "crsync: receiver: %s\n", msg);
    crsync_buf_init(&p);
    crsync_buf_put_str(&p, msg);
    crsync_send_msg(&st->w, CRSYNC_MSG_R_ABORT, &p);
    crsync_buf_free(&p);
    st->failed = 1;
    return -1;
}

static int receiver_record_dir(receiver_ctx *st, const char *rel, uint32_t mode, int64_t mtime) {
    char *copy;
    if (st->dir_count == st->dir_cap) {
        size_t next = st->dir_cap == 0 ? 32u : st->dir_cap * 2u;
        receiver_dir *grown = (receiver_dir *)crsync_raw_realloc(st->dirs, next * sizeof(receiver_dir));
        if (grown == (receiver_dir *)0)
            return -1;
        st->dirs = grown;
        st->dir_cap = next;
    }
    copy = crsync_strdup(rel);
    if (copy == (char *)0)
        return -1;
    st->dirs[st->dir_count].path = copy;
    st->dirs[st->dir_count].mode = mode;
    st->dirs[st->dir_count].mtime = mtime;
    st->dir_count += 1u;
    return 0;
}

static int receiver_handle_dir(receiver_ctx *st, crsync_cur *cur) {
    CPLUS_NULLABLE char *rel = (char *)0;
    uint32_t mode = 0;
    uint64_t mtime = 0;
    CPLUS_NULLABLE char *full;
    if (crsync_cur_get_str(cur, &rel) != 0 || crsync_cur_get_u32(cur, &mode) != 0 ||
        crsync_cur_get_u64(cur, &mtime) != 0) {
        crsync_raw_free(rel);
        return receiver_send_abort(st, "malformed directory message");
    }
    if (!crsync_relpath_ok(rel)) {
        crsync_raw_free(rel);
        return receiver_send_abort(st, "unsafe path in directory message");
    }
    if (crsync_set_add(&st->seen, rel) != 0) {
        crsync_raw_free(rel);
        return receiver_send_abort(st, "out of memory");
    }
    if (receiver_record_dir(st, rel, mode, (int64_t)mtime) != 0) {
        crsync_raw_free(rel);
        return receiver_send_abort(st, "out of memory");
    }
    full = crsync_join(st->dest, rel);
    if (full == (char *)0) {
        crsync_raw_free(rel);
        return receiver_send_abort(st, "out of memory");
    }
    if (!st->opts->dry_run) {
        if (crsync_mkdir_p(full) != 0) {
            crsync_raw_free(full);
            crsync_raw_free(rel);
            return receiver_send_abort(st, "cannot create destination directory");
        }
    }
    crsync_raw_free(full);
    crsync_raw_free(rel);
    return 0;
}

static int receiver_handle_link(receiver_ctx *st, crsync_cur *cur) {
    CPLUS_NULLABLE char *rel = (char *)0;
    CPLUS_NULLABLE char *target = (char *)0;
    char *full;
    struct stat sb;
    if (crsync_cur_get_str(cur, &rel) != 0 || crsync_cur_get_str(cur, &target) != 0) {
        crsync_raw_free(rel);
        crsync_raw_free(target);
        return receiver_send_abort(st, "malformed symlink message");
    }
    if (!crsync_relpath_ok(rel)) {
        crsync_raw_free(rel);
        crsync_raw_free(target);
        return receiver_send_abort(st, "unsafe path in symlink message");
    }
    if (crsync_set_add(&st->seen, rel) != 0) {
        crsync_raw_free(rel);
        crsync_raw_free(target);
        return receiver_send_abort(st, "out of memory");
    }
    full = crsync_join(st->dest, rel);
    if (full == (char *)0) {
        crsync_raw_free(rel);
        crsync_raw_free(target);
        return receiver_send_abort(st, "out of memory");
    }
    if (st->opts->dry_run) {
        st->links_created += 1;
        crsync_raw_free(full);
        crsync_raw_free(rel);
        crsync_raw_free(target);
        return 0;
    }
    if (crsync_mkdir_parent(full) != 0) {
        crsync_raw_free(full);
        crsync_raw_free(rel);
        crsync_raw_free(target);
        return receiver_send_abort(st, "cannot create parent directory for symlink");
    }
    if (lstat(full, &sb) == 0) {
        if (S_ISDIR(sb.st_mode)) {
            crsync_raw_free(full);
            crsync_raw_free(rel);
            crsync_raw_free(target);
            return receiver_send_abort(st, "cannot replace a directory with a symlink");
        }
        unlink(full);
    }
    if (symlink(target, full) != 0) {
        crsync_raw_free(full);
        crsync_raw_free(rel);
        crsync_raw_free(target);
        return receiver_send_abort(st, "cannot create symlink");
    }
    st->links_created += 1;
    crsync_raw_free(full);
    crsync_raw_free(rel);
    crsync_raw_free(target);
    return 0;
}

static int receiver_handle_file(receiver_ctx *st, crsync_cur *cur) {
    CPLUS_NULLABLE char *rel = (char *)0;
    uint64_t size = 0;
    uint32_t mode = 0;
    uint64_t mtime = 0;
    CPLUS_NULLABLE char *full = (char *)0;
    CPLUS_NULLABLE char *tmp = (char *)0;
    crsync_map old;
    struct stat ost;
    struct stat dst;
    int have_old = 0;
    int64_t old_mtime = 0;
    crsync_signature sig;
    crsync_buf p;
    crsync_buf msg;
    int out_fd = -1;
    uint64_t produced = 0;
    crsync_sha256 sha;
    char tmpname[128];

    if (crsync_cur_get_str(cur, &rel) != 0 || crsync_cur_get_u64(cur, &size) != 0 ||
        crsync_cur_get_u32(cur, &mode) != 0 || crsync_cur_get_u64(cur, &mtime) != 0) {
        crsync_raw_free(rel);
        return receiver_send_abort(st, "malformed file message");
    }
    if (!crsync_relpath_ok(rel)) {
        crsync_raw_free(rel);
        return receiver_send_abort(st, "unsafe path in file message");
    }
    if (crsync_set_add(&st->seen, rel) != 0) {
        crsync_raw_free(rel);
        return receiver_send_abort(st, "out of memory");
    }
    full = crsync_join(st->dest, rel);
    if (full == (char *)0) {
        crsync_raw_free(rel);
        return receiver_send_abort(st, "out of memory");
    }
    memset(&sig, 0, sizeof(crsync_signature));
    memset(&old, 0, sizeof(crsync_map));
    old.fd = -1;
    {
        int mrc = crsync_map_open(&old, full);
        if (mrc == 0) {
            have_old = 1;
            if (fstat(old.fd, &ost) == 0)
                old_mtime = crsync_stat_mtime_ns(&ost);
        } else if (mrc == -2) {
            if (lstat(full, &dst) == 0 && S_ISDIR(dst.st_mode)) {
                crsync_raw_free(full);
                crsync_raw_free(rel);
                return receiver_send_abort(st, "destination path is a directory");
            }
        } else if (mrc == -3) {
            crsync_raw_free(full);
            crsync_raw_free(rel);
            return receiver_send_abort(st, "cannot read existing destination file");
        }
    }

    /* Quick check: same size and mtime means "already there". */
    if (have_old && !st->opts->checksum && !st->opts->whole_file && old.len == size &&
        old_mtime == (int64_t)mtime) {
        crsync_buf_init(&p);
        crsync_send_msg(&st->w, CRSYNC_MSG_R_SKIP, &p);
        crsync_buf_free(&p);
        crsync_map_close(&old);
        st->files_skipped += 1;
        crsync_raw_free(full);
        crsync_raw_free(rel);
        return 0;
    }

    /* Build the block signature the sender matches against. */
    crsync_buf_init(&p);
    if (st->opts->whole_file || !have_old || old.len == 0) {
        uint32_t bs = st->opts->block_size != 0 ? st->opts->block_size : crsync_choose_block_size(size);
        crsync_buf_put_u32(&p, bs);
        crsync_buf_put_u32(&p, 0);
        if (crsync_send_msg(&st->w, CRSYNC_MSG_R_SIG, &p) != 0) {
            crsync_buf_free(&p);
            crsync_map_close(&old);
            crsync_raw_free(full);
            crsync_raw_free(rel);
            return receiver_send_abort(st, "cannot send signature");
        }
    } else {
        uint32_t bs = st->opts->block_size != 0 ? st->opts->block_size : crsync_choose_block_size(old.len);
        uint32_t b;
        if (crsync_sig_build(old.data, old.len, bs, &sig) != 0) {
            crsync_buf_free(&p);
            crsync_map_close(&old);
            crsync_raw_free(full);
            crsync_raw_free(rel);
            return receiver_send_abort(st, "cannot build block signature");
        }
        crsync_buf_put_u32(&p, sig.block_size);
        crsync_buf_put_u32(&p, sig.count);
        for (b = 0; b < sig.count; b++) {
            crsync_buf_put_u32(&p, sig.blocks[b].weak);
            crsync_buf_put_u32(&p, sig.blocks[b].len);
            crsync_buf_put_bytes(&p, sig.blocks[b].strong, CRSYNC_DIGEST_LEN);
        }
        if (crsync_send_msg(&st->w, CRSYNC_MSG_R_SIG, &p) != 0) {
            crsync_buf_free(&p);
            crsync_sig_free(&sig);
            crsync_map_close(&old);
            crsync_raw_free(full);
            crsync_raw_free(rel);
            return receiver_send_abort(st, "cannot send signature");
        }
    }
    crsync_buf_free(&p);

    /* Prepare the output (temp file next to the target, or nothing on dry-run). */
    if (!st->opts->dry_run) {
        const char *slash;
        CPLUS_NULLABLE char *dir = (char *)0;
        if (crsync_mkdir_parent(full) != 0) {
            crsync_sig_free(&sig);
            crsync_map_close(&old);
            crsync_raw_free(full);
            crsync_raw_free(rel);
            return receiver_send_abort(st, "cannot create destination directory");
        }
        slash = strrchr(full, '/');
        if (slash != (const char *)0) {
            dir = (char *)crsync_raw_alloc((size_t)(slash - full) + 1u);
            if (dir != (char *)0) {
                memcpy(dir, full, (size_t)(slash - full));
                dir[slash - full] = '\0';
            }
        }
        snprintf(tmpname, sizeof(tmpname), ".crsync.tmp.%ld.%llu", (long)getpid(),
                 (unsigned long long)st->tmp_seq);
        st->tmp_seq += 1;
        tmp = crsync_join(dir != (char *)0 ? dir : ".", tmpname);
        crsync_raw_free(dir);
        if (tmp == (char *)0) {
            crsync_sig_free(&sig);
            crsync_map_close(&old);
            crsync_raw_free(full);
            crsync_raw_free(rel);
            return receiver_send_abort(st, "out of memory");
        }
        out_fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (out_fd < 0) {
            crsync_raw_free(tmp);
            crsync_sig_free(&sig);
            crsync_map_close(&old);
            crsync_raw_free(full);
            crsync_raw_free(rel);
            return receiver_send_abort(st, "cannot create temporary file");
        }
    }
    crsync_sha256_init(&sha);

    /* Receive tokens until S_END_FILE. */
    for (;;) {
        uint8_t type = 0;
        int rc;
        crsync_buf_init(&msg);
        rc = crsync_read_msg(&st->r, &type, &msg);
        if (rc != 0) {
            crsync_buf_free(&msg);
            if (out_fd >= 0)
                close(out_fd);
            if (tmp != (char *)0)
                unlink(tmp);
            crsync_raw_free(tmp);
            crsync_sig_free(&sig);
            crsync_map_close(&old);
            crsync_raw_free(full);
            crsync_raw_free(rel);
            return receiver_send_abort(st, "truncated token stream");
        }
        if (type == CRSYNC_MSG_S_LITERAL) {
            if (produced + msg.len > size) {
                crsync_buf_free(&msg);
                if (out_fd >= 0)
                    close(out_fd);
                if (tmp != (char *)0)
                    unlink(tmp);
                crsync_raw_free(tmp);
                crsync_sig_free(&sig);
                crsync_map_close(&old);
                crsync_raw_free(full);
                crsync_raw_free(rel);
                return receiver_send_abort(st, "literal data exceeds declared file size");
            }
            crsync_sha256_update(&sha, msg.data, msg.len);
            if (out_fd >= 0 && crsync_write_all(out_fd, msg.data, msg.len) != 0) {
                crsync_buf_free(&msg);
                close(out_fd);
                unlink(tmp);
                crsync_raw_free(tmp);
                crsync_sig_free(&sig);
                crsync_map_close(&old);
                crsync_raw_free(full);
                crsync_raw_free(rel);
                return receiver_send_abort(st, "write error");
            }
            produced += msg.len;
        } else if (type == CRSYNC_MSG_S_COPY) {
            crsync_cur c2;
            uint32_t block = 0;
            uint32_t count = 0;
            int ok = 1;
            crsync_cur_init(&c2, msg.data, msg.len);
            if (crsync_cur_get_u32(&c2, &block) != 0 || crsync_cur_get_u32(&c2, &count) != 0) {
                ok = 0;
            }
            if (ok && sig.count == 0) {
                ok = 0;
            } else if (ok && (block >= sig.count || count > sig.count - block)) {
                ok = 0;
            }
            if (ok) {
                uint32_t j;
                for (j = 0; j < count; j++) {
                    uint64_t off = (uint64_t)(block + j) * (uint64_t)sig.block_size;
                    uint64_t blen = old.len - off;
                    if (blen > sig.block_size)
                        blen = sig.block_size;
                    crsync_sha256_update(&sha, old.data + off, (size_t)blen);
                    if (produced + blen > size) {
                        ok = 0;
                        break;
                    }
                    if (out_fd >= 0 && crsync_write_all(out_fd, old.data + off, (size_t)blen) != 0) {
                        ok = 0;
                        break;
                    }
                    produced += blen;
                }
            }
            if (!ok) {
                crsync_buf_free(&msg);
                if (out_fd >= 0)
                    close(out_fd);
                if (tmp != (char *)0)
                    unlink(tmp);
                crsync_raw_free(tmp);
                crsync_sig_free(&sig);
                crsync_map_close(&old);
                crsync_raw_free(full);
                crsync_raw_free(rel);
                return receiver_send_abort(st, "invalid copy token");
            }
        } else if (type == CRSYNC_MSG_S_END_FILE) {
            crsync_cur c2;
            uint64_t declared = 0;
            uint8_t expected[CRSYNC_DIGEST_LEN];
            uint8_t actual[CRSYNC_DIGEST_LEN];
            crsync_cur_init(&c2, msg.data, msg.len);
            crsync_sha256_final(&sha, actual);
            if (crsync_cur_get_u64(&c2, &declared) != 0 ||
                crsync_cur_get_bytes(&c2, expected, CRSYNC_DIGEST_LEN) != 0) {
                crsync_buf_free(&msg);
                if (out_fd >= 0)
                    close(out_fd);
                if (tmp != (char *)0)
                    unlink(tmp);
                crsync_raw_free(tmp);
                crsync_sig_free(&sig);
                crsync_map_close(&old);
                crsync_raw_free(full);
                crsync_raw_free(rel);
                return receiver_send_abort(st, "malformed end-of-file message");
            }
            if (produced != size || declared != size ||
                memcmp(actual, expected, CRSYNC_DIGEST_LEN) != 0) {
                crsync_buf_free(&msg);
                if (out_fd >= 0)
                    close(out_fd);
                if (tmp != (char *)0)
                    unlink(tmp);
                crsync_raw_free(tmp);
                crsync_sig_free(&sig);
                crsync_map_close(&old);
                crsync_raw_free(full);
                crsync_raw_free(rel);
                return receiver_send_abort(st, "integrity check failed");
            }
            crsync_buf_free(&msg);
            break;
        } else if (type == CRSYNC_MSG_S_ERROR) {
            crsync_buf_free(&msg);
            if (out_fd >= 0)
                close(out_fd);
            if (tmp != (char *)0)
                unlink(tmp);
            crsync_raw_free(tmp);
            crsync_sig_free(&sig);
            crsync_map_close(&old);
            crsync_raw_free(full);
            crsync_raw_free(rel);
            return receiver_send_abort(st, "sender reported an error");
        } else {
            crsync_buf_free(&msg);
            if (out_fd >= 0)
                close(out_fd);
            if (tmp != (char *)0)
                unlink(tmp);
            crsync_raw_free(tmp);
            crsync_sig_free(&sig);
            crsync_map_close(&old);
            crsync_raw_free(full);
            crsync_raw_free(rel);
            return receiver_send_abort(st, "unexpected message while receiving a file");
        }
        crsync_buf_free(&msg);
    }

    if (!st->opts->dry_run) {
        if (st->opts->preserve_perms)
            (void)fchmod(out_fd, (mode_t)(mode & 07777));
        else
            (void)fchmod(out_fd, (mode_t)0644);
        if (st->opts->preserve_times)
            (void)crsync_set_fd_times(out_fd, (int64_t)mtime);
        if (close(out_fd) != 0) {
            unlink(tmp);
            crsync_raw_free(tmp);
            crsync_sig_free(&sig);
            crsync_map_close(&old);
            crsync_raw_free(full);
            crsync_raw_free(rel);
            return receiver_send_abort(st, "cannot close temporary file");
        }
        out_fd = -1;
        if (rename(tmp, full) != 0) {
            unlink(tmp);
            crsync_raw_free(tmp);
            crsync_sig_free(&sig);
            crsync_map_close(&old);
            crsync_raw_free(full);
            crsync_raw_free(rel);
            return receiver_send_abort(st, "cannot rename temporary file into place");
        }
        crsync_raw_free(tmp);
        tmp = (char *)0;
    } else if (st->opts->preserve_perms || st->opts->preserve_times) {
        /* nothing written on dry-run */
    }
    if (have_old)
        crsync_map_close(&old);
    crsync_sig_free(&sig);
    st->files_written += 1;
    st->bytes_written += size;
    crsync_buf_init(&p);
    if (crsync_send_msg(&st->w, CRSYNC_MSG_R_ACK, &p) != 0) {
        crsync_buf_free(&p);
        crsync_raw_free(full);
        crsync_raw_free(rel);
        return receiver_send_abort(st, "cannot acknowledge file");
    }
    crsync_buf_free(&p);
    if (st->opts->verbose)
        printf("%s  %llu bytes %s\n", rel, (unsigned long long)size,
               st->opts->dry_run ? "(dry-run)" : "synced");
    crsync_raw_free(full);
    crsync_raw_free(rel);
    return 0;
}

/* Recursively remove destination entries that are not in the source set.
 * Returns 1 if anything remains in this directory. */
static int receiver_delete_walk(receiver_ctx *st, const char *rel_dir) {
    char *fs_dir = rel_dir[0] != '\0' ? crsync_join(st->dest, rel_dir) : crsync_strdup(st->dest);
    DIR *d;
    struct dirent *e;
    int remaining = 0;
    if (fs_dir == (char *)0)
        return 1;
    d = opendir(fs_dir);
    if (d == (DIR *)0) {
        crsync_raw_free(fs_dir);
        return 0;
    }
    while ((e = readdir(d)) != (struct dirent *)0) {
        char *rel;
        char *fs;
        struct stat sb;
        int is_dir;
        int keep = 0;
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
            continue;
        if (strncmp(e->d_name, ".crsync.tmp.", 12) == 0)
            continue;
        rel = rel_dir[0] != '\0' ? crsync_join(rel_dir, e->d_name) : crsync_strdup(e->d_name);
        if (rel == (char *)0) {
            remaining = 1;
            continue;
        }
        fs = crsync_join(st->dest, rel);
        if (fs == (char *)0) {
            crsync_raw_free(rel);
            remaining = 1;
            continue;
        }
        if (lstat(fs, &sb) != 0) {
            crsync_raw_free(fs);
            crsync_raw_free(rel);
            remaining = 1;
            continue;
        }
        is_dir = S_ISDIR(sb.st_mode);
        if (crsync_is_excluded(st->opts, rel, is_dir)) {
            keep = 1;
        } else if (is_dir) {
            int child = receiver_delete_walk(st, rel);
            if (!crsync_set_has(&st->seen, rel) && child == 0) {
                if (st->opts->dry_run) {
                    st->files_deleted += 1;
                    if (st->opts->verbose)
                        printf("deleting %s/ (dry-run)\n", rel);
                } else if (rmdir(fs) == 0) {
                    st->files_deleted += 1;
                    if (st->opts->verbose)
                        printf("deleting %s/\n", rel);
                } else {
                    keep = 1;
                }
            } else {
                keep = 1;
            }
        } else if (!crsync_set_has(&st->seen, rel)) {
            if (st->opts->dry_run) {
                st->files_deleted += 1;
                if (st->opts->verbose)
                    printf("deleting %s (dry-run)\n", rel);
            } else if (unlink(fs) == 0) {
                st->files_deleted += 1;
                if (st->opts->verbose)
                    printf("deleting %s\n", rel);
            } else {
                keep = 1;
            }
        } else {
            keep = 1;
        }
        if (keep)
            remaining = 1;
        crsync_raw_free(fs);
        crsync_raw_free(rel);
    }
    closedir(d);
    crsync_raw_free(fs_dir);
    return remaining;
}

static void receiver_apply_dir_meta(receiver_ctx *st) {
    size_t i;
    if (st->opts->dry_run)
        return;
    /* deepest directories first so parent times/perms stick */
    for (i = st->dir_count; i > 0; i--) {
        receiver_dir *d = &st->dirs[i - 1u];
        char *full = crsync_join(st->dest, d->path);
        if (full == (char *)0)
            continue;
        if (st->opts->preserve_perms)
            (void)chmod(full, (mode_t)(d->mode & 07777));
        if (st->opts->preserve_times)
            (void)crsync_set_path_times(full, d->mtime);
        crsync_raw_free(full);
    }
}

static int receiver_process(receiver_ctx *st) {
    const crsync_opts *opts = st->opts;
    for (;;) {
        uint8_t type = 0;
        crsync_buf payload;
        crsync_cur cur;
        int rc;
        crsync_buf_init(&payload);
        rc = crsync_read_msg(&st->r, &type, &payload);
        if (rc == -1) {
            fprintf(stderr, "crsync: connection closed by sender\n");
            st->failed = 1;
            break;
        }
        if (rc == -2) {
            receiver_send_abort(st, "malformed frame");
            break;
        }
        crsync_cur_init(&cur, payload.data, payload.len);
        if (type == CRSYNC_MSG_S_DIR) {
            if (receiver_handle_dir(st, &cur) != 0) {
                crsync_buf_free(&payload);
                break;
            }
        } else if (type == CRSYNC_MSG_S_FILE) {
            if (receiver_handle_file(st, &cur) != 0) {
                crsync_buf_free(&payload);
                break;
            }
        } else if (type == CRSYNC_MSG_S_LINK) {
            if (receiver_handle_link(st, &cur) != 0) {
                crsync_buf_free(&payload);
                break;
            }
        } else if (type == CRSYNC_MSG_S_BYE) {
            crsync_buf_free(&payload);
            if (opts->delete_extraneous)
                (void)receiver_delete_walk(st, "");
            receiver_apply_dir_meta(st);
            {
                crsync_buf out;
                crsync_buf_init(&out);
                crsync_buf_put_u64(&out, st->files_deleted);
                crsync_buf_put_u64(&out, st->files_written);
                crsync_buf_put_u64(&out, st->bytes_written);
                crsync_send_msg(&st->w, CRSYNC_MSG_R_STATUS, &out);
                crsync_buf_free(&out);
            }
            break;
        } else if (type == CRSYNC_MSG_S_ERROR) {
            CPLUS_NULLABLE char *msg = (char *)0;
            if (crsync_cur_get_str(&cur, &msg) == 0) {
                fprintf(stderr, "crsync: remote error: %s\n", msg);
                crsync_raw_free(msg);
            }
            st->failed = 1;
            crsync_buf_free(&payload);
            break;
        } else {
            receiver_send_abort(st, "unexpected message");
            crsync_buf_free(&payload);
            break;
        }
        crsync_buf_free(&payload);
    }
    return st->failed ? 1 : 0;
}

static void receiver_ctx_free(receiver_ctx *st) {
    size_t i;
    crsync_set_free(&st->seen);
    for (i = 0; i < st->dir_count; i++)
        crsync_raw_free(st->dirs[i].path);
    crsync_raw_free(st->dirs);
    st->dirs = (receiver_dir *)0;
    st->dir_count = 0;
    st->dir_cap = 0;
    crsync_writer_free(&st->w);
    crsync_reader_free(&st->r);
}

static int receiver_run(const crsync_opts *opts, const char *dest, int in_fd, int out_fd) {
    receiver_ctx st;
    uint8_t magic[CRSYNC_PROTO_MAGIC_LEN];
    int rc;
    memset(&st, 0, sizeof(receiver_ctx));
    st.opts = opts;
    st.dest = dest;
    crsync_reader_init(&st.r, in_fd);
    crsync_writer_init(&st.w, out_fd);
    crsync_set_init(&st.seen);

    if (crsync_reader_exact(&st.r, magic, CRSYNC_PROTO_MAGIC_LEN) != 0 ||
        memcmp(magic, CRSYNC_PROTO_VERSION, CRSYNC_PROTO_MAGIC_LEN) != 0) {
        fprintf(stderr, "crsync: bad or missing protocol handshake\n");
        receiver_ctx_free(&st);
        return 1;
    }
    if (crsync_write_all(out_fd, (const uint8_t *)CRSYNC_PROTO_VERSION, CRSYNC_PROTO_MAGIC_LEN) != 0) {
        fprintf(stderr, "crsync: cannot send handshake\n");
        receiver_ctx_free(&st);
        return 1;
    }
    if (!opts->dry_run && crsync_mkdir_p(dest) != 0) {
        receiver_send_abort(&st, "cannot create destination directory");
        fprintf(stderr, "crsync: cannot create destination directory %s\n", dest);
        receiver_ctx_free(&st);
        return 1;
    }
    rc = receiver_process(&st);
    receiver_ctx_free(&st);
    return rc;
}

/* ------------------------------------------------------------------ */
/* Transport                                                           */
/* ------------------------------------------------------------------ */

typedef struct channel {
    int in_fd;
    int out_fd;
    pid_t pid;
} channel;

static int split_rsh(const char *rsh, char *argv[], int max_args) {
    char buf[1024];
    size_t len = strlen(rsh);
    int argc = 0;
    char *p;
    if (len >= sizeof(buf))
        return 0;
    memcpy(buf, rsh, len + 1u);
    p = buf;
    while (*p != '\0' && argc < max_args) {
        while (*p == ' ' || *p == '\t')
            p++;
        if (*p == '\0')
            break;
        argv[argc++] = crsync_strdup(p);
        while (*p != '\0' && *p != ' ' && *p != '\t')
            p++;
        if (*p != '\0')
            *p++ = '\0';
    }
    return argc;
}

static void append_quoted(crsync_buf *b, const char *s) {
    size_t i = 0;
    size_t run = 0;
    crsync_buf_put_u8(b, ' ');
    crsync_buf_put_u8(b, '\'');
    while (s[i] != '\0') {
        if (s[i] == '\'') {
            if (i > run)
                crsync_buf_put_bytes(b, s + run, i - run);
            crsync_buf_put_bytes(b, "'\\''", 4u);
            run = i + 1u;
        }
        i++;
    }
    if (i > run)
        crsync_buf_put_bytes(b, s + run, i - run);
    crsync_buf_put_u8(b, '\'');
}

/* Build the remote command line: crsync_path --server [--sender] FLAGS . PATHS... */
static char *build_server_command(const crsync_opts *o, int as_sender,
                                  CPLUS_NULLABLE const char *dest,
                                  CPLUS_NULLABLE char **sources, int nsrc) {
    crsync_buf b;
    char *out;
    int i;
    crsync_buf_init(&b);
    crsync_buf_put_bytes(&b, o->rsync_path, strlen(o->rsync_path));
    crsync_buf_put_bytes(&b, " --server", 9u);
    if (as_sender)
        crsync_buf_put_bytes(&b, " --sender", 9u);
    if (as_sender ? o->recursive : o->recursive)
        append_quoted(&b, "--recursive");
    if (o->preserve_links)
        append_quoted(&b, "--links");
    if (o->preserve_perms)
        append_quoted(&b, "--perms");
    if (o->preserve_times)
        append_quoted(&b, "--times");
    if (!as_sender) {
        if (o->delete_extraneous)
            append_quoted(&b, "--delete");
        if (o->dry_run)
            append_quoted(&b, "--dry-run");
        if (o->checksum)
            append_quoted(&b, "--checksum");
        if (o->whole_file)
            append_quoted(&b, "--whole-file");
        if (o->block_size != 0) {
            char num[32];
            snprintf(num, sizeof(num), "--block-size=%u", o->block_size);
            append_quoted(&b, num);
        }
        if (o->verbose)
            append_quoted(&b, "--verbose");
    }
    append_quoted(&b, "--quiet");
    for (i = 0; i < o->exclude_count; i++) {
        size_t n = strlen(o->excludes[i]) + 16u;
        char *arg = (char *)crsync_raw_alloc(n);
        if (arg != (char *)0) {
            snprintf(arg, n, "--exclude=%s", o->excludes[i]);
            append_quoted(&b, arg);
            crsync_raw_free(arg);
        }
    }
    append_quoted(&b, ".");
    if (as_sender) {
        for (i = 0; i < nsrc; i++)
            append_quoted(&b, sources[i]);
    } else {
        append_quoted(&b, dest);
    }
    crsync_buf_put_u8(&b, '\0');
    out = (char *)crsync_raw_alloc(b.len);
    if (out != (char *)0)
        memcpy(out, b.data, b.len);
    crsync_buf_free(&b);
    return out;
}

/* Fork + exec a remote command through the rsh, pipes wired to stdin/stdout. */
static int spawn_remote(channel *ch, const char *rsh, const char *host, const char *cmd) {
    int to_child[2];
    int from_child[2];
    pid_t pid;
    if (pipe(to_child) != 0)
        return -1;
    if (pipe(from_child) != 0) {
        close(to_child[0]);
        close(to_child[1]);
        return -1;
    }
    pid = fork();
    if (pid < 0) {
        close(to_child[0]);
        close(to_child[1]);
        close(from_child[0]);
        close(from_child[1]);
        return -1;
    }
    if (pid == 0) {
        char *argv[24];
        int argc = split_rsh(rsh, argv, 16);
        char *hostcopy = crsync_strdup(host);
        char *cmdargs[3];
        int i;
        dup2(to_child[0], STDIN_FILENO);
        dup2(from_child[1], STDOUT_FILENO);
        close(to_child[0]);
        close(to_child[1]);
        close(from_child[0]);
        close(from_child[1]);
        if (argc <= 0) {
            fprintf(stderr, "crsync: empty remote shell command\n");
            _exit(1);
        }
        /* remote shell receives: [-o opt ...] host "crsync --server ..." */
        cmdargs[0] = hostcopy;
        cmdargs[1] = (char *)cmd;
        cmdargs[2] = (char *)0;
        for (i = 0; i < argc; i++)
            argv[i] = argv[i];
        argv[argc] = cmdargs[0];
        argv[argc + 1] = cmdargs[1];
        argv[argc + 2] = (char *)0;
        execvp(argv[0], argv);
        fprintf(stderr, "crsync: cannot run remote shell '%s': %s\n", rsh, strerror(errno));
        _exit(127);
    }
    close(to_child[0]);
    close(from_child[1]);
    ch->in_fd = from_child[0];
    ch->out_fd = to_child[1];
    ch->pid = pid;
    return 0;
}

/* Fork a local receiver process; protocol runs over pipes for parity with ssh. */
static int spawn_local_receiver(channel *ch, const crsync_opts *opts, const char *dest) {
    int to_child[2];
    int from_child[2];
    pid_t pid;
    if (pipe(to_child) != 0)
        return -1;
    if (pipe(from_child) != 0) {
        close(to_child[0]);
        close(to_child[1]);
        return -1;
    }
    pid = fork();
    if (pid < 0) {
        close(to_child[0]);
        close(to_child[1]);
        close(from_child[0]);
        close(from_child[1]);
        return -1;
    }
    if (pid == 0) {
        int code;
        close(to_child[1]);
        close(from_child[0]);
        code = receiver_run(opts, dest, to_child[0], from_child[1]);
        close(to_child[0]);
        close(from_child[1]);
        _exit(code);
    }
    close(to_child[0]);
    close(from_child[1]);
    ch->in_fd = from_child[0];
    ch->out_fd = to_child[1];
    ch->pid = pid;
    return 0;
}

static int channel_wait(channel *ch) {
    int status = 0;
    pid_t got;
    close(ch->in_fd);
    close(ch->out_fd);
    ch->in_fd = -1;
    ch->out_fd = -1;
    got = waitpid(ch->pid, &status, 0);
    if (got < 0)
        return 1;
    if (WIFEXITED(status))
        return WEXITSTATUS(status);
    return 1;
}

static void sender_print_summary(const sender_ctx *s, uint64_t recv_bytes, uint64_t deleted) {
    if (s->opts->quiet)
        return;
    printf("\nsent %llu bytes  received %llu bytes\n", (unsigned long long)s->w.total,
           (unsigned long long)recv_bytes);
    printf("total size %llu  literal %llu  matched %llu blocks (%llu bytes)  files %llu sent, %llu up to date\n",
           (unsigned long long)s->total_size, (unsigned long long)s->literal_bytes,
           (unsigned long long)s->matched_blocks, (unsigned long long)s->matched_bytes,
           (unsigned long long)s->files_sent, (unsigned long long)s->files_skipped);
    if (deleted > 0)
        printf("deleted %llu entries\n", (unsigned long long)deleted);
    if (s->opts->dry_run)
        printf("(dry-run: nothing was written)\n");
}

static void receiver_print_summary(const receiver_ctx *st) {
    if (st->opts->quiet)
        return;
    printf("\nreceived %llu bytes  wrote %llu files (%llu bytes)  skipped %llu  deleted %llu  links %llu\n",
           (unsigned long long)st->r.total, (unsigned long long)st->files_written,
           (unsigned long long)st->bytes_written, (unsigned long long)st->files_skipped,
           (unsigned long long)st->files_deleted, (unsigned long long)st->links_created);
    if (st->opts->dry_run)
        printf("(dry-run: nothing was written)\n");
}

/* ------------------------------------------------------------------ */
/* Push / pull drivers                                                 */
/* ------------------------------------------------------------------ */

static int do_push(const crsync_opts *opts, char **sources, int nsrc, const char *dest,
                   CPLUS_NULLABLE const char *host,
                   CPLUS_NULLABLE const char *name_override) {
    channel ch;
    sender_ctx s;
    crsync_buf p;
    uint64_t deleted = 0;
    int exit_code;
    int failed;

    memset(&s, 0, sizeof(sender_ctx));
    s.opts = opts;
    if (host != (const char *)0) {
        char *cmd = build_server_command(opts, 0, dest, (char **)0, 0);
        if (cmd == (char *)0 || spawn_remote(&ch, opts->rsh, host, cmd) != 0) {
            crsync_warn("cannot start remote transport to %s", (host != (const char *)0) ? host : "local");
            crsync_raw_free(cmd);
            return 1;
        }
        crsync_raw_free(cmd);
    } else {
        if (spawn_local_receiver(&ch, opts, dest) != 0) {
            crsync_warn("cannot start receiver for %s", dest);
            return 1;
        }
    }
    crsync_writer_init(&s.w, ch.out_fd);
    crsync_reader_init(&s.r, ch.in_fd);

    /* handshake */
    if (crsync_write_all(ch.out_fd, (const uint8_t *)CRSYNC_PROTO_VERSION, CRSYNC_PROTO_MAGIC_LEN) != 0) {
        crsync_warn("cannot send handshake%s", "");
        s.failed = 1;
    } else {
        uint8_t magic[CRSYNC_PROTO_MAGIC_LEN];
        if (crsync_reader_exact(&s.r, magic, CRSYNC_PROTO_MAGIC_LEN) != 0 ||
            memcmp(magic, CRSYNC_PROTO_VERSION, CRSYNC_PROTO_MAGIC_LEN) != 0) {
            crsync_warn("receiver did not answer the protocol handshake%s", "");
            s.failed = 1;
        }
    }

    /* send entries */
    {
        int i;
        for (i = 0; i < nsrc && !s.failed; i++)
            sender_send_source(&s, sources[i], name_override);
    }
    if (!s.failed) {
        crsync_buf_init(&p);
        if (crsync_send_msg(&s.w, CRSYNC_MSG_S_BYE, &p) != 0) {
            crsync_warn("write failed sending end of transfer%s", "");
            s.failed = 1;
        }
        crsync_buf_free(&p);
    }
    if (!s.failed) {
        uint8_t type = 0;
        crsync_buf msg;
        crsync_buf_init(&msg);
        if (sender_read_message(&s, &type, &msg) == 0 && type == CRSYNC_MSG_R_STATUS) {
            crsync_cur cur;
            uint64_t written = 0;
            uint64_t bytes = 0;
            crsync_cur_init(&cur, msg.data, msg.len);
            if (crsync_cur_get_u64(&cur, &deleted) != 0 || crsync_cur_get_u64(&cur, &written) != 0 ||
                crsync_cur_get_u64(&cur, &bytes) != 0)
                deleted = 0;
        }
        crsync_buf_free(&msg);
    }
    crsync_writer_flush(&s.w);
    crsync_writer_free(&s.w);
    crsync_reader_free(&s.r);
    exit_code = channel_wait(&ch);
    failed = s.failed || exit_code != 0;
    if (failed) {
        if (exit_code != 0 && !s.failed)
            fprintf(stderr, "crsync: receiver exited with status %d\n", exit_code);
        return 1;
    }
    sender_print_summary(&s, s.r.total, deleted);
    return 0;
}

static int do_pull(const crsync_opts *opts, char **sources, int nsrc, const char *dest,
                   const char *host) {
    channel ch;
    receiver_ctx st;
    char *cmd;
    int exit_code;
    int rc;

    cmd = build_server_command(opts, 1, (const char *)0, sources, nsrc);
    if (cmd == (char *)0 || spawn_remote(&ch, opts->rsh, host, cmd) != 0) {
        crsync_warn("cannot start remote sender on %s", host);
        crsync_raw_free(cmd);
        return 1;
    }
    crsync_raw_free(cmd);
    memset(&st, 0, sizeof(receiver_ctx));
    st.opts = opts;
    st.dest = dest;
    crsync_reader_init(&st.r, ch.in_fd);
    crsync_writer_init(&st.w, ch.out_fd);
    crsync_set_init(&st.seen);
    {
        uint8_t magic[CRSYNC_PROTO_MAGIC_LEN];
        if (crsync_reader_exact(&st.r, magic, CRSYNC_PROTO_MAGIC_LEN) != 0 ||
            memcmp(magic, CRSYNC_PROTO_VERSION, CRSYNC_PROTO_MAGIC_LEN) != 0) {
            crsync_warn("remote sender did not answer the protocol handshake%s", "");
            receiver_ctx_free(&st);
            (void)channel_wait(&ch);
            return 1;
        }
        if (crsync_write_all(ch.out_fd, (const uint8_t *)CRSYNC_PROTO_VERSION, CRSYNC_PROTO_MAGIC_LEN) != 0) {
            crsync_warn("cannot send handshake%s", "");
            receiver_ctx_free(&st);
            (void)channel_wait(&ch);
            return 1;
        }
    }
    if (!opts->dry_run && crsync_mkdir_p(dest) != 0) {
        receiver_send_abort(&st, "cannot create destination directory");
        receiver_ctx_free(&st);
        (void)channel_wait(&ch);
        return 1;
    }
    rc = receiver_process(&st);
    exit_code = channel_wait(&ch);
    if (rc != 0 || exit_code != 0) {
        if (exit_code != 0 && rc == 0)
            fprintf(stderr, "crsync: remote sender exited with status %d\n", exit_code);
        receiver_ctx_free(&st);
        return 1;
    }
    receiver_print_summary(&st);
    receiver_ctx_free(&st);
    return 0;
}

/* ------------------------------------------------------------------ */
/* CLI                                                                 */
/* ------------------------------------------------------------------ */

static int parse_remote_spec(const char *arg, char **host, char **path) {
    const char *colon = strchr(arg, ':');
    const char *slash;
    if (colon == (const char *)0 || colon == arg)
        return 0;
    slash = strchr(arg, '/');
    if (slash != (const char *)0 && slash < colon)
        return 0;
    if (colon - arg == 1 && isalpha((unsigned char)arg[0]))
        return 0;
    if (arg[0] == '.' || arg[0] == '/')
        return 0;
    *host = (char *)crsync_raw_alloc((size_t)(colon - arg) + 1u);
    if (*host == (char *)0)
        return 0;
    memcpy(*host, arg, (size_t)(colon - arg));
    (*host)[colon - arg] = '\0';
    *path = crsync_strdup(colon + 1);
    if (*path == (char *)0) {
        crsync_raw_free(*host);
        return 0;
    }
    return 1;
}

static int parse_u32(const char *s, uint32_t *out) {
    CPLUS_NULLABLE char *end = (char *)0;
    unsigned long v;
    if (s == (const char *)0 || *s == '\0')
        return -1;
    errno = 0;
    v = strtoul(s, &end, 10);
    if (errno != 0 || end == s || *end != '\0' || v > 2147483647ul)
        return -1;
    *out = (uint32_t)v;
    return 0;
}

static int read_exclude_file(crsync_opts *o, const char *path, int *err) {
    FILE *f = fopen(path, "r");
    char line[1024];
    if (f == (FILE *)0) {
        *err = 1;
        return -1;
    }
    while (fgets(line, sizeof(line), f) != (char *)0) {
        size_t n = strlen(line);
        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r'))
            line[--n] = '\0';
        if (n == 0 || line[0] == '#')
            continue;
        if (crsync_opts_add_exclude(o, line) != 0) {
            fclose(f);
            *err = 1;
            return -1;
        }
    }
    fclose(f);
    return 0;
}

/* Parse the shared option grammar.  `server_mode` skips --server/--sender and
 * treats positionals differently.  Returns 0 ok, 2 usage error, 3 help/version
 * handled (caller returns 0). */
static int parse_options(int argc, char **argv, crsync_opts *o, char ***positionals, int *npos) {
    int i = 1;
    int end_opts = 0;
    int cap = 16;
    char **pos = (char **)crsync_raw_alloc((size_t)cap * sizeof(char *));
    int np = 0;
    if (pos == (char **)0)
        return 2;
    while (i < argc) {
        const char *arg = argv[i];
        if (!end_opts && strcmp(arg, "--") == 0) {
            end_opts = 1;
            i++;
            continue;
        }
        if (!end_opts && arg[0] == '-' && arg[1] != '\0') {
            CPLUS_NULLABLE const char *val = (const char *)0;
            char name[256];
            const char *eq = strchr(arg, '=');
            size_t nlen;
            if (strncmp(arg, "--", 2) == 0 && eq != (const char *)0) {
                nlen = (size_t)(eq - arg);
                if (nlen >= sizeof(name)) {
                    crsync_raw_free(pos);
                    return 2;
                }
                memcpy(name, arg, nlen);
                name[nlen] = '\0';
                val = eq + 1;
            } else if (arg[1] != '-' && arg[2] != '\0' && (arg[1] == 'e')) {
                name[0] = '-';
                name[1] = arg[1];
                name[2] = '\0';
                val = arg + 2;
            } else {
                if (strlen(arg) >= sizeof(name)) {
                    crsync_raw_free(pos);
                    return 2;
                }
                memcpy(name, arg, strlen(arg) + 1u);
            }
            if (strcmp(name, "-h") == 0 || strcmp(name, "--help") == 0) {
                crsync_usage(stdout);
                crsync_raw_free(pos);
                return 3;
            }
            if (strcmp(name, "-V") == 0 || strcmp(name, "--version") == 0) {
                crsync_version();
                crsync_raw_free(pos);
                return 3;
            }
            if (strcmp(name, "-a") == 0 || strcmp(name, "--archive") == 0) {
                o->recursive = 1;
                o->preserve_links = 1;
                o->preserve_times = 1;
                o->preserve_perms = 1;
            } else if (strcmp(name, "-r") == 0 || strcmp(name, "--recursive") == 0) {
                o->recursive = 1;
            } else if (strcmp(name, "-l") == 0 || strcmp(name, "--links") == 0) {
                o->preserve_links = 1;
            } else if (strcmp(name, "-p") == 0 || strcmp(name, "--perms") == 0) {
                o->preserve_perms = 1;
            } else if (strcmp(name, "-t") == 0 || strcmp(name, "--times") == 0) {
                o->preserve_times = 1;
            } else if (strcmp(name, "-n") == 0 || strcmp(name, "--dry-run") == 0) {
                o->dry_run = 1;
            } else if (strcmp(name, "--delete") == 0) {
                o->delete_extraneous = 1;
            } else if (strcmp(name, "-c") == 0 || strcmp(name, "--checksum") == 0) {
                o->checksum = 1;
            } else if (strcmp(name, "-W") == 0 || strcmp(name, "--whole-file") == 0) {
                o->whole_file = 1;
            } else if (strcmp(name, "-v") == 0 || strcmp(name, "--verbose") == 0) {
                o->verbose = 1;
            } else if (strcmp(name, "-q") == 0 || strcmp(name, "--quiet") == 0) {
                o->quiet = 1;
            } else if (strcmp(name, "--stats") == 0) {
                o->show_stats = 1;
            } else if (strcmp(name, "--server") == 0) {
                /* handled by caller */
            } else if (strcmp(name, "--sender") == 0) {
                /* handled by caller */
            } else if (strcmp(name, "--exclude") == 0 || strcmp(name, "--exclude-from") == 0 ||
                       strcmp(name, "--block-size") == 0 || strcmp(name, "-e") == 0 ||
                       strcmp(name, "--rsh") == 0 || strcmp(name, "--rsync-path") == 0) {
                if (val == (const char *)0) {
                    if (i + 1 >= argc) {
                        fprintf(stderr, "crsync: option %s needs a value\n", name);
                        crsync_raw_free(pos);
                        return 2;
                    }
                    val = argv[++i];
                }
                if (strcmp(name, "--exclude") == 0) {
                    if (crsync_opts_add_exclude(o, val) != 0) {
                        crsync_raw_free(pos);
                        return 2;
                    }
                } else if (strcmp(name, "--exclude-from") == 0) {
                    int err = 0;
                    if (read_exclude_file(o, val, &err) != 0) {
                        fprintf(stderr, "crsync: cannot read exclude file %s\n", val);
                        crsync_raw_free(pos);
                        return 2;
                    }
                } else if (strcmp(name, "--block-size") == 0) {
                    if (parse_u32(val, &o->block_size) != 0 || o->block_size < CRSYNC_MIN_BLOCK_SIZE ||
                        o->block_size > CRSYNC_MAX_BLOCK_SIZE) {
                        fprintf(stderr, "crsync: invalid --block-size %s (allowed %u..%u)\n", val,
                                CRSYNC_MIN_BLOCK_SIZE, CRSYNC_MAX_BLOCK_SIZE);
                        crsync_raw_free(pos);
                        return 2;
                    }
                } else if (strcmp(name, "-e") == 0 || strcmp(name, "--rsh") == 0) {
                    o->rsh = val;
                } else {
                    o->rsync_path = val;
                }
            } else if (arg[0] == '-' && arg[1] != '-' && arg[2] != '\0' && strchr("rltpnacqvW", arg[1]) != (char *)0) {
                size_t k;
                int bad = 0;
                for (k = 1; arg[k] != '\0'; k++) {
                    switch (arg[k]) {
                        case 'r': o->recursive = 1; break;
                        case 'l': o->preserve_links = 1; break;
                        case 'p': o->preserve_perms = 1; break;
                        case 't': o->preserve_times = 1; break;
                        case 'n': o->dry_run = 1; break;
                        case 'c': o->checksum = 1; break;
                        case 'v': o->verbose = 1; break;
                        case 'q': o->quiet = 1; break;
                        case 'W': o->whole_file = 1; break;
                        case 'a':
                            o->recursive = 1;
                            o->preserve_links = 1;
                            o->preserve_times = 1;
                            o->preserve_perms = 1;
                            break;
                        default: bad = 1; break;
                    }
                }
                if (bad) {
                    fprintf(stderr, "crsync: unknown option %s\n", arg);
                    crsync_raw_free(pos);
                    return 2;
                }
            } else {
                fprintf(stderr, "crsync: unknown option %s\n", arg);
                crsync_raw_free(pos);
                return 2;
            }
            i++;
            continue;
        }
        if (np == cap) {
            char **grown;
            cap *= 2;
            grown = (char **)crsync_raw_realloc(pos, (size_t)cap * sizeof(char *));
            if (grown == (char **)0) {
                crsync_raw_free(pos);
                return 2;
            }
            pos = grown;
        }
        pos[np++] = argv[i];
        i++;
    }
    *positionals = pos;
    *npos = np;
    return 0;
}

static int server_mode(int argc, char **argv) {
    crsync_opts o;
    CPLUS_NULLABLE char **pos = (char **)0;
    int npos = 0;
    int as_sender = 0;
    int i;
    int rc;
    crsync_opts_init(&o);
    o.quiet = 1;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--sender") == 0)
            as_sender = 1;
    }
    rc = parse_options(argc, argv, &o, &pos, &npos);
    if (rc != 0)
        return rc == 3 ? 0 : 2;
    if (npos < 2) {
        fprintf(stderr, "crsync: --server expects ROOT PATH...\n");
        crsync_raw_free(pos);
        return 2;
    }
    /* positionals[0] is the "." placeholder; the real paths follow */
    if (as_sender) {
        sender_ctx s;
        memset(&s, 0, sizeof(sender_ctx));
        s.opts = &o;
        crsync_writer_init(&s.w, STDOUT_FILENO);
        crsync_reader_init(&s.r, STDIN_FILENO);
        {
            uint8_t magic[CRSYNC_PROTO_MAGIC_LEN];
            int failed = 0;
            if (crsync_write_all(STDOUT_FILENO, (const uint8_t *)CRSYNC_PROTO_VERSION, CRSYNC_PROTO_MAGIC_LEN) != 0)
                failed = 1;
            if (!failed && (crsync_reader_exact(&s.r, magic, CRSYNC_PROTO_MAGIC_LEN) != 0 ||
                            memcmp(magic, CRSYNC_PROTO_VERSION, CRSYNC_PROTO_MAGIC_LEN) != 0))
                failed = 1;
            if (failed) {
                fprintf(stderr, "crsync: protocol handshake failed\n");
                crsync_writer_free(&s.w);
                crsync_raw_free(pos);
                crsync_opts_free(&o);
                return 1;
            }
        }
        for (i = 1; i < npos && !s.failed; i++)
            sender_send_source(&s, pos[i], (const char *)0);
        if (!s.failed) {
            crsync_buf p;
            crsync_buf_init(&p);
            if (crsync_send_msg(&s.w, CRSYNC_MSG_S_BYE, &p) != 0)
                s.failed = 1;
            crsync_buf_free(&p);
        }
        if (!s.failed) {
            uint8_t type = 0;
            crsync_buf msg;
            crsync_buf_init(&msg);
            (void)sender_read_message(&s, &type, &msg);
            crsync_buf_free(&msg);
        }
        crsync_writer_flush(&s.w);
        crsync_writer_free(&s.w);
        crsync_reader_free(&s.r);
        crsync_raw_free(pos);
        crsync_opts_free(&o);
        return s.failed ? 1 : 0;
    }
    rc = receiver_run(&o, pos[1], STDIN_FILENO, STDOUT_FILENO);
    crsync_raw_free(pos);
    crsync_opts_free(&o);
    return rc;
}

int main(int argc, char **argv) {
    crsync_opts o;
    CPLUS_NULLABLE char **pos = (char **)0;
    int npos = 0;
    int rc;
    int i;
    int has_server = 0;
    int has_selftest = 0;
    int failed = 0;

    signal(SIGPIPE, SIG_IGN);
    crsync_opts_init(&o);

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--server") == 0)
            has_server = 1;
        if (strcmp(argv[i], "--selftest") == 0)
            has_selftest = 1;
    }
    if (has_selftest) {
        rc = crsync_selftest();
        crsync_opts_free(&o);
        return rc;
    }
    if (has_server) {
        rc = server_mode(argc, argv);
        crsync_opts_free(&o);
        return rc;
    }
    rc = parse_options(argc, argv, &o, &pos, &npos);
    if (rc != 0) {
        crsync_opts_free(&o);
        return rc == 3 ? 0 : 2;
    }
    if (npos < 2) {
        crsync_usage(stderr);
        crsync_raw_free(pos);
        crsync_opts_free(&o);
        return 2;
    }
    {
        int nsrc = npos - 1;
        const char *dest_arg = pos[npos - 1];
        CPLUS_NULLABLE char *dest_host = (char *)0;
        CPLUS_NULLABLE char *dest_path = (char *)0;
        int dest_remote = parse_remote_spec(dest_arg, &dest_host, &dest_path);
        CPLUS_NULLABLE char *src_host = (char *)0;
        CPLUS_NULLABLE char *src_path = (char *)0;
        int src_remote = parse_remote_spec(pos[0], &src_host, &src_path);
        CPLUS_NULLABLE char *name_override = (char *)0;
        CPLUS_NULLABLE char *dest = (char *)0;

        if (dest_remote && src_remote) {
            fprintf(stderr, "crsync: both source and destination are remote (not supported)\n");
            failed = 1;
        } else if (src_remote && nsrc > 1) {
            fprintf(stderr, "crsync: multiple remote sources are not supported\n");
            failed = 1;
        } else if (src_remote) {
            /* pull: remote sender -> local receiver */
            {
                char *srcs[1];
                srcs[0] = src_path;
                dest = crsync_strdup(dest_arg);
                if (dest == (char *)0) {
                    failed = 1;
                } else if (do_pull(&o, srcs, 1, dest, src_host) != 0) {
                    failed = 1;
                }
            }
        } else if (dest_remote) {
            /* push */
            if (strlen(dest_path) == 0) {
                fprintf(stderr, "crsync: remote destination path is empty\n");
                failed = 1;
            } else {
                dest = crsync_strdup(dest_path);
                if (dest == (char *)0) {
                    failed = 1;
                } else if (do_push(&o, pos, nsrc, dest, dest_host, (const char *)0) != 0) {
                    failed = 1;
                }
            }
        } else {
            /* local -> local */
            char *dest_dir = crsync_strdup(dest_arg);
            if (dest_dir == (char *)0) {
                failed = 1;
            } else {
                struct stat sd;
                struct stat dd;
                int dest_is_dir = (dest_arg[strlen(dest_arg) - 1u] == '/') ||
                                  (lstat(dest_arg, &dd) == 0 && S_ISDIR(dd.st_mode));
                if (nsrc == 1 && !dest_is_dir && lstat(pos[0], &sd) == 0 && S_ISREG(sd.st_mode)) {
                    /* DEST names the target file: sync into its parent under that name */
                    const char *slash = strrchr(dest_arg, '/');
                    CPLUS_NULLABLE char *parent = (char *)0;
                    if (slash == (const char *)0) {
                        parent = crsync_strdup(".");
                        name_override = crsync_strdup(dest_arg);
                    } else if (slash == dest_arg) {
                        parent = crsync_strdup("/");
                        name_override = crsync_strdup(slash + 1);
                    } else {
                        parent = (char *)crsync_raw_alloc((size_t)(slash - dest_arg) + 1u);
                        if (parent != (char *)0) {
                            memcpy(parent, dest_arg, (size_t)(slash - dest_arg));
                            parent[slash - dest_arg] = '\0';
                            name_override = crsync_strdup(slash + 1);
                        }
                    }
                    if (parent != (char *)0) {
                        crsync_raw_free(dest_dir);
                        dest_dir = parent;
                    }
                    if (name_override == (char *)0)
                        failed = 1;
                }
                if (!failed) {
                    dest = dest_dir;
                    if (do_push(&o, pos, nsrc, dest, (const char *)0, name_override) != 0)
                        failed = 1;
                } else {
                    crsync_raw_free(dest_dir);
                }
            }
        }
        crsync_raw_free(dest_host);
        crsync_raw_free(dest_path);
        crsync_raw_free(src_host);
        crsync_raw_free(src_path);
        crsync_raw_free(name_override);
        if (dest != (char *)0 && dest != dest_arg)
            crsync_raw_free(dest);
    }
    crsync_raw_free(pos);
    crsync_opts_free(&o);
    return failed ? 1 : 0;
}
