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
#include "stdlib/ctl/vector.hp"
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

/* Positional CLI arguments (borrowed argv pointers). */
class ArgList {
    StringVec items;

    ArgList() {
        this->items = StringVec();
    }

    int count(void) { return this->items.size(); }
    char *at(int i) { return this->items.at(i); }
    void add(char *p) { this->items.push(p); }
    void drop(void) { this->items.drop(); }
};

/* ------------------------------------------------------------------ */
/* Selftest                                                            */
/* ------------------------------------------------------------------ */

static uint8_t *apply_plan_mem(TokenList *plan, const uint8_t *base,
                               uint64_t base_len, uint32_t block_size, const uint8_t *src,
                               uint64_t src_len, uint64_t *out_len) {
    uint8_t *out = (uint8_t *)crsync_raw_alloc((size_t)(src_len > 0 ? src_len : 1u));
    uint64_t pos = 0;
    if (out == (uint8_t *)0)
        return (uint8_t *)0;
    for (int i = 0; i < plan->count(); i++) {
        Token t = plan->at(i);
        if (t.kind == CRSYNC_TOKEN_LITERAL) {
            memcpy(out + pos, src + t.offset, t.len);
            pos += t.len;
        } else {
            uint32_t j;
            for (j = 0; j < t.count; j++) {
                uint64_t off = (uint64_t)(t.block + j) * block_size;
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

class SelfTest {
    int failures;
    int checks;
    uint32_t rand_state;

    SelfTest() {
        this->failures = 0;
        this->checks = 0;
        this->rand_state = 0x12345678u;
    }

    void check(int cond, const char *name) {
        this->checks += 1;
        if (cond) {
            printf("ok %d - %s\n", this->checks, name);
        } else {
            this->failures += 1;
            printf("not ok %d - %s\n", this->checks, name);
        }
    }

    uint8_t rand_byte(void) {
        this->rand_state = this->rand_state * 1664525u + 1013904223u;
        return (uint8_t)(this->rand_state >> 24);
    }

    void check_sha256(void) {
        char hex[CRSYNC_DIGEST_LEN * 2 + 1];
        uint8_t d[CRSYNC_DIGEST_LEN];
        Sha256 c = Sha256();
        crsync_sha256_once("", 0, d);
        crsync_hex(d, CRSYNC_DIGEST_LEN, hex);
        this->check(strcmp(hex, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855") == 0,
                    "sha256 of empty string");
        crsync_sha256_once("abc", 3, d);
        crsync_hex(d, CRSYNC_DIGEST_LEN, hex);
        this->check(strcmp(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") == 0,
                    "sha256 of abc");
        {
            size_t n = 1000000u;
            uint8_t *buf = (uint8_t *)crsync_raw_alloc(n);
            if (buf != (uint8_t *)0) {
                memset(buf, 'a', n);
                c.update(buf, 10u);
                c.update(buf + 10u, n - 10u);
                c.final(d);
                crsync_hex(d, CRSYNC_DIGEST_LEN, hex);
                this->check(strcmp(hex, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0") == 0,
                            "sha256 of one million a (chunked update)");
                crsync_raw_free(buf);
            }
        }
    }

    void check_rolling(void) {
        uint8_t buf[1024];
        int i;
        uint32_t weak;
        int ok = 1;
        for (i = 0; i < 1024; i++)
            buf[i] = this->rand_byte();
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
        this->check(ok, "rolling checksum step matches full window recompute");
        this->check(crsync_choose_block_size(100u) == 4096u &&
                        crsync_choose_block_size(1024u * 1024u) == 16384u &&
                        crsync_choose_block_size(100u * 1024u * 1024u) == 65536u,
                    "adaptive block size thresholds");
    }

    void check_delta(void) {
        uint64_t n = 262144u;
        uint8_t *arena = (uint8_t *)crsync_raw_alloc(524800u);
        uint8_t *base = arena;
        uint8_t *src = arena + 262144u;
        Signature sig = Signature();
        TokenList plan = TokenList();
        uint64_t out_len = 0;
        uint8_t *out;
        int ok;
        if (arena == (uint8_t *)0) {
            this->check(0, "delta selftest allocation");
            return;
        }
        {
            uint64_t i;
            for (i = 0; i < n; i++)
                base[i] = (uint8_t)((this->rand_byte() ^ (i >> 8)) & 0xFFu);
        }
        /* identical file: zero literals */
        this->check(sig.build(base, n, 4096u) == 0, "signature of 256 KiB base");
        ok = sig.plan(base, n, &plan) == 0;
        out = apply_plan_mem(&plan, base, n, sig.block_size, base, n, &out_len);
        ok = ok && out != (uint8_t *)0 && out_len == n && memcmp(out, base, (size_t)n) == 0;
        {
            uint64_t lit = 0;
            for (int i = 0; i < plan.count(); i++) {
                Token t = plan.at(i);
                if (t.kind == CRSYNC_TOKEN_LITERAL)
                    lit += t.len;
            }
            this->check(ok && lit == 0, "identical file plans as pure block copies");
        }
        crsync_raw_free(out);
        plan.clear();

        /* mutated file: overwrite 100 bytes, append 137, check reconstruction */
        memcpy(src, base, (size_t)n);
        {
            uint64_t i;
            for (i = 0; i < 100; i++)
                src[100000u + i] = (uint8_t)((src[100000u + i] ^ 0x5A) & 0xFFu);
            for (i = 0; i < 137; i++)
                src[n + i] = this->rand_byte();
        }
        ok = sig.build(base, n, 4096u) == 0;
        ok = ok && sig.plan(src, n + 137u, &plan) == 0;
        out = apply_plan_mem(&plan, base, n, sig.block_size, src, n + 137u, &out_len);
        ok = ok && out != (uint8_t *)0 && out_len == n + 137u &&
             memcmp(out, src, (size_t)n + 137u) == 0;
        {
            uint64_t lit = 0;
            for (int i = 0; i < plan.count(); i++) {
                Token t = plan.at(i);
                if (t.kind == CRSYNC_TOKEN_LITERAL)
                    lit += t.len;
            }
            this->check(ok, "mutated file reconstructs byte-identically");
            this->check(lit <= 4096u * 4u + 137u + 4096u, "mutated file ships only local literals");
        }
        crsync_raw_free(out);
        plan.clear();

        /* insertion shifts the stream; rolling match must still recover */
        memcpy(src, base, (size_t)n);
        {
            uint64_t i;
            memmove(src + 5000, src + 5000, (size_t)(n - 5000u));
            for (i = 0; i < 300; i++)
                src[5000u + i] = this->rand_byte();
        }
        ok = sig.build(base, n, 4096u) == 0;
        ok = ok && sig.plan(src, n, &plan) == 0;
        out = apply_plan_mem(&plan, base, n, sig.block_size, src, n, &out_len);
        ok = ok && out != (uint8_t *)0 && out_len == n && memcmp(out, src, (size_t)n) == 0;
        {
            uint64_t lit = 0;
            for (int i = 0; i < plan.count(); i++) {
                Token t = plan.at(i);
                if (t.kind == CRSYNC_TOKEN_LITERAL)
                    lit += t.len;
            }
            this->check(ok, "insertion in the middle reconstructs byte-identically");
            this->check(lit < 4096u * 6u, "insertion ships at most a few blocks of literal data");
        }
        crsync_raw_free(out);
        plan.clear();

        /* empty base: everything literal */
        sig.clear();
        src[0] = 42;
        ok = sig.plan(src, 1u, &plan) == 0;
        if (ok && plan.count() == 1) {
            Token t0 = plan.at(0);
            this->check(t0.kind == CRSYNC_TOKEN_LITERAL && t0.len == 1u,
                        "empty signature plans one literal");
        } else {
            this->check(0, "empty signature plans one literal");
        }
        crsync_raw_free(arena);
        plan.drop();
        sig.drop();
    }

    void check_glob(void) {
        Options o = Options();
        this->check(crsync_glob_match("*.log", "app.log") == 1, "glob *.log matches app.log");
        this->check(crsync_glob_match("*.log", "dir/app.log") == 0, "glob * does not cross slash");
        this->check(crsync_glob_match("**/*.log", "a/b/app.log") == 1, "glob ** crosses directories");
        this->check(crsync_glob_match("**/*.log", "app.log") == 1, "glob **/ matches zero directories");
        this->check(crsync_glob_match("build/**", "build/x/y.o") == 1, "glob trailing **");
        this->check(crsync_glob_match("file?.txt", "file1.txt") == 1 &&
                        crsync_glob_match("file?.txt", "file10.txt") == 0,
                    "glob ? matches one character");
        this->check(crsync_glob_match("[ab]x", "ax") == 1 && crsync_glob_match("[!ab]x", "ax") == 0,
                    "glob character classes");
        {
            o.add_exclude("*.tmp");
            o.add_exclude("cache/");
            o.add_exclude("docs/private/*.md");
            this->check(o.is_excluded("a/b/x.tmp", 0) == 1, "exclude basename pattern");
            this->check(o.is_excluded("cache", 1) == 1 && o.is_excluded("cache", 0) == 0,
                        "exclude trailing slash only matches directories");
            this->check(o.is_excluded("docs/private/notes.md", 0) == 1 &&
                            o.is_excluded("docs/public/notes.md", 0) == 0,
                        "exclude path pattern");
        }
        this->check(crsync_relpath_ok("a/b/c.txt") == 1, "relative path accepted");
        this->check(crsync_relpath_ok("../escape") == 0, "parent traversal rejected");
        this->check(crsync_relpath_ok("/abs") == 0, "absolute path rejected");
        this->check(crsync_relpath_ok("a/../../b") == 0, "embedded traversal rejected");
        this->check(crsync_relpath_ok("a//b") == 0 && crsync_relpath_ok("a/./b") == 0,
                    "empty and dot segments rejected");
        o.drop();
    }

    void check_protocol(void) {
        int fds[2];
        if (pipe(fds) != 0) {
            this->check(0, "protocol pipe");
            return;
        }
        Writer w = Writer();
        Reader r = Reader();
        Buf out = Buf();
        Buf in = Buf();
        w.attach(fds[1]);
        r.attach(fds[0]);
        out.put_str("hello/world");
        out.put_u64(0x0102030405060708ULL);
        out.put_u32(0xDEADBEEFu);
        w.send_msg(CRSYNC_MSG_S_FILE, &out);
        out.reset();
        out.put_u32(12345u);
        w.send_msg(CRSYNC_MSG_R_SIG, &out);
        w.flush();
        {
            uint8_t type = 0;
            CPLUS_NULLABLE char *s = (char *)0;
            uint64_t v = 0;
            uint32_t u = 0;
            int ok = r.read_msg(&type, &in) == 0 && type == CRSYNC_MSG_S_FILE;
            Cur cur = Cur(in.data, in.len);
            ok = ok && cur.get_str(&s) == 0 && strcmp(s, "hello/world") == 0;
            ok = ok && cur.get_u64(&v) == 0 && v == 0x0102030405060708ULL;
            ok = ok && cur.get_u32(&u) == 0 && u == 0xDEADBEEFu;
            crsync_raw_free(s);
            this->check(ok, "framed message round trip");
            ok = r.read_msg(&type, &in) == 0 && type == CRSYNC_MSG_R_SIG;
            cur.reset(in.data, in.len);
            ok = ok && cur.get_u32(&u) == 0 && u == 12345u;
            this->check(ok, "second framed message round trip");
        }
        w.drop();
        r.drop();
        out.drop();
        in.drop();
        close(fds[0]);
        close(fds[1]);
    }

    int run(void) {
        this->checks = 0;
        this->failures = 0;
        printf("crsync selftest: unit checks\n");
        this->check_sha256();
        this->check_rolling();
        this->check_delta();
        this->check_glob();
        this->check_protocol();
        printf("selftest: %d checks, %d failed\n", this->checks, this->failures);
        return this->failures == 0 ? 0 : 1;
    }
};

/* ------------------------------------------------------------------ */
/* Sender                                                              */
/* ------------------------------------------------------------------ */

class Sender {
    Writer w;
    Reader r;
    Options *opts;
    uint64_t total_size;
    uint64_t literal_bytes;
    uint64_t matched_blocks;
    uint64_t matched_bytes;
    uint64_t files_sent;
    uint64_t files_skipped;
    uint64_t files_seen;
    int failed;

    Sender(Options *opts) {
        this->w = Writer();
        this->r = Reader();
        this->opts = opts;
        this->total_size = 0;
        this->literal_bytes = 0;
        this->matched_blocks = 0;
        this->matched_bytes = 0;
        this->files_sent = 0;
        this->files_skipped = 0;
        this->files_seen = 0;
        this->failed = 0;
    }

    void drop(void) {
        this->w.drop();
        this->r.drop();
    }

    int read_message(uint8_t *type, Buf *payload) {
        int rc = this->r.read_msg(type, payload);
        if (rc == -1) {
            fprintf(stderr, "crsync: connection closed by receiver\n");
            this->failed = 1;
            return -1;
        }
        if (rc == -2) {
            fprintf(stderr, "crsync: malformed frame from receiver\n");
            this->failed = 1;
            return -1;
        }
        if (*type == CRSYNC_MSG_R_ABORT) {
            Cur cur = Cur(payload->data, payload->len);
            CPLUS_NULLABLE char *msg = (char *)0;
            if (cur.get_str(&msg) == 0) {
                fprintf(stderr, "crsync: receiver aborted: %s\n", msg);
                crsync_raw_free(msg);
            } else {
                fprintf(stderr, "crsync: receiver aborted\n");
            }
            this->failed = 1;
            return -1;
        }
        return 0;
    }

    int send_file(const char *fs_path, const char *rel) {
        FileMap m = FileMap();
        Buf p = Buf();
        Buf reply = Buf();
        Signature sig = Signature();
        TokenList plan = TokenList();
        int rc = this->send_file_body(fs_path, rel, &m, &p, &reply, &sig, &plan);
        plan.drop();
        sig.drop();
        reply.drop();
        p.drop();
        m.drop();
        return rc;
    }

    int send_file_body(const char *fs_path, const char *rel, FileMap *m, Buf *p,
                       Buf *reply, Signature *sig, TokenList *plan) {
        struct stat st;
        uint64_t flen = 0;
        uint8_t type = 0;
        uint32_t mode;
        int64_t mtime;
        int rc;

        rc = m->map_open(fs_path);
        if (rc != 0) {
            if (rc == -2) {
                crsync_warn("skipping non-regular file %s", rel);
                return 0;
            }
            crsync_warn("cannot open source file %s", fs_path);
            this->failed = 1;
            return -1;
        }
        if (stat(fs_path, &st) != 0) {
            crsync_warn("cannot stat source file %s", fs_path);
            this->failed = 1;
            return -1;
        }
        mode = (uint32_t)(st.st_mode & 07777);
        mtime = crsync_stat_mtime_ns(&st);
        flen = m->len;
        this->files_seen += 1;
        this->total_size += flen;

        p->put_str(rel);
        p->put_u64(m->len);
        p->put_u32(mode);
        p->put_u64((uint64_t)mtime);
        if (this->w.send_msg(CRSYNC_MSG_S_FILE, p) != 0) {
            crsync_warn("write failed while announcing %s", rel);
            this->failed = 1;
            return -1;
        }
        p->reset();

        if (this->read_message(&type, reply) != 0)
            return -1;
        if (type == CRSYNC_MSG_R_SKIP) {
            this->files_skipped += 1;
            if (this->opts->verbose)
                printf("%s is up to date (%llu bytes)\n", rel, (unsigned long long)flen);
            return 0;
        }
        if (type != CRSYNC_MSG_R_SIG) {
            fprintf(stderr, "crsync: unexpected message %u from receiver\n", (unsigned)type);
            this->failed = 1;
            return -1;
        }
        {
            Cur cur = Cur(reply->data, reply->len);
            uint32_t sig_bs = 0;
            uint32_t sig_count = 0;
            uint64_t literal = 0;
            uint64_t matched = 0;
            uint64_t matched_bytes = 0;
            uint8_t digest[CRSYNC_DIGEST_LEN];
            int ok = 1;

            if (cur.get_u32(&sig_bs) != 0 || cur.get_u32(&sig_count) != 0) {
                fprintf(stderr, "crsync: truncated signature for %s\n", rel);
                this->failed = 1;
                return -1;
            }
            if (sig_bs > CRSYNC_MAX_BLOCK_SIZE || sig_count > (64u * 1024u * 1024u)) {
                fprintf(stderr, "crsync: bad signature parameters for %s\n", rel);
                this->failed = 1;
                return -1;
            }
            sig->block_size = sig_bs;
            if (sig_count > 0) {
                uint32_t b;
                for (b = 0; b < sig_count; b++) {
                    BlockSig sb;
                    sb.weak = 0;
                    sb.len = 0;
                    memset(sb.strong, 0, CRSYNC_DIGEST_LEN);
                    if (cur.get_u32(&sb.weak) != 0 || cur.get_u32(&sb.len) != 0 ||
                        cur.get_bytes(sb.strong, CRSYNC_DIGEST_LEN) != 0) {
                        fprintf(stderr, "crsync: truncated block signature for %s\n", rel);
                        ok = 0;
                        break;
                    }
                    sig->append(sb);
                }
            }
            if (!ok) {
                this->failed = 1;
                return -1;
            }
            if (sig->plan(m->data, m->len, plan) != 0) {
                fprintf(stderr, "crsync: out of memory planning delta for %s\n", rel);
                this->failed = 1;
                return -1;
            }
            for (int i2 = 0; i2 < plan->count() && ok; i2++) {
                Token t = plan->at(i2);
                if (t.kind == CRSYNC_TOKEN_COPY) {
                    p->put_u32(t.block);
                    p->put_u32(t.count);
                    if (this->w.send_msg(CRSYNC_MSG_S_COPY, p) != 0)
                        ok = 0;
                    p->reset();
                    matched += t.count;
                    {
                        uint32_t kb;
                        for (kb = 0; kb < t.count; kb++)
                            matched_bytes += sig->at(t.block + kb).len;
                    }
                } else {
                    uint32_t done = 0;
                    while (done < t.len && ok) {
                        uint32_t chunk = t.len - done;
                        if (chunk > CRSYNC_LITERAL_CHUNK)
                            chunk = CRSYNC_LITERAL_CHUNK;
                        p->reset();
                        p->put_bytes(m->data + t.offset + done, chunk);
                        if (this->w.send_msg(CRSYNC_MSG_S_LITERAL, p) != 0)
                            ok = 0;
                        done += chunk;
                    }
                    literal += t.len;
                    p->reset();
                }
            }
            if (ok) {
                p->reset();
                crsync_sha256_once(m->data, (size_t)m->len, digest);
                p->put_u64(m->len);
                p->put_bytes(digest, CRSYNC_DIGEST_LEN);
                if (this->w.send_msg(CRSYNC_MSG_S_END_FILE, p) != 0)
                    ok = 0;
            }
            if (!ok) {
                crsync_warn("write failed while sending %s", rel);
                this->failed = 1;
                return -1;
            }
            if (this->read_message(&type, reply) != 0)
                return -1;
            if (type != CRSYNC_MSG_R_ACK) {
                fprintf(stderr, "crsync: receiver did not acknowledge %s (message %u)\n", rel,
                        (unsigned)type);
                this->failed = 1;
                return -1;
            }
            this->files_sent += 1;
            this->literal_bytes += literal;
            this->matched_blocks += matched;
            this->matched_bytes += matched_bytes;
            if (this->opts->verbose) {
                double pct = flen > 0 ? (100.0 * (double)matched_bytes) / (double)flen : 0.0;
                printf("%s  %llu bytes  literal %llu, matched %llu blocks (%llu bytes, %.1f%% reused)\n",
                       rel, (unsigned long long)flen, (unsigned long long)literal,
                       (unsigned long long)matched, (unsigned long long)matched_bytes, pct);
            }
            return 0;
        }
    }

    int send_dir(const char *rel, const struct stat *st) {
        Buf p = Buf();
        p.put_str(rel);
        p.put_u32((uint32_t)(st->st_mode & 07777));
        p.put_u64((uint64_t)crsync_stat_mtime_ns(st));
        if (this->w.send_msg(CRSYNC_MSG_S_DIR, &p) != 0) {
            this->failed = 1;
            crsync_warn("write failed announcing directory %s", rel);
            p.drop();
            return -1;
        }
        p.drop();
        return 0;
    }

    int send_link(const char *rel, const char *fs_path) {
        char *target = (char *)crsync_raw_alloc(4097u);
        ssize_t n;
        Buf p = Buf();
        if (target == (char *)0) {
            this->failed = 1;
            p.drop();
            return -1;
        }
        n = readlink(fs_path, target, 4096u);
        if (n < 0) {
            crsync_warn("cannot read symlink %s", rel);
            crsync_raw_free(target);
            p.drop();
            return 0;
        }
        target[n] = '\0';
        p.put_str(rel);
        p.put_str(target);
        if (this->w.send_msg(CRSYNC_MSG_S_LINK, &p) != 0) {
            this->failed = 1;
            crsync_warn("write failed announcing symlink %s", rel);
            crsync_raw_free(target);
            p.drop();
            return -1;
        }
        crsync_raw_free(target);
        p.drop();
        this->files_seen += 1;
        return 0;
    }

    int walk(const char *fs_dir, const char *rel_dir) {
        DIR *d = opendir(fs_dir);
        struct dirent *e;
        StringVec names = StringVec();
        if (d == (DIR *)0) {
            crsync_warn("cannot read directory %s", fs_dir);
            this->failed = 1;
            names.drop();
            return -1;
        }
        while ((e = readdir(d)) != (struct dirent *)0) {
            if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
                continue;
            {
                char *dup = crsync_strdup(e->d_name);
                if (dup != (char *)0)
                    names.push(dup);
            }
        }
        closedir(d);
        for (int i = 1; i < names.size(); i++) {
            char *key = names.at(i);
            int j = i;
            while (j > 0 && strcmp(names.at(j - 1), key) > 0) {
                names.set(j, names.at(j - 1));
                j--;
            }
            names.set(j, key);
        }
        for (int i = 0; i < names.size() && !this->failed; i++) {
            const char *name = names.at(i);
            char *fs_path = crsync_join(fs_dir, name);
            char *rel = rel_dir[0] != '\0' ? crsync_join(rel_dir, name) : crsync_strdup(name);
            struct stat st;
            if (fs_path == (char *)0 || rel == (char *)0) {
                crsync_raw_free(fs_path);
                crsync_raw_free(rel);
                this->failed = 1;
                break;
            }
            if (lstat(fs_path, &st) != 0) {
                crsync_warn("cannot stat %s", fs_path);
                crsync_raw_free(fs_path);
                crsync_raw_free(rel);
                continue;
            }
            if (S_ISDIR(st.st_mode)) {
                if (this->opts->is_excluded(rel, 1)) {
                    crsync_raw_free(fs_path);
                    crsync_raw_free(rel);
                    continue;
                }
                if (this->opts->recursive) {
                    if (this->send_dir(rel, &st) == 0)
                        this->walk(fs_path, rel);
                } else if (this->opts->verbose) {
                    printf("skipping directory %s (use -r)\n", rel);
                }
            } else if (S_ISREG(st.st_mode)) {
                if (!this->opts->is_excluded(rel, 0))
                    this->send_file(fs_path, rel);
            } else if (S_ISLNK(st.st_mode)) {
                if (!this->opts->is_excluded(rel, 0)) {
                    if (this->opts->preserve_links)
                        this->send_link(rel, fs_path);
                    else if (!this->opts->quiet)
                        fprintf(stderr, "crsync: skipping symlink %s (use -l)\n", rel);
                }
            } else if (this->opts->verbose) {
                printf("skipping special file %s\n", rel);
            }
            crsync_raw_free(fs_path);
            crsync_raw_free(rel);
        }
        for (int i = 0; i < names.size(); i++)
            crsync_raw_free(names.at(i));
        names.drop();
        return this->failed ? -1 : 0;
    }

    /* Announce one source argument (file or directory) with rsync trailing-slash
     * semantics.  Returns 0 or -1 on failure. */
    int send_source(const char *src, CPLUS_NULLABLE const char *name_override) {
        struct stat st;
        size_t len = strlen(src);
        int trailing = len > 1u && src[len - 1] == '/';
        char *clean;
        if (lstat(src, &st) != 0) {
            crsync_warn("source not found: %s", src);
            this->failed = 1;
            return -1;
        }
        clean = crsync_strdup(src);
        if (clean == (char *)0) {
            this->failed = 1;
            return -1;
        }
        while (len > 1u && clean[len - 1] == '/')
            clean[--len] = '\0';
        if (S_ISDIR(st.st_mode)) {
            const char *base = strrchr(clean, '/');
            base = base != (const char *)0 ? base + 1 : clean;
            if (name_override != (const char *)0)
                base = name_override;
            if (!this->opts->recursive) {
                if (!this->opts->quiet)
                    fprintf(stderr, "crsync: skipping directory %s (use -r)\n", clean);
                crsync_raw_free(clean);
                return 0;
            }
            if (trailing || name_override != (const char *)0) {
                this->walk(clean, "");
            } else {
                if (strcmp(base, ".") == 0 || base[0] == '\0') {
                    this->walk(clean, "");
                } else if (!this->opts->is_excluded(base, 1)) {
                    if (this->send_dir(base, &st) == 0)
                        this->walk(clean, base);
                }
            }
        } else if (S_ISREG(st.st_mode)) {
            const char *base = name_override;
            if (base == (const char *)0) {
                const char *slash = strrchr(clean, '/');
                base = slash != (const char *)0 ? slash + 1 : clean;
            }
            if (!this->opts->is_excluded(base, 0))
                this->send_file(clean, base);
        } else if (S_ISLNK(st.st_mode)) {
            const char *base = name_override;
            if (base == (const char *)0) {
                const char *slash = strrchr(clean, '/');
                base = slash != (const char *)0 ? slash + 1 : clean;
            }
            if (this->opts->preserve_links) {
                this->send_link(base, clean);
            } else if (!this->opts->quiet) {
                fprintf(stderr, "crsync: skipping symlink %s (use -l)\n", clean);
            }
        } else {
            crsync_warn("skipping special file %s", clean);
        }
        crsync_raw_free(clean);
        return this->failed ? -1 : 0;
    }

    void print_summary(uint64_t recv_bytes, uint64_t deleted) {
        if (this->opts->quiet)
            return;
        printf("\nsent %llu bytes  received %llu bytes\n", (unsigned long long)this->w.total,
               (unsigned long long)recv_bytes);
        printf("total size %llu  literal %llu  matched %llu blocks (%llu bytes)  files %llu sent, %llu up to date\n",
               (unsigned long long)this->total_size, (unsigned long long)this->literal_bytes,
               (unsigned long long)this->matched_blocks, (unsigned long long)this->matched_bytes,
               (unsigned long long)this->files_sent, (unsigned long long)this->files_skipped);
        if (deleted > 0)
            printf("deleted %llu entries\n", (unsigned long long)deleted);
        if (this->opts->dry_run)
            printf("(dry-run: nothing was written)\n");
    }
};

/* ------------------------------------------------------------------ */
/* Receiver                                                            */
/* ------------------------------------------------------------------ */

class DirRecord {
    char *path;
    uint32_t mode;
    int64_t mtime;
};

class Receiver {
    Options *opts;
    const char *dest;
    Reader r;
    Writer w;
    StringSet seen;
    vector<DirRecord, arena> dirs;
    uint64_t files_written;
    uint64_t files_skipped;
    uint64_t files_deleted;
    uint64_t links_created;
    uint64_t bytes_written;
    uint64_t tmp_seq;
    int failed;

    Receiver(Options *opts, const char *dest) {
        this->r = Reader();
        this->w = Writer();
        this->seen = StringSet();
        this->opts = opts;
        this->dest = dest;
        this->files_written = 0;
        this->files_skipped = 0;
        this->files_deleted = 0;
        this->links_created = 0;
        this->bytes_written = 0;
        this->tmp_seq = 0;
        this->failed = 0;
    }

    void drop(void) {
        this->seen.drop();
        for (size_t i = 0; i < this->dirs.size(); i++)
            crsync_raw_free(this->dirs.at(i).path);
        this->dirs.drop();
        this->w.drop();
        this->r.drop();
    }

    int send_abort(const char *msg) {
        Buf p = Buf();
        fprintf(stderr, "crsync: receiver: %s\n", msg);
        p.put_str(msg);
        this->w.send_msg(CRSYNC_MSG_R_ABORT, &p);
        p.drop();
        this->failed = 1;
        return -1;
    }

    int record_dir(const char *rel, uint32_t mode, int64_t mtime) {
        char *copy = crsync_strdup(rel);
        DirRecord d;
        if (copy == (char *)0)
            return -1;
        d.path = copy;
        d.mode = mode;
        d.mtime = mtime;
        this->dirs.push(d);
        return 0;
    }

    int handle_dir(Cur *cur) {
        CPLUS_NULLABLE char *rel = (char *)0;
        uint32_t mode = 0;
        uint64_t mtime = 0;
        CPLUS_NULLABLE char *full;
        if (cur->get_str(&rel) != 0 || cur->get_u32(&mode) != 0 || cur->get_u64(&mtime) != 0) {
            crsync_raw_free(rel);
            return this->send_abort("malformed directory message");
        }
        if (!crsync_relpath_ok(rel)) {
            crsync_raw_free(rel);
            return this->send_abort("unsafe path in directory message");
        }
        if (this->seen.add(rel) != 0) {
            crsync_raw_free(rel);
            return this->send_abort("out of memory");
        }
        if (this->record_dir(rel, mode, (int64_t)mtime) != 0) {
            crsync_raw_free(rel);
            return this->send_abort("out of memory");
        }
        full = crsync_join(this->dest, rel);
        if (full == (char *)0) {
            crsync_raw_free(rel);
            return this->send_abort("out of memory");
        }
        if (!this->opts->dry_run) {
            if (crsync_mkdir_p(full) != 0) {
                crsync_raw_free(full);
                crsync_raw_free(rel);
                return this->send_abort("cannot create destination directory");
            }
        }
        crsync_raw_free(full);
        crsync_raw_free(rel);
        return 0;
    }

    int handle_link(Cur *cur) {
        CPLUS_NULLABLE char *rel = (char *)0;
        CPLUS_NULLABLE char *target = (char *)0;
        char *full;
        struct stat sb;
        if (cur->get_str(&rel) != 0 || cur->get_str(&target) != 0) {
            crsync_raw_free(rel);
            crsync_raw_free(target);
            return this->send_abort("malformed symlink message");
        }
        if (!crsync_relpath_ok(rel)) {
            crsync_raw_free(rel);
            crsync_raw_free(target);
            return this->send_abort("unsafe path in symlink message");
        }
        if (this->seen.add(rel) != 0) {
            crsync_raw_free(rel);
            crsync_raw_free(target);
            return this->send_abort("out of memory");
        }
        full = crsync_join(this->dest, rel);
        if (full == (char *)0) {
            crsync_raw_free(rel);
            crsync_raw_free(target);
            return this->send_abort("out of memory");
        }
        if (this->opts->dry_run) {
            this->links_created += 1;
            crsync_raw_free(full);
            crsync_raw_free(rel);
            crsync_raw_free(target);
            return 0;
        }
        if (crsync_mkdir_parent(full) != 0) {
            crsync_raw_free(full);
            crsync_raw_free(rel);
            crsync_raw_free(target);
            return this->send_abort("cannot create parent directory for symlink");
        }
        if (lstat(full, &sb) == 0) {
            if (S_ISDIR(sb.st_mode)) {
                crsync_raw_free(full);
                crsync_raw_free(rel);
                crsync_raw_free(target);
                return this->send_abort("cannot replace a directory with a symlink");
            }
            unlink(full);
        }
        if (symlink(target, full) != 0) {
            crsync_raw_free(full);
            crsync_raw_free(rel);
            crsync_raw_free(target);
            return this->send_abort("cannot create symlink");
        }
        this->links_created += 1;
        crsync_raw_free(full);
        crsync_raw_free(rel);
        crsync_raw_free(target);
        return 0;
    }

    int handle_file(Cur *cur) {
        FileMap existing = FileMap();
        Signature sig = Signature();
        Buf p = Buf();
        Buf msg = Buf();
        int rc = this->handle_file_body(cur, &existing, &sig, &p, &msg);
        msg.drop();
        p.drop();
        sig.drop();
        crsync_filemap_drop(&existing);
        return rc;
    }

    int handle_file_body(Cur *cur, FileMap *existing, Signature *sig, Buf *p, Buf *msg) {
        CPLUS_NULLABLE char *rel = (char *)0;
        uint64_t size = 0;
        uint32_t mode = 0;
        uint64_t mtime = 0;
        CPLUS_NULLABLE char *full = (char *)0;
        CPLUS_NULLABLE char *tmp = (char *)0;
        struct stat ost;
        struct stat dst;
        int have_old = 0;
        int64_t old_mtime = 0;
        int out_fd = -1;
        uint64_t produced = 0;
        Sha256 sha = Sha256();
        char tmpname[128];

        if (cur->get_str(&rel) != 0 || cur->get_u64(&size) != 0 ||
            cur->get_u32(&mode) != 0 || cur->get_u64(&mtime) != 0) {
            crsync_raw_free(rel);
            return this->send_abort("malformed file message");
        }
        if (!crsync_relpath_ok(rel)) {
            crsync_raw_free(rel);
            return this->send_abort("unsafe path in file message");
        }
        if (this->seen.add(rel) != 0) {
            crsync_raw_free(rel);
            return this->send_abort("out of memory");
        }
        full = crsync_join(this->dest, rel);
        if (full == (char *)0) {
            crsync_raw_free(rel);
            return this->send_abort("out of memory");
        }
        {
            int mrc = crsync_filemap_open(existing, full);
            if (mrc == 0) {
                have_old = 1;
                if (fstat(existing->fd, &ost) == 0)
                    old_mtime = crsync_stat_mtime_ns(&ost);
            } else if (mrc == -2) {
                if (lstat(full, &dst) == 0 && S_ISDIR(dst.st_mode)) {
                    crsync_raw_free(full);
                    crsync_raw_free(rel);
                    return this->send_abort("destination path is a directory");
                }
            } else if (mrc == -3) {
                crsync_raw_free(full);
                crsync_raw_free(rel);
                return this->send_abort("cannot read existing destination file");
            }
        }

        /* Quick check: same size and mtime means "already there". */
        if (have_old && !this->opts->checksum && !this->opts->whole_file && existing->len == size &&
            old_mtime == (int64_t)mtime) {
            this->w.send_msg(CRSYNC_MSG_R_SKIP, p);
            this->files_skipped += 1;
            crsync_raw_free(full);
            crsync_raw_free(rel);
            return 0;
        }

        /* Build the block signature the sender matches against. */
        if (this->opts->whole_file || !have_old || existing->len == 0) {
            uint32_t bs = this->opts->block_size != 0 ? this->opts->block_size
                                                      : crsync_choose_block_size(size);
            p->put_u32(bs);
            p->put_u32(0);
            if (this->w.send_msg(CRSYNC_MSG_R_SIG, p) != 0) {
                crsync_raw_free(full);
                crsync_raw_free(rel);
                return this->send_abort("cannot send signature");
            }
        } else {
            uint32_t bs = this->opts->block_size != 0 ? this->opts->block_size
                                                      : crsync_choose_block_size(existing->len);
            uint32_t b;
            if (sig->build(existing->data, existing->len, bs) != 0) {
                crsync_raw_free(full);
                crsync_raw_free(rel);
                return this->send_abort("cannot build block signature");
            }
            p->put_u32(sig->block_size);
            p->put_u32(sig->count());
            for (b = 0; b < sig->count(); b++) {
                BlockSig sb = sig->at(b);
                p->put_u32(sb.weak);
                p->put_u32(sb.len);
                p->put_bytes(sb.strong, CRSYNC_DIGEST_LEN);
            }
            if (this->w.send_msg(CRSYNC_MSG_R_SIG, p) != 0) {
                crsync_raw_free(full);
                crsync_raw_free(rel);
                return this->send_abort("cannot send signature");
            }
        }
        p->reset();

        /* Prepare the output (temp file next to the target, or nothing on dry-run). */
        if (!this->opts->dry_run) {
            const char *slash;
            CPLUS_NULLABLE char *dir = (char *)0;
            if (crsync_mkdir_parent(full) != 0) {
                crsync_raw_free(full);
                crsync_raw_free(rel);
                return this->send_abort("cannot create destination directory");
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
                     (unsigned long long)this->tmp_seq);
            this->tmp_seq += 1;
            tmp = crsync_join(dir != (char *)0 ? dir : ".", tmpname);
            crsync_raw_free(dir);
            if (tmp == (char *)0) {
                crsync_raw_free(full);
                crsync_raw_free(rel);
                return this->send_abort("out of memory");
            }
            out_fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
            if (out_fd < 0) {
                crsync_raw_free(tmp);
                tmp = (char *)0;
                crsync_raw_free(full);
                crsync_raw_free(rel);
                return this->send_abort("cannot create temporary file");
            }
        }

        /* Receive tokens until S_END_FILE. */
        for (;;) {
            uint8_t type = 0;
            int rc;
            rc = this->r.read_msg(&type, msg);
            if (rc != 0) {
                if (out_fd >= 0)
                    close(out_fd);
                if (tmp != (char *)0)
                    unlink(tmp);
                crsync_raw_free(tmp);
                crsync_raw_free(full);
                crsync_raw_free(rel);
                return this->send_abort("truncated token stream");
            }
            if (type == CRSYNC_MSG_S_LITERAL) {
                if (produced + msg->len > size) {
                    if (out_fd >= 0)
                        close(out_fd);
                    if (tmp != (char *)0)
                        unlink(tmp);
                    crsync_raw_free(tmp);
                    crsync_raw_free(full);
                    crsync_raw_free(rel);
                    return this->send_abort("literal data exceeds declared file size");
                }
                sha.update(msg->data, msg->len);
                if (out_fd >= 0 && crsync_write_all(out_fd, msg->data, msg->len) != 0) {
                    close(out_fd);
                    unlink(tmp);
                    crsync_raw_free(tmp);
                    crsync_raw_free(full);
                    crsync_raw_free(rel);
                    return this->send_abort("write error");
                }
                produced += msg->len;
            } else if (type == CRSYNC_MSG_S_COPY) {
                Cur c2 = Cur(msg->data, msg->len);
                uint32_t block = 0;
                uint32_t count = 0;
                int ok = 1;
                if (c2.get_u32(&block) != 0 || c2.get_u32(&count) != 0) {
                    ok = 0;
                }
                if (ok && sig->count() == 0) {
                    ok = 0;
                } else if (ok && (block >= sig->count() || count > sig->count() - block)) {
                    ok = 0;
                }
                if (ok) {
                    uint32_t j;
                    for (j = 0; j < count; j++) {
                        uint64_t off = (uint64_t)(block + j) * (uint64_t)sig->block_size;
                        uint64_t blen = existing->len - off;
                        if (blen > sig->block_size)
                            blen = sig->block_size;
                        sha.update(existing->data + off, (size_t)blen);
                        if (produced + blen > size) {
                            ok = 0;
                            break;
                        }
                        if (out_fd >= 0 && crsync_write_all(out_fd, existing->data + off, (size_t)blen) != 0) {
                            ok = 0;
                            break;
                        }
                        produced += blen;
                    }
                }
                if (!ok) {
                    if (out_fd >= 0)
                        close(out_fd);
                    if (tmp != (char *)0)
                        unlink(tmp);
                    crsync_raw_free(tmp);
                    crsync_raw_free(full);
                    crsync_raw_free(rel);
                    return this->send_abort("invalid copy token");
                }
            } else if (type == CRSYNC_MSG_S_END_FILE) {
                Cur c2 = Cur(msg->data, msg->len);
                uint64_t declared = 0;
                uint8_t expected[CRSYNC_DIGEST_LEN];
                uint8_t actual[CRSYNC_DIGEST_LEN];
                sha.final(actual);
                if (c2.get_u64(&declared) != 0 ||
                    c2.get_bytes(expected, CRSYNC_DIGEST_LEN) != 0) {
                    if (out_fd >= 0)
                        close(out_fd);
                    if (tmp != (char *)0)
                        unlink(tmp);
                    crsync_raw_free(tmp);
                    crsync_raw_free(full);
                    crsync_raw_free(rel);
                    return this->send_abort("malformed end-of-file message");
                }
                if (produced != size || declared != size ||
                    memcmp(actual, expected, CRSYNC_DIGEST_LEN) != 0) {
                    if (out_fd >= 0)
                        close(out_fd);
                    if (tmp != (char *)0)
                        unlink(tmp);
                    crsync_raw_free(tmp);
                    crsync_raw_free(full);
                    crsync_raw_free(rel);
                    return this->send_abort("integrity check failed");
                }
                break;
            } else if (type == CRSYNC_MSG_S_ERROR) {
                if (out_fd >= 0)
                    close(out_fd);
                if (tmp != (char *)0)
                    unlink(tmp);
                crsync_raw_free(tmp);
                crsync_raw_free(full);
                crsync_raw_free(rel);
                return this->send_abort("sender reported an error");
            } else {
                if (out_fd >= 0)
                    close(out_fd);
                if (tmp != (char *)0)
                    unlink(tmp);
                crsync_raw_free(tmp);
                crsync_raw_free(full);
                crsync_raw_free(rel);
                return this->send_abort("unexpected message while receiving a file");
            }
        }

        if (!this->opts->dry_run) {
            if (this->opts->preserve_perms)
                (void)fchmod(out_fd, (mode_t)(mode & 07777));
            else
                (void)fchmod(out_fd, (mode_t)0644);
            if (this->opts->preserve_times)
                (void)crsync_set_fd_times(out_fd, (int64_t)mtime);
            if (close(out_fd) != 0) {
                unlink(tmp);
                crsync_raw_free(tmp);
                crsync_raw_free(full);
                crsync_raw_free(rel);
                return this->send_abort("cannot close temporary file");
            }
            out_fd = -1;
            if (rename(tmp, full) != 0) {
                unlink(tmp);
                crsync_raw_free(tmp);
                crsync_raw_free(full);
                crsync_raw_free(rel);
                return this->send_abort("cannot rename temporary file into place");
            }
            crsync_raw_free(tmp);
            tmp = (char *)0;
        }
        this->files_written += 1;
        this->bytes_written += size;
        p->reset();
        if (this->w.send_msg(CRSYNC_MSG_R_ACK, p) != 0) {
            crsync_raw_free(full);
            crsync_raw_free(rel);
            return this->send_abort("cannot acknowledge file");
        }
        if (this->opts->verbose)
            printf("%s  %llu bytes %s\n", rel, (unsigned long long)size,
                   this->opts->dry_run ? "(dry-run)" : "synced");
        crsync_raw_free(full);
        crsync_raw_free(rel);
        return 0;
    }

    /* Recursively remove destination entries that are not in the source set.
     * Returns 1 if anything remains in this directory. */
    int delete_walk(const char *rel_dir) {
        char *fs_dir = rel_dir[0] != '\0' ? crsync_join(this->dest, rel_dir)
                                          : crsync_strdup(this->dest);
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
            fs = crsync_join(this->dest, rel);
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
            if (this->opts->is_excluded(rel, is_dir)) {
                keep = 1;
            } else if (is_dir) {
                int child = this->delete_walk(rel);
                if (!this->seen.has(rel) && child == 0) {
                    if (this->opts->dry_run) {
                        this->files_deleted += 1;
                        if (this->opts->verbose)
                            printf("deleting %s/ (dry-run)\n", rel);
                    } else if (rmdir(fs) == 0) {
                        this->files_deleted += 1;
                        if (this->opts->verbose)
                            printf("deleting %s/\n", rel);
                    } else {
                        keep = 1;
                    }
                } else {
                    keep = 1;
                }
            } else if (!this->seen.has(rel)) {
                if (this->opts->dry_run) {
                    this->files_deleted += 1;
                    if (this->opts->verbose)
                        printf("deleting %s (dry-run)\n", rel);
                } else if (unlink(fs) == 0) {
                    this->files_deleted += 1;
                    if (this->opts->verbose)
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

    void apply_dir_meta(void) {
        if (this->opts->dry_run)
            return;
        /* deepest directories first so parent times/perms stick */
        for (size_t i = this->dirs.size(); i > 0; i--) {
            DirRecord d = this->dirs.at(i - 1u);
            char *full = crsync_join(this->dest, d.path);
            if (full == (char *)0)
                continue;
            if (this->opts->preserve_perms)
                (void)chmod(full, (mode_t)(d.mode & 07777));
            if (this->opts->preserve_times)
                (void)crsync_set_path_times(full, d.mtime);
            crsync_raw_free(full);
        }
    }

    int process(void) {
        for (;;) {
            uint8_t type = 0;
            Buf payload = Buf();
            int rc;
            rc = this->r.read_msg(&type, &payload);
            if (rc == -1) {
                fprintf(stderr, "crsync: connection closed by sender\n");
                this->failed = 1;
                payload.drop();
                break;
            }
            if (rc == -2) {
                this->send_abort("malformed frame");
                payload.drop();
                break;
            }
            Cur cur = Cur(payload.data, payload.len);
            if (type == CRSYNC_MSG_S_DIR) {
                if (this->handle_dir(&cur) != 0) {
                    payload.drop();
                    break;
                }
            } else if (type == CRSYNC_MSG_S_FILE) {
                if (this->handle_file(&cur) != 0) {
                    payload.drop();
                    break;
                }
            } else if (type == CRSYNC_MSG_S_LINK) {
                if (this->handle_link(&cur) != 0) {
                    payload.drop();
                    break;
                }
            } else if (type == CRSYNC_MSG_S_BYE) {
                if (this->opts->delete_extraneous)
                    (void)this->delete_walk("");
                this->apply_dir_meta();
                {
                    Buf out = Buf();
                    out.put_u64(this->files_deleted);
                    out.put_u64(this->files_written);
                    out.put_u64(this->bytes_written);
                    this->w.send_msg(CRSYNC_MSG_R_STATUS, &out);
                }
                payload.drop();
                break;
            } else if (type == CRSYNC_MSG_S_ERROR) {
                CPLUS_NULLABLE char *msg = (char *)0;
                if (cur.get_str(&msg) == 0) {
                    fprintf(stderr, "crsync: remote error: %s\n", msg);
                    crsync_raw_free(msg);
                }
                this->failed = 1;
                payload.drop();
                break;
            } else {
                this->send_abort("unexpected message");
                payload.drop();
                break;
            }
        }
        return this->failed ? 1 : 0;
    }

    void print_summary(void) {
        if (this->opts->quiet)
            return;
        printf("\nreceived %llu bytes  wrote %llu files (%llu bytes)  skipped %llu  deleted %llu  links %llu\n",
               (unsigned long long)this->r.total, (unsigned long long)this->files_written,
               (unsigned long long)this->bytes_written, (unsigned long long)this->files_skipped,
               (unsigned long long)this->files_deleted, (unsigned long long)this->links_created);
        if (this->opts->dry_run)
            printf("(dry-run: nothing was written)\n");
    }
};

static int receiver_run(Options *opts, const char *dest, int in_fd, int out_fd) {
    Receiver st = Receiver(opts, dest);
    uint8_t magic[CRSYNC_PROTO_MAGIC_LEN];
    int rc;
    st.r.attach(in_fd);
    st.w.attach(out_fd);

    if (st.r.exact(magic, CRSYNC_PROTO_MAGIC_LEN) != 0 ||
        memcmp(magic, CRSYNC_PROTO_VERSION, CRSYNC_PROTO_MAGIC_LEN) != 0) {
        fprintf(stderr, "crsync: bad or missing protocol handshake\n");
        return 1;
    }
    if (crsync_write_all(out_fd, (const uint8_t *)CRSYNC_PROTO_VERSION, CRSYNC_PROTO_MAGIC_LEN) != 0) {
        fprintf(stderr, "crsync: cannot send handshake\n");
        return 1;
    }
    if (!opts->dry_run && crsync_mkdir_p(dest) != 0) {
        st.send_abort("cannot create destination directory");
        fprintf(stderr, "crsync: cannot create destination directory %s\n", dest);
        return 1;
    }
    rc = st.process();
    return rc;
}

/* ------------------------------------------------------------------ */
/* Transport                                                           */
/* ------------------------------------------------------------------ */

static int split_rsh(const char *rsh, char *argv[], int max_args);

class Channel {
    int in_fd;
    int out_fd;
    pid_t pid;

    Channel() {
        this->in_fd = -1;
        this->out_fd = -1;
        this->pid = 0;
    }

    void drop(void) {
        if (this->in_fd >= 0)
            close(this->in_fd);
        if (this->out_fd >= 0)
            close(this->out_fd);
        this->in_fd = -1;
        this->out_fd = -1;
    }

    /* Fork + exec a remote command through the rsh, pipes wired to stdin/stdout. */
    int spawn_remote(const char *rsh, const char *host, const char *cmd) {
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
            for (i = 0; i < argc; i++)
                argv[i] = argv[i];
            argv[argc] = hostcopy;
            argv[argc + 1] = (char *)cmd;
            argv[argc + 2] = (char *)0;
            execvp(argv[0], argv);
            fprintf(stderr, "crsync: cannot run remote shell '%s': %s\n", rsh, strerror(errno));
            _exit(127);
        }
        close(to_child[0]);
        close(from_child[1]);
        this->in_fd = from_child[0];
        this->out_fd = to_child[1];
        this->pid = pid;
        return 0;
    }

    /* Fork a local receiver process; protocol runs over pipes for parity with ssh. */
    int spawn_local(Options *opts, const char *dest) {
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
        this->in_fd = from_child[0];
        this->out_fd = to_child[1];
        this->pid = pid;
        return 0;
    }

    int wait(void) {
        int status = 0;
        pid_t got;
        if (this->in_fd >= 0)
            close(this->in_fd);
        if (this->out_fd >= 0)
            close(this->out_fd);
        this->in_fd = -1;
        this->out_fd = -1;
        got = waitpid(this->pid, &status, 0);
        if (got < 0)
            return 1;
        if (WIFEXITED(status))
            return WEXITSTATUS(status);
        return 1;
    }
};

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

static void append_quoted(Buf *b, const char *s) {
    size_t i = 0;
    size_t run = 0;
    b->put_u8(' ');
    b->put_u8('\'');
    while (s[i] != '\0') {
        if (s[i] == '\'') {
            if (i > run)
                b->put_bytes(s + run, i - run);
            b->put_bytes("'\\''", 4u);
            run = i + 1u;
        }
        i++;
    }
    if (i > run)
        b->put_bytes(s + run, i - run);
    b->put_u8('\'');
}

/* Build the remote command line: crsync_path --server [--sender] FLAGS . PATHS... */
static char *build_server_command(Options *o, int as_sender,
                                  CPLUS_NULLABLE const char *dest,
                                  CPLUS_NULLABLE ArgList *sources, int nsrc) {
    Buf b = Buf();
    char *out;
    int i;
    b.put_bytes(o->rsync_path, strlen(o->rsync_path));
    b.put_bytes(" --server", 9u);
    if (as_sender)
        b.put_bytes(" --sender", 9u);
    if (o->recursive)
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
    for (i = 0; i < o->exclude_count(); i++) {
        const char *pat = o->exclude_at(i);
        size_t n = strlen(pat) + 16u;
        char *arg = (char *)crsync_raw_alloc(n);
        if (arg != (char *)0) {
            snprintf(arg, n, "--exclude=%s", pat);
            append_quoted(&b, arg);
            crsync_raw_free(arg);
        }
    }
    append_quoted(&b, ".");
    if (as_sender) {
        for (i = 0; i < nsrc; i++)
            append_quoted(&b, sources->at(i));
    } else {
        append_quoted(&b, dest);
    }
    b.put_u8('\0');
    out = (char *)crsync_raw_alloc(b.len);
    if (out != (char *)0)
        memcpy(out, b.data, b.len);
    return out;
}

/* ------------------------------------------------------------------ */
/* Push / pull drivers                                                 */
/* ------------------------------------------------------------------ */

static int do_push(Options *opts, ArgList *sources, int nsrc, const char *dest,
                   CPLUS_NULLABLE const char *host,
                   CPLUS_NULLABLE const char *name_override) {
    Channel ch = Channel();
    Sender s = Sender(opts);
    uint64_t deleted = 0;
    int exit_code;
    int failed;

    if (host != (const char *)0) {
        char *cmd = build_server_command(opts, 0, dest, (ArgList *)0, 0);
        if (cmd == (char *)0 || ch.spawn_remote(opts->rsh, host, cmd) != 0) {
            crsync_warn("cannot start remote transport to %s",
                        (host != (const char *)0) ? host : "local");
            crsync_raw_free(cmd);
            return 1;
        }
        crsync_raw_free(cmd);
    } else {
        if (ch.spawn_local(opts, dest) != 0) {
            crsync_warn("cannot start receiver for %s", dest);
            return 1;
        }
    }
    s.w.attach(ch.out_fd);
    s.r.attach(ch.in_fd);

    /* handshake */
    if (crsync_write_all(ch.out_fd, (const uint8_t *)CRSYNC_PROTO_VERSION,
                         CRSYNC_PROTO_MAGIC_LEN) != 0) {
        crsync_warn("cannot send handshake%s", "");
        s.failed = 1;
    } else {
        uint8_t magic[CRSYNC_PROTO_MAGIC_LEN];
        if (s.r.exact(magic, CRSYNC_PROTO_MAGIC_LEN) != 0 ||
            memcmp(magic, CRSYNC_PROTO_VERSION, CRSYNC_PROTO_MAGIC_LEN) != 0) {
            crsync_warn("receiver did not answer the protocol handshake%s", "");
            s.failed = 1;
        }
    }

    /* send entries */
    {
        int i;
        for (i = 0; i < nsrc && !s.failed; i++)
            s.send_source(sources->at(i), name_override);
    }
    if (!s.failed) {
        Buf p = Buf();
        if (s.w.send_msg(CRSYNC_MSG_S_BYE, &p) != 0) {
            crsync_warn("write failed sending end of transfer%s", "");
            s.failed = 1;
        }
    }
    if (!s.failed) {
        uint8_t type = 0;
        Buf msg = Buf();
        if (s.read_message(&type, &msg) == 0 && type == CRSYNC_MSG_R_STATUS) {
            Cur cur = Cur(msg.data, msg.len);
            uint64_t written = 0;
            uint64_t bytes = 0;
            if (cur.get_u64(&deleted) != 0 || cur.get_u64(&written) != 0 ||
                cur.get_u64(&bytes) != 0)
                deleted = 0;
        }
    }
    s.w.flush();
    exit_code = ch.wait();
    failed = s.failed || exit_code != 0;
    if (failed) {
        if (exit_code != 0 && !s.failed)
            fprintf(stderr, "crsync: receiver exited with status %d\n", exit_code);
        return 1;
    }
    s.print_summary(s.r.total, deleted);
    return 0;
}

static int do_pull(Options *opts, ArgList *sources, int nsrc, const char *dest,
                   const char *host) {
    Channel ch = Channel();
    Receiver st = Receiver(opts, dest);
    char *cmd;
    int exit_code;
    int rc;

    cmd = build_server_command(opts, 1, (const char *)0, sources, nsrc);
    if (cmd == (char *)0 || ch.spawn_remote(opts->rsh, host, cmd) != 0) {
        crsync_warn("cannot start remote sender on %s", host);
        crsync_raw_free(cmd);
        return 1;
    }
    crsync_raw_free(cmd);
    st.r.attach(ch.in_fd);
    st.w.attach(ch.out_fd);
    {
        uint8_t magic[CRSYNC_PROTO_MAGIC_LEN];
        if (st.r.exact(magic, CRSYNC_PROTO_MAGIC_LEN) != 0 ||
            memcmp(magic, CRSYNC_PROTO_VERSION, CRSYNC_PROTO_MAGIC_LEN) != 0) {
            crsync_warn("remote sender did not answer the protocol handshake%s", "");
            (void)ch.wait();
            return 1;
        }
        if (crsync_write_all(ch.out_fd, (const uint8_t *)CRSYNC_PROTO_VERSION,
                             CRSYNC_PROTO_MAGIC_LEN) != 0) {
            crsync_warn("cannot send handshake%s", "");
            (void)ch.wait();
            return 1;
        }
    }
    if (!opts->dry_run && crsync_mkdir_p(dest) != 0) {
        st.send_abort("cannot create destination directory");
        (void)ch.wait();
        return 1;
    }
    rc = st.process();
    exit_code = ch.wait();
    if (rc != 0 || exit_code != 0) {
        if (exit_code != 0 && rc == 0)
            fprintf(stderr, "crsync: remote sender exited with status %d\n", exit_code);
        return 1;
    }
    st.print_summary();
    return 0;
}

/* ------------------------------------------------------------------ */
/* CLI                                                                 */
/* ------------------------------------------------------------------ */

class RemoteSpec {
    char *host;
    char *path;

    RemoteSpec() {
        this->host = (char *)0;
        this->path = (char *)0;
    }

    int parse(const char *arg) {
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
        this->host = (char *)crsync_raw_alloc((size_t)(colon - arg) + 1u);
        if (this->host == (char *)0)
            return 0;
        memcpy(this->host, arg, (size_t)(colon - arg));
        this->host[colon - arg] = '\0';
        this->path = crsync_strdup(colon + 1);
        if (this->path == (char *)0) {
            crsync_raw_free(this->host);
            this->host = (char *)0;
            return 0;
        }
        return 1;
    }

    void drop(void) {
        crsync_raw_free(this->host);
        crsync_raw_free(this->path);
        this->host = (char *)0;
        this->path = (char *)0;
    }
};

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

static int read_exclude_file(Options *o, const char *path, int *err) {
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
        if (o->add_exclude(line) != 0) {
            fclose(f);
            *err = 1;
            return -1;
        }
    }
    fclose(f);
    return 0;
}

/* Parse the shared option grammar.  Returns 0 ok, 2 usage error, 3 help/version
 * handled (caller returns 0). */
static int parse_options(int argc, char **argv, Options *o, ArgList *positionals) {
    int i = 1;
    int end_opts = 0;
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
                if (nlen >= sizeof(name))
                    return 2;
                memcpy(name, arg, nlen);
                name[nlen] = '\0';
                val = eq + 1;
            } else if (arg[1] != '-' && arg[2] != '\0' && (arg[1] == 'e')) {
                name[0] = '-';
                name[1] = arg[1];
                name[2] = '\0';
                val = arg + 2;
            } else {
                if (strlen(arg) >= sizeof(name))
                    return 2;
                memcpy(name, arg, strlen(arg) + 1u);
            }
            if (strcmp(name, "-h") == 0 || strcmp(name, "--help") == 0) {
                crsync_usage(stdout);
                return 3;
            }
            if (strcmp(name, "-V") == 0 || strcmp(name, "--version") == 0) {
                crsync_version();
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
                        return 2;
                    }
                    val = argv[++i];
                }
                if (strcmp(name, "--exclude") == 0) {
                    if (o->add_exclude(val) != 0)
                        return 2;
                } else if (strcmp(name, "--exclude-from") == 0) {
                    int err = 0;
                    if (read_exclude_file(o, val, &err) != 0) {
                        fprintf(stderr, "crsync: cannot read exclude file %s\n", val);
                        return 2;
                    }
                } else if (strcmp(name, "--block-size") == 0) {
                    if (parse_u32(val, &o->block_size) != 0 || o->block_size < CRSYNC_MIN_BLOCK_SIZE ||
                        o->block_size > CRSYNC_MAX_BLOCK_SIZE) {
                        fprintf(stderr, "crsync: invalid --block-size %s (allowed %u..%u)\n", val,
                                CRSYNC_MIN_BLOCK_SIZE, CRSYNC_MAX_BLOCK_SIZE);
                        return 2;
                    }
                } else if (strcmp(name, "-e") == 0 || strcmp(name, "--rsh") == 0) {
                    o->rsh = val;
                } else {
                    o->rsync_path = val;
                }
            } else if (arg[0] == '-' && arg[1] != '-' && arg[2] != '\0' &&
                       strchr("rltpnacqvW", arg[1]) != (char *)0) {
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
                    return 2;
                }
            } else {
                fprintf(stderr, "crsync: unknown option %s\n", arg);
                return 2;
            }
            i++;
            continue;
        }
        positionals->add(argv[i]);
        i++;
    }
    return 0;
}

static int server_mode(int argc, char **argv) {
    Options o = Options();
    ArgList pos = ArgList();
    int as_sender = 0;
    int i;
    int rc;
    o.quiet = 1;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--sender") == 0)
            as_sender = 1;
    }
    rc = parse_options(argc, argv, &o, &pos);
    if (rc != 0)
        return rc == 3 ? 0 : 2;
    if (pos.count() < 2) {
        fprintf(stderr, "crsync: --server expects ROOT PATH...\n");
        return 2;
    }
    /* positionals[0] is the "." placeholder; the real paths follow */
    if (as_sender) {
        Sender s = Sender(&o);
        s.w.attach(STDOUT_FILENO);
        s.r.attach(STDIN_FILENO);
        {
            uint8_t magic[CRSYNC_PROTO_MAGIC_LEN];
            int failed = 0;
            if (crsync_write_all(STDOUT_FILENO, (const uint8_t *)CRSYNC_PROTO_VERSION,
                                 CRSYNC_PROTO_MAGIC_LEN) != 0)
                failed = 1;
            if (!failed && (s.r.exact(magic, CRSYNC_PROTO_MAGIC_LEN) != 0 ||
                            memcmp(magic, CRSYNC_PROTO_VERSION, CRSYNC_PROTO_MAGIC_LEN) != 0))
                failed = 1;
            if (failed) {
                fprintf(stderr, "crsync: protocol handshake failed\n");
                return 1;
            }
        }
        for (i = 1; i < pos.count() && !s.failed; i++)
            s.send_source(pos.at(i), (const char *)0);
        if (!s.failed) {
            Buf p = Buf();
            if (s.w.send_msg(CRSYNC_MSG_S_BYE, &p) != 0)
                s.failed = 1;
        }
        if (!s.failed) {
            uint8_t type = 0;
            Buf msg = Buf();
            (void)s.read_message(&type, &msg);
        }
        s.w.flush();
        return s.failed ? 1 : 0;
    }
    return receiver_run(&o, pos.at(1), STDIN_FILENO, STDOUT_FILENO);
}

int main(int argc, char **argv) {
    int rc;
    int i;
    int has_server = 0;
    int has_selftest = 0;
    int failed = 0;

    signal(SIGPIPE, SIG_IGN);
    Options o = Options();

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--server") == 0)
            has_server = 1;
        if (strcmp(argv[i], "--selftest") == 0)
            has_selftest = 1;
    }
    if (has_selftest) {
        SelfTest t = SelfTest();
        return t.run();
    }
    if (has_server)
        return server_mode(argc, argv);

    ArgList pos = ArgList();
    rc = parse_options(argc, argv, &o, &pos);
    if (rc != 0)
        return rc == 3 ? 0 : 2;
    if (pos.count() < 2) {
        crsync_usage(stderr);
        return 2;
    }
    {
        int nsrc = pos.count() - 1;
        const char *dest_arg = pos.at(pos.count() - 1);
        RemoteSpec dest_spec = RemoteSpec();
        RemoteSpec src_spec = RemoteSpec();
        int dest_remote = dest_spec.parse(dest_arg);
        int src_remote = src_spec.parse(pos.at(0));
        CPLUS_NULLABLE char *name_override = (char *)0;
        CPLUS_NULLABLE char *dest_owned = (char *)0;

        if (dest_remote && src_remote) {
            fprintf(stderr, "crsync: both source and destination are remote (not supported)\n");
            failed = 1;
        } else if (src_remote && nsrc > 1) {
            fprintf(stderr, "crsync: multiple remote sources are not supported\n");
            failed = 1;
        } else if (src_remote) {
            /* pull: remote sender -> local receiver */
            {
                ArgList srcs = ArgList();
                srcs.add(src_spec.path);
                dest_owned = crsync_strdup(dest_arg);
                if (dest_owned == (char *)0) {
                    failed = 1;
                } else if (do_pull(&o, &srcs, 1, dest_owned, src_spec.host) != 0) {
                    failed = 1;
                }
            }
        } else if (dest_remote) {
            /* push */
            if (strlen(dest_spec.path) == 0) {
                fprintf(stderr, "crsync: remote destination path is empty\n");
                failed = 1;
            } else {
                dest_owned = crsync_strdup(dest_spec.path);
                if (dest_owned == (char *)0) {
                    failed = 1;
                } else if (do_push(&o, &pos, nsrc, dest_owned, dest_spec.host,
                                   (const char *)0) != 0) {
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
                if (nsrc == 1 && !dest_is_dir && lstat(pos.at(0), &sd) == 0 &&
                    S_ISREG(sd.st_mode)) {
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
                    dest_owned = dest_dir;
                    if (do_push(&o, &pos, nsrc, dest_owned, (const char *)0,
                                name_override) != 0)
                        failed = 1;
                } else {
                    crsync_raw_free(dest_dir);
                }
            }
        }
        crsync_raw_free(name_override);
        crsync_raw_free(dest_owned);
    }
    return failed ? 1 : 0;
}
